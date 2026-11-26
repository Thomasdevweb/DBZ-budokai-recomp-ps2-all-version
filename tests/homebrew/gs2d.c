/* Phase 5.1 homebrew (written for this project): 2D picture through the
 * real PS2 data path. It computes a 256x224 picture, uploads it to GS local
 * memory with a chained DMA transfer on channel 2 (GIF tags A+D + IMAGE),
 * programs the PCRTC (PMODE, DISPFB1, DISPLAY1), sends a sprite packet with
 * FINISH, and waits for the DMA and FINISH like console code does.
 *
 * Built with -DHOST, the same file writes the expected picture (PPM) so the
 * displayed output of the recompiled program can be compared byte for byte.
 * The sprite is not rasterised in milestone 5.1: the runner only counts it. */
typedef unsigned int u32;

#define W 256
#define H 224

static u32 pixel(u32 x, u32 y) {
    u32 r = (x ^ y) & 255, g = (x * 3 + y) & 255, b = (((x >> 4) + (y >> 4)) & 1) ? 255 : 32;
    if (x == 0 || y == 0 || x == W - 1 || y == H - 1) r = g = b = 255; /* border */
    if (x == y) r = g = b = 0;                                         /* diagonal */
    return r | g << 8 | b << 16 | 0x80u << 24;
}

#ifdef HOST
#include <stdio.h>
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    FILE* f = fopen(argv[1], "wb");
    if (!f) return 2;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            u32 p = pixel(x, y);
            unsigned char rgb[3] = {(unsigned char)p, (unsigned char)(p >> 8), (unsigned char)(p >> 16)};
            fwrite(rgb, 1, 3, f);
        }
    return fclose(f) ? 1 : 0;
}
#else

#define REG(a) (*(volatile u32*)(a))
/* kseg1 (uncached) addresses of the hardware registers */
#define D2_CHCR 0xb000a000u
#define D2_MADR 0xb000a010u
#define D2_QWC 0xb000a020u
#define D2_TADR 0xb000a030u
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

/* 64-bit privileged register written as two 32-bit halves (MIPS II code) */
static void gs_priv(u32 a, u32 lo, u32 hi) { REG(a) = lo; REG(a + 4) = hi; }

static u32 image[W * H] __attribute__((aligned(16)));
static u32 chain[4 * 16] __attribute__((aligned(16)));

static u32* qw(u32* p, u32 a, u32 b, u32 c, u32 d) { p[0] = a; p[1] = b; p[2] = c; p[3] = d; return p + 4; }

int main(void) {
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) image[y * W + x] = pixel(x, y);

    syscall3(2, 0, 2, 0); /* SetGsCrt(non-interlaced, NTSC, frame) */
    gs_priv(GS_CSR, 0x200, 0); /* GS reset */

    u32 nqw = W * H / 4; /* 14336 quadwords of image data */
    u32 img = (u32)(unsigned long)image & 0x1fffffffu;
    u32* p = chain;
    /* DMAtag cnt: 6 quadwords follow */
    p = qw(p, 6 | 1u << 28, 0, 0, 0);
    p = qw(p, 4, 0x10000000u, 0xe, 0);                         /* GIFtag A+D, NLOOP 4, NREG 1 */
    p = qw(p, 0, 0 | 4u << 16 | 0u << 24, 0x50, 0);             /* BITBLTBUF: DBP 0, DBW 4, PSMCT32 */
    p = qw(p, 0, 0, 0x51, 0);                                   /* TRXPOS: (0, 0) */
    p = qw(p, W, H, 0x52, 0);                                   /* TRXREG */
    p = qw(p, 0, 0, 0x53, 0);                                   /* TRXDIR: host -> local */
    p = qw(p, nqw | 0x8000u, 0x08000000u, 0, 0);                /* GIFtag IMAGE, EOP */
    /* DMAtag ref: the image itself */
    p = qw(p, nqw | 3u << 28, img, 0, 0);
    /* DMAtag end: sprite packet + FINISH (5 quadwords) */
    p = qw(p, 5 | 7u << 28, 0, 0, 0);
    /* GIFtag PACKED, NLOOP 1, EOP, PRE, PRIM = sprite, NREG 4: RGBAQ XYZ2 XYZ2 A+D */
    p = qw(p, 1 | 0x8000u, 1u << 14 | 6u << 15 | 4u << 28, 0x1 | 0x5 << 4 | 0x5 << 8 | 0xe << 12, 0);
    p = qw(p, 255, 0, 0, 128);                                  /* RGBAQ: red */
    p = qw(p, 16 << 4, 16 << 4, 0, 0);                          /* XYZ2 (16, 16) */
    p = qw(p, 64 << 4, 48 << 4, 0, 0);                          /* XYZ2 (64, 48) */
    p = qw(p, 0, 0, 0x61, 0);                                   /* A+D: FINISH */

    syscall3(100, 0, 0, 0); /* FlushCache: write back the chain and the image */
    REG(D2_QWC) = 0;
    REG(D2_TADR) = (u32)(unsigned long)chain & 0x1fffffffu;
    REG(D2_CHCR) = 0x105; /* from memory, chain mode, start */
    while (REG(D2_CHCR) & 0x100) {
    }
    while (!(REG(GS_CSR) & 2)) { /* FINISH event */
    }
    REG(GS_CSR) = 2;

    gs_priv(GS_PMODE, 0xff25, 0);                    /* EN1, CRTMD 1, ALP from register */
    gs_priv(GS_DISPFB1, 4u << 9, 0);                 /* FBP 0, FBW 4 (256 pixels), PSMCT32 */
    gs_priv(GS_DISPLAY1, 9u << 23, 2559 | 223u << 12); /* MAGH 9: 2560 / 10 = 256 pixels, 224 lines */
    out("gs2d: picture uploaded and displayed\n");
    return 0;
}
#endif
