/* FR : Décodage des textures GameCube (GX) en RGBA : tuiles, palettes, CMPR. */
/* See gc_gx.h. */
#include "dbz_budokai/assets/gc/gc_gx.h"

#include <string.h>

static uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }

typedef struct { uint32_t bw, bh, bits; } Tile;

static int tile_of(uint32_t fmt, Tile* t) {
    switch (fmt) {
    case GC_TF_I4: case GC_TF_C4: case GC_TF_CMPR: t->bw = 8; t->bh = 8; t->bits = 4; return 1;
    case GC_TF_I8: case GC_TF_IA4: case GC_TF_C8: t->bw = 8; t->bh = 4; t->bits = 8; return 1;
    case GC_TF_IA8: case GC_TF_RGB565: case GC_TF_RGB5A3: case GC_TF_C14X2: t->bw = 4; t->bh = 4; t->bits = 16; return 1;
    case GC_TF_RGBA8: t->bw = 4; t->bh = 4; t->bits = 32; return 1;
    default: return 0;
    }
}

const char* gc_tex_format_name(uint32_t f) {
    switch (f) {
    case GC_TF_I4: return "I4";
    case GC_TF_I8: return "I8";
    case GC_TF_IA4: return "IA4";
    case GC_TF_IA8: return "IA8";
    case GC_TF_RGB565: return "RGB565";
    case GC_TF_RGB5A3: return "RGB5A3";
    case GC_TF_RGBA8: return "RGBA8";
    case GC_TF_C4: return "C4";
    case GC_TF_C8: return "C8";
    case GC_TF_C14X2: return "C14X2";
    case GC_TF_CMPR: return "CMPR";
    default: return "?";
    }
}

const char* gc_tlut_format_name(uint32_t f) {
    switch (f) {
    case GC_TL_IA8: return "IA8";
    case GC_TL_RGB565: return "RGB565";
    case GC_TL_RGB5A3: return "RGB5A3";
    default: return "?";
    }
}

int gc_tex_format_valid(uint32_t fmt) { Tile t; return tile_of(fmt, &t); }
int gc_tex_is_indexed(uint32_t fmt) { return fmt == GC_TF_C4 || fmt == GC_TF_C8 || fmt == GC_TF_C14X2; }

uint32_t gc_tex_palette_entries(uint32_t fmt) {
    switch (fmt) {
    case GC_TF_C4: return 16;
    case GC_TF_C8: return 256;
    case GC_TF_C14X2: return 16384;
    default: return 0;
    }
}

uint32_t gc_tex_size(uint32_t fmt, uint32_t w, uint32_t h) {
    Tile t;
    if (!tile_of(fmt, &t) || !w || !h || w > GC_TEX_MAX_SIDE || h > GC_TEX_MAX_SIDE) return 0;
    const uint32_t pw = (w + t.bw - 1) / t.bw * t.bw, ph = (h + t.bh - 1) / t.bh * t.bh;
    return pw * ph * t.bits / 8;
}

static uint8_t x3(uint32_t v) { return (uint8_t)(v << 5 | v << 2 | v >> 1); } /* 3 -> 8 bits */
static uint8_t x4(uint32_t v) { return (uint8_t)(v << 4 | v); }
static uint8_t x5(uint32_t v) { return (uint8_t)(v << 3 | v >> 2); }
static uint8_t x6(uint32_t v) { return (uint8_t)(v << 2 | v >> 4); }

static void put(uint8_t* o, uint8_t r, uint8_t g, uint8_t b, uint8_t a) { o[0] = r; o[1] = g; o[2] = b; o[3] = a; }

static void rgb565(uint32_t v, uint8_t* o) { put(o, x5(v >> 11 & 31), x6(v >> 5 & 63), x5(v & 31), 255); }
static void rgb5a3(uint32_t v, uint8_t* o) {
    if (v & 0x8000) put(o, x5(v >> 10 & 31), x5(v >> 5 & 31), x5(v & 31), 255);
    else put(o, x4(v >> 8 & 15), x4(v >> 4 & 15), x4(v & 15), x3(v >> 12 & 7));
}
static void ia8(uint32_t v, uint8_t* o) { uint8_t i = (uint8_t)(v & 255); put(o, i, i, i, (uint8_t)(v >> 8)); }

static void palette(const uint8_t* tlut, uint32_t entries, uint32_t tfmt, uint32_t idx, uint8_t* o) {
    if (!tlut || idx >= entries) { put(o, 0, 0, 0, 0); return; }
    const uint32_t v = be16(tlut + 2 * (size_t)idx);
    switch (tfmt) {
    case GC_TL_IA8: ia8(v, o); break;
    case GC_TL_RGB565: rgb565(v, o); break;
    default: rgb5a3(v, o); break;
    }
}

static void cmpr_sub(const uint8_t* s, uint8_t* rgba, uint32_t w, uint32_t h, uint32_t x0, uint32_t y0) {
    const uint32_t c0 = be16(s), c1 = be16(s + 2);
    uint8_t pal[4][4];
    rgb565(c0, pal[0]);
    rgb565(c1, pal[1]);
    for (int k = 0; k < 3; ++k) {
        if (c0 > c1) {
            pal[2][k] = (uint8_t)((pal[0][k] * 5u + pal[1][k] * 3u) >> 3);
            pal[3][k] = (uint8_t)((pal[0][k] * 3u + pal[1][k] * 5u) >> 3);
        } else {
            pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) >> 1);
            pal[3][k] = 0; /* transparent black */
        }
    }
    pal[2][3] = 255;
    pal[3][3] = c0 > c1 ? 255 : 0;
    for (uint32_t y = 0; y < 4; ++y) {
        const uint8_t bits = s[4 + y];
        for (uint32_t x = 0; x < 4; ++x) {
            const uint32_t px = x0 + x, py = y0 + y;
            if (px >= w || py >= h) continue;
            memcpy(rgba + ((size_t)py * w + px) * 4, pal[bits >> (6 - 2 * x) & 3], 4);
        }
    }
}

int gc_tex_decode(const uint8_t* src, size_t src_size, uint32_t fmt, uint32_t w, uint32_t h, const uint8_t* tlut,
                  uint32_t tlut_entries, uint32_t tlut_fmt, uint8_t* rgba) {
    Tile t;
    const uint32_t need = gc_tex_size(fmt, w, h);
    if (!src || !rgba || !need || src_size < need || !tile_of(fmt, &t)) return 0;
    if (gc_tex_is_indexed(fmt) && tlut_fmt > GC_TL_RGB5A3) return 0;
    const uint32_t tiles_x = (w + t.bw - 1) / t.bw, tiles_y = (h + t.bh - 1) / t.bh;
    const size_t tile_bytes = (size_t)t.bw * t.bh * t.bits / 8;
    if (fmt == GC_TF_CMPR) {
        for (uint32_t ty = 0; ty < tiles_y; ++ty)
            for (uint32_t tx = 0; tx < tiles_x; ++tx) {
                const uint8_t* s = src + ((size_t)ty * tiles_x + tx) * tile_bytes;
                for (uint32_t sb = 0; sb < 4; ++sb)
                    cmpr_sub(s + 8 * sb, rgba, w, h, tx * 8 + (sb & 1) * 4, ty * 8 + (sb >> 1) * 4);
            }
        return 1;
    }
    for (uint32_t ty = 0; ty < tiles_y; ++ty)
        for (uint32_t tx = 0; tx < tiles_x; ++tx) {
            const uint8_t* s = src + ((size_t)ty * tiles_x + tx) * tile_bytes;
            for (uint32_t y = 0; y < t.bh; ++y)
                for (uint32_t x = 0; x < t.bw; ++x) {
                    const uint32_t px = tx * t.bw + x, py = ty * t.bh + y;
                    const uint32_t k = y * t.bw + x; /* pixel within the tile */
                    if (px >= w || py >= h) continue;
                    uint8_t* o = rgba + ((size_t)py * w + px) * 4;
                    switch (fmt) {
                    case GC_TF_I4: { uint8_t i = x4(k & 1 ? s[k / 2] & 15 : s[k / 2] >> 4); put(o, i, i, i, 255); break; }
                    case GC_TF_I8: put(o, s[k], s[k], s[k], 255); break;
                    case GC_TF_IA4: { uint8_t i = x4(s[k] & 15); put(o, i, i, i, x4(s[k] >> 4)); break; }
                    case GC_TF_IA8: { uint8_t a = s[2 * k], i = s[2 * k + 1]; put(o, i, i, i, a); break; }
                    case GC_TF_RGB565: rgb565(be16(s + 2 * k), o); break;
                    case GC_TF_RGB5A3: rgb5a3(be16(s + 2 * k), o); break;
                    case GC_TF_RGBA8: put(o, s[2 * k + 1], s[32 + 2 * k], s[32 + 2 * k + 1], s[2 * k]); break;
                    case GC_TF_C4: palette(tlut, tlut_entries, tlut_fmt, k & 1 ? s[k / 2] & 15u : (uint32_t)s[k / 2] >> 4, o); break;
                    case GC_TF_C8: palette(tlut, tlut_entries, tlut_fmt, s[k], o); break;
                    case GC_TF_C14X2: palette(tlut, tlut_entries, tlut_fmt, be16(s + 2 * k) & 0x3FFFu, o); break;
                    default: return 0;
                    }
                }
        }
    return 1;
}
