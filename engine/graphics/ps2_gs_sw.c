/* FR : Rendu CPU des primitives GS (aucun GPU nécessaire), même calcul que le shader. */
/* CPU renderer of GS primitives (DEC-056). See ps2_gs_sw.h.
 * The per-pixel part is a line-by-line C transcription of
 * engine/graphics/shaders/gs_draw.frag; keep both in step (same tests). */
#include "graphics/ps2_gs_sw.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { kDim = 2048 }; /* GS coordinate space */

enum {
    F_GOURAUD = 1u, F_ZINTERP = 2u, F_ABE = 4u, F_PABE = 8u, F_FBA = 16u, F_COLCLAMP = 32u,
    F_FB24 = 64u, F_Z24 = 128u, F_ZMSK = 256u, F_TEX = 512u, F_FST = 1024u, F_SPRITE_UV = 2048u,
    F_FOG = 4096u, F_FOG_INTERP = 8192u /* DEC-098 */
};

struct Ps2Sw {
    Ps2Gs* gs;
    Ps2RenderStats stats;
    uint32_t* snap; /* copy of the texture pages of a primitive that draws onto them (4 MiB, on first need) */
};

/* Decoded state of one primitive (the shader's Prim, unpacked). */
typedef struct Prim {
    const uint32_t* tex_vram;   /* local memory the texture is read from (gs->vram, or a copy) */
    uint32_t flags, rgba, z, fbmsk, test, alpha, fix;
    int sx0, sx1, sy0, sy1;     /* scissor, inclusive */
    uint32_t fbp, fbw, zbp;     /* frame and Z bases in 64-word blocks, width in 64-pixel units */
    uint32_t psm, tbp, tbw, tw, th, tcc, tfx, cpsm, csa, mmag, mmin, lcm, l;
    int k;                      /* TEX1.K, signed 7.4 */
    uint32_t wms, wmt, minu, maxu, minv, maxv;
    uint32_t texa;              /* TA0 0..7 | AEM 15 | TA1 16..23 */
    int spx0, spx1, spu0, spu1, spy0, spy1, spv0, spv1;
    uint32_t fog;               /* DEC-098: FOGCOL 0..23 | F of the last vertex 24..31 */
} Prim;

/* Interpolated inputs of one sample (the shader's v_col, v_z, v_stq). */
typedef struct Frag {
    double col[4], z, s, t, q;
    double f; /* fog coefficient (DEC-098) */
} Frag;

static uint32_t field(uint64_t v, unsigned lo, unsigned n) { return (uint32_t)((v >> lo) & ((1ull << n) - 1)); }

/* ---- frame and Z buffer words (PSMCT32 / PSMZ32 layouts, whole words) ---- */
static uint16_t page32[32][64], pagez32[32][64];
static int pages_ready;

static void init_pages(void) {
    if (pages_ready) return;
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 0; x < 64; ++x) {
            page32[y][x] = (uint16_t)ps2_gs_word(PS2_PSMCT32, 0, 1, x, y);
            pagez32[y][x] = (uint16_t)ps2_gs_word(PS2_PSMZ32, 0, 1, x, y);
        }
    pages_ready = 1;
}

/* Same word as ps2_gs_word(psm, bp, bw, x, y), from the page tables. */
static uint32_t buf_word(uint16_t (*page)[64], uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) {
    x &= 2047u;
    y &= 2047u;
    uint32_t row = (bp + (y >> 5) * bw * 32u) * 64u;
    return (row + (x >> 6) * 2048u + page[y & 31u][x & 63u]) & (PS2_GS_VRAM_WORDS - 1u);
}

/* ---- textures -------------------------------------------------------------- */
static uint32_t clut_half(const Ps2Gs* gs, uint32_t i) { return gs->clut[i & 511u]; }

static void expand16(uint32_t v, uint32_t texa, uint32_t out[4]) {
    uint32_t a = (v & 0x8000u) ? (texa >> 16) & 255u : (((texa >> 15) & 1u) && (v & 0x7fffu) == 0u ? 0u : texa & 255u);
    out[0] = (v & 31u) << 3;
    out[1] = ((v >> 5) & 31u) << 3;
    out[2] = ((v >> 10) & 31u) << 3;
    out[3] = a;
}

static void texel(const Ps2Gs* gs, const Prim* p, int u, int v, uint32_t out[4]) {
    uint32_t psm = p->psm;
    uint32_t raw = ps2_gs_read_pixel(p->tex_vram, psm, p->tbp, p->tbw, (uint32_t)u, (uint32_t)v);
    if (psm == 0x13u || psm == 0x14u || psm == 0x1bu || psm == 0x24u || psm == 0x2cu) {
        if (p->cpsm == 0u) {
            uint32_t e = (p->csa * 16u + raw) & 255u;
            raw = clut_half(gs, e) | clut_half(gs, 256u + e) << 16;
            psm = 0u;
        } else {
            raw = clut_half(gs, (p->csa * 16u + raw) & 511u);
            psm = 2u;
        }
    }
    if (psm == 0x00u || psm == 0x30u) {
        out[0] = raw & 255u; out[1] = (raw >> 8) & 255u; out[2] = (raw >> 16) & 255u; out[3] = raw >> 24;
        return;
    }
    if (psm == 0x01u || psm == 0x31u) { /* 24-bit: alpha TA0, or 0 when AEM = 1 and RGB = 0 */
        out[0] = raw & 255u; out[1] = (raw >> 8) & 255u; out[2] = (raw >> 16) & 255u;
        out[3] = (((p->texa >> 15) & 1u) && raw == 0u) ? 0u : p->texa & 255u;
        return;
    }
    expand16(raw, p->texa, out);
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* CLAMP register wrap modes on an integer texel coordinate. */
static int wrap(int c, uint32_t mode, uint32_t size_log2, uint32_t mn, uint32_t mx) {
    int size = 1 << size_log2;
    if (mode == 0u) return c & (size - 1);
    if (mode == 1u) return clampi(c, 0, size - 1);
    if (mode == 2u) return clampi(c, (int)mn, (int)mx);
    return (int)(((uint32_t)c & mn) | mx);
}

static int floordiv(int a, int b) { int q = a / b; return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q; }

static void sample_texture(const Ps2Gs* gs, const Prim* p, const Frag* f, int x, int y, uint32_t out[4]) {
    int u16, v16;
    if (p->flags & F_SPRITE_UV) {
        u16 = p->spx1 == p->spx0 ? p->spu0 : p->spu0 + floordiv((x * 16 - p->spx0) * (p->spu1 - p->spu0), p->spx1 - p->spx0);
        v16 = p->spy1 == p->spy0 ? p->spv0 : p->spv0 + floordiv((y * 16 - p->spy0) * (p->spv1 - p->spv0), p->spy1 - p->spy0);
    } else if (p->flags & F_FST) {
        u16 = (int)floor(f->s * 16.0);
        v16 = (int)floor(f->t * 16.0);
    } else {
        u16 = (int)floor(f->s / f->q * (double)(1 << p->tw) * 16.0);
        v16 = (int)floor(f->t / f->q * (double)(1 << p->th) * 16.0);
    }
    double lod = (double)p->k / 16.0;
    if (p->lcm == 0u && !(p->flags & F_FST)) lod += log2(1.0 / fabs(f->q)) * (double)(1u << p->l);
    int linear = lod <= 0.0 ? p->mmag != 0u : (p->mmin == 1u || p->mmin == 4u || p->mmin == 5u);
    if (!linear) {
        texel(gs, p, wrap(u16 >> 4, p->wms, p->tw, p->minu, p->maxu), wrap(v16 >> 4, p->wmt, p->th, p->minv, p->maxv), out);
        return;
    }
    int ub = u16 - 8, vb = v16 - 8;
    int fu = ub & 15, fv = vb & 15;
    int ua = wrap(ub >> 4, p->wms, p->tw, p->minu, p->maxu), uc = wrap((ub >> 4) + 1, p->wms, p->tw, p->minu, p->maxu);
    int va = wrap(vb >> 4, p->wmt, p->th, p->minv, p->maxv), vc = wrap((vb >> 4) + 1, p->wmt, p->th, p->minv, p->maxv);
    uint32_t c00[4], c10[4], c01[4], c11[4];
    texel(gs, p, ua, va, c00);
    texel(gs, p, uc, va, c10);
    texel(gs, p, ua, vc, c01);
    texel(gs, p, uc, vc, c11);
    for (int i = 0; i < 4; ++i) {
        int r = (int)c00[i] * ((16 - fu) * (16 - fv)) + (int)c10[i] * (fu * (16 - fv)) + (int)c01[i] * ((16 - fu) * fv) +
                (int)c11[i] * (fu * fv);
        out[i] = (uint32_t)(r >> 8);
    }
}

static uint32_t min255(uint32_t v) { return v > 255u ? 255u : v; }

static void texture_function(const Prim* p, uint32_t c[4], const uint32_t t[4]) {
    uint32_t cf[4] = {c[0], c[1], c[2], c[3]};
    if (p->tfx == 1u) { /* DECAL */
        c[0] = t[0]; c[1] = t[1]; c[2] = t[2];
        c[3] = p->tcc ? t[3] : cf[3];
        return;
    }
    for (int i = 0; i < 3; ++i) c[i] = min255((t[i] * cf[i]) >> 7);
    if (p->tfx == 0u) { /* MODULATE */
        c[3] = p->tcc ? min255((t[3] * cf[3]) >> 7) : cf[3];
        return;
    }
    for (int i = 0; i < 3; ++i) c[i] = min255(c[i] + cf[3]); /* HIGHLIGHT, HIGHLIGHT2 */
    c[3] = p->tcc ? (p->tfx == 2u ? min255(t[3] + cf[3]) : t[3]) : cf[3];
}

/* ---- per-pixel pipeline (gs_draw.frag, draw()) ------------------------------ */
static void draw_pixel(Ps2Gs* gs, const Prim* p, const Frag* f, int x, int y) {
    uint32_t* vram = gs->vram;
    uint32_t c[4];
    if (p->flags & F_GOURAUD) {
        for (int i = 0; i < 4; ++i) {
            double v = floor(f->col[i] + 0.5);
            c[i] = (uint32_t)(v < 0.0 ? 0.0 : v > 255.0 ? 255.0 : v);
        }
    } else {
        c[0] = p->rgba & 255u; c[1] = (p->rgba >> 8) & 255u; c[2] = (p->rgba >> 16) & 255u; c[3] = p->rgba >> 24;
    }
    if (p->flags & F_TEX) {
        uint32_t t[4];
        sample_texture(gs, p, f, x, y, t);
        texture_function(p, c, t);
    }
    if (p->flags & F_FOG) { /* DEC-098: C = (F * C + (255 - F) * FOGCOL) >> 8, alpha unchanged */
        uint32_t fo = p->fog >> 24;
        if (p->flags & F_FOG_INTERP) {
            double v = floor(f->f + 0.5);
            fo = (uint32_t)(v < 0.0 ? 0.0 : v > 255.0 ? 255.0 : v);
        }
        for (int i = 0; i < 3; ++i) c[i] = (fo * c[i] + (255u - fo) * (p->fog >> (8 * i) & 255u)) >> 8;
    }
    uint32_t z = p->z;
    if (p->flags & F_ZINTERP) {
        double zv = f->z < 0.0 ? 0.0 : f->z > 4294967040.0 ? 4294967040.0 : f->z;
        z = (uint32_t)zv;
    }
    if (p->flags & F_Z24) z &= 0xffffffu;

    uint32_t fw = buf_word(page32, p->fbp, p->fbw, (uint32_t)x, (uint32_t)y);
    uint32_t d = vram[fw];
    uint32_t t = p->test;
    int apass = 1;
    if (t & 1u) {
        uint32_t aref = (t >> 4) & 255u, a = c[3];
        switch ((t >> 1) & 7u) {
        case 0: apass = 0; break;
        case 1: apass = 1; break;
        case 2: apass = a < aref; break;
        case 3: apass = a <= aref; break;
        case 4: apass = a == aref; break;
        case 5: apass = a >= aref; break;
        case 6: apass = a > aref; break;
        default: apass = a != aref; break;
        }
    }
    uint32_t afail = (t >> 12) & 3u;
    if (!apass && afail == 0u) return; /* KEEP */
    if ((t & (1u << 14)) && ((d >> 31) & 1u) != ((t >> 15) & 1u)) return; /* DATE / DATM */
    int zte = (t & (1u << 16)) != 0;
    uint32_t zw = 0, zd = 0;
    if (zte) {
        zw = buf_word(pagez32, p->zbp, p->fbw, (uint32_t)x, (uint32_t)y); /* Z width = FBW (to confirm) */
        zd = vram[zw];
        uint32_t zcmp = (p->flags & F_Z24) ? (zd & 0xffffffu) : zd;
        switch ((t >> 17) & 3u) {
        case 0: return;
        case 1: break;
        case 2: if (z < zcmp) return; break;
        default: if (z <= zcmp) return; break;
        }
    }
    int write_fb = apass || afail == 1u || afail == 3u;
    int write_z = zte && !(p->flags & F_ZMSK) && (apass || afail == 2u);

    if (write_fb) {
        int cs[3] = {(int)c[0], (int)c[1], (int)c[2]};
        int cd[3] = {(int)(d & 255u), (int)((d >> 8) & 255u), (int)((d >> 16) & 255u)};
        uint32_t ad = (p->flags & F_FB24) ? 0x80u : (d >> 24);
        int cv[3] = {cs[0], cs[1], cs[2]};
        int blend = (p->flags & F_ABE) && !((p->flags & F_PABE) && c[3] < 0x80u);
        if (blend) {
            uint32_t s = p->alpha;
            uint32_t sa = s & 3u, sb = (s >> 2) & 3u, sc = (s >> 4) & 3u, sd = (s >> 6) & 3u;
            int C = sc == 0u ? (int)c[3] : (sc == 1u ? (int)ad : (int)p->fix);
            for (int i = 0; i < 3; ++i) {
                int A = sa == 0u ? cs[i] : (sa == 1u ? cd[i] : 0);
                int B = sb == 0u ? cs[i] : (sb == 1u ? cd[i] : 0);
                int D = sd == 0u ? cs[i] : (sd == 1u ? cd[i] : 0);
                int prod = (A - B) * C;
                /* arithmetic shift of the signed product, written as a floor division */
                cv[i] = (prod >= 0 ? prod / 128 : -((-prod + 127) / 128)) + D;
            }
        }
        for (int i = 0; i < 3; ++i) cv[i] = (p->flags & F_COLCLAMP) ? clampi(cv[i], 0, 255) : (cv[i] & 255);
        uint32_t a = c[3] | ((p->flags & F_FBA) ? 0x80u : 0u);
        uint32_t n = (uint32_t)cv[0] | (uint32_t)cv[1] << 8 | (uint32_t)cv[2] << 16 | a << 24;
        uint32_t mask = p->fbmsk;
        if (afail == 3u && !apass) mask |= 0xff000000u; /* RGB_ONLY */
        if (p->flags & F_FB24) mask |= 0xff000000u;     /* CT24 keeps bits 24..31 */
        vram[fw] = (d & mask) | (n & ~mask);
    }
    if (write_z) vram[zw] = (p->flags & F_Z24) ? ((zd & 0xff000000u) | z) : z;
}

/* ---- texture read from the primitive's own target ----------------------------
 * The Vulkan renderer's shader reads textures from a copy of local memory
 * taken before the primitive is drawn. A primitive whose texture lies in
 * its own frame or Z buffer reads the same here: its texture pages are
 * copied first (same block ranges as ps2_gpu.cpp). How the GS itself behaves
 * when a primitive reads what it writes (texture cache) is to confirm. */
typedef struct BlockRange { uint32_t lo, hi; } BlockRange;
enum { kBlocks = PS2_GS_VRAM_WORDS / 64u, kPages = kBlocks / 32u };

static int ranges_overlap(BlockRange a, BlockRange b) {
    if (a.hi - a.lo >= kBlocks || b.hi - b.lo >= kBlocks) return a.hi > a.lo && b.hi > b.lo;
    uint32_t al = a.lo % kBlocks, ah = al + (a.hi - a.lo), bl = b.lo % kBlocks, bh = bl + (b.hi - b.lo);
    return (al < bh && bl < ah) || (al + kBlocks < bh && bl < ah + kBlocks) || (al < bh + kBlocks && bl + kBlocks < ah);
}

static uint32_t umax3(uint32_t a, uint32_t b, uint32_t c) { uint32_t m = a > b ? a : b; return m > c ? m : c; }

static uint32_t texel_max(uint32_t mode, uint32_t size_log2, uint32_t mn, uint32_t mx) {
    uint32_t m = (1u << size_log2) - 1u;
    if (mode == 2) return umax3(m, mn, mx);
    if (mode == 3) return m > (mn | mx) ? m : (mn | mx);
    return m;
}

static BlockRange texture_blocks(uint32_t psm, uint32_t tbp, uint32_t tbw, uint32_t umax, uint32_t vmax) {
    int t8 = psm == PS2_PSMT8, t4 = psm == PS2_PSMT4, l16 = ps2_gs_psm_bits(psm) == 16;
    uint32_t pw = t8 || t4 ? 128u : 64u, ph = t4 ? 128u : (t8 || l16) ? 64u : 32u;
    uint32_t w = t8 || t4 ? tbw >> 1 : tbw, need = umax / pw + 1u;
    uint32_t per_row = w > need ? w : need, rows = vmax / ph + 1u;
    BlockRange r = {tbp, tbp + per_row * rows * 32u};
    return r;
}

static BlockRange target_blocks(uint32_t bp, uint32_t bw, int y0, int y1) {
    BlockRange r = {bp + (uint32_t)y0 / 32u * bw * 32u, bp + ((uint32_t)y1 / 32u + 1u) * bw * 32u};
    return r;
}

/* Copies the texture's pages into sw->snap (same addresses); 0 if out of memory. */
static int snapshot(Ps2Sw* sw, BlockRange t) {
    if (!sw->snap) {
        sw->snap = (uint32_t*)malloc(PS2_GS_VRAM_BYTES);
        if (!sw->snap) return 0;
    }
    uint32_t first = t.lo / 32u, last = (t.hi - 1u) / 32u;
    if (last - first >= kPages - 1u) { first = 0; last = kPages - 1u; }
    for (uint32_t pg = first; pg <= last; ++pg) {
        uint32_t q = pg % kPages;
        memcpy(sw->snap + q * 2048u, sw->gs->vram + q * 2048u, 8192u);
    }
    return 1;
}

/* ---- rasterisation ---------------------------------------------------------- */
/* ceil(a / 16) for a 12.4 value of either sign */
static int ceil16(int a) { return a >= 0 ? (a + 15) / 16 : -((-a) / 16); }

typedef struct Box { int x0, y0, x1, y1; } Box; /* inclusive */

static void draw_sprite(Ps2Gs* gs, const Prim* p, const Ps2GsPrim* g, const int* X, const int* Y, Box b, int fst) {
    Frag f;
    memset(&f, 0, sizeof f);
    /* corner texture coordinates: S/U from the vertex of that x, T/V from the
     * vertex of that y, Q of the last vertex (as the Vulkan renderer) */
    double s0, s1, t0, t1;
    if (fst) {
        s0 = (double)(g->v[0].uv & 0x3fffu) / 16.0; s1 = (double)(g->v[1].uv & 0x3fffu) / 16.0;
        t0 = (double)(g->v[0].uv >> 16 & 0x3fffu) / 16.0; t1 = (double)(g->v[1].uv >> 16 & 0x3fffu) / 16.0;
        f.q = 1.0;
    } else {
        float fs0, fs1, ft0, ft1, fq;
        memcpy(&fs0, &g->v[0].s, 4); memcpy(&fs1, &g->v[1].s, 4);
        memcpy(&ft0, &g->v[0].t, 4); memcpy(&ft1, &g->v[1].t, 4);
        memcpy(&fq, &g->v[1].q, 4);
        s0 = fs0; s1 = fs1; t0 = ft0; t1 = ft1; f.q = fq;
    }
    for (int y = b.y0; y <= b.y1; ++y) {
        f.t = t0 + (t1 - t0) * (double)(y * 16 - Y[0]) / (double)(Y[1] - Y[0]);
        for (int x = b.x0; x <= b.x1; ++x) {
            f.s = s0 + (s1 - s0) * (double)(x * 16 - X[0]) / (double)(X[1] - X[0]);
            draw_pixel(gs, p, &f, x, y);
        }
    }
}

static void draw_triangle(Ps2Gs* gs, const Prim* p, const Ps2GsPrim* g, const int* X, const int* Y, Box b, int fst) {
    int64_t vx[3] = {X[0], X[1], X[2]}, vy[3] = {Y[0], Y[1], Y[2]};
    int64_t area = (vx[1] - vx[0]) * (vy[2] - vy[0]) - (vy[1] - vy[0]) * (vx[2] - vx[0]);
    if (area == 0) return;
    /* per-vertex attributes */
    double col[3][4], zz[3], s[3], t[3], q[3], fg[3];
    for (int i = 0; i < 3; ++i) {
        const Ps2GsVertex* v = &g->v[i];
        for (int k = 0; k < 4; ++k) col[i][k] = (double)(v->rgbaq_lo >> (8 * k) & 255u);
        zz[i] = (double)v->z;
        fg[i] = (double)(v->f & 255u);
        if (fst) {
            s[i] = (double)(v->uv & 0x3fffu) / 16.0;
            t[i] = (double)(v->uv >> 16 & 0x3fffu) / 16.0;
            q[i] = 1.0;
        } else {
            float fs, ft, fq;
            memcpy(&fs, &v->s, 4); memcpy(&ft, &v->t, 4); memcpy(&fq, &v->q, 4);
            s[i] = fs; t[i] = ft; q[i] = fq;
        }
    }
    /* edge e goes from vertex e to e + 1; its function, divided by the area,
     * is the weight of the opposite vertex (e + 2) */
    int64_t edx[3], edy[3];
    int tie_ok[3];
    for (int e = 0; e < 3; ++e) {
        int a = e, c = (e + 1) % 3;
        edx[e] = vx[c] - vx[a];
        edy[e] = vy[c] - vy[a];
        int64_t dx = area < 0 ? -edx[e] : edx[e], dy = area < 0 ? -edy[e] : edy[e];
        tie_ok[e] = dy < 0 || (dy == 0 && dx > 0); /* sample on the edge: left or top edges only */
    }
    double inv = 1.0 / (double)area;
    Frag f;
    for (int y = b.y0; y <= b.y1; ++y) {
        int64_t py = (int64_t)y * 16;
        for (int x = b.x0; x <= b.x1; ++x) {
            int64_t px = (int64_t)x * 16, ev[3];
            int in = 1;
            for (int e = 0; e < 3 && in; ++e) {
                ev[e] = edx[e] * (py - vy[e]) - edy[e] * (px - vx[e]);
                int64_t sv = area < 0 ? -ev[e] : ev[e];
                if (sv < 0 || (sv == 0 && !tie_ok[e])) in = 0;
            }
            if (!in) continue;
            double w[3] = {(double)ev[1] * inv, (double)ev[2] * inv, (double)ev[0] * inv}; /* weights of v0, v1, v2 */
            for (int k = 0; k < 4; ++k) f.col[k] = w[0] * col[0][k] + w[1] * col[1][k] + w[2] * col[2][k];
            f.z = w[0] * zz[0] + w[1] * zz[1] + w[2] * zz[2];
            f.s = w[0] * s[0] + w[1] * s[1] + w[2] * s[2];
            f.t = w[0] * t[0] + w[1] * t[1] + w[2] * t[2];
            f.q = w[0] * q[0] + w[1] * q[1] + w[2] * q[2];
            f.f = w[0] * fg[0] + w[1] * fg[1] + w[2] * fg[2];
            draw_pixel(gs, p, &f, x, y);
        }
    }
}

static void on_prim(void* user, const Ps2GsPrim* g) {
    Ps2Sw* sw = (Ps2Sw*)user;
    Ps2RenderStats* st = &sw->stats;
    uint32_t attr = g->attr;
    if (g->type == 0) { ++st->unsupported[PS2_RU_POINT]; return; }
    if (g->type == 1) { /* DEC-089: a line is drawn as two triangles (FR : ligne = deux triangles) */
        Ps2GsPrim tri[2];
        if (ps2_gs_line_triangles(g, tri)) {
            ++st->lines;
            on_prim(user, &tri[0]);
            on_prim(user, &tri[1]);
        }
        return;
    }
    int tme = (attr >> 4) & 1u, fst = (attr >> 8) & 1u;
    uint32_t tpsm = field(g->tex0, 20, 6), tw = field(g->tex0, 26, 4), th = field(g->tex0, 30, 4);
    if (tme && (!ps2_gs_psm_valid(tpsm) || tw > 10 || th > 10)) { ++st->unsupported[PS2_RU_TEXTURE]; return; }
    if (tme && field(g->tex1, 2, 3) > 0 && field(g->tex1, 6, 3) >= 2) ++st->unsupported[PS2_RU_MIPMAP];
    if (attr & (1u << 7)) ++st->unsupported[PS2_RU_AA1];
    if (g->dthe & 1) ++st->unsupported[PS2_RU_DITHER];
    uint32_t fbp = field(g->frame, 0, 9), fbw = field(g->frame, 16, 6), fpsm = field(g->frame, 24, 6);
    if ((fpsm != PS2_PSMCT32 && fpsm != PS2_PSMCT24) || fbw == 0) { ++st->unsupported[PS2_RU_FRAME]; return; }
    int zte = (g->test >> 16) & 1;
    uint32_t zbp = field(g->zbuf, 0, 9), zpsm = field(g->zbuf, 24, 4);
    if (zte && zpsm > 1) { ++st->unsupported[PS2_RU_ZBUF]; return; }

    int ofx = (int)field(g->xyoffset, 0, 16), ofy = (int)field(g->xyoffset, 32, 16);
    int X[3] = {0, 0, 0}, Y[3] = {0, 0, 0};
    for (uint32_t i = 0; i < g->nverts && i < 3; ++i) {
        X[i] = (int)g->v[i].x - ofx;
        Y[i] = (int)g->v[i].y - ofy;
    }
    int n = g->type == 6 ? 2 : 3;
    int minx = X[0], maxx = X[0], miny = Y[0], maxy = Y[0];
    for (int i = 1; i < n; ++i) {
        if (X[i] < minx) minx = X[i];
        if (X[i] > maxx) maxx = X[i];
        if (Y[i] < miny) miny = Y[i];
        if (Y[i] > maxy) maxy = Y[i];
    }
    int sx0 = (int)field(g->scissor, 0, 11), sx1 = (int)field(g->scissor, 16, 11);
    int sy0 = (int)field(g->scissor, 32, 11), sy1 = (int)field(g->scissor, 48, 11);
    /* samples p with ceil(min) <= p <= ceil(max) - 1 (top-left rule) */
    Box b = {ceil16(minx), ceil16(miny), ceil16(maxx) - 1, ceil16(maxy) - 1};
    if (b.x0 < sx0) b.x0 = sx0;
    if (b.x0 < 0) b.x0 = 0;
    if (b.y0 < sy0) b.y0 = sy0;
    if (b.y0 < 0) b.y0 = 0;
    if (b.x1 > sx1) b.x1 = sx1;
    if (b.x1 > kDim - 1) b.x1 = kDim - 1;
    if (b.y1 > sy1) b.y1 = sy1;
    if (b.y1 > kDim - 1) b.y1 = kDim - 1;
    if (b.x1 < b.x0 || b.y1 < b.y0) return;

    Prim p;
    memset(&p, 0, sizeof p);
    const Ps2GsVertex* last = &g->v[n - 1];
    int gouraud = g->type == 3 && (attr & (1u << 3));
    int zinterp = g->type == 3 && !(g->v[0].z == g->v[1].z && g->v[1].z == g->v[2].z);
    p.flags = (gouraud ? F_GOURAUD : 0u) | (zinterp ? F_ZINTERP : 0u) | ((attr & (1u << 6)) ? F_ABE : 0u) |
              ((g->pabe & 1) ? F_PABE : 0u) | ((g->fba & 1) ? F_FBA : 0u) | ((g->colclamp & 1) ? F_COLCLAMP : 0u) |
              (fpsm == PS2_PSMCT24 ? F_FB24 : 0u) | (zpsm == 1 ? F_Z24 : 0u) | (field(g->zbuf, 32, 1) ? F_ZMSK : 0u);
    p.rgba = last->rgbaq_lo;
    p.z = last->z;
    if (attr & (1u << 5)) { /* DEC-098: as the GPU renderer */
        p.flags |= F_FOG | (g->type == 3 ? F_FOG_INTERP : 0u);
        p.fog = (uint32_t)(g->fogcol & 0xffffffu) | (last->f & 255u) << 24;
    }
    p.fbmsk = field(g->frame, 32, 32);
    p.test = (uint32_t)g->test;
    p.alpha = (uint32_t)g->alpha;
    p.fix = field(g->alpha, 32, 8);
    p.sx0 = sx0; p.sx1 = sx1; p.sy0 = sy0; p.sy1 = sy1;
    p.fbp = fbp * 32u;
    p.fbw = fbw;
    p.zbp = zbp * 32u;
    if (tme) {
        p.flags |= F_TEX | (fst ? F_FST : 0u) | (fst && g->type == 6 ? F_SPRITE_UV : 0u);
        p.psm = tpsm;
        p.tbp = field(g->tex0, 0, 14);
        p.tbw = field(g->tex0, 14, 6);
        p.tw = tw;
        p.th = th;
        p.tcc = field(g->tex0, 34, 1);
        p.tfx = field(g->tex0, 35, 2);
        p.cpsm = field(g->tex0, 51, 4) & 15u;
        p.csa = field(g->tex0, 56, 5);
        p.mmag = field(g->tex1, 5, 1);
        p.mmin = field(g->tex1, 6, 3);
        p.lcm = field(g->tex1, 0, 1);
        p.l = field(g->tex1, 19, 2);
        p.k = (int32_t)(field(g->tex1, 32, 12) << 20) >> 20;
        p.wms = field(g->clamp, 0, 2);
        p.wmt = field(g->clamp, 2, 2);
        p.minu = field(g->clamp, 4, 10);
        p.maxu = field(g->clamp, 14, 10);
        p.minv = field(g->clamp, 24, 10);
        p.maxv = field(g->clamp, 34, 10);
        p.texa = field(g->texa, 0, 8) | field(g->texa, 15, 1) << 15 | field(g->texa, 32, 8) << 16;
        if (g->type == 6) {
            p.spx0 = X[0]; p.spx1 = X[1]; p.spy0 = Y[0]; p.spy1 = Y[1];
            p.spu0 = (int)(g->v[0].uv & 0x3fffu);
            p.spu1 = (int)(g->v[1].uv & 0x3fffu);
            p.spv0 = (int)(g->v[0].uv >> 16 & 0x3fffu);
            p.spv1 = (int)(g->v[1].uv >> 16 & 0x3fffu);
        }
    }
    p.tex_vram = sw->gs->vram;
    if (tme) {
        BlockRange t = texture_blocks(tpsm, p.tbp, p.tbw, texel_max(p.wms, tw, p.minu, p.maxu), texel_max(p.wmt, th, p.minv, p.maxv));
        if ((ranges_overlap(t, target_blocks(p.fbp, fbw, b.y0, b.y1)) || (zte && ranges_overlap(t, target_blocks(p.zbp, fbw, b.y0, b.y1)))) &&
            snapshot(sw, t))
            p.tex_vram = sw->snap;
    }
    ++st->prims_drawn;
    if (g->type == 6) draw_sprite(sw->gs, &p, g, X, Y, b, fst);
    else draw_triangle(sw->gs, &p, g, X, Y, b, fst);
}

static void on_flush(void* user) { (void)user; }
static int on_writes(void* user, uint32_t lo, uint32_t hi) { (void)user; (void)lo; (void)hi; return 0; } /* nothing pending */

Ps2Sw* ps2_sw_create(void) {
    init_pages();
    return (Ps2Sw*)calloc(1, sizeof(Ps2Sw));
}

void ps2_sw_destroy(Ps2Sw* sw) {
    if (!sw) return;
    free(sw->snap);
    free(sw);
}

void ps2_sw_attach(Ps2Sw* sw, Ps2Gs* gs) {
    sw->gs = gs;
    gs->prim = on_prim;
    gs->flush = on_flush;
    gs->writes = on_writes;
    gs->user = sw;
}

void ps2_sw_flush(Ps2Sw* sw) { (void)sw; }

Ps2RenderStats ps2_sw_stats(const Ps2Sw* sw) { return sw->stats; }
