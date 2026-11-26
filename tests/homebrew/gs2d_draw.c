/* Phase 5.2 homebrew (written for this project): 2D primitives drawn by the
 * GS. A scene table (sprites, flat triangles, alpha-blended sprites,
 * scissored sprite) is turned into one GIF packet (A+D register writes),
 * sent with a DMA transfer on channel 2, then the PCRTC shows the frame.
 *
 * Built with -DHOST, the same scene table is rasterised directly by a small
 * reference written from the GS rules (sample at integer window
 * coordinates, top-left fill rule with exact integer edge functions,
 * blending ((A - B) * C >> 7) + D with clamping), and the expected picture
 * is written as PPM. The recompiled program's displayed picture must be
 * identical byte for byte. */
typedef unsigned int u32;
typedef int s32;

#define W 256
#define H 224
#define OFS (2048 << 4) /* XYOFFSET, 12.4 */

enum { SPRITE = 6, TRI = 3 };
struct Item {
    u32 type, rgba, blend; /* blend: 0 = off, else ALPHA register low word | 0x100 */
    u32 fix;
    s32 x[3], y[3];        /* 12.4 window coordinates */
    u32 sc[4];             /* scissor x0 x1 y0 y1 (inclusive) */
};
#define FULL {0, W - 1, 0, H - 1}
#define P(v) ((v) * 16)
/* ALPHA selections: A = Cs, B = Cd, C = As, D = Cd: Cs*As + Cd*(1-As) (As = 0x80 -> 1.0) */
#define MIX (0u | 1u << 2 | 0u << 4 | 1u << 6 | 0x100u)
/* A = Cs, B = 0, C = FIX, D = Cd: additive with weight FIX/128 */
#define ADD (0u | 2u << 2 | 2u << 4 | 1u << 6 | 0x100u)

static const struct Item scene[] = {
    {SPRITE, 0x80402010u, 0, 0, {P(0), P(W)}, {P(0), P(H)}, FULL},                         /* background */
    {SPRITE, 0x800000ffu, 0, 0, {P(16), P(112)}, {P(16), P(96)}, FULL},                    /* red */
    {SPRITE, 0x8000ff00u, 0, 0, {P(144) + 8, P(240) + 8}, {P(16) + 4, P(96) + 12}, FULL},  /* green, fractional */
    {SPRITE, 0x40ff0000u, MIX, 0, {P(64), P(192)}, {P(48), P(144)}, FULL},                 /* blue, half alpha */
    {SPRITE, 0x80303030u, ADD, 0x60, {P(40), P(220)}, {P(120), P(136)}, FULL},             /* additive band */
    {TRI, 0x8000ffffu, 0, 0, {P(128), P(40), P(216)}, {P(150), P(212), P(204)}, FULL},     /* yellow triangle */
    {TRI, 0x80ff00ffu, 0, 0, {P(20) + 5, P(60) + 11, P(5) + 3}, {P(160) + 7, P(200) + 2, P(215) + 9}, FULL},
    {TRI, 0x60ffffffu, MIX, 0, {P(100), P(250), P(30)}, {P(100), P(170), P(190)}, FULL},   /* translucent white */
    {SPRITE, 0x80ffff00u, 0, 0, {P(0), P(W)}, {P(0), P(H)}, {200, 230, 20, 60}},          /* scissored */
};
#define N_ITEMS (sizeof scene / sizeof scene[0])

#ifdef HOST
#include <stdio.h>
static u32 fb[H][W];

static void put(u32 x, u32 y, const struct Item* it) {
    if (x < it->sc[0] || x > it->sc[1] || y < it->sc[2] || y > it->sc[3] || x >= W || y >= H) return;
    u32 s = it->rgba, d = fb[y][x], out = 0;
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
static s32 ceil16(s32 v) { return (v + 15) >> 4; } /* ceil(v / 16), v >= 0 here */

static void draw(const struct Item* it) {
    if (it->type == SPRITE) {
        s32 x0 = it->x[0] < it->x[1] ? it->x[0] : it->x[1], x1 = it->x[0] < it->x[1] ? it->x[1] : it->x[0];
        s32 y0 = it->y[0] < it->y[1] ? it->y[0] : it->y[1], y1 = it->y[0] < it->y[1] ? it->y[1] : it->y[0];
        for (s32 y = ceil16(y0); y < ceil16(y1); ++y)
            for (s32 x = ceil16(x0); x < ceil16(x1); ++x) put((u32)x, (u32)y, it);
        return;
    }
    const s32 *vx = it->x, *vy = it->y;
    long long area = (long long)(vx[1] - vx[0]) * (vy[2] - vy[0]) - (long long)(vy[1] - vy[0]) * (vx[2] - vx[0]);
    if (!area) return;
    for (s32 y = 0; y < H; ++y)
        for (s32 x = 0; x < W; ++x) {
            int in = 1;
            for (int e = 0; e < 3 && in; ++e) {
                int a = e, b = (e + 1) % 3;
                long long dx = vx[b] - vx[a], dy = vy[b] - vy[a];
                long long ev = dx * (y * 16 - vy[a]) - dy * (x * 16 - vx[a]);
                if (area < 0) { ev = -ev; dx = -dx; dy = -dy; }
                if (ev < 0 || (ev == 0 && !(dy < 0 || (dy == 0 && dx > 0)))) in = 0;
            }
            if (in) put((u32)x, (u32)y, it);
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

static u32 pkt[4 * 256] __attribute__((aligned(16)));
static u32 nq;
static void ad(u32 reg, u32 lo, u32 hi) {
    u32* q = pkt + 4 * nq++;
    q[0] = lo; q[1] = hi; q[2] = reg; q[3] = 0;
}
static u32 xyz(s32 x, s32 y) { return (u32)(x + OFS) & 0xffffu; }

int main(void) {
    syscall3(2, 0, 2, 0);       /* SetGsCrt */
    gs_priv(GS_CSR, 0x200, 0);  /* GS reset */
    nq = 1;                     /* quadword 0: GIF tag, filled below */
    ad(0x4c, 4u << 16, 0);      /* FRAME_1: FBP 0, FBW 4 (bits 16..21), PSMCT32, no mask */
    ad(0x18, OFS, OFS);         /* XYOFFSET_1 */
    ad(0x47, 0, 0);             /* TEST_1: no test */
    ad(0x46, 1, 0);             /* COLCLAMP */
    for (u32 i = 0; i < N_ITEMS; ++i) {
        const struct Item* it = &scene[i];
        ad(0x40, it->sc[0] | it->sc[1] << 16, it->sc[2] | it->sc[3] << 16); /* SCISSOR_1 */
        ad(0x42, it->blend & 0xff, it->fix);                               /* ALPHA_1 */
        ad(0x00, it->type | (it->blend ? 1u << 6 : 0), 0);                 /* PRIM (ABE) */
        ad(0x01, it->rgba, 0);                                             /* RGBAQ */
        u32 n = it->type == SPRITE ? 2 : 3;
        for (u32 v = 0; v < n; ++v) ad(0x05, xyz(it->x[v], 0) | xyz(it->y[v], 0) << 16, 0); /* XYZ2, Z = 0 */
    }
    ad(0x61, 0, 0); /* FINISH */
    pkt[0] = (nq - 1) | 0x8000u; /* NLOOP, EOP */
    pkt[1] = 0x10000000u;        /* NREG 1, PACKED */
    pkt[2] = 0xe;                /* A+D */
    pkt[3] = 0;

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
    out("gs2d_draw: scene drawn and displayed\n");
    return 0;
}
#endif
