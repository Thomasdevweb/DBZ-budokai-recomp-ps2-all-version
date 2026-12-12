/* FR : Son PCM commun et MD5 (RFC 1321). */
#include "media_pcm.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void media_pcm_free(MediaPcm* a) {
    if (!a) return;
    free(a->pcm);
    memset(a, 0, sizeof *a);
}

static const uint8_t md5_r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                                  14, 20, 5,  9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4,  11, 16,
                                  23, 4,  11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

static uint32_t rotl(uint32_t x, unsigned c) { return (x << c) | (x >> (32 - c)); }

static void md5_block(MediaMd5* m, const uint8_t* p) {
    uint32_t w[16];
    for (int i = 0; i < 16; ++i)
        w[i] = (uint32_t)p[i * 4] | (uint32_t)p[i * 4 + 1] << 8 | (uint32_t)p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
    uint32_t a = m->s[0], b = m->s[1], c = m->s[2], d = m->s[3];
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t f;
        unsigned g;
        if (i < 16) {
            f = (b & c) | (~b & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            g = (5 * i + 1) & 15;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3 * i + 5) & 15;
        } else {
            f = c ^ (b | ~d);
            g = (7 * i) & 15;
        }
        uint32_t t = d;
        d = c;
        c = b;
        b = b + rotl(a + f + m->k[i] + w[g], md5_r[i]);
        a = t;
    }
    m->s[0] += a;
    m->s[1] += b;
    m->s[2] += c;
    m->s[3] += d;
}

void media_md5_init(MediaMd5* m) {
    for (int i = 0; i < 64; ++i) m->k[i] = (uint32_t)(uint64_t)floor(fabs(sin((double)(i + 1))) * 4294967296.0);
    m->s[0] = 0x67452301u;
    m->s[1] = 0xefcdab89u;
    m->s[2] = 0x98badcfeu;
    m->s[3] = 0x10325476u;
    m->len = 0;
}

void media_md5_update(MediaMd5* m, const void* data, size_t n) {
    const uint8_t* p = (const uint8_t*)data;
    size_t have = (size_t)(m->len & 63);
    m->len += n;
    if (have) {
        size_t take = 64 - have < n ? 64 - have : n;
        memcpy(m->buf + have, p, take);
        p += take;
        n -= take;
        if (have + take < 64) return;
        md5_block(m, m->buf);
    }
    for (; n >= 64; n -= 64, p += 64) md5_block(m, p);
    memcpy(m->buf, p, n);
}

void media_md5_final(MediaMd5* m, uint8_t out[16]) {
    uint64_t bits = m->len * 8;
    uint8_t pad = 0x80, zero = 0;
    media_md5_update(m, &pad, 1);
    while ((m->len & 63) != 56) media_md5_update(m, &zero, 1);
    uint8_t lb[8];
    for (int i = 0; i < 8; ++i) lb[i] = (uint8_t)(bits >> (8 * i));
    media_md5_update(m, lb, 8);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = (uint8_t)(m->s[i] >> (8 * j));
}
