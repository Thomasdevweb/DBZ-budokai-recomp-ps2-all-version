/* FR : Pilote son CRI ADX (musiques, voix) réécrit en natif. */
/* Native IOP side of the CRI ADX sound driver (DEC-020): see ps2_iop_cri.h
 * and docs/technical/CRI_ADX_PHASE5.md. Function names in comments are the
 * symbols of CRI_ADXI.IRX whose behaviour is reproduced. */
#include "runtime/ps2_iop_cri.h"
#include "runtime/ps2_iop.h"
#include "runtime/ps2_iop_am.h"
#include "runtime/ps2_kernel.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* handle area (IOP addresses; their contents are not used) */
#define H_DTX 0x0000u  /* 8 x 0x44 */
#define H_SJX 0x0400u  /* 32 x 0x14 */
#define H_RNA 0x0700u  /* 8 x 0x14 */
#define H_RBF 0x0800u  /* 256 x 0x30 */
#define H_MEM 0x3800u  /* 32 x 0x24 */
#define H_UNI 0x3c80u  /* 64 x 0x30 */
#define H_RNA8 0x4900u /* 16 x 0x14, drivers 8 and 9 (H_RNA has room for 8) */
#define H_SIZE 0x5000u
#define SZ_DTX 0x44u
#define SZ_SJX 0x14u
#define SZ_RNA 0x14u
#define SZ_RBF 0x30u
#define SZ_MEM 0x24u
#define SZ_UNI 0x30u

#define MAX_RECORDS 128 /* records per DTX exchange (SJX) */

static const uint8_t uuid_rbf[16] = {0x81, 0x9e, 0x9a, 0x3b, 0xbb, 0x0d, 0xd2, 0x11, 0xa6, 0xbf, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};
static const uint8_t uuid_uni[16] = {0xa3, 0x4f, 0x53, 0x2e, 0x97, 0xaf, 0xd2, 0x11, 0xa5, 0x27, 0x00, 0x60, 0x08, 0x94, 0x48, 0xbc};
static const uint8_t uuid_mem[16] = {0x41, 0xee, 0x9e, 0xdd, 0x79, 0x16, 0xd2, 0x11, 0x93, 0x6c, 0x00, 0x60, 0x08, 0x94, 0x48, 0xbc};

static uint32_t rd(const uint8_t* b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static void wr(uint8_t* b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static uint32_t W(Ps2Iop* p, uint32_t a) { return rd(ps2_iop_mem(p, a, 4)); }
static void SW(Ps2Iop* p, uint32_t a, uint32_t v) { wr(ps2_iop_mem(p, a, 4), v); }
PS2_NORETURN static void fault(Ps2Iop* p, uint32_t fno, const char* what) { ps2_iop_fault(p, PS2_CRI_SID, fno, what); }

/* ---- stream joints (SJ) ------------------------------------------------------ */
typedef struct Chunk { uint32_t ptr; int32_t len; } Chunk;

static Ps2CriSj* sj_of(Ps2Iop* p, uint32_t h) {
    Ps2IopCri* x = p->cri;
    uint32_t o = h - x->base;
    if (h >= x->base && o >= H_RBF && o < H_RBF + PS2_CRI_RBF * SZ_RBF && (o - H_RBF) % SZ_RBF == 0) {
        Ps2CriSj* s = &x->rbf[(o - H_RBF) / SZ_RBF];
        if (s->kind == PS2_CRI_SJ_RBF) return s;
    }
    if (h >= x->base && o >= H_MEM && o < H_MEM + PS2_CRI_MEM * SZ_MEM && (o - H_MEM) % SZ_MEM == 0) {
        Ps2CriSj* s = &x->mem[(o - H_MEM) / SZ_MEM];
        if (s->kind == PS2_CRI_SJ_MEM) return s;
    }
    if (h >= x->base && o >= H_UNI && o < H_UNI + PS2_CRI_UNI * SZ_UNI && (o - H_UNI) % SZ_UNI == 0) {
        Ps2CriSj* s = &x->uni[(o - H_UNI) / SZ_UNI];
        if (s->kind == PS2_CRI_SJ_UNI) return s;
    }
    fault(p, 0, "SJ handle unknown (not created by SJRMT)");
}
static int32_t imin(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t wrap(Ps2Iop* p, int32_t v, uint32_t size) {
    if (!size) fault(p, 0, "SJRBF with buffer size 0 (division by zero in the module)");
    int32_t r = v % (int32_t)size;
    return r;
}
static void sj_error(Ps2Iop* p) { ++p->cri->sj_errors; } /* SJRBF_Error / SJMEM_Error: bad line number (-3) */

/* SJUNI_*: node fields in IOP memory */
#define N_NEXT(a) (a)
#define N_PTR(a) ((a) + 8u)
#define N_LEN(a) ((a) + 12u)
static int uni_line_ok(Ps2Iop* p, int32_t line) {
    if (line >= 0 && line < 4) return 1;
    sj_error(p);
    return 0;
}
static void uni_reset(Ps2Iop* p, Ps2CriSj* s) { /* SJUNI_Reset: every node on the free list, lines empty */
    s->free_head = s->buf;
    int32_t i = 0;
    for (; i < s->nodes - 1; ++i) {
        uint32_t n = s->buf + 16u * (uint32_t)i;
        SW(p, N_NEXT(n), n + 16u);
        SW(p, N_PTR(n), 0);
        SW(p, N_LEN(n), 0);
    }
    uint32_t n = s->buf + 16u * (uint32_t)i;
    SW(p, N_NEXT(n), 0);
    SW(p, N_PTR(n), 0);
    SW(p, N_LEN(n), 0);
    memset(s->line_head, 0, sizeof s->line_head);
}
static uint32_t uni_node(Ps2Iop* p, Ps2CriSj* s) { /* take a node from the free list (0: none) */
    uint32_t n = s->free_head;
    if (n) s->free_head = W(p, N_NEXT(n));
    return n;
}
static Chunk uni_get(Ps2Iop* p, Ps2CriSj* s, int32_t line, int32_t nbyte) {
    Chunk c = {0, 0};
    if (!uni_line_ok(p, line)) return c;
    uint32_t h = s->line_head[line];
    if (!h) return c;
    Chunk k = {W(p, N_PTR(h)), (int32_t)W(p, N_LEN(h))};
    if (k.len <= nbyte) { /* whole chunk; its node goes back to the free list */
        s->line_head[line] = W(p, N_NEXT(h));
        SW(p, N_NEXT(h), s->free_head);
        s->free_head = h;
        return k;
    }
    if (s->mode != 1) return c;
    c.ptr = k.ptr; /* SJ_SplitChunk */
    c.len = nbyte;
    int32_t rest = k.len - nbyte;
    SW(p, N_PTR(h), rest ? k.ptr + (uint32_t)nbyte : 0);
    SW(p, N_LEN(h), (uint32_t)rest);
    return c;
}
static void uni_put(Ps2Iop* p, Ps2CriSj* s, int32_t line, Chunk c) { /* append at the tail */
    if (!uni_line_ok(p, line) || c.len <= 0 || !c.ptr) return;
    uint32_t last = 0, n = s->line_head[line];
    while (n) { last = n; n = W(p, N_NEXT(n)); }
    if (s->mode == 1 && last && W(p, N_PTR(last)) + W(p, N_LEN(last)) == c.ptr) {
        SW(p, N_LEN(last), W(p, N_LEN(last)) + (uint32_t)c.len);
        return;
    }
    uint32_t q = uni_node(p, s);
    if (!q) { sj_error(p); return; }
    SW(p, N_NEXT(q), 0);
    SW(p, N_PTR(q), c.ptr);
    SW(p, N_LEN(q), (uint32_t)c.len);
    if (last) SW(p, N_NEXT(last), q);
    else s->line_head[line] = q;
}
static void uni_unget(Ps2Iop* p, Ps2CriSj* s, int32_t line, Chunk c) { /* push in front */
    if (!uni_line_ok(p, line) || c.len <= 0 || !c.ptr) return;
    uint32_t h = s->line_head[line];
    if (s->mode == 1 && h && c.ptr + (uint32_t)c.len == W(p, N_PTR(h))) {
        SW(p, N_PTR(h), c.ptr);
        SW(p, N_LEN(h), W(p, N_LEN(h)) + (uint32_t)c.len);
        return;
    }
    uint32_t q = uni_node(p, s);
    if (!q) { sj_error(p); return; }
    SW(p, N_PTR(q), c.ptr);
    SW(p, N_LEN(q), (uint32_t)c.len);
    SW(p, N_NEXT(q), h);
    s->line_head[line] = q;
}
static int32_t uni_num(Ps2Iop* p, Ps2CriSj* s, int32_t line) {
    if (!uni_line_ok(p, line)) return 0;
    int32_t t = 0;
    for (uint32_t n = s->line_head[line]; n; n = W(p, N_NEXT(n))) t += (int32_t)W(p, N_LEN(n));
    return t;
}
static int32_t uni_isget(Ps2Iop* p, Ps2CriSj* s, int32_t line, int32_t nbyte, int32_t* avail) {
    *avail = 0;
    if (!uni_line_ok(p, line)) return 0;
    uint32_t h = s->line_head[line];
    if (!h) return 0;
    int32_t len = (int32_t)W(p, N_LEN(h));
    *avail = len;
    return s->mode == 1 ? len >= nbyte : len == nbyte;
}

static void sj_reset(Ps2Iop* p, Ps2CriSj* s) {
    if (s->kind == PS2_CRI_SJ_UNI) { uni_reset(p, s); return; }
    if (s->kind == PS2_CRI_SJ_RBF) { s->data = 0; s->room = (int32_t)s->size; s->pos_room = s->pos_data = 0; } /* SJRBF_Reset */
    else { s->data = (int32_t)s->size; s->pos_data = 0; }                                                     /* SJMEM_Reset */
}
static int32_t sj_num(Ps2Iop* p, Ps2CriSj* s, int32_t line) { /* GetNumData */
    if (s->kind == PS2_CRI_SJ_UNI) return uni_num(p, s, line);
    if (s->kind == PS2_CRI_SJ_RBF) {
        if (line == 1) return s->data;
        if (line == 0) return s->room;
    } else {
        if (line == 1) return s->data;
        if (line == 0) return 0;
    }
    sj_error(p);
    return 0;
}
static Chunk sj_get(Ps2Iop* p, Ps2CriSj* s, int32_t line, int32_t nbyte) { /* GetChunk */
    Chunk c = {0, 0};
    if (s->kind == PS2_CRI_SJ_UNI) return uni_get(p, s, line, nbyte);
    if (s->kind == PS2_CRI_SJ_RBF) {
        if (line != 0 && line != 1) { sj_error(p); return c; }
        int32_t* cnt = line ? &s->data : &s->room;
        int32_t* pos = line ? &s->pos_data : &s->pos_room;
        c.len = imin(imin(*cnt, (int32_t)(s->size - (uint32_t)*pos + s->xtr)), nbyte);
        c.ptr = s->buf + (uint32_t)*pos;
        *pos = wrap(p, *pos + c.len, s->size);
        *cnt -= c.len;
        return c;
    }
    if (line == 0) return c;
    if (line != 1) { sj_error(p); return c; }
    c.len = imin(s->data, nbyte);
    c.ptr = s->buf + (uint32_t)s->pos_data;
    s->pos_data += c.len;
    s->data -= c.len;
    return c;
}
static void sj_put(Ps2Iop* p, Ps2CriSj* s, int32_t line, Chunk c) { /* PutChunk */
    if (s->kind == PS2_CRI_SJ_UNI) { uni_put(p, s, line, c); return; }
    if (c.len <= 0 || !c.ptr) return;
    if (s->kind == PS2_CRI_SJ_MEM) {
        if (line != 0 && line != 1) sj_error(p);
        return;
    }
    if (line == 0) { s->room += c.len; return; }
    if (line != 1) { sj_error(p); return; }
    s->data += c.len;
    int32_t off = (int32_t)(c.ptr - s->buf);
    if (off < (int32_t)s->xtr) { /* start of the ring: mirrored into the extra area after its end */
        int32_t n = imin(c.len, (int32_t)s->xtr - off);
        memmove(ps2_iop_mem(p, s->buf + s->size + (uint32_t)off, (uint32_t)n), ps2_iop_mem(p, c.ptr, (uint32_t)n), (size_t)n);
    }
    int32_t end = off + c.len;
    if (end > (int32_t)s->size) { /* written past the end (extra area): copied to the start */
        int32_t n = imin(c.len, end - (int32_t)s->size);
        memmove(ps2_iop_mem(p, s->buf, (uint32_t)n), ps2_iop_mem(p, s->buf + (uint32_t)(end - n), (uint32_t)n), (size_t)n);
    }
}
static void sj_unget(Ps2Iop* p, Ps2CriSj* s, int32_t line, Chunk c) { /* UngetChunk */
    if (s->kind == PS2_CRI_SJ_UNI) { uni_unget(p, s, line, c); return; }
    if (c.len <= 0 || !c.ptr) return;
    if (s->kind == PS2_CRI_SJ_MEM) {
        if (line != 1) { sj_error(p); return; }
        int32_t np = s->pos_data - c.len;
        if (np < 0) np = 0;
        s->pos_data = np;
        s->data = imin(s->data + c.len, (int32_t)s->size);
        if ((int32_t)(c.ptr - s->buf) != np) sj_error(p);
        return;
    }
    if (line != 0 && line != 1) { sj_error(p); return; }
    int32_t* cnt = line ? &s->data : &s->room;
    int32_t* pos = line ? &s->pos_data : &s->pos_room;
    int32_t np = wrap(p, *pos + (int32_t)s->size - c.len, s->size);
    int32_t off = wrap(p, (int32_t)(c.ptr - s->buf), s->size);
    if (np != off) { sj_error(p); return; } /* only the chunk just taken can be given back */
    *pos = np;
    *cnt += c.len;
}
static int32_t sj_isget(Ps2Iop* p, Ps2CriSj* s, int32_t line, int32_t nbyte, int32_t* avail) { /* IsGetChunk */
    int32_t a = 0;
    if (s->kind == PS2_CRI_SJ_UNI) return uni_isget(p, s, line, nbyte, avail);
    if (s->kind == PS2_CRI_SJ_RBF && (line == 0 || line == 1)) {
        int32_t cnt = line ? s->data : s->room, pos = line ? s->pos_data : s->pos_room;
        a = imin(imin(cnt, (int32_t)(s->size - (uint32_t)pos + s->xtr)), nbyte);
    } else if (s->kind == PS2_CRI_SJ_MEM && line == 1) {
        a = imin(s->data, nbyte);
    } else if (!(s->kind == PS2_CRI_SJ_MEM && line == 0)) {
        sj_error(p);
    }
    *avail = a;
    return a == nbyte;
}

static uint32_t sj_create(Ps2Iop* p, int kind, uint32_t buf, uint32_t size, uint32_t xtr) {
    Ps2IopCri* x = p->cri;
    Ps2CriSj* pool = kind == PS2_CRI_SJ_RBF ? x->rbf : kind == PS2_CRI_SJ_MEM ? x->mem : x->uni;
    int n = kind == PS2_CRI_SJ_RBF ? PS2_CRI_RBF : kind == PS2_CRI_SJ_MEM ? PS2_CRI_MEM : PS2_CRI_UNI;
    uint32_t h0 = kind == PS2_CRI_SJ_RBF ? H_RBF : kind == PS2_CRI_SJ_MEM ? H_MEM : H_UNI;
    uint32_t sz = kind == PS2_CRI_SJ_RBF ? SZ_RBF : kind == PS2_CRI_SJ_MEM ? SZ_MEM : SZ_UNI;
    for (int i = 0; i < n; ++i)
        if (pool[i].kind == PS2_CRI_SJ_FREE) {
            Ps2CriSj* s = &pool[i];
            memset(s, 0, sizeof *s);
            s->kind = (uint8_t)kind;
            s->buf = buf;
            s->size = size;
            s->xtr = xtr;
            if (kind == PS2_CRI_SJ_UNI) { /* SJUNI_Create(mode, work, wksize): xtr carries the mode */
                s->mode = (uint8_t)xtr;
                s->xtr = 0;
                s->nodes = (int32_t)size / 16;
                (void)ps2_iop_mem(p, buf, 16u * (uint32_t)(s->nodes > 1 ? s->nodes : 1));
            }
            sj_reset(p, s);
            return x->base + h0 + (uint32_t)i * sz;
        }
    return 0; /* pool full: the module returns NULL */
}

/* SJRMT: sjrmt_* (0x420-0x42a), words in and out of the server buffer */
static void sjrmt(Ps2Iop* p, uint32_t fn, uint32_t b) {
    uint32_t a0 = W(p, b), a1 = W(p, b + 4), a2 = W(p, b + 8);
    switch (fn) {
    case 0x20: SW(p, b, sj_create(p, PS2_CRI_SJ_RBF, a0, a1, a2)); return;
    case 0x21: SW(p, b, sj_create(p, PS2_CRI_SJ_MEM, a0, a1, 0)); return;
    case 0x22: SW(p, b, sj_create(p, PS2_CRI_SJ_UNI, a1, a2, a0)); return; /* mode, work, wksize */
    default: break;
    }
    Ps2CriSj* s = sj_of(p, a0);
    int32_t line = (int32_t)a1;
    switch (fn) {
    case 0x23: memset(s, 0, sizeof *s); return; /* destroy */
    case 0x24: {
        const uint8_t* u = s->kind == PS2_CRI_SJ_RBF ? uuid_rbf : s->kind == PS2_CRI_SJ_MEM ? uuid_mem : uuid_uni;
        for (int i = 0; i < 4; ++i) SW(p, b + 4u * (uint32_t)i, rd(u + 4 * i));
        return;
    }
    case 0x25: sj_reset(p, s); return;
    case 0x26: { Chunk c = sj_get(p, s, line, (int32_t)a2); SW(p, b, c.ptr); SW(p, b + 4, (uint32_t)c.len); return; }
    case 0x27: { Chunk c = {W(p, b + 8), (int32_t)W(p, b + 12)}; sj_unget(p, s, line, c); return; }
    case 0x28: { Chunk c = {W(p, b + 8), (int32_t)W(p, b + 12)}; sj_put(p, s, line, c); return; }
    case 0x29: SW(p, b, (uint32_t)sj_num(p, s, line)); return;
    case 0x2a: { int32_t av; int32_t r = sj_isget(p, s, line, (int32_t)a2, &av); SW(p, b, (uint32_t)r); SW(p, b + 4, (uint32_t)av); return; }
    default: break;
    }
}

/* ---- SJX: sjx_* (0x400-0x403), DTX channel 0 ---------------------------------- */
static Ps2CriSjx* sjx_of(Ps2Iop* p, uint32_t h) {
    Ps2IopCri* x = p->cri;
    uint32_t o = h - x->base;
    if (h >= x->base && o >= H_SJX && o < H_SJX + PS2_CRI_SJX * SZ_SJX && (o - H_SJX) % SZ_SJX == 0) return &x->sjx[(o - H_SJX) / SZ_SJX];
    fault(p, 0, "SJX handle unknown");
}
static void sjx(Ps2Iop* p, uint32_t fn, uint32_t b) {
    Ps2IopCri* x = p->cri;
    switch (fn) {
    case 0: { /* sjx_create_rmt */
        for (int i = 0; i < PS2_CRI_SJX; ++i)
            if (!x->sjx[i].used) {
                Ps2CriSjx* r = &x->sjx[i];
                memset(r, 0, sizeof *r);
                r->ee_obj = W(p, b);
                r->sj = W(p, b + 4);
                r->line = W(p, b + 8) == 1 ? 0 : 1;
                r->ee_id = W(p, b + 12);
                r->used = 1;
                SW(p, b, x->base + H_SJX + (uint32_t)i * SZ_SJX);
                return;
            }
        SW(p, b, 0);
        return;
    }
    case 1: sjx_of(p, W(p, b))->used = 0; return;                               /* sjx_destroy_rmt */
    case 2: sjx_of(p, W(p, b))->tag = (uint16_t)W(p, b + 4); return;            /* sjx_reset_rmt */
    case 3: x->dtx[0].cb = 1; return;                                           /* sjx_reint_rmt: DTX_Open(0) + callbacks */
    default: return;
    }
}
static void sjx_from_ee(Ps2Iop* p, uint32_t buf) { /* sjx_rcvcbf */
    int32_t n = (int32_t)W(p, buf);
    for (int32_t i = 0; i < n; ++i) {
        uint32_t r = buf + 0x10u + 16u * (uint32_t)i;
        const uint8_t* q = ps2_iop_mem(p, r, 16);
        if (q[0] != 0) continue;
        Ps2CriSjx* x = sjx_of(p, rd(q + 4));
        Chunk c = {rd(q + 8), (int32_t)rd(q + 12)};
        sj_put(p, sj_of(p, x->sj), (int8_t)q[1], c);
        ++p->cri->records_in;
    }
}
static void sjx_to_ee(Ps2Iop* p, uint32_t buf) { /* sjx_sndcbf */
    Ps2IopCri* x = p->cri;
    int32_t n = 0;
    for (int i = 0; i < PS2_CRI_SJX && n < MAX_RECORDS; ++i) {
        Ps2CriSjx* r = &x->sjx[i];
        if (!r->used) continue;
        Ps2CriSj* s = sj_of(p, r->sj);
        while (n < MAX_RECORDS) {
            Chunk c = sj_get(p, s, r->line, 0x7fffffff);
            if (!c.len) break;
            uint8_t* q = ps2_iop_mem(p, buf + 0x10u + 16u * (uint32_t)n, 16);
            q[0] = 0;
            q[1] = (uint8_t)r->line;
            q[2] = (uint8_t)r->tag;
            q[3] = (uint8_t)(r->tag >> 8);
            wr(q + 4, r->ee_id);
            wr(q + 8, c.ptr);
            wr(q + 12, (uint32_t)c.len);
            ++n;
            ++x->records_out;
        }
    }
    SW(p, buf, (uint32_t)n);
}

/* ---- IOPRNA: ioprna_* (0x408-0x40a), DTX channel 1 ----------------------------- */
static uint32_t rna_area(const Ps2IopCri* x) { return x->version >= 8 ? H_RNA8 : H_RNA; }
static Ps2CriRna* rna_of(Ps2Iop* p, uint32_t h) {
    Ps2IopCri* x = p->cri;
    uint32_t o = h - x->base;
    uint32_t at = rna_area(x);
    if (h >= x->base && o >= at && o < at + (uint32_t)x->rna_max * SZ_RNA && (o - at) % SZ_RNA == 0) {
        Ps2CriRna* r = &x->rna[(o - at) / SZ_RNA];
        if (r->used) return r;
    }
    fault(p, 0, "IOPRNA handle unknown");
}
/* ---- PSM: the sound output (DEC-041) ------------------------------------------ */
static int16_t rd16s(const uint8_t* b) { return (int16_t)(uint16_t)(b[0] | b[1] << 8); }

/* PSMMIX_SetVol(mix, tap, out, vol): tap 0..31, out 0..1, vol clamped to 0..255 */
static void mix_set_vol(Ps2CriPsm* m, int32_t tap, int32_t out, int32_t vol) {
    if (tap < 0 || tap >= PS2_CRI_TAPS || out < 0 || out >= 2) return;
    if (vol > 255) vol = 255;
    if (vol < 0) vol = 0;
    m->tap_vol[tap][out] = vol;
}
/* psm_pantbl of 8.92: gain / 255 of the left output for pan -15 .. 15, of the
 * right one for the opposite pan. */
static const uint8_t pan_table[31] = {255, 254, 253, 251, 249, 246, 242, 238, 232, 227, 220, 213, 206, 198, 189, 180,
                                      170, 160, 149, 138, 127, 115, 103, 91, 78, 65, 53, 39, 26, 13, 0};
/* PSM_SetVol and PSM_SetPan of 8.92: volume x table / 255 to one decimal, that
 * decimal rounded (vol is 0..255 in the games; the module's unsigned division
 * of a negative product is not reproduced: refused). */
static int32_t pan_gain(Ps2Iop* p, int32_t vol, int32_t entry) {
    if (vol < 0 || vol > 0xffff) fault(p, 0x400, "PSM volume outside 0..65535");
    int32_t t = vol * pan_table[entry] * 10 / 255;
    return t / 10 + (t % 10 >= 5);
}
static void psm_set_pan_vol(Ps2Iop* p, Ps2CriRna* r, int32_t ch, int32_t pan, int32_t vol) {
    int32_t tap = ch >= 0 && ch < 2 ? r->tap[ch] : -1;
    mix_set_vol(&p->cri->psm, tap, 0, pan_gain(p, vol, pan + 15));
    mix_set_vol(&p->cri->psm, tap, 1, pan_gain(p, vol, 15 - pan));
}
/* PSM_SetPan(psm, ch, pan): clamped to -15 .. 15, volume kept */
static void psm_set_pan(Ps2Iop* p, Ps2CriRna* r, int32_t ch, int32_t pan) {
    if (ch < 0 || ch >= 2) fault(p, 0x400, "PSM_SetPan: channel outside the object");
    r->pan[ch] = pan < -15 ? -15 : pan > 15 ? 15 : pan;
    psm_set_pan_vol(p, r, ch, r->pan[ch], r->vol[ch]);
}
/* PSM_SetVol(psm, ch, vol), 7.71: stereo (numchan 2): channel ch to output ch only;
 * otherwise to both outputs. The value is kept as given (+0x38). */
/* From 8.92 on: the pan of channel ch when stereo, of channel 0 otherwise. */
static void psm_set_vol(Ps2Iop* p, Ps2CriRna* r, int32_t ch, int32_t vol) {
    Ps2IopCri* x = p->cri;
    if (x->version >= 8 && ch >= 0 && ch < 2) {
        psm_set_pan_vol(p, r, ch, r->pan[r->numchan == 2 ? ch : 0], vol);
        r->vol[ch] = vol;
        return;
    }
    int32_t a = vol, b = r->numchan == 2 ? 0 : vol;
    int32_t tap = ch >= 0 && ch < 2 ? r->tap[ch] : -1;
    mix_set_vol(&x->psm, tap, ch, a);
    mix_set_vol(&x->psm, tap, ch == 0, b);
    if (ch >= 0 && ch < 2) r->vol[ch] = vol;
}
/* PSM_SetNumChan: 0..nch, refused while started; volumes applied again */
static void psm_set_numchan(Ps2Iop* p, Ps2CriRna* r, int32_t n) {
    if (n < 0 || n > r->nch || r->started) return;
    r->numchan = n;
    for (int32_t c = 0; c < r->nch; ++c) psm_set_vol(p, r, c, r->vol[c]);
}
static void psm_stop(Ps2CriRna* r) { /* PSM_Stop: PSMSLT_Stop of the first numchan slots */
    for (int32_t c = 0; c < r->numchan && c < 2; ++c) r->slot_on[c] = 0;
    r->started = 0;
}
/* RCV_Start -> rcv_check_param, rcv_conv_init: the conversion is chosen from
 * the input rate (PSM_SetSfreq) and the output rate (48 kHz). Equal rates:
 * rcv_copy, nothing kept. Output twice the input (24 kHz): rcv_twofold, one
 * interpolated sample owed (+0x14 = 1), previous sample cleared only if the
 * object has never taken input (+0x2c == 0). An input rate <= 0 becomes the
 * output rate (check_param). */
static void rcv_start(Ps2Iop* p, Ps2CriRcv* v, int32_t sfreq, uint32_t fno) {
    int32_t in = sfreq > 0 ? sfreq : PS2_CRI_RATE;
    if (in == PS2_CRI_RATE) {
        v->ratio = 1;
        v->pending = 0;
        v->prev = 0;
    } else if (2 * in == PS2_CRI_RATE) {
        v->ratio = 2;
        if (v->total_in == 0) v->prev = 0;
        v->pending = 1;
    } else {
        static char msg[160]; /* kept: the fault keeps a pointer to its text */
        snprintf(msg, sizeof msg, "PSM_Start: sampling rate %d Hz (RCV x3, x4, up/down sampling or decimation not implemented yet)", (int)in);
        fault(p, fno, msg);
    }
}
static void psm_start(Ps2Iop* p, Ps2CriRna* r, uint32_t fno) { /* PSM_Start: PSMSLT_Start of the first numchan slots */
    psm_stop(r);
    for (int32_t c = 0; c < r->numchan && c < 2; ++c) {
        rcv_start(p, &r->rcv[c], r->sfreq, fno);
        r->slot_on[c] = 1;
    }
    r->started = 1;
}

static void wr16(uint8_t* b, int32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)((uint32_t)v >> 8); }

/* rcv_copy: min(in, out) samples copied. */
static void rcv_copy(Ps2CriRcv* v, const uint8_t* src, int32_t* nin, uint8_t* dst, int32_t* nout) {
    int32_t n = imin(*nin, *nout);
    memcpy(dst, src, (size_t)n * 2u);
    v->total_in += (uint32_t)n;
    v->total_out += (uint32_t)n;
    *nin = *nout = n;
}
/* rcv_twofold (24 -> 48 kHz): the owed sample first (the previous input), then
 * for each input s: (prev + s) >> 1 and s. If the room left is odd, one more
 * input is taken and only its interpolated sample is written: s itself is
 * owed to the next call. One input is always kept back for that case
 * (n <= nin - 1). Returns 0 where the module would run past its buffers. */
int ps2_iop_cri_rcv_twofold(Ps2CriRcv* v, const uint8_t* src, int32_t* nin, uint8_t* dst, int32_t* nout) {
    int32_t t = *nout - v->pending;
    int32_t n = t >> 1;
    if (*nin - 1 < n) n = *nin - 1;
    if (n < 0 || t < 0) return 0;
    int32_t no = n * 2, prev = v->prev, pending = v->pending, o = 0;
    if (pending) { wr16(dst, prev); o = 1; ++no; pending = 0; }
    for (int32_t i = 0; i < n; ++i) {
        int32_t sm = rd16s(src + 2 * i);
        wr16(dst + 2 * o++, (prev + sm) >> 1);
        wr16(dst + 2 * o++, sm);
        prev = sm;
    }
    if (t & 1) {
        int32_t sm = rd16s(src + 2 * n);
        wr16(dst + 2 * o, (prev + sm) >> 1);
        ++no;
        prev = sm;
        pending = 1;
        ++n;
    }
    v->total_in += (uint32_t)n;
    v->total_out += (uint32_t)no;
    v->pending = pending;
    v->prev = prev;
    *nin = n;
    *nout = no;
    return 1;
}

/* PSMSLT_ExecHndl -> RCV_ExecHndl -> rcv_convert_proc2: output samples
 * want = min(room of the ring, data of the game's SJ x ratio), nothing below
 * 0x20, at most 0x200; input samples want / ratio. Chunk by chunk, the
 * conversion says how much it took and wrote; the data taken goes back to
 * the game's SJ as room, the samples written become data of the ring. */
static void slot_exec(Ps2Iop* p, Ps2CriRna* r, int32_t c) {
    Ps2CriSj* in = sj_of(p, r->sj[c]);
    Ps2CriSj* out = sj_of(p, r->slot_sj[c]);
    Ps2CriRcv* v = &r->rcv[c];
    int32_t have = (int32_t)((uint32_t)sj_num(p, in, 1) >> 1);
    if (have <= 0) return;
    int32_t room = (int32_t)((uint32_t)sj_num(p, out, 0) >> 1);
    if (room <= 0) return;
    int32_t want = imin(room, have * v->ratio);
    if (want < 0x20) return;                        /* RCV_SetCnvMinSmpl(0x20) */
    if (want > 0x200) want = 0x200;                 /* RCV_SetCnvMaxSmpl(0x200) */
    int32_t want_in = want / v->ratio;
    int32_t done_in = 0, done_out = 0;
    while (done_out < want) {
        Chunk ci = sj_get(p, in, 1, (want_in - done_in) * 2);
        Chunk co = sj_get(p, out, 0, (want - done_out) * 2);
        int32_t nin = (int32_t)((uint32_t)ci.len >> 1), nout = (int32_t)((uint32_t)co.len >> 1);
        const uint8_t* src = ps2_iop_mem(p, ci.ptr, (uint32_t)nin * 2u);
        uint8_t* dst = ps2_iop_mem(p, co.ptr, (uint32_t)nout * 2u);
        int ok = 1;
        if (v->ratio == 1) rcv_copy(v, src, &nin, dst, &nout);
        else ok = ps2_iop_cri_rcv_twofold(v, src, &nin, dst, &nout);
        if (!ok || (nin <= 0 && nout <= 0)) fault(p, 0x400, "PSM: slot conversion without progress (the module would loop)");
        Chunk ri = {ci.ptr + (uint32_t)nin * 2u, ci.len - nin * 2}, ro = {co.ptr + (uint32_t)nout * 2u, co.len - nout * 2}; /* SJ_SplitChunk */
        ci.len = nin * 2;
        co.len = nout * 2;
        sj_put(p, in, 0, ci);
        sj_unget(p, in, 1, ri);
        sj_put(p, out, 1, co);
        sj_unget(p, out, 0, ro);
        done_in += nin;
        done_out += nout;
        r->in_bytes += (uint64_t)nin * 2u;
    }
}

/* output SJUNI of one side: FIFO of block numbers */
static int q_pop(Ps2CriPsm* m, int side, int line) {
    if (!m->qn[side][line]) return -1;
    int b = m->q[side][line][0];
    memmove(&m->q[side][line][0], &m->q[side][line][1], (size_t)(--m->qn[side][line]));
    return b;
}
static void q_push(Ps2CriPsm* m, int side, int line, int b) { m->q[side][line][m->qn[side][line]++] = (uint8_t)b; }

/* psmmix_trans_blk2: one 256-sample block of every input holding a whole
 * contiguous 0x200-byte chunk, mixed into one free block of each output
 * (psmmix_sji_to_tmpbuf3: 255 as is, 128 >> 1, 64 >> 2, 0 nothing, else
 * (s * vol) >> 8; psmmix_clip_dat3: -0x7fff..0x7fff), then given back to
 * the inputs as room. */
static void mix_block(Ps2Iop* p, Ps2CriPsm* m) {
    Chunk ch[PS2_CRI_TAPS];
    int ti[PS2_CRI_TAPS], n = 0;
    for (int t = 0; t < PS2_CRI_TAPS; ++t) {
        if (!m->tap_sj[t]) continue;
        Ps2CriSj* s = sj_of(p, m->tap_sj[t]);
        Chunk k = sj_get(p, s, 1, 2 * PS2_CRI_BLOCK);
        if (k.len < 2 * PS2_CRI_BLOCK) { sj_unget(p, s, 1, k); continue; }
        ch[n] = k;
        ti[n++] = t;
    }
    for (int o = 0; o < 2; ++o) {
        int32_t acc[PS2_CRI_BLOCK];
        memset(acc, 0, sizeof acc);
        for (int j = 0; j < n; ++j) {
            int32_t v = m->tap_vol[ti[j]][o];
            const uint8_t* src = ps2_iop_mem(p, ch[j].ptr, 2 * PS2_CRI_BLOCK);
            if (v == 0) continue;
            for (int i = 0; i < PS2_CRI_BLOCK; ++i) {
                int32_t sm = rd16s(src + 2 * i);
                acc[i] += v == 255 ? sm : v == 128 ? sm >> 1 : v == 64 ? sm >> 2 : (sm * v) >> 8;
            }
        }
        int b = q_pop(m, o, 0);
        if (b < 0) continue; /* GetChunk gives nothing: nothing written, nothing put */
        for (int i = 0; i < PS2_CRI_BLOCK; ++i)
            m->buf[b * PS2_CRI_BLOCK + i] = (int16_t)(acc[i] > 0x7fff ? 0x7fff : acc[i] < -0x7fff ? -0x7fff : acc[i]);
        q_push(m, o, 1, b);
        ++m->mixed_blocks;
    }
    for (int j = 0; j < n; ++j) sj_put(p, sj_of(p, m->tap_sj[ti[j]]), 0, ch[j]);
}

/* Gain of the core's master volume (AMSOUND function 0x1d, SD_P_MVOL):
 * fixed-volume mode, 15-bit signed value / 2 (psx-spx, SPU volume registers;
 * ⚠ assumed the same on the SPU2). Full volume before the game sets it and
 * in sweep mode (bit 15, not reproduced ⚠). Q15. */
static int32_t core_gain(Ps2Iop* p, int core, int side) {
    const Ps2IopAm* a = p->am;
    if (!a || !a->master_vol_calls) return 0x8000;
    uint16_t v = a->master_vol[core][side];
    if (v & 0x8000u) return 0x8000;
    return (int32_t)(int16_t)(uint16_t)(v << 1);
}
static int32_t master_gain(Ps2Iop* p, int side) { return core_gain(p, p->cri->spucore, side); }

/* One half-buffer interrupt of the core spucore (psmout_int_func ->
 * psmout_proc -> PSMOUT_ExecHndl -> psm_trans_cb). */
static void psm_half(Ps2Iop* p) {
    Ps2IopCri* x = p->cri;
    Ps2CriPsm* m = &x->psm;
    int done = m->side;
    m->side ^= 1;
    /* the half just transferred: blocks L R L R, 256 samples each */
    int16_t lr[2 * PS2_CRI_HALF];
    int32_t g[2] = {master_gain(p, 0), master_gain(p, 1)};
    for (int k = 0; k < PS2_CRI_HALF / PS2_CRI_BLOCK; ++k) {
        const int16_t* l = &m->buf[(done * PS2_CRI_BLOCKS / 2 + 2 * k) * PS2_CRI_BLOCK];
        const int16_t* rr = l + PS2_CRI_BLOCK;
        for (int i = 0; i < PS2_CRI_BLOCK; ++i) {
            int16_t* f = &lr[2 * (k * PS2_CRI_BLOCK + i)];
            f[0] = (int16_t)(((int32_t)l[i] * g[0]) >> 15);
            f[1] = (int16_t)(((int32_t)rr[i] * g[1]) >> 15);
            if (f[0] || f[1]) ++m->nonzero_frames;
            int32_t a0 = f[0] < 0 ? -f[0] : f[0], a1 = f[1] < 0 ? -f[1] : f[1];
            if (a0 > m->peak) m->peak = a0;
            if (a1 > m->peak) m->peak = a1;
        }
    }
    /* the sound-effect voices of the same frames (native MODHSYN / SPU2,
     * ps2_hsyn.c), each core with its master volume ⚠ core 0 is not routed
     * through core 1 as on the console */
    int32_t cg[4] = {core_gain(p, 0, 0), core_gain(p, 0, 1), core_gain(p, 1, 0), core_gain(p, 1, 1)};
    ps2_iop_am_mix(p, m->next_half, lr, PS2_CRI_HALF, cg);
    ++m->halves;
    if (p->audio_out) p->audio_out(p->audio_out_user, lr, PS2_CRI_HALF);
    /* PSMOUT_ExecHndl: the blocks of that half go back to the free line */
    for (int i = done * PS2_CRI_BLOCKS / 2; i < (done + 1) * PS2_CRI_BLOCKS / 2; ++i) {
        int b = q_pop(m, i % 2, 1);
        if (b >= 0) q_push(m, i % 2, 0, b);
    }
    /* psm_trans_cb: PSMSLT_ExecServer (every started slot), PSMMIX_ExecHndl */
    for (int i = 0; i < PS2_CRI_RNA; ++i) {
        Ps2CriRna* r = &x->rna[i];
        if (!r->used) continue;
        for (int32_t c = 0; c < r->nch && c < 2; ++c)
            if (r->slot_on[c]) slot_exec(p, r, c);
    }
    /* half = buffer / 2 outputs / 2 = 0x400 bytes: 2 blocks, if the left output has that room */
    if (m->qn[0][0] * 2 * PS2_CRI_BLOCK >= PS2_CRI_BLOCKS / 2 / 2 * 2 * PS2_CRI_BLOCK)
        for (int k = 0; k < PS2_CRI_BLOCKS / 2 / 2; ++k) mix_block(p, m);
}

void ps2_iop_cri_audio(Ps2Iop* p) {
    Ps2CriPsm* m = &p->cri->psm;
    if (p->c->clock >= m->next_half) ps2_iop_am_sync(p); /* sound-effect notes due up to now */
    while (p->c->clock >= m->next_half) {
        psm_half(p);
        m->next_half += m->period;
    }
}

static void rna_free(Ps2Iop* p, Ps2CriRna* r) { /* PSM_Destroy: slots stopped, mixer inputs and rings freed */
    for (int32_t c = 0; c < 2; ++c) {
        if (r->tap[c] >= 0 && r->tap[c] < PS2_CRI_TAPS) p->cri->psm.tap_sj[r->tap[c]] = 0;
        if (r->slot_sj[c]) memset(sj_of(p, r->slot_sj[c]), 0, sizeof(Ps2CriSj));
    }
    memset(r, 0, sizeof *r);
}

static void rna(Ps2Iop* p, uint32_t fn, uint32_t b) {
    Ps2IopCri* x = p->cri;
    switch (fn) {
    case 8: { /* ioprna_create_rmt -> PSM_Create(core, nch, sj[]) */
        int i = 0;
        while (i < x->rna_max && x->rna[i].used) ++i;
        if (i == x->rna_max) { SW(p, b, 0); return; }
        int32_t nch = (int32_t)W(p, b), core = (int32_t)W(p, b + 4);
        if (core < 0 || core >= 2 || nch < 0) fault(p, 0x408, "PSM_Create: illegal core number or channel count (the module stops)");
        if (nch > 2) fault(p, 0x408, "IOPRNA: more than 2 channels (overflows the module's object)");
        Ps2CriRna* r = &x->rna[i];
        memset(r, 0, sizeof *r);
        r->nch = nch;
        r->core = core;
        r->tap[0] = r->tap[1] = -1;
        for (int32_t c = 0; c < nch; ++c) {
            r->sj[c] = W(p, b + 8 + 4u * (uint32_t)c);
            if (!r->sj[c]) fault(p, 0x408, "PSM_Create: NULL SJ (the module stops)");
            (void)sj_of(p, r->sj[c]);
        }
        /* per channel: PSMSLT_Create, PSMTBF_Create, SJRBF_Create(buffer, 0x400, 0) */
        for (int32_t c = 0; c < nch; ++c) {
            r->slot_sj[c] = sj_create(p, PS2_CRI_SJ_RBF, x->slot_ring + ((uint32_t)i * 2u + (uint32_t)c) * PS2_CRI_SLOT_RING, PS2_CRI_SLOT_RING, 0);
            if (!r->slot_sj[c]) fault(p, 0x408, "PSM_Create: SJRBF pool full (the module stops)");
        }
        /* PSM_SetMix(psm, spucore): one mixer input per channel (PSMMIX_AllocTap: first free) */
        for (int32_t c = 0; c < nch; ++c) {
            int t = 0;
            while (t < PS2_CRI_TAPS && x->psm.tap_sj[t]) ++t;
            if (t == PS2_CRI_TAPS) { /* no room: the inputs taken are freed (PSMMIX_FreeTap) */
                for (int32_t k = 0; k < c; ++k) { x->psm.tap_sj[r->tap[k]] = 0; r->tap[k] = -1; }
                break;
            }
            x->psm.tap_sj[t] = r->slot_sj[c];
            r->tap[c] = t;
        }
        r->used = 1;
        psm_set_numchan(p, r, nch);                 /* PSM_SetNumChan(psm, nch) */
        for (int32_t c = 0; c < nch; ++c) psm_set_vol(p, r, c, 0xff);
        r->sfreq = PS2_CRI_RATE;                    /* PSM_SetSfreq(psm, 48000) */
        SW(p, b, x->base + rna_area(x) + (uint32_t)i * SZ_RNA);
        return;
    }
    case 9: rna_free(p, rna_of(p, W(p, b))); return; /* ioprna_destroy_rmt -> PSM_Destroy */
    case 10:                                      /* ioprna_reinit_rmt: DTX_Open(1) + callbacks */
        if (x->version >= 8) /* PSM_ReinitSj(count, buffer, size): the rings move (ours are our own), live objects are made again */
            for (int32_t i = 0; i < (int32_t)W(p, b) && i < x->rna_max; ++i)
                if (x->rna[i].used) fault(p, 0x40a, "PSM_ReinitSj with a live IOPRNA object");
        x->dtx[1].cb = 2;
        return;
    /* from 8.92 on: 11 restore, 12 init, 13 finish the sound output, 14 / 15 Dolby Digital */
    case 12: return;                              /* PSM_Init: started already, one more user counted */
    case 11: fault(p, 0x40b, "CRI: sound output restarted on another core (not implemented yet)");
    case 13: fault(p, 0x40d, "CRI: sound output stopped (not implemented yet)");
    case 14: case 15: fault(p, 0x400 + fn, "CRI: Dolby Digital output (not implemented)");
    default: return;
    }
}
static void rna_from_ee(Ps2Iop* p, uint32_t buf) { /* ioprna_rcvcbf */
    int32_t n = (int32_t)W(p, buf);
    for (int32_t i = 0; i < n; ++i) {
        const uint8_t* q = ps2_iop_mem(p, buf + 0x10u + 16u * (uint32_t)i, 16);
        uint16_t type = (uint16_t)(q[0] | q[1] << 8);
        Ps2CriRna* r = rna_of(p, rd(q + 4));
        int32_t arg = (int32_t)rd(q + 8);
        ++p->cri->records_in;
        switch (type) {
        case 0: psm_start(p, r, 0x400); break;
        case 1: psm_stop(r); break;
        case 2: if (arg == 1) psm_start(p, r, 0x402); else psm_stop(r); break;
        case 3: psm_set_numchan(p, r, arg); break;
        case 4: r->sfreq = arg; break;              /* PSM_SetSfreq: every slot's RCV input rate */
        case 5: for (int32_t c = 0; c < r->nch; ++c) psm_set_vol(p, r, c, (int32_t)rd(q + 12)); break;
        case 8: r->discard = q[8]; break;
        case 9: if (p->cri->version >= 8) psm_set_pan(p, r, arg, (int32_t)rd(q + 12)); break;
        case 10: /* PSM_SetMix(core 0 if arg is 1, else core 1) */
            if (p->cri->version >= 8 && (arg == 1 ? 0 : 1) != p->cri->spucore) fault(p, 0x400, "PSM_SetMix to the other core (not implemented yet)");
            break;
        default: break; /* 6, 7 and above: nothing in the module (nor 9, 10 in 7.71) */
        }
    }
}
static void rna_exec(Ps2Iop* p, Ps2CriRna* r) { /* IOPRNA_ExecHndl: discard mode gives all data back */
    if (r->discard != 1) return;
    int32_t empty;
    do {
        empty = 0;
        for (int32_t c = 0; c < r->nch; ++c) {
            Ps2CriSj* s = sj_of(p, r->sj[c]);
            Chunk k = sj_get(p, s, 1, 0x7fffffff);
            if (k.len > 0) sj_put(p, s, 0, k);
            else ++empty;
        }
    } while (empty != r->nch);
}

/* ---- DTX: DTX_Create / DTX_ExecHndl / dtx_rpc_func ------------------------------ */
static uint32_t dtx_create(Ps2Iop* p, int32_t id, uint32_t eewk, uint32_t iopwk, uint32_t wklen) {
    if (eewk & 63u) return 0; /* "eewk is not alignment 64 byte" */
    if (iopwk & 31u) return 0;
    if (wklen & 63u) return 0;
    if (id < 0 || id >= PS2_CRI_DTX) return 0;
    Ps2CriDtx* d = &p->cri->dtx[id];
    if (d->used) return 0;
    if (wklen < 0x40u) fault(p, 2, "DTX_Create: work buffer smaller than its 64-byte trailer");
    d->seq = 0;
    d->eewk = eewk;
    d->iopwk = iopwk;
    d->wklen = wklen;
    memset(ps2_iop_mem(p, iopwk, wklen), 0, wklen);
    d->waiting = 1;
    d->used = 1;
    return p->cri->base + H_DTX + (uint32_t)id * SZ_DTX;
}
static void dtx_exec(Ps2Iop* p, Ps2CriDtx* d) {
    uint32_t seqa = d->iopwk + d->wklen - 4u;
    if (d->waiting) {
        int32_t s = (int32_t)W(p, seqa);
        if (d->seq < s) { /* the EE has written its buffer */
            if (d->cb == 1) sjx_from_ee(p, d->iopwk);
            else if (d->cb == 2) rna_from_ee(p, d->iopwk);
            d->seq = s;
            d->waiting = 0;
            ++p->cri->from_ee;
        }
    }
    if (!d->waiting) {
        if (d->cb == 1) sjx_to_ee(p, d->iopwk);
        else if (d->cb == 2) SW(p, d->iopwk, 0); /* ioprna_sndcbf: no record */
        ++d->seq;
        SW(p, seqa, (uint32_t)d->seq);
        memcpy(ps2_iop_ee_mem(p, d->eewk, d->wklen), ps2_iop_mem(p, d->iopwk, d->wklen), d->wklen); /* sceSifSetDma iopwk -> eewk */
        d->waiting = 1;
        ++p->cri->to_ee;
    }
}

uint32_t ps2_iop_cri_call(Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize) {
    Ps2IopCri* x = p->cri;
    (void)ssize;
    ps2_iop_cri_audio(p);
    ++x->calls;
    if (fno == 2) {
        SW(p, buf, dtx_create(p, (int32_t)W(p, buf), W(p, buf + 4), W(p, buf + 8), W(p, buf + 12)));
    } else if (fno == 3) { /* DTX_Destroy: the whole slot is cleared, callbacks included */
        uint32_t h = W(p, buf), o = h - x->base;
        if (h < x->base || o >= PS2_CRI_DTX * SZ_DTX || o % SZ_DTX) fault(p, fno, "DTX handle unknown");
        memset(&x->dtx[o / SZ_DTX], 0, sizeof x->dtx[0]);
    } else if (fno >= 0x400 && fno < 0x440) {
        uint32_t fn = fno - 0x400;
        if (fn <= 3) sjx(p, fn, buf);
        else if (fn >= 8 && fn <= (x->version >= 8 ? 15u : 10u)) rna(p, fn, buf);
        else if (fn >= 0x20 && fn <= 0x2a) sjrmt(p, fn, buf);
        else ++x->ignored_calls; /* no function registered: the module does nothing */
    } else {
        ++x->ignored_calls; /* other function numbers: nothing in the module */
    }
    return buf;
}

void ps2_iop_cri_tick(Ps2Iop* p) { /* iop_main_proc: ADXI_ExecServer, then WaitVblankEnd */
    Ps2IopCri* x = p->cri;
    ps2_iop_cri_audio(p);
    ++x->ticks;
    for (int i = 0; i < PS2_CRI_RNA; ++i)
        if (x->rna[i].used) rna_exec(p, &x->rna[i]);
    for (int i = 0; i < PS2_CRI_DTX; ++i)
        if (x->dtx[i].used) dtx_exec(p, &x->dtx[i]);
}

static int32_t arg_int(const char* s, const char* key, int32_t def) {
    size_t n = strlen(key);
    if (strncmp(s, key, n) || s[n] < '0' || s[n] > '9') return def;
    return (int32_t)strtol(s + n, NULL, 10);
}

int32_t ps2_iop_cri_version(const uint8_t* irx, uint32_t size) {
    static const char tag[] = "CRI ADX Driver Ver.";
    const uint32_t n = sizeof tag - 1;
    for (uint32_t i = 0; i + n + 2 <= size; ++i)
        if (!memcmp(irx + i, tag, n) && irx[i + n] >= '0' && irx[i + n] <= '9' && irx[i + n + 1] == '.') return irx[i + n] - '0';
    return 7;
}
uint32_t ps2_iop_cri_sid(const Ps2Iop* p) { return p->cri && p->cri->version >= 8 ? PS2_CRI_SID8 : PS2_CRI_SID; }

int ps2_iop_cri_start(Ps2Iop* p, const char* args, uint32_t nargs) { return ps2_iop_cri_start_version(p, args, nargs, 7); }
int ps2_iop_cri_start_version(Ps2Iop* p, const char* args, uint32_t nargs, int32_t version) {
    Ps2IopCri* x = calloc(1, sizeof *x);
    if (!x) ps2_iop_fault(p, PS2_CRI_SID, 0, "out of host memory");
    free(p->cri);
    p->cri = x;
    x->version = version;
    x->rna_max = version >= 8 ? PS2_CRI_RNA : PS2_CRI_RNA7;
    x->base = ps2_iop_static(p, H_SIZE);
    x->thpri = 0x27;
    x->spucore = 0;
    for (uint32_t i = 0; i < nargs;) { /* start(): "thpri=N", "spucore=0|1" */
        const char* s = args + i;
        size_t n = 0;
        while (n < nargs - i && s[n]) ++n;
        char a[64] = {0};
        memcpy(a, s, n < sizeof a - 1 ? n : sizeof a - 1);
        x->thpri = arg_int(a, "thpri=", x->thpri);
        int32_t core = arg_int(a, "spucore=", -1);
        if (core == 0 || core == 1) x->spucore = core;
        i += (uint32_t)n + 1;
    }
    /* ADXI_Init: SJX_Init and IOPRNA_Init open their DTX channels at start */
    x->dtx[0].cb = 1;
    x->dtx[1].cb = 2;
    x->last_vblank = p->k->vblank_count;
    /* PSM_Init: both cores' outputs and mixers made, PSMOUT_Start of core
     * spucore: the buffer zeroed, all 8 blocks queued as data, transfer of
     * half 0 starting now. The slot rings live in an IOP area of their own. */
    x->slot_ring = ps2_iop_static(p, (uint32_t)x->rna_max * 2u * PS2_CRI_SLOT_RING);
    for (int side = 0; side < 2; ++side)
        for (int b = side; b < PS2_CRI_BLOCKS; b += 2) q_push(&x->psm, side, 1, b);
    x->psm.period = (uint64_t)PS2_EE_HZ * PS2_CRI_HALF / PS2_CRI_RATE;
    x->psm.next_half = p->c->clock + x->psm.period;
    return 1;
}
