/* FR : Tests de l'agrandissement des textures (DEC-096) : tailles, aplats, absence de halo et de fuite de couleur, contours nets. */
/* DEC-096: texture upscaling (engine/graphics/ps2_upscale.c). */
#include "graphics/ps2_upscale.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void put(uint8_t* t, uint32_t w, uint32_t x, uint32_t y, int r, int g, int b, int a) {
    uint8_t* p = t + ((size_t)y * w + x) * 4;
    p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b; p[3] = (uint8_t)a;
}

static void sizes(void) {
    CHECK(ps2_upscale_factor(128, 128, 8) == 8);
    CHECK(ps2_upscale_factor(256, 64, 8) == 8);
    CHECK(ps2_upscale_factor(512, 64, 8) == 4);   /* 2048 at most */
    CHECK(ps2_upscale_factor(1024, 1024, 4) == 2);
    CHECK(ps2_upscale_factor(2048, 8, 2) == 0);   /* not even 2x */
    CHECK(ps2_upscale_factor(64, 64, 1) == 0);
    CHECK(ps2_upscale_factor(64, 64, 12) == 8);
    CHECK(ps2_upscale_factor(0, 64, 4) == 0);
    CHECK(ps2_upscale_style("digital") == PS2_UPSCALE_DIGITAL);
    CHECK(ps2_upscale_style("standard") == PS2_UPSCALE_STANDARD);
    CHECK(ps2_upscale_style("ai") == -1);
    CHECK(ps2_upscale_style(NULL) == -1);
    uint8_t t[16] = {0};
    CHECK(ps2_upscale(t, 2, 2, 1, 0) == NULL);
    CHECK(ps2_upscale(t, 2, 2, 9, 0) == NULL);
    CHECK(ps2_upscale(t, 0, 2, 2, 0) == NULL);
    CHECK(ps2_upscale(NULL, 2, 2, 2, 0) == NULL);
}

/* a flat texture stays exactly flat, every factor and style */
static void flat(void) {
    uint8_t t[8 * 4 * 4];
    for (int i = 0; i < 8 * 4; ++i) put(t, 8, (uint32_t)(i % 8), (uint32_t)(i / 8), 200, 100, 30, 0x80);
    for (int n = 2; n <= 8; ++n)
        for (int s = 0; s < 2; ++s) {
            uint8_t* o = ps2_upscale(t, 8, 4, n, s);
            CHECK(o != NULL);
            if (!o) continue;
            int ok = 1;
            for (int i = 0; i < 8 * n * 4 * n; ++i) ok &= o[i * 4] == 200 && o[i * 4 + 1] == 100 && o[i * 4 + 2] == 30 && o[i * 4 + 3] == 0x80;
            CHECK(ok);
            free(o);
        }
}

/* a black / white step: no value outside the two (no halo); standard rises
 * monotonically across it; digital has only the two values except within
 * about one output pixel of the edge */
static void edge(void) {
    const uint32_t w = 8, h = 8;
    uint8_t t[8 * 8 * 4];
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) put(t, w, x, y, x < 4 ? 0 : 255, x < 4 ? 0 : 255, x < 4 ? 0 : 255, 0x80);
    for (int n = 2; n <= 8; n += 2) {
        uint8_t* s = ps2_upscale(t, w, h, n, PS2_UPSCALE_STANDARD);
        uint8_t* d = ps2_upscale(t, w, h, n, PS2_UPSCALE_DIGITAL);
        CHECK(s && d);
        if (!s || !d) { free(s); free(d); continue; }
        uint32_t W = w * (uint32_t)n;
        int mono = 1, mid_d = 0;
        for (uint32_t y = 0; y < h * (uint32_t)n; ++y)
            for (uint32_t x = 1; x < W; ++x) mono &= s[(y * W + x) * 4] >= s[(y * W + x - 1) * 4];
        for (uint32_t x = 0; x < W; ++x) {
            int v = d[(3 * (uint32_t)n * W + x) * 4];
            if (v != 0 && v != 255) ++mid_d;
        }
        CHECK(mono);
        CHECK(mid_d <= 2); /* the anti-aliased step: at most two pixels between */
        /* far from the edge: the plain values */
        CHECK(s[(5 * (uint32_t)n * W + 0) * 4] == 0 && s[(5 * (uint32_t)n * W + W - 1) * 4] == 255);
        /* standard is soft: more in-between values than digital */
        int mid_s = 0;
        for (uint32_t x = 0; x < W; ++x) {
            int v = s[(3 * (uint32_t)n * W + x) * 4];
            if (v != 0 && v != 255) ++mid_s;
        }
        CHECK(mid_s >= mid_d);
        free(s);
        free(d);
    }
}

/* transparent texels with another colour: none of it reaches the opaque
 * part (premultiplied resampling) */
static void no_bleed(void) {
    const uint32_t w = 8, h = 2;
    uint8_t t[8 * 2 * 4];
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            if (x < 4) put(t, w, x, y, 255, 0, 0, 0x80);
            else put(t, w, x, y, 0, 255, 0, 0);
        }
    for (int st = 0; st < 2; ++st) {
        uint8_t* o = ps2_upscale(t, w, h, 4, st);
        CHECK(o != NULL);
        if (!o) continue;
        int ok = 1, alpha_ok = 1;
        for (uint32_t i = 0; i < w * 4 * h * 4; ++i) {
            if (o[i * 4 + 3]) ok &= o[i * 4 + 1] == 0;
            alpha_ok &= o[i * 4 + 3] <= 0x80;
        }
        CHECK(ok);
        CHECK(alpha_ok);
        free(o);
    }
}

/* a smooth gradient: each n x n block averages back to its texel (within
 * a few steps) */
static void gradient(void) {
    const uint32_t w = 16, h = 16;
    uint8_t t[16 * 16 * 4];
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) put(t, w, x, y, (int)(x * 12), (int)(y * 12), 128, 0x80);
    for (int st = 0; st < 2; ++st) {
        const int n = 3;
        uint8_t* o = ps2_upscale(t, w, h, n, st);
        CHECK(o != NULL);
        if (!o) continue;
        int worst = 0;
        uint32_t W = w * (uint32_t)n;
        for (uint32_t y = 2; y + 2 < h; ++y)
            for (uint32_t x = 2; x + 2 < w; ++x)
                for (int c = 0; c < 3; ++c) {
                    int sum = 0;
                    for (int j = 0; j < n; ++j)
                        for (int i = 0; i < n; ++i) sum += o[(((y * (uint32_t)n + (uint32_t)j) * W) + x * (uint32_t)n + (uint32_t)i) * 4 + (uint32_t)c];
                    int d = abs(sum / (n * n) - t[(y * w + x) * 4 + (uint32_t)c]);
                    worst = d > worst ? d : worst;
                }
        CHECK(worst <= 3);
        free(o);
    }
}

int main(void) {
    sizes();
    flat();
    edge();
    no_bleed();
    gradient();
    printf("upscale: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
