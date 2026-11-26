/* Phase 5.4 homebrew (written for this project): a simple 3D scene drawn by
 * a VU1 microprogram. The EE sends one DMA chain on channel 1 (VIF1, tags
 * with TTE):
 *   - the microprogram (gs3d.vsm, assembled by tools/vuasm into a static
 *     NOP + MPG + code array, as games store theirs);
 *   - DIRECT (PATH2): GS setup and a background sprite;
 *   - UNPACK: matrix, screen transform, vertex count, positions (V4-32),
 *     colours (V4-8 unsigned), GIF tag (V4-32);
 *   - MSCAL: VU1 transforms each vertex, projects it (DIV, waitq, MULQ),
 *     converts it (FTOI4), culls any triangle with a vertex outside the view
 *     volume (CLIPW + FCAND on the last three judgements -> ADC), and sends
 *     the triangles with XGKICK (PATH1);
 *   - FLUSH + DIRECT: FINISH.
 * The scene is a perspective tunnel (back wall and four walls), a box, and
 * two triangles that must be culled. Every coordinate is a multiple of
 * 1/4 and every w is 2 or 4, so all VU operations are exact.
 *
 * Built with -DHOST, the same scene is projected with ordinary arithmetic
 * (exact for these values) and rasterised by a reference written from the
 * GS rules (flat triangles, colour of the last vertex, top-left fill rule);
 * the recompiled program's displayed picture must be identical. */
typedef unsigned int u32;
typedef int s32;

#define W 256
#define H 224
#define OFS (2048 << 4) /* XYOFFSET, 12.4 */
#define SX 112.0f
#define SY 96.0f
#define TX 0.25f        /* camera translation in x (matrix column 3) */

struct Tri { float v[3][3]; u32 rgba; };
#define Q(x, y, z) {x, y, z}
/* quad a-b-c-d as two triangles (a b c) (a c d) */
#define QUAD(a, b, c, d, col) {{a, b, c}, col}, {{a, c, d}, col}
static const struct Tri scene[] = {
    QUAD(Q(-1.75f, -1.5f, 4), Q(1.75f, -1.5f, 4), Q(1.75f, 1.5f, 4), Q(-1.75f, 1.5f, 4), 0x80603020u),    /* back wall */
    QUAD(Q(-1.75f, -1.5f, 2), Q(-1.75f, -1.5f, 4), Q(-1.75f, 1.5f, 4), Q(-1.75f, 1.5f, 2), 0x80a06040u), /* left */
    QUAD(Q(1.75f, -1.5f, 4), Q(1.75f, -1.5f, 2), Q(1.75f, 1.5f, 2), Q(1.75f, 1.5f, 4), 0x804060a0u),     /* right */
    {{Q(3.0f, 0.0f, 2), Q(3.5f, 1.0f, 2), Q(3.0f, 1.0f, 2)}, 0x80ffffffu},                                 /* outside: culled */
    QUAD(Q(-1.75f, -1.5f, 2), Q(1.75f, -1.5f, 2), Q(1.75f, -1.5f, 4), Q(-1.75f, -1.5f, 4), 0x80c0c0c0u), /* ceiling */
    QUAD(Q(-1.75f, 1.5f, 4), Q(1.75f, 1.5f, 4), Q(1.75f, 1.5f, 2), Q(-1.75f, 1.5f, 2), 0x80306030u),     /* floor */
    QUAD(Q(-1.0f, 0.5f, 2), Q(-0.5f, 0.5f, 2), Q(-0.5f, 0.5f, 4), Q(-1.0f, 0.5f, 4), 0x8000d0ffu),       /* box top */
    QUAD(Q(-0.5f, 0.5f, 2), Q(-0.5f, 0.5f, 4), Q(-0.5f, 1.5f, 4), Q(-0.5f, 1.5f, 2), 0x800080c0u),       /* box side */
    {{Q(0.0f, 0.0f, 2), Q(0.5f, -2.5f, 2), Q(1.0f, 0.0f, 2)}, 0x80ff00ffu},                                /* one vertex out: culled */
    QUAD(Q(-1.0f, 0.5f, 2), Q(-0.5f, 0.5f, 2), Q(-0.5f, 1.5f, 2), Q(-1.0f, 1.5f, 2), 0x8000a0ffu),       /* box front */
};
#define N_TRIS (sizeof scene / sizeof scene[0])
#define N_VERTS (3 * N_TRIS)
#define BG 0x80100804u

#ifdef HOST
#include <stdio.h>
static u32 fb[H][W];

static int inside(const float* p) { /* clip-space point (x + TX, y, 0, z) against |w| */
    float x = p[0] + TX, y = p[1], w = p[2];
    return x <= w && x >= -w && y <= w && y >= -w;
}
static s32 screen(float c, float w, float scale, float center) { return (s32)((center + scale * (c / w)) * 16.0f); }

static void tri(const s32* vx, const s32* vy, u32 rgba) {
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
            if (in) fb[y][x] = rgba;
        }
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) fb[y][x] = BG;
    for (u32 i = 0; i < N_TRIS; ++i) {
        const struct Tri* t = &scene[i];
        if (!inside(t->v[0]) || !inside(t->v[1]) || !inside(t->v[2])) continue;
        s32 vx[3], vy[3];
        for (int k = 0; k < 3; ++k) {
            vx[k] = screen(t->v[k][0] + TX, t->v[k][2], SX, 128.0f);
            vy[k] = screen(t->v[k][1], t->v[k][2], SY, 112.0f);
        }
        tri(vx, vy, t->rgba);
    }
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

#include "gs3d_vu.h" /* static const u32 gs3d_vu[]: NOP, MPG, microcode (tools/vuasm --vif-mpg) */

#define REG(a) (*(volatile u32*)(a))
#define D1_CHCR 0xb0009000u
#define D1_TADR 0xb0009030u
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

/* DMA chain: tag (ref -> microcode), tag (cnt) + VIF stream, tag (end) */
static u32 chain[4 * 2048] __attribute__((aligned(16)));
static u32 nw; /* words in chain */
static void w(u32 x) { chain[nw++] = x; }
static u32 vc(u32 cmd, u32 num, u32 imm) { return cmd << 24 | num << 16 | imm; }
static u32 fbits(float f) { union { float f; u32 u; } c; c.f = f; return c.u; }
static void align(u32 rem) { while (nw % 4 != rem) w(0); } /* VIF NOPs until nw % 4 == rem */
static void ad(u32 reg, u32 lo, u32 hi) { w(lo); w(hi); w(reg); w(0); }
static void direct_begin(u32 qwords) { align(3); w(vc(0x50, 0, qwords)); }
static void giftag_ad(u32 nloop) { w(nloop | 0x8000u); w(0x10000000u); w(0xe); w(0); } /* EOP, PACKED, NREG 1, A+D */
static void unpack_v4_32(u32 addr, const u32* v, u32 n) {
    w(vc(0x6c, n, addr));
    for (u32 i = 0; i < 4 * n; ++i) w(v[i]);
}
static u32 xy(s32 v) { return (u32)(v + OFS) & 0xffffu; }

int main(void) {
    syscall3(2, 0, 2, 0);       /* SetGsCrt */
    gs_priv(GS_CSR, 0x200, 0);  /* GS reset */

    /* tag 0: ref to the microcode chunk (NOP, MPG, code), TTE: VIF NOP NOP */
    w((sizeof(gs3d_vu) / 16) | 3u << 28); w((u32)(unsigned long)gs3d_vu & 0x1fffffffu); w(0); w(0);
    /* tag 1: cnt, QWC patched below */
    u32 tag1 = nw;
    w(1u << 28); w(0); w(0); w(0);
    u32 start = nw;

    direct_begin(10);           /* PATH2: GS setup and background */
    giftag_ad(9);
    ad(0x4c, 4u << 16, 0);      /* FRAME_1: FBW 4, PSMCT32 */
    ad(0x4e, 0x80, 1);          /* ZBUF_1: ZBP 0x80, ZMSK (no Z write) */
    ad(0x18, OFS, OFS);         /* XYOFFSET_1 */
    ad(0x40, (W - 1) << 16, (H - 1) << 16); /* SCISSOR_1 */
    ad(0x47, 0, 0);             /* TEST_1 */
    ad(0x00, 6, 0);             /* PRIM: sprite */
    ad(0x01, BG, 0);            /* RGBAQ */
    ad(0x05, xy(0) | xy(0) << 16, 0);
    ad(0x05, xy(W * 16) | xy(H * 16) << 16, 0);

    /* VU1 data: matrix columns, screen transform, count */
    static const float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, TX, 0, 0, 0};
    static const float scr[8] = {SX, SY, 1, 0, 2048.0f + 128.0f, 2048.0f + 112.0f, 0, 0};
    u32 tmp[4 * N_VERTS];
    for (u32 i = 0; i < 16; ++i) tmp[i] = fbits(m[i]);
    unpack_v4_32(0, tmp, 4);
    for (u32 i = 0; i < 8; ++i) tmp[i] = fbits(scr[i]);
    unpack_v4_32(4, tmp, 2);
    w(vc(0x60, 1, 8)); w(N_VERTS); /* S-32 */
    for (u32 i = 0; i < N_VERTS; ++i) {
        const float* p = scene[i / 3].v[i % 3];
        tmp[4 * i] = fbits(p[0]); tmp[4 * i + 1] = fbits(p[1]); tmp[4 * i + 2] = fbits(p[2]); tmp[4 * i + 3] = fbits(1.0f);
    }
    unpack_v4_32(16, tmp, N_VERTS);
    w(vc(0x6e, N_VERTS, 0x4000u | (16 + N_VERTS))); /* V4-8 unsigned colours */
    for (u32 i = 0; i < N_VERTS; ++i) w(scene[i / 3].rgba);
    /* GIF tag for XGKICK: NLOOP N, EOP, PRE, PRIM triangle (flat), PACKED, NREG 2, RGBAQ + XYZ2 */
    tmp[0] = N_VERTS | 0x8000u; tmp[1] = 1u << 14 | 3u << 15 | 2u << 28; tmp[2] = 0x51; tmp[3] = 0;
    unpack_v4_32(511, tmp, 1);
    w(vc(0x14, 0, 0));          /* MSCAL 0 */
    w(vc(0x11, 0, 0));          /* FLUSH: wait for VU1 and PATH1 */
    direct_begin(2);            /* FINISH */
    giftag_ad(1);
    ad(0x61, 0, 0);
    align(0);
    chain[tag1] |= (nw - start) / 4;
    w(7u << 28); w(0); w(0); w(0); /* tag 2: end */

    syscall3(100, 0, 0, 0); /* FlushCache */
    REG(D1_TADR) = (u32)(unsigned long)chain & 0x1fffffffu;
    REG(D1_CHCR) = 0x145; /* from memory, chain, TTE, start */
    while (REG(D1_CHCR) & 0x100) {
    }
    while (!(REG(GS_CSR) & 2)) {
    }
    REG(GS_CSR) = 2;
    gs_priv(GS_PMODE, 0xff25, 0);
    gs_priv(GS_DISPFB1, 4u << 9, 0);
    gs_priv(GS_DISPLAY1, 9u << 23, 2559 | 223u << 12);
    out("gs3d: scene drawn by VU1 and displayed\n");
    return 0;
}
#endif
