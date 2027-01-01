/* Phase 5.1 / 5.3 tests: GIF stream, GS registers, vertex queue, local memory
 * layout and transfers, PCRTC read-out, DMA channel 2 and the GIF FIFO.
 * Expected values are written from the GS / EE User's Manual rules, not
 * produced by the code under test. */
#include "graphics/ps2_gs.h"
#include "runtime/ps2_hw.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++checks; unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %#llx, expected %#llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static uint32_t* vram;
static Ps2Gs gs;
static Ps2GsPrim got[64];
static int ngot;
static void on_prim(void* u, const Ps2GsPrim* p) { (void)u; if (ngot < 64) got[ngot] = *p; ++ngot; }

static void reset(void) {
    memset(vram, 0, PS2_GS_VRAM_BYTES);
    ps2_gs_init(&gs, vram);
    gs.prim = on_prim;
    ngot = 0;
}

/* ---- packet builder -------------------------------------------------- */
static uint8_t pk[1 << 20];
static size_t npk; /* quadwords */
static void qw(uint64_t lo, uint64_t hi) { /* appends one quadword */
    for (int i = 0; i < 8; ++i) { pk[16 * npk + (size_t)i] = (uint8_t)(lo >> (8 * i)); pk[16 * npk + 8 + (size_t)i] = (uint8_t)(hi >> (8 * i)); }
    ++npk;
}
static uint64_t tag(uint32_t nloop, int eop, int pre, uint32_t prim, uint32_t flg, uint32_t nreg) {
    return (uint64_t)nloop | (uint64_t)eop << 15 | (uint64_t)pre << 46 | (uint64_t)prim << 47 | (uint64_t)flg << 58 |
           (uint64_t)nreg << 60;
}
static void ad(uint32_t reg, uint64_t v) { qw(v, reg); }
static void feed(void) { size_t done = 0; while (done < npk) done += ps2_gs_gif(&gs, pk + 16 * done, npk - done); }

/* ---- local memory layout ---------------------------------------------- */
static void layout(void) {
    /* first column of block 0: pixels 0,1 then 2,3 on the next line... */
    CHECK_EQ(ps2_gs_addr32(0, 1, 0, 0), 0);
    CHECK_EQ(ps2_gs_addr32(0, 1, 1, 0), 1);
    CHECK_EQ(ps2_gs_addr32(0, 1, 0, 1), 2);
    CHECK_EQ(ps2_gs_addr32(0, 1, 2, 0), 4);
    CHECK_EQ(ps2_gs_addr32(0, 1, 7, 1), 15);
    CHECK_EQ(ps2_gs_addr32(0, 1, 0, 2), 16);     /* column 1 */
    CHECK_EQ(ps2_gs_addr32(0, 1, 8, 0), 64);     /* block 1 */
    CHECK_EQ(ps2_gs_addr32(0, 1, 16, 0), 4 * 64);/* block 4 */
    CHECK_EQ(ps2_gs_addr32(0, 1, 0, 8), 2 * 64); /* block 2 */
    CHECK_EQ(ps2_gs_addr32(0, 1, 32, 0), 16 * 64);
    CHECK_EQ(ps2_gs_addr32(0, 1, 63, 31), 31 * 64 + 3 * 16 + 15);
    CHECK_EQ(ps2_gs_addr32(0, 1, 64, 0), 2048);  /* next page to the right */
    CHECK_EQ(ps2_gs_addr32(0, 10, 0, 32), 10 * 2048);
    CHECK_EQ(ps2_gs_addr32(3, 1, 0, 0), 3 * 64); /* base pointer in blocks */
    /* one page is a bijection onto its 2048 words */
    static uint8_t seen[2048];
    memset(seen, 0, sizeof seen);
    int dup = 0;
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 0; x < 64; ++x) {
            uint32_t w = ps2_gs_addr32(0, 1, x, y);
            if (w >= 2048 || seen[w]++) dup = 1;
        }
    CHECK(!dup);
    CHECK_EQ(ps2_gs_addr32(0, 1, 0, 2048 - 1) < PS2_GS_VRAM_WORDS, 1); /* wraps inside local memory */
}

static uint32_t pattern(uint32_t x, uint32_t y) { return (x * 2654435761u) ^ (y * 40503u) ^ 0x5a000000u; }

/* ---- other storage formats (milestone 5.3) ------------------------------
 * Expected word/bit positions below are derived by hand from the block and
 * column tables quoted in GS_PHASE5.md (milestone 5.3), not from the code. */
static uint32_t where_word, where_shift; /* first word / bit changed by a write */
static void where(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) {
    memset(vram, 0, 64 * 1024);
    ps2_gs_write_pixel(vram, psm, bp, bw, x, y, 0xffffffffu);
    where_word = where_shift = 0xffffffffu;
    for (uint32_t i = 0; i < 64 * 1024 / 4; ++i)
        if (vram[i]) { where_word = i; where_shift = (uint32_t)__builtin_ctz(vram[i]); return; }
}
#define WHERE(psm, bw, x, y, word, shift) do { where(psm, 0, bw, x, y); CHECK_EQ(where_word, word); CHECK_EQ(where_shift, shift); } while (0)

static void formats(void) {
    static const struct { uint32_t psm, bw, pw, ph, bits; } f[] = {
        {PS2_PSMCT32, 1, 64, 32, 32}, {PS2_PSMZ32, 1, 64, 32, 32}, {PS2_PSMCT16, 1, 64, 64, 16},
        {PS2_PSMCT16S, 1, 64, 64, 16}, {PS2_PSMZ16, 1, 64, 64, 16}, {PS2_PSMZ16S, 1, 64, 64, 16},
        {PS2_PSMT8, 2, 128, 64, 8}, {PS2_PSMT4, 2, 128, 128, 4},
    };
    /* one page of each full-field format is a bijection onto its 8 KiB:
     * all-ones fill sets exactly the 2048 words, distinct values read back */
    for (size_t k = 0; k < sizeof f / sizeof f[0]; ++k) {
        memset(vram, 0, 16 * 1024);
        for (uint32_t y = 0; y < f[k].ph; ++y)
            for (uint32_t x = 0; x < f[k].pw; ++x) ps2_gs_write_pixel(vram, f[k].psm, 0, f[k].bw, x, y, 0xffffffffu);
        int ok = 1;
        for (uint32_t i = 0; i < 4096; ++i) ok &= vram[i] == (i < 2048 ? 0xffffffffu : 0u);
        uint32_t mask = f[k].bits == 32 ? 0xffffffffu : (1u << f[k].bits) - 1;
        for (uint32_t y = 0; y < f[k].ph; ++y)
            for (uint32_t x = 0; x < f[k].pw; ++x) ps2_gs_write_pixel(vram, f[k].psm, 0, f[k].bw, x, y, (y * f[k].pw + x) * 2654435761u);
        for (uint32_t y = 0; y < f[k].ph; ++y)
            for (uint32_t x = 0; x < f[k].pw; ++x)
                ok &= ps2_gs_read_pixel(vram, f[k].psm, 0, f[k].bw, x, y) == (((y * f[k].pw + x) * 2654435761u) & mask);
        if (!ok) printf("format %#x: page is not a bijection\n", f[k].psm);
        CHECK(ok);
        CHECK_EQ(ps2_gs_psm_bits(f[k].psm), f[k].bits);
    }
    /* positions from the tables */
    WHERE(PS2_PSMZ32, 1, 0, 0, 24 * 64, 0);           /* Z32 block table starts at block 24 */
    WHERE(PS2_PSMZ32, 1, 32, 0, 8 * 64, 0);
    WHERE(PS2_PSMCT16, 1, 1, 0, 1, 0);                /* column16[0][1] = 2: word 1, low half */
    WHERE(PS2_PSMCT16, 1, 8, 0, 0, 16);               /* column16[0][8] = 1: word 0, high half */
    WHERE(PS2_PSMCT16, 1, 0, 1, 2, 0);                /* column16[1][0] = 4 */
    WHERE(PS2_PSMCT16, 1, 0, 2, 16, 0);               /* column 1: halfword 32 */
    WHERE(PS2_PSMCT16, 1, 16, 0, 2 * 64, 0);          /* block16[0][1] = 2 */
    WHERE(PS2_PSMCT16, 1, 0, 8, 1 * 64, 0);           /* block16[1][0] = 1 */
    WHERE(PS2_PSMCT16, 1, 0, 64, 2048, 0);            /* next page down (bw 1) */
    WHERE(PS2_PSMCT16S, 1, 32, 0, 16 * 64, 0);        /* block16s[0][2] = 16 */
    WHERE(PS2_PSMZ16, 1, 0, 0, 24 * 64, 0);
    WHERE(PS2_PSMZ16S, 1, 16, 0, 26 * 64, 0);
    WHERE(PS2_PSMT8, 2, 1, 0, 1, 0);                  /* column8[0][1] = 4 */
    WHERE(PS2_PSMT8, 2, 0, 2, 8, 8);                  /* column8[2][0] = 33 */
    WHERE(PS2_PSMT8, 2, 0, 4, 16 + 8, 0);             /* column 1, column8[4][0] = 32 */
    WHERE(PS2_PSMT8, 2, 16, 0, 1 * 64, 0);            /* block32[0][1] = 1 */
    WHERE(PS2_PSMT8, 2, 128, 0, 2048, 0);             /* next page right */
    WHERE(PS2_PSMT8, 4, 0, 64, 2 * 2048, 0);          /* bw 4 = 2 pages of 128 per row */
    WHERE(PS2_PSMT4, 2, 1, 0, 1, 0);                  /* column4[0][1] = 8 */
    WHERE(PS2_PSMT4, 2, 0, 2, 8, 4);                  /* column4[2][0] = 65 */
    WHERE(PS2_PSMT4, 2, 32, 0, 2 * 64, 0);            /* block16[0][1] = 2 */
    WHERE(PS2_PSMT4, 2, 0, 128, 2048, 0);
    WHERE(PS2_PSMT8H, 1, 1, 0, 1, 24);
    WHERE(PS2_PSMT4HL, 1, 0, 1, 2, 24);
    WHERE(PS2_PSMT4HH, 1, 0, 0, 0, 28);
    /* partial-field formats leave the other bits of the word alone */
    memset(vram, 0, 4096);
    vram[0] = 0x12345678u;
    ps2_gs_write_pixel(vram, PS2_PSMT8H, 0, 1, 0, 0, 0xab);
    CHECK_EQ(vram[0], 0xab345678u);
    ps2_gs_write_pixel(vram, PS2_PSMT4HL, 0, 1, 0, 0, 0xc);
    CHECK_EQ(vram[0], 0xac345678u);
    ps2_gs_write_pixel(vram, PS2_PSMT4HH, 0, 1, 0, 0, 0x5);
    CHECK_EQ(vram[0], 0x5c345678u);
    CHECK_EQ(ps2_gs_read_pixel(vram, PS2_PSMT4HH, 0, 1, 0, 0), 5);
    ps2_gs_write_pixel(vram, PS2_PSMZ24, 0, 1, 0, 0, 0xffffffffu);
    CHECK_EQ(vram[24 * 64], 0x00ffffffu);
    CHECK_EQ(ps2_gs_psm_valid(0x03), 0);
    CHECK_EQ(ps2_gs_read_pixel(vram, 0x03, 0, 1, 0, 0), 0);
    CHECK_EQ(ps2_gs_psm_bits(0x03), 0);

    /* host -> local in every format: a bit stream, pixel i in bits
     * [i*bpp, (i+1)*bpp), little-endian; read back with read_pixel */
    static const uint32_t all[] = {PS2_PSMCT32, PS2_PSMCT24, PS2_PSMCT16, PS2_PSMCT16S, PS2_PSMT8, PS2_PSMT4,
                                   PS2_PSMT8H, PS2_PSMT4HL, PS2_PSMT4HH, PS2_PSMZ32, PS2_PSMZ24, PS2_PSMZ16, PS2_PSMZ16S};
    for (size_t k = 0; k < sizeof all / sizeof all[0]; ++k) {
        uint32_t psm = all[k], bpp = ps2_gs_psm_bits(psm), w = 32, h = 10, n = w * h; /* n * bpp multiple of 128 */
        reset();
        npk = 0;
        qw(tag(4, 0, 0, 0, 0, 1), 0xe);
        ad(PS2_GS_BITBLTBUF, (uint64_t)64 << 32 | (uint64_t)2 << 48 | (uint64_t)psm << 56);
        ad(PS2_GS_TRXPOS, (uint64_t)5 << 32 | (uint64_t)3 << 48);
        ad(PS2_GS_TRXREG, w | (uint64_t)h << 32);
        ad(PS2_GS_TRXDIR, 0);
        uint32_t nq = n * bpp / 128;
        qw(tag(nq, 1, 0, 0, 2, 0), 0);
        static uint8_t bytes[32 * 10 * 4];
        memset(bytes, 0, sizeof bytes);
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t v = pattern(i % w, i / w);
            for (uint32_t b = 0; b < bpp; ++b)
                if (v >> b & 1) bytes[(i * bpp + b) / 8] |= (uint8_t)(1u << ((i * bpp + b) % 8));
        }
        for (uint32_t q = 0; q < nq; ++q) {
            uint64_t lo = 0, hi = 0;
            for (int i = 0; i < 8; ++i) { lo |= (uint64_t)bytes[16 * q + (uint32_t)i] << (8 * i); hi |= (uint64_t)bytes[16 * q + 8 + (uint32_t)i] << (8 * i); }
            qw(lo, hi);
        }
        feed();
        uint32_t mask = bpp == 32 ? 0xffffffffu : (1u << bpp) - 1;
        int ok = gs.trx_active == 0;
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) ok &= ps2_gs_read_pixel(vram, psm, 64, 2, 5 + x, 3 + y) == (pattern(x, y) & mask);
        uint32_t nonzero = 0;
        for (uint32_t i = 0; i < PS2_GS_VRAM_WORDS; ++i) nonzero += vram[i] != 0;
        ok &= nonzero <= n; /* nothing written outside the rectangle (at most one word per pixel) */
        if (!ok) printf("format %#x: host -> local mismatch\n", psm);
        CHECK(ok);
        CHECK_EQ(gs.unsupported[PS2_GSU_PSM], 0);
    }
    /* PSMT4 by hand: the low nibble of a byte is the first pixel */
    reset();
    npk = 0;
    qw(tag(4, 0, 0, 0, 0, 1), 0xe);
    ad(PS2_GS_BITBLTBUF, (uint64_t)2 << 48 | (uint64_t)PS2_PSMT4 << 56);
    ad(PS2_GS_TRXPOS, 0);
    ad(PS2_GS_TRXREG, 32 | (uint64_t)1 << 32);
    ad(PS2_GS_TRXDIR, 0);
    qw(tag(1, 1, 0, 0, 2, 0), 0);
    qw(0x87654321u, 0);
    feed();
    for (uint32_t x = 0; x < 8; ++x) CHECK_EQ(ps2_gs_read_pixel(vram, PS2_PSMT4, 0, 2, x, 0), x + 1);
    CHECK_EQ(ps2_gs_read_pixel(vram, PS2_PSMT4, 0, 2, 8, 0), 0);

    /* local -> local in PSMT8 (different buffer widths) */
    for (uint32_t y = 0; y < 20; ++y)
        for (uint32_t x = 0; x < 40; ++x) ps2_gs_write_pixel(vram, PS2_PSMT8, 512, 4, 100 + x, 50 + y, pattern(x, y));
    npk = 0;
    qw(tag(4, 1, 0, 0, 0, 1), 0xe);
    ad(PS2_GS_BITBLTBUF, 512 | (uint64_t)4 << 16 | (uint64_t)PS2_PSMT8 << 24 | (uint64_t)1024 << 32 | (uint64_t)2 << 48 |
                             (uint64_t)PS2_PSMT8 << 56);
    ad(PS2_GS_TRXPOS, 100 | (uint64_t)50 << 16 | (uint64_t)3 << 32 | (uint64_t)7 << 48);
    ad(PS2_GS_TRXREG, 40 | (uint64_t)20 << 32);
    ad(PS2_GS_TRXDIR, 2);
    feed();
    int ok = 1;
    for (uint32_t y = 0; y < 20; ++y)
        for (uint32_t x = 0; x < 40; ++x) ok &= ps2_gs_read_pixel(vram, PS2_PSMT8, 1024, 2, 3 + x, 7 + y) == (pattern(x, y) & 0xff);
    CHECK(ok);
    /* different source and destination formats are not modelled */
    ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)PS2_PSMT8 << 24 | (uint64_t)PS2_PSMT4 << 56);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 2);
    CHECK_EQ(gs.unsupported[PS2_GSU_PSM], 1);

    /* PCRTC read-out of a PSMCT16 buffer: 5 bits per channel, << 3 */
    reset();
    ps2_gs_write_pixel(vram, PS2_PSMCT16, 0, 1, 0, 0, 0x801fu);               /* R 31, A 1 */
    ps2_gs_write_pixel(vram, PS2_PSMCT16, 0, 1, 1, 0, 1u << 5 | 2u << 10);     /* G 1, B 2 */
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, 1u << 9 | PS2_PSMCT16 << 15);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)1 << 32); /* DW 1: 2 pixels wide, MAGH 0, 1 line */
    uint8_t img[2 * 4];
    uint32_t dw, dh;
    CHECK_EQ(ps2_gs_display(&gs, img, 2, &dw, &dh), 1);
    CHECK_EQ(dw, 2);
    CHECK_EQ(dh, 1);
    CHECK_EQ(img[0], 248); CHECK_EQ(img[1], 0); CHECK_EQ(img[2], 0); CHECK_EQ(img[3], 255);
    CHECK_EQ(img[4], 0); CHECK_EQ(img[5], 8); CHECK_EQ(img[6], 16);
}

/* ---- CLUT (milestone 5.3) -------------------------------------------- */
static int flushes;
static void count_flush(void* u) { (void)u; ++flushes; }
static uint64_t tex0(uint32_t psm, uint32_t cbp, uint32_t cpsm, uint32_t csm, uint32_t csa, uint32_t cld) {
    return (uint64_t)psm << 20 | (uint64_t)cbp << 37 | (uint64_t)cpsm << 51 | (uint64_t)csm << 55 | (uint64_t)csa << 56 |
           (uint64_t)cld << 61;
}
static void clut(void) {
    reset();
    gs.flush = count_flush;
    flushes = 0;
    /* PSMCT32 CLUT of 16x16 at block 64: pixel (x, y) holds 0xAA000000 | y << 8 | x */
    for (uint32_t y = 0; y < 16; ++y)
        for (uint32_t x = 0; x < 16; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, 64, 1, x, y, 0xaa000000u | y << 8 | x);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMT8, 64, 0, 0, 0, 1));
    CHECK_EQ(gs.clut_loads, 1);
    CHECK_EQ(flushes, 1);
    uint64_t t = gs.reg[PS2_GS_TEX0_1];
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 0), 0xaa000000u);
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 7), 0xaa000007u);
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 8), 0xaa000100u);  /* bits 3, 4 exchanged: (0, 1) */
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 16), 0xaa000008u); /* (8, 0) */
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 24), 0xaa000108u); /* (8, 1) */
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 32), 0xaa000200u); /* (0, 2) */
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 255), 0xaa000f0fu);
    CHECK_EQ(gs.clut[8], 0x0100);                          /* low halves at 0..255 */
    CHECK_EQ(gs.clut[256 + 8], 0xaa00);                    /* high halves at 256..511 */
    /* CLD: 0 no load; 2 records CBP0; 4 reloads only if CBP differs */
    vram[ps2_gs_word(PS2_PSMCT32, 64, 1, 0, 0)] = 0x12345678u;
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMT8, 64, 0, 0, 0, 0));
    CHECK_EQ(gs.clut_loads, 1);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMT8, 64, 0, 0, 0, 2));
    CHECK_EQ(gs.clut_loads, 2);
    CHECK_EQ(gs.cbp0, 64);
    CHECK_EQ(ps2_gs_clut_entry(&gs, gs.reg[PS2_GS_TEX0_1], 0), 0x12345678u);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMT8, 64, 0, 0, 0, 4));
    CHECK_EQ(gs.clut_loads, 2);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMT8, 65, 0, 0, 0, 4));
    CHECK_EQ(gs.clut_loads, 3);
    CHECK_EQ(gs.cbp0, 65);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMT8, 65, 0, 0, 0, 5)); /* CBP1 is still 0: load */
    CHECK_EQ(gs.clut_loads, 4);
    CHECK_EQ(gs.cbp1, 65);
    /* a non-indexed texture never loads */
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMCT32, 64, 0, 0, 0, 1));
    CHECK_EQ(gs.clut_loads, 4);
    /* PSMT4 with a PSMCT16 CLUT of 8x2 at block 96, CSA 2: entries 32..47 */
    for (uint32_t y = 0; y < 2; ++y)
        for (uint32_t x = 0; x < 8; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT16, 96, 1, x, y, 0x7000u | y << 4 | x);
    ps2_gs_write(&gs, PS2_GS_TEX0_2, tex0(PS2_PSMT4, 96, 2, 0, 2, 1));
    CHECK_EQ(gs.clut_loads, 5);
    t = gs.reg[PS2_GS_TEX0_2];
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 0), 0x7000u);
    CHECK_EQ(ps2_gs_clut_entry(&gs, t, 9), 0x7011u);
    CHECK_EQ(gs.clut[32 + 9], 0x7011u);
    /* TEX2 replaces the PSM / CLUT fields of TEX0 of its context */
    ps2_gs_write(&gs, PS2_GS_TEX0_1, 0x3fffu | tex0(PS2_PSMCT32, 0, 0, 0, 0, 0)); /* TBP0 = 0x3fff */
    ps2_gs_write(&gs, PS2_GS_TEX2_1, tex0(PS2_PSMT4, 96, 2, 0, 0, 1));
    CHECK_EQ(gs.reg[PS2_GS_TEX0_1] & 0x3fffu, 0x3fffu);
    CHECK_EQ(gs.reg[PS2_GS_TEX0_1] >> 20 & 0x3f, PS2_PSMT4);
    CHECK_EQ(gs.clut_loads, 6);
    CHECK_EQ(gs.clut[0], 0x7000u);
    /* CSM2 and reserved CLD are counted, CLUT unchanged */
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMT4, 64, 0, 1, 0, 1));
    CHECK_EQ(gs.unsupported[PS2_GSU_CSM2], 1);
    ps2_gs_write(&gs, PS2_GS_TEX0_1, tex0(PS2_PSMT4, 64, 0, 0, 0, 6));
    CHECK_EQ(gs.unsupported[PS2_GSU_CLD], 1);
    CHECK_EQ(gs.clut_loads, 6);
    gs.flush = NULL;
}

/* ---- transfers ---------------------------------------------------------- */

/* Host -> local fast path (DEC-042, PSMCT32 / PSMT8 / PSMT4): random
 * rectangles, positions (wrapping at 2048), buffer bases (wrapping at the
 * end of local memory) and widths (odd ones too), over random memory,
 * compared word for word with the same pixels written by
 * ps2_gs_write_pixel. Data is fed one quadword per call half of the time.
 * From 600 on (DEC-183): on whole columns, as the game's textures, fed in
 * pieces of any size. */
static uint64_t trng = 0x0123456789abcdefull;
static uint32_t trnd(void) { trng ^= trng << 13; trng ^= trng >> 7; trng ^= trng << 17; return (uint32_t)(trng >> 32); }
static void transfers_fast(void) {
    static const uint32_t psms[3] = {PS2_PSMCT32, PS2_PSMT8, PS2_PSMT4}, bpps[3] = {32, 8, 4};
    uint32_t* ref = malloc(PS2_GS_VRAM_BYTES);
    static uint8_t data[80 * 40 * 4 + 16];
    int bad_cases = 0, cases = 0;
    if (!ref) { CHECK(0); return; }
    for (int it = 0; it < 3000; ++it) {
        int k = it % 3;
        const int columns = it >= 600;
        uint32_t psm = psms[k], bpp = bpps[k];
        uint32_t bp = (it % 7 == 0) ? 16384u - 1u - trnd() % 64u : trnd() % 16384u, bw = 1u + trnd() % 20u;
        uint32_t dx = (it % 5 == 0) ? 2048u - 1u - trnd() % 40u : trnd() % 300u, dy = (it % 6 == 0) ? 2048u - 1u - trnd() % 20u : trnd() % 300u;
        uint32_t w = 1u + trnd() % 80u, h = 1u + trnd() % 40u;
        if (columns) {
            bw = (dx & 1u) ? 2u + 2u * (trnd() % 6u) : bw;
            dx = trnd() % 8u * 32u + (it % 8 == 0 ? 8u : 0u);
            dy = trnd() % 80u * 4u + (it % 11 == 0 ? trnd() % 4u : 0u);
            w = it % 4 == 0 ? w : 8u + trnd() % 10u * 8u;
        }
        if (bpp == 4 && (w * h) & 1u) ++w; /* whole bytes */
        uint32_t npx = w * h, nbytes = npx * bpp / 8u, nqw = (nbytes + 15u) / 16u;
        for (uint32_t i = 0; i < nqw * 16u; ++i) data[i] = (uint8_t)trnd();
        reset();
        for (uint32_t i = 0; i < PS2_GS_VRAM_WORDS; ++i) vram[i] = trnd();
        memcpy(ref, vram, PS2_GS_VRAM_BYTES);
        for (uint32_t i = 0; i < npx; ++i) {
            uint32_t v = bpp == 32 ? (uint32_t)data[4 * i] | (uint32_t)data[4 * i + 1] << 8 | (uint32_t)data[4 * i + 2] << 16 | (uint32_t)data[4 * i + 3] << 24
                       : bpp == 8 ? data[i] : (data[i / 2] >> (4u * (i & 1u))) & 15u;
            ps2_gs_write_pixel(ref, psm, bp, bw, dx + i % w, dy + i / w, v);
        }
        npk = 0;
        qw(tag(4, 0, 0, 0, 0, 1), 0xe);
        ad(PS2_GS_BITBLTBUF, (uint64_t)bp << 32 | (uint64_t)bw << 48 | (uint64_t)psm << 56);
        ad(PS2_GS_TRXPOS, (uint64_t)dx << 32 | (uint64_t)dy << 48);
        ad(PS2_GS_TRXREG, w | (uint64_t)h << 32);
        ad(PS2_GS_TRXDIR, 0);
        qw(tag(nqw, 1, 0, 0, 2, 0), 0);
        size_t head = npk;
        for (uint32_t q = 0; q < nqw; ++q) {
            uint64_t lo = 0, hi = 0;
            for (int b = 0; b < 8; ++b) { lo |= (uint64_t)data[16 * q + (uint32_t)b] << (8 * b); hi |= (uint64_t)data[16 * q + 8 + (uint32_t)b] << (8 * b); }
            qw(lo, hi);
        }
        if (it & 1) feed();
        else {
            size_t done = 0;
            while (done < head) done += ps2_gs_gif(&gs, pk + 16 * done, head - done);
            for (size_t q = head; q < npk;) {
                size_t c = columns ? 1u + trnd() % 90u : 1u;
                if (c > npk - q) c = npk - q;
                ps2_gs_gif(&gs, pk + 16 * q, c);
                q += c;
            }
        }
        ++cases;
        if (memcmp(ref, vram, PS2_GS_VRAM_BYTES) != 0 || gs.trx_active) {
            if (!bad_cases) printf("  fast transfer psm %02x bp %u bw %u at (%u, %u) %ux%u differs\n", psm, bp, bw, dx, dy, w, h);
            ++bad_cases;
        }
    }
    CHECK_EQ(bad_cases, 0);
    printf("  host -> local transfers (CT32, T8, T4): %d random cases identical to ps2_gs_write_pixel\n", cases);
    free(ref);
}

/* local -> host (TRXDIR = 1, DEC-050): host data written by a host -> local
 * transfer reads back identical (same pixel order and packing, every PSM,
 * read in pieces of random size), the padding of the last quadword is 0, and
 * an explicit CT32 case fixes the order against ps2_gs_write_pixel. */
static void read_rect(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t sx, uint32_t sy, uint32_t w, uint32_t h) {
    npk = 0;
    qw(tag(4, 1, 0, 0, 0, 1), 0xe);
    ad(PS2_GS_BITBLTBUF, (uint64_t)bp | (uint64_t)bw << 16 | (uint64_t)psm << 24);
    ad(PS2_GS_TRXPOS, (uint64_t)sx | (uint64_t)sy << 16);
    ad(PS2_GS_TRXREG, w | (uint64_t)h << 32);
    ad(PS2_GS_TRXDIR, 1);
    feed();
}
static int first_diff(const uint8_t* a, const uint8_t* b, uint32_t n) { for (uint32_t i = 0; i < n; ++i) if (a[i] != b[i]) return (int)i; return -1; }
static void transfers_read(void) {
    static const uint32_t psms[9] = {PS2_PSMCT32, PS2_PSMCT24, PS2_PSMCT16, PS2_PSMCT16S, PS2_PSMT8, PS2_PSMT4, PS2_PSMZ32, PS2_PSMZ24, PS2_PSMZ16};
    static uint8_t data[64 * 32 * 4 + 32], back[64 * 32 * 4 + 64];
    int bad = 0, cases = 0;
    for (int it = 0; it < 270; ++it) {
        uint32_t psm = psms[it % 9], bpp = ps2_gs_psm_bits(psm);
        uint32_t bp = trnd() % 16000u, bw = (it % 3 == 0) ? 32u + trnd() % 32u : 1u + trnd() % 16u;
        uint32_t x = (it % 4 == 0) ? 2048u - 1u - trnd() % 30u : trnd() % 300u, y = trnd() % 300u;
        uint32_t w = 1u + trnd() % 64u, h = 1u + trnd() % 32u;
        uint32_t nbits = w * h * bpp, nbytes = (nbits + 7u) / 8u, nqw = (nbits + 127u) / 128u;
        memset(data, 0, sizeof data);
        for (uint32_t i = 0; i < nbytes; ++i) data[i] = (uint8_t)trnd();
        if (nbits & 7u) data[nbytes - 1] &= (uint8_t)((1u << (nbits & 7u)) - 1u);
        reset();
        for (uint32_t i = 0; i < PS2_GS_VRAM_WORDS; ++i) vram[i] = trnd();
        npk = 0;
        qw(tag(4, 0, 0, 0, 0, 1), 0xe);
        ad(PS2_GS_BITBLTBUF, (uint64_t)bp << 32 | (uint64_t)bw << 48 | (uint64_t)psm << 56);
        ad(PS2_GS_TRXPOS, (uint64_t)x << 32 | (uint64_t)y << 48);
        ad(PS2_GS_TRXREG, w | (uint64_t)h << 32);
        ad(PS2_GS_TRXDIR, 0);
        qw(tag(nqw, 1, 0, 0, 2, 0), 0);
        for (uint32_t q = 0; q < nqw; ++q) {
            uint64_t lo = 0, hi = 0;
            for (int b = 0; b < 8; ++b) { lo |= (uint64_t)data[16 * q + (uint32_t)b] << (8 * b); hi |= (uint64_t)data[16 * q + 8 + (uint32_t)b] << (8 * b); }
            qw(lo, hi);
        }
        feed();
        read_rect(psm, bp, bw, x, y, w, h);
        memset(back, 0xcc, sizeof back);
        size_t nread = 0;
        while (nread < nqw + 2) {
            size_t ask = 1u + trnd() % 5u, n = ps2_gs_trx_read(&gs, back + 16 * nread, ask);
            if (n == 0) break;
            if (n > ask) { ++bad; break; }
            nread += n;
        }
        ++cases;
        if (nread != nqw || memcmp(back, data, 16u * nqw) != 0 || gs.trx_read || gs.trx_read_pixels != (uint64_t)w * h || back[16 * nqw] != 0xcc) {
            if (!bad) printf("  local -> host psm %02x bp %u bw %u at (%u, %u) %ux%u: %zu of %u quadwords, differs (pixels %llu, active %d, first diff %d)\n", psm, bp, bw, x, y, w, h, nread, nqw,
                             (unsigned long long)gs.trx_read_pixels, gs.trx_active, first_diff(back, data, 16u * nqw));
            ++bad;
        }
    }
    CHECK_EQ(bad, 0);
    printf("  local -> host transfers (9 PSMs): %d random cases read back identical\n", cases);

    /* explicit order: CT32 2x2 at (5, 7), buffer width 64 at block 0 */
    reset();
    memset(vram, 0, PS2_GS_VRAM_BYTES);
    ps2_gs_write_pixel(vram, PS2_PSMCT32, 0, 1, 5, 7, 0x11111111u);
    ps2_gs_write_pixel(vram, PS2_PSMCT32, 0, 1, 6, 7, 0x22222222u);
    ps2_gs_write_pixel(vram, PS2_PSMCT32, 0, 1, 5, 8, 0x33333333u);
    ps2_gs_write_pixel(vram, PS2_PSMCT32, 0, 1, 6, 8, 0x44444444u);
    uint8_t q[32];
    CHECK_EQ(ps2_gs_trx_read(&gs, q, 1), 0);                      /* no read in progress */
    read_rect(PS2_PSMCT32, 0, 1, 5, 7, 2, 2);
    CHECK(gs.trx_read);
    CHECK_EQ(gs.trx_active, 0);
    CHECK_EQ(ps2_gs_trx_read(&gs, q, 2), 1);
    CHECK_EQ(q[0], 0x11); CHECK_EQ(q[4], 0x22); CHECK_EQ(q[8], 0x33); CHECK_EQ(q[15], 0x44);
    CHECK_EQ(gs.trx_read, 0);
    CHECK_EQ(gs.unsupported[PS2_GSU_TRX_DIR], 0);
    /* 3x1 CT32: 12 bytes then 4 bytes of zero padding */
    read_rect(PS2_PSMCT32, 0, 1, 5, 7, 3, 1);
    memset(q, 0xcc, sizeof q);
    CHECK_EQ(ps2_gs_trx_read(&gs, q, 2), 1);
    CHECK_EQ(q[12], 0); CHECK_EQ(q[15], 0); CHECK_EQ(q[16], 0xcc);
    /* CSR RESET stops a read; TRXDIR 3 stops it; an undefined PSM is refused */
    read_rect(PS2_PSMCT32, 0, 1, 5, 7, 2, 2);
    ps2_gs_csr_stream(&gs, 0x200u);
    CHECK_EQ(ps2_gs_trx_read(&gs, q, 1), 0);
    read_rect(PS2_PSMCT32, 0, 1, 5, 7, 2, 2);
    npk = 0; qw(tag(1, 1, 0, 0, 0, 1), 0xe); ad(PS2_GS_TRXDIR, 3); feed();
    CHECK_EQ(gs.trx_read, 0);
    read_rect(0x07, 0, 1, 5, 7, 2, 2);
    CHECK_EQ(gs.trx_read, 0);
    CHECK_EQ(gs.unsupported[PS2_GSU_PSM], 1);
    read_rect(PS2_PSMCT32, 0, 1, 2040, 7, 16, 1);                 /* past 2048: counted, wraps */
    CHECK_EQ(gs.unsupported[PS2_GSU_TRX_RANGE], 1);
    CHECK(gs.trx_read);
    read_rect(PS2_PSMCT32, 0, 1, 5, 7, 0, 2);                     /* empty rectangle: nothing */
    CHECK_EQ(gs.trx_read, 0);
}

static void transfers(void) {
    /* host -> local, PSMCT32: 20x6 rectangle at (70, 33) in a 128-wide buffer at block 96 */
    reset();
    npk = 0;
    qw(tag(4, 0, 0, 0, 0, 1), 0xe);
    ad(PS2_GS_BITBLTBUF, (uint64_t)96 << 32 | (uint64_t)2 << 48 | (uint64_t)PS2_PSMCT32 << 56);
    ad(PS2_GS_TRXPOS, (uint64_t)70 << 32 | (uint64_t)33 << 48);
    ad(PS2_GS_TRXREG, 20 | (uint64_t)6 << 32);
    ad(PS2_GS_TRXDIR, 0);
    uint32_t n = 20 * 6;
    qw(tag(n / 4, 1, 0, 0, 2, 0), 0);
    for (uint32_t i = 0; i < n; i += 4) {
        uint32_t p[4];
        for (int k = 0; k < 4; ++k) p[k] = pattern((i + (uint32_t)k) % 20, (i + (uint32_t)k) / 20);
        qw(p[0] | (uint64_t)p[1] << 32, p[2] | (uint64_t)p[3] << 32);
    }
    feed();
    int bad = 0;
    for (uint32_t y = 0; y < 6; ++y)
        for (uint32_t x = 0; x < 20; ++x)
            if (vram[ps2_gs_addr32(96, 2, 70 + x, 33 + y)] != pattern(x, y)) bad = 1;
    CHECK(!bad);
    CHECK_EQ(gs.trx_active, 0);
    CHECK_EQ(gs.packets, 1);
    uint32_t nonzero = 0;
    for (uint32_t i = 0; i < PS2_GS_VRAM_WORDS; ++i) nonzero += vram[i] != 0;
    CHECK_EQ(nonzero, n); /* nothing written outside the rectangle */

    /* local -> local copy of that rectangle to (0, 0) of a buffer at block 0 */
    npk = 0;
    qw(tag(4, 1, 0, 0, 0, 1), 0xe);
    ad(PS2_GS_BITBLTBUF, 96 | (uint64_t)2 << 16 | (uint64_t)0 << 32 | (uint64_t)1 << 48);
    ad(PS2_GS_TRXPOS, 70 | (uint64_t)33 << 16);
    ad(PS2_GS_TRXREG, 20 | (uint64_t)6 << 32);
    ad(PS2_GS_TRXDIR, 2);
    feed();
    bad = 0;
    for (uint32_t y = 0; y < 6; ++y)
        for (uint32_t x = 0; x < 20; ++x)
            if (vram[ps2_gs_addr32(0, 1, x, y)] != pattern(x, y)) bad = 1;
    CHECK(!bad);

    /* PSMCT24: 3 bytes per pixel, bits 24..31 of local memory preserved */
    reset();
    for (uint32_t x = 0; x < 16; ++x) vram[ps2_gs_addr32(0, 1, x, 0)] = 0xab000000u;
    npk = 0;
    qw(tag(4, 0, 0, 0, 0, 1), 0xe);
    ad(PS2_GS_BITBLTBUF, (uint64_t)1 << 48 | (uint64_t)PS2_PSMCT24 << 56);
    ad(PS2_GS_TRXPOS, 0);
    ad(PS2_GS_TRXREG, 16 | (uint64_t)1 << 32);
    ad(PS2_GS_TRXDIR, 0);
    qw(tag(3, 1, 0, 0, 2, 0), 0); /* 16 pixels x 3 bytes = 48 bytes */
    uint8_t bytes[48];
    for (int i = 0; i < 48; ++i) bytes[i] = (uint8_t)(i * 7 + 1);
    for (int q = 0; q < 3; ++q) {
        uint64_t lo = 0, hi = 0;
        for (int i = 0; i < 8; ++i) { lo |= (uint64_t)bytes[16 * q + i] << (8 * i); hi |= (uint64_t)bytes[16 * q + 8 + i] << (8 * i); }
        qw(lo, hi);
    }
    feed();
    bad = 0;
    for (uint32_t x = 0; x < 16; ++x) {
        uint32_t e = 0xab000000u | bytes[3 * x] | (uint32_t)bytes[3 * x + 1] << 8 | (uint32_t)bytes[3 * x + 2] << 16;
        if (vram[ps2_gs_addr32(0, 1, x, 0)] != e) bad = 1;
    }
    CHECK(!bad);

    /* unsupported: local -> host, other PSM, image data with no transfer */
    reset();
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 1);                       /* local -> host of an empty rectangle */
    CHECK_EQ(gs.unsupported[PS2_GSU_TRX_DIR], 0);
    CHECK_EQ(gs.trx_read, 0);
    ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)0x03 << 56); /* undefined PSM */
    ps2_gs_write(&gs, PS2_GS_TRXREG, 1 | (uint64_t)1 << 32);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 0);
    CHECK_EQ(gs.unsupported[PS2_GSU_PSM], 1);
    npk = 0;
    qw(tag(1, 1, 0, 0, 2, 0), 0);
    qw(0x1111, 0x2222);
    feed();
    CHECK_EQ(gs.unsupported[PS2_GSU_IMAGE_IDLE], 1);
    for (uint32_t i = 0; i < 16; ++i) CHECK_EQ(vram[i], 0);
    /* HWREG carries image data too (two pixels per write) */
    ps2_gs_write(&gs, PS2_GS_BITBLTBUF, (uint64_t)1 << 48);
    ps2_gs_write(&gs, PS2_GS_TRXREG, 2 | (uint64_t)1 << 32);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 0);
    ps2_gs_write(&gs, PS2_GS_HWREG, 0x2222222211111111ull);
    CHECK_EQ(vram[0], 0x11111111u);
    CHECK_EQ(vram[1], 0x22222222u);
    CHECK_EQ(gs.trx_active, 0);
}

/* ---- PACKED conversions and vertex queue --------------------------------- */
static uint64_t xyz2_packed_lo(uint32_t x, uint32_t y) { return x | (uint64_t)y << 32; }

static void packed_and_queue(void) {
    reset();
    npk = 0;
    /* PRE writes PRIM = triangle | IIP; regs: ST, RGBAQ, XYZF2, then XYZ2 x 2 */
    qw(tag(1, 0, 1, 3 | 1u << 3, 0, 5), 0x55412);
    qw(0x3f800000ull | 0x40000000ull << 32, 0x3f000000ull);          /* ST: S=1.0 T=2.0 Q=0.5 */
    qw(0x10 | 0x20ull << 32, 0x30 | 0x40ull << 32);                   /* RGBAQ: 10 20 30 40 */
    qw(xyz2_packed_lo(0x1230, 0x4560), (uint64_t)0xabcdef << 4 | (uint64_t)0x7f << 36); /* XYZF2 z=abcdef f=7f */
    qw(xyz2_packed_lo(0x2000, 0x2000), 0x12345678);                   /* XYZ2 */
    qw(xyz2_packed_lo(0x3000, 0x1000), 0x9abcdef0);                   /* XYZ2: third vertex, kick */
    qw(tag(1, 1, 0, 0, 0, 1), 0xe);                                   /* A+D: UV */
    ad(PS2_GS_UV, 0x3fff | (uint64_t)0x1234 << 16);
    feed();
    CHECK_EQ(gs.reg[PS2_GS_PRIM], 3 | 1u << 3);
    CHECK_EQ(ngot, 1);
    if (ngot >= 1) {
        const Ps2GsPrim* p = &got[0];
        CHECK_EQ(p->type, 3);
        CHECK_EQ(p->attr, 1u << 3);
        CHECK_EQ(p->nverts, 3);
        CHECK_EQ(p->v[0].x, 0x1230);
        CHECK_EQ(p->v[0].y, 0x4560);
        CHECK_EQ(p->v[0].z, 0xabcdef);
        CHECK_EQ(p->v[0].f, 0x7f);
        CHECK_EQ(p->v[0].rgbaq_lo, 0x40302010u);
        CHECK_EQ(p->v[0].q, 0x3f000000u);
        CHECK_EQ(p->v[0].s, 0x3f800000u);
        CHECK_EQ(p->v[0].t, 0x40000000u);
        CHECK_EQ(p->v[1].z, 0x12345678u);
        CHECK_EQ(p->v[2].x, 0x3000);
        CHECK_EQ(p->v[2].z, 0x9abcdef0u);
    }
    CHECK_EQ(gs.cur.uv, 0x3fff | 0x1234u << 16);
    CHECK_EQ(gs.packets, 1);

    /* ADC bit: the PACKED XYZ2 becomes XYZ3 (vertex queued, no drawing) */
    reset();
    npk = 0;
    qw(tag(3, 1, 1, 3, 0, 1), 0x5);
    qw(0, 0);
    qw(0, 0);
    qw(0, (uint64_t)1 << 47);
    feed();
    CHECK_EQ(ngot, 0);
    CHECK_EQ(gs.queued, 0); /* the triangle was completed, just not drawn */

    /* strip / fan / line strip expansion */
    const uint32_t types[3] = {4, 5, 2};
    for (int t = 0; t < 3; ++t) {
        reset();
        ps2_gs_write(&gs, PS2_GS_PRIM, types[t]);
        for (uint32_t i = 0; i < 5; ++i) ps2_gs_write(&gs, PS2_GS_XYZ2, i);
        if (types[t] == 2) {
            CHECK_EQ(ngot, 4);
            for (int k = 0; k < 4 && k < ngot; ++k) {
                CHECK_EQ(got[k].type, 1);
                CHECK_EQ(got[k].v[0].x, (uint32_t)k);
                CHECK_EQ(got[k].v[1].x, (uint32_t)k + 1);
            }
        } else {
            CHECK_EQ(ngot, 3);
            for (int k = 0; k < 3 && k < ngot; ++k) {
                CHECK_EQ(got[k].type, 3);
                CHECK_EQ(got[k].v[0].x, types[t] == 4 ? (uint32_t)k : 0u);
                CHECK_EQ(got[k].v[1].x, (uint32_t)k + 1);
                CHECK_EQ(got[k].v[2].x, (uint32_t)k + 2);
            }
        }
    }
    /* sprite, line, point; XYZ3 completes without drawing; PRIM resets the queue */
    reset();
    ps2_gs_write(&gs, PS2_GS_PRIM, 6);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 1);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 2);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 3);
    ps2_gs_write(&gs, PS2_GS_XYZ3, 4);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 5);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 6);
    CHECK_EQ(ngot, 2);
    if (ngot == 2) { CHECK_EQ(got[0].v[1].x, 2); CHECK_EQ(got[1].v[0].x, 5); CHECK_EQ(got[1].type, 6); }
    reset();
    ps2_gs_write(&gs, PS2_GS_PRIM, 3);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 1);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 2);
    ps2_gs_write(&gs, PS2_GS_PRIM, 3);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 3);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 4);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 5);
    CHECK_EQ(ngot, 1);
    if (ngot) CHECK_EQ(got[0].v[0].x, 3);
    reset();
    ps2_gs_write(&gs, PS2_GS_PRIM, 0);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 9);
    ps2_gs_write(&gs, PS2_GS_XYZ3, 9);
    CHECK_EQ(ngot, 1);
    ps2_gs_write(&gs, PS2_GS_PRIM, 7);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 9);
    CHECK_EQ(gs.unsupported[PS2_GSU_PRIM7], 1);

    /* drawing context and PRMODECONT */
    reset();
    ps2_gs_write(&gs, PS2_GS_FRAME_1, 0x111);
    ps2_gs_write(&gs, PS2_GS_FRAME_2, 0x222);
    ps2_gs_write(&gs, PS2_GS_XYOFFSET_2, 0x8000);
    ps2_gs_write(&gs, PS2_GS_PRIM, 0 | 1u << 9); /* point, CTXT = 1 */
    ps2_gs_write(&gs, PS2_GS_XYZ2, 0);
    ps2_gs_write(&gs, PS2_GS_PRMODECONT, 0);      /* attributes from PRMODE (context 1, ABE) */
    ps2_gs_write(&gs, PS2_GS_PRMODE, 1u << 6);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 0);
    CHECK_EQ(ngot, 2);
    if (ngot == 2) {
        CHECK_EQ(got[0].frame, 0x222);
        CHECK_EQ(got[0].xyoffset, 0x8000);
        CHECK_EQ(got[0].attr, 1u << 9);
        CHECK_EQ(got[1].frame, 0x111);
        CHECK_EQ(got[1].attr, 1u << 6);
        CHECK_EQ(got[1].type, 0);
    }
}

/* ---- tag framing --------------------------------------------------------- */
static void framing(void) {
    /* REGLIST with an odd register count: NREG 3 x NLOOP 1 = 2 quadwords (padding) */
    reset();
    npk = 0;
    qw(tag(1, 0, 0, 0, 1, 3), 0x5 | 0x5 << 4 | 0x0 << 8); /* XYZ2, XYZ2, PRIM */
    qw(1, 2);
    qw(6, 0xdead);                                       /* PRIM = 6, then padding */
    qw(tag(0, 1, 0, 0, 0, 1), 0);                        /* NLOOP 0 + EOP */
    qw(tag(1, 1, 0, 0, 0, 1), 0xe);                      /* second packet */
    ad(PS2_GS_FRAME_1, 0x77);
    size_t first = ps2_gs_gif(&gs, pk, npk);
    CHECK_EQ(first, 4);
    CHECK_EQ(gs.reg[PS2_GS_PRIM], 6);
    CHECK_EQ(gs.reg[PS2_GS_XYZ2], 2);
    CHECK(ps2_gs_gif_idle(&gs));
    CHECK_EQ(ps2_gs_gif(&gs, pk + 16 * first, npk - first), 2);
    CHECK_EQ(gs.reg[PS2_GS_FRAME_1], 0x77);
    CHECK_EQ(gs.packets, 2);

    /* REGLIST NREG 3 x NLOOP 3 = 9 registers: the descriptor index wraps
     * mid-quadword before the end, then one padding half (5 quadwords) */
    reset();
    npk = 0;
    qw(tag(3, 1, 0, 0, 1, 3), 0x6 | 0x7 << 4 | 0x8 << 8); /* TEX0_1, TEX0_2, CLAMP_1 */
    qw(1, 2);
    qw(3, 4);
    qw(5, 6);
    qw(7, 8);
    qw(9, 0xdead);
    qw(tag(1, 1, 0, 0, 0, 1), 0xe);
    ad(PS2_GS_FRAME_1, 0x55);
    CHECK_EQ(ps2_gs_gif(&gs, pk, npk), 6);
    CHECK_EQ(gs.reg[PS2_GS_TEX0_1], 7);
    CHECK_EQ(gs.reg[PS2_GS_TEX0_2], 8);
    CHECK_EQ(gs.reg[PS2_GS_CLAMP_1], 9);
    CHECK_EQ(gs.reg_writes, 9);
    CHECK_EQ(ps2_gs_gif(&gs, pk + 16 * 6, npk - 6), 2);
    CHECK_EQ(gs.reg[PS2_GS_FRAME_1], 0x55);

    /* NREG = 0 means 16 registers; feeding one quadword at a time is identical */
    reset();
    npk = 0;
    qw(tag(2, 1, 0, 0, 0, 0), 0xeeeeeeeeeeeeeeeeull);
    for (uint32_t i = 0; i < 32; ++i) ad(PS2_GS_FRAME_1 + (i & 1), i);
    for (size_t i = 0; i < npk; ++i) CHECK_EQ(ps2_gs_gif(&gs, pk + 16 * i, 1), 1);
    CHECK_EQ(gs.reg[PS2_GS_FRAME_1], 30);
    CHECK_EQ(gs.reg[PS2_GS_FRAME_2], 31);
    CHECK_EQ(gs.reg_writes, 32);
    CHECK(ps2_gs_gif_idle(&gs));

    /* undefined register addresses are counted, not stored */
    ps2_gs_write(&gs, 0x0b, 1);
    ps2_gs_write(&gs, 0x70, 1);
    CHECK_EQ(gs.unsupported[PS2_GSU_REG], 2);
}

/* ---- DEC-094: shown-buffer flush, local reads and copies, fast read-out ---- */
static uint32_t fb_calls, fb_lo, fb_hi, cd_calls, cd_lo, cd_hi, ch_calls;
static void rec_flush_blocks(void* u, uint32_t lo, uint32_t hi) { (void)u; ++fb_calls; fb_lo = lo; fb_hi = hi; }
static void rec_copy_dest(void* u, uint32_t lo, uint32_t hi) { (void)u; ++cd_calls; cd_lo = lo; cd_hi = hi; }
static void rec_changed(void* u, uint32_t lo, uint32_t hi) { (void)u; (void)lo; (void)hi; ++ch_calls; }
static void narrow_flush(void) {
    reset();
    gs.flush = count_flush;
    gs.flush_blocks = rec_flush_blocks;
    gs.copy_dest = rec_copy_dest;
    gs.changed = rec_changed;
    flushes = 0; fb_calls = cd_calls = ch_calls = 0;
    uint32_t w, h;
    static uint8_t img[64 * 32 * 4];
    /* FBP 64 (block 2048), FBW 2, DBX 10, DBY 5, 64 x 32: page rows 0..1 */
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, 64 | 2u << 9 | (uint64_t)10 << 32 | (uint64_t)5 << 43);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, 3u << 23 | (uint64_t)255 << 32 | (uint64_t)31 << 44);
    CHECK_EQ(ps2_gs_display(&gs, img, 64 * 32, &w, &h), 1);
    CHECK_EQ(flushes, 0);
    CHECK_EQ(fb_calls, 1);
    CHECK_EQ(fb_lo, 2048);
    CHECK_EQ(fb_hi, 2048 + 2 * 2 * 32);
    /* halve (FFMD = 1): 16 buffer lines 5..20, page row 0 only */
    ps2_gs_priv_write(&gs, PS2_GSP_SMODE2, 3);
    CHECK_EQ(ps2_gs_display(&gs, img, 64 * 32, &w, &h), 1);
    CHECK_EQ(fb_calls, 2);
    CHECK_EQ(fb_hi, 2048 + 2 * 32);
    ps2_gs_priv_write(&gs, PS2_GSP_SMODE2, 0);
    /* past the buffer width (DBX 100 + 64 > 128) or 16-bit: whole flush */
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, 64 | 2u << 9 | (uint64_t)100 << 32);
    ps2_gs_display(&gs, NULL, 0, &w, &h);
    CHECK_EQ(flushes, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, 64 | 2u << 9 | (uint64_t)PS2_PSMCT16 << 15);
    ps2_gs_display(&gs, NULL, 0, &w, &h);
    CHECK_EQ(flushes, 2);
    CHECK_EQ(fb_calls, 2);
    /* local -> host: the source blocks (PSMT8 SBP 512, SBW 4: 2 pages of 128
     * per row, lines 50..69: page rows 0..1) */
    ps2_gs_write(&gs, PS2_GS_BITBLTBUF, 512 | (uint64_t)4 << 16 | (uint64_t)PS2_PSMT8 << 24 | (uint64_t)1024 << 32 |
                                            (uint64_t)2 << 48 | (uint64_t)PS2_PSMT8 << 56);
    ps2_gs_write(&gs, PS2_GS_TRXPOS, 100 | (uint64_t)50 << 16 | (uint64_t)3 << 32 | (uint64_t)7 << 48);
    ps2_gs_write(&gs, PS2_GS_TRXREG, 40 | (uint64_t)20 << 32);
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 1);
    CHECK_EQ(fb_calls, 3);
    CHECK_EQ(fb_lo, 512);
    CHECK_EQ(fb_hi, 512 + 2 * 2 * 32);
    CHECK_EQ(flushes, 2);
    CHECK_EQ(cd_calls, 0);
    CHECK_EQ(ch_calls, 0);
    /* local -> local: source flushed, destination announced (DBP 1024, DBW 2:
     * one page of 128 per row, lines 7..26: page row 0) instead of changed */
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 2);
    CHECK_EQ(fb_calls, 4);
    CHECK_EQ(cd_calls, 1);
    CHECK_EQ(cd_lo, 1024);
    CHECK_EQ(cd_hi, 1024 + 32);
    CHECK_EQ(ch_calls, 0);
    CHECK_EQ(flushes, 2);
    /* host -> local: changed as before */
    ps2_gs_write(&gs, PS2_GS_TRXDIR, 0);
    CHECK_EQ(ch_calls, 1);
    gs.flush = NULL;
    gs.flush_blocks = NULL;
    gs.copy_dest = NULL;
    gs.changed = NULL;
}

/* fast PSMCT32 / PSMCT24 read-out (DEC-094) against ps2_gs_read_pixel:
 * random buffers (bases wrapping at the end of local memory, odd widths),
 * positions wrapping at 2048, progressive and halve modes */
static void display_fast(void) {
    reset();
    for (uint32_t i = 0; i < PS2_GS_VRAM_WORDS; ++i) vram[i] = trnd();
    static uint8_t img[128 * 64 * 4];
    int bad_cases = 0;
    for (int c = 0; c < 300; ++c) {
        uint32_t psm = (trnd() & 1) ? PS2_PSMCT32 : PS2_PSMCT24, fbp = trnd() % 512u, fbw = 1u + trnd() % 10u;
        uint32_t dbx = trnd() % 2048u, dby = trnd() % 2048u, w = 1u + trnd() % 128u, h = 1u + trnd() % 64u, halve = trnd() & 1;
        ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 2);
        ps2_gs_priv_write(&gs, PS2_GSP_SMODE2, halve ? 3 : 0);
        ps2_gs_priv_write(&gs, PS2_GSP_DISPFB2, fbp | fbw << 9 | (uint64_t)psm << 15 | (uint64_t)dbx << 32 | (uint64_t)dby << 43);
        ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY2, (uint64_t)(w - 1u) << 32 | (uint64_t)(h - 1u) << 44);
        uint32_t ow, oh;
        if (ps2_gs_display_field(&gs, img, 128 * 64, &ow, &oh, c & 1) != 1 || ow != w || oh != h) { ++bad_cases; continue; }
        int bad = 0;
        for (uint32_t y = 0; y < h && !bad; ++y) {
            uint32_t row = halve ? y / 2 : y;
            for (uint32_t x = 0; x < w; ++x) {
                uint32_t p = ps2_gs_read_pixel(vram, psm, fbp * 32u, fbw, dbx + x, dby + row);
                const uint8_t* o = img + 4 * ((size_t)y * w + x);
                if (o[0] != (uint8_t)p || o[1] != (uint8_t)(p >> 8) || o[2] != (uint8_t)(p >> 16) || o[3] != 255) { bad = 1; break; }
            }
        }
        bad_cases += bad;
    }
    CHECK_EQ(bad_cases, 0);
    ps2_gs_priv_write(&gs, PS2_GSP_SMODE2, 0);
}

/* ---- privileged registers and read-out ------------------------------------ */
static void display(void) {
    reset();
    for (uint32_t y = 0; y < 40; ++y)
        for (uint32_t x = 0; x < 100; ++x) vram[ps2_gs_addr32(64 * 32, 2, x, y)] = pattern(x, y);
    uint32_t w, h;
    CHECK_EQ(ps2_gs_display(&gs, NULL, 0, &w, &h), 0); /* no circuit enabled */
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    /* FBP = 64 (x 2048 words), FBW = 2, PSMCT32, DBX = 10, DBY = 5 */
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, 64 | 2u << 9 | (uint64_t)10 << 32 | (uint64_t)5 << 43);
    /* DW = 4 * 64 - 1 with MAGH = 3 -> 64 pixels; DH = 31 -> 32 lines */
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, 3u << 23 | (uint64_t)255 << 32 | (uint64_t)31 << 44);
    static uint8_t img[64 * 32 * 4];
    CHECK_EQ(ps2_gs_display(&gs, img, 64 * 32, &w, &h), 1);
    CHECK_EQ(w, 64);
    CHECK_EQ(h, 32);
    int bad = 0;
    for (uint32_t y = 0; y < 32; ++y)
        for (uint32_t x = 0; x < 64; ++x) {
            uint32_t p = pattern(x + 10, y + 5);
            const uint8_t* o = img + 4 * (y * 64 + x);
            if (o[0] != (uint8_t)p || o[1] != (uint8_t)(p >> 8) || o[2] != (uint8_t)(p >> 16) || o[3] != 255) bad = 1;
        }
    CHECK(!bad);
    CHECK_EQ(ps2_gs_display(&gs, img, 10, &w, &h), 0); /* buffer too small */
    /* interlaced, FFMD = 1: 32 picture lines from 16 framebuffer lines, each
     * twice; the even field (FIELD = 0) one picture line lower (DEC-057) */
    ps2_gs_priv_write(&gs, PS2_GSP_SMODE2, 3);
    /* DEC-084 (default): no half line in field mode: both fields at the same
     * height, OFY bit 3 dropped from what is drawn */
    for (uint32_t field = 0; field <= 1; ++field) {
        CHECK_EQ(ps2_gs_display_field(&gs, img, 64 * 32, &w, &h, field), 1);
        bad = 0;
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 64; ++x) {
                uint32_t p = pattern(x + 10, y / 2 + 5);
                const uint8_t* o = img + 4 * (y * 64 + x);
                if (o[0] != (uint8_t)p || o[1] != (uint8_t)(p >> 8) || o[2] != (uint8_t)(p >> 16)) bad = 1;
            }
        CHECK(!bad);
    }
    ps2_gs_write(&gs, PS2_GS_FRAME_1, 64 | 2u << 16);
    ps2_gs_write(&gs, PS2_GS_XYOFFSET_1, (uint64_t)0x7908u << 32 | 0x6c00u);
    ps2_gs_write(&gs, PS2_GS_PRIM, 0);
    ps2_gs_write(&gs, PS2_GS_XYZ2, 0x6c00u | 0x7900ull << 16);
    CHECK_EQ(gs.fb_half[64], 2u);
    memset(gs.fb_half, 0, sizeof gs.fb_half);
    gs.keep_field_offset = 1; /* the console's behaviour (DEC-057, DEC-070) */
    for (uint32_t field = 0; field <= 3; ++field) { /* 2, 3: only bit 0 counts */
        CHECK_EQ(ps2_gs_display_field(&gs, img, 64 * 32, &w, &h, field), 1);
        CHECK_EQ(h, 32);
        uint32_t low = (field & 1u) ? 0 : 1;
        bad = 0;
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 64; ++x) {
                uint32_t p = pattern(x + 10, (y < low ? 0 : (y - low) / 2) + 5);
                const uint8_t* o = img + 4 * (y * 64 + x);
                if (o[0] != (uint8_t)p || o[1] != (uint8_t)(p >> 8) || o[2] != (uint8_t)(p >> 16)) bad = 1;
            }
        CHECK(!bad);
    }
    /* DEC-070: once a primitive is drawn into the shown buffer, its half-line
     * offset (OFY bit 3) decides the shift, whatever field shows it: OFY + 8
     * = the even field's picture (one line lower) */
    for (uint32_t half = 0; half <= 1; ++half) {
        ps2_gs_write(&gs, PS2_GS_FRAME_1, 64 | 2u << 16);
        ps2_gs_write(&gs, PS2_GS_XYOFFSET_1, (uint64_t)(0x7900u + 8u * half) << 32 | 0x6c00u);
        ps2_gs_write(&gs, PS2_GS_PRIM, 0);              /* point */
        ps2_gs_write(&gs, PS2_GS_XYZ2, 0x6c00u | 0x7900ull << 16);
        CHECK_EQ(gs.fb_half[64], 2u | half);
        for (uint32_t field = 0; field <= 1; ++field) {
            CHECK_EQ(ps2_gs_display_field(&gs, img, 64 * 32, &w, &h, field), 1);
            bad = 0;
            for (uint32_t y = 0; y < 32; ++y)
                for (uint32_t x = 0; x < 64; ++x) {
                    uint32_t p = pattern(x + 10, (y < half ? 0 : (y - half) / 2) + 5);
                    const uint8_t* o = img + 4 * (y * 64 + x);
                    if (o[0] != (uint8_t)p || o[1] != (uint8_t)(p >> 8) || o[2] != (uint8_t)(p >> 16)) bad = 1;
                }
            CHECK(!bad);
        }
    }
    memset(gs.fb_half, 0, sizeof gs.fb_half);
    gs.keep_field_offset = 0;
    /* ps2_gs_display: the GS's own CSR FIELD */
    static uint8_t ref[64 * 32 * 4];
    for (uint32_t field = 0; field <= 1; ++field) {
        gs.csr_field = field;
        CHECK_EQ(ps2_gs_display_field(&gs, ref, 64 * 32, &w, &h, field), 1);
        CHECK_EQ(ps2_gs_display(&gs, img, 64 * 32, &w, &h), 1);
        CHECK(memcmp(ref, img, sizeof ref) == 0);
    }
    gs.csr_field = 0;
    for (uint64_t m = 0; m <= 2; ++m) {               /* progressive, or interlaced field mode: every line */
        ps2_gs_priv_write(&gs, PS2_GSP_SMODE2, m);
        CHECK_EQ(ps2_gs_display(&gs, img, 64 * 32, &w, &h), 1);
        uint32_t p = pattern(10, 31 + 5);
        CHECK(img[4 * (31 * 64)] == (uint8_t)p && img[4 * (31 * 64) + 1] == (uint8_t)(p >> 8));
    }
    ps2_gs_priv_write(&gs, PS2_GSP_SMODE2, 0);
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 3);
    ps2_gs_display(&gs, NULL, 0, &w, &h);
    CHECK_EQ(gs.unsupported[PS2_GSU_MERGE], 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, 0x30u << 15); /* PSMZ32: not a display format */
    CHECK_EQ(ps2_gs_display(&gs, NULL, 0, &w, &h), 0);

    /* CSR events: FINISH / SIGNAL set them, writing 1 clears */
    ps2_gs_write(&gs, PS2_GS_FINISH, 0);
    CHECK_EQ(ps2_gs_priv_read(&gs, PS2_GSP_CSR) & 3, 2);
    ps2_gs_write(&gs, PS2_GS_SIGNAL, 0x000000ff000000abull); /* ID 0xab, mask 0xff */
    CHECK_EQ(ps2_gs_priv_read(&gs, PS2_GSP_CSR) & 3, 3);
    CHECK_EQ(ps2_gs_priv_read(&gs, PS2_GSP_SIGLBLID), 0xab);
    ps2_gs_write(&gs, PS2_GS_LABEL, 0x0000ffff00001234ull);
    CHECK_EQ(ps2_gs_priv_read(&gs, PS2_GSP_SIGLBLID), 0x00001234000000abull);
    ps2_gs_priv_write(&gs, PS2_GSP_CSR, 2);
    CHECK_EQ(ps2_gs_priv_read(&gs, PS2_GSP_CSR) & 3, 1);
    CHECK(!ps2_gs_priv_valid(0x0f0));
    CHECK(!ps2_gs_priv_valid(0x1020));
}

/* ---- hardware registers: DMA channel 2, GIF FIFO ---------------------------- */
static jmp_buf jb;
static int fault_kind;
static uint32_t fault_addr;
static void on_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr) { (void)c; (void)pc; fault_kind = kind; fault_addr = addr; longjmp(jb, 1); }

static Ps2Ctx ctx;
static Ps2Hw hw;
static uint8_t spr[PS2_SPR_SIZE];

static void put_qw(uint32_t a, uint64_t lo, uint64_t hi) {
    uint8_t* p = (a & 0x80000000u) ? spr + (a & 0x3fffu) : ctx.ram + a;
    for (int i = 0; i < 8; ++i) { p[i] = (uint8_t)(lo >> (8 * i)); p[8 + i] = (uint8_t)(hi >> (8 * i)); }
}
static uint64_t dmatag(uint32_t qwc, uint32_t id, uint32_t addr, int irq) {
    return qwc | (uint64_t)id << 28 | (uint64_t)irq << 31 | (uint64_t)addr << 32;
}
static void hw_reset(void) {
    reset();
    memset(ctx.ram, 0, PS2_RAM_SIZE);
    ctx.spr = spr;
    ctx.fault = on_fault;
    ctx.io_store = NULL;
    ctx.io_load = NULL;
    ps2_hw_install(&ctx, &hw, &gs);
}
/* one A+D packet writing FRAME_1 = v at address a (2 quadwords) */
static void frame_packet(uint32_t a, uint64_t v) {
    put_qw(a, tag(1, 1, 0, 0, 0, 1), 0xe);
    put_qw(a + 16, v, PS2_GS_FRAME_1);
}

static void dma(void) {
    /* normal mode */
    hw_reset();
    frame_packet(0x1000, 0x42);
    ps2_st(&ctx, 0xb000a010u, 4, 0x1000, 0);
    ps2_st(&ctx, 0xb000a020u, 4, 2, 0);
    ps2_st(&ctx, 0xb000a000u, 4, 0x101, 0); /* DIR | STR, normal */
    CHECK_EQ(gs.reg[PS2_GS_FRAME_1], 0x42);
    CHECK_EQ(ps2_ld(&ctx, 0xb000a000u, 4, 0, 0) & 0x100, 0); /* finished */
    CHECK_EQ(ps2_ld(&ctx, 0xb000a010u, 4, 0, 0), 0x1020);
    CHECK_EQ(ps2_ld(&ctx, 0xb000a020u, 4, 0, 0), 0);
    CHECK_EQ(ps2_ld(&ctx, 0xb000e010u, 4, 0, 0) & 4, 4); /* CIS2 */
    ps2_st(&ctx, 0xb000e010u, 4, 4, 0);
    CHECK_EQ(ps2_ld(&ctx, 0xb000e010u, 4, 0, 0) & 4, 0);

    /* chain: cnt -> next -> ref -> call -> (cnt, ret) -> refe; FRAME_1 records the order */
    hw_reset();
    put_qw(0x2000, dmatag(2, 1, 0, 0), 0);          /* cnt: data follows */
    frame_packet(0x2010, 1);
    put_qw(0x2030, dmatag(2, 2, 0x3000, 0), 0);     /* next -> 0x3000 */
    frame_packet(0x2040, 2);
    put_qw(0x3000, dmatag(2, 3, 0x5000, 0), 0);     /* ref: data at 0x5000, next tag at 0x3010 */
    frame_packet(0x5000, 3);
    put_qw(0x3010, dmatag(0, 5, 0x4000, 0), 0);     /* call 0x4000, return to 0x3020 */
    put_qw(0x4000, dmatag(2, 1, 0, 0), 0);          /* cnt */
    frame_packet(0x4010, 4);
    put_qw(0x4030, dmatag(2, 6, 0, 0), 0);          /* ret */
    frame_packet(0x4040, 5);
    put_qw(0x3020, dmatag(2, 0, 0x5100, 0), 0);     /* refe: data at 0x5100, end */
    frame_packet(0x5100, 6);
    put_qw(0x3030, dmatag(2, 7, 0, 0), 0);          /* never reached */
    frame_packet(0x3040, 99);
    ps2_st(&ctx, 0xb000a030u, 4, 0x2000, 0);
    ps2_st(&ctx, 0xb000a020u, 4, 0, 0);
    ps2_st(&ctx, 0xb000a000u, 4, 0x105, 0); /* DIR | chain | STR */
    CHECK_EQ(gs.reg[PS2_GS_FRAME_1], 6);
    CHECK_EQ(gs.packets, 6);
    CHECK_EQ(hw.dma_tags, 7);
    CHECK_EQ(hw.dma_qwords, 12);
    CHECK_EQ(hw.d2.madr, 0x5120);
    CHECK_EQ((hw.d2.chcr >> 4) & 3, 0); /* address stack empty again */
    CHECK_EQ(hw.d2.chcr >> 16, 0);      /* TAG field = last tag bits 16..31 (refe: ID 0) */

    /* nested calls: depth 2, each ret returns to its own caller */
    hw_reset();
    put_qw(0x7000, dmatag(0, 5, 0x7100, 0), 0);  /* call A, return to 0x7010 */
    put_qw(0x7010, dmatag(2, 7, 0, 0), 0);       /* end: FRAME_1 = 3 */
    frame_packet(0x7020, 3);
    put_qw(0x7100, dmatag(0, 5, 0x7200, 0), 0);  /* A: call B, return to 0x7110 */
    put_qw(0x7110, dmatag(2, 6, 0, 0), 0);       /* A: ret, FRAME_1 = 2 */
    frame_packet(0x7120, 2);
    put_qw(0x7200, dmatag(2, 6, 0, 0), 0);       /* B: ret, FRAME_1 = 1 */
    frame_packet(0x7210, 1);
    ps2_st(&ctx, 0xb000a030u, 4, 0x7000, 0);
    ps2_st(&ctx, 0xb000a000u, 4, 0x105, 0);
    CHECK_EQ(gs.packets, 3);
    CHECK_EQ(gs.reg[PS2_GS_FRAME_1], 3);
    CHECK_EQ(hw.dma_tags, 5);
    /* a third nested call overflows the 2-entry address stack */
    hw_reset();
    put_qw(0x7000, dmatag(0, 5, 0x7000, 0), 0); /* calls itself */
    ps2_st(&ctx, 0xb000a030u, 4, 0x7000, 0);
    ps2_st(&ctx, 0xb000a000u, 4, 0x105, 0);
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_STACK], 1);
    CHECK_EQ(hw.dma_tags, 3);

    /* end tag, IRQ + TIE stop, scratchpad source */
    hw_reset();
    put_qw(0x80000000u, dmatag(2, 1, 0, 1), 0); /* cnt with IRQ */
    put_qw(0x80000010u, tag(1, 1, 0, 0, 0, 1), 0xe);
    put_qw(0x80000020u, 7, PS2_GS_FRAME_1);
    put_qw(0x80000030u, dmatag(2, 7, 0, 0), 0);
    put_qw(0x80000040u, tag(1, 1, 0, 0, 0, 1), 0xe);
    put_qw(0x80000050u, 8, PS2_GS_FRAME_1);
    ps2_st(&ctx, 0xb000a030u, 4, 0x80000000u, 0);
    ps2_st(&ctx, 0xb000a000u, 4, 0x185, 0); /* TIE */
    CHECK_EQ(gs.reg[PS2_GS_FRAME_1], 7);
    ps2_st(&ctx, 0xb000a000u, 4, 0x105, 0); /* resume without TIE: TADR points at the end tag */
    CHECK_EQ(gs.reg[PS2_GS_FRAME_1], 8);

    /* runaway chain (next -> itself) is stopped by the budget */
    hw_reset();
    hw.max_dma_qwords = 1000;
    put_qw(0x6000, dmatag(0, 2, 0x6000, 0), 0);
    ps2_st(&ctx, 0xb000a030u, 4, 0x6000, 0);
    ps2_st(&ctx, 0xb000a000u, 4, 0x105, 0);
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_RUNAWAY], 1);
    CHECK_EQ(ps2_ld(&ctx, 0xb000a000u, 4, 0, 0) & 0x100, 0);

    /* out-of-range source address faults */
    hw_reset();
    fault_kind = 0;
    if (setjmp(jb) == 0) {
        ps2_st(&ctx, 0xb000a010u, 4, PS2_RAM_SIZE - 16, 0);
        ps2_st(&ctx, 0xb000a020u, 4, 2, 0);
        ps2_st(&ctx, 0xb000a000u, 4, 0x101, 0);
    }
    CHECK_EQ(fault_kind, PS2_FAULT_ADDRESS);
    CHECK_EQ(fault_addr, PS2_RAM_SIZE);

    /* interleave mode and "to memory" are refused */
    hw_reset();
    ps2_st(&ctx, 0xb000a000u, 4, 0x109, 0);
    ps2_st(&ctx, 0xb000a000u, 4, 0x100, 0);
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_MODE], 2);

    /* GIF FIFO: a 128-bit store (two 64-bit halves) */
    hw_reset();
    uint64_t q0[2] = {tag(1, 1, 0, 0, 0, 1), 0xe}, q1[2] = {0x99, PS2_GS_FRAME_2};
    ps2_sq(&ctx, 0x10006000u, q0, 0);
    ps2_sq(&ctx, 0x10006000u, q1, 0);
    CHECK_EQ(gs.reg[PS2_GS_FRAME_2], 0x99);

    /* privileged registers: 64-bit and 32-bit-halves writes, reads */
    ps2_st(&ctx, 0x12000070u, 8, 0x1122334455667788ull, 0);
    CHECK_EQ(gs.priv[PS2_GSP_DISPFB1 >> 4], 0x1122334455667788ull);
    ps2_st(&ctx, 0x12000080u, 4, 0xaabbccdd, 0);
    ps2_st(&ctx, 0x12000084u, 4, 0x00112233, 0);
    CHECK_EQ(gs.priv[PS2_GSP_DISPLAY1 >> 4], 0x00112233aabbccddull);
    CHECK_EQ(ps2_ld(&ctx, 0x12000084u, 4, 0, 0), 0x00112233);
    CHECK_EQ(ps2_ld(&ctx, 0x12000080u, 8, 0, 0), 0x00112233aabbccddull);
    CHECK_EQ(ps2_ld(&ctx, 0x12001000u, 4, 1, 0) & 0x4000, 0x4000); /* sign: bit 31 clear */

    /* unknown hardware register still faults */
    fault_kind = 0;
    if (setjmp(jb) == 0) ps2_st(&ctx, 0x10008000u, 4, 1, 0);
    CHECK_EQ(fault_kind, PS2_FAULT_ADDRESS);
}

/* ---- scratchpad DMA channels 8 (fromSPR) and 9 (toSPR), DEC-047 ---------- */
static void fill(uint8_t* p, size_t n, uint8_t seed) { for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)(seed + 7 * i); }
static void spr_dma(void) {
    uint64_t v;
    /* toSPR, the game's value (0x141: DIR, TTE, STR); SADR wraps at 16 KiB */
    hw_reset();
    memset(spr, 0, sizeof spr);
    memset(ctx.ram + 0x5000, 0, 0x100);
    fill(ctx.ram + 0x5000, 48, 0x11);
    ps2_st(&ctx, 0x1000d410u, 4, 0x5000, 0);
    ps2_st(&ctx, 0x1000d420u, 4, 3, 0);
    ps2_st(&ctx, 0x1000d480u, 4, 0x3ff0, 0);
    ps2_st(&ctx, 0x1000d400u, 4, 0x41, 0);              /* CHCR without STR: nothing starts */
    CHECK_EQ(hw.spr_transfers[1], 0);
    CHECK_EQ(hw.d9.qwc, 3); CHECK_EQ(spr[0x3ff0], 0);
    ps2_st(&ctx, 0x1000d400u, 4, 0x141, 0);
    uint8_t want[48];
    fill(want, sizeof want, 0x11);
    CHECK(memcmp(spr + 0x3ff0, want, 16) == 0);
    CHECK(memcmp(spr, want + 16, 32) == 0);
    CHECK(memcmp(ctx.ram + 0x5000, want, 48) == 0);     /* source unchanged */
    CHECK_EQ(spr[0x20], 0); CHECK_EQ(spr[0x3fef], 0);   /* nothing outside */
    CHECK_EQ(ps2_ld(&ctx, 0x1000d400u, 4, 0, 0), 0x41);  /* STR cleared */
    CHECK_EQ(ps2_ld(&ctx, 0x1000d410u, 4, 0, 0), 0x5030);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d420u, 4, 0, 0), 0);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d480u, 4, 0, 0), 0x20);
    CHECK_EQ(hw.d_stat, 1u << 9);
    /* controller held (D_ENABLEW bit 16, DEC-187): a channel started waits for the release */
    CHECK_EQ(ps2_ld(&ctx, 0x1000f520u, 4, 0, 0) >> 16, 0);
    ps2_st(&ctx, 0x1000f590u, 4, 0x11201u, 0);
    CHECK_EQ(ps2_ld(&ctx, 0x1000f520u, 4, 0, 0), 0x11201u);
    ps2_st(&ctx, 0x1000d420u, 4, 0, 0);
    ps2_st(&ctx, 0x1000d400u, 4, 0x141, 0);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d400u, 4, 0, 0), 0x141);
    CHECK_EQ(hw.spr_transfers[1], 1);
    ps2_st(&ctx, 0x1000d400u, 4, 0x41, 0);               /* stopped by the program: nothing left to start */
    ps2_st(&ctx, 0x1000f590u, 4, 0x1201u, 0);
    CHECK_EQ(hw.spr_transfers[1], 1);
    ps2_st(&ctx, 0x1000f590u, 4, 0x11201u, 0);
    ps2_st(&ctx, 0x1000d400u, 4, 0x141, 0);
    ps2_st(&ctx, 0x1000f590u, 4, 0x1201u, 0);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d400u, 4, 0, 0), 0x41);
    CHECK_EQ(hw.spr_transfers[1], 2);
    hw.spr_transfers[1] = 1;
    CHECK_EQ(hw.spr_transfers[1], 1); CHECK_EQ(hw.spr_qwords[1], 3);
    CHECK_EQ(hw.spr_transfers[0], 0); CHECK_EQ(hw.spr_qwords[0], 0);
    ps2_st(&ctx, 0x1000e010u, 4, 1u << 9, 0);           /* CIS9 cleared by writing 1 */
    CHECK_EQ(hw.d_stat, 0);

    /* fromSPR (0x140), through KSEG1; DIR is ignored (fixed by the channel) */
    fill(spr + 0x100, 32, 0x55);
    memset(ctx.ram + 0x6000, 0xee, 0x40);
    ps2_st(&ctx, 0xb000d010u, 4, 0x6000, 0);
    ps2_st(&ctx, 0xb000d020u, 4, 2, 0);
    ps2_st(&ctx, 0xb000d080u, 4, 0x100, 0);
    ps2_st(&ctx, 0xb000d000u, 4, 0x1c1, 0);             /* + TIE */
    fill(want, 32, 0x55);
    CHECK(memcmp(ctx.ram + 0x6000, want, 32) == 0);
    CHECK(memcmp(spr + 0x100, want, 32) == 0);          /* source unchanged */
    CHECK_EQ(ctx.ram[0x6020], 0xee); CHECK_EQ(ctx.ram[0x5fff], 0);
    CHECK_EQ(hw.d_stat, 1u << 8);
    CHECK_EQ(hw.d8.madr, 0x6020); CHECK_EQ(hw.d8.sadr, 0x120); CHECK_EQ(hw.d8.qwc, 0);
    CHECK_EQ(hw.d8.chcr, 0xc1);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d000u, 4, 0, 0), 0xc1);
    CHECK_EQ(hw.spr_transfers[0], 1); CHECK_EQ(hw.spr_qwords[0], 2);
    CHECK_EQ(hw.spr_qwords[1], 3);
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_SPR], 0);

    /* register masks and read-back */
    ps2_st(&ctx, 0x1000d010u, 4, 0x700f, 0);
    ps2_st(&ctx, 0x1000d020u, 4, 0x12345, 0);
    ps2_st(&ctx, 0x1000d080u, 4, 0x17ff8, 0);
    ps2_st(&ctx, 0x1000d430u, 4, 0x8009, 0);
    ps2_st(&ctx, 0x1000d480u, 4, 0xffffffffu, 0);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d010u, 4, 0, 0), 0x7000);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d020u, 4, 0, 0), 0x2345);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d080u, 4, 0, 0), 0x3ff0);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d430u, 4, 0, 0), 0x8000);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d480u, 4, 0, 0), 0x3ff0);
    /* channel 8 uses no TADR, but the game's generic DMA routine writes it
     * (DEC-060): kept as written (quadword-aligned) and read back */
    fault_kind = 0;
    if (setjmp(jb) == 0) ps2_st(&ctx, 0x1000d030u, 4, 0x1239, 0);
    CHECK_EQ(fault_kind, 0);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d030u, 4, 0, 0), 0x1230);

    /* DMAE off: nothing starts */
    hw_reset();
    ps2_st(&ctx, 0x1000e000u, 4, 0, 0);
    ps2_st(&ctx, 0x1000d420u, 4, 1, 0);
    ps2_st(&ctx, 0x1000d400u, 4, 0x100, 0);
    CHECK_EQ(hw.spr_transfers[1], 0);
    CHECK_EQ(hw.d9.chcr, 0x100); CHECK_EQ(hw.d9.qwc, 1);
    CHECK_EQ(ps2_ld(&ctx, 0x1000d420u, 4, 0, 0), 1);

    /* toSPR source chain (DEC-187): QWC first, then cnt, next, ref, refe; the data follow one another */
    hw_reset();
    memset(spr, 0, sizeof spr);
    memset(ctx.ram + 0x5000, 0, 0x300);
    put_qw(0x5000, dmatag(1, 1, 0, 0), 0); fill(ctx.ram + 0x5010, 16, 1);
    put_qw(0x5020, dmatag(1, 2, 0x5100, 0), 0); fill(ctx.ram + 0x5030, 16, 2);
    put_qw(0x5100, dmatag(2, 3, 0x5200, 0), 0); fill(ctx.ram + 0x5200, 32, 3);
    put_qw(0x5110, dmatag(1, 0, 0x5240, 0), 0); fill(ctx.ram + 0x5240, 16, 4);
    ps2_st(&ctx, 0x1000d430u, 4, 0x5000, 0);
    ps2_st(&ctx, 0x1000d420u, 4, 0, 0);
    ps2_st(&ctx, 0x1000d480u, 4, 0x3ff0, 0);
    ps2_st(&ctx, 0x1000d400u, 4, 0x105, 0);
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_SPR], 0);
    CHECK(memcmp(spr + 0x3ff0, ctx.ram + 0x5010, 16) == 0);
    CHECK(memcmp(spr, ctx.ram + 0x5030, 16) == 0);
    CHECK(memcmp(spr + 16, ctx.ram + 0x5200, 32) == 0);
    CHECK(memcmp(spr + 48, ctx.ram + 0x5240, 16) == 0);
    CHECK_EQ(hw.spr_qwords[1], 5);
    CHECK_EQ(hw.d9.chcr & 0x100, 0); CHECK_EQ(hw.d9.tadr, 0x5120); CHECK_EQ(hw.d_stat, 1u << 9);

    /* chain with the tags copied or a call, interleave and MADR bit 31: refused, counted, channel finished */
    hw_reset();
    memset(spr, 0, sizeof spr);
    fill(ctx.ram + 0x5000, 16, 0x99);
    ps2_st(&ctx, 0x1000d410u, 4, 0x5000, 0);
    ps2_st(&ctx, 0x1000d420u, 4, 1, 0);
    ps2_st(&ctx, 0x1000d400u, 4, 0x145, 0);             /* chain, TTE */
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_SPR], 1);
    CHECK_EQ(hw.d9.chcr, 0x45); CHECK_EQ(hw.d9.qwc, 0); CHECK_EQ(hw.d9.madr, 0x5000);
    CHECK_EQ(hw.d_stat, 1u << 9);
    ps2_st(&ctx, 0x1000d020u, 4, 1, 0);
    ps2_st(&ctx, 0x1000d000u, 4, 0x108, 0);             /* interleave */
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_SPR], 2);
    ps2_st(&ctx, 0x1000d410u, 4, 0x80000000u, 0);
    ps2_st(&ctx, 0x1000d420u, 4, 1, 0);
    ps2_st(&ctx, 0x1000d400u, 4, 0x100, 0);             /* SPR to SPR */
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_SPR], 3);
    CHECK_EQ(spr[0], 0);
    CHECK_EQ(hw.spr_qwords[0] + hw.spr_qwords[1], 0);
    CHECK_EQ(hw.spr_transfers[0], 1); CHECK_EQ(hw.spr_transfers[1], 2);
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_MODE], 0);

    /* RAM bounds: the quadword past the end faults */
    hw_reset();
    fault_kind = 0;
    if (setjmp(jb) == 0) {
        ps2_st(&ctx, 0x1000d010u, 4, PS2_RAM_SIZE - 16, 0);
        ps2_st(&ctx, 0x1000d020u, 4, 2, 0);
        ps2_st(&ctx, 0x1000d000u, 4, 0x100, 0);
    }
    CHECK_EQ(fault_kind, PS2_FAULT_ADDRESS);
    CHECK_EQ(fault_addr, PS2_RAM_SIZE);
    (void)v;
}

/* ---- robustness: random streams never write outside the buffers ----------- */
static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static void fuzz(void) {
    reset();
    gs.prim = NULL;
    for (int round = 0; round < 200; ++round) {
        npk = 0;
        for (int i = 0; i < 512; ++i) {
            uint64_t lo = next(), hi = next();
            if ((next() & 7) == 0) lo &= ~(uint64_t)0x7fff, lo |= next() & 0x3f; /* small NLOOP tags */
            qw(lo, hi);
        }
        feed();
    }
    CHECK(gs.reg_writes > 0);
    /* random transfer registers then IMAGE data */
    for (int round = 0; round < 2000; ++round) {
        ps2_gs_write(&gs, PS2_GS_BITBLTBUF, next() & ~((uint64_t)0x3e << 56));
        ps2_gs_write(&gs, PS2_GS_TRXPOS, next());
        ps2_gs_write(&gs, PS2_GS_TRXREG, next() & 0x0000003f0000003full);
        ps2_gs_write(&gs, PS2_GS_TRXDIR, next() & 3);
        for (int k = 0; k < 8; ++k) ps2_gs_write(&gs, PS2_GS_HWREG, next());
    }
    uint32_t w, h;
    static uint8_t img[2048 * 2048 * 4];
    for (int round = 0; round < 50; ++round) {
        gs.priv[0] = next();
        gs.priv[PS2_GSP_DISPFB1 >> 4] = next() & ~((uint64_t)0x1e << 15);
        gs.priv[PS2_GSP_DISPFB2 >> 4] = next() & ~((uint64_t)0x1e << 15);
        gs.priv[PS2_GSP_DISPLAY1 >> 4] = next();
        gs.priv[PS2_GSP_DISPLAY2 >> 4] = next();
        ps2_gs_display(&gs, img, 2048 * 2048, &w, &h);
    }
    CHECK(1);
}

/* ISSUE-120: rows read at once (texture pack names) give what
 * ps2_gs_read_pixel gives, for every format, odd widths, wrap-around */
/* DEC-185: the vertices of a model packet read at once: the same primitives,
 * registers, counters and pending vertices as one quadword at a time (which
 * takes the register path), over random packets cut anywhere */
static uint32_t mv_rng = 0x2545f491u;
static uint32_t mv_rnd(void) { mv_rng ^= mv_rng << 13; mv_rng ^= mv_rng >> 17; mv_rng ^= mv_rng << 5; return mv_rng; }
static uint64_t mv_hash;
static uint64_t mv_count;
static void mv_prim(void* u, const Ps2GsPrim* p) {
    (void)u;
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < offsetof(Ps2GsPrim, state) + sizeof p->state; ++i) mv_hash = (mv_hash ^ b[i]) * UINT64_C(1099511628211);
    ++mv_count;
}
static void model_vertices_fast(void) {
    static const uint32_t regs[7] = {0x412, 0x512, 0x41, 0x51, 0x4125, 0x421, 0xc12};
    static uint8_t buf[16 * 800];
    static Ps2Gs one, all;
    static uint32_t mem[PS2_GS_VRAM_WORDS];
    int bad = 0;
    uint64_t prims = 0;
    ps2_gs_init(&one, mem);
    ps2_gs_init(&all, mem);
    one.prim = all.prim = mv_prim;
    for (int n = 0; n < 4000; ++n) {
        size_t q = 0;
        for (int t = 0; t < 3; ++t) {
            const uint32_t k = mv_rnd() % 60u, desc = regs[mv_rnd() % 7u], nreg = desc > 0xfffu ? 4u : desc > 0xffu ? 3u : 2u;
            const uint32_t prim = (mv_rnd() % 8u ? 3u + mv_rnd() % 3u : mv_rnd() % 7u) | (mv_rnd() & 0x7f8u);
            const uint32_t tag[4] = {k | (mv_rnd() % 2u) << 15, (mv_rnd() % 4u ? 1u << 14 : 0u) | prim << 15 | nreg << 28, desc, 0};
            memcpy(buf + 16 * q++, tag, 16);
            for (uint32_t i = 0; i < k * nreg; ++i) {
                uint32_t w[4] = {mv_rnd(), mv_rnd(), mv_rnd(), mv_rnd()};
                memcpy(buf + 16 * q++, w, 16);
            }
        }
        uint64_t h[2];
        for (size_t i = 0; i < q; ++i) ps2_gs_gif(&one, buf + 16 * i, 1);
        h[0] = mv_hash;
        prims += mv_count;
        mv_hash = mv_count = 0;
        const size_t cut = n % 2 ? q : mv_rnd() % (q + 1u);
        for (size_t i = 0; i < cut;) i += ps2_gs_gif(&all, buf + 16 * i, cut - i);
        for (size_t i = cut; i < q;) i += ps2_gs_gif(&all, buf + 16 * i, q - i);
        h[1] = mv_hash;
        mv_hash = mv_count = 0;
        bad += h[0] != h[1] || memcmp(&one, &all, sizeof one) != 0;
    }
    CHECK_EQ(bad, 0);
    CHECK(prims > 100000);
}

static void read_rows(void) {
    uint32_t seed = 12345u;
    for (uint32_t i = 0; i < PS2_GS_VRAM_WORDS; ++i) { seed = seed * 1664525u + 1013904223u; vram[i] = seed; }
    static const uint32_t psms[] = {PS2_PSMCT32, PS2_PSMT8, PS2_PSMT4, PS2_PSMCT16, PS2_PSMT8H, PS2_PSMCT24};
    int ok = 1;
    uint32_t rowv[300];
    for (int k = 0; k < 6 && ok; ++k)
        for (int r = 0; r < 400 && ok; ++r) {
            seed = seed * 1664525u + 1013904223u;
            uint32_t bp = seed >> 18, bw = (seed >> 4) & 63u, x0 = (seed * 7u) % 2100u, y = (seed * 13u) % 2100u, n = 1 + (seed >> 9) % 300u;
            ps2_gs_read_row(vram, psms[k], bp, bw, x0, y, n, rowv);
            for (uint32_t i = 0; i < n; ++i)
                if (rowv[i] != ps2_gs_read_pixel(vram, psms[k], bp, bw, x0 + i, y)) { ok = 0; break; }
        }
    CHECK(ok);
    memset(vram, 0, PS2_GS_VRAM_WORDS * 4u);
}

int main(void) {
    vram = calloc(PS2_GS_VRAM_WORDS, 4);
    ctx.ram = calloc(PS2_RAM_SIZE, 1);
    if (!vram || !ctx.ram) return 2;
    layout();
    read_rows();
    model_vertices_fast();
    transfers();
    transfers_fast();
    transfers_read();
    formats();
    clut();
    packed_and_queue();
    framing();
    display();
    narrow_flush();
    display_fast();
    dma();
    spr_dma();
    fuzz();
    printf("gs: %d checks, %d failures\n", checks, failures);
    free(vram);
    free(ctx.ram);
    return failures ? 1 : 0;
}
