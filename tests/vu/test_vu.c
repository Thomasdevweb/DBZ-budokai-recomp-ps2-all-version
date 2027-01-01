/* Milestone 5.4 tests: recompiled VU1 microprograms (tests/vu/<name>.vsm,
 * assembled by tools/vuasm and recompiled by ps2-vurecomp at build time),
 * VIF1 commands and UNPACK formats, DMA channel 1, COP2 control.
 * Expected values are worked out by hand from the documented rules
 * (docs/technical/VU1_PHASE5.md), not produced by the code under test. */
#include "graphics/ps2_gs.h"
#include "runtime/ps2_hw.h"
#include "runtime/ps2_float.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const Ps2VuImage ps2_vu1_images[];
extern const size_t ps2_vu1_image_count;

static int failures, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { ++checks; unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %#llx, expected %#llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)
#define CHECK_VF(r, x, y, z, w) do { CHECK_EQ(vu.vf[r][0], x); CHECK_EQ(vu.vf[r][1], y); CHECK_EQ(vu.vf[r][2], z); CHECK_EQ(vu.vf[r][3], w); } while (0)

/* IEEE single bits of exactly representable constants */
#define F0 0x00000000u
#define F05 0x3f000000u
#define F1 0x3f800000u
#define F15 0x3fc00000u
#define F2 0x40000000u
#define F25 0x40200000u
#define F3 0x40400000u
#define F35 0x40600000u
#define F4 0x40800000u
#define F45 0x40900000u
#define F5 0x40a00000u
#define F6 0x40c00000u
#define F75 0x40f00000u
#define F8 0x41000000u
#define F10 0x41200000u
#define F12 0x41400000u
#define FM1 0xbf800000u
#define FM2 0xc0000000u
#define FM3 0xc0400000u

static Ps2Vu vu;
static uint32_t* vram;
static Ps2Gs gs;

static const Ps2VuImage* image(const char* name) {
    for (size_t k = 0; k < ps2_vu1_image_count; ++k)
        if (strcmp(ps2_vu1_images[k].name, name) == 0) return &ps2_vu1_images[k];
    printf("FAIL: no image %s\n", name);
    exit(1);
}
static void load(const char* name) {
    const Ps2VuImage* im = image(name);
    ps2_vu1_mpg(&vu, im->base / 8u, im->code, im->size / 8u);
}
static void reset_vu(void) { ps2_vu1_init(&vu, NULL, ps2_vu1_images, ps2_vu1_image_count); }
static void setq(uint32_t q, uint32_t x, uint32_t y, uint32_t z, uint32_t w) {
    uint32_t v[4] = {x, y, z, w};
    for (int k = 0; k < 4; ++k) ps2_vu_wr32(ps2_vu_qw(&vu, q) + 4 * k, v[k]);
}
static uint32_t memw(uint32_t q, unsigned lane) { return ps2_vu_rd32(ps2_vu_qw(&vu, q) + 4 * lane); }
static int clean(void) {
    for (int k = 0; k < PS2_VUU_COUNT; ++k)
        if (vu.unsupported[k]) return 0;
    return 1;
}

static void arith(void) {
    reset_vu();
    load("arith");
    setq(0, F1, F2, F3, F4);
    setq(1, F05, F15, FM1, F2);
    vu.q = F3;
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK(clean());
    CHECK_VF(3, F15, F35, F2, F6);   /* add */
    CHECK_VF(4, F05, F05, F4, F2);   /* sub */
    CHECK_VF(5, F05, F3, FM3, F8);   /* mul */
    CHECK_VF(6, F15, F3, F45, F6);   /* mulbc .y = 1.5 */
    CHECK_VF(7, F2, F4, F6, F8);     /* muli, I = 2 */
    CHECK_VF(8, F1, F2, F3, F4);     /* max */
    CHECK_VF(9, F05, F15, FM1, F2);  /* mini */
    CHECK_VF(10, F25, F5, F75, F10); /* ACC (2,4,6,8) + vf1 * 0.5 */
    CHECK_VF(11, F15, F0, F45, F0);  /* .xz of ACC - vf1 * 0.5 */
    CHECK_VF(12, F0, F0, F0, F4);    /* .w = vf0.w (1) + 3 */
    CHECK_VF(13, F05, F15, F1, F2);  /* abs */
    CHECK_VF(14, 8, 24, 0xfffffff0u, 32); /* ftoi4 */
    CHECK_VF(15, F05, F15, FM1, F2);  /* itof4 */
    CHECK_VF(16, 0, 1, 0xffffffffu, 2); /* ftoi0 truncates */
    CHECK_VF(17, F0, F1, FM1, F2);    /* itof0 */
    CHECK_VF(18, F15, F35, F2, F6);   /* upper read vf1 before the lower move wrote it */
    CHECK_VF(1, F0, F0, F0, F1);      /* lower move vf1 = vf0 */
    CHECK_VF(19, F05, F15, FM1, F3);  /* both halves write vf19: the upper result is kept */
    CHECK_VF(20, F15, FM1, F2, F05);  /* mr32 */
    CHECK_VF(21, F1, F15, F1, F2);    /* maxbc with vf0.w */
    CHECK_EQ(vu.vf[22][0], F3);       /* addq: Q */
    CHECK_EQ(vu.tpc, 0xd0);       /* E bit on pair 24: delay slot 25, then stop */
}

static void intbr(void) {
    reset_vu();
    load("intbr");
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK(clean());
    CHECK_EQ(vu.vi[1], 0);
    CHECK_EQ(vu.vi[2], 15);      /* 5+4+3+2+1: ibne sees the value isubiu just wrote */
    CHECK_EQ(vu.vi[3], 5);       /* delay slot runs on every iteration, taken or not */
    CHECK_EQ(vu.vi[4], 7);       /* bal delay slot */
    CHECK_EQ(vu.vi[5], 9);       /* sub: 7 + 1, then jr delay slot + 1 */
    CHECK_EQ(vu.vi[15], 0x8);    /* bal link: (pc + 16) / 8 with bal at 0x30 */
    CHECK_EQ(vu.vi[6], 0x7fff);
    CHECK_EQ(vu.vi[7], 0xfff0);
    CHECK_EQ(vu.vi[8], 0);       /* skipped by ibltz */
    CHECK_EQ(vu.vi[9], 0);       /* ibgez not taken, iblez taken, ibgtz not taken */
    CHECK_EQ(vu.vi[10], 0x8001);
    CHECK_EQ(vu.vi[11], 0x7ff0);
    CHECK_EQ(vu.vi[12], 0xfff0);
    CHECK_EQ(vu.vi[13], 2);      /* ibeq delay slot ran, the next one was skipped */
    CHECK_EQ(vu.vi[0], 0);
}

static void mem(void) {
    reset_vu();
    load("mem");
    for (uint32_t q = 0; q < 1024; ++q) setq(q, 4 * q, 4 * q + 1, 4 * q + 2, 4 * q + 3);
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK(clean());
    CHECK_VF(1, 8, 9, 10, 11);
    CHECK_VF(2, 8, 9, 10, 11);
    CHECK_VF(3, 4, 5, 6, 7);
    CHECK_EQ(vu.vi[1], 2);
    CHECK_EQ(vu.vi[2], 16);
    CHECK_EQ(memw(16, 0), 4); CHECK_EQ(memw(16, 1), 9); CHECK_EQ(memw(16, 2), 10); CHECK_EQ(memw(16, 3), 7);
    CHECK_EQ(memw(17, 0), 8); CHECK_EQ(memw(17, 3), 11);
    CHECK_EQ(vu.vi[3], 9);
    CHECK_EQ(memw(18, 0), 0x7abc); CHECK_EQ(memw(18, 1), 73); CHECK_EQ(memw(18, 2), 0x7abc); CHECK_EQ(memw(18, 3), 75);
    CHECK_EQ(vu.vi[5], 10);
    CHECK_EQ(memw(2, 3), 0x7abc); CHECK_EQ(memw(2, 2), 10);
    CHECK_VF(4, 0, 1, 2, 3);     /* address 0x400 wraps to 0 */
    CHECK_VF(5, 0xfffffffeu, 0xfffffffeu, 0xfffffffeu, 0xfffffffeu);
    CHECK_EQ(vu.vi[8], 11);
    CHECK_EQ(memw(3, 0), 0); CHECK_EQ(memw(3, 3), F1); /* vf0 stored as (0,0,0,1) */
}

static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static void latency(void) {
    reset_vu();
    load("latency");
    setq(0, F6, F3, F0, F0);
    setq(1, F2, FM2, F05, F1);
    setq(2, F0, F0, FM3, F1);
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK(clean());
    CHECK_VF(2, F12, F6, F0, F0);   /* 1 cycle after div: old Q (2) */
    CHECK_VF(4, F12, F6, F0, F0);   /* 6 cycles after: still old */
    CHECK_VF(3, F3, F15, F0, F0);   /* 7 cycles after: new Q (0.5) */
    CHECK_EQ(vu.q_early, 2);
    CHECK_EQ(vu.vi[1 + 0], 1);      /* final fcor: (0x260 | 0xfffd9f) == 0xffffff */
    CHECK_EQ(vu.vi[2], 0x09);       /* 4 cycles after the first clipw: +x, -y */
    CHECK_EQ(vu.vi[3], 0x260);      /* both: 0x09 << 6 | -z */
    CHECK_EQ(vu.vi[4], 1);          /* fceq 0x260 */
    CHECK_EQ(vu.vi[5], 0);          /* fcand 0x1000 */
    CHECK_EQ(vu.vi[6], 0x456);      /* fcset 0x123456, fcget = low 12 bits */
    CHECK_EQ(vu.vi[7], 0x589);      /* clipw visible after the 3-cycle FMAC stall: (0x123456 << 6 | 0x09) & 0xfff */
    CHECK_EQ(vu.clip_early, 2);     /* fcget 3 cycles after clipw (vi1 then 0), and 4 cycles after the first one */
}

/* DEC-187: the MAC flags an fmand reads are those of the instruction issued
 * 4 cycles before it, or of the last one before that. */
static void mac(void) {
    reset_vu();
    load("mac");
    setq(0, fbits(1), fbits(2), fbits(3), F1);
    setq(1, fbits(4), fbits(-5), fbits(6), F1);
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK(clean());
    CHECK_EQ(vu.vf[3][0], fbits(27)); CHECK_EQ(vu.vf[3][1], fbits(6)); CHECK_EQ(vu.vf[3][2], fbits(-13));
    CHECK_EQ(vu.vi[1], 0x0f);  /* 2 cycles after opmsub: the sub (four zeros) */
    CHECK_EQ(vu.vi[2], 0x20);  /* 3 after: opmula, z = -5 */
    CHECK_EQ(vu.vi[3], 0x20);  /* 4 after: opmsub, z = -13, mask z sign */
    CHECK_EQ(vu.vi[4], 0x0c);  /* add.xy: only the fields of its dest */
    CHECK_EQ(vu.vi[5], 0x0c);  /* max does not write the flags */
    CHECK_EQ(vu.vi[6], 0x40);  /* after the 3-cycle stall: the add before it, y = -3 */

    reset_vu();
    load("macbad");
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK_EQ(vu.unsupported[PS2_VUU_MAC], 1);
    CHECK_EQ(vu.vi[1], 0);
    CHECK(ps2_vu1_start(&vu, 0x40));
    CHECK_EQ(vu.unsupported[PS2_VUU_INSN], 1);
    CHECK_EQ(vu.last_unsupported_pc, 0x68);
}

/* Expected cycle count, by pair (cost = 1 + static FMAC stall, latency 4):
 * lq 1; div waits vf1 (+4) 5; waitq 6 -> Q ready 12; rsqrt 13 (Q at 26);
 * 9 nops 22; mulq 23 (old Q); waitq 24 -> 26; mulq 27; iaddiu 28;
 * ibgez 29; delay 30; iaddiu vi2 31; vi3 32; add vf4 33; add vf5 waits
 * vf4 (+4) 37; e 38; delay 39; then the drain adds 64. */
static void timing(void) {
    reset_vu();
    load("timing");
    setq(0, F4, F1, F2, F0);
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK(clean());
    CHECK_VF(2, F8, F2, F4, F0);           /* 10 cycles after rsqrt: old Q (2) */
    CHECK_VF(3, F2, F05, F1, F0);          /* after waitq: 1 / sqrt(4) */
    CHECK_EQ(vu.q_early, 1);
    CHECK_EQ(vu.vi[1], 0x8000);
    CHECK_EQ(vu.vi[2], 1);                 /* ibgez not taken on 0x8000 (negative) */
    CHECK_EQ(vu.vi[3], 1);
    CHECK_VF(5, 0x41800000u, F4, F8, F0);
    CHECK_EQ(vu.cyc, 39 + 64);            /* + the end-of-program drain (ps2_vu_drain) */
}

static void ebit(void) {
    reset_vu();
    load("ebit");
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK_EQ(vu.vi[1], 1); CHECK_EQ(vu.vi[2], 2); CHECK_EQ(vu.vi[3], 3); /* E bit delay slot runs */
    CHECK_EQ(vu.vi[4], 0);
    CHECK_EQ(vu.tpc, 0x18);
    CHECK(ps2_vu1_start(&vu, vu.tpc)); /* MSCNT: D bit ignored with FBRST.DE1 clear */
    CHECK_EQ(vu.vi[4], 4); CHECK_EQ(vu.vi[5], 5);
    CHECK_EQ(vu.tpc, 0x30);
    CHECK(clean());
    vu.fbrst = 0x400;                  /* DE1: the D bit halts */
    vu.vi[4] = 0;
    CHECK(ps2_vu1_start(&vu, 0x18));
    CHECK_EQ(vu.unsupported[PS2_VUU_DEBUG], 1);
    CHECK_EQ(vu.vi[4], 0);
}

static void kick_and_lookup(void) {
    memset(vram, 0, PS2_GS_VRAM_BYTES);
    ps2_gs_init(&gs, vram);
    reset_vu();
    vu.gs = &gs;
    load("kick");
    /* q8: GIF tag NLOOP 1, EOP, PACKED, NREG 1, REGS A+D; q9: FOGCOL (0x3d) = 0x123456 */
    setq(8, 0x8001u, 0x10000000u, 0xeu, 0);
    setq(9, 0x123456u, 0, 0x3du, 0);
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK(clean());
    CHECK_EQ(gs.reg[0x3d], 0x123456u);
    CHECK_EQ(vu.kicks, 1);
    CHECK_EQ(vu.kick_qwords, 2);
    /* micro memory changed: no image matches any more */
    uint8_t junk[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    ps2_vu1_mpg(&vu, 0, junk, 1);
    CHECK(!ps2_vu1_start(&vu, 0));
    CHECK_EQ(vu.unsupported[PS2_VUU_NO_IMAGE], 1);
    /* runaway loop */
    reset_vu();
    load("spin");
    vu.max_pairs = 1000;
    CHECK(ps2_vu1_start(&vu, 0));
    CHECK_EQ(vu.unsupported[PS2_VUU_RUNAWAY], 1);
    /* start address outside the image */
    reset_vu();
    load("kick");
    CHECK(ps2_vu1_start(&vu, 0x800));
    CHECK_EQ(vu.unsupported[PS2_VUU_PC], 1);
}

/* ---- VIF1 ----------------------------------------------------------------- */
static Ps2Vif1 vif;
static uint32_t st[4096];
static size_t nst;
static void w(uint32_t x) { st[nst++] = x; }
static void feed(void) {
    uint8_t b[4 * 4096];
    for (size_t i = 0; i < nst; ++i) ps2_vu_wr32(b + 4 * i, st[i]);
    ps2_vif1_words(&vif, b, nst);
    nst = 0;
}
static uint32_t vc(uint32_t cmd, uint32_t num, uint32_t imm) { return cmd << 24 | num << 16 | imm; }
static void reset_vif(void) {
    memset(vram, 0, PS2_GS_VRAM_BYTES);
    ps2_gs_init(&gs, vram);
    reset_vu();
    vu.gs = &gs;
    ps2_vif1_init(&vif, &vu, &gs);
    for (uint32_t q = 0; q < 1024; ++q) setq(q, 0xaaaaaaaau, 0xaaaaaaaau, 0xaaaaaaaau, 0xaaaaaaaau);
    nst = 0;
}
static int vif_clean(void) {
    for (int k = 0; k < PS2_VIFU_COUNT; ++k)
        if (vif.unsupported[k]) return 0;
    return 1;
}

static void unpack(void) {
    reset_vif();
    w(vc(0x60, 2, 4)); w(0x11111111u); w(0x22222222u);                /* S-32 */
    w(vc(0x65, 1, 6)); w(0xffff0001u);                                /* V2-16 signed */
    w(vc(0x65, 1, 0x4000 | 7)); w(0xffff0001u);                       /* V2-16 unsigned */
    w(vc(0x68, 1, 8)); w(1); w(2); w(3);                              /* V3-32 */
    w(vc(0x6c, 2, 9)); for (uint32_t i = 0; i < 8; ++i) w(100 + i);   /* V4-32 */
    w(vc(0x6d, 1, 11)); w(0x00020001u); w(0xfffe0003u);               /* V4-16 signed */
    w(vc(0x6e, 1, 12)); w(0x80ff0201u);                               /* V4-8 signed */
    w(vc(0x6e, 1, 0x4000 | 13)); w(0x80ff0201u);                      /* V4-8 unsigned */
    w(vc(0x62, 3, 14)); w(0x00830201u);                               /* S-8: 3 bytes + padding */
    w(vc(0x61, 3, 17)); w(0x00020001u); w(0x00008003u);               /* S-16: 3 halfwords + padding */
    w(vc(0x69, 1, 20)); w(0x00020001u); w(0x00000003u);               /* V3-16: 3 halfwords + padding */
    w(vc(0x6a, 1, 21)); w(0x00030201u);                               /* V3-8 */
    w(vc(0x66, 1, 22)); w(0x0000ff01u);                               /* V2-8 */
    w(vc(0x00, 0, 0));
    feed();
    CHECK(vif_clean());
    CHECK_EQ(vif.left, 0);
    for (unsigned l = 0; l < 4; ++l) { CHECK_EQ(memw(4, l), 0x11111111u); CHECK_EQ(memw(5, l), 0x22222222u); }
    CHECK_EQ(memw(6, 0), 1); CHECK_EQ(memw(6, 1), 0xffffffffu); CHECK_EQ(memw(6, 2), 0xaaaaaaaau); CHECK_EQ(memw(6, 3), 0xaaaaaaaau);
    CHECK_EQ(memw(7, 0), 1); CHECK_EQ(memw(7, 1), 0xffffu);
    CHECK_EQ(memw(8, 0), 1); CHECK_EQ(memw(8, 1), 2); CHECK_EQ(memw(8, 2), 3); CHECK_EQ(memw(8, 3), 0xaaaaaaaau);
    for (unsigned l = 0; l < 4; ++l) { CHECK_EQ(memw(9, l), 100 + l); CHECK_EQ(memw(10, l), 104 + l); }
    CHECK_EQ(memw(11, 0), 1); CHECK_EQ(memw(11, 1), 2); CHECK_EQ(memw(11, 2), 3); CHECK_EQ(memw(11, 3), 0xfffffffeu);
    CHECK_EQ(memw(12, 0), 1); CHECK_EQ(memw(12, 1), 2); CHECK_EQ(memw(12, 2), 0xffffffffu); CHECK_EQ(memw(12, 3), 0xffffff80u);
    CHECK_EQ(memw(13, 2), 0xffu); CHECK_EQ(memw(13, 3), 0x80u);
    for (unsigned l = 0; l < 4; ++l) { CHECK_EQ(memw(14, l), 1); CHECK_EQ(memw(15, l), 2); CHECK_EQ(memw(16, l), 0xffffff83u); }
    for (unsigned l = 0; l < 4; ++l) { CHECK_EQ(memw(17, l), 1); CHECK_EQ(memw(18, l), 2); CHECK_EQ(memw(19, l), 0xffff8003u); }
    CHECK_EQ(memw(20, 0), 1); CHECK_EQ(memw(20, 1), 2); CHECK_EQ(memw(20, 2), 3); CHECK_EQ(memw(20, 3), 0xaaaaaaaau);
    CHECK_EQ(memw(21, 0), 1); CHECK_EQ(memw(21, 1), 2); CHECK_EQ(memw(21, 2), 3);
    CHECK_EQ(memw(22, 0), 1); CHECK_EQ(memw(22, 1), 0xffffffffu); CHECK_EQ(memw(22, 2), 0xaaaaaaaau);
    CHECK_EQ(vif.unpacked, 19);
}

static void vif_commands(void) {
    reset_vif();
    const Ps2VuImage* k = image("kick");
    setq(8, 0x8000u, 0, 0, 0); /* empty GIF packet (NLOOP 0, EOP) for the program's XGKICK */
    /* MPG of the kick program through VIF (code at an odd word: data 64-bit aligned) */
    w(vc(0x00, 0, 0));
    w(vc(0x4a, (uint32_t)(k->size / 8), 0));
    for (uint32_t i = 0; i < k->size / 4; ++i) w(ps2_vu_rd32(k->code + 4 * i));
    /* double buffering: BASE 0x100, OFFSET 0x80, ITOP 0x55 */
    w(vc(0x03, 0, 0x100)); w(vc(0x02, 0, 0x80)); w(vc(0x04, 0, 0x55));
    w(vc(0x60, 1, 0x8000 | 2)); w(0x77u);       /* FLG: TOPS (0x100) + 2 */
    w(vc(0x14, 0, 0));                         /* MSCAL 0 */
    feed();
    CHECK_EQ(vif.mpg_insns, k->size / 8);
    CHECK_EQ(memw(0x102, 0), 0x77u);
    CHECK_EQ(vif.starts, 1);
    CHECK_EQ(vu.runs, 1);
    CHECK_EQ(vu.vi[2], 0x100);                 /* XTOP */
    CHECK_EQ(vu.vi[3], 0x55);                  /* XITOP */
    CHECK_EQ(vif.tops, 0x180);
    w(vc(0x60, 1, 0x8000 | 2)); w(0x88u);      /* now into BASE + OFST */
    w(vc(0x15, 0, 0));                         /* MSCALF */
    feed();
    CHECK_EQ(memw(0x182, 0), 0x88u);
    CHECK_EQ(vu.vi[2], 0x180);
    CHECK_EQ(vif.tops, 0x100);
    /* MSCNT continues at TPC (0x30, past the end of the kick image: stop counted) */
    w(vc(0x17, 0, 0));
    feed();
    CHECK_EQ(vu.unsupported[PS2_VUU_PC], 1);
    /* OFFSET clears DBF and sets TOPS = BASE; the next MSCAL flips to BASE + OFST */
    w(vc(0x02, 0, 0x40));
    feed();
    CHECK_EQ(vif.dbf, 0); CHECK_EQ(vif.tops, 0x100);
    w(vc(0x14, 0, 0));
    feed();
    CHECK_EQ(vu.vi[2], 0x100); CHECK_EQ(vif.tops, 0x140);
    /* registers */
    w(vc(0x01, 0, 0x0404)); w(vc(0x05, 0, 2)); w(vc(0x07, 0, 0x1234)); w(vc(0x06, 0, 0x8000));
    w(vc(0x20, 0, 0)); w(0xdeadbeefu);
    w(vc(0x30, 0, 0)); w(1); w(2); w(3); w(4);
    w(vc(0x31, 0, 0)); w(5); w(6); w(7); w(8);
    w(vc(0x10, 0, 0)); w(vc(0x11, 0, 0)); w(vc(0x13, 0, 0));
    feed();
    CHECK_EQ(vif.cycle, 0x0404); CHECK_EQ(vif.mode, 2); CHECK_EQ(vif.mark, 0x1234); CHECK_EQ(vif.mskpath3, 1);
    CHECK_EQ(vif.mask, 0xdeadbeefu);
    CHECK_EQ(vif.row[0], 1); CHECK_EQ(vif.row[3], 4); CHECK_EQ(vif.col[0], 5); CHECK_EQ(vif.col[3], 8);
    /* DIRECT: code in the last word of a quadword, then a GIF packet writing FOGCOL */
    nst = 0;
    reset_vif();
    w(0); w(0); w(0); w(vc(0x50, 0, 2));
    w(0x8001u); w(0x10000000u); w(0xeu); w(0);
    w(0x00abcdefu); w(0); w(0x3du); w(0);
    feed();
    CHECK(vif_clean());
    CHECK_EQ(gs.reg[0x3d], 0x00abcdefu);
    CHECK_EQ(vif.direct_qwords, 2);
}

static void vif_unsupported(void) {
    reset_vif();
    w(vc(0x7c, 1, 0)); w(1); w(2); w(3); w(4);                 /* masked V4-32 */
    w(vc(0x05, 0, 1)); w(vc(0x60, 1, 1)); w(9); w(vc(0x05, 0, 0)); /* STMOD 1 */
    w(vc(0x01, 0, 0x0102)); w(vc(0x60, 1, 2)); w(9); w(vc(0x01, 0, 0x0101)); /* CL 2, WL 1 */
    w(vc(0x6f, 2, 3)); w(0x12345678u);                         /* V4-5: two 16-bit vectors consumed */
    w(0x80000000u);                                            /* NOP with interrupt bit */
    w(vc(0x50, 0, 1)); w(0); w(0); w(0); w(0);                 /* DIRECT, data not quadword aligned */
    w(vc(0x12, 0, 0)); w(vc(0x03, 0, 0x3ff));                  /* undefined command: rest ignored */
    feed();
    CHECK_EQ(vif.unsupported[PS2_VIFU_UNPACK_MASK], 1);
    CHECK_EQ(vif.unsupported[PS2_VIFU_UNPACK_MODE], 1);
    CHECK_EQ(vif.unsupported[PS2_VIFU_UNPACK_CYCLE], 1);
    CHECK_EQ(vif.unsupported[PS2_VIFU_UNPACK_FMT], 1);
    CHECK_EQ(vif.unsupported[PS2_VIFU_IRQ], 1);
    CHECK_EQ(vif.unsupported[PS2_VIFU_ALIGN], 1);
    CHECK_EQ(vif.unsupported[PS2_VIFU_CMD], 1);
    CHECK_EQ(memw(3, 0), 0xaaaaaaaau);                         /* V4-5 wrote nothing */
    CHECK_EQ(vif.base, 0);                                     /* BASE after the undefined command not run */
}

/* ---- DMA channel 1 and COP2 control ---------------------------------------- */
static Ps2Ctx ctx;
static jmp_buf jb;
static int fault_kind;
static void on_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr) { (void)c; (void)pc; (void)addr; fault_kind = kind; longjmp(jb, 1); }
static void put64(uint32_t a, uint64_t v) { for (int i = 0; i < 8; ++i) ctx.ram[a + (uint32_t)i] = (uint8_t)(v >> (8 * i)); }
static void put32(uint32_t a, uint32_t v) { for (int i = 0; i < 4; ++i) ctx.ram[a + (uint32_t)i] = (uint8_t)(v >> (8 * i)); }

static void dma1(void) {
    static Ps2Hw hw;
    reset_vif();
    memset(&ctx, 0, sizeof ctx);
    ctx.ram = calloc(PS2_RAM_SIZE, 1);
    ctx.fault = on_fault;
    ps2_hw_install(&ctx, &hw, &gs);
    ps2_hw_attach_vif1(&ctx, &hw, &vif);
    /* cnt tag, QWC 1, VIF codes BASE 0x20 + NOP in its upper half; data: STMASK + mask + 2 NOPs;
     * end tag with ITOP 0x33 in its upper half */
    put64(0x1000, (uint64_t)1 << 28 | 1);
    put32(0x1008, vc(0x03, 0, 0x20)); put32(0x100c, 0);
    put32(0x1010, vc(0x20, 0, 0)); put32(0x1014, 0xdeadbeefu); put32(0x1018, 0); put32(0x101c, 0);
    put64(0x1020, (uint64_t)7 << 28);
    put32(0x1028, vc(0x04, 0, 0x33)); put32(0x102c, 0);
    uint64_t v;
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_TADR, 4, 0x1000, 0));
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x145, 0)); /* STR, TTE, chain, from memory */
    CHECK_EQ(vif.base, 0x20);
    CHECK_EQ(vif.mask, 0xdeadbeefu);
    CHECK_EQ(vif.itops, 0x33);
    CHECK(ctx.io_load(&ctx, PS2_HW_D1_CHCR, 4, &v, 0));
    CHECK_EQ(v & 0x100, 0);
    CHECK(ctx.io_load(&ctx, PS2_HW_D_STAT, 4, &v, 0));
    CHECK_EQ(v & 2, 2); /* CIS1 */
    /* normal mode, no tag: 1 quadword of VIF codes */
    put32(0x2000, vc(0x03, 0, 0x40)); put32(0x2004, 0); put32(0x2008, 0); put32(0x200c, 0);
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_MADR, 4, 0x2000, 0));
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_QWC, 4, 1, 0));
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x101, 0));
    CHECK_EQ(vif.base, 0x40);
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_MODE], 0);
    /* TTE: the tag quadword counts for the alignment of DIRECT. DIRECT in the
     * tag's upper half, then in the last word of a data quadword: both aligned;
     * then DIRECT in word 1 of a data quadword: not aligned */
    uint64_t d0 = vif.direct_qwords;
    put64(0x3000, (uint64_t)1 << 28 | 1);                        /* cnt, QWC 1 */
    put32(0x3008, 0); put32(0x300c, vc(0x50, 0, 1));
    memset(ctx.ram + 0x3010, 0, 16);                             /* GIFtag NLOOP 0 */
    put64(0x3020, (uint64_t)7 << 28 | 2);                        /* end, QWC 2 */
    put32(0x3028, 0); put32(0x302c, 0);
    put32(0x3030, 0); put32(0x3034, 0); put32(0x3038, 0); put32(0x303c, vc(0x50, 0, 1));
    memset(ctx.ram + 0x3040, 0, 16);
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_TADR, 4, 0x3000, 0));
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x145, 0));
    CHECK_EQ(vif.direct_qwords, d0 + 2);
    CHECK_EQ(vif.unsupported[PS2_VIFU_ALIGN], 0);
    put64(0x3000, (uint64_t)7 << 28 | 2);
    put32(0x3008, 0); put32(0x300c, 0);
    put32(0x3010, 0); put32(0x3014, vc(0x50, 0, 1)); put32(0x3018, 0); put32(0x301c, 0);
    memset(ctx.ram + 0x3020, 0, 16);
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_TADR, 4, 0x3000, 0));
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x145, 0));
    CHECK_EQ(vif.unsupported[PS2_VIFU_ALIGN], 1);
    /* +0x80 of channel 1 (not a register of this channel, ISSUE-051): write
     * accepted and counted, no effect; read refused */
    Ps2DmaChan before = hw.d1;
    CHECK(ctx.io_store(&ctx, PS2_HW_D1_SADR, 4, 0x1234, 0));
    CHECK(memcmp(&before, &hw.d1, sizeof before) == 0);        /* channel registers unchanged */
    CHECK_EQ(hw.d1_sadr_writes, 1);
    CHECK_EQ(hw.d1_sadr_last, 0x1234);
    CHECK(!ctx.io_load(&ctx, PS2_HW_D1_SADR, 4, &v, 0));
    CHECK(!ctx.io_store(&ctx, PS2_HW_D1_SADR + 0x10u, 4, 0, 0)); /* +0x90: still refused */
    CHECK_EQ(hw.d1_sadr_writes, 1);
    /* channel 2 +0x80 the same (ISSUE-101: written after Piccolo beats Nappa) */
    Ps2DmaChan before2 = hw.d2;
    CHECK(ctx.io_store(&ctx, PS2_HW_D2_SADR, 4, 0x5678, 0));
    CHECK(memcmp(&before2, &hw.d2, sizeof before2) == 0);
    CHECK_EQ(hw.d2_sadr_writes, 1);
    CHECK_EQ(hw.d2_sadr_last, 0x5678);
    CHECK(!ctx.io_load(&ctx, PS2_HW_D2_SADR, 4, &v, 0));
    CHECK_EQ(hw.d1_sadr_writes, 1);
    /* COP2 control: FBRST write keeps DE1/TE1, VPU-STAT reads idle */
    if (setjmp(jb) == 0) {
        ps2_ctc2(&ctx, 28, 0xffffffffu, 0, 0);
        CHECK_EQ(vu.fbrst, 0x0f0fu);           /* FBRST bits 0-3 (VU0) and 8-11 (VU1) */
        ps2_ctc2(&ctx, 28, 0x0c0cu | 0x400u, 0, 0);
        CHECK_EQ(vu.fbrst, 0x0c0cu);
        CHECK_EQ(ps2_cfc2(&ctx, 29, 0, 0), 0);
        CHECK_EQ(ps2_cfc2(&ctx, 28, 0, 0), 0);
    } else CHECK(0);
    fault_kind = 0;
    if (setjmp(jb) == 0) { (void)ps2_cfc2(&ctx, 27, 0x100, 0x48420000u); CHECK(0); }
    CHECK_EQ(fault_kind, PS2_FAULT_UNSUPPORTED);
    free(ctx.ram);
}

/* VIF1 registers seen by the EE (0x10003c00) and the VIF1 FIFO (0x10005000) */
static void vif_regs(void) {
    static Ps2Hw hw;
    reset_vif();
    memset(&ctx, 0, sizeof ctx);
    ctx.ram = calloc(PS2_RAM_SIZE, 1);
    ctx.fault = on_fault;
    ps2_hw_install(&ctx, &hw, &gs);
    uint64_t v;
    /* without an attached VIF1 the registers are not handled */
    CHECK(!ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0));
    CHECK(!ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, 0x00800000u, 0));
    CHECK_EQ(hw.vif1_fdr, 0);
    CHECK(!ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x10, 4, 1, 0));
    ps2_hw_attach_vif1(&ctx, &hw, &vif);
    /* the FIFO takes one quadword as two 64-bit halves (sq): STCYCL, STMASK + mask, ITOP, BASE */
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_FIFO, 8, (uint64_t)vc(0x20, 0, 0) << 32 | vc(0x01, 0x02, 0x0103), 0));
    CHECK_EQ(vif.cycle, 0);              /* nothing before the upper half */
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_FIFO + 8, 8, (uint64_t)vc(0x04, 0, 0x12) << 32 | 0xcafe0001u, 0));
    CHECK_EQ(vif.cycle, 0x0103u);
    CHECK_EQ(vif.mask, 0xcafe0001u);
    CHECK_EQ(vif.itops, 0x12u);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x40, 4, &v, 0)); CHECK_EQ(v, 0x0103u);      /* CYCLE */
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x70, 4, &v, 0)); CHECK_EQ(v, 0xcafe0001u);  /* MASK */
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x90, 4, &v, 0)); CHECK_EQ(v, 0x12u);        /* ITOPS */
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x80, 4, &v, 0)); CHECK_EQ(v, vc(0x04, 0, 0x12)); /* CODE */
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x10, 4, &v, 0)); CHECK_EQ(v, 0);            /* FBRST reads 0 */
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0)); CHECK_EQ(v & 1u, 0);       /* STAT: idle */
    /* a command waiting for data: STAT, NUM; FBRST.RST drops it and the half quadword */
    w(vc(0x05, 0, 0)); w(vc(0x30, 0, 0)); w(0x11u); feed(); /* STMOD 0, STROW + 1 of 4 words */
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0)); CHECK_EQ(v & 1u, 1u);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x60, 4, &v, 0)); CHECK_EQ(v, 3u);
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_FIFO, 8, 0x7777777777777777ull, 0)); /* lower half only */
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x10, 4, 1, 0));
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0)); CHECK_EQ(v & 1u, 0);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x60, 4, &v, 0)); CHECK_EQ(v, 0);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x10, 4, &v, 0)); CHECK_EQ(v, 0);            /* FBRST reads 0 */
    CHECK_EQ(vif.mask, 0xcafe0001u);     /* registers are kept by RST (to confirm) */
    CHECK_EQ(vif.cycle, 0x0103u);
    /* after RST an upper half alone is refused (fault, nothing guessed); the next
     * quadword starts with its lower half: BASE 0x40 + NOP */
    CHECK(!ctx.io_store(&ctx, PS2_HW_VIF1_FIFO + 8, 8, 0, 0));
    CHECK_EQ(vif.base, 0);
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_FIFO, 8, vc(0x03, 0, 0x40), 0));
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_FIFO + 8, 8, 0, 0));
    CHECK_EQ(vif.base, 0x40u);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0xa0, 4, &v, 0)); CHECK_EQ(v, 0x40u);        /* BASE */
    CHECK_EQ(vif.row[1], 0);             /* the interrupted STROW stopped after its first word */
    CHECK(vif_clean());
    /* ERR (3 bits), MARK (16 bits); STAT and the other registers are read only here */
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x20, 4, 0xfffffffeu, 0));
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x20, 4, &v, 0)); CHECK_EQ(v, 6u);
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x30, 4, 0x12345678u, 0));
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x30, 4, &v, 0)); CHECK_EQ(v, 0x5678u);
    /* STAT: only FDR (bit 23) is writable, kept by the EE side (DEC-049); the
     * game's sequence: read, OR / AND bit 23, write back */
    CHECK_EQ(hw.vif1_fdr, 0);
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, 0xff7fffffu, 0)); /* other bits ignored */
    CHECK_EQ(hw.vif1_fdr, 0);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0)); CHECK_EQ(v, 0);
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, 0x00800000u, 0));
    CHECK_EQ(hw.vif1_fdr, 1);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0)); CHECK_EQ(v, 0x00800000u);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x30, 4, &v, 0)); CHECK_EQ(v, 0x5678u); /* only STAT shows FDR */
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, 0x00800001u, 0)); /* already set: not counted again */
    CHECK_EQ(hw.vif1_fdr_sets, 1);
    w(vc(0x30, 0, 0)); w(0x21u); feed();                                  /* STROW waiting: STAT bit 0 too */
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0)); CHECK_EQ(v, 0x00800001u);
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x10, 4, 1, 0));          /* RST: FDR kept (to confirm) */
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0)); CHECK_EQ(v, 0x00800000u);
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, v & 0xff7fffffu, 0));
    CHECK_EQ(hw.vif1_fdr, 0);
    CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x00, 4, &v, 0)); CHECK_EQ(v, 0);
    CHECK_EQ(hw.vif1_stat_writes, 4); CHECK_EQ(hw.vif1_fdr_sets, 1);
    CHECK(!ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x00, 8, 0x00800000u, 0)); /* 64-bit: refused */
    CHECK(!ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x04, 4, 0x00800000u, 0));
    CHECK_EQ(hw.vif1_fdr, 0);
    CHECK(vif_clean());
    CHECK(!ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0xa0, 4, 1, 0));
    CHECK_EQ(vif.base, 0x40u);
    CHECK(!ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0xf0, 4, &v, 0));
    CHECK(!ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x104, 4, &v, 0));
    /* ROW / COL registers */
    w(vc(0x30, 0, 0)); w(1); w(2); w(3); w(4); w(vc(0x31, 0, 0)); w(5); w(6); w(7); w(8); feed();
    for (uint32_t i = 0; i < 8; ++i) {
        CHECK(ctx.io_load(&ctx, PS2_HW_VIF1_REGS + 0x100 + 16 * i, 4, &v, 0));
        CHECK_EQ(v, i + 1);
    }
    /* FBRST.FBK / STP: counted as unsupported */
    CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS + 0x10, 4, 2, 0));
    CHECK_EQ(vif.unsupported[PS2_VIFU_FBRST], 1);
    CHECK_EQ(hw.unsupported[PS2_HWU_DMA_MODE], 0);
    /* channel 1 "to memory" with FDR = 1 copies the GS local -> host data
     * (DEC-050); the game's sequence: TRXDIR 1, FDR 1, CHCR 0x100 */
    {
        for (uint32_t y = 0; y < 3; ++y)
            for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, 0x40, 2, 10 + x, 20 + y, 0xa0000000u | y << 8 | x);
        ps2_gs_write(&gs, PS2_GS_BITBLTBUF, 0x40 | (uint64_t)2 << 16);
        ps2_gs_write(&gs, PS2_GS_TRXPOS, 10 | (uint64_t)20 << 16);
        ps2_gs_write(&gs, PS2_GS_TRXREG, 4 | (uint64_t)3 << 32);
        ps2_gs_write(&gs, PS2_GS_TRXDIR, 1);
        CHECK(gs.trx_read);
        memset(ctx.ram + 0x8000, 0xee, 0x40);
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_MADR, 4, 0x8000, 0));
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_QWC, 4, 2, 0));
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x100, 0));   /* FDR still 0: refused */
        CHECK_EQ(hw.unsupported[PS2_HWU_DMA_MODE], 1);
        CHECK_EQ(ctx.ram[0x8000], 0xee);
        CHECK(gs.trx_read);
        CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS, 4, 0x00800000u, 0));
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_MADR, 4, 0x8000, 0));
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_QWC, 4, 2, 0));
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x100, 0));
        int ok = 1;
        for (uint32_t i = 0; i < 8; ++i) {
            uint32_t y = i / 4, x = i % 4, e = 0xa0000000u | y << 8 | x, got_px = 0;
            for (int k = 0; k < 4; ++k) got_px |= (uint32_t)ctx.ram[0x8000 + 4 * i + (uint32_t)k] << (8 * k);
            if (got_px != e) ok = 0;
        }
        CHECK(ok);
        CHECK_EQ(ctx.ram[0x8020], 0xee);                            /* QWC 2: nothing more */
        CHECK_EQ(hw.d1.madr, 0x8020); CHECK_EQ(hw.d1.qwc, 0); CHECK_EQ(hw.d1.chcr, 0);
        CHECK_EQ(hw.d_stat & 2u, 2u);
        CHECK_EQ(hw.read_transfers, 1); CHECK_EQ(hw.read_qwords, 2);
        /* asking more than is left: the last row, then stop (counted) */
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_QWC, 4, 3, 0));
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x100, 0));
        CHECK_EQ(ctx.ram[0x8020], 0x00); CHECK_EQ(ctx.ram[0x8021], 0x02); CHECK_EQ(ctx.ram[0x802c], 0x03);
        CHECK_EQ(ctx.ram[0x8030], 0xee);
        CHECK_EQ(hw.d1.madr, 0x8030);
        CHECK_EQ(hw.unsupported[PS2_HWU_DMA_READ], 1);
        CHECK_EQ(hw.read_qwords, 3);
        CHECK_EQ(gs.trx_read, 0);
        /* chain mode to memory stays refused */
        CHECK(ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x104, 0));
        CHECK_EQ(hw.unsupported[PS2_HWU_DMA_MODE], 2);
        CHECK_EQ(hw.read_transfers, 2);
        /* destination past RAM: address fault */
        ps2_gs_write(&gs, PS2_GS_TRXDIR, 1);
        fault_kind = 0;
        if (setjmp(jb) == 0) {
            ctx.io_store(&ctx, PS2_HW_D1_MADR, 4, PS2_RAM_SIZE - 16, 0);
            ctx.io_store(&ctx, PS2_HW_D1_QWC, 4, 2, 0);
            ctx.io_store(&ctx, PS2_HW_D1_CHCR, 4, 0x100, 0);
        }
        CHECK_EQ(fault_kind, PS2_FAULT_ADDRESS);
        CHECK(ctx.io_store(&ctx, PS2_HW_VIF1_REGS, 4, 0, 0));
    }
    free(ctx.ram);
}

/* DEC-058: the exact host-double path of add / sub / mul gives the same bits
 * and flags as the integer reference model, on hand-picked edge cases (with
 * values worked out by hand) and on random operands built to reach every
 * branch (close exponents, cancellations, exponent 255, overflow, zero). */
static uint64_t fp_state = 0x9e3779b97f4a7c15ull;
static uint32_t fp_rand(void) { fp_state ^= fp_state << 13; fp_state ^= fp_state >> 7; fp_state ^= fp_state << 17; return (uint32_t)fp_state; }
static void float_fast_path(void) {
    uint32_t fl = 0;
    CHECK_EQ(ps2fi_add(0x3f800000u, 0x3f800000u, &fl), 0x40000000u); /* 1 + 1 = 2 */
    CHECK_EQ(ps2fi_sub(0x3f800000u, 0x3f800000u, &fl), 0u);          /* 1 - 1 = +0 */
    CHECK_EQ(ps2fi_sub(0x3f800001u, 0x3f800000u, &fl), 0x34000000u); /* 2^-23 */
    CHECK_EQ(fl, 0u);
    /* 1 - 2^-24 (exponents 24 apart, fast path): 0.99999994 truncated stays
     * 0x3f7fffff; 1 - 2^-25 (25 apart, reference path): 0x3f7fffff too */
    CHECK_EQ(ps2fi_sub(0x3f800000u, 0x33800000u, &fl), 0x3f7fffffu);
    CHECK_EQ(ps2fi_sub(0x3f800000u, 0x33000000u, &fl), 0x3f7fffffu);
    CHECK_EQ(ps2fi_add(0x3f800000u, 0x33800000u, &fl), 0x3f800000u); /* 1 + 2^-24 truncated: 1 */
    CHECK_EQ(fl, 0u);
    CHECK_EQ(ps2fi_add(0x7fffffffu, 0x7fffffffu, &fl), 0x7fffffffu); /* exponent 255: saturates */
    CHECK_EQ(fl, PS2_FCR31_O);
    fl = 0;
    CHECK_EQ(ps2fi_mul(0x7f800000u, 0x3f800000u, &fl), 0x7f800000u); /* 2^128 * 1: an ordinary value */
    CHECK_EQ(ps2fi_mul(0xc0000000u, 0x7f800000u, &fl), 0xffffffffu); /* -2 * 2^128: -max, O */
    CHECK_EQ(fl, PS2_FCR31_O);
    fl = 0;
    CHECK_EQ(ps2fi_mul(0x00800000u, 0x00800000u, &fl), 0u); /* 2^-126 squared: +0, U */
    CHECK_EQ(fl, PS2_FCR31_U);
    fl = 0;
    CHECK_EQ(ps2fi_mul(0x80000001u, 0x3f800000u, &fl), 0x80000000u); /* denormal = zero, sign kept */
    CHECK_EQ(ps2fi_mul(0x3fffffffu, 0x3fffffffu, &fl), 0x407ffffeu); /* (2 - 2^-23)^2 truncated */
    CHECK_EQ(fl, 0u);
    unsigned long long bad = 0;
    for (uint32_t i = 0; i < 4000000u; ++i) {
        uint32_t a = fp_rand(), b = fp_rand();
        switch (i & 3u) {
        case 1: b = (b & 0x807fffffu) | ((a & 0x7f800000u) ^ (fp_rand() % 32u) << 23); break; /* close exponents */
        case 2: b = a ^ (fp_rand() & 0xffu) ^ (fp_rand() & 1u) << 31; break;                    /* cancellations */
        case 3: a = (a & 0x80ffffffu) | 0x7f000000u | (fp_rand() & 1u) << 30; break;             /* exponents 254-255 */
        default: if ((fp_rand() & 63u) == 0) b &= 0x807fffffu; break;                             /* zero / denormal */
        }
        uint32_t f1 = 0, f2 = 0;
        if (ps2fi_add(a, b, &f1) != ps2fi_addsub_ref(a, b, 0, &f2) || f1 != f2) ++bad;
        f1 = f2 = 0;
        if (ps2fi_sub(a, b, &f1) != ps2fi_addsub_ref(a, b, 1, &f2) || f1 != f2) ++bad;
        f1 = f2 = 0;
        if (ps2fi_mul(a, b, &f1) != ps2fi_mul_ref(a, b, &f2) || f1 != f2) ++bad;
    }
    CHECK_EQ(bad, 0);
    /* four lanes at once: same bits and flags as four scalar reference calls */
    bad = 0;
    for (uint32_t i = 0; i < 2000000u; ++i) {
        uint32_t a[4], b[4], r[4], e[4];
        for (unsigned k = 0; k < 4; ++k) {
            a[k] = fp_rand();
            if ((i & 3u) == 3u && (fp_rand() & 1u)) a[k] = (a[k] & 0x80ffffffu) | 0x7f000000u; /* exponents 254-255 */
            if ((fp_rand() & 31u) == 0) a[k] &= 0x807fffffu;                                    /* zero / denormal */
            b[k] = fp_rand();
            if ((i & 3u) == 1u) b[k] = (b[k] & 0x807fffffu) | ((a[k] & 0x7f800000u) ^ (fp_rand() % 32u) << 23);
            if ((i & 3u) == 2u) b[k] = a[k] ^ (fp_rand() & 0xffu) ^ (fp_rand() & 1u) << 31;
            if ((fp_rand() & 31u) == 0) b[k] &= 0x807fffffu;
        }
        for (int op = 0; op < 3; ++op) {
            uint32_t f1 = 0, f2 = 0;
            ps2fi_op4(r, a, b, op, &f1);
            for (unsigned k = 0; k < 4; ++k) e[k] = op == 2 ? ps2fi_mul_ref(a[k], b[k], &f2) : ps2fi_addsub_ref(a[k], b[k], op, &f2);
            if (memcmp(r, e, sizeof r) != 0 || f1 != f2) ++bad;
        }
    }
    CHECK_EQ(bad, 0);
    { /* r may be an operand */
        uint32_t a[4] = {0x3f800000u, 0x40000000u, 0u, 0x80000000u}, b[4] = {0x3f800000u, 0x3f800000u, 0x3f800000u, 0x80000000u}, fl2 = 0;
        ps2fi_op4(a, a, b, 0, &fl2);
        CHECK_EQ(a[0], 0x40000000u); CHECK_EQ(a[1], 0x40400000u); CHECK_EQ(a[2], 0x3f800000u); CHECK_EQ(a[3], 0x80000000u); /* -0 + -0 = -0 */
        CHECK_EQ(fl, 0u);
    }
}

/* ps2_vif1_qwords (blocks) against ps2_vif1_words on each quadword: random
 * command streams, same VU memory, code, registers, counters and DIRECT output */
static Ps2Vu vu_a, vu_b;
static Ps2Vif1 vif_a, vif_b;
static uint8_t gif_a[1 << 20], gif_b[1 << 20];
static size_t ngif_a, ngif_b;
static size_t cap_a(void* u, const uint8_t* q, size_t n, int* ended) {
    (void)u; *ended = 0;
    if (ngif_a + 16u * n <= sizeof gif_a) memcpy(gif_a + ngif_a, q, 16u * n);
    ngif_a += 16u * n;
    return n;
}
static size_t cap_b(void* u, const uint8_t* q, size_t n, int* ended) { /* takes at most 3 at a time, like a scan stopping early */
    (void)u; *ended = 0;
    if (n > 3) n = 3;
    if (ngif_b + 16u * n <= sizeof gif_b) memcpy(gif_b + ngif_b, q, 16u * n);
    ngif_b += 16u * n;
    return n;
}
static uint64_t rng = 0x9e3779b97f4a7c15u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static void vif_blocks(void) {
    static const uint8_t ups[] = {0x60, 0x61, 0x62, 0x64, 0x65, 0x66, 0x68, 0x69, 0x6a, 0x6c, 0x6d, 0x6e, 0x6f, 0x7c, 0x7d};
    static uint32_t s[1 << 16];
    static uint8_t b[4u << 16];
    int same = 1;
    for (int round = 0; round < 40; ++round) {
        ps2_vu1_init(&vu_a, NULL, ps2_vu1_images, ps2_vu1_image_count);
        ps2_vu1_init(&vu_b, NULL, ps2_vu1_images, ps2_vu1_image_count);
        ps2_vif1_init(&vif_a, &vu_a, NULL);
        ps2_vif1_init(&vif_b, &vu_b, NULL);
        vif_a.gif_out = cap_a;
        vif_b.gif_out = cap_b;
        ngif_a = ngif_b = 0;
        size_t n = 0;
        while (n < (1u << 16) - 4096) {
            uint32_t k = rnd() % 12, num = rnd() % 8, imm = rnd() & 0xffffu;
            switch (k) {
            case 0: s[n++] = vc(0x01, 0, 0x0404); break;                         /* STCYCL, CL = WL */
            case 1: s[n++] = vc(0x02 + rnd() % 6, 0, imm & 0x3ff); break;        /* OFFSET BASE ITOP STMOD MSKPATH3 MARK */
            case 2: s[n++] = vc(0x20, 0, 0); s[n++] = rnd(); break;              /* STMASK */
            case 3: s[n++] = vc(0x30 + rnd() % 2, 0, 0); for (int i = 0; i < 4; ++i) s[n++] = rnd(); break;
            case 4: s[n++] = vc(0x4a, num + 1, imm & 0x7ff); for (uint32_t i = 0; i < 2 * (num + 1); ++i) s[n++] = rnd(); break;
            case 5: case 6: {                                                    /* DIRECT, padded to a quadword boundary first */
                while (n % 4 != 3) s[n++] = 0;                                   /* NOPs */
                uint32_t q = 1 + rnd() % 40;
                s[n++] = vc(0x50 + rnd() % 2, 0, q);
                for (uint32_t i = 0; i < 4 * q; ++i) s[n++] = rnd();
                break;
            }
            case 7: case 8: case 9: {                                            /* UNPACK */
                uint32_t cmd = rnd() % 3 ? 0x6c : ups[rnd() % sizeof ups];
                uint32_t cnt = 1 + rnd() % 64, vn = ((cmd >> 2) & 3u) + 1u, vl = cmd & 3u;
                uint32_t nw = vl == 3 ? (cnt * 16 + 31) / 32 : (cnt * vn * (32u >> vl) + 31) / 32;
                s[n++] = vc(cmd, cnt & 0xff, imm);
                for (uint32_t i = 0; i < nw; ++i) s[n++] = rnd();
                break;
            }
            case 10: {                                                           /* undefined: rest of its quadword dropped */
                uint32_t at = rnd() % 4;
                while (n % 4 != at) s[n++] = 0;
                s[n++] = vc(0x08 + rnd() % 4, 0, 0);
                while (n % 4) s[n++] = vc(0x4a, 7, 0);                           /* would start an MPG if decoded */
                break;
            }
            default: s[n++] = vc(0x10 + rnd() % 2, 0, 0); break;                 /* FLUSHE / FLUSH */
            }
        }
        while (n % 4) s[n++] = 0;
        for (size_t i = 0; i < n; ++i) ps2_vu_wr32(b + 4 * i, s[i]);
        for (size_t q = 0; q < n / 4; ++q) ps2_vif1_words(&vif_a, b + 16 * q, 4);
        for (size_t q = 0; q < n / 4;) {
            size_t c = 1 + rnd() % 300;
            if (c > n / 4 - q) c = n / 4 - q;
            ps2_vif1_qwords(&vif_b, b + 16 * q, c);
            q += c;
        }
        same &= !memcmp(vu_a.mem, vu_b.mem, sizeof vu_a.mem) && !memcmp(vu_a.code, vu_b.code, sizeof vu_a.code);
        same &= ngif_a == ngif_b && ngif_a <= sizeof gif_a && !memcmp(gif_a, gif_b, ngif_a);
        same &= vif_a.left == vif_b.left && vif_a.pos == vif_b.pos && vif_a.words_in == vif_b.words_in && vif_a.code == vif_b.code;
        same &= vif_a.up_addr == vif_b.up_addr && vif_a.up_count == vif_b.up_count && vif_a.up_lane == vif_b.up_lane;
        same &= vif_a.commands == vif_b.commands && vif_a.unpacked == vif_b.unpacked && vif_a.mpg_insns == vif_b.mpg_insns;
        same &= vif_a.direct_qwords == vif_b.direct_qwords && vif_a.tops == vif_b.tops && vif_a.mask == vif_b.mask;
        same &= !memcmp(vif_a.row, vif_b.row, sizeof vif_a.row) && !memcmp(vif_a.unsupported, vif_b.unsupported, sizeof vif_a.unsupported);
        if (round == 0) {
            CHECK(vif_a.direct_qwords > 1000);
            CHECK(vif_a.unpacked > 1000);
            CHECK(vif_a.mpg_insns > 300);
            CHECK(vif_a.unsupported[PS2_VIFU_CMD] > 10);
        }
    }
    CHECK(same);
}

int main(void) {
    float_fast_path();
    vram = calloc(PS2_GS_VRAM_WORDS, 4);
    if (!vram) return 2;
    arith();
    intbr();
    mem();
    latency();
    mac();
    timing();
    ebit();
    kick_and_lookup();
    unpack();
    vif_commands();
    vif_unsupported();
    dma1();
    vif_regs();
    vif_blocks();
    printf("vu: %d checks, %d failures\n", checks, failures);
    free(vram);
    return failures ? 1 : 0;
}
