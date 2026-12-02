/* FR : Décompression DEFLATE (contenu des .zip et .png des packs de textures). */
/* See ps2_inflate.h. Canonical Huffman codes decoded one bit at a time
 * against the per-length code counts (RFC 1951 3.2.2): simple to bound, fast
 * enough for texture packs read once per texture. */
#include "formats/ps2_inflate.h"

#include <string.h>

#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define MAXFCODES 288 /* fixed literal / length code: 286 and 287 have codes (never used) */

typedef struct {
    const uint8_t* in;
    size_t in_size, in_pos;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t* out;
    size_t out_size, out_pos;
    int err;
} St;

typedef struct {
    uint16_t count[MAXBITS + 1]; /* codes of each length */
    uint16_t symbol[MAXFCODES];  /* symbols in canonical order */
} Huff;

static uint32_t bits(St* s, int need) {
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_size) { s->err = PS2_INFLATE_TRUNCATED; return 0; }
        v |= (uint32_t)s->in[s->in_pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return v & ((1u << need) - 1u);
}

/* builds the table; returns 0 for a complete code, > 0 incomplete, < 0 over-subscribed */
static int build(Huff* h, const uint8_t* length, int n) {
    uint16_t offs[MAXBITS + 1];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; ++i) h->count[length[i]]++;
    if (h->count[0] == n) return 0; /* no codes: complete, but decoding fails */
    int left = 1;
    for (int len = 1; len <= MAXBITS; ++len) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return left;
    }
    offs[1] = 0;
    for (int len = 1; len < MAXBITS; ++len) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (int i = 0; i < n; ++i)
        if (length[i]) h->symbol[offs[length[i]]++] = (uint16_t)i;
    return left;
}

static int decode(St* s, const Huff* h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; ++len) {
        code |= (int)bits(s, 1);
        if (s->err) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->err = PS2_INFLATE_BAD; /* ran out of codes */
    return -1;
}

static int stored(St* s) {
    s->bitbuf = 0; /* to a byte boundary */
    s->bitcnt = 0;
    if (s->in_size - s->in_pos < 4) return PS2_INFLATE_TRUNCATED;
    unsigned len = s->in[s->in_pos] | (unsigned)s->in[s->in_pos + 1] << 8;
    unsigned nlen = s->in[s->in_pos + 2] | (unsigned)s->in[s->in_pos + 3] << 8;
    s->in_pos += 4;
    if (len != (~nlen & 0xffffu)) return PS2_INFLATE_BAD;
    if (s->in_size - s->in_pos < len) return PS2_INFLATE_TRUNCATED;
    if (s->out_size - s->out_pos < len) return PS2_INFLATE_FULL;
    memcpy(s->out + s->out_pos, s->in + s->in_pos, len);
    s->in_pos += len;
    s->out_pos += len;
    return PS2_INFLATE_OK;
}

static const uint16_t len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int codes(St* s, const Huff* lc, const Huff* dc) {
    for (;;) {
        int sym = decode(s, lc);
        if (s->err) return s->err;
        if (sym < 256) {
            if (s->out_pos >= s->out_size) return PS2_INFLATE_FULL;
            s->out[s->out_pos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return PS2_INFLATE_OK;
        } else {
            sym -= 257;
            if (sym >= 29) return PS2_INFLATE_BAD;
            size_t len = len_base[sym] + bits(s, len_extra[sym]);
            int ds = decode(s, dc);
            if (s->err) return s->err;
            if (ds >= 30) return PS2_INFLATE_BAD;
            size_t dist = dist_base[ds] + bits(s, dist_extra[ds]);
            if (s->err) return s->err;
            if (dist > s->out_pos) return PS2_INFLATE_BAD; /* before the start of the output */
            if (s->out_size - s->out_pos < len) return PS2_INFLATE_FULL;
            for (size_t i = 0; i < len; ++i, ++s->out_pos) s->out[s->out_pos] = s->out[s->out_pos - dist];
        }
    }
}

static int fixed(St* s) {
    Huff lc, dc; /* built at each block (cheap): no shared state between threads */
    uint8_t l[288];
    int i = 0;
    for (; i < 144; ++i) l[i] = 8; /* RFC 1951 3.2.6 */
    for (; i < 256; ++i) l[i] = 9;
    for (; i < 280; ++i) l[i] = 7;
    for (; i < 288; ++i) l[i] = 8;
    build(&lc, l, MAXFCODES); /* all 288 lengths: 286 and 287 never occur, but they shift the 9-bit codes */
    for (i = 0; i < MAXDCODES; ++i) l[i] = 5;
    build(&dc, l, MAXDCODES);
    return codes(s, &lc, &dc);
}

static int dynamic(St* s) {
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint8_t lengths[MAXLCODES + MAXDCODES];
    Huff lc, dc;
    int nlen = (int)bits(s, 5) + 257, ndist = (int)bits(s, 5) + 1, ncode = (int)bits(s, 4) + 4;
    if (s->err) return s->err;
    if (nlen > MAXLCODES || ndist > MAXDCODES) return PS2_INFLATE_BAD;
    int i = 0;
    for (; i < ncode; ++i) lengths[order[i]] = (uint8_t)bits(s, 3);
    for (; i < 19; ++i) lengths[order[i]] = 0;
    if (s->err) return s->err;
    if (build(&lc, lengths, 19) != 0) return PS2_INFLATE_BAD; /* code-length code must be complete */
    for (i = 0; i < nlen + ndist;) {
        int sym = decode(s, &lc);
        if (s->err) return s->err;
        if (sym < 16) { lengths[i++] = (uint8_t)sym; continue; }
        int len = 0, rep;
        if (sym == 16) {
            if (i == 0) return PS2_INFLATE_BAD;
            len = lengths[i - 1];
            rep = 3 + (int)bits(s, 2);
        } else if (sym == 17) rep = 3 + (int)bits(s, 3);
        else rep = 11 + (int)bits(s, 7);
        if (s->err) return s->err;
        if (i + rep > nlen + ndist) return PS2_INFLATE_BAD;
        while (rep--) lengths[i++] = (uint8_t)len;
    }
    if (lengths[256] == 0) return PS2_INFLATE_BAD; /* no end-of-block code */
    int e = build(&lc, lengths, nlen);
    if (e < 0 || (e > 0 && nlen - lc.count[0] != 1)) return PS2_INFLATE_BAD; /* incomplete only for a single code */
    e = build(&dc, lengths + nlen, ndist);
    if (e < 0 || (e > 0 && ndist - dc.count[0] != 1)) return PS2_INFLATE_BAD;
    return codes(s, &lc, &dc);
}

int ps2_inflate(const uint8_t* in, size_t in_size, uint8_t* out, size_t out_size, size_t* out_len, size_t* in_used) {
    St s;
    memset(&s, 0, sizeof s);
    s.in = in;
    s.in_size = in_size;
    s.out = out;
    s.out_size = out_size;
    int last, r = PS2_INFLATE_OK;
    do {
        last = (int)bits(&s, 1);
        int type = (int)bits(&s, 2);
        if (s.err) { r = s.err; break; }
        if (type == 0) r = stored(&s);
        else if (type == 1) r = fixed(&s);
        else if (type == 2) r = dynamic(&s);
        else r = PS2_INFLATE_BAD;
    } while (!last && r == PS2_INFLATE_OK);
    if (out_len) *out_len = s.out_pos;
    if (in_used) *in_used = s.in_pos;
    return r;
}

uint32_t ps2_adler32(uint32_t a, const uint8_t* p, size_t n) {
    uint32_t s1 = a & 0xffffu, s2 = a >> 16;
    while (n) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) { s1 += *p++; s2 += s1; }
        s1 %= 65521u;
        s2 %= 65521u;
    }
    return s2 << 16 | s1;
}

uint32_t ps2_crc32(uint32_t crc, const uint8_t* p, size_t n) {
    uint32_t table[256]; /* made at each call: no shared state between threads */
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = c & 1u ? 0xedb88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    crc = ~crc;
    while (n--) crc = table[(crc ^ *p++) & 255u] ^ (crc >> 8);
    return ~crc;
}

int ps2_zlib_inflate(const uint8_t* in, size_t in_size, uint8_t* out, size_t out_size, size_t* out_len) {
    if (out_len) *out_len = 0;
    if (in_size < 6) return PS2_INFLATE_TRUNCATED;
    if ((in[0] & 15) != 8 || (in[0] >> 4) > 7 || ((unsigned)in[0] << 8 | in[1]) % 31u != 0 || (in[1] & 0x20)) return PS2_INFLATE_BAD;
    size_t n = 0, used = 0;
    int r = ps2_inflate(in + 2, in_size - 2, out, out_size, &n, &used);
    if (out_len) *out_len = n;
    if (r != PS2_INFLATE_OK) return r;
    if (in_size - 2 - used < 4) return PS2_INFLATE_TRUNCATED;
    const uint8_t* a = in + 2 + used;
    uint32_t want = (uint32_t)a[0] << 24 | (uint32_t)a[1] << 16 | (uint32_t)a[2] << 8 | a[3];
    return ps2_adler32(1, out, n) == want ? PS2_INFLATE_OK : PS2_INFLATE_BAD;
}
