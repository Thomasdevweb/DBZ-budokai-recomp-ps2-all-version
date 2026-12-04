/* FR : Décompression DEFLATE (contenu des .zip et .png des packs de textures). */
/* See ps2_inflate.h. Canonical Huffman codes (RFC 1951 3.2.2) read through
 * a 64-bit bit buffer: codes of up to FAST_BITS bits are found in one table
 * look-up, longer ones (and the last bits of a stream) bit by bit against
 * the per-length code counts. ISSUE-120: the bit-by-bit decoder alone took
 * ~25 ms per HD texture.
 * FR : codes de Huffman lus par table (9 bits) ; les plus longs bit par bit. */
#include "formats/ps2_inflate.h"

#include <string.h>

#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define MAXFCODES 288 /* fixed literal / length code: 286 and 287 have codes (never used) */
#define FAST_BITS 9

typedef struct {
    const uint8_t* in;
    size_t in_size, in_pos;
    uint64_t bitbuf; /* bits not yet used, first one in bit 0 */
    int bitcnt;
    uint8_t* out;
    size_t out_size, out_pos;
    int err;
} St;

typedef struct {
    uint16_t count[MAXBITS + 1]; /* codes of each length */
    uint16_t symbol[MAXFCODES];  /* symbols in canonical order */
    uint16_t fast[1u << FAST_BITS]; /* next FAST_BITS input bits -> symbol << 4 | length; 0: longer code or none */
} Huff;

static void refill(St* s) {
    while (s->bitcnt <= 56 && s->in_pos < s->in_size) {
        s->bitbuf |= (uint64_t)s->in[s->in_pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
}

static uint32_t bits(St* s, int need) {
    if (s->bitcnt < need) {
        refill(s);
        if (s->bitcnt < need) { s->err = PS2_INFLATE_TRUNCATED; return 0; }
    }
    uint32_t v = (uint32_t)(s->bitbuf & ((1u << need) - 1u));
    s->bitbuf >>= need;
    s->bitcnt -= need;
    return v;
}

/* builds the table; returns 0 for a complete code, > 0 incomplete, < 0 over-subscribed */
static int build(Huff* h, const uint8_t* length, int n) {
    uint16_t offs[MAXBITS + 1];
    memset(h->count, 0, sizeof h->count);
    memset(h->fast, 0, sizeof h->fast);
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
    /* short codes into the look-up table: codes are sent first bit first,
     * so the table is indexed by the code's bits reversed */
    unsigned code = 0, index = 0;
    for (int len = 1; len <= FAST_BITS; ++len) {
        for (unsigned k = 0; k < h->count[len]; ++k, ++code) {
            unsigned r = 0;
            for (int b = 0; b < len; ++b) r |= ((code >> b) & 1u) << (len - 1 - b);
            uint16_t e = (uint16_t)(h->symbol[index + k] << 4 | (unsigned)len);
            for (unsigned j = r; j < (1u << FAST_BITS); j += 1u << len) h->fast[j] = e;
        }
        index += h->count[len];
        code <<= 1;
    }
    return left;
}

static int decode(St* s, const Huff* h) {
    if (s->bitcnt < MAXBITS) refill(s);
    if (s->bitcnt >= FAST_BITS) {
        unsigned e = h->fast[s->bitbuf & ((1u << FAST_BITS) - 1u)];
        if (e) {
            s->bitbuf >>= e & 15u;
            s->bitcnt -= (int)(e & 15u);
            return (int)(e >> 4);
        }
    }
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
    s->in_pos -= (size_t)(s->bitcnt >> 3); /* to a byte boundary: whole bytes read ahead go back to the input */
    s->bitbuf = 0;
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
            if (dist >= len) {
                memcpy(s->out + s->out_pos, s->out + s->out_pos - dist, len);
                s->out_pos += len;
            } else {
                for (size_t i = 0; i < len; ++i, ++s->out_pos) s->out[s->out_pos] = s->out[s->out_pos - dist];
            }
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
    if (in_used) *in_used = s.in_pos - (size_t)(s.bitcnt >> 3); /* bytes read ahead are not used */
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

static const uint32_t crc_table[256] = { /* reflected 0xedb88320 */
    0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu,
    0xe963a535u, 0x9e6495a3u, 0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u,
    0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u, 0x1db71064u, 0x6ab020f2u,
    0xf3b97148u, 0x84be41deu, 0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u,
    0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu, 0x14015c4fu, 0x63066cd9u,
    0xfa0f3d63u, 0x8d080df5u, 0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u,
    0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu, 0x35b5a8fau, 0x42b2986cu,
    0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u,
    0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u,
    0xcfba9599u, 0xb8bda50fu, 0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u,
    0x2f6f7c87u, 0x58684c11u, 0xc1611dabu, 0xb6662d3du, 0x76dc4190u, 0x01db7106u,
    0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
    0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu, 0x086d3d2du,
    0x91646c97u, 0xe6635c01u, 0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu,
    0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u, 0x65b0d9c6u, 0x12b7e950u,
    0x8bbeb8eau, 0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u,
    0x4db26158u, 0x3ab551ceu, 0xa3bc0074u, 0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u,
    0xa4d1c46du, 0xd3d6f4fbu, 0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u,
    0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u, 0x5005713cu, 0x270241aau,
    0xbe0b1010u, 0xc90c2086u, 0x5768b525u, 0x206f85b3u, 0xb966d409u, 0xce61e49fu,
    0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u,
    0xb7bd5c3bu, 0xc0ba6cadu, 0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au,
    0xead54739u, 0x9dd277afu, 0x04db2615u, 0x73dc1683u, 0xe3630b12u, 0x94643b84u,
    0x0d6d6a3eu, 0x7a6a5aa8u, 0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
    0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu, 0xf762575du, 0x806567cbu,
    0x196c3671u, 0x6e6b06e7u, 0xfed41b76u, 0x89d32be0u, 0x10da7a5au, 0x67dd4accu,
    0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u, 0xd6d6a3e8u, 0xa1d1937eu,
    0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
    0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u, 0xdf60efc3u, 0xa867df55u,
    0x316e8eefu, 0x4669be79u, 0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u,
    0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu, 0xc5ba3bbeu, 0xb2bd0b28u,
    0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u, 0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du,
    0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au, 0x9c0906a9u, 0xeb0e363fu,
    0x72076785u, 0x05005713u, 0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u,
    0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u, 0x86d3d2d4u, 0xf1d4e242u,
    0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
    0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u,
    0x616bffd3u, 0x166ccf45u, 0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u,
    0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu, 0xaed16a4au, 0xd9d65adcu,
    0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u,
    0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u, 0xbad03605u, 0xcdd70693u,
    0x54de5729u, 0x23d967bfu, 0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u,
    0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
};

uint32_t ps2_crc32(uint32_t crc, const uint8_t* p, size_t n) {
    crc = ~crc;
    while (n--) crc = crc_table[(crc ^ *p++) & 255u] ^ (crc >> 8);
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
