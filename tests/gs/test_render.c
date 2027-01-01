/* Phase 5.2 / 5.3 tests: rendering of GS primitives, untextured and
 * textured, into GS local memory. Built once per renderer (DEC-056):
 *   ps2-vk-tests  GPU renderer with Vulkan, on a CPU Vulkan implementation
 *                 (lavapipe) with the validation layer when available
 *                 (PS2_VK_HARDWARE=1: hardware GPU instead); exit 77 (skip)
 *                 if no Vulkan device;
 *   ps2-gl-tests  the same with OpenGL 4.3 (llvmpipe; -DPS2_TEST_API=PS2_GPU_OPENGL);
 *   ps2-d3d11-tests the same with Direct3D 11 (WARP; -DPS2_TEST_API=PS2_GPU_D3D11);
 *   ps2-sw-tests  CPU renderer (built with -DPS2_TEST_SW).
 * Expected results are computed here from the GS rules (coverage with
 * integer edge functions, blending formula, tests), independently of the
 * renderers. Batching checks (draw groups, flushes) are Vulkan only. */
#include "graphics/ps2_gs.h"
#ifdef PS2_TEST_SW
#include "graphics/ps2_gs_sw.h"
#else
#include "formats/ps2_inflate.h"
#include "formats/ps2_png.h"
#include "graphics/ps2_gpu.h"
#endif
#ifndef PS2_TEST_API
#define PS2_TEST_API PS2_GPU_VULKAN
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; if (failures < 40) printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++checks; unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); \
    if (a_ != b_) { ++failures; if (failures < 40) printf("FAIL %s:%d: %s = %#llx, expected %#llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static uint32_t* vram;
static Ps2Gs gs;
#ifdef PS2_TEST_SW
static Ps2Sw* sw;
enum { kVulkan = 0 };
static void flush(void) { ps2_sw_flush(sw); }
static Ps2RenderStats stats(void) { return ps2_sw_stats(sw); }
static int interlock(void) { return 1; }
#else
static Ps2Gpu* vk;
enum { kVulkan = 1 }; /* the GPU renderer, whatever its API */
/* DEC-086: the tests write local memory directly, so the GPU copies of the
 * buffers are dropped at each flush */
static void flush(void) { ps2_gpu_flush(vk); ps2_gpu_forget(vk); }
static Ps2RenderStats stats(void) { return ps2_gpu_stats(vk); }
/* DEC-126: the tile pass also draws a flush in one dispatch */
static int interlock(void) { return ps2_gpu_interlock(vk) || ps2_gpu_tiles(vk); }
#endif

#define FBW 4 /* 256 pixels */
#define ZBP 64
static uint32_t fbat(uint32_t fbp, uint32_t x, uint32_t y) { return ps2_gs_addr32(fbp * 32, FBW, x, y); }
static uint32_t* pix(uint32_t x, uint32_t y) { return &vram[fbat(0, x, y)]; }
static uint32_t* zpix(uint32_t x, uint32_t y) { return &vram[ps2_gs_word(PS2_PSMZ32, ZBP * 32, FBW, x, y)]; } /* PSMZ32 layout */

static uint64_t rng = 0x243f6a8885a308d3ull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 32); }

static void clear(void) {
    flush();
    memset(vram, 0, PS2_GS_VRAM_BYTES);
}
/* default drawing environment, context 1: 256x256 CT32 frame at FBP 0, Z32 at ZBP */
static void env(void) {
    ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16);
    ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP);
    ps2_gs_write(&gs, PS2_GS_SCISSOR_1, 255u << 16 | (uint64_t)255 << 48);
    ps2_gs_write(&gs, PS2_GS_XYOFFSET_1, (uint64_t)(1000 << 4) | (uint64_t)(1000 << 4) << 32);
    ps2_gs_write(&gs, PS2_GS_TEST_1, 0);
    ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0);
    ps2_gs_write(&gs, PS2_GS_PABE, 0);
    ps2_gs_write(&gs, PS2_GS_FBA_1, 0);
    ps2_gs_write(&gs, PS2_GS_COLCLAMP, 1);
}
static void xyz(uint32_t x16, uint32_t y16, uint32_t z, int kick) {
    ps2_gs_write(&gs, kick ? PS2_GS_XYZ2 : PS2_GS_XYZ3,
                 (uint64_t)((x16 + (1000 << 4)) & 0xffff) | (uint64_t)((y16 + (1000 << 4)) & 0xffff) << 16 | (uint64_t)z << 32);
}
static void rgba(uint32_t c) { ps2_gs_write(&gs, PS2_GS_RGBAQ, c); }
/* sprite in 12.4 window coordinates */
static void sprite16(uint32_t attr, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint32_t c, uint32_t z) {
    ps2_gs_write(&gs, PS2_GS_PRIM, 6 | attr);
    rgba(c);
    xyz(x0, y0, z, 1);
    xyz(x1, y1, z, 1);
}
static void sprite(uint32_t attr, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint32_t c, uint32_t z) {
    sprite16(attr, x0 << 4, y0 << 4, x1 << 4, y1 << 4, c, z);
}

/* ---- coverage ------------------------------------------------------------ */
static void coverage_sprites(void) {
    clear();
    env();
    sprite(0, 10, 20, 30, 25, 0x11223344u, 0);
    sprite16(0, 40 * 16 + 8, 20 * 16 + 4, 60 * 16 + 8, 25 * 16 + 12, 0x55667788u, 0); /* fractional */
    sprite(0, 80, 30, 70, 10, 0x01020304u, 0);                                        /* reversed corners */
    flush();
    int bad = 0;
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 128; ++x) {
            uint32_t e = 0;
            if (x >= 10 && x < 30 && y >= 20 && y < 25) e = 0x11223344u;
            if (x >= 41 && x < 61 && y >= 21 && y < 26) e = 0x55667788u; /* ceil(start) .. ceil(end) - 1 */
            if (x >= 70 && x < 80 && y >= 10 && y < 30) e = 0x01020304u;
            if (*pix(x, y) != e) { if (!bad) printf("  sprite pixel (%u,%u) = %08x, expected %08x\n", x, y, *pix(x, y), e); bad = 1; }
        }
    CHECK(!bad);

    /* scissor (inclusive bounds) and XYOFFSET */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_SCISSOR_1, 5 | 50u << 16 | (uint64_t)7 << 32 | (uint64_t)9 << 48);
    sprite(0, 0, 0, 100, 100, 0xffffffffu, 0);
    flush();
    bad = 0;
    for (uint32_t y = 0; y < 20; ++y)
        for (uint32_t x = 0; x < 110; ++x)
            if (*pix(x, y) != ((x >= 5 && x <= 50 && y >= 7 && y <= 9) ? 0xffffffffu : 0)) bad = 1;
    CHECK(!bad);
}

/* Reference coverage: sample (x, y) of the GS window, top-left fill rule,
 * exact integer edge functions on 12.4 coordinates. */
static int covered(const int64_t* vx, const int64_t* vy, int64_t px, int64_t py) {
    int64_t area = (vx[1] - vx[0]) * (vy[2] - vy[0]) - (vy[1] - vy[0]) * (vx[2] - vx[0]);
    if (area == 0) return 0;
    for (int e = 0; e < 3; ++e) {
        int a = e, b = (e + 1) % 3;
        int64_t dx = vx[b] - vx[a], dy = vy[b] - vy[a];
        int64_t ev = dx * (py - vy[a]) - dy * (px - vx[a]);
        if (area < 0) { ev = -ev; dx = -dx; dy = -dy; }
        if (ev < 0) return 0;
        if (ev == 0 && !(dy < 0 || (dy == 0 && dx > 0))) return 0; /* tie: left or top edge only */
    }
    return 1;
}

static void coverage_triangles(void) {
    int bad_tris = 0, total = 0;
    for (int t = 0; t < 300; ++t) {
        clear();
        env();
        int64_t vx[3], vy[3];
        ps2_gs_write(&gs, PS2_GS_PRIM, 3);
        rgba(0xff00ff00u);
        for (int i = 0; i < 3; ++i) {
            /* half of the triangles on the integer grid (many exact ties) */
            vx[i] = t & 1 ? (int64_t)(rnd() % (64 * 16)) : (int64_t)(rnd() % 64) * 16;
            vy[i] = t & 1 ? (int64_t)(rnd() % (64 * 16)) : (int64_t)(rnd() % 64) * 16;
            xyz((uint32_t)vx[i], (uint32_t)vy[i], 0, 1);
        }
        flush();
        int bad = 0;
        for (int y = 0; y < 70; ++y)
            for (int x = 0; x < 70; ++x) {
                int e = covered(vx, vy, x * 16, y * 16);
                int g = *pix((uint32_t)x, (uint32_t)y) == 0xff00ff00u;
                if (e != g) {
                    if (bad_tris < 3 && !bad)
                        printf("  triangle %d (%lld,%lld)(%lld,%lld)(%lld,%lld)/16: pixel (%d,%d) got %d expected %d\n", t,
                               (long long)vx[0], (long long)vy[0], (long long)vx[1], (long long)vy[1], (long long)vx[2],
                               (long long)vy[2], x, y, g, e);
                    bad = 1;
                }
            }
        bad_tris += bad;
        ++total;
    }
    printf("  triangle coverage: %d/%d triangles identical to the integer top-left reference\n", total - bad_tris, total);
    CHECK_EQ(bad_tris, 0);

    /* strip: shared edges are covered exactly once (additive blend would show doubles) */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0u | 2u << 2 | 2u << 4 | 1u << 6 | (uint64_t)128 << 32); /* Cs*FIX/128 + Cd */
    ps2_gs_write(&gs, PS2_GS_PRIM, 4 | 1u << 6);
    rgba(0x80010101u);
    for (int i = 0; i < 12; ++i) xyz((uint32_t)(i / 2 * 160 + (i & 1) * 37), (uint32_t)((i & 1) * 600 + 20), 0, 1);
    flush();
    int doubles = 0, ones = 0;
    for (uint32_t y = 0; y < 50; ++y)
        for (uint32_t x = 0; x < 120; ++x) {
            uint32_t v = *pix(x, y) & 0xff;
            doubles += v > 1;
            ones += v == 1;
        }
    CHECK_EQ(doubles, 0);
    CHECK(ones > 1000);
}

static void flat_shading(void) {
    /* flat triangle (IIP = 0): the colour of the last (kick) vertex fills it */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_PRIM, 3);
    rgba(0x11111111u); xyz(0, 0, 0, 1);
    rgba(0x22222222u); xyz(64 * 16, 0, 0, 1);
    rgba(0x33333333u); xyz(0, 64 * 16, 0, 1);
    flush();
    CHECK_EQ(*pix(10, 10), 0x33333333u);
    CHECK_EQ(*pix(1, 1), 0x33333333u);
    /* sprite: colour of the second vertex */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_PRIM, 6);
    rgba(0x44444444u); xyz(0, 0, 0, 1);
    rgba(0x55555555u); xyz(8 * 16, 8 * 16, 0, 1);
    flush();
    CHECK_EQ(*pix(3, 3), 0x55555555u);
}

static void gouraud(void) {
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_PRIM, 3 | 1u << 3);
    const int64_t vx[3] = {10 * 16, 200 * 16, 30 * 16}, vy[3] = {5 * 16, 40 * 16, 180 * 16};
    const uint32_t col[3] = {0xff0000ffu, 0x8000ff00u, 0x00ff0000u};
    for (int i = 0; i < 3; ++i) { rgba(col[i]); xyz((uint32_t)vx[i], (uint32_t)vy[i], 0, 1); }
    flush();
    int maxdiff = 0, n = 0;
    double area = (double)((vx[1] - vx[0]) * (vy[2] - vy[0]) - (vy[1] - vy[0]) * (vx[2] - vx[0]));
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 210; ++x) {
            if (!covered(vx, vy, x * 16, y * 16)) continue;
            double px = x * 16.0, py = y * 16.0;
            double w1 = ((px - (double)vx[0]) * ((double)vy[2] - (double)vy[0]) - (py - (double)vy[0]) * ((double)vx[2] - (double)vx[0])) / area;
            double w2 = (((double)vx[1] - (double)vx[0]) * (py - (double)vy[0]) - ((double)vy[1] - (double)vy[0]) * (px - (double)vx[0])) / area;
            double w0 = 1 - w1 - w2;
            uint32_t g = *pix((uint32_t)x, (uint32_t)y);
            for (int ch = 0; ch < 4; ++ch) {
                double e = w0 * (col[0] >> (8 * ch) & 255) + w1 * (col[1] >> (8 * ch) & 255) + w2 * (col[2] >> (8 * ch) & 255);
                int d = abs((int)(g >> (8 * ch) & 255) - (int)floor(e + 0.5));
                if (d > maxdiff) maxdiff = d;
            }
            ++n;
        }
    printf("  gouraud: %d pixels, max difference to exact interpolation = %d\n", n, maxdiff);
    CHECK(n > 10000);
    CHECK(maxdiff <= (kVulkan ? 1 : 0)); /* the CPU renderer interpolates in double, as this reference */
}

/* DEC-098: fog (PRIM.FGE), GS User's Manual formula
 * C = (F * C + (255 - F) * FOGCOL) >> 8 on R, G, B; alpha unchanged */
static uint32_t fogged(uint32_t c, uint32_t f, uint32_t col) {
    uint32_t o = c & 0xff000000u;
    for (int i = 0; i < 3; ++i) o |= ((f * (c >> (8 * i) & 255u) + (255u - f) * (col >> (8 * i) & 255u)) >> 8) << (8 * i);
    return o;
}
static void xyzf(uint32_t x16, uint32_t y16, uint32_t z, uint32_t f) {
    ps2_gs_write(&gs, PS2_GS_XYZF2,
                 (uint64_t)((x16 + (1000 << 4)) & 0xffff) | (uint64_t)((y16 + (1000 << 4)) & 0xffff) << 16 | (uint64_t)z << 32 |
                     (uint64_t)f << 56);
}
static void fog(void) {
    const uint32_t col = 0x00bda5afu, c = 0x80406090u;
    /* sprite: F of the last vertex, set by XYZF2 */
    for (uint32_t f = 0; f < 256; f += 85) {
        clear();
        env();
        ps2_gs_write(&gs, PS2_GS_FOGCOL, col);
        ps2_gs_write(&gs, PS2_GS_PRIM, 6 | 1u << 5);
        rgba(c);
        xyzf(0, 0, 0, 255);
        xyzf(8 * 16, 8 * 16, 0, f);
        flush();
        CHECK_EQ(*pix(3, 3), fogged(c, f, col));
    }
    /* FOG register then XYZ2; FGE = 0: unchanged */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_FOGCOL, col);
    ps2_gs_write(&gs, PS2_GS_FOG, (uint64_t)40 << 56);
    sprite(1u << 5, 0, 0, 8, 8, c, 0);
    sprite(0, 10, 0, 18, 8, c, 0);
    flush();
    CHECK_EQ(*pix(3, 3), fogged(c, 40, col));
    CHECK_EQ(*pix(13, 3), c);
    /* triangle: F interpolated between the vertices (as the colour of Gouraud shading) */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_FOGCOL, col);
    ps2_gs_write(&gs, PS2_GS_PRIM, 3 | 1u << 5);
    rgba(c);
    const int64_t vx[3] = {0, 200 * 16, 0}, vy[3] = {0, 0, 200 * 16};
    const uint32_t fv[3] = {255, 0, 128};
    for (int i = 0; i < 3; ++i) xyzf((uint32_t)vx[i], (uint32_t)vy[i], 0, fv[i]);
    flush();
    int maxdiff = 0, n = 0;
    for (int y = 0; y < 200; y += 3)
        for (int x = 0; x < 200; x += 3) {
            if (!covered(vx, vy, x * 16, y * 16)) continue;
            double w1 = x / 200.0, w2 = y / 200.0, w0 = 1 - w1 - w2;
            uint32_t f = (uint32_t)floor(w0 * fv[0] + w1 * fv[1] + w2 * fv[2] + 0.5);
            uint32_t want = fogged(c, f, col), got = *pix((uint32_t)x, (uint32_t)y);
            for (int ch = 0; ch < 4; ++ch) {
                int d = abs((int)(got >> (8 * ch) & 255) - (int)(want >> (8 * ch) & 255));
                if (d > maxdiff) maxdiff = d;
            }
            ++n;
        }
    printf("  fog: %d triangle pixels, max difference = %d\n", n, maxdiff);
    CHECK(n > 1000);
    CHECK(maxdiff <= 1);
}

/* ---- per-pixel operations ------------------------------------------------- */
static int floor_shr7(int v) { return v >= 0 ? v >> 7 : -((-v + 127) >> 7); }

static void blending(void) {
    clear();
    env();
    /* background: random colour and alpha per pixel */
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x) *pix(x, y) = rnd();
    static uint32_t bg[256][256], cs[256][256], al[256][256], fx[256][256], flags[256][256];
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x) bg[y][x] = *pix(x, y);
    uint32_t k = 0;
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x, ++k) {
            uint32_t sel = k % 81, a = sel % 3, b = sel / 3 % 3, c = sel / 9 % 3, d = sel / 27 % 3;
            uint32_t fix = rnd() & 255, src = rnd(), fl = rnd() & 7; /* bit0 COLCLAMP, bit1 PABE, bit2 FBA */
            cs[y][x] = src;
            al[y][x] = a | b << 2 | c << 4 | d << 6;
            fx[y][x] = fix;
            flags[y][x] = fl;
            ps2_gs_write(&gs, PS2_GS_ALPHA_1, al[y][x] | (uint64_t)fix << 32);
            ps2_gs_write(&gs, PS2_GS_COLCLAMP, fl & 1);
            ps2_gs_write(&gs, PS2_GS_PABE, fl >> 1 & 1);
            ps2_gs_write(&gs, PS2_GS_FBA_1, fl >> 2 & 1);
            sprite(1u << 6, x, y, x + 1, y + 1, src, 0);
        }
    flush();
    int bad = 0;
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x) {
            uint32_t s = cs[y][x], dd = bg[y][x], sel = al[y][x], fl = flags[y][x];
            uint32_t as = s >> 24, ad = dd >> 24;
            int blend = !((fl & 2) && as < 0x80);
            uint32_t out = 0;
            for (int ch = 0; ch < 3; ++ch) {
                int csv = (int)(s >> (8 * ch) & 255), cdv = (int)(dd >> (8 * ch) & 255);
                int A = (sel & 3) == 0 ? csv : (sel & 3) == 1 ? cdv : 0;
                int B = (sel >> 2 & 3) == 0 ? csv : (sel >> 2 & 3) == 1 ? cdv : 0;
                int C = (sel >> 4 & 3) == 0 ? (int)as : (sel >> 4 & 3) == 1 ? (int)ad : (int)fx[y][x];
                int D = (sel >> 6 & 3) == 0 ? csv : (sel >> 6 & 3) == 1 ? cdv : 0;
                int v = blend ? floor_shr7((A - B) * C) + D : csv;
                v = (fl & 1) ? (v < 0 ? 0 : v > 255 ? 255 : v) : (v & 255);
                out |= (uint32_t)v << (8 * ch);
            }
            out |= (as | ((fl & 4) ? 0x80u : 0)) << 24;
            if (*pix(x, y) != out) {
                if (bad < 3) printf("  blend (%u,%u) sel %02x fl %u: got %08x expected %08x (Cs %08x Cd %08x FIX %u)\n", x, y,
                                    sel, fl, *pix(x, y), out, s, dd, fx[y][x]);
                ++bad;
            }
        }
    printf("  blending: %d/65536 pixels differ (all 81 A/B/C/D selections, COLCLAMP/PABE/FBA)\n", bad);
    CHECK_EQ(bad, 0);
    Ps2RenderStats st = stats();
    if (kVulkan) CHECK(st.groups > 0);
}

static void tests_and_masks(void) {
    /* alpha test: every ATST x AFAIL, source alpha above, below and equal to
     * AREF 0x40, Z test ALWAYS, Z32 */
    static const uint32_t alphas[3] = {0x50, 0x30, 0x40};
    clear();
    env();
    for (uint32_t i = 0; i < 96; ++i) { *pix(i, 0) = 0x11111111u; *zpix(i, 0) = 0x22222222u; }
    for (uint32_t i = 0; i < 96; ++i) {
        uint32_t atst = i & 7, afail = i >> 3 & 3, as = alphas[i >> 5];
        ps2_gs_write(&gs, PS2_GS_TEST_1, 1 | atst << 1 | 0x40u << 4 | afail << 12 | 1u << 16 | 1u << 17);
        sprite(0, i, 0, i + 1, 1, as << 24 | 0x00abcdefu, 0x33333333u);
    }
    flush();
    int bad = 0;
    for (uint32_t i = 0; i < 96; ++i) {
        uint32_t atst = i & 7, afail = i >> 3 & 3, as = alphas[i >> 5];
        int pass = atst == 0 ? 0 : atst == 1 ? 1 : atst == 2 ? as < 0x40 : atst == 3 ? as <= 0x40 : atst == 4 ? as == 0x40
                 : atst == 5 ? as >= 0x40 : atst == 6 ? as > 0x40 : as != 0x40;
        uint32_t src = as << 24 | 0x00abcdefu, efb = 0x11111111u, ez = 0x22222222u;
        if (pass || afail == 1) efb = src;
        if (!pass && afail == 3) efb = 0x11000000u | 0x00abcdefu;
        if (pass || afail == 2) ez = 0x33333333u;
        if (*pix(i, 0) != efb || *zpix(i, 0) != ez) {
            if (bad < 3) printf("  alpha test atst %u afail %u as %#x: fb %08x z %08x, expected %08x %08x\n", atst, afail, as,
                                *pix(i, 0), *zpix(i, 0), efb, ez);
            ++bad;
        }
    }
    CHECK_EQ(bad, 0);

    /* Z tests (Z32, then Z24 keeping bits 24..31), ZMSK */
    clear();
    env();
    const uint32_t zs[4] = {0x1000, 0x2000, 0x3000, 0x2000};
    for (uint32_t x = 0; x < 16; ++x) *zpix(x, 0) = *zpix(x, 1) = 0xaa002000u; /* (written here: before any draw, the renderer is not told) */
    for (uint32_t ztst = 0; ztst < 4; ++ztst)
        for (uint32_t j = 0; j < 4; ++j) {
            uint32_t x = ztst * 4 + j;
            ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | ztst << 17);
            ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP);
            sprite(0, x, 0, x + 1, 1, 0x80000001u + x, zs[j]);
            ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP | 1u << 24); /* PSMZ24 */
            sprite(0, x, 1, x + 1, 2, 0x80000001u + x, 0xff000000u | zs[j]);
        }
    flush();
    bad = 0;
    for (uint32_t ztst = 0; ztst < 4; ++ztst)
        for (uint32_t j = 0; j < 4; ++j) {
            uint32_t x = ztst * 4 + j;
            /* Z32 compares the whole stored value 0xaa002000 */
            int p32 = ztst == 1 || (ztst == 2 && zs[j] >= 0xaa002000u) || (ztst == 3 && zs[j] > 0xaa002000u);
            int p24 = ztst == 1 || (ztst == 2 && zs[j] >= 0x2000u) || (ztst == 3 && zs[j] > 0x2000u);
            if (*pix(x, 0) != (p32 ? 0x80000001u + x : 0) || *zpix(x, 0) != (p32 ? zs[j] : 0xaa002000u)) ++bad;
            if (*pix(x, 1) != (p24 ? 0x80000001u + x : 0) || *zpix(x, 1) != (p24 ? (0xaa000000u | zs[j]) : 0xaa002000u)) ++bad;
        }
    CHECK_EQ(bad, 0);
    clear();
    env();
    *zpix(0, 0) = 5;
    ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | 1u << 17);
    ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP | (uint64_t)1 << 32); /* ZMSK */
    sprite(0, 0, 0, 1, 1, 0x12345678u, 99);
    flush();
    CHECK_EQ(*pix(0, 0), 0x12345678u);
    CHECK_EQ(*zpix(0, 0), 5);

    /* destination alpha test */
    clear();
    env();
    *pix(0, 0) = 0x00000000u;
    *pix(1, 0) = 0x80000000u;
    *pix(2, 0) = 0x00000000u;
    *pix(3, 0) = 0x80000000u;
    ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 14); /* DATE, DATM = 0: pass if bit 7 = 0 */
    sprite(0, 0, 0, 2, 1, 0x01020304u, 0);
    ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 14 | 1u << 15);
    sprite(0, 2, 0, 4, 1, 0x05060708u, 0);
    flush();
    CHECK_EQ(*pix(0, 0), 0x01020304u);
    CHECK_EQ(*pix(1, 0), 0x80000000u);
    CHECK_EQ(*pix(2, 0), 0x00000000u);
    CHECK_EQ(*pix(3, 0), 0x05060708u);

    /* FBMSK and PSMCT24 (bits 24..31 kept, destination alpha 0x80) */
    clear();
    env();
    *pix(0, 0) = 0xdeadbeefu;
    ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16 | (uint64_t)0xff00f00fu << 32);
    sprite(0, 0, 0, 1, 1, 0x12345678u, 0);
    flush();
    CHECK_EQ(*pix(0, 0), (0xdeadbeefu & 0xff00f00fu) | (0x12345678u & ~0xff00f00fu));
    clear();
    env();
    *pix(0, 0) = 0xab204060u;
    ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16 | (uint64_t)PS2_PSMCT24 << 24);
    ps2_gs_write(&gs, PS2_GS_ALPHA_1, 1u | 2u << 2 | 1u << 4 | 2u << 6); /* Cd * Ad / 128 */
    sprite(1u << 6, 0, 0, 1, 1, 0x00ffffffu, 0);
    flush();
    CHECK_EQ(*pix(0, 0), 0xab204060u); /* Ad = 0x80 -> Cd unchanged, top byte kept */
}

/* ---- ordering, contexts, flush points, unsupported --------------------------- */
static void ordering_and_flush(void) {
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0u | 2u << 2 | 2u << 4 | 1u << 6 | (uint64_t)128 << 32); /* Cs + Cd */
    Ps2RenderStats before = stats();
    for (int i = 0; i < 10; ++i) sprite(1u << 6, 0, 0, 8, 8, 0x80030201u, 0);
    flush();
    Ps2RenderStats after = stats();
    CHECK_EQ(*pix(3, 3), 0x801e140au); /* 10 x (1, 2, 3) */
    if (kVulkan) CHECK_EQ(after.groups - before.groups, interlock() ? 1 : 10); /* interlock: one draw */
    /* DEC-112 layers: three opaque sprites stacked at A, then three at B far
     * away. Runs of non-overlapping primitives made 5 draws (A1 | A2 | A3 B1
     * | B2 | B3); layers make 3 (A1 B1 | A2 B2 | A3 B3). The last of each
     * stack must win. */
    clear();
    env();
    before = stats();
    sprite(0, 0, 0, 8, 8, 0x800000ffu, 0);
    sprite(0, 2, 2, 8, 8, 0x8000ff00u, 0);
    sprite(0, 4, 4, 8, 8, 0x80ff0000u, 0);
    sprite(0, 32, 0, 40, 8, 0x80111111u, 0);
    sprite(0, 32, 0, 38, 6, 0x80222222u, 0);
    sprite(0, 32, 0, 36, 4, 0x80333333u, 0);
    flush();
    after = stats();
    CHECK_EQ(*pix(1, 1), 0x800000ffu);
    CHECK_EQ(*pix(3, 3), 0x8000ff00u);
    CHECK_EQ(*pix(5, 5), 0x80ff0000u);
    CHECK_EQ(*pix(39, 7), 0x80111111u);
    CHECK_EQ(*pix(37, 5), 0x80222222u);
    CHECK_EQ(*pix(33, 1), 0x80333333u);
    if (kVulkan) CHECK_EQ(after.groups - before.groups, interlock() ? 1 : 3);
    /* DEC-134: many small opaque sprites over a few 16 x 16 tiles (more than
     * 32 entries a tile, entries inserted below the top layer): the last one
     * drawn wins each pixel, and the layers are those of the plain rule (one
     * above the highest earlier sprite sharing a pixel), counted as draws */
    {
        enum { kN = 400 };
        static uint16_t sx0[kN], sy0[kN], sx1[kN], sy1[kN];
        static uint32_t lay[kN];
        static uint32_t ref[48 * 48];
        clear();
        env();
        memset(ref, 0, sizeof ref);
        uint32_t layers = 0;
        before = stats();
        for (uint32_t i = 0; i < kN; ++i) {
            sx0[i] = (uint16_t)(rnd() % 44u);
            sy0[i] = (uint16_t)(rnd() % 44u);
            sx1[i] = (uint16_t)(sx0[i] + 1u + rnd() % 4u);
            sy1[i] = (uint16_t)(sy0[i] + 1u + rnd() % 4u);
            const uint32_t c = 0x80000000u | (i + 1u) * 0x010307u;
            sprite(0, sx0[i], sy0[i], sx1[i], sy1[i], c, 0);
            lay[i] = 0;
            for (uint32_t j = 0; j < i; ++j)
                if (sx0[j] < sx1[i] && sx0[i] < sx1[j] && sy0[j] < sy1[i] && sy0[i] < sy1[j] && lay[j] + 1u > lay[i]) lay[i] = lay[j] + 1u;
            if (lay[i] + 1u > layers) layers = lay[i] + 1u;
            for (uint32_t y = sy0[i]; y < sy1[i]; ++y)
                for (uint32_t x = sx0[i]; x < sx1[i]; ++x) ref[y * 48u + x] = c;
        }
        flush();
        after = stats();
        int same = 1;
        for (uint32_t y = 0; y < 48; ++y)
            for (uint32_t x = 0; x < 48; ++x) same &= *pix(x, y) == ref[y * 48u + x];
        CHECK(same);
        if (kVulkan) CHECK_EQ(after.groups - before.groups, interlock() ? 1 : layers);
    }
    /* order: 33 full overlapping opaque layers (sprite and triangles), the
     * last one drawn must win everywhere */
    clear();
    env();
    for (uint32_t i = 0; i < 33; ++i) {
        uint32_t c = 0x80000000u | (i * 0x070503u);
        if (i & 1) sprite(0, 0, 0, 256, 256, c, 0);
        else {
            ps2_gs_write(&gs, PS2_GS_PRIM, 3);
            rgba(c);
            xyz(0, 0, 0, 1); xyz(512 * 16, 0, 0, 1); xyz(0, 512 * 16, 0, 1);
        }
    }
    flush();
    int wrong_order = 0;
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x) wrong_order += *pix(x, y) != (0x80000000u | (32u * 0x070503u));
    CHECK_EQ(wrong_order, 0);
    /* frame at the end of local memory: rows below wrap to its start (same
     * word as ps2_gs_word, which gather/scatter must follow) */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_FRAME_1, 511u | (uint64_t)FBW << 16);
    sprite(0, 0, 0, 256, 64, 0x80123456u, 0);
    flush();
    int wrap_bad = 0;
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 256; ++x) wrap_bad += vram[ps2_gs_word(PS2_PSMCT32, 511u * 32u, FBW, x, y)] != 0x80123456u;
    CHECK_EQ(wrap_bad, 0);
    CHECK_EQ(vram[ps2_gs_word(PS2_PSMCT32, 511u * 32u, FBW, 0, 32)] , 0x80123456u);
    CHECK(ps2_gs_word(PS2_PSMCT32, 511u * 32u, FBW, 0, 32) < 2048u * 32u); /* really wrapped */
    /* stress: 64 full overlapping layers of +1 (any reordering or race shows) */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0u | 2u << 2 | 2u << 4 | 1u << 6 | (uint64_t)128 << 32);
    for (int i = 0; i < 64; ++i) {
        sprite(1u << 6, 0, 0, 256, 256, 0x80010101u, 0);
        ps2_gs_write(&gs, PS2_GS_PRIM, 3 | 1u << 6);
        rgba(0x80000100u);
        xyz(0, 0, 0, 1); xyz(256 * 16, 0, 0, 1); xyz(0, 256 * 16, 0, 1);
    }
    flush();
    int race = 0;
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x) {
            uint32_t g = (x + y < 256) ? 128u : 64u; /* triangle covers samples with x + y < 256 */
            if (*pix(x, y) != (0x80000000u | 64u << 16 | g << 8 | 64u)) ++race;
        }
    CHECK_EQ(race, 0);
    /* disjoint primitives share one group */
    before = stats();
    for (uint32_t i = 0; i < 20; ++i) sprite(0, i * 4, 50, i * 4 + 3, 53, 0xffu, 0);
    flush();
    after = stats();
    if (kVulkan) CHECK_EQ(after.groups - before.groups, 1);

    /* context 2 draws into FRAME_2 */
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_FRAME_2, 32 | (uint64_t)FBW << 16);
    ps2_gs_write(&gs, PS2_GS_SCISSOR_2, 255u << 16 | (uint64_t)255 << 48);
    ps2_gs_write(&gs, PS2_GS_XYOFFSET_2, (uint64_t)(1000 << 4) | (uint64_t)(1000 << 4) << 32);
    ps2_gs_write(&gs, PS2_GS_TEST_2, 0);
    sprite(1u << 9, 0, 0, 2, 2, 0x77777777u, 0);
    flush();
    CHECK_EQ(vram[fbat(32, 1, 1)], 0x77777777u);
    CHECK_EQ(*pix(1, 1), 0);

    /* the read-out and transfers see drawn pixels (flush hook), in order */
    clear();
    env();
    sprite(0, 0, 0, 4, 4, 0x00ff0000u, 0);
    ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)FBW << 48);
    ps2_gs_write(&gs, PS2_GS_TRXPOS, 0);
    ps2_gs_write(&gs, PS2_GS_TRXREG, 2 | (uint64_t)1 << 32);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 0); /* flushes the sprite first */
    ps2_gs_write(&gs, PS2_GS_HWREG, 0x0000ff000000ff00ull);
    sprite(0, 1, 0, 2, 1, 0x000000ffu, 0);
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)3 << 32 | (uint64_t)1 << 44);
    uint8_t img[4 * 2 * 4];
    uint32_t w, h;
    CHECK_EQ(ps2_gs_display(&gs, img, 8, &w, &h), 1);
    CHECK_EQ(w, 4);
    CHECK(img[0] == 0 && img[1] == 255 && img[2] == 0);  /* transferred over the first sprite */
    CHECK(img[4] == 255 && img[5] == 0 && img[6] == 0);  /* second sprite drawn after the transfer */
    CHECK(img[8] == 0 && img[9] == 0 && img[10] == 255); /* first sprite */

    /* unsupported primitives are counted and not drawn */
    clear();
    env();
    before = stats();
    ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)0x03 << 20); /* undefined texture PSM */
    sprite(1u << 4, 0, 0, 4, 4, 0xffffffffu, 0);            /* TME */
    ps2_gs_write(&gs, PS2_GS_PRIM, 0);
    xyz(16, 16, 0, 1);
    ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16 | (uint64_t)2 << 24); /* PSMCT16 */
    sprite(0, 0, 0, 4, 4, 0xffffffffu, 0);
    flush();
    after = stats();
    CHECK_EQ(after.unsupported[PS2_RU_TEXTURE] - before.unsupported[PS2_RU_TEXTURE], 1);
    CHECK_EQ(after.unsupported[PS2_RU_POINT] - before.unsupported[PS2_RU_POINT], 1);
    CHECK_EQ(after.unsupported[PS2_RU_FRAME] - before.unsupported[PS2_RU_FRAME], 1);
    int any = 0;
    for (uint32_t i = 0; i < PS2_GS_VRAM_WORDS; ++i) any |= vram[i] != 0;
    CHECK(!any);
}

/* ---- textures (milestone 5.3) --------------------------------------------
 * The expected texel is decoded here in C (ps2_gs_read_pixel, whose layout
 * tables are checked by test_gs, and ps2_gs_clut_entry), independently of
 * the GLSL port of the layouts, TEXA expansion and TFX in the shader. */
#define TBP 4096u /* texture at 1 MiB */
#define CBP 8192u /* CLUT source at 2 MiB */
static uint64_t tex0v(uint32_t psm, uint32_t tbw, uint32_t tw, uint32_t th, uint32_t tcc, uint32_t tfx, uint32_t cpsm,
                      uint32_t csa, uint32_t cld) {
    return TBP | (uint64_t)tbw << 14 | (uint64_t)psm << 20 | (uint64_t)tw << 26 | (uint64_t)th << 30 | (uint64_t)tcc << 34 |
           (uint64_t)tfx << 35 | (uint64_t)CBP << 37 | (uint64_t)cpsm << 51 | (uint64_t)csa << 56 | (uint64_t)cld << 61;
}
static const uint64_t TEXA = 0x40u | 1u << 15 | (uint64_t)0xc0 << 32; /* TA0 0x40, AEM 1, TA1 0xc0 */
static uint32_t ref_expand16(uint32_t v) {
    uint32_t r = (v & 31u) << 3, g = (v >> 5 & 31u) << 3, b = (v >> 10 & 31u) << 3;
    uint32_t a = (v & 0x8000u) ? 0xc0u : (v & 0x7fffu) == 0 ? 0u : 0x40u; /* AEM = 1 */
    return r | g << 8 | b << 16 | a << 24;
}
static uint32_t ref_texel(uint64_t t0, uint32_t u, uint32_t v) {
    uint32_t psm = (uint32_t)(t0 >> 20) & 63u, raw = ps2_gs_read_pixel(vram, psm, TBP, (uint32_t)(t0 >> 14) & 63u, u, v);
    switch (psm) {
    case PS2_PSMT8: case PS2_PSMT4: case PS2_PSMT8H: case PS2_PSMT4HL: case PS2_PSMT4HH: {
        uint32_t e = ps2_gs_clut_entry(&gs, t0, raw);
        return ((t0 >> 51) & 15u) == 0 ? e : ref_expand16(e);
    }
    case PS2_PSMCT32: case PS2_PSMZ32: return raw;
    case PS2_PSMCT24: case PS2_PSMZ24: return raw | (raw == 0 ? 0u : 0x40000000u);
    default: return ref_expand16(raw);
    }
}
static void uv(uint32_t u16, uint32_t v16) { ps2_gs_write(&gs, PS2_GS_UV, u16 | (uint64_t)v16 << 16); }
/* textured sprite in UV mode: pixels (x0, y0)-(x1, y1), UV in 1/16 texel */
static void tsprite(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint32_t u0, uint32_t v0, uint32_t u1, uint32_t v1, uint32_t c) {
    ps2_gs_write(&gs, PS2_GS_PRIM, 6 | 1u << 4 | 1u << 8);
    rgba(c);
    uv(u0, v0);
    xyz(x0 << 4, y0 << 4, 0, 1);
    uv(u1, v1);
    xyz(x1 << 4, y1 << 4, 0, 1);
}
static void fill_texture(uint32_t psm, uint32_t tbw, uint32_t w, uint32_t h) {
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t r = rnd();
            if ((r & 15u) == 0) r = 0;              /* RGB = 0: AEM case */
            else if ((r & 15u) == 1) r = 0x8000u;   /* 16-bit: alpha bit only */
            ps2_gs_write_pixel(vram, psm, TBP, tbw, x, y, r);
        }
}
static void tex_env(void) {
    env();
    ps2_gs_write(&gs, PS2_GS_TEXA, TEXA);
    ps2_gs_write(&gs, PS2_GS_TEX1_1, 0);
    ps2_gs_write(&gs, PS2_GS_CLAMP_1, 0);
}

static void texture_formats(void) {
    static const struct { uint32_t psm, cpsm, csa; const char* name; } f[] = {
        {PS2_PSMCT32, 0, 0, "CT32"}, {PS2_PSMCT24, 0, 0, "CT24"}, {PS2_PSMCT16, 0, 0, "CT16"}, {PS2_PSMCT16S, 0, 0, "CT16S"},
        {PS2_PSMT8, 0, 0, "T8/CT32"}, {PS2_PSMT8, 2, 0, "T8/CT16"}, {PS2_PSMT8, 10, 0, "T8/CT16S"},
        {PS2_PSMT4, 0, 3, "T4/CT32 CSA3"}, {PS2_PSMT4, 2, 17, "T4/CT16 CSA17"},
        {PS2_PSMT8H, 0, 0, "T8H"}, {PS2_PSMT4HL, 0, 1, "T4HL"}, {PS2_PSMT4HH, 2, 0, "T4HH"},
        {PS2_PSMZ32, 0, 0, "Z32"}, {PS2_PSMZ24, 0, 0, "Z24"}, {PS2_PSMZ16, 0, 0, "Z16"}, {PS2_PSMZ16S, 0, 0, "Z16S"},
    };
    int all = 1;
    for (size_t k = 0; k < sizeof f / sizeof f[0]; ++k) {
        clear();
        tex_env();
        /* CLUT source: 16x16 entries in the CLUT format */
        uint32_t cfmt = f[k].cpsm == 0 ? PS2_PSMCT32 : f[k].cpsm == 2 ? PS2_PSMCT16 : PS2_PSMCT16S;
        for (uint32_t y = 0; y < 16; ++y)
            for (uint32_t x = 0; x < 16; ++x) ps2_gs_write_pixel(vram, cfmt, CBP, 1, x, y, rnd() | ((x + y) % 7 == 0 ? 0x8000u : 0));
        fill_texture(f[k].psm, 4, 256, 256);
        uint64_t t0 = tex0v(f[k].psm, 4, 8, 8, 1, 1, f[k].cpsm, f[k].csa, 1); /* 256x256 (several pages), DECAL, TCC 1, load CLUT */
        ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
        tsprite(0, 0, 256, 256, 0, 0, 256 * 16, 256 * 16, 0x80808080u);
        flush();
        uint32_t bad = 0;
        for (uint32_t y = 0; y < 256; ++y)
            for (uint32_t x = 0; x < 256; ++x)
                if (*pix(x, y) != ref_texel(t0, x, y)) {
                    if (!bad) printf("  %s: (%u, %u) = %08x, expected %08x\n", f[k].name, x, y, *pix(x, y), ref_texel(t0, x, y));
                    ++bad;
                }
        if (bad) printf("  texture %s: %u/65536 texels differ\n", f[k].name, bad);
        all &= !bad;
    }
    CHECK(all);
    printf("  texture formats: %s (16 formats / CLUT combinations, 256x256 DECAL 1:1)\n", all ? "all identical" : "MISMATCH");

    /* CLUT reloaded between two primitives: each one uses its own */
    clear();
    tex_env();
    for (uint32_t i = 0; i < 16; ++i) ps2_gs_write_pixel(vram, PS2_PSMT4, TBP, 2, i, 0, i);
    for (uint32_t i = 0; i < 16; ++i) ps2_gs_write_pixel(vram, PS2_PSMCT32, CBP, 1, i & 7, i >> 3, 0x80000000u | i);
    for (uint32_t i = 0; i < 16; ++i) ps2_gs_write_pixel(vram, PS2_PSMCT32, CBP + 1, 1, i & 7, i >> 3, 0x80000100u | i);
    Ps2RenderStats before = stats();
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMT4, 2, 4, 0, 1, 1, 0, 0, 1));
    tsprite(0, 0, 16, 1, 0, 0, 16 * 16, 16, 0);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMT4, 2, 4, 0, 1, 1, 0, 0, 1) + ((uint64_t)1 << 37)); /* CBP + 1 */
    tsprite(0, 1, 16, 2, 0, 0, 16 * 16, 16, 0);
    flush();
    int ok = 1;
    for (uint32_t i = 0; i < 16; ++i) ok &= *pix(i, 0) == (0x80000000u | i) && *pix(i, 1) == (0x80000100u | i);
    CHECK(ok);
    /* the CLUT source is not drawn to: both primitives go in one flush (DEC-042) */
    if (kVulkan) CHECK_EQ(stats().flushes - before.flushes, 1);

    /* CLUT source drawn by a pending primitive of the same target: the load
     * sees the drawn colour (the drawing is flushed first) */
    clear();
    tex_env();
    ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)(CBP / 32) | (uint64_t)FBW << 16); /* frame over the CLUT source */
    for (uint32_t i = 0; i < 16; ++i) ps2_gs_write_pixel(vram, PS2_PSMT4, TBP, 2, i, 0, i);
    for (uint32_t i = 0; i < 16; ++i) ps2_gs_write_pixel(vram, PS2_PSMCT32, CBP, 1, i & 7, i >> 3, 0x11111111u);
    sprite(0, 0, 0, 8, 2, 0x80aabbccu, 0); /* the 8x2 CLUT source of PSMT4 */
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMT4, 2, 4, 0, 1, 1, 0, 0, 1));
    tsprite(0, 4, 16, 5, 0, 0, 16 * 16, 16, 0);
    flush();
    ok = 1;
    for (uint32_t i = 0; i < 16; ++i) ok &= vram[fbat(CBP / 32, i, 4)] == 0x80aabbccu;
    CHECK(ok);
}

static uint32_t ref_tfx(uint32_t tfx, uint32_t tcc, uint32_t cf, uint32_t ct) {
    uint32_t out = 0;
    for (int ch = 0; ch < 3; ++ch) {
        uint32_t f = cf >> (8 * ch) & 255u, t = ct >> (8 * ch) & 255u, v;
        if (tfx == 1) v = t;
        else {
            v = t * f >> 7;
            if (tfx >= 2) v += cf >> 24;
            if (v > 255) v = 255;
        }
        out |= v << (8 * ch);
    }
    uint32_t af = cf >> 24, at = ct >> 24, a;
    if (!tcc) a = af;
    else if (tfx == 0) a = at * af >> 7 > 255 ? 255 : at * af >> 7;
    else if (tfx == 2) a = at + af > 255 ? 255 : at + af;
    else a = at;
    return out | a << 24;
}

static void texture_function(void) {
    clear();
    tex_env();
    fill_texture(PS2_PSMCT32, 1, 16, 16);
    uint32_t bad = 0, total = 0;
    for (uint32_t tfx = 0; tfx < 4; ++tfx)
        for (uint32_t tcc = 0; tcc < 2; ++tcc)
            for (uint32_t rep = 0; rep < 4; ++rep) {
                uint32_t cf = rnd();
                uint64_t t0 = tex0v(PS2_PSMCT32, 1, 4, 4, tcc, tfx, 0, 0, 0);
                ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
                uint32_t ox = (tfx * 2 + tcc) * 16, oy = rep * 16;
                tsprite(ox, oy, ox + 16, oy + 16, 0, 0, 16 * 16, 16 * 16, cf);
                flush();
                for (uint32_t y = 0; y < 16; ++y)
                    for (uint32_t x = 0; x < 16; ++x) {
                        uint32_t e = ref_tfx(tfx, tcc, cf, ref_texel(t0, x, y));
                        ++total;
                        if (*pix(ox + x, oy + y) != e) {
                            if (!bad) printf("  tfx %u tcc %u: %08x expected %08x (cf %08x ct %08x)\n", tfx, tcc, *pix(ox + x, oy + y), e, cf, ref_texel(t0, x, y));
                            ++bad;
                        }
                    }
            }
    CHECK_EQ(bad, 0);
    printf("  texture function: %u/%u pixels differ (TFX 0..3 x TCC 0..1)\n", bad, total);
}

static int32_t ref_wrap(int32_t c, uint32_t mode, uint32_t size, uint32_t mn, uint32_t mx) {
    if (mode == 0) return c & (int32_t)(size - 1);
    if (mode == 1) return c < 0 ? 0 : c > (int32_t)size - 1 ? (int32_t)size - 1 : c;
    if (mode == 2) return c < (int32_t)mn ? (int32_t)mn : c > (int32_t)mx ? (int32_t)mx : c;
    return (int32_t)(((uint32_t)c & mn) | mx);
}

/* Bilinear reference (same 4-bit weight formula as the renderers, to confirm
 * on hardware), REPEAT on a 16x16 texture, coordinates in 1/16 texel. */
static uint32_t ref_bilinear(uint64_t t0, int32_t u16, int32_t v16) {
    u16 -= 8;
    v16 -= 8;
    int32_t fu = u16 & 15, fv = v16 & 15, ua = u16 >> 4, va = v16 >> 4;
    uint32_t c[4] = {ref_texel(t0, (uint32_t)(ua & 15), (uint32_t)(va & 15)), ref_texel(t0, (uint32_t)((ua + 1) & 15), (uint32_t)(va & 15)),
                     ref_texel(t0, (uint32_t)(ua & 15), (uint32_t)((va + 1) & 15)), ref_texel(t0, (uint32_t)((ua + 1) & 15), (uint32_t)((va + 1) & 15))};
    uint32_t e = 0;
    for (int ch = 0; ch < 4; ++ch) {
        int32_t s = (int32_t)(c[0] >> (8 * ch) & 255u) * (16 - fu) * (16 - fv) + (int32_t)(c[1] >> (8 * ch) & 255u) * fu * (16 - fv) +
                    (int32_t)(c[2] >> (8 * ch) & 255u) * (16 - fu) * fv + (int32_t)(c[3] >> (8 * ch) & 255u) * fu * fv;
        e |= (uint32_t)(s >> 8) << (8 * ch);
    }
    return e;
}

static void texture_wrap_and_filter(void) {
    clear();
    tex_env();
    fill_texture(PS2_PSMCT32, 1, 16, 16);
    uint64_t t0 = tex0v(PS2_PSMCT32, 1, 4, 4, 1, 1, 0, 0, 0);
    static const uint32_t mn[4] = {0, 0, 3, 7}, mx[4] = {0, 0, 9, 8};
    uint32_t bad = 0;
    for (uint32_t m = 0; m < 4; ++m) {
        ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
        ps2_gs_write(&gs, PS2_GS_CLAMP_1, m | m << 2 | (uint64_t)mn[m] << 4 | (uint64_t)mx[m] << 14 | (uint64_t)mn[m] << 24 |
                                              (uint64_t)mx[m] << 34);
        uint32_t ox = m * 64;
        tsprite(ox, 0, ox + 48, 48, 0, 0, 48 * 16, 48 * 16, 0); /* texels 0..47 on a 16x16 texture */
        flush();
        for (uint32_t y = 0; y < 48; ++y)
            for (uint32_t x = 0; x < 48; ++x) {
                uint32_t e = ref_texel(t0, (uint32_t)ref_wrap((int32_t)x, m, 16, mn[m], mx[m]), (uint32_t)ref_wrap((int32_t)y, m, 16, mn[m], mx[m]));
                if (*pix(ox + x, y) != e) ++bad;
            }
    }
    CHECK_EQ(bad, 0);
    printf("  wrap modes: %u/9216 pixels differ (REPEAT, CLAMP, REGION_CLAMP, REGION_REPEAT)\n", bad);

    /* mirrored sprite (U decreasing to the right): U0 + floor((16 X - X0)(U1 - U0) / (X1 - X0)),
     * a floor of negative values */
    clear();
    tex_env();
    fill_texture(PS2_PSMCT32, 1, 16, 16);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(0, 100, 37, 101, 16 * 16, 0, 0, 16, 0); /* 37 pixels: floor and truncation pick different texels (x = 7) */
    flush();
    uint32_t mbad = 0;
    for (uint32_t x = 0; x < 37; ++x) {
        int32_t num = (int32_t)(16 * x) * -256, u16 = 256 + (num - 591) / 592; /* floor of num / 592, num <= 0 */
        if (*pix(x, 100) != ref_texel(t0, (uint32_t)(u16 >> 4) & 15u, 0)) ++mbad;
    }
    CHECK_EQ(mbad, 0);

    /* bilinear magnification x2.5 with a fractional start (u = 0.3 texel),
     * REPEAT: same 4-bit weight formula as the shader (to confirm on hardware) */
    clear();
    tex_env();
    fill_texture(PS2_PSMCT32, 1, 16, 16);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    ps2_gs_write(&gs, PS2_GS_TEX1_1, 1u | 1u << 5); /* LCM 1, K 0: LOD 0 -> MMAG = LINEAR */
    uint32_t u0 = 5, v0 = 11; /* 1/16 texel */
    tsprite(0, 0, 40, 40, u0, v0, u0 + 16 * 16, v0 + 16 * 16, 0);
    flush();
    bad = 0;
    for (uint32_t y = 0; y < 40; ++y)
        for (uint32_t x = 0; x < 40; ++x) {
            uint32_t e = ref_bilinear(t0, (int32_t)u0 + (int32_t)(x * 16 * 256 / (40 * 16)), (int32_t)v0 + (int32_t)(y * 16 * 256 / (40 * 16)));
            if (*pix(x, y) != e) {
                if (!bad) printf("  bilinear (%u, %u): %08x expected %08x\n", x, y, *pix(x, y), e);
                ++bad;
            }
        }
    CHECK_EQ(bad, 0);
    printf("  bilinear: %u/1600 pixels differ\n", bad);
    /* LOD = K = 1 > 0: the minification filter MMIN applies, not MMAG
     * (pass 0: MMAG linear, MMIN nearest; pass 1: MMAG nearest, MMIN linear) */
    for (uint32_t pass = 0; pass < 2; ++pass) {
        clear();
        tex_env();
        fill_texture(PS2_PSMCT32, 1, 16, 16);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
        ps2_gs_write(&gs, PS2_GS_TEX1_1, 1u | (pass ? 0u : 1u << 5) | (pass ? 1u : 0u) << 6 | (uint64_t)16 << 32);
        tsprite(0, 0, 40, 40, u0, v0, u0 + 16 * 16, v0 + 16 * 16, 0);
        flush();
        bad = 0;
        for (uint32_t y = 0; y < 40; ++y)
            for (uint32_t x = 0; x < 40; ++x) {
                int32_t u16 = (int32_t)u0 + (int32_t)(x * 16 * 256 / (40 * 16)), v16 = (int32_t)v0 + (int32_t)(y * 16 * 256 / (40 * 16));
                uint32_t e = pass ? ref_bilinear(t0, u16, v16) : ref_texel(t0, (uint32_t)(u16 >> 4) & 15u, (uint32_t)(v16 >> 4) & 15u);
                bad += *pix(x, y) != e;
            }
        CHECK_EQ(bad, 0);
    }
    /* mipmap levels are counted (level 0 used) */
    Ps2RenderStats before = stats();
    ps2_gs_write(&gs, PS2_GS_TEX1_1, 1u << 2 | 2u << 6); /* MXL 1, MMIN NEAREST_MIPMAP_NEAREST */
    tsprite(0, 0, 4, 4, 0, 0, 64, 64, 0);
    flush();
    Ps2RenderStats after = stats();
    CHECK_EQ(after.unsupported[PS2_RU_MIPMAP] - before.unsupported[PS2_RU_MIPMAP], 1);
}

/* Triangles: texture whose texel (u, v) holds u | v << 8, so the sampled
 * texel can be read back. Reference: exact barycentric interpolation of
 * U, V (UV mode) or S, T, Q then division (STQ mode, perspective) at the
 * integer sample. The GPU interpolates in float: a texel next to the
 * reference one is accepted only near a texel boundary. */
static void texture_triangles(void) {
    uint32_t far = 0, near = 0, total = 0;
    for (int mode = 0; mode < 2; ++mode)
        for (int n = 0; n < 40; ++n) {
            clear();
            tex_env();
            for (uint32_t y = 0; y < 64; ++y)
                for (uint32_t x = 0; x < 64; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, x | y << 8 | 0x80000000u);
            uint64_t t0 = tex0v(PS2_PSMCT32, 1, 6, 6, 1, 1, 0, 0, 0);
            ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
            ps2_gs_write(&gs, PS2_GS_CLAMP_1, 1 | 1 << 2); /* CLAMP: no wrap ambiguity at the borders */
            ps2_gs_write(&gs, PS2_GS_PRIM, 3 | 1u << 4 | (mode == 0 ? 1u << 8 : 0));
            double vx[3], vy[3], s[3], t[3], q[3];
            for (int i = 0; i < 3; ++i) {
                vx[i] = (double)(rnd() % (200 * 16)) / 16.0;
                vy[i] = (double)(rnd() % (200 * 16)) / 16.0;
                if (mode == 0) {
                    uint32_t u16 = rnd() % (64 * 16), v16 = rnd() % (64 * 16);
                    s[i] = u16 / 16.0; t[i] = v16 / 16.0; q[i] = 1.0;
                    uv(u16, v16);
                } else {
                    float qf = 0.5f + (float)(rnd() % 1000) / 500.0f, sf = (float)(rnd() % 1000) / 1000.0f, tf = (float)(rnd() % 1000) / 1000.0f;
                    float sq = sf * qf, tq = tf * qf;
                    uint32_t sb, tb, qb;
                    memcpy(&sb, &sq, 4); memcpy(&tb, &tq, 4); memcpy(&qb, &qf, 4);
                    ps2_gs_write(&gs, PS2_GS_ST, sb | (uint64_t)tb << 32);
                    ps2_gs_write(&gs, PS2_GS_RGBAQ, 0x80808080u | (uint64_t)qb << 32); /* RGBAQ carries Q */
                    s[i] = sq; t[i] = tq; q[i] = qf;
                }
                xyz((uint32_t)(vx[i] * 16), (uint32_t)(vy[i] * 16), 0, 1);
            }
            flush();
            double area = (vx[1] - vx[0]) * (vy[2] - vy[0]) - (vy[1] - vy[0]) * (vx[2] - vx[0]);
            if (fabs(area) < 64) continue;
            for (uint32_t y = 0; y < 200; ++y)
                for (uint32_t x = 0; x < 200; ++x) {
                    uint32_t got = *pix(x, y);
                    if (!got) continue; /* not covered (coverage is tested elsewhere) */
                    double w0 = ((vx[1] - x) * (vy[2] - y) - (vy[1] - y) * (vx[2] - x)) / area;
                    double w1 = ((vx[2] - x) * (vy[0] - y) - (vy[2] - y) * (vx[0] - x)) / area;
                    double w2 = 1 - w0 - w1;
                    double S = w0 * s[0] + w1 * s[1] + w2 * s[2], T = w0 * t[0] + w1 * t[1] + w2 * t[2], Q = w0 * q[0] + w1 * q[1] + w2 * q[2];
                    double u = mode == 0 ? S : S / Q * 64, v = mode == 0 ? T : T / Q * 64;
                    int eu = (int)floor(u), ev = (int)floor(v);
                    eu = eu < 0 ? 0 : eu > 63 ? 63 : eu;
                    ev = ev < 0 ? 0 : ev > 63 ? 63 : ev;
                    int gu = (int)(got & 255u), gv = (int)(got >> 8 & 255u);
                    ++total;
                    if (gu == eu && gv == ev) continue;
                    /* off by one texel, allowed only within 1/32 texel of the boundary */
                    double du = u - floor(u), dv = v - floor(v);
                    int bu = gu != eu, bv = gv != ev;
                    if (abs(gu - eu) <= 1 && abs(gv - ev) <= 1 && (!bu || du < 1.0 / 32 || du > 1 - 1.0 / 32) &&
                        (!bv || dv < 1.0 / 32 || dv > 1 - 1.0 / 32))
                        ++near;
                    else {
                        if (far < 5) printf("  triangle %s: (%u, %u) texel (%d, %d), expected (%d, %d) u %.4f v %.4f\n",
                                            mode ? "STQ" : "UV", x, y, gu, gv, eu, ev, u, v);
                        if (far == 0) for (int i = 0; i < 3; ++i) printf("    v%d (%.4f, %.4f) s %.5f t %.5f q %.5f\n", i, vx[i], vy[i], s[i], t[i], q[i]);
                        ++far;
                    }
                }
        }
    CHECK_EQ(far, 0);
    CHECK(near * 100 <= total); /* boundary cases stay rare */
    printf("  textured triangles (UV and STQ): %u pixels, %u off by one texel at a boundary, %u wrong\n", total, near, far);
}

/* Sprite in STQ mode: S, T interpolated across the rectangle (S from the
 * vertex of that x, T from the vertex of that y). The texel centres are
 * hit (u = x + 0.5), so the result is exact. */
static void texture_stq_sprite(void) {
    clear();
    tex_env();
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 64; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, x | y << 8 | 0x80000000u);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 1, 6, 6, 1, 1, 0, 0, 0));
    ps2_gs_write(&gs, PS2_GS_PRIM, 6 | 1u << 4); /* sprite, TME, STQ */
    float st0[2] = {0.5f / 64, 0.5f / 64}, st1[2] = {64.5f / 64, 64.5f / 64}, q = 1.0f;
    uint32_t a, b, qb;
    memcpy(&qb, &q, 4);
    memcpy(&a, &st0[0], 4); memcpy(&b, &st0[1], 4);
    ps2_gs_write(&gs, PS2_GS_ST, a | (uint64_t)b << 32);
    ps2_gs_write(&gs, PS2_GS_RGBAQ, 0x80808080u | (uint64_t)qb << 32);
    xyz(0, 0, 0, 1);
    memcpy(&a, &st1[0], 4); memcpy(&b, &st1[1], 4);
    ps2_gs_write(&gs, PS2_GS_ST, a | (uint64_t)b << 32);
    xyz(64 << 4, 32 << 4, 0, 1); /* 64 x 32 pixels: T reaches 32.5 / 64 at the bottom */
    flush();
    uint32_t bad = 0;
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 0; x < 64; ++x) {
            uint32_t e = x | (y * 2) << 8 | 0x80000000u; /* v = 0.5 + y * 64 / 32 */
            if (*pix(x, y) != e) ++bad;
        }
    CHECK_EQ(bad, 0);
}

/* A texture read from what pending primitives draw: they are drawn first. */
static void render_to_texture(void) {
    clear();
    tex_env();
    sprite(0, 0, 0, 16, 16, 0x8040a0c0u, 0); /* into the frame at FBP 0 */
    Ps2RenderStats before = stats();
    ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)FBW << 14 | (uint64_t)4 << 26 | (uint64_t)4 << 30 | (uint64_t)1 << 34 |
                                         (uint64_t)1 << 35); /* TBP0 0 = frame, CT32, 16x16, DECAL */
    tsprite(0, 100, 16, 116, 0, 0, 16 * 16, 16 * 16, 0);
    flush();
    Ps2RenderStats after = stats();
    if (kVulkan) CHECK_EQ(after.flushes - before.flushes, 2);
    int ok = 1;
    for (uint32_t y = 0; y < 16; ++y)
        for (uint32_t x = 0; x < 16; ++x) ok &= *pix(x, 100 + y) == 0x8040a0c0u;
    CHECK(ok);
}

/* Only the local memory pages a texture can read are sent to the GPU at a
 * flush (DEC-042). REGION_REPEAT / REGION_CLAMP reach texels outside the
 * 2^TW x 2^TH texture (here u = 600, v = 300 with TW = TH = 0, buffer width
 * 64): a texel changed there between two flushes must be seen. */
static void texture_pages(void) {
    clear();
    tex_env();
    uint64_t t0 = tex0v(PS2_PSMCT32, 1, 0, 0, 1, 1, 0, 0, 0);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    ps2_gs_write(&gs, PS2_GS_CLAMP_1, 3 | 2 << 2 | (uint64_t)600 << 14 | (uint64_t)300 << 24 | (uint64_t)300 << 34);
    ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, 600, 300, 0x80112233u);
    tsprite(0, 0, 4, 1, 0, 0, 4 * 16, 16, 0x80808080u);
    flush();
    ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, 600, 300, 0x80445566u);
    tsprite(0, 1, 4, 2, 0, 0, 4 * 16, 16, 0x80808080u);
    flush();
    int ok = 1;
    for (uint32_t x = 0; x < 4; ++x) ok &= *pix(x, 0) == 0x80112233u && *pix(x, 1) == 0x80445566u;
    CHECK(ok);
    /* texture at the end of local memory: its rows wrap to block 0 */
    clear();
    tex_env();
    ps2_gs_write(&gs, PS2_GS_CLAMP_1, 0);
    uint32_t tbp = 16384u - 32u; /* last page */
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tbp | (uint64_t)1 << 14 | (uint64_t)6 << 26 | (uint64_t)6 << 30 | (uint64_t)1 << 34 | (uint64_t)1 << 35);
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 64; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, tbp, 1, x, y, 0x80000000u | y << 8 | x);
    tsprite(0, 0, 64, 64, 0, 0, 64 * 16, 64 * 16, 0x80808080u);
    flush();
    int bad = 0;
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 64; ++x) bad += *pix(x, y) != (0x80000000u | y << 8 | x);
    CHECK_EQ(bad, 0);
}

static void textures(void) {
    texture_formats();
    texture_function();
    texture_wrap_and_filter();
    texture_triangles();
    texture_stq_sprite();
    render_to_texture();
    texture_pages();
}

/* ---- lines (DEC-089) ------------------------------------------------------
 * One pixel per step of the major axis, the end point excluded, the row (or
 * column) whose sample lies within half a pixel of the line (half up). */
static void lines(void) {
    Ps2RenderStats before = stats();
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_PRIM, 1);                     /* flat: colour of the kick vertex */
    rgba(0x11111111u); xyz(10 * 16, 20 * 16, 0, 1);
    rgba(0xff00ff00u); xyz(50 * 16, 20 * 16, 0, 1);
    flush();
    CHECK_EQ(*pix(10, 20), 0xff00ff00u);
    CHECK_EQ(*pix(49, 20), 0xff00ff00u);
    CHECK_EQ(*pix(50, 20), 0u);
    CHECK_EQ(*pix(9, 20), 0u);
    CHECK_EQ(*pix(30, 19), 0u);
    CHECK_EQ(*pix(30, 21), 0u);
    /* vertical */
    rgba(0xff0000ffu); xyz(30 * 16, 40 * 16, 0, 1);
    xyz(30 * 16, 80 * 16, 0, 1);
    flush();
    CHECK_EQ(*pix(30, 40), 0xff0000ffu);
    CHECK_EQ(*pix(30, 79), 0xff0000ffu);
    CHECK_EQ(*pix(30, 80), 0u);
    CHECK_EQ(*pix(29, 60), 0u);
    CHECK_EQ(*pix(31, 60), 0u);
    /* slope 1/2, x-major: exactly one pixel in each column, row floor(y + 0.5) */
    rgba(0xffffffffu); xyz(0, 100 * 16, 0, 1);
    xyz(64 * 16, 132 * 16, 0, 1);
    flush();
    int bad = 0;
    for (uint32_t x = 0; x < 64; ++x) {
        uint32_t want = 100 + (2 * x + 2) / 4; /* floor(100 + x / 2 + 1 / 2) */
        for (uint32_t y = 95; y < 140; ++y) bad += (*pix(x, y) != 0) != (y == want);
    }
    CHECK_EQ(bad, 0);
    for (uint32_t y = 95; y < 140; ++y) CHECK_EQ(*pix(64, y), 0u);
    /* Gouraud (IIP): red from 0 to 255 along the line */
    ps2_gs_write(&gs, PS2_GS_PRIM, 1 | 1u << 3);
    rgba(0xff000000u); xyz(0, 200 * 16, 0, 1);
    rgba(0xff0000ffu); xyz(128 * 16, 200 * 16, 0, 1);
    flush();
    int maxdiff = 0;
    for (uint32_t x = 0; x < 128; ++x) {
        int r = (int)(*pix(x, 200) & 0xffu), want = (int)(255u * x / 128u), d = r > want ? r - want : want - r;
        if (d > maxdiff) maxdiff = d;
    }
    CHECK(maxdiff <= 2);
    /* zero length: nothing */
    ps2_gs_write(&gs, PS2_GS_PRIM, 1);
    rgba(0xffffffffu); xyz(220 * 16, 220 * 16, 0, 1);
    xyz(220 * 16, 220 * 16, 0, 1);
    flush();
    CHECK_EQ(*pix(220, 220), 0u);
    Ps2RenderStats after = stats();
    CHECK_EQ(after.lines - before.lines, 4);
    CHECK_EQ(after.unsupported[PS2_RU_LINE], before.unsupported[PS2_RU_LINE]);
}

static void run_all(int only_textures) {
    if (!only_textures) {
        coverage_sprites();
        coverage_triangles();
        flat_shading();
        gouraud();
        fog();
        blending();
        tests_and_masks();
        ordering_and_flush();
        lines();
    }
    textures();
}

#ifndef PS2_TEST_SW
/* ---- internal resolution (DEC-064, Vulkan only) ---------------------------
 * The displayed 64x32 frame drawn again 2x larger: the picture is 128x64,
 * flat areas give 2x2 blocks of the GS colour, edges get finer steps, local
 * memory keeps the GS-resolution result, transfers reach the larger image,
 * and scale 1 gives the GS picture back. */
static uint8_t hd_img[128 * 64 * 4], hd_ref[64 * 32 * 4];
static const uint8_t* hd_px(const uint8_t* img, uint32_t w, uint32_t x, uint32_t y) { return &img[4 * (y * w + x)]; }
static int is_rgb(const uint8_t* p, uint8_t r, uint8_t g, uint8_t b) { return p[0] == r && p[1] == g && p[2] == b; }
#ifndef PS2_TEST_SW
/* ---- DEC-159: shown buffers drawn at the larger size only -----------------
 * The scene of hd_native drawn twice, with the console-resolution pass and
 * without it: the same picture; local memory, read after (flush), the same
 * (sprites on whole GS pixels, a 1:1 texture: each GS pixel's first larger
 * pixel has its exact value); the picture alone reads nothing back. Then a
 * sprite drawn into another buffer with the shown one as its texture (a
 * render-to-texture copy) gets its pixels before they reach local memory. */
static void lazy_lo_test(void) {
    static uint8_t img[2][100 * 50 * 4], scratch[100 * 50 * 4];
    static uint32_t lo[2][64 * 32], cp[2][64 * 32];
    uint64_t only[2] = {0, 0}, ups[2] = {0, 0}, ups_tex[2] = {0, 0}, pic_ups[2] = {0, 0};
    if (!ps2_gpu_set_lazy_lo(vk, 1)) { /* backend without it (DEC-159: Vulkan only) */
        printf("  shown buffer at the larger size only: not on this backend\n");
        return;
    }
    int lazy_ok = 1;
    for (int lazy = 0; lazy < 2; ++lazy) {
        clear();
        env();
        lazy_ok &= ps2_gpu_set_lazy_lo(vk, lazy) == lazy;
        ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
        ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
        ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
        uint32_t w = 0, h = 0;
        ps2_gpu_set_native(vk, 100, 50);
        CHECK_EQ(ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0), 1);
        Ps2GpuHdStats a = ps2_gpu_hd_stats(vk);
        sprite(0, 0, 0, 32, 16, 0x000000ffu, 0);
        CHECK_EQ(ps2_gs_display_field(&gs, scratch, 100 * 50, &w, &h, 0), 1);
        tex_env();
        rng = 0x9e3779b97f4a7c15ull; /* the same texture both times */
        fill_texture(PS2_PSMCT32, 1, 64, 64);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 1, 6, 6, 1, 1, 0, 0, 0));
        tsprite(0, 16, 64, 32, 0, 0, 64 << 4, 16 << 4, 0x80808080u);
        CHECK_EQ(ps2_gs_display_field(&gs, img[lazy], 100 * 50, &w, &h, 0), 1);
        Ps2GpuHdStats a2 = ps2_gpu_hd_stats(vk);
        CHECK_EQ(ps2_gs_display_field(&gs, scratch, 100 * 50, &w, &h, 0), 1); /* the same picture again, nothing drawn */
        CHECK(memcmp(scratch, img[lazy], sizeof scratch) == 0);
        Ps2GpuHdStats b = ps2_gpu_hd_stats(vk);
        pic_ups[lazy] = b.lo_catch_ups - a2.lo_catch_ups;
        only[lazy] = b.hd_only - a.hd_only;
        ups[lazy] = b.lo_catch_ups - a.lo_catch_ups;
        /* the shown buffer (FBP 0) as a texture, copied 1:1 into FBP 128 */
        ps2_gs_write(&gs, PS2_GS_FRAME_1, 128u | (uint64_t)FBW << 16);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)FBW << 14 | (uint64_t)PS2_PSMCT32 << 20 | (uint64_t)6 << 26 | (uint64_t)5 << 30 | (uint64_t)1 << 34 |
                                             (uint64_t)1 << 35);
        tsprite(0, 0, 64, 32, 0, 0, 64 << 4, 32 << 4, 0x80808080u);
        flush();
        ups_tex[lazy] = ps2_gpu_hd_stats(vk).lo_catch_ups - b.lo_catch_ups;
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 64; ++x) {
                lo[lazy][y * 64 + x] = *pix(x, y);
                cp[lazy][y * 64 + x] = vram[fbat(128, x, y)];
            }
    }
    CHECK(lazy_ok);
    CHECK(memcmp(img[0], img[1], sizeof img[0]) == 0);
    CHECK(memcmp(lo[0], lo[1], sizeof lo[0]) == 0);
    CHECK(memcmp(cp[0], cp[1], sizeof cp[0]) == 0);
    CHECK(memcmp(cp[1], lo[1], sizeof lo[1]) == 0); /* the copy has the shown buffer's pixels */
    CHECK_EQ(only[0], 0);
    CHECK(only[1] >= 2);
    CHECK_EQ(pic_ups[1], 0);   /* a picture reads the larger image only */
    CHECK(ups[1] <= 1);        /* the second sprite's rows read from local memory (area held grown): one reduction first */
    CHECK(ups_tex[1] >= 1);    /* the texture read brought them back */
    CHECK_EQ(ups_tex[0], 0);
    printf("  shown buffer at the larger size only: %llu flushes, %llu reductions when read as a texture\n", (unsigned long long)only[1],
           (unsigned long long)ups_tex[1]);
    CHECK_EQ(ps2_gpu_set_scale(vk, 1), 1);
    ps2_gpu_set_native(vk, 0, 0);
    ps2_gpu_set_lazy_lo(vk, 0);
}
/* ---- DEC-173: larger image taken back in one pass or by copies ------------
 * The same drawing at scales whole or not, by axis, taken back both ways when
 * the shown buffer is read as a texture: the same pixels, all of them. */
static void pick_pass_test(void) {
    static const uint32_t size[][2] = {{65, 33}, {72, 32}, {100, 50}, {113, 61}, {128, 64}, {251, 97}};
    static uint32_t lo[2][64 * 32];
    static uint8_t img[251 * 97 * 4];
    if (!ps2_gpu_set_lazy_lo(vk, 1)) return;
    const uint64_t e0 = stats().api_errors;
    uint64_t ups[2] = {0, 0};
    for (size_t s = 0; s < sizeof size / sizeof size[0]; ++s) {
        for (int pass = 0; pass < 2; ++pass) {
            clear();
            env();
            ps2_gpu_set_pick_pass(vk, pass);
            ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
            ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
            ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
            uint32_t w = 0, h = 0;
            ps2_gpu_set_native(vk, (int)size[s][0], (int)size[s][1]);
            ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0);
            sprite(0, 0, 0, 8, 8, 0x000000ffu, 0);
            ps2_gs_display_field(&gs, img, 251 * 97, &w, &h, 0);
            rng = 0x51ed270b3a7c9d11ull + s;
            const uint64_t u = ps2_gpu_hd_stats(vk).lo_catch_ups;
            for (int k = 0; k < 4; ++k) { /* several reductions, areas not at the origin too */
                tex_env();
                ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16);
                for (uint32_t i = 0; i < 60; ++i) {
                    const uint32_t x = rnd() % 62, y = rnd() % 30;
                    sprite(0, x, y, x + 1 + rnd() % (63 - x), y + 1 + rnd() % (31 - y), rnd(), 0);
                }
                ps2_gs_write(&gs, PS2_GS_FRAME_1, 128u | (uint64_t)FBW << 16);
                ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)FBW << 14 | (uint64_t)PS2_PSMCT32 << 20 | (uint64_t)6 << 26 | (uint64_t)5 << 30 |
                                                     (uint64_t)1 << 34 | (uint64_t)1 << 35);
                tsprite(0, 0, 64, 32, 0, 0, 64 << 4, 32 << 4, 0x80808080u);
                flush();
            }
            ups[pass] += ps2_gpu_hd_stats(vk).lo_catch_ups - u;
            for (uint32_t y = 0; y < 32; ++y)
                for (uint32_t x = 0; x < 64; ++x) lo[pass][y * 64 + x] = *pix(x, y);
        }
        int filled = 0;
        for (uint32_t i = 0; i < 64 * 32; ++i) filled += lo[1][i] != 0;
        CHECK(filled > 1500);
        CHECK(memcmp(lo[0], lo[1], sizeof lo[0]) == 0);
    }
    CHECK(ups[0] >= 6);
    CHECK_EQ(ups[0], ups[1]);
    CHECK_EQ(stats().api_errors - e0, 0);
    printf("  larger image taken back in one pass: %llu reductions, the same pixels as by copies\n", (unsigned long long)ups[1]);
    ps2_gpu_set_pick_pass(vk, 1);
    ps2_gpu_set_scale(vk, 1);
    ps2_gpu_set_native(vk, 0, 0);
    ps2_gpu_set_lazy_lo(vk, 0);
}
/* ---- DEC-163: a large batch after a catch-up -------------------------------
 * The shown buffer is only in its larger image (DEC-159); a batch much larger
 * than any before reads it as a texture. Bringing the buffer up to date
 * submits work, so the batch's data goes into the next frame's buffers: they
 * must have been sized for it (nothing dropped, the same pixels). */
static void large_batch_test(void) {
    enum { SPRITES = 80000 }; /* more than any test before: no buffer is that large yet */
    static uint32_t out[2][64 * 32];
    if (!ps2_gpu_set_lazy_lo(vk, 1)) return;
    const uint64_t e0 = stats().api_errors;
    uint64_t ups = 0;
    for (int lazy = 0; lazy < 2; ++lazy) {
        clear();
        env();
        ps2_gpu_set_lazy_lo(vk, lazy);
        ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
        ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
        ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
        static uint8_t img[100 * 50 * 4];
        uint32_t w = 0, h = 0;
        ps2_gpu_set_native(vk, 100, 50);
        ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0);
        sprite(0, 0, 0, 8, 8, 0x000000ffu, 0);
        ps2_gs_display_field(&gs, img, 100 * 50, &w, &h, 0);
        rng = 0x123456789abcdefull;
        for (uint32_t i = 0; i < 40; ++i) { /* flat, on whole pixels of both sizes */
            const uint32_t x = rnd() % 15 * 4, y = rnd() % 7 * 4;
            sprite(0, x, y, x + 4, y + 4, rnd(), 0);
        }
        tex_env();
        ps2_gs_write(&gs, PS2_GS_FRAME_1, 128u | (uint64_t)FBW << 16);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)FBW << 14 | (uint64_t)PS2_PSMCT32 << 20 | (uint64_t)6 << 26 | (uint64_t)5 << 30 | (uint64_t)1 << 34 |
                                             (uint64_t)1 << 35);
        ups = ps2_gpu_hd_stats(vk).lo_catch_ups;
        for (uint32_t i = 0; i < SPRITES; ++i) {
            const uint32_t x = i % 64, y = i / 64 % 32;
            tsprite(x, y, x + 1, y + 1, x << 4, y << 4, (x + 1) << 4, (y + 1) << 4, 0x80808080u);
        }
        flush();
        ups = ps2_gpu_hd_stats(vk).lo_catch_ups - ups;
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 64; ++x) out[lazy][y * 64 + x] = vram[fbat(128, x, y)];
    }
    int filled = 0;
    for (uint32_t i = 0; i < 64 * 32; ++i) filled += out[1][i] != 0;
    CHECK_EQ(stats().api_errors - e0, 0);
    CHECK(filled > 200);
    CHECK(ups >= 1);
    CHECK(memcmp(out[0], out[1], sizeof out[0]) == 0);
    printf("  large batch after a catch-up: %d pixels, %llu catch-up, %llu uploads dropped\n", filled, (unsigned long long)ups, (unsigned long long)(stats().api_errors - e0));
    ps2_gpu_set_scale(vk, 1);
    ps2_gpu_set_native(vk, 0, 0);
    ps2_gpu_set_lazy_lo(vk, 0);
}
/* ---- DEC-160: local copies on the GPU ----------------------------------------
 * Drawn pixels copied local -> local (TRXDIR 2), then host transfers over the
 * copy: a whole PSMT8 block (local memory takes it over, nothing read back)
 * and a few PSMT4 pixels inside a block (the bits written kept from local
 * memory), then the copy read as a texture. Local memory and the frame must
 * be those of the copy through local memory. */
static void host_write(uint32_t psm, uint32_t dbp, uint32_t dbw, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)dbp << 32 | (uint64_t)dbw << 48 | (uint64_t)psm << 56);
    ps2_gs_write(&gs, PS2_GS_TRXPOS, (uint64_t)x << 32 | (uint64_t)y << 48);
    ps2_gs_write(&gs, PS2_GS_TRXREG, w | (uint64_t)h << 32);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 0);
    const uint32_t bits = psm == PS2_PSMT4 ? 4u : psm == PS2_PSMT8 ? 8u : 32u;
    for (uint32_t i = 0; i < w * h * bits / 64u; ++i) ps2_gs_write(&gs, PS2_GS_HWREG, (uint64_t)rnd() << 32 | rnd());
}
/* DEC-166: the game reads a few pixels of a buffer just drawn (TRXDIR 1):
 * straight from the GPU, then again through local memory; both must be the
 * same, and so must what is drawn afterwards. Some reads fall outside what
 * was drawn or near pixels a host transfer wrote: the usual path answers. */
static void read_pixels(uint32_t psm, uint32_t bp, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t* out) {
    ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)bp | (uint64_t)FBW << 16 | (uint64_t)psm << 24);
    ps2_gs_write(&gs, PS2_GS_TRXPOS, x | (uint64_t)y << 16);
    ps2_gs_write(&gs, PS2_GS_TRXREG, w | (uint64_t)h << 32);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 1);
    CHECK_EQ(ps2_gs_trx_read(&gs, (uint8_t*)out, w * h / 4u), w * h / 4u);
    CHECK(!gs.trx_read);
}
static void read_rect_test(void) {
    int (*const peek)(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t*) = gs.read_rect;
    CHECK(peek != NULL);
    const uint64_t p0 = stats().peeks, r0 = stats().resolves;
    uint64_t peek_resolves = 0;
    int bad = 0, seen = 0;
    clear();
    env();
    ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | 2u << 17); /* ZTE, GEQUAL */
    for (uint32_t n = 0; n < 300; ++n) {
        if (n % 60 == 0) clear();
        for (uint32_t i = 0, k = 1 + rnd() % 4; i < k; ++i) {
            const uint32_t x = rnd() % 200, y = rnd() % 200;
            sprite(0, x, y, x + 1 + rnd() % 56, y + 1 + rnd() % 56, rnd(), rnd());
        }
        if (n % 25 == 24) host_write(PS2_PSMCT32, 0, FBW, rnd() % 200, rnd() % 200, 16, 8);
        const uint32_t z = rnd() % 2, psm = z ? PS2_PSMZ32 : PS2_PSMCT32, bp = z ? ZBP * 32 : 0;
        /* one in four past the buffer's width: the next row of pages */
        const uint32_t x = rnd() % 248 + (rnd() % 4 == 0 ? FBW * 64u : 0), y = rnd() % 248, w = 4u << rnd() % 2, h = 1 + rnd() % 8;
        uint32_t fast[64] = {0}, slow[64] = {0};
        const uint64_t p = stats().peeks;
        read_pixels(psm, bp, x, y, w, h, fast);
        if (stats().peeks != p) { /* again, nothing left to draw: no buffer read back, the same pixels */
            uint32_t again[64] = {0};
            const uint64_t r = stats().resolves;
            read_pixels(psm, bp, x, y, w, h, again);
            peek_resolves += stats().resolves - r;
            if (memcmp(again, fast, sizeof again) != 0) ++bad;
        }
        if (n % 3) continue; /* the next ones are drawn over buffers never read back */
        gs.read_rect = NULL;
        read_pixels(psm, bp, x, y, w, h, slow);
        gs.read_rect = peek;
        for (uint32_t i = 0; i < w * h; ++i) {
            seen |= slow[i] != 0;
            if (fast[i] != slow[i] && !bad++)
                printf("  read %u psm %x (%u,%u) + %u = %08x, local memory %08x\n", n, psm, x, y, i, fast[i], slow[i]);
        }
    }
    CHECK_EQ(bad, 0);
    CHECK(seen);
    CHECK(stats().peeks - p0 > 50);
    CHECK_EQ(peek_resolves, 0);
    printf("  small reads: %llu straight from the GPU (each repeated once), %llu read backs for the others and the comparison\n",
           (unsigned long long)(stats().peeks - p0), (unsigned long long)(stats().resolves - r0));
    env();
}
/* DEC-188: the title and the fights of Budokai 3 put their picture together
 * with strips that read the buffer just drawn: a region (REGION_CLAMP) of a
 * 1024 x 1024 texture, the Z buffer right after the region in local memory.
 * The strips read nothing of it: the same batches, read backs and picture as with
 * a texture of the region's own size. A region that does reach the Z buffer
 * gets the depths just drawn. */
static void region_strips(int region, uint32_t* out, uint64_t* reads, uint64_t* cuts) {
    clear();
    tex_env();
    rng = 0x3c6ef372fe94f82bull;
    ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | 1u << 17); /* ZTE, ALWAYS: Z written */
    ps2_gs_write(&gs, PS2_GS_FRAME_1, 32 | (uint64_t)FBW << 16); /* the picture read, then Z at ZBP = 64 */
    for (uint32_t i = 0; i < 40; ++i) {
        const uint32_t x = rnd() % 200, y = rnd() % 200;
        sprite(0, x, y, x + 1 + rnd() % 56, y + 1 + rnd() % 56, rnd(), rnd());
    }
    ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16);
    ps2_gs_write(&gs, PS2_GS_TEX1_1, 1u << 5); /* bilinear */
    ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0x44);
    const uint64_t size = region ? 10 : 8;
    ps2_gs_write(&gs, PS2_GS_TEX0_1, 32u * 32u | (uint64_t)FBW << 14 | size << 26 | size << 30 | (uint64_t)1 << 34 | (uint64_t)1 << 35);
    ps2_gs_write(&gs, PS2_GS_CLAMP_1, region ? 2 | 2 << 2 | (uint64_t)255 << 14 | (uint64_t)255 << 34 : 1 | 1 << 2);
    const Ps2RenderStats a = stats();
    for (uint32_t x = 0; x < 256; x += 32)
        for (uint32_t k = 0; k < 2; ++k) {
            ps2_gs_write(&gs, PS2_GS_PRIM, 6 | 1u << 4 | 1u << 8 | k << 6);
            rgba(0x80808080u);
            uv(x * 16 + 8, k * 16);
            xyz(x << 4, 0, 0, 1);
            uv((x + 32) * 16 + 8, (256 + k) * 16);
            xyz((x + 32) << 4, 256 << 4, 0, 1);
        }
#ifndef PS2_TEST_SW
    ps2_gs_write(&gs, PS2_GS_FRAME_1, 200 | (uint64_t)FBW << 16); /* another buffer: the strips are drawn */
    sprite(0, 0, 0, 1, 1, 0, 0);
#endif
    const Ps2RenderStats b = stats();
    *reads = b.resolves - a.resolves;
    *cuts = b.flushes - a.flushes;
    flush();
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x) out[y * 256 + x] = *pix(x, y);
}
static void region_bound_test(void) {
    static uint32_t img[2][65536];
    uint64_t reads[2] = {0, 0}, cuts[2] = {0, 0};
    for (int i = 0; i < 2; ++i) region_strips(i, img[i], &reads[i], &cuts[i]);
    uint32_t lit = 0;
    for (uint32_t i = 0; i < 65536; ++i) lit += (img[1][i] & 0xffffffu) != 0;
    CHECK(lit > 10000);
    CHECK_EQ(memcmp(img[0], img[1], sizeof img[0]), 0);
    if (kVulkan) { CHECK_EQ(reads[1], reads[0]); CHECK_EQ(cuts[1], cuts[0]); }
    printf("  strips of a region: %llu batches, %llu read backs\n", (unsigned long long)cuts[1], (unsigned long long)reads[1]);
    /* a region down to line 287: its last lines are the Z buffer's */
    clear();
    tex_env();
    ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | 1u << 17);
    ps2_gs_write(&gs, PS2_GS_FRAME_1, 32 | (uint64_t)FBW << 16);
    sprite(0, 0, 0, 256, 64, 0x80102030u, 0x00aabbccu);
    ps2_gs_write(&gs, PS2_GS_TEST_1, 0);
    ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, 32u * 32u | (uint64_t)FBW << 14 | (uint64_t)10 << 26 | (uint64_t)10 << 30 | (uint64_t)1 << 34 | (uint64_t)1 << 35);
    ps2_gs_write(&gs, PS2_GS_CLAMP_1, 2 | 2 << 2 | (uint64_t)255 << 14 | (uint64_t)287 << 34);
    tsprite(0, 0, 64, 32, 0, 256 * 16, 64 * 16, 288 * 16, 0x80808080u);
    flush();
    int bad = 0;
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 0; x < 64; ++x) bad += *pix(x, y) != 0x00aabbccu;
    CHECK_EQ(bad, 0);
    /* two regions of one texture (an atlas: the eyes of a menu's character),
     * read one after the other: the second must not come from a copy decoded
     * for the first, before its own pages were sent */
    bad = 0;
    for (uint32_t n = 0; n < 4; ++n) {
        tex_env();
        ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 2, 7, 7, 1, 1, 0, 0, 0));
        for (uint32_t y = 0; y < 128; ++y)
            for (uint32_t x = 0; x < 128; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 2, x, y, n << 24 | y << 8 | x);
        for (uint32_t k = 0; k < 2; ++k) {
            const uint32_t v0 = k ? 96 : 0;
            ps2_gs_write(&gs, PS2_GS_CLAMP_1, 2 | 2 << 2 | (uint64_t)127 << 14 | (uint64_t)v0 << 24 | (uint64_t)(v0 + 31) << 34);
            tsprite(0, k * 32, 128, k * 32 + 32, 0, v0 * 16, 128 * 16, (v0 + 32) * 16, 0x80808080u);
            flush();
        }
        for (uint32_t y = 0; y < 64; ++y)
            for (uint32_t x = 0; x < 128; ++x) bad += *pix(x, y) != (n << 24 | (y < 32 ? y : y + 64) << 8 | x);
    }
    CHECK_EQ(bad, 0);
    env();
}
/* DEC-189: the Z buffer of a primitive that cannot use it (ZTST ALWAYS, ZMSK)
 * or only reads it (ZMSK): a texture kept where its lines would be is read in
 * the same batch, and nothing is brought back for it. */
static void unused_z_test(void) {
    uint64_t cuts[2], reads[2];
    int bad = 0;
    for (int i = 0; i < 2; ++i) {
        clear();
        tex_env();
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 256; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, ZBP * 32, FBW, x, y, 0x80000000u | y << 8 | x);
        ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP | (uint64_t)1 << 32);                /* ZMSK */
        ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | (i ? 2u : 1u) << 17);         /* ALWAYS, then GEQUAL */
        const Ps2RenderStats a = stats();
        sprite(0, 0, 0, 256, 64, 0x80102030u, 0xffffffffu);
        ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | 1u << 17);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, ZBP * 32u | (uint64_t)FBW << 14 | (uint64_t)8 << 26 | (uint64_t)5 << 30 | (uint64_t)1 << 34 | (uint64_t)1 << 35);
        tsprite(0, 64, 256, 96, 0, 0, 256 * 16, 32 * 16, 0x80808080u);
        ps2_gs_write(&gs, PS2_GS_FRAME_1, 200 | (uint64_t)FBW << 16); /* the batch is drawn */
        sprite(0, 0, 0, 1, 1, 0, 0);
        const Ps2RenderStats b = stats();
        cuts[i] = b.flushes - a.flushes;
        reads[i] = b.resolves - a.resolves;
        flush();
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 256; ++x) {
                bad += *pix(x, 64 + y) != (0x80000000u | y << 8 | x) || *pix(x, y) != 0x80102030u;
                bad += ps2_gs_read_pixel(vram, PS2_PSMCT32, ZBP * 32, FBW, x, y) != (0x80000000u | y << 8 | x);
            }
    }
    CHECK_EQ(bad, 0);
    if (kVulkan) { CHECK_EQ(cuts[0], 1); CHECK_EQ(reads[0], 0); CHECK_EQ(reads[1], 1); } /* 1: the frame buffer, whose area grows; not Z */
    env();
}
/* DEC-184: texture pages of local memory are sent to the GPU only when they
 * were written since. Random draws reading four textures (32-bit and 8-bit,
 * two pages each) while transfers, complete or stopped in the middle, local
 * copies and drawing into them change their pages: the same picture as when
 * everything is sent again before each draw (ps2_gpu_forget). Also ISSUE-154: a texture just drawn read back by a
 * flush that takes a new part of its buffer from local memory. */
static void kept_pages_test(void) {
    static uint64_t seen[2][100]; /* the picture every 4 steps */
    uint64_t sent[2], kept[2];
    const uint64_t miss = ps2_gpu_hd_stats(vk).pages_missed;
    for (int mode = 0; mode < 2; ++mode) {
        clear();
        ps2_gpu_forget(vk);
        tex_env();
        rng = 0x0fedcba987654321ull;
        const Ps2GpuHdStats a = ps2_gpu_hd_stats(vk);
        for (uint32_t n = 0; n < 400; ++n) {
            const uint32_t base = 4096 + n / 50 * 512; /* new ones now and then: one changed often is no longer decoded */
            if (n % 50 == 0)
                for (uint32_t t = 0; t < 4; ++t) host_write(PS2_PSMCT32, base + t * 64, 1, 0, 0, 64, 64);
            const uint32_t t = rnd() % 4, bp = base + t * 64, kind = rnd() % 8;
            uint32_t rest = 0;
            if (kind == 0) host_write(PS2_PSMCT32, bp, 1, rnd() % 32, rnd() % 32, 16, 8);
            else if (kind == 1) { /* half of a transfer now, the rest after the draw */
                host_write(PS2_PSMCT32, bp, 1, 0, 0, 64, 0);
                ps2_gs_write(&gs, PS2_GS_TRXREG, 64 | (uint64_t)32 << 32);
                ps2_gs_write(&gs, PS2_GS_TRXDIR, 0);
                for (rest = 512; rest; --rest) ps2_gs_write(&gs, PS2_GS_HWREG, (uint64_t)rnd() << 32 | rnd());
                rest = 512;
            } else if (kind == 2) { /* drawn into: its first page */
                ps2_gs_write(&gs, PS2_GS_FRAME_1, bp / 32 | (uint64_t)1 << 16);
                sprite(0, rnd() % 32, rnd() % 16, 33 + rnd() % 31, 17 + rnd() % 15, rnd(), 0);
                ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16);
            } else if (kind == 3) { /* copied from another one */
                ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)(base + (t + 1) % 4 * 64) | (uint64_t)1 << 16 | (uint64_t)bp << 32 | (uint64_t)1 << 48);
                ps2_gs_write(&gs, PS2_GS_TRXPOS, 0);
                ps2_gs_write(&gs, PS2_GS_TRXREG, 64 | (uint64_t)32 << 32);
                ps2_gs_write(&gs, PS2_GS_TRXDIR, 2);
            }
            for (uint32_t k = 0; k < 3; ++k) {
                const uint32_t s = k ? rnd() % 4 : t, x = rnd() % 192, y = rnd() % 192;
                if (rnd() % 3) ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)(base + s * 64) | (uint64_t)1 << 14 | (uint64_t)PS2_PSMCT32 << 20 |
                                                                    (uint64_t)6 << 26 | (uint64_t)6 << 30 | (uint64_t)1 << 34 | (uint64_t)1 << 35);
                else ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)(base + s * 64) | (uint64_t)2 << 14 | (uint64_t)PS2_PSMT8 << 20 |
                                                          (uint64_t)7 << 26 | (uint64_t)6 << 30 | (uint64_t)1 << 34 | (uint64_t)1 << 35);
                /* (of a transfer going on, what has arrived: its first 16 rows) */
                const uint32_t rows = rest && s == t ? 16 : 64;
                tsprite(x, y, x + 64, y + rows, 0, 0, 64 << 4, rows << 4, 0x80808080u);
                if (!mode) ps2_gpu_forget(vk);
            }
            if (mode) {
                /* the pending primitives drawn as in the game: a new frame buffer */
                ps2_gs_write(&gs, PS2_GS_FRAME_1, 200u | (uint64_t)1 << 16);
                sprite(0, 0, 0, 1, 1, 0, 0);
                ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16);
            }
            for (; rest; --rest) ps2_gs_write(&gs, PS2_GS_HWREG, (uint64_t)rnd() << 32 | rnd());
            if (n % 4 != 3) continue;
            ps2_gpu_flush(vk);
            uint64_t h = 14695981039346656037ull;
            for (uint32_t y = 0; y < 256; ++y)
                for (uint32_t x = 0; x < 256; ++x) h = (h ^ *pix(x, y)) * 1099511628211ull;
            seen[mode][n / 4] = h;
        }
        const Ps2GpuHdStats b = ps2_gpu_hd_stats(vk);
        sent[mode] = b.vram_uploads - a.vram_uploads;
        kept[mode] = b.vram_kept - a.vram_kept;
    }
    int bad = 0;
    for (int i = 0; i < 100; ++i) bad += seen[0][i] != seen[1][i];
    CHECK_EQ(bad, 0);
    flush();
    CHECK(kept[1] > 200);
    CHECK(sent[1] < sent[0]);
    CHECK_EQ(ps2_gpu_hd_stats(vk).pages_missed, miss);
    printf("  texture pages: same picture, %llu sent (%llu sending all of them), %llu kept\n", (unsigned long long)sent[1],
           (unsigned long long)sent[0], (unsigned long long)kept[1]);
}
/* DEC-185: triangles of the same drawing state share what it gives. Random
 * strips under changing states (texture, CLUT, blending, Z, scissor, a
 * texture inside the frame buffer drawn over): the same picture as when the
 * renderer is not told that the states are the same. */
static void (*same_prim)(void*, const Ps2GsPrim*);
static uint64_t same_told;
static void untold_prim(void* u, const Ps2GsPrim* p) {
    Ps2GsPrim q = *p;
    q.state = 0;
    same_prim(u, &q);
}
static void told_prim(void* u, const Ps2GsPrim* p) {
    static uint64_t last;
    same_told += p->state && p->state == last;
    last = p->state;
    same_prim(u, p);
}
static void same_state_test(void) {
    static uint64_t seen[2][60];
    same_prim = gs.prim;
    for (int mode = 0; mode < 2; ++mode) {
        clear();
        ps2_gpu_forget(vk);
        tex_env();
        gs.prim = mode ? told_prim : untold_prim;
        same_told = 0;
        rng = 0x5a17c0de12345ull;
        host_write(PS2_PSMCT32, 4096, 1, 0, 0, 64, 64);
        host_write(PS2_PSMT8, 4224, 2, 0, 0, 128, 64);
        host_write(PS2_PSMCT32, 4352, 1, 0, 0, 16, 16);
        for (uint32_t n = 0; n < 60; ++n) {
            for (uint32_t k = 0; k < 6; ++k) {
                const uint32_t kind = rnd() % 4, sx = rnd() % 64, sy = rnd() % 64;
                /* 32-bit, 8-bit with a CLUT loaded again, or the frame buffer itself (its lower rows) */
                if (kind < 2) ps2_gs_write(&gs, PS2_GS_TEX0_1, 4096u | (uint64_t)1 << 14 | (uint64_t)6 << 26 | (uint64_t)6 << 30 | (uint64_t)1 << 34);
                else if (kind == 2) ps2_gs_write(&gs, PS2_GS_TEX0_1, 4224u | (uint64_t)2 << 14 | (uint64_t)PS2_PSMT8 << 20 | (uint64_t)7 << 26 | (uint64_t)6 << 30 |
                                                                         (uint64_t)1 << 34 | (uint64_t)4352 << 37 | (uint64_t)1 << 61);
                else ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)(FBW * 32 * 4) | (uint64_t)FBW << 14 | (uint64_t)6 << 26 | (uint64_t)6 << 30 | (uint64_t)1 << 34);
                ps2_gs_write(&gs, PS2_GS_TEST_1, rnd() % 2 ? 1u << 16 | 2u << 17 : 0);
                ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP | (uint64_t)1 << 24 | (uint64_t)(rnd() % 2) << 32);
                ps2_gs_write(&gs, PS2_GS_ALPHA_1, rnd() % 2 ? 0x44u : 0x48u);
                ps2_gs_write(&gs, PS2_GS_SCISSOR_1, sx | (uint64_t)(sx + 100 + rnd() % 90) << 16 | (uint64_t)sy << 32 | (uint64_t)(sy + 100 + rnd() % 90) << 48);
                /* a strip as the model programs send it: ST, RGBAQ, XYZF2 */
                static uint32_t pk[1 + 3 * 40][4];
                const uint32_t nv = 3 + rnd() % 37, prim = 4u | 1u << 3 | (rnd() % 4 ? 1u << 4 : 0u) | (rnd() % 2) << 6;
                memset(pk, 0, sizeof pk);
                pk[0][0] = nv | 1u << 15;
                pk[0][1] = 1u << 14 | prim << 15 | 3u << 28;
                pk[0][2] = 0x412u;
                int x = (int)(rnd() % 256), y = (int)(rnd() % 256);
                for (uint32_t i = 0; i < nv; ++i) {
                    const float s = (float)(rnd() % 1000) / 500.0f, t = (float)(rnd() % 1000) / 500.0f, one = 1.0f;
                    memcpy(&pk[1 + 3 * i][0], &s, 4);
                    memcpy(&pk[1 + 3 * i][1], &t, 4);
                    memcpy(&pk[1 + 3 * i][2], &one, 4);
                    for (int c = 0; c < 4; ++c) pk[2 + 3 * i][c] = rnd() % (c == 3 ? 129u : 256u);
                    x += (int)(rnd() % 61) - 30;
                    y += (int)(rnd() % 61) - 30;
                    pk[3 + 3 * i][0] = (uint32_t)((x + 1000) * 16 + (int)(rnd() % 16)) & 0xffffu;
                    pk[3 + 3 * i][1] = (uint32_t)((y + 1000) * 16 + (int)(rnd() % 16)) & 0xffffu;
                    pk[3 + 3 * i][2] = (rnd() & 0xffffffu) << 4;
                    pk[3 + 3 * i][3] = rnd() % 16 == 0 ? 0x8000u : 0u;
                }
                for (size_t i = 0; i < 1 + 3 * nv;) i += ps2_gs_gif(&gs, (const uint8_t*)pk[i], 1 + 3 * nv - i);
            }
            ps2_gpu_flush(vk);
            uint64_t h = 14695981039346656037ull;
            for (uint32_t y = 0; y < 256; ++y)
                for (uint32_t x = 0; x < 256; ++x) h = ((h ^ *pix(x, y)) * 1099511628211ull ^ *zpix(x, y)) * 1099511628211ull;
            seen[mode][n] = h;
        }
    }
    gs.prim = same_prim;
    int bad = 0;
    for (int i = 0; i < 60; ++i) bad += seen[0][i] != seen[1][i];
    CHECK_EQ(bad, 0);
    CHECK(same_told > 2000);
    env();
    flush();
    printf("  triangles of the same state: same pictures, %llu told\n", (unsigned long long)same_told);
}
static void gpu_copy_test(void) {
    /* mode 0: through local memory; 1: copies on the GPU, textures read
     * back; 2: textures put into local memory on the GPU too */
    static uint32_t out[3][256 * 128];
    uint64_t copies[3] = {0, 0, 0}, partial[3] = {0, 0, 0}, reads[3] = {0, 0, 0}, vblocks[3] = {0, 0, 0};
    if (!ps2_gpu_set_gpu_copies(vk, 1)) {
        printf("  local copies on the GPU: not on this backend\n");
        return;
    }
    for (int mode = 0; mode < 3; ++mode) {
        const int on = mode > 0;
        clear();
        tex_env();
        CHECK_EQ(ps2_gpu_set_gpu_copies(vk, on), on);
        ps2_gpu_set_gpu_vram(vk, mode == 2);
        rng = 0x1234567887654321ull;
        for (uint32_t i = 0; i < 6; ++i) sprite(0, i * 10, i * 4, i * 10 + 17, i * 4 + 13, rnd(), 0);
        const Ps2GpuHdStats a = ps2_gpu_hd_stats(vk);
        const uint64_t r0 = stats().resolves;
        /* 64 x 32 of FBP 0 to page 128 (block 4096) */
        ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)FBW << 16 | (uint64_t)4096 << 32 | (uint64_t)FBW << 48);
        ps2_gs_write(&gs, PS2_GS_TRXPOS, 0);
        ps2_gs_write(&gs, PS2_GS_TRXREG, 64 | (uint64_t)32 << 32);
        ps2_gs_write(&gs, PS2_GS_TRXDIR, 2);
        host_write(PS2_PSMT8, 4096, 2, 0, 0, 16, 16);  /* one whole block */
        host_write(PS2_PSMT4, 4096, 2, 32, 16, 8, 2);  /* inside a block */
        /* the copy as a texture into rows 64.. of FBP 0 */
        ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)4096 | (uint64_t)FBW << 14 | (uint64_t)PS2_PSMCT32 << 20 | (uint64_t)6 << 26 |
                                             (uint64_t)5 << 30 | (uint64_t)1 << 34 | (uint64_t)1 << 35);
        tsprite(0, 64, 64, 96, 0, 0, 64 << 4, 32 << 4, 0x80808080u);
        ps2_gpu_flush(vk);
        /* second texture read of the copy (after the PSMT4 write: its block
         * in part, read back), a whole-block one without read back */
        tsprite(64, 64, 128, 96, 0, 0, 64 << 4, 32 << 4, 0x80808080u);
        /* drawn into FBP 160, then read as a texture (its blocks into local
         * memory on the GPU) */
        ps2_gs_write(&gs, PS2_GS_FRAME_1, 160u | (uint64_t)FBW << 16);
        for (uint32_t i = 0; i < 5; ++i) sprite(0, i * 11, i * 5, i * 11 + 21, i * 5 + 9, rnd(), 0);
        ps2_gs_write(&gs, PS2_GS_FRAME_1, (uint64_t)FBW << 16);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)(160 * 32) | (uint64_t)FBW << 14 | (uint64_t)PS2_PSMCT32 << 20 | (uint64_t)6 << 26 |
                                             (uint64_t)5 << 30 | (uint64_t)1 << 34 | (uint64_t)1 << 35);
        tsprite(128, 64, 192, 96, 0, 0, 64 << 4, 32 << 4, 0x80808080u);
        tsprite(192, 64, 256, 96, 0, 0, 64 << 4, 32 << 4, 0x80808080u);
        ps2_gpu_flush(vk);
        reads[mode] = stats().resolves - r0;
        const Ps2GpuHdStats b = ps2_gpu_hd_stats(vk);
        copies[mode] = b.gpu_copies - a.gpu_copies;
        partial[mode] = b.partial_blocks - a.partial_blocks;
        vblocks[mode] = b.vram_blocks - a.vram_blocks;
        flush();
        for (uint32_t y = 0; y < 128; ++y)
            for (uint32_t x = 0; x < 256; ++x) out[mode][y * 256 + x] = vram[fbat(y < 96 ? 0 : 128, x, y < 96 ? y : y - 96)];
    }
    CHECK(memcmp(out[0], out[1], sizeof out[0]) == 0);
    CHECK(memcmp(out[0], out[2], sizeof out[0]) == 0);
    CHECK_EQ(copies[0], 0);
    CHECK_EQ(copies[1], 1);
    CHECK(partial[1] >= 1);
    CHECK_EQ(vblocks[1], 0);
    CHECK(vblocks[2] >= 1); /* (read backs: ps2_gpu_flush reads every buffer back at the end) */
    printf("  local copies on the GPU: identical, read backs %llu / %llu / %llu (through local memory / copies / + textures on the GPU), "
           "%llu blocks written in part, %llu blocks into local memory on the GPU\n",
           (unsigned long long)reads[0], (unsigned long long)reads[1], (unsigned long long)reads[2], (unsigned long long)partial[1],
           (unsigned long long)vblocks[2]);
    ps2_gpu_set_gpu_copies(vk, 1);
    ps2_gpu_set_gpu_vram(vk, 1);
}
#endif
/* ---- DEC-146: native drawing ------------------------------------------------
 * Opaque primitives tested GEQUAL on Z24 are drawn by the device's depth
 * test in one draw. The same scene drawn by a renderer without it (the
 * layered draw, PS2_NATIVE_DRAW=0) must give the same frame and Z buffer.
 * The scene: overlapping triangles and sprites, flat or Gouraud, textured or
 * not, alpha test with AFAIL KEEP, FBA, Z ties (GEQUAL: the later one
 * wins), and between them primitives the native pass does not take
 * (blending, ZMSK, Z32), so the Z values go to the device's depth and back.
 * The native fragment shader writes the Z the layered one computes as the
 * fragment's depth: identical, constant or interpolated Z. */
static void native_scene(int interp, uint64_t seed) {
    rng = seed;
    clear();
    tex_env();
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 64; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, rnd());
    for (uint32_t y = 0; y < 256; ++y)
        for (uint32_t x = 0; x < 256; ++x) {
            *pix(x, y) = rnd();
            *zpix(x, y) = 0xaa000000u | (rnd() & 0x3fffffu); /* bits 24..31 must be kept */
        }
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 1, 6, 6, 1, 0, 0, 0, 0)); /* TCC 1, MODULATE */
    ps2_gs_write(&gs, PS2_GS_CLAMP_1, 1 | 1 << 2);
    for (uint32_t n = 0; n < 600; ++n) {
        const uint32_t kind = rnd() % 16;
        uint64_t zbuf = ZBP | 1u << 24; /* PSMZ24 */
        uint64_t test = 1u << 16 | 2u << 17; /* ZTE, GEQUAL */
        uint32_t attr = 0;
        if (kind == 0) attr |= 1u << 6; /* blending: layered */
        if (kind == 1) zbuf |= (uint64_t)1 << 32; /* ZMSK: layered */
        if (kind == 2) zbuf = ZBP; /* Z32: layered */
        if (rnd() % 3 == 0) test |= 1 | 5u << 1 | 0x40u << 4; /* alpha test GEQUAL 0x40, AFAIL KEEP */
        ps2_gs_write(&gs, PS2_GS_ZBUF_1, zbuf);
        ps2_gs_write(&gs, PS2_GS_TEST_1, test);
        ps2_gs_write(&gs, PS2_GS_FBA_1, rnd() % 5 == 0);
        ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0u | 1u << 2 | 0u << 4 | 1u << 6); /* (Cs - Cd) * As + Cd */
        const int tex = rnd() % 2;
        const uint32_t zc = (rnd() % 24) << 18; /* few levels: ties */
        if (kind == 3) { /* sprite */
            const uint32_t x0 = rnd() % 240, y0 = rnd() % 240;
            ps2_gs_write(&gs, PS2_GS_PRIM, 6 | attr | (uint32_t)tex << 4 | 1u << 8);
            rgba(rnd());
            uv(rnd() % 1024, rnd() % 1024);
            xyz(x0 << 4, y0 << 4, zc, 1);
            uv(rnd() % 1024, rnd() % 1024);
            xyz((x0 + 1 + rnd() % 16) << 4, (y0 + 1 + rnd() % 16) << 4, zc, 1);
            continue;
        }
        ps2_gs_write(&gs, PS2_GS_PRIM, 3 | attr | (rnd() % 2) << 3 | (uint32_t)tex << 4 | 1u << 8); /* flat or Gouraud, UV */
        const uint32_t cx = rnd() % (230 * 16), cy = rnd() % (230 * 16);
        for (int i = 0; i < 3; ++i) {
            rgba(rnd());
            uv(rnd() % 1024, rnd() % 1024);
            xyz(cx + rnd() % (40 * 16), cy + rnd() % (40 * 16), interp ? rnd() & 0x5fffffu : zc, 1);
        }
    }
    flush();
}

static uint32_t native_fb[256 * 256], native_z[256 * 256];
static void native_draw_test(void) {
    if (!ps2_gpu_native_draw(vk)) {
        printf("  native drawing: not offered by this renderer (layered draw only)\n");
        return;
    }
#ifdef _WIN32
    _putenv("PS2_NATIVE_DRAW=0");
#else
    setenv("PS2_NATIVE_DRAW", "0", 1);
#endif
    char err[256];
    Ps2GpuOptions opt = {!(getenv("PS2_VK_HARDWARE") && getenv("PS2_VK_HARDWARE")[0] == '1'), 1, 1, PS2_TEST_API, 1};
    Ps2Gpu* lay = ps2_gpu_create(&opt, err, sizeof err);
#ifdef _WIN32
    _putenv("PS2_NATIVE_DRAW=");
#else
    unsetenv("PS2_NATIVE_DRAW");
#endif
    CHECK(lay != NULL);
    if (!lay) return;
    CHECK(!ps2_gpu_native_draw(lay));
    for (int interp = 0; interp < 2; ++interp) {
        uint32_t fb_diff = 0, z_diff = 0;
        for (uint32_t seed = 1; seed <= 4; ++seed) {
            const uint64_t before = stats().native_prims;
            native_scene(interp, 0x9e3779b97f4a7c15ull * seed);
            CHECK(stats().native_prims > before); /* the native pass did draw */
            for (uint32_t y = 0; y < 256; ++y)
                for (uint32_t x = 0; x < 256; ++x) {
                    native_fb[y * 256 + x] = *pix(x, y);
                    native_z[y * 256 + x] = *zpix(x, y);
                }
            ps2_gpu_attach(lay, &gs);
            Ps2Gpu* keep = vk;
            vk = lay; /* flush() and clear() act on the attached renderer */
            native_scene(interp, 0x9e3779b97f4a7c15ull * seed);
            vk = keep;
            ps2_gpu_attach(vk, &gs);
            for (uint32_t y = 0; y < 256; ++y)
                for (uint32_t x = 0; x < 256; ++x) {
                    fb_diff += native_fb[y * 256 + x] != *pix(x, y);
                    z_diff += native_z[y * 256 + x] != *zpix(x, y);
                }
        }
        printf("  native drawing, %s Z: %u / %u frame pixels and %u Z values differ from the layered draw\n", interp ? "interpolated" : "constant",
               fb_diff, 4u * 65536u, z_diff);
        CHECK_EQ(fb_diff, 0);
        CHECK_EQ(z_diff, 0);
    }
    ps2_gpu_destroy(lay);
    clear();
}

/* DEC-108: native resolution. A 64 x 32 picture shown at 100 x 50 (scale
 * 25/16 on both axes, not a whole number): the picture read back is 100 x
 * 50; GS pixel x covers image pixels ceil(x * 25 / 16) onward (edges exact
 * there); a textured sprite 1:1 shows, at image pixel i, the GS texel
 * floor(i * 16 / 25) (nearest). Then back to the integer scales. */
static void hd_native(void) {
    clear();
    env();
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
    static uint8_t img[100 * 50 * 4];
    uint32_t w = 0, h = 0;
    ps2_gpu_set_native(vk, 100, 50);
    CHECK_EQ(ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0), 1); /* the PCRTC buffer becomes a larger image */
    sprite(0, 0, 0, 32, 16, 0x000000ffu, 0);                    /* red */
    flush();
    CHECK_EQ(ps2_gs_display_field(&gs, img, 100 * 50, &w, &h, 0), 1);
    CHECK_EQ(w, 100);
    CHECK_EQ(h, 50);
    /* up(32) = 50, up(16) = 25 */
    CHECK(is_rgb(hd_px(img, 100, 0, 0), 255, 0, 0));
    CHECK(is_rgb(hd_px(img, 100, 49, 24), 255, 0, 0));
    CHECK(is_rgb(hd_px(img, 100, 50, 24), 0, 0, 0));
    CHECK(is_rgb(hd_px(img, 100, 49, 25), 0, 0, 0));
    tex_env();
    fill_texture(PS2_PSMCT32, 1, 64, 64);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 1, 6, 6, 1, 1, 0, 0, 0)); /* 64x64, RGBA, DECAL */
    tsprite(0, 16, 64, 32, 0, 0, 64 << 4, 16 << 4, 0x80808080u);
    flush();
    CHECK_EQ(ps2_gs_display_field(&gs, img, 100 * 50, &w, &h, 0), 1);
    int match = 1;
    for (uint32_t y = 25; y < 50; ++y)
        for (uint32_t x = 0; x < 100; ++x) {
            uint32_t v = *pix(x * 16 / 25, y * 16 / 25); /* local memory: the GS result */
            match &= is_rgb(hd_px(img, 100, x, y), (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16));
        }
    CHECK(match);
    Ps2GpuHdStats st = ps2_gpu_hd_stats(vk);
    CHECK_EQ(st.scale, 2); /* 25/16 shown rounded */
    /* the integer scales again */
    CHECK_EQ(ps2_gpu_set_scale(vk, 1), 1);
    CHECK_EQ(ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0), 1);
    CHECK_EQ(w, 64); /* GS resolution: the PCRTC's own picture */
    CHECK_EQ(h, 32);
    ps2_gpu_set_native(vk, 0, 0);
}


/* ---- DEC-154: blended primitives of the larger image by the device ----------
 * The same scene shown at 200 x 100 (a 128 x 64 picture, scale 25/16) by
 * this renderer and by one without the device's blending (PS2_HD_BLEND=0,
 * the layered draw): local memory (the GS-resolution pass) identical; the
 * larger picture within a few levels (rounding to nearest instead of the
 * GS's floor, per blend). The scene: overlapping sprites and triangles,
 * flat or Gouraud, textured or not, every blend formula the device takes
 * and some it does not (C = Ad, PABE, Z written), Z tested and not written,
 * alpha tests. alpha_max: largest As / FIX (above 0x80, a destination
 * factor C leaves the primitive to the layered draw). */
static uint32_t scene_prims = 500; /* 0: the background only */
static int scene_hw; /* DEC-172: only what the device's own depth and blending can draw, Z written more often and sloping */
static void hd_blend_scene(uint64_t seed, uint32_t alpha_max, int pal) {
    rng = seed;
    clear();
    env();
    tex_env();
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)127 << 32 | (uint64_t)63 << 44);
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 64; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, (rnd() & 0x00ffffffu) | (rnd() % (alpha_max + 1)) << 24);
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 128; ++x) {
            *pix(x, y) = rnd() & 0x7fffffffu;
            *zpix(x, y) = rnd() & 0xffffffu;
        }
    uint32_t w = 0, h = 0;
    ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0); /* the PCRTC buffer becomes the larger image */
    if (pal) { /* DEC-156: 8-bit texels, 32-bit CLUT whose alphas stay within alpha_max */
        for (uint32_t y = 0; y < 64; ++y)
            for (uint32_t x = 0; x < 64; ++x) ps2_gs_write_pixel(vram, PS2_PSMT8, TBP, 2, x, y, rnd() & 255u);
        for (uint32_t i = 0; i < 256; ++i)
            ps2_gs_write_pixel(vram, PS2_PSMCT32, CBP, 1, i & 15u, i >> 4, (rnd() & 0x00ffffffu) | (rnd() % (alpha_max + 1)) << 24);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMT8, 2, 6, 6, 1, 0, 0, 0, 1)); /* TCC 1, MODULATE, CLUT loaded */
    } else
        ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 1, 6, 6, 1, 0, 0, 0, 0)); /* TCC 1, MODULATE */
    ps2_gs_write(&gs, PS2_GS_CLAMP_1, 1 | 1 << 2);
    static const uint8_t formulas[][4] = {{0, 1, 0, 1}, {0, 2, 0, 1}, {0, 1, 2, 1}, {0, 2, 2, 1}, {1, 0, 0, 0}, {0, 1, 0, 2},
                                          {2, 0, 0, 1}, {1, 0, 2, 2}, {0, 2, 2, 2}, {0, 0, 0, 0}, {1, 2, 0, 0}, /* device */
                                          {1, 2, 0, 1}, {0, 1, 1, 1}};                                          /* layered (the first: DEC-172) */
    for (uint32_t n = 0; n < scene_prims; ++n) {
        const uint64_t after = rng;
        if (scene_hw) rng = seed / 2 * 977u + (after >> 9 & 7u) * 0x51ed270b7ull; /* 8 states a scene: a game has few kinds of primitives */
        const uint8_t* f = formulas[rnd() % (sizeof formulas / sizeof formulas[0] - (scene_hw ? 1u : 0u))];
        ps2_gs_write(&gs, PS2_GS_ALPHA_1, (uint64_t)f[0] | (uint64_t)f[1] << 2 | (uint64_t)f[2] << 4 | (uint64_t)f[3] << 6 | (uint64_t)(rnd() % (alpha_max + 1)) << 32);
        const int zmsk = rnd() % (scene_hw ? 2 : 8) != 0;
        uint64_t zbuf = ZBP | 1u << 24 | (uint64_t)zmsk << 32; /* Z24, mostly not written */
        uint64_t test = 1u << 16 | (uint64_t)(1 + rnd() % 3) << 17;      /* ALWAYS, GEQUAL or GREATER */
        if (rnd() % 3 == 0) test |= 1 | 5u << 1 | 0x30u << 4 | (uint64_t)(scene_hw && !zmsk ? 0 : rnd() % 3) << 12; /* alpha test GEQUAL 0x30, KEEP / FB_ONLY / ZB_ONLY */
        ps2_gs_write(&gs, PS2_GS_ZBUF_1, zbuf);
        ps2_gs_write(&gs, PS2_GS_TEST_1, test);
        ps2_gs_write(&gs, PS2_GS_FBA_1, rnd() % 6 == 0);
        ps2_gs_write(&gs, PS2_GS_PABE, !scene_hw && rnd() % 10 == 0);
        const uint32_t attr = rnd() % 6 != 0 ? 1u << 6 : 0u, tex = rnd() % 2;
        if (scene_hw) rng = after * 6364136223846793005ull + 1u;
        if (scene_hw == 2 && n % 100 == 7) { /* a few the device cannot blend: (Cs - Cd) * Ad + Cd, with and without Z */
            ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0 | 1u << 2 | 1u << 4 | 1u << 6);
            if (n % 200 == 7) ps2_gs_write(&gs, PS2_GS_TEST_1, 0);
        }
        const uint32_t col = (rnd() & 0x00ffffffu) | (rnd() % (alpha_max + 1)) << 24, z = rnd() & 0xffffffu;
        if (rnd() % 3 == 0) {
            const uint32_t x0 = rnd() % 120, y0 = rnd() % 56;
            ps2_gs_write(&gs, PS2_GS_PRIM, 6 | attr | tex << 4 | 1u << 8);
            rgba(col);
            uv(rnd() % 1024, rnd() % 1024);
            xyz(x0 << 4, y0 << 4, z, 1);
            uv(rnd() % 1024, rnd() % 1024);
            xyz((x0 + 1 + rnd() % 40) << 4, (y0 + 1 + rnd() % 20) << 4, z, 1);
            continue;
        }
        ps2_gs_write(&gs, PS2_GS_PRIM, 3 | attr | (rnd() % 2) << 3 | tex << 4 | 1u << 8);
        const uint32_t cx = rnd() % (110 * 16), cy = rnd() % (50 * 16);
        for (int i = 0; i < 3; ++i) {
            rgba((rnd() & 0x00ffffffu) | (rnd() % (alpha_max + 1)) << 24);
            uv(rnd() % 1024, rnd() % 1024);
            const uint32_t zi = scene_hw && (n & 1u) ? rnd() & 0xffffffu : z;
            const uint32_t vx = cx + rnd() % (40 * 16), vy = cy + rnd() % (30 * 16);
            xyz(vx, vy, zi, 1);
        }
    }
    ps2_gpu_flush(vk);
}

static uint32_t blend_fb[128 * 64];
static uint8_t blend_img[2][200 * 100 * 4];

/* ISSUE-150: one layer of each formula the device's blending draws, over a
 * random background: what one blend rounds differently from the GS */
static void blend_once_test(Ps2Gpu* lay) {
    static const uint8_t formulas[][4] = {{0, 1, 0, 1}, {0, 2, 0, 1}, {0, 1, 2, 1}, {0, 2, 2, 1}, {1, 0, 0, 0}, {0, 1, 0, 2},
                                          {2, 0, 0, 1}, {1, 0, 2, 2}, {0, 2, 2, 2}, {0, 0, 0, 0}, {1, 2, 0, 0}};
    Ps2Gpu* keep = vk;
    uint32_t w = 0, h = 0;
    for (uint32_t k = 0; k < sizeof formulas / sizeof formulas[0]; ++k) {
        uint32_t less = 0, more = 0, maxd = 0;
        for (int r = 0; r < 2; ++r) {
            if (r) ps2_gpu_attach(lay, &gs);
            vk = r ? lay : keep;
            ps2_gpu_set_native(vk, 200, 100);
            scene_prims = 0;
            hd_blend_scene(0x51ed270b7a3c1ull + k, 0x80u, 0);
            scene_prims = 500;
            ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 1, 6, 6, 0, 0, 0, 0, 0)); /* TCC 0: As known, at most 0x80 */
            ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP | 1u << 24 | (uint64_t)1 << 32);
            ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | 1u << 17);
            for (uint32_t i = 0; i < 128; ++i) {
                const uint32_t x0 = i % 16u * 8u, y0 = i / 16u * 8u, u = rnd() % 896u, v = rnd() % 896u;
                ps2_gs_write(&gs, PS2_GS_ALPHA_1, (uint64_t)formulas[k][0] | (uint64_t)formulas[k][1] << 2 | (uint64_t)formulas[k][2] << 4 |
                                                      (uint64_t)formulas[k][3] << 6 | (uint64_t)(rnd() % 0x81u) << 32);
                ps2_gs_write(&gs, PS2_GS_PRIM, 6 | 1u << 4 | 1u << 6 | 1u << 8);
                rgba((rnd() & 0x00ffffffu) | (rnd() % 0x81u) << 24);
                uv(u, v);
                xyz(x0 << 4, y0 << 4, 5, 1);
                uv(u + 128u, v + 128u);
                xyz((x0 + 8u) << 4, (y0 + 8u) << 4, 5, 1);
            }
            ps2_gpu_flush(vk);
            CHECK_EQ(ps2_gs_display_field(&gs, blend_img[r], 200 * 100, &w, &h, 0), 1);
            ps2_gpu_forget(vk);
            ps2_gpu_set_native(vk, 0, 0);
        }
        vk = keep;
        ps2_gpu_attach(vk, &gs);
        for (uint32_t i = 0; i < 4u * 200u * 100u; ++i) {
            if (i % 4u == 3u) continue;
            const int d = (int)blend_img[0][i] - (int)blend_img[1][i];
            less += d < 0;
            more += d > 0;
            if ((uint32_t)abs(d) > maxd) maxd = (uint32_t)abs(d);
        }
        printf("  one blend (%u%u%u%u): of 60000 values %u lower, %u higher, at most %u\n", formulas[k][0], formulas[k][1], formulas[k][2], formulas[k][3], less, more, maxd);
        const int exact = k == 1 || k == 3 || k == 6 || k == 8 || k == 9; /* no Cd in the product */
        CHECK(maxd <= (exact ? 0u : 1u));
    }
}
static void hd_blend_test(void) {
    char err[256], was[16];
    snprintf(was, sizeof was, "%s", getenv("PS2_HD_BLEND") ? getenv("PS2_HD_BLEND") : "");
#ifdef _WIN32
    _putenv("PS2_HD_BLEND=0");
#else
    setenv("PS2_HD_BLEND", "0", 1);
#endif
    Ps2GpuOptions opt = {!(getenv("PS2_VK_HARDWARE") && getenv("PS2_VK_HARDWARE")[0] == '1'), 1, 1, PS2_TEST_API, 1};
    Ps2Gpu* lay = ps2_gpu_create(&opt, err, sizeof err);
#ifdef _WIN32
    _putenv_s("PS2_HD_BLEND", was);
#else
    if (was[0]) setenv("PS2_HD_BLEND", was, 1);
    else unsetenv("PS2_HD_BLEND");
#endif
    CHECK(lay != NULL);
    if (!lay) return;
    blend_once_test(lay);
    for (int big = 0; big < 3; ++big) { /* 2: 32-bit CLUT texture (DEC-156) */
        uint32_t fb_diff = 0, over1 = 0, maxd = 0, device_prims = 0;
        for (uint32_t seed = 1; seed <= 4; ++seed) {
            uint32_t w = 0, h = 0;
            for (int r = 0; r < 2; ++r) {
                Ps2Gpu* keep = vk;
                if (r) {
                    ps2_gpu_attach(lay, &gs);
                    vk = lay; /* flush() and clear() act on the attached renderer */
                }
                ps2_gpu_set_native(vk, 200, 100);
                const uint64_t before = stats().hd_blend_prims;
                hd_blend_scene(0x9e3779b97f4a7c15ull * seed, big == 1 ? 0xffu : 0x80u, big == 2);
                if (!r) device_prims += (uint32_t)(stats().hd_blend_prims - before);
                CHECK_EQ(ps2_gs_display_field(&gs, blend_img[r], 200 * 100, &w, &h, 0), 1);
                CHECK_EQ(w, 200);
                CHECK_EQ(h, 100);
                ps2_gpu_forget(vk);
                for (uint32_t y = 0; y < 64; ++y)
                    for (uint32_t x = 0; x < 128; ++x) {
                        if (!r) blend_fb[y * 128 + x] = *pix(x, y);
                        else fb_diff += blend_fb[y * 128 + x] != *pix(x, y);
                    }
                ps2_gpu_set_native(vk, 0, 0);
                if (r) {
                    vk = keep;
                    ps2_gpu_attach(vk, &gs);
                }
            }
            for (uint32_t i = 0; i < 200 * 100; ++i)
                for (uint32_t c = 0; c < 3; ++c) {
                    const int d = abs((int)blend_img[0][4 * i + c] - (int)blend_img[1][4 * i + c]);
                    if ((uint32_t)d > maxd) maxd = (uint32_t)d;
                    over1 += d > 1;
                }
        }
        printf("  larger image by the device's blending%s: %u primitives; local memory: %u / %u pixels differ; picture: %u of %u values differ by more than 1, at most %u\n",
               big == 1 ? " (As and FIX up to 0xff)" : big == 2 ? " (32-bit CLUT)" : "", device_prims, fb_diff, 4u * 128u * 64u, over1, 4u * 3u * 200u * 100u, maxd);
        CHECK(device_prims > 0 || !ps2_gpu_hd_blend(vk) || ps2_gpu_interlock(vk)); /* (not used with the interlock) */
        CHECK_EQ(fb_diff, 0);
        CHECK(maxd <= 4 && over1 * 1000u <= 4u * 3u * 200u * 100u); /* rounding only: within 4 levels, 0.1 % above 1 */
    }
    ps2_gpu_destroy(lay);
    clear();
}

/* ---- DEC-155: textures decoded once, read by every draw shader ----------
 * The same scene shown at 200 x 100 by this renderer and by one without the
 * decoded textures (PS2_LIGHT=0: local memory decoded per pixel): local
 * memory and the larger picture identical (the decoded texels are read with
 * the GS's own wrap, filter and weights). Primitives of the native draw
 * (opaque, Z written), blended ones (device blending or layered draw) and
 * layered ones; triangles and UV sprites. Textures: 32-bit, 8-bit and 4-bit
 * with a CLUT, nearest and bilinear, REPEAT, CLAMP and REGION modes, UV and
 * STQ (perspective), MODULATE and DECAL, some alpha tests. Then the texture
 * changes in local memory and the scene is drawn again: the decoded texture
 * must follow (no old texels). */
static void light_scene(uint64_t seed, uint32_t version) {
    rng = seed;
    clear();
    env();
    tex_env();
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)127 << 32 | (uint64_t)63 << 44);
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 128; ++x) {
            *pix(x, y) = rnd() & 0x7fffffffu;
            *zpix(x, y) = rnd() & 0xffffu; /* low: most primitives pass */
        }
    uint32_t w = 0, h = 0;
    ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0); /* the PCRTC buffer becomes the larger image */
    static const uint32_t psms[3] = {PS2_PSMCT32, PS2_PSMT8, PS2_PSMT4};
    for (uint32_t n = 0; n < 300; ++n) {
        const uint32_t k = rnd() % 3, psm = psms[k];
        uint64_t sub = rng;
        rng = 0x51ed27u * (k + 1) + version * 0x9e3779b9u; /* each texture: the same texels for a version */
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 32; ++x) ps2_gs_write_pixel(vram, psm, TBP + k * 64u, 1, x, y, rnd() | 0x80000000u);
        for (uint32_t i = 0; i < 256; ++i) ps2_gs_write_pixel(vram, PS2_PSMCT32, CBP + k * 32u, 1, i & 15u, i >> 4, rnd() & 0x80ffffffu);
        rng = sub;
        const uint64_t t0 = tex0v(psm, psm == PS2_PSMCT32 ? 1 : 2, 5, 5, 1, rnd() % 2, 0, 0, 1) + (uint64_t)(k * 64u) + ((uint64_t)(k * 32u) << 37);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
        ps2_gs_write(&gs, PS2_GS_TEX1_1, (uint64_t)(rnd() % 2) << 5 | (uint64_t)(rnd() % 2) << 6 | 1u); /* MMAG, MMIN 0 / 1, LCM 1 */
        if (rnd() % 5 == 0) /* REGION_CLAMP / REGION_REPEAT inside the texture */
            ps2_gs_write(&gs, PS2_GS_CLAMP_1, 2 | 3u << 2 | (uint64_t)4 << 4 | (uint64_t)27 << 14 | (uint64_t)15 << 24 | (uint64_t)16 << 34);
        else
            ps2_gs_write(&gs, PS2_GS_CLAMP_1, (rnd() % 2) | (rnd() % 2) << 2);
        /* kind: 0 native (opaque, Z written), 1 blended (Z not written:
         * the device's blending or the layered draw), 2 layered (Z not written) */
        const uint32_t kind = rnd() % 3;
        ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP | 1u << 24 | (uint64_t)(kind != 0) << 32);
        ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0 | 1u << 2 | 0u << 4 | 1u << 6); /* (Cs - Cd) * As + Cd */
        uint64_t test = 1u << 16 | 2u << 17; /* GEQUAL */
        if (rnd() % 4 == 0) test |= 1 | 5u << 1 | 0x30u << 4; /* alpha test GEQUAL 0x30, KEEP */
        ps2_gs_write(&gs, PS2_GS_TEST_1, test);
        const uint32_t fst = rnd() % 2, z = 0x10000u + (rnd() & 0xffffu);
        if (kind != 0 && rnd() % 3 == 0) { /* a sprite in UV mode */
            const uint32_t x0 = rnd() % 120, y0 = rnd() % 56;
            ps2_gs_write(&gs, PS2_GS_PRIM, 6 | (kind == 1) << 6 | 1u << 4 | 1u << 8);
            rgba((rnd() & 0x00ffffffu) | (rnd() % 0x81u) << 24);
            uv(rnd() % 1024, rnd() % 1024);
            xyz(x0 << 4, y0 << 4, z, 1);
            uv(rnd() % 1024, rnd() % 1024);
            xyz((x0 + 1 + rnd() % 40) << 4, (y0 + 1 + rnd() % 20) << 4, z, 1);
            continue;
        }
        ps2_gs_write(&gs, PS2_GS_PRIM, 3 | (rnd() % 2) << 3 | 1u << 4 | (kind == 1) << 6 | fst << 8);
        const uint32_t cx = rnd() % (100 * 16), cy = rnd() % (44 * 16);
        for (int i = 0; i < 3; ++i) {
            rgba((rnd() & 0x00ffffffu) | (kind == 1 ? rnd() % 0x81u : 0x80u) << 24);
            if (fst) uv(rnd() % (96 * 16), rnd() % (96 * 16));
            else {
                const float q = 0.5f + (float)(rnd() % 100) / 50.0f, s = (float)(rnd() % 300) / 100.0f - 1.0f, t = (float)(rnd() % 300) / 100.0f - 1.0f;
                float sq = s * q, tq = t * q;
                uint32_t sb, tb, qb;
                memcpy(&sb, &sq, 4);
                memcpy(&tb, &tq, 4);
                memcpy(&qb, &q, 4);
                ps2_gs_write(&gs, PS2_GS_RGBAQ, ((rnd() & 0x00ffffffu) | 0x80u << 24) | (uint64_t)qb << 32);
                ps2_gs_write(&gs, PS2_GS_ST, sb | (uint64_t)tb << 32);
            }
            xyz(cx + rnd() % (40 * 16), cy + rnd() % (24 * 16), z + rnd() % 256u, 1);
        }
    }
    ps2_gpu_flush(vk);
}

static void set_env(const char* name, const char* value) { /* "": as if not set */
#ifdef _WIN32
    char b[64];
    snprintf(b, sizeof b, "%s=%s", name, value);
    _putenv(b);
#else
    if (*value) setenv(name, value, 1); else unsetenv(name);
#endif
}
static void light_test(void) {
    set_env("PS2_LIGHT", "0");
    if (!ps2_gpu_native_draw(vk)) { /* the same path as vk: only the decoding differs */
        set_env("PS2_NATIVE_DRAW", "0");
        set_env("PS2_HD_BLEND", "0");
    }
    char err[256];
    Ps2GpuOptions opt = {!(getenv("PS2_VK_HARDWARE") && getenv("PS2_VK_HARDWARE")[0] == '1'), 1, !ps2_gpu_interlock(vk), PS2_TEST_API, 1}; /* the same path as vk: only the decoding differs */
    Ps2Gpu* ref = ps2_gpu_create(&opt, err, sizeof err);
    set_env("PS2_LIGHT", "");
    set_env("PS2_NATIVE_DRAW", "");
    set_env("PS2_HD_BLEND", "");
    CHECK(ref != NULL);
    if (!ref) return;
    CHECK(!ps2_gpu_light(ref));
    uint32_t fb_diff = 0, over2 = 0, maxd = 0, light_prims = 0, decodes = 0;
    for (uint32_t step = 0; step < 6; ++step) { /* versions 0, 0, 1, 1, 2, 2: decoded again only when the texels change */
        uint32_t w = 0, h = 0;
        for (int r = 0; r < 2; ++r) {
            Ps2Gpu* keep = vk;
            if (r) {
                ps2_gpu_attach(ref, &gs);
                vk = ref;
            }
            ps2_gpu_set_native(vk, 200, 100);
            const Ps2RenderStats before = stats();
            light_scene(0x9e3779b97f4a7c15ull * (step + 1), step / 2);
            if (!r) {
                light_prims += (uint32_t)(stats().light_prims - before.light_prims);
                decodes += (uint32_t)(stats().light_decodes - before.light_decodes);
            }
            CHECK_EQ(ps2_gs_display_field(&gs, blend_img[r], 200 * 100, &w, &h, 0), 1);
            ps2_gpu_forget(vk);
            for (uint32_t y = 0; y < 64; ++y)
                for (uint32_t x = 0; x < 128; ++x) {
                    if (!r) blend_fb[y * 128 + x] = *pix(x, y);
                    else fb_diff += blend_fb[y * 128 + x] != *pix(x, y);
                }
            ps2_gpu_set_native(vk, 0, 0);
            if (r) {
                vk = keep;
                ps2_gpu_attach(vk, &gs);
            }
        }
        for (uint32_t i = 0; i < 200 * 100; ++i) {
            int any = 0;
            for (uint32_t c = 0; c < 3; ++c) {
                const uint32_t d = (uint32_t)abs((int)blend_img[0][4 * i + c] - (int)blend_img[1][4 * i + c]);
                if (d > maxd) maxd = d;
                any |= d > 2;
            }
            over2 += any;
        }
    }
    printf("  decoded textures: %u primitives, %u decodes; local memory: %u / %u pixels differ; picture: %u of %u pixels differ by more than 2, at most %u\n",
           light_prims, decodes, fb_diff, 6u * 128u * 64u, over2, 6u * 200u * 100u, maxd);
    if (ps2_gpu_light(vk)) {
        CHECK(light_prims > 0);
        CHECK(decodes > 0);
    }
    CHECK_EQ(fb_diff, 0);
    CHECK_EQ(maxd, 0); /* the same texels, filter and integer weights as the native shader */
    ps2_gpu_destroy(ref);
    clear();
}

/* DEC-170: the groups in one pass (input attachments) give the words and the
 * larger picture of the groups in a pass each */
static void one_pass_test(void) {
    static uint8_t img[2][200 * 100 * 4];
    static uint32_t fb[2][128 * 64];
    Ps2Gpu* g[2];
    char err[256];
    Ps2GpuOptions opt = {!(getenv("PS2_VK_HARDWARE") && getenv("PS2_VK_HARDWARE")[0] == '1'), 1, 1, PS2_TEST_API, 1};
    const char* was = getenv("PS2_VK_ONE_PASS");
    char old[8] = "";
    if (was) snprintf(old, sizeof old, "%s", was);
    set_env("PS2_HD_BLEND", "0"); /* the other ways to save passes: off, the reference is a pass per group */
    set_env("PS2_NATIVE_DRAW", "0");
    for (int i = 0; i < 2; ++i) {
        set_env("PS2_VK_ONE_PASS", i ? "1" : "0");
        g[i] = ps2_gpu_create(&opt, err, sizeof err);
        CHECK(g[i] != NULL);
    }
    set_env("PS2_VK_ONE_PASS", old);
    set_env("PS2_HD_BLEND", "");
    set_env("PS2_NATIVE_DRAW", "");
    if (!g[0] || !g[1]) return;
    Ps2Gpu* keep = vk;
    uint32_t fb_diff = 0, diff = 0, maxd = 0;
    for (uint32_t step = 0; step < 24; ++step) {
        uint32_t w = 0, h = 0;
        for (int i = 0; i < 2; ++i) {
            vk = g[i];
            ps2_gpu_attach(vk, &gs);
            ps2_gpu_set_native(vk, step & 1 ? 200 : 0, step & 1 ? 100 : 0);
            if (step & 2) hd_blend_scene(0x9e3779b97f4a7c15ull * (step + 1), 0xffu, 0);
            else light_scene(0x9e3779b97f4a7c15ull * (step + 1), step / 2);
            if (step & 1) CHECK_EQ(ps2_gs_display_field(&gs, img[i], 200 * 100, &w, &h, 0), 1);
            ps2_gpu_forget(vk);
            for (uint32_t y = 0; y < 64; ++y)
                for (uint32_t x = 0; x < 128; ++x) fb[i][y * 128 + x] = *pix(x, y);
            ps2_gpu_set_native(vk, 0, 0);
        }
        for (uint32_t i = 0; i < 128 * 64; ++i) fb_diff += fb[0][i] != fb[1][i];
        for (uint32_t i = 0; (step & 1) && i < 200 * 100 * 4; ++i) {
            const uint32_t d = (uint32_t)abs((int)img[0][i] - (int)img[1][i]);
            diff += d != 0;
            if (d > maxd) maxd = d;
        }
    }
    printf("  groups in one pass: local memory: %u pixels differ; larger picture: %u values differ, at most %u\n", fb_diff, diff, maxd);
    CHECK_EQ(fb_diff, 0);
    CHECK_EQ(diff, 0);
    vk = keep;
    ps2_gpu_attach(vk, &gs);
    ps2_gpu_destroy(g[0]);
    ps2_gpu_destroy(g[1]);
    clear();
}

/* DEC-172: the larger image drawn by the device's own depth test and
 * blending, in one rendering, against a pass per group: the same Z words, the
 * colours within the rounding of the device's blending. */
static void hw_test(void) {
    static uint8_t img[2][200 * 100 * 4];
    static uint32_t zb[2][128 * 64];
    Ps2Gpu* g[2];
    char err[256];
    Ps2GpuOptions opt = {!(getenv("PS2_VK_HARDWARE") && getenv("PS2_VK_HARDWARE")[0] == '1'), 1, 1, PS2_TEST_API, 1};
    static const char* names[] = {"PS2_VK_ONE_PASS", "PS2_VK_VARIANTS", "PS2_VK_HW", "PS2_NATIVE_DRAW", "PS2_HD_BLEND"};
    static const char* values[2][5] = {{"0", "0", "0", "0", "0"}, {"0", "sync", "1", "1", "1"}};
    char old[5][16];
    for (int k = 0; k < 5; ++k) snprintf(old[k], sizeof old[k], "%s", getenv(names[k]) ? getenv(names[k]) : "");
    for (int i = 0; i < 2; ++i) {
        for (int k = 0; k < 5; ++k) set_env(names[k], values[i][k]);
        g[i] = ps2_gpu_create(&opt, err, sizeof err);
        CHECK(g[i] != NULL);
    }
    for (int k = 0; k < 5; ++k) set_env(names[k], old[k]);
    if (!g[0] || !g[1]) return;
    Ps2Gpu* keep = vk;
    uint32_t z_diff = 0, over1 = 0, maxd = 0, on = (uint32_t)ps2_gpu_hw(g[1]);
    uint64_t drawn = 0, all = 0;
    for (uint32_t step = 0; step < 12; ++step) {
        uint32_t w = 0, h = 0;
        scene_hw = 1 + (int)(step >> 1 & 1u);
        for (int i = 0; i < 2; ++i) {
            vk = g[i];
            ps2_gpu_attach(vk, &gs);
            ps2_gpu_set_native(vk, 200, 100);
            ps2_gpu_set_lazy_lo(vk, (int)(step >> 1 & 1u)); /* with and without the picture at the console's resolution */
            const Ps2RenderStats before = stats();
            hd_blend_scene(0x9e3779b97f4a7c15ull * (step + 1), 0x80u, (int)(step & 1));
            CHECK_EQ(ps2_gs_display_field(&gs, img[i], 200 * 100, &w, &h, 0), 1);
            ps2_gpu_forget(vk);
            if (i) {
                drawn += stats().native_prims - before.native_prims;
                all += stats().prims_drawn - before.prims_drawn;
            }
            for (uint32_t y = 0; y < 64; ++y)
                for (uint32_t x = 0; x < 128; ++x) zb[i][y * 128 + x] = *zpix(x, y);
            ps2_gpu_set_native(vk, 0, 0);
            CHECK_EQ(stats().api_errors, 0);
        }
        for (uint32_t i = 0; i < 128 * 64; ++i) z_diff += zb[0][i] != zb[1][i];
        for (uint32_t i = 0; i < 200 * 100 * 4; ++i) {
            const uint32_t d = (uint32_t)abs((int)img[0][i] - (int)img[1][i]);
            over1 += d > 1;
            if (d > maxd) maxd = d;
        }
    }
    scene_hw = 0;
    printf("  the device's depth and blending%s: %llu of %llu primitives; Z: %u words differ; larger picture: %u of %u values differ by more than 1, at most %u\n",
           on ? "" : " (not offered)", (unsigned long long)drawn, (unsigned long long)all, z_diff, over1, 12u * 200u * 100u * 3u, maxd);
    CHECK_EQ(z_diff, 0);
    if (on) CHECK(drawn * 3 > all); /* (32-bit texels: an alpha that may pass 1.0 is left to the layers) */
    CHECK(maxd <= 8 && over1 * 1000u <= 10u * 12u * 200u * 100u * 3u);
    vk = keep;
    ps2_gpu_attach(vk, &gs);
    ps2_gpu_destroy(g[0]);
    ps2_gpu_destroy(g[1]);
    clear();
}

static void hd_scale(void) {
    clear();
    env();
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
    uint32_t w = 0, h = 0;
    CHECK_EQ(ps2_gpu_set_scale(vk, 2), 2);
    CHECK_EQ(ps2_gpu_set_scale(vk, 9), 4);   /* above 4: 4 at most */
    CHECK_EQ(ps2_gpu_set_scale(vk, 0), 1);
    CHECK_EQ(ps2_gpu_set_scale(vk, 2), 2);
    CHECK_EQ(ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0), 1); /* the PCRTC buffer becomes a larger image */
    Ps2GpuHdStats h0 = ps2_gpu_hd_stats(vk);
    sprite(0, 0, 0, 32, 16, 0x000000ffu, 0);                    /* red */
    ps2_gs_write(&gs, PS2_GS_PRIM, 3);                         /* flat triangle, a diagonal edge */
    rgba(0x0000ff00u);
    xyz(32 << 4, 0, 0, 1);
    xyz(64 << 4, 0, 0, 1);
    xyz(64 << 4, 32 << 4, 0, 1);
    flush();
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    CHECK_EQ(w, 128);
    CHECK_EQ(h, 64);
    Ps2GpuHdStats h1 = ps2_gpu_hd_stats(vk);
    CHECK_EQ(h1.scale, 2);
    CHECK(h1.targets >= 1);
    CHECK(h1.hd_flushes > h0.hd_flushes);
    CHECK(h1.pictures > h0.pictures);
    /* local memory: the GS-resolution result */
    CHECK_EQ(*pix(10, 5) & 0xffffffu, 0x0000ffu);
    CHECK_EQ(*pix(40, 30) & 0xffffffu, 0);
    /* flat areas: 2x2 blocks of the same colour */
    int blocks = 1;
    for (uint32_t y = 0; y < 16; ++y)
        for (uint32_t x = 0; x < 32; ++x)
            for (uint32_t k = 0; k < 4; ++k) blocks &= is_rgb(hd_px(hd_img, 128, 2 * x + (k & 1), 2 * y + (k >> 1)), 255, 0, 0);
    CHECK(blocks);
    CHECK(is_rgb(hd_px(hd_img, 128, 70, 60), 0, 0, 0));        /* below the edge, left of it: background */
    CHECK(is_rgb(hd_px(hd_img, 128, 126, 2), 0, 255, 0));      /* inside the triangle */
    /* the edge: some 2x2 blocks are split (finer than the GS pixel) */
    int split = 0;
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 32; x < 64; ++x) {
            int g = 0;
            for (uint32_t k = 0; k < 4; ++k) g += is_rgb(hd_px(hd_img, 128, 2 * x + (k & 1), 2 * y + (k >> 1)), 0, 255, 0);
            split += g > 0 && g < 4;
        }
    CHECK(split > 10);
    /* a textured sprite (UV, 1:1) and a scissor: every 2x2 block is the GS
     * pixel under it (texel of i / 2, not of i), nothing past the scissor */
    tex_env();
    fill_texture(PS2_PSMCT32, 1, 64, 64);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 1, 6, 6, 1, 1, 0, 0, 0)); /* 64x64, RGBA, DECAL */
    ps2_gs_write(&gs, PS2_GS_SCISSOR_1, 47u << 16 | (uint64_t)31 << 48);
    tsprite(8, 18, 56, 30, 0, 0, 48 << 4, 12 << 4, 0x80808080u);
    flush();
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    int match = 1, clipped = 1;
    for (uint32_t y = 18; y < 30; ++y)
        for (uint32_t x = 8; x < 56; ++x)
            for (uint32_t k = 0; k < 4; ++k) {
                const uint8_t* q = hd_px(hd_img, 128, 2 * x + (k & 1), 2 * y + (k >> 1));
                uint32_t v = *pix(x, y);
                int eq = is_rgb(q, (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16));
                if (x < 48) match &= eq;
                else if (x > y + 33 || x + 1 < y + 32) clipped &= eq; /* the triangle drawn before stays (away from its edge) */
            }
    CHECK(match);
    CHECK(clipped);
    ps2_gs_write(&gs, PS2_GS_SCISSOR_1, 255u << 16 | (uint64_t)255 << 48);
    /* DEC-069: the shown buffer read back as a texture (a copy of the
     * triangle's edge, nearest, 1:1) reads the larger image: the copy keeps
     * the finer edge, pixel for pixel; local memory gets the GS result */
    {
        static uint8_t before[128 * 64 * 4];
        memcpy(before, hd_img, sizeof before);
        uint32_t src_gs[32 * 16];
        for (uint32_t y = 0; y < 16; ++y)
            for (uint32_t x = 0; x < 32; ++x) src_gs[y * 32 + x] = *pix(32 + x, y);
        Ps2GpuHdStats t0 = ps2_gpu_hd_stats(vk);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)FBW << 14 | (uint64_t)PS2_PSMCT32 << 20 | (uint64_t)9 << 26 | (uint64_t)6 << 30 |
                                             (uint64_t)1 << 34 | (uint64_t)1 << 35);
        /* TBP0 = frame buffer, 512x64 (wider than the 256-pixel buffer, as the
         * game's 1024x256 texture over its 640-pixel buffer), RGBA, DECAL */
        tsprite(0, 16, 32, 32, 32 << 4, 0, 64 << 4, 16 << 4, 0x80808080u);
        flush();
        CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
        CHECK_EQ(ps2_gpu_hd_stats(vk).hd_tex_flushes, t0.hd_tex_flushes + 1);
        int gs_same = 1, hd_same = 1, csplit = 0;
        for (uint32_t y = 0; y < 16; ++y)
            for (uint32_t x = 0; x < 32; ++x) gs_same &= *pix(x, 16 + y) == src_gs[y * 32 + x];
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 64; ++x)
                hd_same &= memcmp(hd_px(hd_img, 128, x, 32 + y), hd_px(before, 128, 64 + x, y), 3) == 0;
        for (uint32_t y = 0; y < 16; ++y)
            for (uint32_t x = 0; x < 32; ++x) {
                int g = 0;
                for (uint32_t k = 0; k < 4; ++k) g += is_rgb(hd_px(hd_img, 128, 2 * x + (k & 1), 32 + 2 * y + (k >> 1)), 0, 255, 0);
                csplit += g > 0 && g < 4;
            }
        CHECK(gs_same);
        CHECK(hd_same);
        CHECK(csplit > 5);
        /* texels past the buffer's width: read from local memory (the GS
         * texel under each larger pixel) */
        tsprite(48, 24, 64, 32, 300 << 4, 0, 316 << 4, 8 << 4, 0x80808080u);
        flush();
        CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
        CHECK_EQ(ps2_gpu_hd_stats(vk).hd_tex_flushes, t0.hd_tex_flushes + 2);
        int past = 1;
        for (uint32_t y = 24; y < 32; ++y)
            for (uint32_t x = 48; x < 64; ++x)
                for (uint32_t k = 0; k < 4; ++k) {
                    uint32_t v = *pix(x, y);
                    past &= is_rgb(hd_px(hd_img, 128, 2 * x + (k & 1), 2 * y + (k >> 1)), (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16));
                }
        CHECK(past);
    }
    ps2_gs_write(&gs, PS2_GS_TEX0_1, 0);
    /* a transfer into the displayed buffer reaches the larger image */
    ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)FBW << 48);
    ps2_gs_write(&gs, PS2_GS_TRXPOS, 0);
    ps2_gs_write(&gs, PS2_GS_TRXREG, 2 | (uint64_t)1 << 32);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 0);
    ps2_gs_write(&gs, PS2_GS_HWREG, 0x00ff000000ff0000ull);       /* two blue pixels at (0,0), (1,0) */
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    CHECK(ps2_gpu_hd_stats(vk).pages_refreshed > h1.pages_refreshed);
    int blue = 1;
    for (uint32_t x = 0; x < 4; ++x)
        for (uint32_t y = 0; y < 2; ++y) blue &= is_rgb(hd_px(hd_img, 128, x, y), 0, 0, 255);
    CHECK(blue);
    CHECK(is_rgb(hd_px(hd_img, 128, 4, 0), 255, 0, 0));        /* the rest of the larger drawing stays */
    /* DEC-179: a picture shown again: no page compared nor enlarged; a
     * transfer still going on when a picture is read (here two of its four
     * pixels) is seen both then and once it is complete */
    Ps2GpuHdStats n0 = ps2_gpu_hd_stats(vk);
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    Ps2GpuHdStats n1 = ps2_gpu_hd_stats(vk);
    CHECK_EQ(n1.pages_compared, n0.pages_compared);
    CHECK_EQ(n1.pages_refreshed, n0.pages_refreshed);
    CHECK(n1.pages_unwritten > n0.pages_unwritten);
    ps2_gs_write(&gs, PS2_GS_TRXPOS, (uint64_t)8 << 32);
    ps2_gs_write(&gs, PS2_GS_TRXREG, 4 | (uint64_t)1 << 32);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 0);
    ps2_gs_write(&gs, PS2_GS_HWREG, 0x00ff000000ff0000ull);
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    CHECK(is_rgb(hd_px(hd_img, 128, 16, 0), 0, 0, 255));
    CHECK(is_rgb(hd_px(hd_img, 128, 20, 0), 255, 0, 0));
    ps2_gs_write(&gs, PS2_GS_HWREG, 0x00ff000000ff0000ull);
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    CHECK(is_rgb(hd_px(hd_img, 128, 20, 0), 0, 0, 255));
    CHECK_EQ(ps2_gpu_hd_stats(vk).pages_missed, 0u);
    /* scale 1: the GS picture again, as read from local memory */
    CHECK_EQ(ps2_gpu_set_scale(vk, 1), 1);
    CHECK_EQ(ps2_gs_display_field(&gs, hd_ref, 64 * 32, &w, &h, 0), 1);
    CHECK_EQ(w, 64);
    CHECK_EQ(h, 32);
    int same = 1;
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 0; x < 64; ++x) {
            uint32_t v = *pix(x, y);
            same &= is_rgb(hd_px(hd_ref, 64, x, y), (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16));
        }
    CHECK(same);
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 0);
}

/* DEC-105: a triangle thinner than a GS pixel (Y 4.125 to 4.875) covers no
 * GS pixel but covers samples of the larger pass (Y 4.25 at scale 2): it is
 * drawn there, local memory gets nothing (the line across the dragon
 * ball's highlight when it was dropped). */
static void hd_sliver(void) {
    clear();
    env();
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
    uint32_t w = 0, h = 0;
    CHECK_EQ(ps2_gpu_set_scale(vk, 2), 2);
    CHECK_EQ(ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0), 1);
    ps2_gs_write(&gs, PS2_GS_PRIM, 3);
    rgba(0x0000ff00u);
    xyz(10 << 4, 66, 0, 1);
    xyz(40 << 4, 66, 0, 1);
    xyz(10 << 4, 78, 0, 1);
    flush();
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    CHECK_EQ(w, 128);
    int gs_none = 1, hd_green = 0;
    for (uint32_t x = 0; x < 64; ++x) gs_none &= (*pix(x, 4) & 0xffffffu) == 0 && (*pix(x, 5) & 0xffffffu) == 0;
    for (uint32_t x = 0; x < 128; ++x) hd_green += is_rgb(hd_px(hd_img, 128, x, 9), 0, 255, 0);
    CHECK(gs_none);
    CHECK(hd_green > 20);
    /* DEC-174: in the middle between two (Y 4.4375 to 4.5625, scale 2: the
     * sample at 4.5), then a sprite from Y 8.5: its first larger row (17)
     * is before GS row 9 */
    clear();
    CHECK_EQ(ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0), 1);
    ps2_gs_write(&gs, PS2_GS_PRIM, 6);
    rgba(0x0000ff00u);
    xyz(10 << 4, 71, 0, 1);
    xyz(40 << 4, 73, 0, 1);
    flush();
    ps2_gs_write(&gs, PS2_GS_PRIM, 6);
    xyz(10 << 4, 136, 0, 1);
    xyz(40 << 4, 192, 0, 1);
    flush();
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    int mid = 0, top = 0;
    for (uint32_t x = 0; x < 128; ++x) {
        mid += is_rgb(hd_px(hd_img, 128, x, 9), 0, 255, 0);
        top += is_rgb(hd_px(hd_img, 128, x, 17), 0, 255, 0);
    }
    CHECK_EQ(mid, 60);
    CHECK_EQ(top, 60);
    CHECK_EQ(ps2_gpu_set_scale(vk, 1), 1);
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 0);
}

/* DEC-098: the scale changes while the Z buffer is kept on the GPU (DEC-086,
 * not yet in local memory): the new larger Z image must get those depths,
 * not the old ones of local memory. Z = 1000 drawn at scale 1, then scale 2
 * and a sprite at Z = 500 with ZTST = GEQUAL: hidden in both pictures. */
static void hd_scale_change(void) {
    clear();
    env();
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
    uint32_t w = 0, h = 0;
    CHECK_EQ(ps2_gpu_set_scale(vk, 1), 1);
    ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | 1u << 17);        /* ZTE, ZTST = ALWAYS */
    sprite(0, 0, 0, 32, 16, 0x000000ffu, 1000);                  /* red, Z 1000 */
    /* the picture draws it and reads the frame back, not the Z buffer (DEC-094) */
    CHECK_EQ(ps2_gs_display_field(&gs, hd_ref, 64 * 32, &w, &h, 0), 1);
    CHECK_EQ(ps2_gpu_set_scale(vk, 2), 2);
    CHECK_EQ(ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0), 1);  /* the larger frame image is made */
    ps2_gs_write(&gs, PS2_GS_TEST_1, 1u << 16 | 2u << 17);        /* ZTE, ZTST = GEQUAL */
    sprite(0, 0, 0, 32, 16, 0x0000ff00u, 500);                   /* green, Z 500: behind */
    ps2_gpu_flush(vk);
    CHECK_EQ(ps2_gs_display_field(&gs, hd_img, 128 * 64, &w, &h, 0), 1);
    CHECK_EQ(w, 128);
    int red = 1;
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 0; x < 64; ++x) red &= is_rgb(hd_px(hd_img, 128, x, y), 255, 0, 0);
    CHECK(red);
    flush();
    CHECK_EQ(*pix(10, 5) & 0xffffffu, 0x0000ffu);
    CHECK_EQ(*zpix(10, 5), 1000u);
    ps2_gs_write(&gs, PS2_GS_TEST_1, 0);
    CHECK_EQ(ps2_gpu_set_scale(vk, 1), 1);
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 0);
}
#endif

#ifndef PS2_TEST_SW
/* Texture packs (DEC-073): a texture named in the pack is drawn from the
 * replacement (here twice larger, one colour); another texture is not; a
 * change of the texture's pages (Ps2Gs.changed, as a transfer from the host
 * announces) makes it a new texture again; a texture read from drawn pages
 * (render target) is never replaced. */
static void put16(FILE* f, unsigned v) { fputc((int)(v & 255), f); fputc((int)(v >> 8 & 255), f); }
static void put32(FILE* f, uint32_t v) { put16(f, v & 0xffffu); put16(f, v >> 16); }
static void zip1(const char* path, const char* name, const uint8_t* d, size_t n) { /* one stored entry */
    FILE* f = fopen(path, "wb");
    uint32_t crc = ps2_crc32(0, d, n);
    put32(f, 0x04034b50u); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
    put32(f, crc); put32(f, (uint32_t)n); put32(f, (uint32_t)n); put16(f, (unsigned)strlen(name)); put16(f, 0);
    fwrite(name, 1, strlen(name), f); fwrite(d, 1, n, f);
    long cd = ftell(f);
    put32(f, 0x02014b50u); put16(f, 20); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
    put32(f, crc); put32(f, (uint32_t)n); put32(f, (uint32_t)n); put16(f, (unsigned)strlen(name));
    put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0); put32(f, 0); put32(f, 0);
    fwrite(name, 1, strlen(name), f);
    long end = ftell(f);
    put32(f, 0x06054b50u); put16(f, 0); put16(f, 0); put16(f, 1); put16(f, 1); put32(f, (uint32_t)(end - cd)); put32(f, (uint32_t)cd); put16(f, 0);
    fclose(f);
}
static void zip2(const char* path, const char* n0, const uint8_t* d0, size_t s0, const char* n1, const uint8_t* d1, size_t s1) {
    /* two stored entries (DEC-133) */
    const char* names[2] = {n0, n1};
    const uint8_t* d[2] = {d0, d1};
    size_t n[2] = {s0, s1};
    uint32_t crc[2], at[2];
    FILE* f = fopen(path, "wb");
    for (int k = 0; k < 2; ++k) {
        crc[k] = ps2_crc32(0, d[k], n[k]);
        at[k] = (uint32_t)ftell(f);
        put32(f, 0x04034b50u); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, crc[k]); put32(f, (uint32_t)n[k]); put32(f, (uint32_t)n[k]); put16(f, (unsigned)strlen(names[k])); put16(f, 0);
        fwrite(names[k], 1, strlen(names[k]), f); fwrite(d[k], 1, n[k], f);
    }
    long cd = ftell(f);
    for (int k = 0; k < 2; ++k) {
        put32(f, 0x02014b50u); put16(f, 20); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, crc[k]); put32(f, (uint32_t)n[k]); put32(f, (uint32_t)n[k]); put16(f, (unsigned)strlen(names[k]));
        put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0); put32(f, 0); put32(f, at[k]);
        fwrite(names[k], 1, strlen(names[k]), f);
    }
    long end = ftell(f);
    put32(f, 0x06054b50u); put16(f, 0); put16(f, 0); put16(f, 2); put16(f, 2); put32(f, (uint32_t)(end - cd)); put32(f, (uint32_t)cd); put16(f, 0);
    fclose(f);
}
static void texture_pack(void) {
    clear();
    tex_env();
    for (uint32_t y = 0; y < 4; ++y)
        for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, 0x80000000u | (x * 4 + y) * 0x0a0b0cu);
    const uint64_t t0 = tex0v(PS2_PSMCT32, 1, 2, 2, 1, 1, 0, 0, 0); /* 4 x 4, TCC, DECAL */
    uint8_t px[4 * 4 * 4];
    CHECK(ps2_texpack_decode(&gs, t0, TEXA, NULL, px));
    uint64_t name = ps2_texpack_hash(px, 4, 4);
    uint8_t big[8 * 8 * 4];
    for (int i = 0; i < 64; ++i) { big[i * 4] = 10; big[i * 4 + 1] = 200; big[i * 4 + 2] = 30; big[i * 4 + 3] = 255; }
    size_t sz = 0;
    uint8_t* png = ps2_png_write(big, 8, 8, &sz);
    char entry[64];
    snprintf(entry, sizeof entry, "hd/%016llx.png", (unsigned long long)name);
    zip1("vk_texpack_test.zip", entry, png, sz);
    free(png);
    char err[256];
    Ps2TexPack* pack = ps2_texpack_open("vk_texpack_test.zip", err, sizeof err);
    CHECK(pack != NULL);
    if (!pack) return;
    ps2_gpu_set_texpack(vk, pack, NULL);
    ps2_gpu_texpack_wait(vk); /* ISSUE-120: decoded by worker threads, preloaded */
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(0, 0, 16, 16, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    int ok = 1;
    for (uint32_t y = 0; y < 16; ++y)
        for (uint32_t x = 0; x < 16; ++x) ok &= *pix(x, y) == 0x801ec80au; /* alpha 255 -> 0x80 */
    CHECK(ok);
    /* another texture: the original */
    ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, 0, 0, 0x80123456u);
    gs.changed(gs.user, TBP, TBP + 32);
    tsprite(20, 0, 24, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(20, 0), 0x80123456u);
    CHECK_EQ(*pix(21, 0), 0x80000000u | 4u * 0x0a0b0cu);
    /* the picture of the pack again: replaced again */
    ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, 0, 0, 0x80000000u);
    gs.changed(gs.user, TBP, TBP + 32);
    tsprite(30, 0, 34, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(31, 1), 0x801ec80au);
    /* a texture read from pages drawn by the renderer: not named */
    sprite(0, 40, 40, 44, 44, 0x80405060u, 0);
    flush();
    Ps2GpuPackStats before = ps2_gpu_pack_stats(vk);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, (uint64_t)FBW << 14 | (uint64_t)6 << 26 | (uint64_t)6 << 30 | (uint64_t)1 << 34 |
                                         (uint64_t)1 << 35); /* TBP0 0 = frame, CT32, 64 x 64, DECAL */
    tsprite(50, 50, 54, 54, 40 * 16, 40 * 16, 44 * 16, 44 * 16, 0);
    flush();
    Ps2GpuPackStats after = ps2_gpu_pack_stats(vk);
    CHECK_EQ(after.render_targets - before.render_targets, 1);
    CHECK_EQ(after.named, before.named);
    CHECK_EQ(*pix(52, 52), 0x80405060u);
    ps2_gpu_set_texpack(vk, NULL, NULL);
    ps2_texpack_close(pack);
    remove("vk_texpack_test.zip"); /* DEC-104: read from the file until closed */
    Ps2GpuPackStats st = ps2_gpu_pack_stats(vk);
    CHECK(st.loaded == 1 && st.replaced_prims == 2 && st.lookups == 3);
    CHECK_EQ(st.named, 2); /* the third picture was seen before: named from its pages, not decoded */
}

/* DEC-078: a sprite that reads part of its texture names that part (the
 * texels it reads, cut out), and its replacement covers that part only. */
static void texture_pack_zone(void) {
    clear();
    tex_env();
    for (uint32_t y = 0; y < 4; ++y)
        for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, 0x80000000u | (x * 4 + y + 1) * 0x030507u);
    gs.changed(gs.user, TBP, TBP + 32); /* as a transfer from the host announces it */
    const uint64_t t0 = tex0v(PS2_PSMCT32, 1, 2, 2, 1, 1, 0, 0, 0); /* 4 x 4, TCC, DECAL */
    uint8_t px[4 * 4 * 4], part[2 * 2 * 4];
    CHECK(ps2_texpack_decode(&gs, t0, TEXA, NULL, px));
    for (int y = 0; y < 2; ++y) memcpy(part + y * 2 * 4, px + ((y + 2) * 4 + 2) * 4, 2 * 4); /* texels 2..3 x 2..3 */
    uint64_t name = ps2_texpack_hash(part, 2, 2);
    uint8_t big[4 * 4 * 4];
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            uint8_t* q = big + (y * 4 + x) * 4;
            q[0] = (uint8_t)(x * 60); q[1] = (uint8_t)(y * 60); q[2] = 7; q[3] = 255;
        }
    size_t sz = 0;
    uint8_t* png = ps2_png_write(big, 4, 4, &sz);
    char entry[64];
    snprintf(entry, sizeof entry, "%016llx.png", (unsigned long long)name);
    zip1("vk_texpack_zone.zip", entry, png, sz);
    free(png);
    char err[256];
    Ps2TexPack* pack = ps2_texpack_open("vk_texpack_zone.zip", err, sizeof err);
    CHECK(pack != NULL);
    if (!pack) return;
    ps2_gpu_set_texpack(vk, pack, NULL);
    ps2_gpu_texpack_wait(vk);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(60, 0, 68, 8, 2 * 16, 2 * 16, 4 * 16, 4 * 16, 0); /* texels 2..4 drawn 4 times larger */
    /* the whole texture is another name: the original */
    tsprite(70, 0, 74, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(60, 0), 0x80070000u);
    CHECK_EQ(*pix(63, 1), 0x8007003cu); /* replacement texel (1, 0) */
    CHECK_EQ(*pix(67, 7), 0x8007b4b4u);
    CHECK_EQ(*pix(71, 2), 0x80000000u | (1u * 4 + 2 + 1) * 0x030507u);
    ps2_gpu_set_texpack(vk, NULL, NULL);
    ps2_texpack_close(pack);
    remove("vk_texpack_zone.zip"); /* DEC-104: read from the file until closed */
}

/* ISSUE-120: a replacement not decoded yet leaves the original drawn (the
 * renderer never decodes a PNG itself), the replacement once it is ready;
 * drawn smaller than its size, its smaller levels are read. Replacement
 * 16 x 16 for a 4 x 4 texture: columns 6..9 black, the others white. */
static void texture_pack_async_mips(void) {
    clear();
    tex_env();
    for (uint32_t y = 0; y < 4; ++y)
        for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, 0x80000000u | (x * 4 + y + 3) * 0x050302u);
    gs.changed(gs.user, TBP, TBP + 32);
    const uint64_t t0 = tex0v(PS2_PSMCT32, 1, 2, 2, 1, 1, 0, 0, 0); /* 4 x 4, TCC, DECAL */
    uint8_t px[4 * 4 * 4];
    CHECK(ps2_texpack_decode(&gs, t0, TEXA, NULL, px));
    uint64_t name = ps2_texpack_hash(px, 4, 4);
    uint8_t big[16 * 16 * 4];
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            uint8_t* q = big + (y * 16 + x) * 4;
            q[0] = q[1] = q[2] = x >= 6 && x <= 9 ? 0 : 255;
            q[3] = 255;
        }
    size_t sz = 0;
    uint8_t* png = ps2_png_write(big, 16, 16, &sz);
    char entry[64];
    snprintf(entry, sizeof entry, "%016llx.png", (unsigned long long)name);
    zip1("vk_texpack_mips.zip", entry, png, sz);
    free(png);
    char err[256];
    Ps2TexPack* pack = ps2_texpack_open("vk_texpack_mips.zip", err, sizeof err);
    CHECK(pack != NULL);
    if (!pack) return;
    /* a budget of one byte: the preload keeps nothing, so the first draw
     * surely finds the replacement not ready */
    ps2_gpu_set_texpack_cache(vk, 1, 1);
    ps2_gpu_set_texpack(vk, pack, NULL);
    Ps2GpuPackStats before = ps2_gpu_pack_stats(vk);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(80, 0, 96, 16, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(80, 0), 0x80000000u | 3u * 0x050302u); /* the original texel (0, 0) */
    ps2_gpu_texpack_wait(vk);
    tsprite(100, 0, 116, 16, 0, 0, 4 * 16, 4 * 16, 0); /* 4 times larger: level 0, as before */
    flush();
    CHECK_EQ(*pix(100, 0), 0x80ffffffu);
    CHECK_EQ(*pix(107, 3), 0x80000000u);
    CHECK_EQ(*pix(111, 3), 0x80ffffffu);
    tsprite(120, 0, 122, 2, 0, 0, 4 * 16, 4 * 16, 0); /* 2 times smaller: 8 replacement texels per pixel, level 3 */
    flush();
    uint32_t c = *pix(120, 0), g = c & 255u;
    CHECK(g > 150 && g < 230 && (c >> 8 & 255u) == g && (c >> 24) == 0x80u); /* grey: black columns averaged in */
    Ps2GpuPackStats st = ps2_gpu_pack_stats(vk);
    CHECK(st.not_ready > before.not_ready && st.on_demand == 1 && st.loaded == before.loaded + 1);
    ps2_gpu_set_texpack(vk, NULL, NULL);
    ps2_gpu_set_texpack_cache(vk, 0, 0);
    ps2_texpack_close(pack);
    remove("vk_texpack_mips.zip");
}

/* ISSUE-119: a pack's picture of the pixels stored at the top left of a
 * texture (DBZ Studio's "<ARCHIVE>/e<entry>_0x<offset>_t<texture>.png",
 * named by the game's code from the disc) covers that area, whatever part
 * of it a sprite reads; a picture of the whole texture replaces a sprite
 * that reads part of it. 4 x 4 texture; area 2 x 2 replaced by 8 x 8:
 * columns 0..3 white, 4..7 black. */
static void texture_pack_areas(void) {
    clear();
    tex_env();
    for (uint32_t y = 0; y < 4; ++y)
        for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, 0x80000000u | (x * 4 + y + 3) * 0x050302u);
    gs.changed(gs.user, TBP, TBP + 32);
    const uint64_t t0 = tex0v(PS2_PSMCT32, 1, 2, 2, 1, 1, 0, 0, 0); /* 4 x 4, TCC, DECAL */
    uint8_t px[4 * 4 * 4];
    CHECK(ps2_texpack_decode(&gs, t0, TEXA, NULL, px));
    uint8_t pic[8 * 8 * 4];
    for (int i = 0; i < 64; ++i) {
        uint8_t v = (i % 8) < 4 ? 255 : 0;
        pic[i * 4] = pic[i * 4 + 1] = pic[i * 4 + 2] = v;
        pic[i * 4 + 3] = 255;
    }
    size_t sz = 0;
    uint8_t* png = ps2_png_write(pic, 8, 8, &sz);
    zip1("vk_texpack_area.zip", "DATA_JP/e0001_0x20_t003_goku.png", png, sz);
    free(png);
    char err[256];
    Ps2TexPack* pack = ps2_texpack_open("vk_texpack_area.zip", err, sizeof err);
    CHECK(pack != NULL);
    if (!pack) return;
    Ps2TexPlace w;
    CHECK(ps2_texpack_places(pack) == 1 && ps2_texpack_count(pack) == 0);
    CHECK(ps2_texpack_place(pack, 0, &w) && strcmp(w.archive, "DATA_JP") == 0 && w.entry == 1 && w.offset == 0x20 && w.texture == 3);
    uint64_t name = ps2_texpack_hash_rect(px, 4, 2, 2);
    Ps2TexRect r = {2, 2, 2, 2};
    CHECK(ps2_texpack_name_places(pack, &name, &r) == 1 && ps2_texpack_count(pack) == 1 && ps2_texpack_places(pack) == 0);
    ps2_gpu_set_texpack(vk, pack, NULL);
    ps2_gpu_texpack_wait(vk);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    /* the sprite reads texels (0..2, 0..1): its own name is not in the pack */
    tsprite(0, 40, 8, 44, 0, 0, 2 * 16, 1 * 16, 0);
    /* texels (2..4, 0..2): past the stored area, the original */
    tsprite(10, 40, 18, 48, 2 * 16, 0, 4 * 16, 2 * 16, 0);
    flush();
    CHECK_EQ(*pix(1, 41), 0x80ffffffu);
    CHECK_EQ(*pix(6, 41), 0x80000000u);
    CHECK_EQ(*pix(10, 40), 0x80000000u | (2u * 4 + 0 + 3) * 0x050302u);
    ps2_gpu_set_texpack(vk, NULL, NULL);
    ps2_texpack_close(pack);
    remove("vk_texpack_area.zip");
    /* the whole texture in the pack, a sprite reading texels (2..4, 2..4) */
    uint8_t grey[16 * 16 * 4];
    for (int i = 0; i < 256; ++i) {
        grey[i * 4] = grey[i * 4 + 1] = grey[i * 4 + 2] = 0x60;
        grey[i * 4 + 3] = 255;
    }
    png = ps2_png_write(grey, 16, 16, &sz);
    char entry[64];
    snprintf(entry, sizeof entry, "%016llx.png", (unsigned long long)ps2_texpack_hash(px, 4, 4));
    zip1("vk_texpack_whole.zip", entry, png, sz);
    free(png);
    pack = ps2_texpack_open("vk_texpack_whole.zip", err, sizeof err);
    CHECK(pack != NULL);
    if (!pack) return;
    ps2_gpu_set_texpack(vk, pack, NULL);
    ps2_gpu_texpack_wait(vk);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(20, 40, 28, 48, 2 * 16, 2 * 16, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(22, 42), 0x80606060u);
    ps2_gpu_set_texpack(vk, NULL, NULL);
    ps2_texpack_close(pack);
    remove("vk_texpack_whole.zip");
}

/* DEC-132: a texture's name does not depend on where it is. The same 4 x 4
 * texels at another page (TBP0 on a page: found by its page words, no
 * decoding) and at a block inside a page (DEC-133: found by its texel
 * values) get the pack's replacement; other texels are named anew. DEC-133:
 * the naming log has one line per texture hashed. */
static void texture_pack_moved(void) {
    clear();
    tex_env();
    const uint32_t at[3] = {TBP, TBP + 128u, TBP + 64u + 3u}; /* first, page-aligned move, inside a page */
    memset(&vram[(size_t)TBP * 64u], 0, 6u * 8192u); /* the 6 pages used: nothing left from other tests */
    for (int k = 0; k < 3; ++k)
        for (uint32_t y = 0; y < 4; ++y)
            for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, at[k], 1, x, y, 0x80000000u | (x * 4 + y + 5) * 0x0b0705u);
    gs.changed(gs.user, TBP, TBP + 160u);
    const uint64_t t0 = tex0v(PS2_PSMCT32, 1, 2, 2, 1, 1, 0, 0, 0); /* 4 x 4, TCC, DECAL */
    uint8_t px[4 * 4 * 4];
    CHECK(ps2_texpack_decode(&gs, t0, TEXA, NULL, px));
    uint64_t name = ps2_texpack_hash(px, 4, 4);
    uint8_t big[8 * 8 * 4];
    for (int i = 0; i < 64; ++i) { big[i * 4] = 40; big[i * 4 + 1] = 90; big[i * 4 + 2] = 160; big[i * 4 + 3] = 255; }
    size_t sz = 0;
    uint8_t* png = ps2_png_write(big, 8, 8, &sz);
    char entry[64];
    snprintf(entry, sizeof entry, "%016llx.png", (unsigned long long)name);
    zip1("vk_texpack_moved.zip", entry, png, sz);
    free(png);
    char err[256];
    Ps2TexPack* pack = ps2_texpack_open("vk_texpack_moved.zip", err, sizeof err);
    CHECK(pack != NULL);
    if (!pack) return;
    ps2_gpu_set_texpack(vk, pack, NULL);
    ps2_gpu_texpack_wait(vk);
    CHECK_EQ(ps2_gpu_set_naming_log(vk, "vk_naming.log"), 1);
    Ps2GpuPackStats s0 = ps2_gpu_pack_stats(vk);
    for (int k = 0; k < 3; ++k) {
        ps2_gs_write(&gs, PS2_GS_TEX0_1, (t0 & ~(uint64_t)0x3fff) | at[k]);
        tsprite(10u * (uint32_t)k, 0, 10u * (uint32_t)k + 4u, 4, 0, 0, 4 * 16, 4 * 16, 0);
    }
    flush();
    for (int k = 0; k < 3; ++k) CHECK_EQ(*pix(10u * (uint32_t)k + 1u, 1), 0x80a05a28u);
    Ps2GpuPackStats s1 = ps2_gpu_pack_stats(vk);
    CHECK_EQ(s1.named - s0.named, 1);           /* the first one */
    CHECK_EQ(s1.moved_hits - s0.moved_hits, 1); /* the page-aligned one: by its page words */
    CHECK_EQ(s1.zone_hits - s0.zone_hits, 1);   /* DEC-133: the one inside a page, by its texel values */
    CHECK_EQ(s1.lookups - s0.lookups, 3);
    CHECK_EQ(ps2_gpu_set_naming_log(vk, NULL), 0); /* closed */
    {
        FILE* lf = fopen("vk_naming.log", "rb");
        char line[512];
        int lines = 0, matched = 0;
        while (lf && fgets(line, sizeof line, lf)) {
            ++lines;
            matched += strstr(line, " psm=0 tw=2 th=2 ") && strstr(line, " match=1 ") ? 1 : 0;
        }
        if (lf) fclose(lf);
        CHECK_EQ(lines, 1);
        CHECK_EQ(matched, 1);
        remove("vk_naming.log");
    }
    /* other texels at the moved place: named anew, original drawn */
    ps2_gs_write_pixel(vram, PS2_PSMCT32, at[2], 1, 0, 0, 0x80010203u);
    gs.changed(gs.user, at[2], at[2] + 1u);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, (t0 & ~(uint64_t)0x3fff) | at[2]);
    tsprite(40, 0, 44, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(40, 0), 0x80010203u);
    Ps2GpuPackStats s2 = ps2_gpu_pack_stats(vk);
    CHECK_EQ(s2.named - s1.named, 1);
    CHECK_EQ(s1.loaded - s0.loaded, 1); /* one replacement for the three places */
    CHECK_EQ(s2.loaded, s1.loaded);
    /* DEC-132: no usage list set: nothing written */
    CHECK_EQ(ps2_gpu_texpack_usage_save(vk), 0);
    /* with one: the replacement drawn is listed, written once, read back
     * (decoded first) at the next ps2_gpu_set_texpack */
    remove("vk_usage.txt");
    ps2_gpu_set_texpack_usage(vk, "vk_usage.txt");
    ps2_gpu_set_texpack(vk, pack, NULL);
    CHECK_EQ(ps2_gpu_pack_stats(vk).usage_listed, 0); /* no file yet */
    ps2_gpu_texpack_wait(vk);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(50, 0, 54, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(51, 1), 0x80a05a28u);
    CHECK_EQ(ps2_gpu_texpack_usage_save(vk), 1);
    CHECK_EQ(ps2_gpu_texpack_usage_save(vk), 0); /* nothing new */
    ps2_gpu_set_texpack(vk, pack, NULL);
    CHECK_EQ(ps2_gpu_pack_stats(vk).usage_listed, 1);
    ps2_gpu_set_texpack_usage(vk, NULL);
    remove("vk_usage.txt");
    ps2_gpu_set_texpack(vk, NULL, NULL);
    ps2_texpack_close(pack);
    remove("vk_texpack_moved.zip");
}

/* DEC-133: (1) a zone's name found by the texel values it reads: texels
 * changed outside the zone (same page) do not rename it; texels changed in
 * it do. (2) a slot changing every picture, never in the pack, is not named
 * from its 9th picture on, and named once when it stays the same a picture. */
static void texture_pack_zone_stream(void) {
    clear();
    tex_env();
    memset(&vram[(size_t)TBP * 64u], 0, 8u * 8192u);
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 8; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, 0x80000000u | (x * 8 + y + 3) * 0x050b07u);
    gs.changed(gs.user, TBP, TBP + 32u);
    const uint64_t t0 = tex0v(PS2_PSMCT32, 1, 3, 3, 1, 1, 0, 0, 0); /* 8 x 8, TCC, DECAL */
    uint8_t px[8 * 8 * 4], zone[4 * 4 * 4];
    CHECK(ps2_texpack_decode(&gs, t0, TEXA, NULL, px));
    for (int y = 0; y < 4; ++y) memcpy(zone + y * 16, px + y * 32, 16);
    const uint64_t name = ps2_texpack_hash(zone, 4, 4); /* the 4 x 4 zone at (0, 0) */
    uint8_t big[8 * 8 * 4];
    for (int i = 0; i < 64; ++i) { big[i * 4] = 40; big[i * 4 + 1] = 90; big[i * 4 + 2] = 160; big[i * 4 + 3] = 255; }
    size_t sz = 0;
    uint8_t* png = ps2_png_write(big, 8, 8, &sz);
    char entry[64];
    snprintf(entry, sizeof entry, "%016llx.png", (unsigned long long)name);
    zip1("vk_texpack_zs.zip", entry, png, sz);
    free(png);
    char err[256];
    Ps2TexPack* pack = ps2_texpack_open("vk_texpack_zs.zip", err, sizeof err);
    CHECK(pack != NULL);
    if (!pack) return;
    ps2_gpu_set_texpack(vk, pack, NULL);
    ps2_gpu_texpack_wait(vk);
    Ps2GpuPackStats s0 = ps2_gpu_pack_stats(vk);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(0, 0, 4, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(1, 1), 0x80a05a28u);
    /* outside the zone, same page: found by the zone's texels */
    ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, 6, 6, 0x80123456u);
    gs.changed(gs.user, TBP, TBP + 1u);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(8, 0, 12, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(9, 1), 0x80a05a28u);
    Ps2GpuPackStats s1 = ps2_gpu_pack_stats(vk);
    CHECK_EQ(s1.named - s0.named, 1);
    CHECK_EQ(s1.zone_hits - s0.zone_hits, 1);
    /* in the zone: named anew, original drawn */
    ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, 0, 0, 0x80010203u);
    gs.changed(gs.user, TBP, TBP + 1u);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, t0);
    tsprite(16, 0, 20, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(16, 0), 0x80010203u);
    Ps2GpuPackStats s2 = ps2_gpu_pack_stats(vk);
    CHECK_EQ(s2.named - s1.named, 1);
    CHECK_EQ(s2.zone_hits, s1.zone_hits);

    /* (2) a 4 x 4 slot at another page, new texels every picture */
    const uint32_t tbp2 = TBP + 128u;
    const uint64_t t2 = (tex0v(PS2_PSMCT32, 1, 2, 2, 1, 1, 0, 0, 0) & ~(uint64_t)0x3fff) | tbp2;
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
    static uint8_t img[64 * 32 * 4];
    uint32_t w = 0, h = 0;
    Ps2GpuPackStats a = ps2_gpu_pack_stats(vk);
    for (uint32_t k = 0; k < 12; ++k) {
        CHECK_EQ(ps2_gs_display_field(&gs, img, 64 * 32, &w, &h, 0), 1); /* a new picture */
        for (uint32_t y = 0; y < 4; ++y)
            for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, tbp2, 1, x, y, 0x80000000u | (k * 16 + x * 4 + y + 1) * 0x010101u);
        gs.changed(gs.user, tbp2, tbp2 + 1u);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, t2);
        tsprite(24, 0, 28, 4, 0, 0, 4 * 16, 4 * 16, 0);
        flush();
        CHECK_EQ(*pix(24, 0), 0x80000000u | (k * 16 + 1) * 0x010101u); /* the original, always */
    }
    Ps2GpuPackStats b = ps2_gpu_pack_stats(vk);
    CHECK_EQ(b.named - a.named, 8);          /* pictures 1 to 8 */
    CHECK_EQ(b.streamed_skips - a.streamed_skips, 4); /* 9 to 12 */
    /* unchanged for a picture: named once */
    for (int k = 0; k < 2; ++k) {
        CHECK_EQ(ps2_gs_display_field(&gs, img, 64 * 32, &w, &h, 0), 1);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, t2);
        tsprite(32, 0, 36, 4, 0, 0, 4 * 16, 4 * 16, 0);
        flush();
        CHECK_EQ(*pix(32, 0), 0x80000000u | (11 * 16 + 1) * 0x010101u);
    }
    Ps2GpuPackStats c = ps2_gpu_pack_stats(vk);
    CHECK_EQ(c.named - b.named, 1);
    CHECK_EQ(c.streamed_skips, b.streamed_skips);
    ps2_gpu_set_texpack(vk, NULL, NULL);
    ps2_texpack_close(pack);
    remove("vk_texpack_zs.zip");
}

/* DEC-133: new replacements loaded per picture are limited (the first one
 * always loads): with a limit below two replacements, the second texture
 * drawn in a picture keeps its original until the next picture, then is
 * replaced (retried although no texture became ready meanwhile). */
static void texture_pack_limit(void) {
    clear();
    tex_env();
    const uint32_t tbp2 = TBP + 64u;
    for (uint32_t y = 0; y < 4; ++y)
        for (uint32_t x = 0; x < 4; ++x) {
            ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, 0x80000000u | (x * 4 + y + 7) * 0x030507u);
            ps2_gs_write_pixel(vram, PS2_PSMCT32, tbp2, 1, x, y, 0x80000000u | (x * 4 + y + 9) * 0x070503u);
        }
    gs.changed(gs.user, TBP, tbp2 + 32);
    const uint64_t ta = tex0v(PS2_PSMCT32, 1, 2, 2, 1, 1, 0, 0, 0); /* 4 x 4, TCC, DECAL */
    const uint64_t tb = (ta & ~(uint64_t)0x3fff) | tbp2;
    uint8_t px[4 * 4 * 4];
    uint64_t names[2];
    CHECK(ps2_texpack_decode(&gs, ta, TEXA, NULL, px));
    names[0] = ps2_texpack_hash(px, 4, 4);
    CHECK(ps2_texpack_decode(&gs, tb, TEXA, NULL, px));
    names[1] = ps2_texpack_hash(px, 4, 4);
    /* one zip, two 8 x 8 entries: red (A) and blue (B); 85 texels each with the smaller levels */
    remove("vk_texpack_limit.zip");
    {
        uint8_t pic[2][8 * 8 * 4];
        for (int i = 0; i < 64; ++i) {
            pic[0][i * 4] = 255, pic[0][i * 4 + 1] = 0, pic[0][i * 4 + 2] = 0, pic[0][i * 4 + 3] = 255;
            pic[1][i * 4] = 0, pic[1][i * 4 + 1] = 0, pic[1][i * 4 + 2] = 255, pic[1][i * 4 + 3] = 255;
        }
        size_t sz[2];
        uint8_t* png[2];
        char entry[2][64];
        for (int k = 0; k < 2; ++k) {
            png[k] = ps2_png_write(pic[k], 8, 8, &sz[k]);
            snprintf(entry[k], sizeof entry[k], "%016llx.png", (unsigned long long)names[k]);
        }
        zip2("vk_texpack_limit.zip", entry[0], png[0], sz[0], entry[1], png[1], sz[1]);
        free(png[0]);
        free(png[1]);
    }
    char err[256];
    Ps2TexPack* pack = ps2_texpack_open("vk_texpack_limit.zip", err, sizeof err);
    CHECK(pack != NULL);
    if (!pack) return;
    ps2_gpu_set_texpack_limit(vk, 85 * 4 + 16); /* room for one */
    ps2_gpu_set_texpack(vk, pack, NULL);
    ps2_gpu_texpack_wait(vk); /* both decoded: only the limit holds B back */
    Ps2GpuPackStats before = ps2_gpu_pack_stats(vk);
    /* a new picture (counted when the display is read) */
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)63 << 32 | (uint64_t)31 << 44);
    static uint8_t img[64 * 32 * 4];
    uint32_t w = 0, h = 0;
    CHECK_EQ(ps2_gs_display_field(&gs, img, 64 * 32, &w, &h, 0), 1);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, ta);
    tsprite(0, 0, 4, 4, 0, 0, 4 * 16, 4 * 16, 0);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tb);
    tsprite(8, 0, 12, 4, 0, 0, 4 * 16, 4 * 16, 0);
    tsprite(16, 0, 20, 4, 0, 0, 4 * 16, 4 * 16, 0); /* B again, same picture: still the original */
    flush();
    CHECK_EQ(*pix(1, 1), 0x800000ffu);                              /* A: red */
    CHECK_EQ(*pix(8, 0), 0x80000000u | 9u * 0x070503u);             /* B: original texel (0, 0) */
    CHECK_EQ(*pix(17, 0), 0x80000000u | 13u * 0x070503u);           /* original texel (1, 0) */
    Ps2GpuPackStats mid = ps2_gpu_pack_stats(vk);
    CHECK(mid.loaded == before.loaded + 1 && mid.rep_deferred > before.rep_deferred);
    CHECK(mid.rep_pic_max_bytes >= 85 * 4);
    /* the next picture: B loads */
    CHECK_EQ(ps2_gs_display_field(&gs, img, 64 * 32, &w, &h, 0), 1);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tb);
    tsprite(24, 0, 28, 4, 0, 0, 4 * 16, 4 * 16, 0);
    flush();
    CHECK_EQ(*pix(25, 1), 0x80ff0000u); /* blue */
    Ps2GpuPackStats st = ps2_gpu_pack_stats(vk);
    CHECK_EQ(st.loaded, before.loaded + 2);
    ps2_gpu_set_texpack(vk, NULL, NULL);
    ps2_gpu_set_texpack_limit(vk, 0);
    ps2_texpack_close(pack);
    remove("vk_texpack_limit.zip");
}
#endif

#ifndef PS2_TEST_SW
static double bench_now(void) {
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
/* `fill [width height]`: cost of a pixel of the larger image, by kind of
 * primitive, on this device (docs/performance/FIGHT_BENCH.md). Not a test. */
static int fill_bench(uint32_t out_w, uint32_t out_h) {
    static const char* const names[] = {"flat", "flat, Z", "texture", "texture, bilinear", "texture, bilinear, blend, Z test", "triangles STQ, bilinear, blend, Z test"};
    static uint32_t img[4];
    char err[256];
    const uint32_t W = 256, H = 224, PRIMS = 24, ROUNDS = 12;
    set_env("PS2_GPU_LAZY_LO", "");
    Ps2GpuOptions opt = {0, 0, 1, PS2_TEST_API, 1};
    vk = ps2_gpu_create(&opt, err, sizeof err);
    if (!vk) { printf("SKIP: %s\n", err); return 77; }
    printf("%s, %u x %u\n", ps2_gpu_device_name(vk), out_w, out_h);
    memset(&gs, 0, sizeof gs);
    ps2_gs_init(&gs, vram);
    ps2_gpu_attach(vk, &gs);
    ps2_gpu_set_native(vk, out_w, out_h);
    env();
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, FBW << 9);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)(W * 4 - 1) << 32 | (uint64_t)(H - 1) << 44 | 3ull << 23);
    for (uint32_t y = 0; y < 64; ++y)
        for (uint32_t x = 0; x < 64; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, TBP, 1, x, y, (rnd() & 0x00ffffffu) | 0x60000000u);
    for (int kind = -1; kind < 6; ++kind) { /* -1: the clocks go up */
        const int k = kind < 0 ? 4 : kind;
        const uint64_t zt = k == 1 || k >= 4 ? 1u << 16 | 2u << 17 : 0;
        ps2_gs_write(&gs, PS2_GS_TEST_1, zt);
        ps2_gs_write(&gs, PS2_GS_ZBUF_1, ZBP | 1u << 24 | (uint64_t)(k != 1) << 32);
        ps2_gs_write(&gs, PS2_GS_ALPHA_1, 0 | 1u << 2 | 0u << 4 | 1u << 6);
        ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0v(PS2_PSMCT32, 1, 6, 6, 1, 0, 0, 0, 0));
        ps2_gs_write(&gs, PS2_GS_TEX1_1, k >= 3 ? 1u << 5 | 1u << 6 : 0);
        ps2_gs_write(&gs, PS2_GS_CLAMP_1, 0);
        uint32_t w = 0, h = 0;
        ps2_gs_display_field(&gs, NULL, 0, &w, &h, 0);
        double t0 = 0;
        for (uint32_t n = 0; n < ROUNDS + 2; ++n) {
            if (n == 2) { ps2_gpu_forget(vk); t0 = bench_now(); }
            for (uint32_t i = 0; i < PRIMS; ++i) {
                if (k < 5) {
                    ps2_gs_write(&gs, PS2_GS_PRIM, 6 | (k >= 2) << 4 | (k == 4) << 6 | 1u << 8);
                    rgba(0x60808080u + i);
                    uv(0, 0);
                    xyz(0, 0, 100 + i, 1);
                    uv(64 * 16 - 1, 64 * 16 - 1);
                    xyz(W << 4, H << 4, 100 + i, 1);
                } else {
                    static const uint8_t cx[6] = {0, 1, 0, 1, 1, 0}, cy[6] = {0, 0, 1, 0, 1, 1};
                    ps2_gs_write(&gs, PS2_GS_PRIM, 3 | 1u << 3 | 1u << 4 | 1u << 6);
                    for (int v = 0; v < 6; ++v) {
                        const float q = 1.0f, s = cx[v], t = cy[v];
                        uint32_t sb, tb, qb;
                        memcpy(&sb, &s, 4);
                        memcpy(&tb, &t, 4);
                        memcpy(&qb, &q, 4);
                        ps2_gs_write(&gs, PS2_GS_RGBAQ, 0x60808080u | (uint64_t)qb << 32);
                        ps2_gs_write(&gs, PS2_GS_ST, sb | (uint64_t)tb << 32);
                        xyz((cx[v] * W) << 4, (cy[v] * H) << 4, 100 + i, 1);
                    }
                }
            }
            ps2_gpu_flush(vk);
        }
        ps2_gpu_forget(vk); /* waits for the device */
        const double ns = (bench_now() - t0) * 1e9 / ((double)out_w * out_h * PRIMS * ROUNDS);
        if (kind >= 0) printf("  %-40s %6.3f ns per pixel, %5.2f ms for a whole picture\n", names[k], ns, ns * out_w * out_h / 1e6);
    }
    (void)img;
    printf("  api errors: %llu\n", (unsigned long long)stats().api_errors);
    ps2_gpu_destroy(vk);
    return 0;
}
#endif

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    /* DEC-159: the tests read local memory as the exact GS result; the
     * larger-size-only mode is tested by lazy_lo_test */
    putenv((char*)"PS2_GPU_LAZY_LO=0"); /* the CI shows how far it went when the driver crashes */
    int only_textures = argc > 1 && strcmp(argv[1], "textures") == 0; /* quicker runs while developing */
    vram = calloc(PS2_GS_VRAM_WORDS, 4);
    if (!vram) return 2;
#ifndef PS2_TEST_SW
    if (argc > 1 && strcmp(argv[1], "fill") == 0)
        return fill_bench(argc > 3 ? (uint32_t)atoi(argv[2]) : 1920, argc > 3 ? (uint32_t)atoi(argv[3]) : 1440);
#endif
#ifdef PS2_TEST_SW
    sw = ps2_sw_create();
    if (!sw) return 2;
    printf("renderer: CPU\n");
    memset(&gs, 0, sizeof gs);
    ps2_gs_init(&gs, vram);
    ps2_sw_attach(sw, &gs);
    run_all(only_textures);
    Ps2RenderStats st = stats();
    printf("cpu: %d checks, %d failures (%llu primitives)\n", checks, failures, (unsigned long long)st.prims_drawn);
    ps2_sw_destroy(sw);
#else
    char err[256];
    /* lavapipe by default (reproducible); PS2_VK_HARDWARE=1 selects the GPU */
    const char* hw = getenv("PS2_VK_HARDWARE");
    /* both ordering paths: ordered pixel interlock if the device has it,
     * then barriers between overlapping primitives (DEC-042) */
    for (int pass = 0; pass < 2; ++pass) {
        Ps2GpuOptions opt = {!(hw && hw[0] == '1'), 1, pass, PS2_TEST_API, 1}; /* hd_textures: tested below (DEC-069) */
        vk = ps2_gpu_create(&opt, err, sizeof err);
        if (!vk) {
            printf("SKIP: %s\n", err);
            return 77;
        }
        int il = ps2_gpu_interlock(vk);
        printf("%s device: %s, ordering: %s\n", ps2_gpu_api_name(ps2_gpu_api(vk)), ps2_gpu_device_name(vk), il ? "pixel interlock" : "barriers");
        if (pass == 0 && !il) printf("  (no ordered pixel interlock on this device: barriers tested twice)\n");
        CHECK(pass == 0 || !il);
        memset(&gs, 0, sizeof gs);
        ps2_gs_init(&gs, vram);
        ps2_gpu_attach(vk, &gs);
        run_all(only_textures);
        hd_scale();
        hd_native();
        lazy_lo_test();
        pick_pass_test();
        large_batch_test();
        read_rect_test();
        region_bound_test();
        unused_z_test();
        kept_pages_test();
        same_state_test();
        gpu_copy_test();
        hd_scale_change();
        hd_sliver();
        native_draw_test();
        hd_blend_test();
        light_test();
        one_pass_test();
        hw_test();
        texture_pack();
        texture_pack_zone();
        texture_pack_async_mips();
        texture_pack_areas();
        texture_pack_limit();
        texture_pack_moved();
        texture_pack_zone_stream();
        Ps2RenderStats st = stats();
        CHECK_EQ(st.api_errors, 0);
        CHECK_EQ(st.validation_messages, 0);
        printf("%s: %d checks, %d failures (%llu primitives, %llu groups, %llu flushes, %llu validation messages)\n", ps2_gpu_api_name(PS2_TEST_API), checks,
               failures, (unsigned long long)st.prims_drawn, (unsigned long long)st.groups, (unsigned long long)st.flushes,
               (unsigned long long)st.validation_messages);
        ps2_gpu_destroy(vk);
    }
#endif
    free(vram);
    return failures ? 1 : 0;
}
