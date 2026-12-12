/* FR : Encodeur et décodeur FLAC (prédicteurs fixes 0 à 4, Rice partitionné, décodage complet avec LPC), bornés. */
#include "flac_codec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FLAC_BLOCK 4096u
#define MAX_PO 8u
#define MAX_K 14u

/* ---------- CRC ---------- */
static uint8_t crc8(const uint8_t* p, size_t n) {
    uint8_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int b = 0; b < 8; ++b) c = (uint8_t)((c & 0x80) ? (c << 1) ^ 0x07 : c << 1);
    }
    return c;
}
static uint16_t crc16(const uint8_t* p, size_t n) {
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= (uint16_t)(p[i] << 8);
        for (int b = 0; b < 8; ++b) c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x8005 : c << 1);
    }
    return c;
}

/* ---------- bit writer ---------- */
typedef struct {
    uint8_t* p;
    size_t cap, len;
    uint64_t acc;
    unsigned nacc;
    int oom;
} BW;

static void bw_byte(BW* b, uint8_t v) {
    if (b->len == b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 65536;
        uint8_t* q = (uint8_t*)realloc(b->p, nc);
        if (!q) {
            b->oom = 1;
            return;
        }
        b->p = q;
        b->cap = nc;
    }
    b->p[b->len++] = v;
}
static void bw_put(BW* b, uint32_t v, unsigned n) {
    if (!n) return;
    uint64_t mask = n >= 32 ? 0xFFFFFFFFull : ((1ull << n) - 1);
    b->acc = (b->acc << n) | ((uint64_t)v & mask);
    b->nacc += n;
    while (b->nacc >= 8) {
        b->nacc -= 8;
        bw_byte(b, (uint8_t)(b->acc >> b->nacc));
    }
}
static void bw_zeros(BW* b, uint32_t n) {
    while (n >= 24) {
        bw_put(b, 0, 24);
        n -= 24;
    }
    bw_put(b, 0, n);
}
static void bw_align(BW* b) {
    if (b->nacc) bw_put(b, 0, 8 - b->nacc);
}

/* ---------- encoder ---------- */
typedef struct {
    int type; /* 0 constant, 1 verbatim, 2 fixed */
    unsigned order, po;
    uint8_t k[1u << MAX_PO];
    uint64_t bits;
} SubChoice;

static uint32_t fold(int32_t v) { return ((uint32_t)v << 1) ^ (uint32_t)(v >> 31); }

static void fixed_residual(const int32_t* x, uint32_t n, unsigned order, int32_t* e) {
    for (uint32_t i = order; i < n; ++i) {
        int64_t r;
        switch (order) {
        case 0: r = x[i]; break;
        case 1: r = (int64_t)x[i] - x[i - 1]; break;
        case 2: r = (int64_t)x[i] - 2 * (int64_t)x[i - 1] + x[i - 2]; break;
        case 3: r = (int64_t)x[i] - 3 * (int64_t)x[i - 1] + 3 * (int64_t)x[i - 2] - x[i - 3]; break;
        default: r = (int64_t)x[i] - 4 * (int64_t)x[i - 1] + 6 * (int64_t)x[i - 2] - 4 * (int64_t)x[i - 3] + x[i - 4]; break;
        }
        e[i] = (int32_t)r;
    }
}

/* Best partition order and Rice parameters for residual e[order..n). */
static uint64_t rice_choose(const int32_t* e, uint32_t n, unsigned order, unsigned* po_out, uint8_t* k_out) {
    unsigned maxpo = 0;
    while (maxpo < MAX_PO && (n % (1u << (maxpo + 1))) == 0 && (n >> (maxpo + 1)) > order) ++maxpo;
    const unsigned parts = 1u << maxpo;
    const uint32_t ps = n >> maxpo;
    static const unsigned NK = MAX_K + 1;
    uint64_t cost[(1u << MAX_PO) * (MAX_K + 1)];
    for (unsigned p = 0; p < parts; ++p) {
        uint64_t* c = cost + p * NK;
        uint32_t lo = p * ps, hi = lo + ps;
        if (lo < order) lo = order;
        uint64_t cnt = hi - lo;
        for (unsigned k = 0; k < NK; ++k) c[k] = cnt * (1 + k);
        for (uint32_t i = lo; i < hi; ++i) {
            uint32_t u = fold(e[i]);
            for (unsigned k = 0; k < NK; ++k) c[k] += u >> k;
        }
    }
    uint64_t best = UINT64_MAX;
    for (int po = (int)maxpo; po >= 0; --po) {
        unsigned np = 1u << po, merge = 1u << (maxpo - (unsigned)po);
        uint64_t total = 6; /* method + partition order */
        uint8_t ks[1u << MAX_PO];
        for (unsigned p = 0; p < np; ++p) {
            uint64_t bk = UINT64_MAX;
            for (unsigned k = 0; k < NK; ++k) {
                uint64_t s = 0;
                for (unsigned m = 0; m < merge; ++m) s += cost[(p * merge + m) * NK + k];
                if (s < bk) {
                    bk = s;
                    ks[p] = (uint8_t)k;
                }
            }
            total += 4 + bk;
        }
        if (total < best) {
            best = total;
            *po_out = (unsigned)po;
            memcpy(k_out, ks, np);
        }
    }
    return best;
}

static void analyze(const int32_t* x, uint32_t n, unsigned bps, int32_t* e, SubChoice* s) {
    int constant = 1;
    for (uint32_t i = 1; i < n && constant; ++i) constant = x[i] == x[0];
    if (constant) {
        s->type = 0;
        s->bits = 8 + bps;
        return;
    }
    s->type = 1;
    s->bits = 8 + (uint64_t)n * bps;
    unsigned maxorder = n > 4 ? 4 : n - 1;
    /* order by the sum of absolute residuals, then exact Rice cost */
    uint64_t bestsum = UINT64_MAX;
    unsigned order = 0;
    for (unsigned o = 0; o <= maxorder; ++o) {
        fixed_residual(x, n, o, e);
        uint64_t sum = 0;
        for (uint32_t i = o; i < n; ++i) sum += (uint64_t)(e[i] < 0 ? -(int64_t)e[i] : e[i]);
        if (sum < bestsum) {
            bestsum = sum;
            order = o;
        }
    }
    fixed_residual(x, n, order, e);
    unsigned po = 0;
    uint8_t ks[1u << MAX_PO];
    uint64_t rb = rice_choose(e, n, order, &po, ks);
    uint64_t bits = 8 + (uint64_t)order * bps + rb;
    if (bits < s->bits) {
        s->type = 2;
        s->order = order;
        s->po = po;
        memcpy(s->k, ks, 1u << po);
        s->bits = bits;
    }
}

static void write_sub(BW* b, const int32_t* x, uint32_t n, unsigned bps, const SubChoice* s, int32_t* e) {
    if (s->type == 0) {
        bw_put(b, 0x00, 8);
        bw_put(b, (uint32_t)x[0], bps);
        return;
    }
    if (s->type == 1) {
        bw_put(b, 0x02, 8); /* 0 000001 0 */
        for (uint32_t i = 0; i < n; ++i) bw_put(b, (uint32_t)x[i], bps);
        return;
    }
    bw_put(b, (0x08u | s->order) << 1, 8);
    for (unsigned i = 0; i < s->order; ++i) bw_put(b, (uint32_t)x[i], bps);
    fixed_residual(x, n, s->order, e);
    bw_put(b, 0, 2); /* Rice, 4-bit parameters */
    bw_put(b, s->po, 4);
    uint32_t ps = n >> s->po;
    for (unsigned p = 0; p < (1u << s->po); ++p) {
        unsigned k = s->k[p];
        bw_put(b, k, 4);
        uint32_t lo = p * ps, hi = lo + ps;
        if (lo < s->order) lo = s->order;
        for (uint32_t i = lo; i < hi; ++i) {
            uint32_t u = fold(e[i]);
            bw_zeros(b, u >> k);
            bw_put(b, 1, 1);
            bw_put(b, u, k);
        }
    }
}

static void put_utf8(BW* b, uint32_t v) {
    if (v < 0x80) {
        bw_put(b, v, 8);
        return;
    }
    int len = v < 0x800 ? 2 : v < 0x10000 ? 3 : v < 0x200000 ? 4 : v < 0x4000000 ? 5 : 6;
    uint32_t first = (0xFF00u >> len) & 0xFF;
    bw_put(b, first | (v >> (6 * (len - 1))), 8);
    for (int i = len - 2; i >= 0; --i) bw_put(b, 0x80u | ((v >> (6 * i)) & 0x3F), 8);
}

static unsigned rate_code(uint32_t r, uint32_t* extra, unsigned* extra_bits) {
    static const uint32_t std[] = {0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
    *extra_bits = 0;
    for (unsigned i = 1; i < 12; ++i)
        if (std[i] == r) return i;
    if (r % 1000 == 0 && r / 1000 <= 255) {
        *extra = r / 1000;
        *extra_bits = 8;
        return 12;
    }
    if (r <= 65535) {
        *extra = r;
        *extra_bits = 16;
        return 13;
    }
    if (r % 10 == 0 && r / 10 <= 65535) {
        *extra = r / 10;
        *extra_bits = 16;
        return 14;
    }
    return 0; /* from STREAMINFO */
}

static void put_le32(BW* b, uint32_t v) {
    for (int i = 0; i < 4; ++i) bw_put(b, (v >> (8 * i)) & 0xFF, 8);
}

int flac_encode(const MediaPcm* a, uint8_t** out, size_t* out_size) {
    *out = NULL;
    *out_size = 0;
    if (!a || !a->pcm || a->channels < 1 || a->channels > 8 || a->rate < 1 || a->rate > 655350) return -1;
    const uint32_t ch = a->channels, total = a->frames;
    BW b = {0};
    /* header and STREAMINFO (frame sizes and MD5 patched at the end) */
    bw_put(&b, 0x664C6143u, 32); /* "fLaC" */
    int comment = a->loop && a->loop_end > a->loop_start;
    bw_put(&b, comment ? 0 : 0x80, 8);
    bw_put(&b, 34, 24);
    size_t si = b.len;
    uint32_t bs_max = total < FLAC_BLOCK && total >= 16 ? total : FLAC_BLOCK;
    bw_put(&b, bs_max, 16);
    bw_put(&b, bs_max, 16);
    bw_put(&b, 0, 24);
    bw_put(&b, 0, 24);
    bw_put(&b, a->rate, 20);
    bw_put(&b, ch - 1, 3);
    bw_put(&b, 15, 5);
    bw_put(&b, 0, 4); /* total samples, high 4 of 36 bits */
    bw_put(&b, total, 32);
    for (int i = 0; i < 16; ++i) bw_put(&b, 0, 8);
    if (comment) {
        char t1[48], t2[48];
        const char* vendor = "DBZ Studio";
        int n1 = snprintf(t1, sizeof t1, "LOOPSTART=%u", a->loop_start);
        int n2 = snprintf(t2, sizeof t2, "LOOPLENGTH=%u", a->loop_end - a->loop_start);
        uint32_t len = (uint32_t)(4 + strlen(vendor) + 4 + 4 + (size_t)n1 + 4 + (size_t)n2);
        bw_put(&b, 0x80 | 4, 8);
        bw_put(&b, len, 24);
        put_le32(&b, (uint32_t)strlen(vendor));
        for (const char* c = vendor; *c; ++c) bw_put(&b, (uint8_t)*c, 8);
        put_le32(&b, 2);
        put_le32(&b, (uint32_t)n1);
        for (int i = 0; i < n1; ++i) bw_put(&b, (uint8_t)t1[i], 8);
        put_le32(&b, (uint32_t)n2);
        for (int i = 0; i < n2; ++i) bw_put(&b, (uint8_t)t2[i], 8);
    }
    int32_t* sig = (int32_t*)malloc(sizeof(int32_t) * FLAC_BLOCK * (ch + 2));
    int32_t* e = (int32_t*)malloc(sizeof(int32_t) * FLAC_BLOCK);
    if (!sig || !e) {
        free(sig);
        free(e);
        free(b.p);
        return -1;
    }
    uint32_t rextra = 0;
    unsigned rbits = 0, rcode = rate_code(a->rate, &rextra, &rbits);
    uint32_t fmin = UINT32_MAX, fmax = 0;
    MediaMd5 md5;
    media_md5_init(&md5);
    for (uint32_t first = 0, fn = 0; first < total; first += FLAC_BLOCK, ++fn) {
        uint32_t n = total - first < FLAC_BLOCK ? total - first : FLAC_BLOCK;
        for (uint32_t c = 0; c < ch; ++c)
            for (uint32_t i = 0; i < n; ++i) sig[c * FLAC_BLOCK + i] = a->pcm[(size_t)(first + i) * ch + c];
        for (uint32_t i = 0; i < n * ch; ++i) {
            uint8_t le[2] = {(uint8_t)a->pcm[(size_t)first * ch + i], (uint8_t)((uint16_t)a->pcm[(size_t)first * ch + i] >> 8)};
            media_md5_update(&md5, le, 2);
        }
        /* channel decorrelation (stereo) */
        unsigned assign = ch - 1;
        SubChoice sc[8], ss, sm;
        for (uint32_t c = 0; c < ch; ++c) analyze(sig + c * FLAC_BLOCK, n, 16, e, &sc[c]);
        int32_t *side = sig + ch * FLAC_BLOCK, *mid = sig + (ch + 1) * FLAC_BLOCK;
        if (ch == 2) {
            for (uint32_t i = 0; i < n; ++i) {
                int32_t l = sig[i], r = sig[FLAC_BLOCK + i];
                side[i] = l - r;
                mid[i] = (l + r) >> 1;
            }
            analyze(side, n, 17, e, &ss);
            analyze(mid, n, 16, e, &sm);
            uint64_t lr = sc[0].bits + sc[1].bits, ls = sc[0].bits + ss.bits, rs = ss.bits + sc[1].bits, ms = sm.bits + ss.bits;
            uint64_t m = lr;
            if (ls < m) m = ls, assign = 8;
            if (rs < m) m = rs, assign = 9;
            if (ms < m) m = ms, assign = 10;
        }
        size_t start = b.len;
        bw_put(&b, 0xFFF8, 16);
        bw_put(&b, 7, 4); /* block size - 1 in 16 bits */
        bw_put(&b, rcode, 4);
        bw_put(&b, assign, 4);
        bw_put(&b, 4, 3); /* 16 bits */
        bw_put(&b, 0, 1);
        put_utf8(&b, fn);
        bw_put(&b, n - 1, 16);
        if (rbits) bw_put(&b, rextra, rbits);
        if (!b.oom) bw_put(&b, crc8(b.p + start, b.len - start), 8);
        if (assign == 8) {
            write_sub(&b, sig, n, 16, &sc[0], e);
            write_sub(&b, side, n, 17, &ss, e);
        } else if (assign == 9) {
            write_sub(&b, side, n, 17, &ss, e);
            write_sub(&b, sig + FLAC_BLOCK, n, 16, &sc[1], e);
        } else if (assign == 10) {
            write_sub(&b, mid, n, 16, &sm, e);
            write_sub(&b, side, n, 17, &ss, e);
        } else {
            for (uint32_t c = 0; c < ch; ++c) write_sub(&b, sig + c * FLAC_BLOCK, n, 16, &sc[c], e);
        }
        bw_align(&b);
        if (b.oom) break;
        uint16_t crc = crc16(b.p + start, b.len - start);
        bw_put(&b, crc >> 8, 8);
        bw_put(&b, crc & 0xFF, 8);
        uint32_t fsz = (uint32_t)(b.len - start);
        if (fsz < fmin) fmin = fsz;
        if (fsz > fmax) fmax = fsz;
    }
    free(sig);
    free(e);
    if (b.oom) {
        free(b.p);
        return -1;
    }
    if (fmin == UINT32_MAX) fmin = 0;
    uint8_t* s = b.p + si;
    s[4] = (uint8_t)(fmin >> 16), s[5] = (uint8_t)(fmin >> 8), s[6] = (uint8_t)fmin;
    s[7] = (uint8_t)(fmax >> 16), s[8] = (uint8_t)(fmax >> 8), s[9] = (uint8_t)fmax;
    media_md5_final(&md5, s + 18);
    *out = b.p;
    *out_size = b.len;
    return 0;
}

/* ---------- decoder ---------- */
typedef struct {
    const uint8_t* p;
    size_t n;    /* bytes */
    uint64_t pos; /* bits */
    int err;
} BR;

static uint32_t br_get(BR* r, unsigned n) {
    if (!n) return 0;
    if (r->pos + n > (uint64_t)r->n * 8) {
        r->err = 1;
        r->pos = (uint64_t)r->n * 8;
        return 0;
    }
    uint64_t v = 0;
    size_t byte = (size_t)(r->pos >> 3);
    unsigned skip = (unsigned)(r->pos & 7);
    unsigned need = (skip + n + 7) / 8;
    for (unsigned i = 0; i < need; ++i) v = (v << 8) | r->p[byte + i];
    v >>= need * 8 - skip - n;
    r->pos += n;
    return (uint32_t)(v & (n >= 32 ? 0xFFFFFFFFull : ((1ull << n) - 1)));
}
static int32_t br_sget(BR* r, unsigned n) {
    if (!n) return 0;
    uint32_t v = br_get(r, n);
    if (n < 32 && (v >> (n - 1)) & 1) v |= ~0u << n;
    return (int32_t)v;
}
static uint32_t br_unary(BR* r) {
    uint32_t q = 0;
    for (;;) {
        if (r->pos >= (uint64_t)r->n * 8) {
            r->err = 1;
            return 0;
        }
        size_t byte = (size_t)(r->pos >> 3);
        unsigned skip = (unsigned)(r->pos & 7);
        uint8_t b = (uint8_t)(r->p[byte] << skip);
        if (b == 0) {
            q += 8 - skip;
            r->pos += 8 - skip;
            if (q > (1u << 30)) {
                r->err = 1;
                return 0;
            }
            continue;
        }
        unsigned lead = 0;
        while (!(b & 0x80)) {
            b = (uint8_t)(b << 1);
            ++lead;
        }
        q += lead;
        r->pos += lead + 1;
        return q;
    }
}
static int br_utf8(BR* r, uint64_t* v) {
    uint32_t x = br_get(r, 8);
    int len;
    if (!(x & 0x80)) {
        *v = x;
        return 0;
    }
    if ((x & 0xE0) == 0xC0) len = 2, x &= 0x1F;
    else if ((x & 0xF0) == 0xE0) len = 3, x &= 0x0F;
    else if ((x & 0xF8) == 0xF0) len = 4, x &= 0x07;
    else if ((x & 0xFC) == 0xF8) len = 5, x &= 0x03;
    else if ((x & 0xFE) == 0xFC) len = 6, x &= 0x01;
    else if (x == 0xFE) len = 7, x = 0;
    else return -1;
    uint64_t val = x;
    for (int i = 1; i < len; ++i) {
        uint32_t c = br_get(r, 8);
        if ((c & 0xC0) != 0x80) return -1;
        val = (val << 6) | (c & 0x3F);
    }
    *v = val;
    return r->err ? -1 : 0;
}

static int decode_residual(BR* r, int32_t* out, uint32_t n, unsigned order) {
    unsigned method = br_get(r, 2);
    if (method > 1) return -1;
    unsigned pbits = method ? 5 : 4, esc = method ? 31 : 15;
    unsigned po = br_get(r, 4);
    uint32_t parts = 1u << po;
    if ((n % parts) != 0 || (n >> po) < order) return -1;
    uint32_t ps = n >> po, i = order;
    for (uint32_t p = 0; p < parts; ++p) {
        unsigned k = br_get(r, pbits);
        uint32_t end = (p + 1) * ps;
        if (k == esc) {
            unsigned raw = br_get(r, 5);
            for (; i < end; ++i) out[i] = br_sget(r, raw);
        } else {
            for (; i < end; ++i) {
                uint32_t q = br_unary(r);
                if (k < 32 && q > (0xFFFFFFFFu >> k)) return -1;
                uint32_t u = (q << k) | br_get(r, k);
                out[i] = (int32_t)(u >> 1) ^ -(int32_t)(u & 1);
            }
        }
        if (r->err) return -1;
    }
    return 0;
}

static int decode_subframe(BR* r, int32_t* x, uint32_t n, unsigned bps) {
    if (br_get(r, 1)) return -1;
    unsigned type = br_get(r, 6);
    unsigned wasted = 0;
    if (br_get(r, 1)) wasted = br_unary(r) + 1;
    if (wasted >= bps) return -1;
    bps -= wasted;
    if (type == 0) {
        int32_t v = br_sget(r, bps);
        for (uint32_t i = 0; i < n; ++i) x[i] = v;
    } else if (type == 1) {
        for (uint32_t i = 0; i < n; ++i) x[i] = br_sget(r, bps);
    } else if (type >= 8 && type <= 12) {
        unsigned order = type - 8;
        if (order > n) return -1;
        for (unsigned i = 0; i < order; ++i) x[i] = br_sget(r, bps);
        if (decode_residual(r, x, n, order)) return -1;
        for (uint32_t i = order; i < n; ++i) {
            int64_t p = 0;
            switch (order) {
            case 1: p = x[i - 1]; break;
            case 2: p = 2 * (int64_t)x[i - 1] - x[i - 2]; break;
            case 3: p = 3 * (int64_t)x[i - 1] - 3 * (int64_t)x[i - 2] + x[i - 3]; break;
            case 4: p = 4 * (int64_t)x[i - 1] - 6 * (int64_t)x[i - 2] + 4 * (int64_t)x[i - 3] - x[i - 4]; break;
            default: break;
            }
            x[i] = (int32_t)(x[i] + p);
        }
    } else if (type >= 32) {
        unsigned order = (type & 31) + 1;
        if (order > n) return -1;
        for (unsigned i = 0; i < order; ++i) x[i] = br_sget(r, bps);
        unsigned prec = br_get(r, 4) + 1;
        if (prec == 16) return -1;
        int32_t shift = br_sget(r, 5);
        if (shift < 0) return -1;
        int32_t coef[32];
        for (unsigned i = 0; i < order; ++i) coef[i] = br_sget(r, prec);
        if (decode_residual(r, x, n, order)) return -1;
        for (uint32_t i = order; i < n; ++i) {
            int64_t s = 0;
            for (unsigned j = 0; j < order; ++j) s += (int64_t)coef[j] * x[i - 1 - j];
            x[i] = (int32_t)(x[i] + (s >> shift));
        }
    } else {
        return -1;
    }
    if (wasted)
        for (uint32_t i = 0; i < n; ++i) x[i] = (int32_t)((uint32_t)x[i] << wasted);
    return r->err ? -1 : 0;
}

static int dfail(char* err, size_t n, const char* msg) {
    if (err && n) snprintf(err, n, "%s", msg);
    return -1;
}

int flac_decode(const uint8_t* d, size_t n, MediaPcm* out, int* md5_ok, char* err, size_t err_size) {
    memset(out, 0, sizeof *out);
    if (md5_ok) *md5_ok = 0;
    size_t pos = 0;
    if (n >= 10 && memcmp(d, "ID3", 3) == 0) /* ID3v2 tag before the stream */
        pos = 10 + ((size_t)(d[6] & 0x7F) << 21 | (size_t)(d[7] & 0x7F) << 14 | (size_t)(d[8] & 0x7F) << 7 | (d[9] & 0x7F));
    if (pos + 4 > n || memcmp(d + pos, "fLaC", 4) != 0) return dfail(err, err_size, "pas un fichier FLAC (signature fLaC absente)");
    pos += 4;
    int have_info = 0, last = 0;
    uint32_t rate = 0, ch = 0, bps = 0;
    uint64_t total = 0;
    uint8_t md5[16] = {0};
    int64_t loopstart = -1, looplen = -1;
    while (!last) {
        if (pos + 4 > n) return dfail(err, err_size, "FLAC : métadonnées tronquées");
        last = d[pos] >> 7;
        unsigned type = d[pos] & 0x7F;
        size_t len = (size_t)d[pos + 1] << 16 | (size_t)d[pos + 2] << 8 | d[pos + 3];
        pos += 4;
        if (len > n - pos) return dfail(err, err_size, "FLAC : métadonnées tronquées");
        const uint8_t* m = d + pos;
        if (type == 0 && len >= 34) {
            rate = (uint32_t)m[10] << 12 | (uint32_t)m[11] << 4 | m[12] >> 4;
            ch = ((m[12] >> 1) & 7) + 1u;
            bps = (((uint32_t)m[12] & 1) << 4 | m[13] >> 4) + 1u;
            total = (uint64_t)(m[13] & 0x0F) << 32 | (uint64_t)m[14] << 24 | (uint64_t)m[15] << 16 | (uint64_t)m[16] << 8 | m[17];
            memcpy(md5, m + 18, 16);
            have_info = 1;
        } else if (type == 4 && len >= 8) {
            size_t q = 4 + ((size_t)m[0] | (size_t)m[1] << 8 | (size_t)m[2] << 16 | (size_t)m[3] << 24);
            if (q + 4 <= len) {
                uint32_t count = (uint32_t)m[q] | (uint32_t)m[q + 1] << 8 | (uint32_t)m[q + 2] << 16 | (uint32_t)m[q + 3] << 24;
                q += 4;
                for (uint32_t i = 0; i < count && q + 4 <= len; ++i) {
                    size_t cl = (size_t)m[q] | (size_t)m[q + 1] << 8 | (size_t)m[q + 2] << 16 | (size_t)m[q + 3] << 24;
                    q += 4;
                    if (cl > len - q) break;
                    char tmp[64];
                    size_t t = cl < sizeof tmp - 1 ? cl : sizeof tmp - 1;
                    memcpy(tmp, m + q, t);
                    tmp[t] = 0;
                    if (strncmp(tmp, "LOOPSTART=", 10) == 0) loopstart = strtoll(tmp + 10, NULL, 10);
                    if (strncmp(tmp, "LOOPLENGTH=", 11) == 0) looplen = strtoll(tmp + 11, NULL, 10);
                    q += cl;
                }
            }
        }
        pos += len;
    }
    if (!have_info || rate == 0 || bps < 4) return dfail(err, err_size, "FLAC : bloc STREAMINFO absent ou invalide");
    size_t cap = total ? (size_t)total : 1u << 20;
    if ((uint64_t)cap * ch > MEDIA_PCM_MAX_VALUES) return dfail(err, err_size, "FLAC trop grand");
    int16_t* pcm = (int16_t*)malloc(cap * ch * sizeof(int16_t));
    int32_t* buf = (int32_t*)malloc(sizeof(int32_t) * 65536u * ch);
    if (!pcm || !buf) {
        free(pcm);
        free(buf);
        return dfail(err, err_size, "mémoire insuffisante");
    }
    MediaMd5 h;
    media_md5_init(&h);
    size_t frames = 0;
    const char* problem = NULL;
    while (pos + 2 <= n) {
        if (d[pos] != 0xFF || (d[pos + 1] & 0xFE) != 0xF8) { /* resync */
            ++pos;
            continue;
        }
        BR r = {d + pos, n - pos, 0, 0};
        br_get(&r, 15);
        br_get(&r, 1); /* blocking strategy */
        unsigned bsc = br_get(&r, 4), rc = br_get(&r, 4), ca = br_get(&r, 4), ssc = br_get(&r, 3);
        br_get(&r, 1);
        uint64_t num;
        if (br_utf8(&r, &num)) {
            ++pos;
            continue;
        }
        uint32_t bs = 0;
        if (bsc == 1) bs = 192;
        else if (bsc >= 2 && bsc <= 5) bs = 576u << (bsc - 2);
        else if (bsc == 6) bs = br_get(&r, 8) + 1;
        else if (bsc == 7) bs = br_get(&r, 16) + 1;
        else if (bsc >= 8) bs = 256u << (bsc - 8);
        if (rc == 12) br_get(&r, 8);
        else if (rc == 13 || rc == 14) br_get(&r, 16);
        static const unsigned ssv[8] = {0, 8, 12, 0, 16, 20, 24, 32};
        unsigned fbps = ssc == 0 ? bps : ssv[ssc];
        size_t hlen = (size_t)(r.pos / 8);
        if (r.err || bs == 0 || fbps == 0 || ca > 10 || rc == 15 || hlen >= n - pos ||
            crc8(d + pos, hlen) != d[pos + hlen]) {
            ++pos;
            continue;
        }
        r.pos += 8;
        unsigned nch = ca < 8 ? ca + 1 : 2;
        if (nch != ch) {
            problem = "FLAC : nombre de voies variable";
            break;
        }
        int bad = 0;
        for (unsigned c = 0; c < nch && !bad; ++c) {
            unsigned sb = fbps + ((ca == 8 && c == 1) || (ca == 9 && c == 0) || (ca == 10 && c == 1) ? 1u : 0u);
            bad = decode_subframe(&r, buf + c * 65536u, bs, sb);
        }
        if (bad) {
            problem = "FLAC : sous-trame invalide";
            break;
        }
        size_t flen = (size_t)((r.pos + 7) / 8);
        if (flen + 2 > n - pos || crc16(d + pos, flen) != (uint16_t)(d[pos + flen] << 8 | d[pos + flen + 1])) {
            problem = "FLAC : somme de contrôle d'une trame fausse (fichier abîmé)";
            break;
        }
        int32_t *x0 = buf, *x1 = buf + 65536u;
        for (uint32_t i = 0; i < bs; ++i) {
            if (ca == 8) x1[i] = x0[i] - x1[i];
            else if (ca == 9) x0[i] = x0[i] + x1[i];
            else if (ca == 10) {
                int32_t mid = (int32_t)((uint32_t)x0[i] << 1) | (x1[i] & 1), side = x1[i];
                x0[i] = (mid + side) >> 1;
                x1[i] = (mid - side) >> 1;
            }
        }
        if (frames + bs > cap) {
            size_t nc = cap * 2 > frames + bs ? cap * 2 : frames + bs;
            if ((uint64_t)nc * ch > MEDIA_PCM_MAX_VALUES) {
                problem = "FLAC trop grand";
                break;
            }
            int16_t* np = (int16_t*)realloc(pcm, nc * ch * sizeof(int16_t));
            if (!np) {
                problem = "mémoire insuffisante";
                break;
            }
            pcm = np;
            cap = nc;
        }
        for (uint32_t i = 0; i < bs; ++i)
            for (unsigned c = 0; c < ch; ++c) {
                int32_t v = buf[c * 65536u + i];
                uint8_t le[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
                media_md5_update(&h, le, (fbps + 7) / 8);
                int32_t s16;
                if (fbps > 16) {
                    unsigned sh = fbps - 16;
                    int64_t t = ((int64_t)v + (1ll << (sh - 1))) >> sh;
                    s16 = t > 32767 ? 32767 : (int32_t)t;
                } else {
                    s16 = (int32_t)((uint32_t)v << (16 - fbps));
                }
                pcm[(frames + i) * ch + c] = (int16_t)s16;
            }
        frames += bs;
        pos += flen + 2;
    }
    free(buf);
    if (problem || frames == 0) {
        free(pcm);
        return dfail(err, err_size, problem ? problem : "FLAC : aucune trame lisible");
    }
    if (total && frames > total) frames = (size_t)total;
    uint8_t got[16], zero[16] = {0};
    media_md5_final(&h, got);
    if (md5_ok) *md5_ok = memcmp(md5, zero, 16) == 0 ? 0 : (memcmp(md5, got, 16) == 0 && frames == total ? 1 : -1);
    out->rate = rate;
    out->channels = ch;
    out->frames = (uint32_t)frames;
    out->pcm = pcm;
    out->source_bits = bps;
    if (loopstart >= 0 && looplen > 0 && (uint64_t)(loopstart + looplen) <= frames) {
        out->loop = 1;
        out->loop_start = (uint32_t)loopstart;
        out->loop_end = (uint32_t)(loopstart + looplen);
    }
    return 0;
}
