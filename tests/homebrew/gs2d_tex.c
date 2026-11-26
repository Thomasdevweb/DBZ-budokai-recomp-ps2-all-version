/* Phase 5.3 homebrew (written for this project): textured sprites. Four
 * textures (PSMCT32, PSMT8 with a PSMCT32 CLUT, PSMT4 with a PSMCT16 CLUT,
 * PSMCT16) are computed by the program, uploaded to GS local memory with
 * IMAGE transfers in one DMA packet, and drawn as sprites in UV mode with
 * the texture functions, the four wrap modes, TEXA and alpha blending.
 *
 * Built with -DHOST, the same scene is computed directly from the texture
 * definitions (no GS memory layout involved: texel (u, v) is the value the
 * program defines for (u, v)), with the GS rules for sprites in UV mode:
 * pixel X samples U0 + floor((16 X - X0) (U1 - U0) / (X1 - X0)) in 1/16
 * texel (same for V), nearest texel, CLAMP wrap, TEXA expansion of 16-bit
 * colours, TFX/TCC, then blending as in gs2d_draw. The recompiled program's
 * displayed picture must be identical byte for byte. The CLUT of the PSMT8
 * texture is stored with bits 3 and 4 of the index exchanged (CSM1), as
 * console code does: this checks the CLUT arrangement end to end. */
typedef unsigned int u32;
typedef int s32;

#define W 256
#define H 224
#define OFS (2048 << 4)

/* ---- textures ------------------------------------------------------------- */
static u32 tex_a(u32 x, u32 y) { /* PSMCT32, 32x32 */
    return ((x * 8) & 255) | ((y * 8) & 255) << 8 | (((x ^ y) & 8) ? 200u : 40u) << 16 | (0x40u + x * 2) << 24;
}
static u32 idx_b(u32 x, u32 y) { return (x * 17 + y * 5) & 255; }  /* PSMT8, 16x16 */
static u32 clut_b(u32 i) { return i | (255 - i) << 8 | ((i * 3) & 255) << 16 | 0x80u << 24; }
static u32 idx_c(u32 x, u32 y) { return ((x >> 2) + (y >> 1)) & 15; } /* PSMT4, 32x16 */
static u32 clut_c(u32 i) { /* PSMCT16; entry 0 is black with alpha bit 0 (AEM -> alpha 0) */
    if (i == 0) return 0;
    return (i * 2) | (31 - i * 2) << 5 | ((i & 1) ? 31u : 0u) << 10 | ((i & 4) ? 0x8000u : 0u);
}
static u32 tex_d(u32 x, u32 y) { /* PSMCT16, 16x16 */
    if (x == 0 && y == 0) return 0;
    return (x * 2) | (y * 2) << 5 | 16u << 10 | (((x + y) & 1) ? 0x8000u : 0u);
}

/* texture descriptors: base block, width (64-pixel units), PSM, log2 size */
enum { TA, TB, TC, TD };
static const struct { u32 tbp, tbw, psm, tw, th, cbp, cpsm; } tex[4] = {
    {1024, 1, 0x00, 5, 5, 0, 0},       /* A: PSMCT32 32x32 */
    {1056, 2, 0x13, 4, 4, 1152, 0x00}, /* B: PSMT8 16x16, CLUT PSMCT32 */
    {1088, 2, 0x14, 5, 4, 1184, 0x02}, /* C: PSMT4 32x16, CLUT PSMCT16 */
    {1120, 1, 0x02, 4, 4, 0, 0},       /* D: PSMCT16 16x16 */
};
#define TA0 0x40u
#define TA1 0x80u /* TEXA: AEM = 1 */

/* ---- scene ------------------------------------------------------------------- */
#define MIX (0u | 1u << 2 | 0u << 4 | 1u << 6 | 0x100u) /* Cs*As + Cd*(1-As) */
#define ADD (0u | 2u << 2 | 2u << 4 | 1u << 6 | 0x100u) /* Cs*FIX + Cd */
struct Item {
    s32 tex;                 /* -1: untextured */
    u32 x0, y0, x1, y1;      /* pixels */
    u32 u0, v0, u1, v1;      /* 1/16 texel */
    u32 tfx, tcc, rgba;
    u32 wms, wmt, minu, maxu, minv, maxv;
    u32 blend, fix;
};
static const struct Item scene[] = {
    {-1, 0, 0, W, H, 0, 0, 0, 0, 0, 0, 0x80302010u, 0, 0, 0, 0, 0, 0, 0, 0},
    {TA, 8, 8, 40, 40, 0, 0, 32 * 16, 32 * 16, 1, 1, 0x80808080u, 1, 1, 0, 0, 0, 0, 0, 0},            /* DECAL 1:1 */
    {TA, 48, 8, 112, 72, 0, 0, 32 * 16, 32 * 16, 0, 1, 0x80ff8040u, 1, 1, 0, 0, 0, 0, 0, 0},          /* MODULATE x2 */
    {TB, 120, 8, 248, 72, 0, 0, 128 * 16, 64 * 16, 1, 1, 0x80808080u, 0, 0, 0, 0, 0, 0, 0, 0},        /* REPEAT tiles */
    {TC, 8, 80, 104, 112, 0, 0, 48 * 16, 32 * 16, 1, 1, 0x80808080u, 1, 1, 0, 0, 0, 0, 0, 0},         /* CLAMP */
    {TD, 112, 80, 176, 144, 0, 0, 16 * 16, 16 * 16, 1, 1, 0x80808080u, 1, 1, 0, 0, 0, 0, MIX, 0},     /* TEXA alpha, blended */
    {TB, 184, 80, 248, 144, 0, 0, 64 * 16, 64 * 16, 2, 1, 0x20404040u, 3, 3, 7, 8, 3, 4, 0, 0},       /* HIGHLIGHT, REGION_REPEAT */
    {TC, 8, 152, 104, 216, 0, 0, 32 * 16, 16 * 16, 0, 1, 0x80c0a080u, 2, 2, 4, 27, 2, 13, 0, 0},      /* x3 / x4, REGION_CLAMP */
    {TA, 112, 152, 248, 216, 8, 4, 32 * 16, 32 * 16, 1, 0, 0x50808080u, 0, 0, 0, 0, 0, 0, ADD, 0x40}, /* TCC 0, additive */
};
#define N_ITEMS (sizeof scene / sizeof scene[0])

#ifdef HOST
#include <stdio.h>
static u32 fb[H][W];

static u32 expand16(u32 v) {
    u32 a = (v & 0x8000u) ? TA1 : (v & 0x7fffu) == 0 ? 0u : TA0;
    return (v & 31u) << 3 | ((v >> 5) & 31u) << 11 | ((v >> 10) & 31u) << 19 | a << 24;
}
static u32 texel(s32 t, u32 u, u32 v) {
    switch (t) {
    case TA: return tex_a(u, v);
    case TB: return clut_b(idx_b(u, v));
    case TC: return expand16(clut_c(idx_c(u, v)));
    default: return expand16(tex_d(u, v));
    }
}
static s32 floordiv(s32 a, s32 b) { s32 q = a / b; return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q; }
static s32 wrap(s32 c, u32 mode, u32 size, u32 mn, u32 mx) {
    if (mode == 0) return c & (s32)(size - 1);
    if (mode == 1) return c < 0 ? 0 : c > (s32)size - 1 ? (s32)size - 1 : c;
    if (mode == 2) return c < (s32)mn ? (s32)mn : c > (s32)mx ? (s32)mx : c;
    return (s32)(((u32)c & mn) | mx);
}
static u32 min255(u32 v) { return v > 255 ? 255 : v; }
static u32 tfx(const struct Item* it, u32 ct) {
    u32 cf = it->rgba, out = 0, af = cf >> 24, at = ct >> 24, a;
    for (int ch = 0; ch < 3; ++ch) {
        u32 f = cf >> (8 * ch) & 255, t = ct >> (8 * ch) & 255;
        u32 v = it->tfx == 1 ? t : min255((t * f >> 7) + (it->tfx >= 2 ? af : 0));
        out |= v << (8 * ch);
    }
    if (!it->tcc) a = af;
    else if (it->tfx == 0) a = min255(at * af >> 7);
    else if (it->tfx == 2) a = min255(at + af);
    else a = at;
    return out | a << 24;
}
static void put(u32 x, u32 y, const struct Item* it, u32 s) {
    u32 d = fb[y][x], out = 0;
    for (int ch = 0; ch < 3; ++ch) {
        s32 cs = (s32)(s >> (8 * ch) & 255), cd = (s32)(d >> (8 * ch) & 255), v = cs;
        if (it->blend) {
            u32 sel = it->blend;
            s32 A = (sel & 3) == 0 ? cs : (sel & 3) == 1 ? cd : 0;
            s32 B = (sel >> 2 & 3) == 0 ? cs : (sel >> 2 & 3) == 1 ? cd : 0;
            s32 C = (sel >> 4 & 3) == 0 ? (s32)(s >> 24) : (sel >> 4 & 3) == 1 ? (s32)(d >> 24) : (s32)it->fix;
            s32 D = (sel >> 6 & 3) == 0 ? cs : (sel >> 6 & 3) == 1 ? cd : 0;
            s32 p = (A - B) * C;
            v = (p >= 0 ? p >> 7 : -((-p + 127) >> 7)) + D;
            v = v < 0 ? 0 : v > 255 ? 255 : v; /* COLCLAMP = 1 */
        }
        out |= (u32)v << (8 * ch);
    }
    fb[y][x] = out | (s & 0xff000000u);
}
static void draw(const struct Item* it) {
    for (u32 y = it->y0; y < it->y1; ++y)
        for (u32 x = it->x0; x < it->x1; ++x) {
            u32 c = it->rgba;
            if (it->tex >= 0) {
                const s32 sx0 = (s32)it->x0 * 16, sx1 = (s32)it->x1 * 16, sy0 = (s32)it->y0 * 16, sy1 = (s32)it->y1 * 16;
                s32 u16 = (s32)it->u0 + floordiv(((s32)x * 16 - sx0) * ((s32)it->u1 - (s32)it->u0), sx1 - sx0);
                s32 v16 = (s32)it->v0 + floordiv(((s32)y * 16 - sy0) * ((s32)it->v1 - (s32)it->v0), sy1 - sy0);
                u32 u = (u32)wrap(u16 >> 4, it->wms, 1u << tex[it->tex].tw, it->minu, it->maxu);
                u32 v = (u32)wrap(v16 >> 4, it->wmt, 1u << tex[it->tex].th, it->minv, it->maxv);
                c = tfx(it, texel(it->tex, u, v));
            }
            put(x, y, it, c);
        }
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    for (u32 i = 0; i < N_ITEMS; ++i) draw(&scene[i]);
    FILE* f = fopen(argv[1], "wb");
    if (!f) return 2;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            unsigned char rgb[3] = {(unsigned char)fb[y][x], (unsigned char)(fb[y][x] >> 8), (unsigned char)(fb[y][x] >> 16)};
            fwrite(rgb, 1, 3, f);
        }
    return fclose(f) ? 1 : 0;
}
#else

#define REG(a) (*(volatile u32*)(a))
#define D2_CHCR 0xb000a000u
#define D2_MADR 0xb000a010u
#define D2_QWC 0xb000a020u
#define GS_PMODE 0xb2000000u
#define GS_DISPFB1 0xb2000070u
#define GS_DISPLAY1 0xb2000080u
#define GS_CSR 0xb2001000u
#define SIO_TX 0xb000f180u

static void out(const char* s) { while (*s) *(volatile unsigned char*)SIO_TX = (unsigned char)*s++; }
static long syscall3(long n, long a0, long a1, long a2) {
    register long v1 __asm__("$3") = n;
    register long r4 __asm__("$4") = a0;
    register long r5 __asm__("$5") = a1;
    register long r6 __asm__("$6") = a2;
    register long v0 __asm__("$2");
    __asm__ volatile("syscall" : "=r"(v0) : "r"(v1), "r"(r4), "r"(r5), "r"(r6) : "memory");
    return v0;
}
static void gs_priv(u32 a, u32 lo, u32 hi) { REG(a) = lo; REG(a + 4) = hi; }

/* GIF packet: A+D sections and IMAGE sections, built in order */
static u32 pkt[4 * 1024] __attribute__((aligned(16)));
static u32 nq, ad_tag;
static void qw(u32 a, u32 b, u32 c, u32 d) {
    u32* q = pkt + 4 * nq++;
    q[0] = a; q[1] = b; q[2] = c; q[3] = d;
}
static void ad_begin(void) { ad_tag = nq; qw(0, 0, 0, 0); }
static void ad_end(int eop) { /* NLOOP = registers written, NREG 1, PACKED, A+D */
    u32* t = pkt + 4 * ad_tag;
    t[0] = (nq - ad_tag - 1) | (eop ? 0x8000u : 0);
    t[1] = 0x10000000u;
    t[2] = 0xe;
}
static void ad(u32 reg, u32 lo, u32 hi) { qw(lo, hi, reg, 0); }

/* upload a w x h rectangle of `bits` per pixel; value(x, y) gives the pixel */
static u32 image_bytes[4096];
static void upload(u32 dbp, u32 dbw, u32 psm, u32 w, u32 h, u32 bits, u32 (*value)(u32, u32)) {
    ad_begin();
    ad(0x50, 0, dbp | dbw << 16 | psm << 24); /* BITBLTBUF: destination */
    ad(0x51, 0, 0);                           /* TRXPOS */
    ad(0x52, w, h);                           /* TRXREG */
    ad(0x53, 0, 0);                           /* TRXDIR: host -> local */
    ad_end(0);
    u32 nbytes = w * h * bits / 8, i = 0;
    for (u32 k = 0; k < nbytes / 4; ++k) image_bytes[k] = 0;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x, ++i) {
            u32 v = value(x, y), bit = i * bits; /* little-endian bit stream, low nibble first */
            if (bits == 32) image_bytes[bit / 32] = v;
            else image_bytes[bit / 32] |= (v & ((1u << bits) - 1)) << (bit % 32);
        }
    u32 n = nbytes / 16;
    qw(n, 0x08000000u, 0, 0); /* IMAGE (FLG 2), NLOOP n */
    for (u32 k = 0; k < n; ++k) qw(image_bytes[4 * k], image_bytes[4 * k + 1], image_bytes[4 * k + 2], image_bytes[4 * k + 3]);
}
/* CLUT of B stored with bits 3 and 4 of the index exchanged (CSM1) */
static u32 clut_b_stored(u32 x, u32 y) {
    u32 p = y * 16 + x;
    return clut_b((p & 0xe7u) | (p & 0x08u) << 1 | (p & 0x10u) >> 1);
}
static u32 clut_c_stored(u32 x, u32 y) { return clut_c(y * 8 + x); }

static u32 xyz(u32 v) { return (v * 16 + OFS) & 0xffffu; }

int main(void) {
    syscall3(2, 0, 2, 0);       /* SetGsCrt */
    gs_priv(GS_CSR, 0x200, 0);  /* GS reset */
    nq = 0;
    upload(tex[TA].tbp, tex[TA].tbw, tex[TA].psm, 32, 32, 32, tex_a);
    upload(tex[TB].tbp, tex[TB].tbw, tex[TB].psm, 16, 16, 8, idx_b);
    upload(tex[TC].tbp, tex[TC].tbw, tex[TC].psm, 32, 16, 4, idx_c);
    upload(tex[TD].tbp, tex[TD].tbw, tex[TD].psm, 16, 16, 16, tex_d);
    upload(tex[TB].cbp, 1, 0x00, 16, 16, 32, clut_b_stored);
    upload(tex[TC].cbp, 1, 0x02, 8, 2, 16, clut_c_stored);
    ad_begin();
    ad(0x3f, 0, 0);             /* TEXFLUSH */
    ad(0x4c, 4u << 16, 0);      /* FRAME_1: FBP 0, FBW 4, PSMCT32 */
    ad(0x18, OFS, OFS);         /* XYOFFSET_1 */
    ad(0x47, 0, 0);             /* TEST_1 */
    ad(0x46, 1, 0);             /* COLCLAMP */
    ad(0x40, (W - 1) << 16, (u32)(H - 1) << 16); /* SCISSOR_1 */
    ad(0x3b, TA0 | 1u << 15, TA1); /* TEXA: AEM = 1 */
    ad(0x14, 0, 0);             /* TEX1_1: LCM 0, K 0, nearest */
    for (u32 i = 0; i < N_ITEMS; ++i) {
        const struct Item* it = &scene[i];
        u32 tme = it->tex >= 0;
        if (tme) {
            u32 t = (u32)it->tex;
            /* TEX0_1: TBP0 TBW PSM TW TH | TCC TFX CBP CPSM CSM 0 CSA 0 CLD 1 */
            ad(0x06, tex[t].tbp | tex[t].tbw << 14 | tex[t].psm << 20 | tex[t].tw << 26 | tex[t].th << 30,
               tex[t].th >> 2 | it->tcc << 2 | it->tfx << 3 | tex[t].cbp << 5 | tex[t].cpsm << 19 | (tex[t].cbp ? 1u << 29 : 0));
            ad(0x08, it->wms | it->wmt << 2 | it->minu << 4 | it->maxu << 14 | it->minv << 24,
               it->minv >> 8 | it->maxv << 2); /* CLAMP_1 */
        }
        ad(0x42, it->blend & 0xff, it->fix);                                 /* ALPHA_1 */
        ad(0x00, 6 | tme << 4 | (it->blend ? 1u << 6 : 0) | tme << 8, 0);   /* PRIM: sprite, TME, ABE, FST */
        ad(0x01, it->rgba, 0);                                               /* RGBAQ */
        ad(0x03, it->u0 | it->v0 << 16, 0);                                  /* UV */
        ad(0x05, xyz(it->x0) | xyz(it->y0) << 16, 0);                        /* XYZ2 */
        ad(0x03, it->u1 | it->v1 << 16, 0);
        ad(0x05, xyz(it->x1) | xyz(it->y1) << 16, 0);
    }
    ad(0x61, 0, 0); /* FINISH */
    ad_end(1);

    syscall3(100, 0, 0, 0); /* FlushCache */
    REG(D2_MADR) = (u32)(unsigned long)pkt & 0x1fffffffu;
    REG(D2_QWC) = nq;
    REG(D2_CHCR) = 0x101; /* from memory, normal mode, start */
    while (REG(D2_CHCR) & 0x100) {
    }
    while (!(REG(GS_CSR) & 2)) {
    }
    REG(GS_CSR) = 2;
    gs_priv(GS_PMODE, 0xff25, 0);
    gs_priv(GS_DISPFB1, 4u << 9, 0);
    gs_priv(GS_DISPLAY1, 9u << 23, 2559 | 223u << 12);
    out("gs2d_tex: textured scene drawn and displayed\n");
    return 0;
}
#endif
