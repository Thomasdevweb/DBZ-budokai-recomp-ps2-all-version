/* DMA pipeline on worker threads (ps2_pipe.h): the threaded path must give
 * exactly what the synchronous path gives.
 *   1. ps2_gif_scan against ps2_gs_gif on random streams (packet ends);
 *   2. two complete systems (DMA, VIF1, VU1, GS), one synchronous, one with
 *      the pipe, fed the same random operations: every value the program
 *      reads, every GS interrupt edge, every primitive and the final state
 *      (GS registers, local memory, VIF1/VU1 state, counters) must match.
 * The VU1 "microprogram" is a C stand-in (no recompiled image needed): it
 * XGKICKs a packet and then overwrites it, which checks that PATH1 data is
 * copied when kicked. Built and run under ThreadSanitizer as well (see
 * THREADS_STUDY.md). */
#include "graphics/ps2_gs.h"
#include "runtime/ps2_hw.h"
#include "runtime/ps2_pipe.h"

#include <setjmp.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++checks; unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %#llx, expected %#llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static uint64_t rng = 0x9e3779b97f4a7c15u;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static void put64(uint8_t* p, uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
static uint64_t gtag(uint32_t nloop, int eop, uint32_t flg, uint32_t nreg) {
    return (uint64_t)nloop | (uint64_t)eop << 15 | (uint64_t)flg << 58 | (uint64_t)nreg << 60;
}

/* ---- 1. scan == GS parser -------------------------------------------------- */
static void scan_matches(void) {
    static uint32_t vram[PS2_GS_VRAM_WORDS];
    static Ps2Gs gs;
    ps2_gs_init(&gs, vram);
    Ps2GifScan s;
    memset(&s, 0, sizeof s);
    static uint8_t buf[16 * 4096];
    int seen = 0;
    for (int round = 0; round < 400; ++round) {
        size_t n = 0;
        seen |= (int)s.events;
        gs.csr_events = 0; /* as a CSR write would clear them */
        s.events = 0;
        while (n < 4000) { /* tags with small loop counts, random register data */
            uint32_t nloop = (uint32_t)(next() % 6), flg = (uint32_t)(next() & 3), nreg = (uint32_t)(next() & 15);
            uint64_t regs = next();
            if (flg == 0 && next() % 4 == 0) regs |= 0xe; /* A+D first: random addresses reach SIGNAL/FINISH */
            put64(buf + 16 * n, gtag(nloop, (int)(next() & 1), flg, nreg));
            put64(buf + 16 * n + 8, regs);
            ++n;
            uint32_t body = flg == 1 ? (nloop * (nreg ? nreg : 16) + 1) / 2 : flg == 0 ? nloop * (nreg ? nreg : 16) : nloop;
            for (uint32_t k = 0; k < body && n < 4096; ++k, ++n) { put64(buf + 16 * n, next() & 0xffff); put64(buf + 16 * n + 8, next() & 0xffff); }
        }
        if (next() % 8 == 0) n -= next() % 5; /* end in the middle of a packet */
        for (size_t at = 0; at < n;) {
            size_t chunk = 1 + (size_t)(next() % 64);
            if (chunk > n - at) chunk = n - at;
            size_t a = ps2_gs_gif(&gs, buf + 16 * at, chunk), b = ps2_gif_scan(&s, buf + 16 * at, chunk);
            CHECK_EQ(b, a);
            CHECK_EQ(ps2_gif_scan_ended(&s), !gs.tag_active && gs.tag_eop);
            CHECK_EQ(s.active, gs.tag_active);
            CHECK_EQ(s.events, gs.csr_events & 3u);
            if (a != b) return;
            at += a;
        }
    }
    CHECK_EQ(seen, 3); /* both events were raised by the streams */
}

/* ---- 2. synchronous vs threaded ------------------------------------------ */
typedef struct Sys {
    Ps2Ctx ctx;
    Ps2Hw hw;
    Ps2Gs gs;
    Ps2Vu vu;
    Ps2Vif1 vif;
    uint32_t* vram;
    uint8_t spr[PS2_SPR_SIZE];
    uint64_t prim_hash, prims;
    uint32_t sig; /* gs_signalled of the kernel */
} Sys;
static Sys sys[2];

static void on_prim(void* u, const Ps2GsPrim* p) {
    Sys* s = (Sys*)u;
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < offsetof(Ps2GsPrim, state); ++i) s->prim_hash = (s->prim_hash ^ b[i]) * 1099511628211u;
    ++s->prims;
}

static const uint8_t fake_code[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
/* stand-in microprogram: XGKICK the packet at the address in mem word 0,
 * then a second one at word 1, then overwrite both packets */
static void fake_run(Ps2Vu* v, uint32_t pc) {
    (void)pc;
    uint32_t a = ps2_vu_rd32(v->mem) & 0x3ffu, b = ps2_vu_rd32(v->mem + 4) & 0x3ffu;
    ps2_vu_xgkick(v, a);
    ps2_vu_xgkick(v, b);
    for (uint32_t k = 0; k < 8; ++k) memset(v->mem + 16u * ((a + k) & 0x3ffu), 0x5a, 16);
}
static const Ps2VuImage images[] = {{0, 8, fake_code, fake_run, "fake"}};

static void sys_init(Sys* s) {
    memset(s, 0, sizeof *s);
    s->vram = (uint32_t*)calloc(PS2_GS_VRAM_WORDS, 4);
    s->ctx.ram = (uint8_t*)calloc(PS2_RAM_SIZE, 1);
    s->ctx.spr = s->spr;
    ps2_gs_init(&s->gs, s->vram);
    s->gs.prim = on_prim;
    s->gs.user = s;
    ps2_hw_install(&s->ctx, &s->hw, &s->gs);
    ps2_vu1_init(&s->vu, &s->gs, images, 1);
    ps2_vif1_init(&s->vif, &s->vu, &s->gs);
    ps2_hw_attach_vif1(&s->ctx, &s->hw, &s->vif);
}

/* the same guest memory write on both systems */
static void put_qw(uint32_t a, uint64_t lo, uint64_t hi) {
    for (int k = 0; k < 2; ++k) { put64(sys[k].ctx.ram + a, lo); put64(sys[k].ctx.ram + a + 8, hi); }
}
static void st(uint32_t a, uint32_t size, uint64_t v) { for (int k = 0; k < 2; ++k) ps2_st(&sys[k].ctx, a, size, v, 0); }
static void ld_same(uint32_t a, uint32_t size) {
    uint64_t x = ps2_ld(&sys[0].ctx, a, size, 0, 0), y = ps2_ld(&sys[1].ctx, a, size, 0, 0);
    CHECK_EQ(y, x);
}

/* a GIF packet of random content at a, nq quadwords at most; returns its size */
static uint32_t gif_packet(uint32_t a, uint32_t nq) {
    uint32_t n = 0;
    while (n + 3 < nq) {
        switch (next() % 6) {
        case 0: { /* A+D: drawing state and events */
            static const uint32_t regs[] = {PS2_GS_PRIM, PS2_GS_RGBAQ, PS2_GS_XYZ2, PS2_GS_XYZ2, PS2_GS_FRAME_1, PS2_GS_SCISSOR_1,
                                            PS2_GS_TEST_1, PS2_GS_TEX0_1, PS2_GS_SIGNAL, PS2_GS_FINISH, PS2_GS_LABEL, PS2_GS_UV};
            uint32_t k = 1 + (uint32_t)(next() % 3);
            put_qw(a + 16 * n++, gtag(k, 0, 0, 1), 0xe);
            for (uint32_t i = 0; i < k; ++i) {
                uint32_t r = regs[next() % (sizeof regs / sizeof regs[0])];
                uint64_t v = next();
                if (r == PS2_GS_PRIM) v &= 0x7;
                if (r == PS2_GS_FRAME_1 || r == PS2_GS_TEX0_1) v &= 0x00000000ffff01ffull;
                put_qw(a + 16 * n++, v, r);
            }
            break;
        }
        case 1: { /* small host -> local transfer */
            put_qw(a + 16 * n++, gtag(4, 0, 0, 1), 0xe);
            put_qw(a + 16 * n++, (uint64_t)((next() % 64) | (1u << 16)) << 32, PS2_GS_BITBLTBUF);
            put_qw(a + 16 * n++, next() & 0x00ff00ff00000000ull, PS2_GS_TRXPOS);
            put_qw(a + 16 * n++, 4 | (uint64_t)1 << 32, PS2_GS_TRXREG);
            put_qw(a + 16 * n++, 0, PS2_GS_TRXDIR);
            if (n + 1 < nq) { put_qw(a + 16 * n++, gtag(1, 0, 2, 0), 0); put_qw(a + 16 * n++, next(), next()); }
            break;
        }
        default: { /* PACKED vertices */
            uint32_t k = 1 + (uint32_t)(next() % 2);
            put_qw(a + 16 * n++, gtag(k, 0, 0, 2), 0x51); /* RGBAQ, XYZ2 */
            for (uint32_t i = 0; i < k && n < nq; ++i) { put_qw(a + 16 * n++, next(), next()); put_qw(a + 16 * n++, next() & 0xffff0000ffffull, next() & 0xffffffffull); }
            break;
        }
        }
    }
    put_qw(a + 16 * n++, gtag(0, 1, 0, 1), 0); /* end of packet */
    return n;
}

static uint64_t vifcode(uint32_t cmd, uint32_t num, uint32_t imm) { return (uint64_t)cmd << 24 | (uint64_t)num << 16 | imm; }
static uint64_t dmatag(uint32_t qwc, uint32_t id, uint32_t addr) { return qwc | (uint64_t)id << 28 | (uint64_t)addr << 32; }

/* VIF1 chain at 0x200000 (TTE): MPG of the stand-in, UNPACK of the kick
 * addresses and two GIF packets into VU memory, MSCAL, a DIRECT packet. */
static void vif_chain(void) {
    uint32_t a = 0x200000, n = 0;
    uint32_t pa = 16 + (uint32_t)(next() % 900), pb = 16 + (uint32_t)(next() % 900);
    /* MPG 1 instruction at 0 */
    put_qw(a + 16 * n++, dmatag(1, 1, 0), vifcode(0, 0, 0) | vifcode(0x4a, 1, 0) << 32);
    put_qw(a + 16 * n++, 0x8877665544332211ull, 0);
    /* UNPACK V4-32 of the two addresses at qword 0 */
    put_qw(a + 16 * n++, dmatag(1, 1, 0), vifcode(0x01, 0, 0x0404) | vifcode(0x6c, 1, 0) << 32);
    put_qw(a + 16 * n++, pa | (uint64_t)pb << 32, 0);
    /* two packets of 6 qwords at pa and pb (UNPACK V4-32) */
    uint32_t pk[2] = {pa, pb};
    for (int p = 0; p < 2; ++p) {
        uint32_t at = 0x300000 + 0x1000u * (uint32_t)p;
        uint32_t len = gif_packet(at, 6);
        put_qw(a + 16 * n++, dmatag(len, 3, at), vifcode(0, 0, 0) | vifcode(0x6c, len & 0xff, pk[p]) << 32); /* ref */
    }
    put_qw(a + 16 * n++, dmatag(0, 1, 0), vifcode(0, 0, 0) | vifcode(0x14, 0, 0) << 32); /* MSCAL 0 */
    /* DIRECT */
    uint32_t len = gif_packet(0x310000, 12);
    put_qw(a + 16 * n++, dmatag(len, 3, 0x310000), vifcode(0, 0, 0) | vifcode(0x50, 0, len) << 32);
    put_qw(a + 16 * n++, dmatag(0, 7, 0), vifcode(0x07, 0, (uint32_t)(next() & 0xffff)) | vifcode(0, 0, 0) << 32); /* MARK, end */
    st(0xb0009030u, 4, a);
    st(0xb0009020u, 4, 0);
    st(0xb0009000u, 4, 0x145); /* DIR | chain | TTE | STR */
}

static void gif_dma(void) {
    uint32_t at = 0x100000 + 0x8000u * (uint32_t)(next() % 8);
    uint32_t len = gif_packet(at, 4 + (uint32_t)(next() % 120));
    st(0xb000a010u, 4, at);
    st(0xb000a020u, 4, len);
    st(0xb000a000u, 4, 0x101);
}

static void irq_both(void) {
    int r0 = ps2_hw_gs_irq(&sys[0].hw, &sys[0].sig), r1 = ps2_hw_gs_irq(&sys[1].hw, &sys[1].sig);
    CHECK_EQ(r1, r0);
}

static int readbacks;
static void equivalence(void) {
    for (int k = 0; k < 2; ++k) sys_init(&sys[k]);
    CHECK(ps2_hw_pipe_start(&sys[1].hw));
    static const uint32_t imrs[] = {0xff00, 0xff00, 0xfc00, 0xfe00, 0x0000};
    for (int op = 0; op < 6000; ++op) {
        switch (next() % 17) {
        case 0: case 1: case 2: gif_dma(); break;
        case 3: case 4: vif_chain(); break;
        case 5: { /* GIF FIFO, one packet */
            static uint8_t q[16 * 64]; /* gif_packet may pass nq by a few quadwords */
            uint32_t len = gif_packet(0x380000, 16);
            memcpy(q, sys[0].ctx.ram + 0x380000, 16 * len);
            for (uint32_t i = 0; i < len; ++i) { uint64_t lo, hi; memcpy(&lo, q + 16 * i, 8); memcpy(&hi, q + 16 * i + 8, 8); st(0xb0006000u, 8, lo); st(0xb0006008u, 8, hi); }
            break;
        }
        case 6: /* privileged registers */
            switch (next() % 6) {
            case 0: st(0xb2001000u, 8, next() & 0x1f); break;                          /* CSR: clear events */
            case 1: st(0xb2001000u, 8, (next() % 16 == 0) ? 0x200 : 0); break;        /* CSR RESET now and then */
            case 2: st(0xb2001010u, 8, imrs[next() % 5]); break;                       /* IMR */
            case 3: st(0xb2000090u, 8, next() & 0x7ffffff01ffull); break;              /* DISPFB2 */
            case 4: st(0xb2001080u, 4, (uint32_t)next()); st(0xb2001084u, 4, (uint32_t)next()); break; /* SIGLBLID */
            default: st(0xb2000000u, 8, next() & 3); break;                            /* PMODE */
            }
            break;
        case 7: if (next() % 8 == 0) st(0xb0003000u, 4, 1); break; /* GIF_CTRL RST */
        case 8: st(0xb0003c30u, 4, (uint32_t)next()); break;    /* VIF1 MARK */
        case 9: ld_same(0xb0003c00u, 4); ld_same(0xb0003c30u, 4); ld_same(0xb0003c60u, 4); ld_same(0xb0003cc0u, 4); break;
        case 10: ld_same(0xb2001000u, 8); ld_same(0xb2001080u, 8); ld_same(0xb2001010u, 8); ld_same(0xb2000090u, 8); break;
        case 11: for (int k = 0; k < 2; ++k) { sys[k].gs.csr_sys |= 8u; sys[k].gs.csr_field ^= 1u; } break; /* VBLANK of the kernel */
        case 12: { /* ctc2 FBRST (vi28) */
            uint32_t v = (uint32_t)next() & 0x0f0f;
            v &= ~0x0404u; /* no debug halt bits: the stand-in has no D/T bits anyway */
            for (int k = 0; k < 2; ++k) sys[k].ctx.cop2_ctrl(&sys[k].ctx, 28, 1, &v);
            break;
        }
        case 13: /* now and then, random VIF1 words (undefined commands stop the rest of a quadword) */
            if (next() % 4 == 0) {
                for (uint32_t i = 0; i < 8; ++i) put_qw(0x390000 + 16 * i, next() & 0x1f7f00ff1f7f00ffull, next() & 0x1f7f00ff1f7f00ffull); /* commands 0..0x1f: no UNPACK (see KNOWN_ISSUES) */
                st(0xb0009010u, 4, 0x390000);
                st(0xb0009020u, 4, 8);
                st(0xb0009000u, 4, 0x101);
                st(0xb0003c10u, 4, 1); /* VIF1 FBRST.RST */
                st(0xb0003000u, 4, 1); /* GIF_CTRL RST */
            }
            break;
        case 14: { /* GS -> EE read-back (DEC-050): local memory as drawn so far, read through channel 1 */
            uint32_t at = 0x3a0000, n = 0;
            put_qw(at + 16 * n++, gtag(4, 1, 0, 1), 0xe);
            put_qw(at + 16 * n++, (uint64_t)(next() % 64) | (uint64_t)1 << 16, PS2_GS_BITBLTBUF); /* SBP, SBW 1, PSMCT32 */
            put_qw(at + 16 * n++, next() & 0x003f003full, PS2_GS_TRXPOS);
            put_qw(at + 16 * n++, 4 | (uint64_t)2 << 32, PS2_GS_TRXREG);                        /* 4 x 2 pixels = 2 qwords */
            put_qw(at + 16 * n++, 1, PS2_GS_TRXDIR);
            st(0xb000a010u, 4, at);
            st(0xb000a020u, 4, n);
            st(0xb000a000u, 4, 0x101);
            st(0xb0003c00u, 4, 1u << 23); /* VIF1_STAT.FDR */
            st(0xb0009010u, 4, 0x3b0000);
            st(0xb0009020u, 4, 2);
            st(0xb0009000u, 4, 0x100);    /* to memory, normal, STR */
            st(0xb0003c00u, 4, 0);
            ++readbacks;
            CHECK(memcmp(sys[0].ctx.ram + 0x3b0000, sys[1].ctx.ram + 0x3b0000, 32) == 0);
            break;
        }
        default: irq_both(); break;
        }
    }
    irq_both();
    CHECK(readbacks > 100);
    CHECK_EQ(sys[1].hw.read_qwords, sys[0].hw.read_qwords);
    CHECK(sys[0].hw.read_qwords > 0);
    ps2_hw_pipe_stop(&sys[1].hw);
    CHECK(sys[1].hw.pipe == NULL);
    CHECK(sys[0].gs.prims > 100);
    CHECK(sys[0].vu.kicks > 100);
    CHECK_EQ(sys[1].sig, sys[0].sig);
    CHECK_EQ(sys[1].prims, sys[0].prims);
    CHECK_EQ(sys[1].prim_hash, sys[0].prim_hash);
    CHECK(memcmp(sys[0].gs.reg, sys[1].gs.reg, sizeof sys[0].gs.reg) == 0);
    CHECK(memcmp(sys[0].gs.priv, sys[1].gs.priv, sizeof sys[0].gs.priv) == 0);
    CHECK(memcmp(sys[0].vram, sys[1].vram, PS2_GS_VRAM_BYTES) == 0);
    CHECK_EQ(sys[1].gs.csr_events, sys[0].gs.csr_events);
    CHECK_EQ(sys[1].gs.csr_sys, sys[0].gs.csr_sys);
    CHECK_EQ(sys[1].gs.packets, sys[0].gs.packets);
    CHECK_EQ(sys[1].gs.image_qwords, sys[0].gs.image_qwords);
    CHECK_EQ(sys[1].gs.reg_writes, sys[0].gs.reg_writes);
    CHECK_EQ(sys[1].gs.tag_active, sys[0].gs.tag_active);
    CHECK(memcmp(sys[0].gs.unsupported, sys[1].gs.unsupported, sizeof sys[0].gs.unsupported) == 0);
    CHECK(memcmp(sys[0].vu.mem, sys[1].vu.mem, sizeof sys[0].vu.mem) == 0);
    CHECK_EQ(sys[1].vu.kicks, sys[0].vu.kicks);
    CHECK_EQ(sys[1].vu.kick_qwords, sys[0].vu.kick_qwords);
    CHECK_EQ(sys[1].vu.runs, sys[0].vu.runs);
    CHECK_EQ(sys[1].vu.fbrst, sys[0].vu.fbrst);
    CHECK(memcmp(sys[0].vu.unsupported, sys[1].vu.unsupported, sizeof sys[0].vu.unsupported) == 0);
    CHECK_EQ(sys[1].vif.words_in, sys[0].vif.words_in);
    CHECK_EQ(sys[1].vif.direct_qwords, sys[0].vif.direct_qwords);
    CHECK_EQ(sys[1].vif.unpacked, sys[0].vif.unpacked);
    CHECK_EQ(sys[1].vif.mark, sys[0].vif.mark);
    CHECK(memcmp(sys[0].vif.unsupported, sys[1].vif.unsupported, sizeof sys[0].vif.unsupported) == 0);
    CHECK_EQ(sys[1].hw.dma_qwords, sys[0].hw.dma_qwords);
    printf("pipe: prims=%llu kicks=%llu packets=%llu signal_bits=%x\n", (unsigned long long)sys[0].gs.prims,
           (unsigned long long)sys[0].vu.kicks, (unsigned long long)sys[0].gs.packets, sys[0].gs.csr_events);
    for (int k = 0; k < 2; ++k) { free(sys[k].vram); free(sys[k].ctx.ram); }
}

/* GS readback (DEC-050) on both systems: random drawing and a host -> local
 * transfer by channel 2, then the game's sequence (BITBLTBUF/TRXPOS/TRXREG/
 * TRXDIR = 1 by VIF1 DIRECT on channel 1, VIF1_STAT.FDR = 1, channel 1 "to
 * memory"); the RAM destination must match, and match the uploaded data. */
static void readback(void) {
    for (int k = 0; k < 2; ++k) sys_init(&sys[k]);
    CHECK(ps2_hw_pipe_start(&sys[1].hw));
    sys[1].hw.read_late = 0x160000; /* DEC-165: the small reads land late */
    int same = 1, data_ok = 1, late = 0;
    for (int round = 0; round < 400; ++round) {
        for (int i = 0; i < 4; ++i) gif_dma();
        uint32_t bp = (uint32_t)(next() % 8000), bw = 1 + (uint32_t)(next() % 10), x = (uint32_t)(next() % 200), y = (uint32_t)(next() % 200);
        uint32_t w = 4 * (1 + (uint32_t)(next() % 16)), h = 1 + (uint32_t)(next() % 16), nq = w * h / 4;
        uint32_t a = 0x120000, n = 0;
        put_qw(a + 16 * n++, gtag(4, 0, 0, 1), 0xe);
        put_qw(a + 16 * n++, (uint64_t)bp << 32 | (uint64_t)bw << 48, PS2_GS_BITBLTBUF);
        put_qw(a + 16 * n++, (uint64_t)x << 32 | (uint64_t)y << 48, PS2_GS_TRXPOS);
        put_qw(a + 16 * n++, w | (uint64_t)h << 32, PS2_GS_TRXREG);
        put_qw(a + 16 * n++, 0, PS2_GS_TRXDIR);
        put_qw(a + 16 * n++, gtag(nq, 1, 2, 0), 0);
        for (uint32_t i = 0; i < nq; ++i) put_qw(a + 16 * n++, next(), next());
        st(0xb000a010u, 4, a); st(0xb000a020u, 4, n); st(0xb000a000u, 4, 0x101);
        int drawn = (int)(next() % 2);
        if (drawn) gif_dma();                                /* more drawing queued after it */
        uint32_t c = 0x140000, m = 0;
        put_qw(c + 16 * m++, dmatag(5, 7, 0), vifcode(0, 0, 0) | vifcode(0x50, 0, 5) << 32); /* end, DIRECT 5 */
        put_qw(c + 16 * m++, gtag(4, 1, 0, 1), 0xe);
        put_qw(c + 16 * m++, (uint64_t)bp | (uint64_t)bw << 16, PS2_GS_BITBLTBUF);
        put_qw(c + 16 * m++, (uint64_t)x | (uint64_t)y << 16, PS2_GS_TRXPOS);
        put_qw(c + 16 * m++, w | (uint64_t)h << 32, PS2_GS_TRXREG);
        put_qw(c + 16 * m++, 1, PS2_GS_TRXDIR);
        st(0xb0009030u, 4, c); st(0xb0009020u, 4, 0); st(0xb0009000u, 4, 0x145); /* DIR | chain | TTE | STR */
        st(0xb0003c00u, 4, 0x00800000u);
        for (int k = 0; k < 2; ++k) memset(sys[k].ctx.ram + 0x160000, 0xee, 16 * nq + 16);
        st(0xb0009010u, 4, 0x160000); st(0xb0009020u, 4, nq); st(0xb0009000u, 4, 0x100);
        st(0xb0003c00u, 4, 0);
        static uint8_t sent[16 * 1024];
        memcpy(sent, sys[0].ctx.ram + a + 16 * 6, 16 * nq); /* the drawing below reuses that memory */
        if (sys[1].hw.read_dst) {
            ++late;
            for (int i = 0; i < 3; ++i) gif_dma(); /* drawn after the read: must not show in it */
            ps2_hw_read_finish(&sys[1].hw);
        }
        if (memcmp(sys[0].ctx.ram + 0x160000, sys[1].ctx.ram + 0x160000, 16 * nq + 16) != 0) same = 0;
        if (!drawn && memcmp(sys[0].ctx.ram + 0x160000, sent, 16 * nq) != 0) data_ok = 0;
        if (sys[0].ctx.ram[0x160000 + 16 * nq] != 0xee) data_ok = 0;
    }
    CHECK(same);
    CHECK(data_ok);
    CHECK(late > 0);
    CHECK_EQ(sys[0].hw.read_qwords, sys[1].hw.read_qwords);
    CHECK(sys[0].hw.read_qwords > 0);
    CHECK_EQ(sys[0].hw.unsupported[PS2_HWU_DMA_READ], 0);
    ps2_hw_pipe_stop(&sys[1].hw);
    CHECK(memcmp(sys[0].vram, sys[1].vram, PS2_GS_VRAM_BYTES) == 0);
    for (int k = 0; k < 2; ++k) { free(sys[k].vram); free(sys[k].ctx.ram); }
}

/* An event raised while masked must not interrupt when unmasked later (the
 * kernel signals each event once): the threaded path finds the masked
 * state in the GS worker's log. */
static void masked_then_unmasked(void) {
    for (int k = 0; k < 2; ++k) sys_init(&sys[k]);
    CHECK(ps2_hw_pipe_start(&sys[1].hw));
    st(0xb2001010u, 8, 0xff00);              /* all masked */
    irq_both();
    put_qw(0x100000, gtag(1, 1, 0, 1), 0xe);  /* SIGNAL */
    put_qw(0x100010, 1, PS2_GS_SIGNAL);
    st(0xb000a010u, 4, 0x100000); st(0xb000a020u, 4, 2); st(0xb000a000u, 4, 0x101);
    irq_both();                               /* masked: no edge, SIGNAL recorded */
    st(0xb2001010u, 8, 0xfe00);              /* SIGNAL unmasked */
    irq_both();                               /* already signalled: no interrupt */
    CHECK_EQ(ps2_hw_gs_irq(&sys[1].hw, &sys[1].sig), 0);
    st(0xb2001000u, 8, 1);                    /* cleared */
    irq_both();
    put_qw(0x100020, gtag(1, 1, 0, 1), 0xe);
    put_qw(0x100030, 2, PS2_GS_SIGNAL);
    st(0xb000a010u, 4, 0x100020); st(0xb000a020u, 4, 2); st(0xb000a000u, 4, 0x101);
    int r0 = ps2_hw_gs_irq(&sys[0].hw, &sys[0].sig), r1 = ps2_hw_gs_irq(&sys[1].hw, &sys[1].sig);
    CHECK_EQ(r0, 1);                          /* a new SIGNAL, unmasked */
    CHECK_EQ(r1, 1);
    ps2_hw_pipe_stop(&sys[1].hw);
    for (int k = 0; k < 2; ++k) { free(sys[k].vram); free(sys[k].ctx.ram); }
}

int main(void) {
    scan_matches();
    masked_then_unmasked();
    readback();
    equivalence();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
