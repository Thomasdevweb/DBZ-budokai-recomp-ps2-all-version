/* FR : Lecture des images PNG des packs de textures. */
/* See ps2_png.h. */
#include "formats/ps2_png.h"

#include <stdlib.h>
#include <string.h>

#include "formats/ps2_inflate.h"

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};

static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

int ps2_png_read(const uint8_t* d, size_t size, uint8_t** rgba, uint32_t* w, uint32_t* h) {
    *rgba = NULL;
    *w = *h = 0;
    if (size < 8 || memcmp(d, sig, 8) != 0) return 0;
    uint32_t width = 0, height = 0;
    int depth = 0, ctype = -1, have_hdr = 0;
    uint8_t pal[256][4];
    int npal = 0;
    int trns_grey = -1, trns_rgb[3] = {-1, -1, -1};
    for (int i = 0; i < 256; ++i) { pal[i][0] = pal[i][1] = pal[i][2] = 0; pal[i][3] = 255; }
    uint8_t* idat = NULL;
    size_t idat_len = 0, idat_cap = 0;
    int ok = 0, ended = 0;
    size_t pos = 8;
    while (!ended) {
        if (size - pos < 12) goto done;
        uint32_t len = be32(d + pos);
        const uint8_t* type = d + pos + 4;
        if (len > size - pos - 12) goto done;
        const uint8_t* body = d + pos + 8;
        if (ps2_crc32(0, type, (size_t)len + 4) != be32(body + len)) goto done;
        if (memcmp(type, "IHDR", 4) == 0) {
            if (len != 13 || have_hdr) goto done;
            width = be32(body);
            height = be32(body + 4);
            depth = body[8];
            ctype = body[9];
            if (body[10] != 0 || body[11] != 0 || body[12] != 0) goto done; /* compression, filter, interlace */
            have_hdr = 1;
        } else if (!have_hdr) {
            goto done;
        } else if (memcmp(type, "PLTE", 4) == 0) {
            if (len % 3 || len / 3 > 256) goto done;
            npal = (int)(len / 3);
            for (int i = 0; i < npal; ++i) { pal[i][0] = body[3 * i]; pal[i][1] = body[3 * i + 1]; pal[i][2] = body[3 * i + 2]; }
        } else if (memcmp(type, "tRNS", 4) == 0) {
            if (ctype == 3) { if (len > 256) goto done; for (uint32_t i = 0; i < len; ++i) pal[i][3] = body[i]; }
            else if (ctype == 0 && len == 2) trns_grey = body[0] << 8 | body[1];
            else if (ctype == 2 && len == 6) for (int k = 0; k < 3; ++k) trns_rgb[k] = body[2 * k] << 8 | body[2 * k + 1];
        } else if (memcmp(type, "IDAT", 4) == 0) {
            if (idat_len + len > idat_cap) {
                size_t nc = idat_cap ? idat_cap * 2 : 65536;
                while (nc < idat_len + len) nc *= 2;
                if (nc > (size_t)1 << 30) goto done;
                uint8_t* n = realloc(idat, nc);
                if (!n) goto done;
                idat = n;
                idat_cap = nc;
            }
            memcpy(idat + idat_len, body, len);
            idat_len += len;
        } else if (memcmp(type, "IEND", 4) == 0) {
            ended = 1;
        } else if (!(type[0] & 0x20)) {
            goto done; /* unknown critical chunk */
        }
        pos += 12 + (size_t)len;
    }
    if (!width || !height || width > PS2_PNG_MAX_DIM || height > PS2_PNG_MAX_DIM) goto done;
    int chans;
    switch (ctype) {
    case 0: chans = 1; if (depth != 1 && depth != 2 && depth != 4 && depth != 8) goto done; break;
    case 2: chans = 3; if (depth != 8) goto done; break;
    case 3: chans = 1; if (depth != 1 && depth != 2 && depth != 4 && depth != 8) goto done; if (!npal) goto done; break;
    case 4: chans = 2; if (depth != 8) goto done; break;
    case 6: chans = 4; if (depth != 8) goto done; break;
    default: goto done;
    }
    {
        const size_t bpp = (size_t)((chans * depth + 7) / 8);    /* bytes per complete pixel, at least 1 */
        const size_t stride = ((size_t)width * (size_t)chans * (size_t)depth + 7) / 8;
        const size_t raw_size = (stride + 1) * height;
        uint8_t* raw = malloc(raw_size);
        uint8_t* out = malloc((size_t)width * height * 4);
        size_t got = 0;
        if (!raw || !out || ps2_zlib_inflate(idat, idat_len, raw, raw_size, &got) != PS2_INFLATE_OK || got != raw_size) {
            free(raw);
            free(out);
            goto done;
        }
        /* filters (in place: each line refers to the previous line, already done) */
        for (uint32_t y = 0; y < height; ++y) {
            uint8_t* line = raw + y * (stride + 1);
            const uint8_t* prev = y ? raw + (y - 1) * (stride + 1) + 1 : NULL;
            uint8_t* c = line + 1;
            int f = line[0];
            if (f > 4) { free(raw); free(out); goto done; }
            /* one loop per filter (ISSUE-120: the per-byte switch was a fifth of a texture's time);
             * FR : une boucle par filtre, sans test par octet */
            size_t x = 0;
            switch (f) {
            case 1: for (x = bpp; x < stride; ++x) c[x] = (uint8_t)(c[x] + c[x - bpp]); break;
            case 2: if (prev) for (; x < stride; ++x) c[x] = (uint8_t)(c[x] + prev[x]); break;
            case 3:
                for (; x < bpp && x < stride; ++x) c[x] = (uint8_t)(c[x] + (prev ? prev[x] : 0) / 2);
                for (; x < stride; ++x) c[x] = (uint8_t)(c[x] + ((prev ? prev[x] : 0) + c[x - bpp]) / 2);
                break;
            case 4:
                for (; x < bpp && x < stride; ++x) c[x] = (uint8_t)(c[x] + paeth(0, prev ? prev[x] : 0, 0));
                if (prev) for (; x < stride; ++x) c[x] = (uint8_t)(c[x] + paeth(c[x - bpp], prev[x], prev[x - bpp]));
                else for (; x < stride; ++x) c[x] = (uint8_t)(c[x] + paeth(c[x - bpp], 0, 0));
                break;
            default: break;
            }
        }
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t* c = raw + y * (stride + 1) + 1;
            uint8_t* o = out + (size_t)y * width * 4;
            if (ctype == 6) { memcpy(o, c, (size_t)width * 4); continue; } /* RGBA 8 bits: the line as it is */
            for (uint32_t x = 0; x < width; ++x, o += 4) {
                if (depth < 8) { /* grey or palette, packed most significant first */
                    uint32_t per = 8u / (uint32_t)depth;
                    int v = (c[x / per] >> (8 - depth * (int)(x % per + 1))) & ((1 << depth) - 1);
                    if (ctype == 3) { if (v >= npal) v = 0; memcpy(o, pal[v], 4); }
                    else { int g = v * 255 / ((1 << depth) - 1); o[0] = o[1] = o[2] = (uint8_t)g; o[3] = v == trns_grey ? 0 : 255; }
                    continue;
                }
                const uint8_t* s = c + (size_t)x * (size_t)chans;
                switch (ctype) {
                case 0: o[0] = o[1] = o[2] = s[0]; o[3] = s[0] == trns_grey ? 0 : 255; break;
                case 2: o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = (s[0] == trns_rgb[0] && s[1] == trns_rgb[1] && s[2] == trns_rgb[2]) ? 0 : 255; break;
                case 3: memcpy(o, pal[s[0] < npal ? s[0] : 0], 4); break;
                case 4: o[0] = o[1] = o[2] = s[0]; o[3] = s[1]; break;
                default: memcpy(o, s, 4); break;
                }
            }
        }
        free(raw);
        *rgba = out;
        *w = width;
        *h = height;
        ok = 1;
    }
done:
    free(idat);
    return ok;
}

static uint8_t* chunk(uint8_t* p, const char* type, const uint8_t* body, uint32_t len) {
    put32(p, len);
    memcpy(p + 4, type, 4);
    if (len) memcpy(p + 8, body, len);
    put32(p + 8 + len, ps2_crc32(0, p + 4, (size_t)len + 4));
    return p + 12 + len;
}

uint8_t* ps2_png_write(const uint8_t* rgba, uint32_t w, uint32_t h, size_t* size) {
    if (!w || !h || w > PS2_PNG_MAX_DIM || h > PS2_PNG_MAX_DIM) return NULL;
    const size_t raw_size = ((size_t)w * 4 + 1) * h;
    const size_t blocks = (raw_size + 65534) / 65535;
    const size_t z_size = 2 + raw_size + blocks * 5 + 4;
    if (z_size > 0x7fffffffu) return NULL;
    uint8_t* raw = malloc(raw_size);
    uint8_t* z = malloc(z_size);
    uint8_t* png = malloc(8 + 25 + 12 + z_size + 12);
    if (!raw || !z || !png) { free(raw); free(z); free(png); return NULL; }
    for (uint32_t y = 0; y < h; ++y) {
        raw[y * ((size_t)w * 4 + 1)] = 0; /* filter: none */
        memcpy(raw + y * ((size_t)w * 4 + 1) + 1, rgba + (size_t)y * w * 4, (size_t)w * 4);
    }
    size_t zp = 0;
    z[zp++] = 0x78; /* deflate, 32 KiB window; 0x7801 % 31 == 0 */
    z[zp++] = 0x01;
    for (size_t off = 0; off < raw_size;) {
        size_t n = raw_size - off < 65535 ? raw_size - off : 65535;
        z[zp++] = off + n == raw_size ? 1 : 0; /* stored block, final on the last */
        z[zp++] = (uint8_t)n;
        z[zp++] = (uint8_t)(n >> 8);
        z[zp++] = (uint8_t)~n;
        z[zp++] = (uint8_t)(~n >> 8);
        memcpy(z + zp, raw + off, n);
        zp += n;
        off += n;
    }
    put32(z + zp, ps2_adler32(1, raw, raw_size));
    zp += 4;
    uint8_t hdr[13];
    put32(hdr, w);
    put32(hdr + 4, h);
    hdr[8] = 8;  /* depth */
    hdr[9] = 6;  /* RGBA */
    hdr[10] = hdr[11] = hdr[12] = 0;
    memcpy(png, sig, 8);
    uint8_t* p = chunk(png + 8, "IHDR", hdr, 13);
    p = chunk(p, "IDAT", z, (uint32_t)zp);
    p = chunk(p, "IEND", NULL, 0);
    free(raw);
    free(z);
    *size = (size_t)(p - png);
    return png;
}
