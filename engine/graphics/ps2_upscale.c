/* FR : Agrandissement des textures : Lanczos-3 prémultiplié sans halo (standard), contours nets à deux tons (art numérique). */
/* See ps2_upscale.h. */
#include "graphics/ps2_upscale.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

int ps2_upscale_factor(uint32_t w, uint32_t h, int n) {
    if (!w || !h || n < PS2_UPSCALE_MIN) return 0;
    if (n > PS2_UPSCALE_MAX) n = PS2_UPSCALE_MAX;
    uint32_t side = w > h ? w : h;
    while (n >= PS2_UPSCALE_MIN && side * (uint32_t)n > PS2_UPSCALE_MAX_SIDE) --n;
    return n >= PS2_UPSCALE_MIN ? n : 0;
}

int ps2_upscale_style(const char* name) {
    if (!name) return -1;
    if (!strcmp(name, "standard")) return PS2_UPSCALE_STANDARD;
    if (!strcmp(name, "digital")) return PS2_UPSCALE_DIGITAL;
    return -1;
}

static float lanczos3(float x) {
    const float pi = 3.14159265358979f;
    x = fabsf(x);
    if (x < 1e-6f) return 1.0f;
    if (x >= 3.0f) return 0.0f;
    float px = pi * x;
    return 3.0f * sinf(px) * sinf(px / 3.0f) / (px * px);
}

/* Output o = k * n + p samples the source at k + (p + 0.5) / n - 0.5: the
 * 6 taps around it, per phase p (the same for every k) */
typedef struct Phase {
    int base;    /* first tap, relative to k */
    float w[6];
} Phase;

static void phases(int n, Phase* ph) {
    for (int p = 0; p < n; ++p) {
        float f = ((float)p + 0.5f) / (float)n - 0.5f; /* -0.5 .. 0.5 */
        int b = f < 0.0f ? -1 : 0;
        float frac = f - (float)b;
        float sum = 0.0f;
        for (int j = 0; j < 6; ++j) {
            ph[p].w[j] = lanczos3(frac - (float)(j - 2));
            sum += ph[p].w[j];
        }
        for (int j = 0; j < 6; ++j) ph[p].w[j] /= sum;
        ph[p].base = b - 2;
    }
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static float key(const float* c) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2] + 0.5f * c[3]; }

static float smoothstep(float a, float b, float x) {
    float t = (x - a) / (b - a);
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    return t * t * (3.0f - 2.0f * t);
}

uint8_t* ps2_upscale(const uint8_t* rgba, uint32_t w, uint32_t h, int n, int style) {
    if (!rgba || !w || !h || n < PS2_UPSCALE_MIN || n > PS2_UPSCALE_MAX || w > 65535u / (uint32_t)n || h > 65535u / (uint32_t)n)
        return NULL;
    const uint32_t W = w * (uint32_t)n, H = h * (uint32_t)n;
    float* src = malloc((size_t)w * h * 4 * sizeof(float));   /* premultiplied */
    float* tmp = malloc((size_t)W * h * 4 * sizeof(float));   /* after the horizontal pass */
    uint8_t* out = malloc((size_t)W * H * 4);
    Phase ph[PS2_UPSCALE_MAX];
    if (!src || !tmp || !out) {
        free(src);
        free(tmp);
        free(out);
        return NULL;
    }
    phases(n, ph);
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        float a = (float)rgba[i * 4 + 3];
        for (size_t c = 0; c < 3; ++c) src[i * 4 + c] = (float)rgba[i * 4 + c] * a / 255.0f;
        src[i * 4 + 3] = a;
    }
    /* horizontal */
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t X = 0; X < W; ++X) {
            const Phase* p = &ph[X % (uint32_t)n];
            int k = (int)(X / (uint32_t)n);
            float acc[4] = {0, 0, 0, 0};
            for (int j = 0; j < 6; ++j) {
                const float* s = src + ((size_t)y * w + (size_t)clampi(k + p->base + j, 0, (int)w - 1)) * 4;
                for (int c = 0; c < 4; ++c) acc[c] += p->w[j] * s[c];
            }
            memcpy(tmp + ((size_t)y * W + X) * 4, acc, sizeof acc);
        }
    /* vertical, then the 2 x 2 clamp (and DIGITAL's edges), un-premultiplied */
    for (uint32_t Y = 0; Y < H; ++Y) {
        const Phase* p = &ph[Y % (uint32_t)n];
        int k = (int)(Y / (uint32_t)n);
        /* source rows around this one: the texel below the sample, and the next */
        float fy = ((float)Y + 0.5f) / (float)n - 0.5f;
        int y0 = clampi((int)floorf(fy), 0, (int)h - 1), y1 = clampi((int)floorf(fy) + 1, 0, (int)h - 1);
        for (uint32_t X = 0; X < W; ++X) {
            float v[4] = {0, 0, 0, 0};
            for (int j = 0; j < 6; ++j) {
                const float* s = tmp + ((size_t)clampi(k + p->base + j, 0, (int)h - 1) * W + X) * 4;
                for (int c = 0; c < 4; ++c) v[c] += p->w[j] * s[c];
            }
            float fx = ((float)X + 0.5f) / (float)n - 0.5f;
            int x0 = clampi((int)floorf(fx), 0, (int)w - 1), x1 = clampi((int)floorf(fx) + 1, 0, (int)w - 1);
            const float* nb[4] = {src + ((size_t)y0 * w + (size_t)x0) * 4, src + ((size_t)y0 * w + (size_t)x1) * 4,
                                  src + ((size_t)y1 * w + (size_t)x0) * 4, src + ((size_t)y1 * w + (size_t)x1) * 4};
            for (int c = 0; c < 4; ++c) {
                float lo = nb[0][c], hi = nb[0][c];
                for (int q = 1; q < 4; ++q) {
                    lo = nb[q][c] < lo ? nb[q][c] : lo;
                    hi = nb[q][c] > hi ? nb[q][c] : hi;
                }
                v[c] = v[c] < lo ? lo : v[c] > hi ? hi : v[c];
            }
            if (style == PS2_UPSCALE_DIGITAL) {
                int ql = 0, qh = 0;
                float kq[4];
                for (int q = 0; q < 4; ++q) {
                    kq[q] = key(nb[q]);
                    if (kq[q] < kq[ql]) ql = q;
                    if (kq[q] > kq[qh]) qh = q;
                }
                float con = kq[qh] - kq[ql];
                /* two tones: every texel near one of the two ends */
                float tol = con * 0.2f > 12.0f ? con * 0.2f : 12.0f;
                int two = 1;
                for (int q = 0; q < 4; ++q) two &= fabsf(kq[q] - kq[ql]) < tol || fabsf(kq[q] - kq[qh]) < tol;
                float strength = (con - 20.0f) / 40.0f;
                if (two && strength > 0.0f) {
                    if (strength > 1.0f) strength = 1.0f;
                    float t = (key(v) - kq[ql]) / con;
                    float half = 0.75f / (float)n;
                    float s = smoothstep(0.5f - half, 0.5f + half, t);
                    for (int c = 0; c < 4; ++c) {
                        float target = nb[ql][c] + (nb[qh][c] - nb[ql][c]) * s;
                        v[c] += (target - v[c]) * strength;
                    }
                }
            }
            uint8_t* o = out + ((size_t)Y * W + X) * 4;
            float a = v[3];
            for (int c = 0; c < 3; ++c) {
                float col = a > 0.5f ? v[c] * 255.0f / a : 0.0f;
                o[c] = (uint8_t)(col < 0.0f ? 0 : col > 255.0f ? 255 : (int)(col + 0.5f));
            }
            o[3] = (uint8_t)(a < 0.0f ? 0 : a > 255.0f ? 255 : (int)(a + 0.5f));
        }
    }
    free(src);
    free(tmp);
    return out;
}
