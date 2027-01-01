/* Video decoder (IPU) tests, DEC-187. Expected values come from the EE User's
 * Manual and ISO/IEC 11172-2 (tables, dequantisation) and from a separate
 * floating-point inverse DCT, not from the code under test. */
#include "runtime/ps2_hw.h"

#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK_EQ(a, b) do { ++checks; unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %#llx, expected %#llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)
#define CHECK(c) CHECK_EQ(!!(c), 1)

static Ps2Ctx ctx;
static Ps2Hw hw;
static Ps2Gs gs;
static uint32_t* vram;
static uint8_t spr[PS2_SPR_SIZE];
static jmp_buf jb;
static void on_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr) { (void)c; (void)kind; (void)pc; (void)addr; longjmp(jb, 1); }
#define FAULTS(e) (setjmp(jb) == 0 ? ((e), 0) : 1)

static void wr(uint32_t a, uint32_t v) { ps2_st(&ctx, a, 4, v, 0); }
static uint32_t rd(uint32_t a) { return (uint32_t)ps2_ld(&ctx, a, 4, 0, 0); }
static void reset(void) {
    memset(&ctx.fault, 0, sizeof ctx.fault);
    ps2_gs_init(&gs, vram);
    ps2_hw_install(&ctx, &hw, &gs);
    ctx.fault = on_fault;
    wr(PS2_IPU_CTRL, 0x40000000u);
    wr(PS2_IPU_CMD, 0);
}

/* bit writer in guest memory at SRC */
#define SRC 0x10000u
#define DST 0x80000u
static uint32_t nbits;
static void bits_begin(void) { memset(ctx.ram + SRC, 0, 0x40000); nbits = 0; }
static void bits(uint32_t v, int n) {
    while (n--) { if (v >> n & 1) ctx.ram[SRC + (nbits >> 3)] |= (uint8_t)(0x80 >> (nbits & 7)); ++nbits; }
}
static uint32_t qws(void) { return (nbits + 127) / 128 + 1; } /* and a quadword of zeros */
static void feed(uint32_t at, uint32_t n) { wr(PS2_IPU_D4 + 0x10, at); wr(PS2_IPU_D4 + 0x20, n); wr(PS2_IPU_D4, 0x101); }
static void want_out(uint32_t n) { wr(PS2_IPU_D3 + 0x10, DST); wr(PS2_IPU_D3 + 0x20, n); wr(PS2_IPU_D3, 0x100); }

static uint32_t vdec(uint32_t code, int len, uint32_t tbl, uint32_t pct) {
    reset();
    wr(PS2_IPU_CTRL, 1u << 23 | pct << 24);
    bits_begin();
    bits(5, 3); /* skipped by FB */
    bits(code, len);
    bits(0xabcd1234u, 32);
    feed(SRC, qws());
    wr(PS2_IPU_CMD, 0x30000003u | tbl << 26);
    CHECK_EQ(rd(PS2_IPU_CTRL) >> 31, 0);
    if (!(rd(PS2_IPU_CTRL) & 0x4000)) {
        CHECK_EQ(rd(PS2_IPU_TOP), 0xabcd1234u);
        CHECK_EQ(rd(PS2_IPU_BP) & 127u, 3u + (uint32_t)len);
    }
    return rd(PS2_IPU_CTRL) & 0x4000 ? 0xffffffffu : rd(PS2_IPU_CMD);
}
static void codes(void) {
    CHECK_EQ(vdec(1, 1, 0, 1), 0x10001);
    CHECK_EQ(vdec(0x18, 11, 0, 1), 0xb0021);      /* 33 */
    CHECK_EQ(vdec(0x17, 10, 0, 1), 0xa0010);      /* 16 */
    CHECK_EQ(vdec(8, 11, 0, 1), 0xb0023);         /* escape */
    CHECK_EQ(vdec(15, 11, 0, 1), 0xb0022);        /* stuffing */
    CHECK_EQ(vdec(0, 16, 0, 1), 0xffffffffu);     /* no such code: ECD */
    CHECK_EQ(vdec(1, 2, 1, 1), 0x20011);          /* I: intra + quant */
    CHECK_EQ(vdec(1, 1, 1, 2), 0x1000a);          /* P: forward + pattern */
    CHECK_EQ(vdec(3, 5, 1, 2), 0x50001);
    CHECK_EQ(vdec(2, 2, 1, 3), 0x2000c);          /* B: both directions */
    CHECK_EQ(vdec(2, 6, 1, 3), 0x60016);
    CHECK_EQ(vdec(1, 1, 2, 2), 0x10000);          /* motion 0 */
    CHECK_EQ(vdec(2, 3, 2, 2), 0x30001);          /* 01 0 */
    CHECK_EQ(vdec(3, 3, 2, 2), 0x3ffff);          /* 01 1: -1 */
    CHECK_EQ(vdec(25, 11, 2, 2), 0xbfff0);        /* 0000 0011 00 1: -16 */
    CHECK_EQ(vdec(3, 2, 3, 2), 0x2ffff);
}

/* 64-entry matrices: intra all 8, non-intra 16 + position in the stream */
static void matrices(void) {
    bits_begin();
    for (int i = 0; i < 64; ++i) bits(8, 8);
    for (int i = 0; i < 64; ++i) bits((uint32_t)(16 + i), 8);
    feed(SRC, 8);
    wr(PS2_IPU_CMD, 0x50000000u);
    CHECK_EQ(rd(PS2_IPU_BP), 0x20200u); /* 4 quadwords left: 2 in the FIFO, 2 inside */
    wr(PS2_IPU_CMD, 0x58000000u);
    CHECK_EQ(rd(PS2_IPU_CTRL) >> 31, 0);
    CHECK_EQ(rd(PS2_IPU_BP), 0);
    CHECK_EQ(rd(PS2_IPU_D4) & 0x100, 0);
    CHECK_EQ(ps2_ld(&ctx, 0x1000e010u, 4, 0, 0) & 0x18, 0x10); /* CIS4 */
}
static const uint8_t zz[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48,
                               41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                               30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static void idct_ref(const double* f, double* o) {
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            double s = 0;
            for (int v = 0; v < 8; ++v)
                for (int u = 0; u < 8; ++u)
                    s += (u ? 1 : sqrt(.5)) * (v ? 1 : sqrt(.5)) * f[8 * v + u] * cos((2 * x + 1) * u * 3.14159265358979 / 16) * cos((2 * y + 1) * v * 3.14159265358979 / 16);
            o[8 * y + x] = s / 4;
        }
}
static int16_t s16(uint32_t a) { return (int16_t)(ctx.ram[a] | ctx.ram[a + 1] << 8); }
static void non_intra(void) {
    uint32_t seed = 12345;
    double err = 0;
    int far = 0;
    for (int round = 0; round < 40; ++round) {
        reset();
        wr(PS2_IPU_CTRL, 1u << 23 | 2u << 24);
        matrices();
        static double f[6][64], o[64];
        memset(f, 0, sizeof f);
        bits_begin();
        int cbp = round & 1 ? 63 : 60, q = 3 + round % 9;
        bits(cbp == 60 ? 7 : 12, cbp == 60 ? 3 : 6);
        for (int b = 0; b < 6; ++b) {
            if (!(cbp & 32 >> b)) continue;
            for (int n = -1;;) {
                seed = seed * 1103515245u + 12345u;
                int run = (int)(seed >> 16 & 15), lev = (int)(seed >> 20 & 31) - 16;
                if (!lev) lev = 200; /* the long escape form */
                if (n + run + 1 > 63 || (n >= 0 && (seed >> 28) == 0)) break;
                n += run + 1;
                bits(1, 6); bits((uint32_t)run, 6);
                if (lev > 127) { bits(0, 8); bits((uint32_t)lev, 8); }
                else bits((uint32_t)lev & 255u, 8);
                int w = 16 + n, a = lev < 0 ? -lev : lev, v = (2 * a + 1) * q * w / 16;
                if (!(v & 1)) --v;
                if (v > 2047) v = lev < 0 ? 2048 : 2047;
                f[b][zz[n]] = lev < 0 ? -v : v;
            }
            bits(2, 2);
        }
        bits(0x55, 8);
        want_out(48);
        feed(SRC, qws());
        wr(PS2_IPU_CMD, 0x20000000u | (uint32_t)q << 16);
        CHECK_EQ(rd(PS2_IPU_CTRL) & 0x8000ff00u, (uint32_t)cbp << 8);
        CHECK_EQ(rd(PS2_IPU_D3) & 0x100, 0);
        CHECK_EQ(rd(PS2_IPU_D3 + 0x10), DST + 768);
        for (int b = 0; b < 6; ++b) {
            idct_ref(f[b], o);
            for (int i = 0; i < 64; ++i) {
                int x = i & 7, y = i >> 3;
                uint32_t at = b < 4 ? DST + 2u * (uint32_t)(16 * (y + 8 * (b >> 1)) + x + 8 * (b & 1)) : DST + 512u + 128u * (uint32_t)(b - 4) + 2u * (uint32_t)i;
                double e = o[i] < -256 ? -256 : o[i] > 255 ? 255 : o[i], d = fabs(e - s16(at));
                if (d > 1.6) ++far;
                err += d;
            }
        }
    }
    CHECK_EQ(far, 0);
    CHECK(err / (40 * 384) < 0.4);
}

/* DC sizes used below: luminance 5 = 1110, 0 = 100; chrominance 0 = 00, 4 = 1110 */
static void dc_mb(int y) { /* luminance +y in the first block, then +0; chrominance unchanged */
    bits(14, 4); bits((uint32_t)y, 5); bits(2, 2);
    for (int i = 0; i < 3; ++i) { bits(4, 3); bits(2, 2); }
    for (int i = 0; i < 2; ++i) { bits(0, 2); bits(2, 2); }
}
static void slice(int n) { /* n macroblocks: 128 + 20, + 40, ... then a start code */
    for (int i = 0; i < n; ++i) { bits(1, 1); dc_mb(20); bits(1, 1); }
    nbits -= 1; /* no increment after the last one */
    ctx.ram[SRC + (nbits >> 3)] &= (uint8_t)~(0x80 >> (nbits & 7));
    bits(0, (int)(-(int)nbits & 7));
    bits(0x1b7, 32);
}
static uint32_t grey(int y) { int v = ((0x95 * (y - 16) >> 6) + 1) >> 1; if (v > 255) v = 255; return (uint32_t)v * 0x10101u | 0x80000000u; }
static uint32_t px(uint32_t a) { return ctx.ram[a] | ctx.ram[a + 1] << 8 | ctx.ram[a + 2] << 16 | (uint32_t)ctx.ram[a + 3] << 24; }
static void intra_slice(void) {
    for (int split = 0; split < 2; ++split) {
        reset();
        wr(PS2_IPU_CTRL, 1u << 23 | 1u << 24);
        matrices();
        bits_begin();
        slice(5);
        uint32_t n = qws();
        CHECK(n > 2);
        memset(ctx.ram + DST, 0, 5 * 1024);
        want_out(5 * 64);
        if (!split) { /* chain: refe of the whole stream */
            uint32_t t = 0x8000;
            memset(ctx.ram + t, 0, 32);
            ctx.ram[t] = 1; ctx.ram[t + 3] = 0x30; ctx.ram[t + 6] = 1;                       /* ref, 1 quadword at 0x10000 */
            ctx.ram[t + 16] = (uint8_t)(n - 1); ctx.ram[t + 20] = 0x10; ctx.ram[t + 22] = 1; /* refe, the rest */
            wr(PS2_IPU_D4 + 0x20, 0); wr(PS2_IPU_D4 + 0x30, t); wr(PS2_IPU_D4, 0x105);
            wr(PS2_IPU_CMD, 0x10010000u);
            CHECK_EQ(rd(PS2_IPU_D4) & 0x100, 0);
        } else { /* one quadword at a time: the command waits for each */
            wr(PS2_IPU_CMD, 0x10010000u);
            for (uint32_t i = 0; i < n; ++i) {
                CHECK_EQ(rd(PS2_IPU_CTRL) >> 31, i < n - 1);
                CHECK_EQ(hw.intc, i < n - 1 ? 0x100 & hw.intc : 0x100);
                feed(SRC + 16 * i, 1);
            }
        }
        CHECK_EQ(rd(PS2_IPU_CTRL) & 0x8000c0ffu, 0x8000u | (rd(PS2_IPU_CTRL) & 0xfu)); /* SCD, output gone */
        CHECK_EQ(rd(PS2_IPU_TOP), 0x1b7);
        CHECK_EQ(rd(PS2_IPU_BP) & 7u, 0);
        for (int i = 0; i < 5; ++i) {
            CHECK_EQ(px(DST + 1024u * (uint32_t)i), grey(128 + 20 * (i + 1)));
            CHECK_EQ(px(DST + 1024u * (uint32_t)i + 1020u), grey(128 + 20 * (i + 1)));
        }
        CHECK_EQ(hw.ipu.macroblocks, 5);
        hw.intc = 0;
    }
}
static void csc(void) {
    reset();
    for (uint32_t i = 0; i < 384; ++i) ctx.ram[SRC + i] = i < 256 ? (uint8_t)i : i < 320 ? 128 : 160;
    wr(PS2_IPU_CMD, 0x90000000u | 64u << 16 | 8u); /* below 8: transparent, below 64: half */
    want_out(64);
    feed(SRC, 24);
    wr(PS2_IPU_CMD, 0x70000001u);
    int bad = 0;
    for (int i = 0; i < 256; ++i) {
        int l = 0x95 * (i < 16 ? 0 : i - 16) >> 6, r = (l + (0xcc * 32 >> 6) + 1) >> 1, g = (l - 52 + 1) >> 1, b = (l + 1) >> 1;
        if (g < 0) g = 0;
        if (r > 255) r = 255;
        if (b > 255) b = 255;
        uint32_t w = (uint32_t)(r | g << 8 | b << 16) | (r < 64 && g < 64 && b < 64 ? 0x40000000u : 0x80000000u);
        bad += px(DST + 4u * (uint32_t)i) != w;
    }
    CHECK_EQ(bad, 0);
    /* RGB16 */
    want_out(32);
    feed(SRC, 24);
    wr(PS2_IPU_CMD, 0x78000001u);
    CHECK_EQ(rd(PS2_IPU_D3) & 0x100, 0);
    int l = 0x95 * (200 - 16) >> 6, r = 255, g = (l - 52 + 1) >> 1, b = (l + 1) >> 1;
    CHECK_EQ(px(DST + 400) & 0xffffu, (uint32_t)(r >> 3 | g >> 3 << 5 | b >> 3 << 10));
}
static void misc(void) {
    /* stop and restart: the data left is where the registers say (the games' own computation) */
    reset();
    bits_begin();
    for (int i = 0; i < 64; ++i) bits(0x01000000u * (uint32_t)i + 7u, 32);
    feed(SRC, 16);
    wr(PS2_IPU_CMD, 0x40000000u | 40u);
    CHECK_EQ(rd(PS2_IPU_CMD), 0x00000702u);
    uint32_t bp = rd(PS2_IPU_BP), left = (bp >> 8 & 15) + (bp >> 16 & 3);
    CHECK_EQ(rd(PS2_IPU_D4 + 0x10) - 16 * left, SRC);
    CHECK_EQ(rd(PS2_IPU_D4 + 0x20) + left, 16);
    CHECK_EQ(bp & 127, 40);
    wr(PS2_IPU_D4, 1); /* stopped */
    wr(PS2_IPU_CMD, bp & 127);
    feed(SRC, 16);
    wr(PS2_IPU_CMD, 0x40000000u);
    CHECK_EQ(rd(PS2_IPU_CMD), 0x00000702u);
    CHECK_EQ(rd(PS2_IPU_TOP), 0x00000702u);
    /* a held controller does not feed */
    reset();
    wr(0x1000f590u, 0x11201u);
    feed(SRC, 16);
    CHECK_EQ(rd(PS2_IPU_D4 + 0x20), 16);
    wr(0x1000f590u, 0x1201u);
    CHECK_EQ(rd(PS2_IPU_D4 + 0x20), 8);
    /* refused, visibly */
    CHECK(FAULTS(wr(PS2_IPU_CMD, 0x80000001u)));
    reset();
    wr(PS2_IPU_CTRL, 1u << 21);
    CHECK(FAULTS(wr(PS2_IPU_CMD, 0x10000000u)));
    /* any bits at all: no access outside, no endless loop */
    uint32_t seed = 99;
    for (int k = 0; k < 400; ++k) {
        reset();
        for (int i = 0; i < 0x1000; ++i) { seed = seed * 1103515245u + 12345u; ctx.ram[SRC + (uint32_t)i] = (uint8_t)(seed >> 20); }
        wr(PS2_IPU_CTRL, (seed & 0x05c30000u) | 1u << 24);
        want_out(0x2000);
        feed(SRC, 0x100);
        seed = seed * 1103515245u + 12345u;
        wr(PS2_IPU_CMD, (1u + (seed >> 30 & 1u)) << 28 | (seed >> 4 & 0x0fff003fu));
        CHECK(hw.ipu.in_qw >= 0 && hw.ipu.in_qw <= PS2_IPU_IN_QW && hw.ipu.out_qw <= PS2_IPU_OUT_QW);
    }
}

int main(void) {
    vram = calloc(1, PS2_GS_VRAM_BYTES);
    ctx.ram = calloc(1, PS2_RAM_SIZE);
    ctx.spr = spr;
    if (!vram || !ctx.ram) return 2;
    codes();
    non_intra();
    intra_slice();
    csc();
    misc();
    printf("ipu: %d checks, %d failures\n", checks, failures);
    free(vram);
    free(ctx.ram);
    return failures ? 1 : 0;
}
