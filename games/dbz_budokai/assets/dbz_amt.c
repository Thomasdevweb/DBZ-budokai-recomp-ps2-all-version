/* FR : Textures #AMT du jeu : vérification des en-têtes, décodage (palettes CSM1), nom de pack, recherche (DEC-102). */
/* See dbz_amt.h. Inputs are files of the disc: every offset and size is
 * checked before use. */
#include "dbz_budokai/assets/dbz_amt.h"

#include <string.h>

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t rd16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }

static int in(size_t size, uint64_t off, uint64_t n) { return off <= size && n <= size - off; }

static int header(const uint8_t* data, size_t size, uint32_t* count) {
    if (size < 0x24 || memcmp(data, "#AMT", 4) != 0) return 0;
    uint32_t n = rd32(data + 0x10);
    if (n == 0 || n > DBZ_AMT_MAX_TEXTURES || !in(size, 0x20, 4ull * n)) return 0;
    *count = n;
    return 1;
}

int dbz_amt_texture(const uint8_t* data, size_t size, uint32_t i, DbzAmtTex* t) {
    uint32_t n;
    if (!header(data, size, &n) || i >= n) return 0;
    uint32_t e = rd32(data + 0x20 + 4 * (size_t)i);
    if (e == 0 || !in(size, e, 0x30)) return 0;
    const uint8_t* h = data + e;
    memset(t, 0, sizeof *t);
    t->psm = rd32(h + 0x08);
    t->tw = rd16(h + 0x0c);
    t->th = rd16(h + 0x0e);
    t->w = rd16(h + 0x10);
    t->h = rd16(h + 0x12);
    t->pix = rd32(h + 0x14) + 0x20u;
    t->pix_size = rd32(h + 0x18);
    t->pal = rd32(h + 0x24) + 0x20u;
    t->pal_size = rd32(h + 0x28);
    if (!t->w || !t->h || t->w > DBZ_AMT_MAX_SIDE || t->h > DBZ_AMT_MAX_SIDE || t->tw > 10 || t->th > 10) return 0;
    if ((1u << t->tw) < t->w || (1u << t->th) < t->h) return 0;
    if (rd32(h + 0x14) > 0xffffffdfu || rd32(h + 0x24) > 0xffffffdfu) return 0;
    uint64_t px = (uint64_t)t->w * t->h;
    switch (t->psm) {
    case DBZ_PSMT8: if (t->pix_size != px || t->pal_size != 0x400) return 0; break;
    case DBZ_PSMT4: if (t->pix_size != (px + 1) / 2 || t->pal_size != 0x40) return 0; break;
    case DBZ_PSMCT32: if (t->pix_size != px * 4) return 0; t->pal = t->pal_size = 0; break;
    default: return 0;
    }
    if (!in(size, t->pix, t->pix_size)) return 0;
    if (t->pal_size && !in(size, t->pal, t->pal_size)) return 0;
    return 1;
}

int dbz_amt_check(const uint8_t* data, size_t size, uint32_t* count) {
    uint32_t n;
    if (!header(data, size, &n)) return 0;
    uint32_t valid = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t e = rd32(data + 0x20 + 4 * (size_t)i);
        DbzAmtTex t;
        if (e == 0) continue;
        if (!dbz_amt_texture(data, size, i, &t)) return 0;
        ++valid;
    }
    if (!valid) return 0;
    *count = n;
    return 1;
}

/* CSM1: 256-colour palettes are stored with entries 8-15 and 16-23 of each
 * group of 32 swapped */
static uint32_t csm1(uint32_t i) { return (i & 0xe7u) | (i & 8u) << 1 | (i & 0x10u) >> 1; }

int dbz_amt_decode(const uint8_t* data, size_t size, const DbzAmtTex* t, uint8_t* rgba, int gs_alpha) {
    if (!in(size, t->pix, t->pix_size) || (t->pal_size && !in(size, t->pal, t->pal_size))) return 0;
    const uint8_t* px = data + t->pix;
    const uint8_t* pal = t->pal_size ? data + t->pal : NULL;
    size_t n = (size_t)t->w * t->h;
    for (size_t p = 0; p < n; ++p) {
        const uint8_t* c;
        if (t->psm == DBZ_PSMT8) c = pal + 4 * csm1(px[p]);
        else if (t->psm == DBZ_PSMT4) c = pal + 4 * (p & 1 ? px[p / 2] >> 4 : px[p / 2] & 15u);
        else if (t->psm == DBZ_PSMCT32) c = px + 4 * p;
        else return 0;
        uint8_t* o = rgba + 4 * p;
        o[0] = c[0];
        o[1] = c[1];
        o[2] = c[2];
        o[3] = gs_alpha ? c[3] : (uint8_t)(c[3] >= 0x80 ? 255 : c[3] * 2);
    }
    return 1;
}

uint64_t dbz_amt_pack_name(const uint8_t* data, size_t size, const DbzAmtTex* t) {
    if (t->w != 1u << t->tw || t->h != 1u << t->th) return 0;
    /* ps2_texpack_hash: FNV-1a 64 over w, h (16-bit LE) then RGBA, GS alpha */
    uint64_t x = 14695981039346656037ull;
    const uint8_t head[4] = {(uint8_t)t->w, (uint8_t)(t->w >> 8), (uint8_t)t->h, (uint8_t)(t->h >> 8)};
    for (int i = 0; i < 4; ++i) x = (x ^ head[i]) * 1099511628211ull;
    uint8_t row[DBZ_AMT_MAX_SIDE * 4];
    DbzAmtTex r = *t;
    r.h = 1;
    for (uint32_t y = 0; y < t->h; ++y) {
        /* one row at a time: the row's pixels start at a byte boundary for
         * T8 / CT32, and for T4 when the width is even (a power of two >= 2) */
        size_t bpr = t->psm == DBZ_PSMT8 ? t->w : t->psm == DBZ_PSMT4 ? (t->w + 1) / 2 : (size_t)t->w * 4;
        if (t->psm == DBZ_PSMT4 && (t->w & 1)) return 0;
        r.pix = t->pix + (uint32_t)(bpr * y);
        r.pix_size = (uint32_t)bpr;
        if (!dbz_amt_decode(data, size, &r, row, 1)) return 0;
        for (size_t i = 0; i < (size_t)t->w * 4; ++i) x = (x ^ row[i]) * 1099511628211ull;
    }
    return x;
}

uint32_t dbz_amt_find(const uint8_t* data, size_t size, uint32_t* offsets, uint32_t max) {
    uint32_t n = 0;
    size_t skip_to = 0;
    for (size_t o = 0; o + 0x24 <= size; o += 16) {
        if (o < skip_to || data[o] != '#' || memcmp(data + o, "#AMT", 4) != 0) continue;
        uint32_t cnt;
        if (!dbz_amt_check(data + o, size - o, &cnt)) continue;
        if (n < max) offsets[n] = (uint32_t)o;
        ++n;
        /* the archive's extent: up to its last texture's data */
        size_t end = 0;
        for (uint32_t i = 0; i < cnt; ++i) {
            DbzAmtTex t;
            if (!dbz_amt_texture(data + o, size - o, i, &t)) continue;
            size_t e1 = (size_t)t.pix + t.pix_size, e2 = (size_t)t.pal + t.pal_size;
            end = e1 > end ? e1 : end;
            end = e2 > end ? e2 : end;
        }
        skip_to = o + end;
    }
    return n;
}
