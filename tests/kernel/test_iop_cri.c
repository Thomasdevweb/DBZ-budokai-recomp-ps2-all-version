/* Tests of the native CRI ADX driver (ps2_iop_cri.c, DEC-020).
 *
 * The server (PS2_CRI_SID) and the driver's main loop are called directly,
 * with request words in the server buffer in IOP memory, as the module's
 * dtx_rpc_func receives them. The expected values come from the static
 * analysis of CRI_ADXI.IRX (docs/technical/CRI_ADX_PHASE5.md); the end to
 * end path through SIF RPC is tested in test_iop.c (scenario H) and by the
 * game (game-boot). */
#include "runtime/ps2_iop.h"
#include "runtime/ps2_iop_cri.h"
#include "runtime/ps2_iop_am.h"
#include "runtime/ps2_kernel.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llx, expected %llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static Ps2Ctx c;
static Ps2Kernel k;
static Ps2Gs gs;
static Ps2Hw hw;
static Ps2Iop iop;
static uint32_t* vram;
static uint8_t* ram;
static jmp_buf jb;
static int fault_kind;
static uint32_t fault_addr;
static void on_fault(Ps2Ctx* cc, int kind, uint32_t pc, uint32_t addr) {
    (void)cc; (void)pc;
    fault_kind = kind;
    fault_addr = addr;
    longjmp(jb, 1);
}

#define BUF 0x00150000u  /* server buffer (IOP) */
#define DATA 0x00160000u /* SJ buffers (IOP) */
#define WORK 0x00170000u /* DTX work buffers (IOP) */
#define EEWK 0x00300000u /* DTX work buffers (EE) */

static uint32_t rd32(const uint8_t* b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static void wr32(uint8_t* b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static uint32_t IW(uint32_t a) { return rd32(iop.ram + a); }
static void ISW(uint32_t a, uint32_t v) { wr32(iop.ram + a, v); }
static uint32_t EW(uint32_t a) { return rd32(ram + a); }

/* request words -> call -> reply words at BUF */
static uint32_t rpc(uint32_t fno, int n, const uint32_t* w) {
    for (int i = 0; i < n; ++i) ISW(BUF + 4u * (uint32_t)i, w[i]);
    CHECK_EQ(ps2_iop_cri_call(&iop, fno, BUF, 4u * (uint32_t)n), BUF);
    return IW(BUF);
}
#define RPC(fno, ...) rpc(fno, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4), (uint32_t[]){__VA_ARGS__})
static int faults(uint32_t fno, int n, const uint32_t* w) {
    fault_kind = 0;
    if (setjmp(jb) == 0) rpc(fno, n, w);
    return fault_kind == PS2_FAULT_IOP;
}
#define FAULTS(fno, ...) faults(fno, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4), (uint32_t[]){__VA_ARGS__})

static void setup(const char* args, uint32_t nargs) {
    static uint8_t spr[PS2_SPR_SIZE];
    static int installed;
    if (installed) ps2_kernel_free(&k);
    installed = 1;
    ps2_iop_free(&iop);
    memset(&c, 0, sizeof c);
    memset(&k, 0, sizeof k);
    memset(&iop, 0, sizeof iop);
    memset(ram, 0, PS2_RAM_SIZE);
    c.ram = ram;
    c.spr = spr;
    c.fault = on_fault;
    k.main_prio = 64;
    ps2_kernel_install(&c, &k);
    ps2_gs_init(&gs, vram);
    ps2_hw_install(&c, &hw, &gs);
    CHECK(ps2_iop_install(&c, &k, &hw, &iop));
    CHECK(ps2_iop_cri_start(&iop, args, nargs));
    CHECK(iop.cri != NULL);
}
static void tick(void) { ps2_iop_cri_tick(&iop); }

/* ---- SJRBF ---- */
static void rbf(void) {
    setup("", 0);
    Ps2IopCri* x = iop.cri;
    uint32_t s = RPC(0x420, DATA, 0x100, 0x20); /* buf, size, xtr */
    CHECK(s != 0);
    uint32_t s2 = RPC(0x420, DATA + 0x1000, 0x100, 0);
    CHECK(s2 != 0 && s2 != s);
    RPC(0x424, s); /* uuid */
    CHECK_EQ(IW(BUF), 0x3b9a9e81u);
    CHECK_EQ(IW(BUF + 12), 0x00005453u);
    CHECK_EQ(RPC(0x429, s, 0), 0x100); /* line 0: free bytes */
    CHECK_EQ(RPC(0x429, s, 1), 0);
    /* line 0: contiguous room, at most nbyte */
    RPC(0x426, s, 0, 0x30);
    CHECK_EQ(IW(BUF), DATA);
    CHECK_EQ(IW(BUF + 4), 0x30);
    CHECK_EQ(RPC(0x429, s, 0), 0xd0);
    /* data written by the EE, then the chunk is committed to line 1 */
    for (uint32_t i = 0; i < 0x30; ++i) iop.ram[DATA + i] = (uint8_t)(0x40 + i);
    RPC(0x428, s, 1, DATA, 0x30);
    CHECK_EQ(RPC(0x429, s, 1), 0x30);
    /* start of the ring (offset < xtr) mirrored after the end */
    CHECK_EQ(iop.ram[DATA + 0x100], 0x40);
    CHECK_EQ(iop.ram[DATA + 0x11f], 0x5f);
    CHECK_EQ(iop.ram[DATA + 0x120], 0);
    /* read it back: line 1 */
    RPC(0x426, s, 1, 0x7fffffff);
    CHECK_EQ(IW(BUF), DATA);
    CHECK_EQ(IW(BUF + 4), 0x30);
    CHECK_EQ(RPC(0x429, s, 1), 0);
    RPC(0x428, s, 0, DATA, 0x30); /* consumed: room again */
    CHECK_EQ(RPC(0x429, s, 0), 0x100);
    /* room up to the end of the ring plus the extra area */
    RPC(0x426, s, 0, 0x7fffffff);
    CHECK_EQ(IW(BUF), DATA + 0x30);
    CHECK_EQ(IW(BUF + 4), 0xf0);          /* min(room 0x100, 0x100 - 0x30 + xtr 0x20) */
    RPC(0x427, s, 0, DATA + 0x30, 0xf0);  /* given back: the chunk just taken */
    CHECK_EQ(RPC(0x429, s, 0), 0x100);
    RPC(0x426, s, 0, 0xc0);               /* 0x30..0xf0 */
    RPC(0x428, s, 1, DATA + 0x30, 0xc0);
    RPC(0x426, s, 1, 0xc0);
    RPC(0x428, s, 0, DATA + 0x30, 0xc0);  /* room 0x100, room position 0xf0 */
    RPC(0x426, s, 0, 0x7fffffff);
    CHECK_EQ(IW(BUF), DATA + 0xf0);
    CHECK_EQ(IW(BUF + 4), 0x30);          /* 0x100 - 0xf0 + xtr 0x20 */
    for (uint32_t i = 0; i < 0x30; ++i) iop.ram[DATA + 0xf0 + i] = (uint8_t)(0x80 + i);
    RPC(0x428, s, 1, DATA + 0xf0, 0x30);  /* past the end: copied to the start */
    CHECK_EQ(iop.ram[DATA + 0x00], 0x90);
    CHECK_EQ(iop.ram[DATA + 0x1f], 0xaf);
    CHECK_EQ(RPC(0x429, s, 0), 0xd0);
    RPC(0x426, s, 0, 0x7fffffff);
    CHECK_EQ(IW(BUF), DATA + 0x20);       /* room position wrapped */
    /* IsGetChunk */
    CHECK_EQ(RPC(0x42a, s, 1, 0x10), 1);
    CHECK_EQ(IW(BUF + 4), 0x10);
    CHECK_EQ(RPC(0x42a, s, 1, 0x1000), 0);
    CHECK_EQ(IW(BUF + 4), 0x30);          /* min(data 0x30, 0x100 - 0xf0 + 0x20) */
    /* Unget of a chunk that is not the last one taken: refused (error) */
    uint64_t e = x->sj_errors;
    RPC(0x426, s2, 0, 0x40);
    RPC(0x427, s2, 0, DATA + 0x1010, 0x40);
    CHECK_EQ(x->sj_errors, e + 1);
    CHECK_EQ(RPC(0x429, s2, 0), 0xc0);
    RPC(0x429, s2, 2);                    /* line 2: error, 0 */
    CHECK_EQ(IW(BUF), 0);
    CHECK_EQ(x->sj_errors, e + 2);
    RPC(0x425, s2);                       /* reset */
    CHECK_EQ(RPC(0x429, s2, 0), 0x100);
    RPC(0x423, s2);                       /* destroy: the handle is no longer known */
    CHECK(FAULTS(0x429, s2, 0));
    CHECK_EQ(fault_addr, PS2_CRI_SID);
    CHECK_EQ(RPC(0x420, DATA + 0x2000, 0x40, 0), s2); /* slot reused */
}

/* ---- SJMEM ---- */
static void mem(void) {
    setup("", 0);
    uint32_t m = RPC(0x421, DATA, 0x80);
    CHECK(m != 0);
    RPC(0x424, m);
    CHECK_EQ(IW(BUF), 0xdd9eee41u);
    CHECK_EQ(RPC(0x429, m, 1), 0x80);
    CHECK_EQ(RPC(0x429, m, 0), 0);
    RPC(0x426, m, 1, 0x30);
    CHECK_EQ(IW(BUF), DATA);
    CHECK_EQ(IW(BUF + 4), 0x30);
    RPC(0x426, m, 0, 0x30);               /* line 0: nothing */
    CHECK_EQ(IW(BUF + 4), 0);
    RPC(0x428, m, 1, DATA, 0x30);         /* PutChunk does nothing */
    CHECK_EQ(RPC(0x429, m, 1), 0x50);
    RPC(0x427, m, 1, DATA, 0x30);         /* Unget: back to offset 0 */
    CHECK_EQ(RPC(0x429, m, 1), 0x80);
    uint64_t e0 = iop.cri->sj_errors;
    RPC(0x427, m, 1, DATA, 0x30);         /* below 0: clamped, data limited to the size */
    CHECK_EQ(RPC(0x429, m, 1), 0x80);
    CHECK_EQ(iop.cri->sj_errors, e0);     /* clamped position 0 matches the chunk */
    RPC(0x426, m, 1, 0x7fffffff);
    CHECK_EQ(IW(BUF), DATA);
    CHECK_EQ(IW(BUF + 4), 0x80);
    CHECK_EQ(RPC(0x42a, m, 1, 1), 0);     /* exhausted */
    RPC(0x425, m);
    CHECK_EQ(RPC(0x42a, m, 1, 0x20), 1);
}

/* ---- SJUNI ---- */
static void uni(void) {
    setup("", 0);
    Ps2IopCri* x = iop.cri;
    uint32_t u = RPC(0x422, 1, WORK, 3 * 16); /* mode 1, 3 nodes */
    CHECK(u != 0);
    RPC(0x424, u);
    CHECK_EQ(IW(BUF), 0x2e534fa3u);
    CHECK_EQ(IW(WORK + 0), WORK + 16);    /* free list in the work buffer */
    CHECK_EQ(IW(WORK + 32), 0);
    RPC(0x428, u, 2, DATA, 0x10);
    RPC(0x428, u, 2, DATA + 0x10, 0x10);  /* contiguous: merged into the same node */
    CHECK_EQ(RPC(0x429, u, 2), 0x20);
    RPC(0x428, u, 2, DATA + 0x100, 0x08); /* a second node at the tail */
    CHECK_EQ(RPC(0x429, u, 2), 0x28);
    CHECK_EQ(RPC(0x42a, u, 2, 0x18), 1);  /* mode 1: head length >= n */
    CHECK_EQ(IW(BUF + 4), 0x20);
    RPC(0x426, u, 2, 0x18);               /* split */
    CHECK_EQ(IW(BUF), DATA);
    CHECK_EQ(IW(BUF + 4), 0x18);
    RPC(0x426, u, 2, 0x7fffffff);
    CHECK_EQ(IW(BUF), DATA + 0x18);
    CHECK_EQ(IW(BUF + 4), 0x08);
    RPC(0x427, u, 2, DATA + 0x10, 0x08);  /* contiguous with nothing: new node in front */
    RPC(0x427, u, 2, DATA + 0x08, 0x08);  /* contiguous with the head: merged */
    RPC(0x426, u, 2, 0x7fffffff);
    CHECK_EQ(IW(BUF), DATA + 0x08);
    CHECK_EQ(IW(BUF + 4), 0x10);
    RPC(0x426, u, 2, 0x7fffffff);
    CHECK_EQ(IW(BUF), DATA + 0x100);
    RPC(0x426, u, 2, 0x7fffffff);         /* empty */
    CHECK_EQ(IW(BUF + 4), 0);
    /* node exhaustion: 3 nodes */
    uint64_t e = x->sj_errors;
    RPC(0x428, u, 0, DATA, 4);
    RPC(0x428, u, 0, DATA + 8, 4);
    RPC(0x428, u, 0, DATA + 16, 4);
    RPC(0x428, u, 0, DATA + 24, 4);
    CHECK_EQ(x->sj_errors, e + 1);
    CHECK_EQ(RPC(0x429, u, 0), 12);
    RPC(0x429, u, 4);                     /* lines 0..3 only */
    CHECK_EQ(x->sj_errors, e + 2);
    /* mode 0: no merge, no split, IsGetChunk wants the exact length */
    uint32_t v = RPC(0x422, 0, WORK + 0x100, 4 * 16);
    RPC(0x428, v, 1, DATA, 0x10);
    RPC(0x428, v, 1, DATA + 0x10, 0x10);
    CHECK_EQ(RPC(0x42a, v, 1, 0x08), 0);
    CHECK_EQ(RPC(0x42a, v, 1, 0x10), 1);
    RPC(0x426, v, 1, 0x08);               /* head larger than asked: nothing */
    CHECK_EQ(IW(BUF + 4), 0);
    RPC(0x426, v, 1, 0x10);
    CHECK_EQ(IW(BUF), DATA);
    RPC(0x425, v);
    CHECK_EQ(RPC(0x429, v, 1), 0);
}

/* ---- DTX, SJX ---- */
static uint32_t dtx(int32_t id, uint32_t eewk, uint32_t iopwk, uint32_t len) { return RPC(2, (uint32_t)id, eewk, iopwk, len); }
static void ee_send(uint32_t iopwk, uint32_t len, int32_t seq) { ISW(iopwk + len - 4, (uint32_t)seq); } /* the EE's DMA has written iopwk */

static void dtx_sjx(void) {
    setup("", 0);
    Ps2IopCri* x = iop.cri;
    CHECK_EQ(dtx(0, EEWK + 8, WORK, 0x400), 0);   /* alignment: eewk 64, iopwk 32, length 64 */
    CHECK_EQ(dtx(0, EEWK + 16, WORK, 0x400), 0);
    CHECK_EQ(dtx(0, EEWK + 32, WORK, 0x400), 0);
    CHECK_EQ(dtx(0, EEWK, WORK + 16, 0x400), 0);
    CHECK_EQ(dtx(0, EEWK, WORK, 0x410), 0);
    CHECK_EQ(dtx(8, EEWK, WORK, 0x400), 0);
    CHECK_EQ(dtx(-1, EEWK, WORK, 0x400), 0);
    memset(iop.ram + WORK, 0x77, 0x400);
    uint32_t d = dtx(0, EEWK, WORK, 0x400);
    CHECK(d != 0);
    CHECK_EQ(IW(WORK), 0);                          /* work buffer cleared */
    CHECK_EQ(dtx(0, EEWK, WORK, 0x400), 0);         /* already in use */
    /* an SJ whose room (line 0) is handed to the EE: SJX create with word 2 == 1 */
    uint32_t s = RPC(0x420, DATA, 0x100, 0);
    uint32_t r = RPC(0x400, 0xaaaa, s, 1, 0x1234);
    CHECK(r != 0);
    RPC(0x402, r, 0x10005);                         /* reset: tag (16 bits) */
    tick();                                         /* the IOP waits for the EE first */
    CHECK_EQ(x->to_ee, 0);
    CHECK_EQ(EW(EEWK + 0x3fc), 0);
    /* EE buffer: no record, sequence 1 */
    ISW(WORK, 0);
    ee_send(WORK, 0x400, 1);
    tick();
    CHECK_EQ(x->from_ee, 1);
    CHECK_EQ(x->to_ee, 1);
    CHECK_EQ(EW(EEWK + 0x3fc), 2);                  /* the IOP's sequence, in the copy sent to the EE */
    CHECK_EQ(EW(EEWK), 1);                          /* one record: the whole room of the SJ */
    CHECK_EQ(ram[EEWK + 0x10], 0);
    CHECK_EQ(ram[EEWK + 0x11], 0);                  /* line 0 */
    CHECK_EQ(ram[EEWK + 0x12] | ram[EEWK + 0x13] << 8, 5);
    CHECK_EQ(EW(EEWK + 0x14), 0x1234);
    CHECK_EQ(EW(EEWK + 0x18), DATA);
    CHECK_EQ(EW(EEWK + 0x1c), 0x100);
    CHECK_EQ(RPC(0x429, s, 0), 0);
    tick();                                         /* nothing new from the EE: no exchange */
    CHECK_EQ(x->to_ee, 1);
    ee_send(WORK, 0x400, 2);                        /* not newer than the IOP's: ignored */
    tick();
    CHECK_EQ(x->from_ee, 1);
    /* the EE fills 0x40 bytes and commits them to line 1; it gives the rest back to line 0 */
    ISW(WORK, 3);
    uint8_t* q = iop.ram + WORK + 0x10;
    q[0] = 0; q[1] = 1; wr32(q + 4, r); wr32(q + 8, DATA); wr32(q + 12, 0x40);
    q += 16; q[0] = 0; q[1] = 0; wr32(q + 4, r); wr32(q + 8, DATA + 0x40); wr32(q + 12, 0xc0);
    q += 16; q[0] = 1; q[1] = 1; wr32(q + 4, r); wr32(q + 8, DATA); wr32(q + 12, 0x10); /* type 1: ignored */
    ee_send(WORK, 0x400, 3);
    tick();
    CHECK_EQ(RPC(0x429, s, 1), 0x40);
    CHECK_EQ(x->records_in, 2);
    CHECK_EQ(EW(EEWK), 1);                          /* room handed out again: counted, its position follows the ring */
    CHECK_EQ(EW(EEWK + 0x18), DATA);
    CHECK_EQ(EW(EEWK + 0x1c), 0xc0);
    CHECK_EQ(EW(EEWK + 0x3fc), 4);
    /* DTX_Destroy clears the slot and its callbacks; reinit (0x403) sets them again */
    RPC(3, d);
    CHECK_EQ(x->dtx[0].used, 0);
    d = dtx(0, EEWK, WORK, 0x1000);
    CHECK(d != 0);
    RPC(0x428, s, 0, DATA, 0xc0);
    ee_send(WORK, 0x1000, 1);
    tick();
    CHECK_EQ(EW(EEWK), 0);                          /* no callback: nothing filled (the buffer was cleared) */
    CHECK_EQ(EW(EEWK + 0xffc), 2);
    RPC(0x403, 0);
    ee_send(WORK, 0x1000, 3);
    tick();
    CHECK_EQ(EW(EEWK), 2);                          /* the room wraps: 0x40 at the end of the ring, then 0x80 at its start */
    CHECK_EQ(EW(EEWK + 0x18), DATA + 0xc0);
    CHECK_EQ(EW(EEWK + 0x1c), 0x40);
    CHECK_EQ(EW(EEWK + 0x28), DATA);
    CHECK_EQ(EW(EEWK + 0x2c), 0x80);
    /* at most 128 records per exchange */
    uint32_t u = RPC(0x422, 0, WORK + 0x4000, 200 * 16);
    uint32_t r2 = RPC(0x400, 0, u, 0, 7);           /* word 2 != 1: line 1 */
    for (uint32_t i = 0; i < 150; ++i) RPC(0x428, u, 1, DATA + 0x1000 + 0x10 * i, 4);
    ISW(WORK, 0);
    ee_send(WORK, 0x1000, 5);
    uint64_t out = x->records_out;
    tick();
    CHECK_EQ(EW(EEWK), 128);
    CHECK_EQ(x->records_out, out + 128);
    CHECK_EQ(ram[EEWK + 0x10 + 16 * 127 + 1], 1);
    CHECK_EQ(EW(EEWK + 0x10 + 16 * 127 + 8), DATA + 0x1000 + 0x10 * 127);
    CHECK_EQ(RPC(0x429, u, 1), 22 * 4);
    RPC(0x401, r2);                                 /* destroy */
    ISW(WORK, 0);
    ee_send(WORK, 0x1000, 7);
    tick();
    CHECK_EQ(EW(EEWK), 0);                          /* r has no room left, r2 is gone */
    /* pool of 32 SJX objects */
    int made = 0;
    while (RPC(0x400, 0, s, 1, 0)) ++made;
    CHECK_EQ(made, 31);                             /* r is still there */
    CHECK(FAULTS(0x401, 0x12345678));               /* unknown handle */
}

/* ---- IOPRNA ---- */
static void rna_rec(uint8_t* q, uint16_t type, uint32_t h, uint32_t arg, uint32_t arg2) {
    q[0] = (uint8_t)type; q[1] = (uint8_t)(type >> 8); wr32(q + 4, h); wr32(q + 8, arg); wr32(q + 12, arg2);
}
static void rna(void) {
    setup("thpri=40\0spucore=1", 19);
    Ps2IopCri* x = iop.cri;
    CHECK_EQ(x->thpri, 40);
    CHECK_EQ(x->spucore, 1);
    uint32_t s0 = RPC(0x420, DATA, 0x100, 0), s1 = RPC(0x420, DATA + 0x200, 0x100, 0);
    uint32_t r = RPC(0x408, 2, 0, s0, s1);          /* nch, core, sj[] */
    CHECK(r != 0);
    CHECK_EQ(x->rna[0].sfreq, 48000);
    CHECK_EQ(x->rna[0].numchan, 2);
    CHECK(FAULTS(0x408, 1, 2, s0));                 /* core 0 or 1 */
    CHECK(FAULTS(0x408, 1, 0, 0));                  /* NULL SJ */
    CHECK(FAULTS(0x408, 3, 0, s0, s1, s0));         /* the module's object has room for 2 */
    uint32_t d = dtx(1, EEWK + 0x1000, WORK + 0x1000, 0x400);
    CHECK(d != 0);
    /* commands */
    ISW(WORK + 0x1000, 4);
    rna_rec(iop.ram + WORK + 0x1010, 4, r, 22050, 0);  /* sampling rate */
    rna_rec(iop.ram + WORK + 0x1020, 5, r, 0, 0x3fff); /* volume, every channel */
    rna_rec(iop.ram + WORK + 0x1030, 3, r, 1, 0);      /* channels */
    rna_rec(iop.ram + WORK + 0x1040, 8, r, 1, 0);      /* discard */
    ee_send(WORK + 0x1000, 0x400, 1);
    RPC(0x428, s0, 1, DATA, 0x80);                     /* data waiting in both channels */
    RPC(0x426, s0, 0, 0x80);
    RPC(0x428, s1, 1, DATA + 0x200, 0x80);
    RPC(0x426, s1, 0, 0x80);
    tick();                                            /* discard flag set during this pass */
    CHECK_EQ(x->rna[0].sfreq, 22050);
    CHECK_EQ(x->rna[0].vol[0], 0x3fff);
    CHECK_EQ(x->rna[0].vol[1], 0x3fff);
    CHECK_EQ(x->rna[0].numchan, 1);
    CHECK_EQ(x->rna[0].discard, 1);
    CHECK_EQ(EW(EEWK + 0x1000), 0);                    /* IOPRNA sends no record */
    CHECK_EQ(RPC(0x429, s0, 1), 0x80);
    tick();                                            /* next pass: data given back as room */
    CHECK_EQ(RPC(0x429, s0, 1), 0);
    CHECK_EQ(RPC(0x429, s0, 0), 0x100);
    CHECK_EQ(RPC(0x429, s1, 1), 0);
    /* start at 22050 Hz: RCV conversion not implemented: explicit fault */
    ISW(WORK + 0x1000, 1);
    rna_rec(iop.ram + WORK + 0x1010, 2, r, 0, 0);      /* arg != 1: stop */
    ee_send(WORK + 0x1000, 0x400, 3);
    tick();
    CHECK_EQ(x->rna[0].started, 0);
    ISW(WORK + 0x1000, 1);                             /* the IOP's reply cleared the record count */
    rna_rec(iop.ram + WORK + 0x1010, 0, r, 0, 0);
    ee_send(WORK + 0x1000, 0x400, 5);
    fault_kind = 0;
    if (setjmp(jb) == 0) tick();
    CHECK_EQ(fault_kind, PS2_FAULT_IOP);
    CHECK_EQ(iop.fault_fno, 0x400);
    /* destroy frees PSM's own SJRBF too */
    setup("spucore=7", 10);
    CHECK_EQ(iop.cri->spucore, 0);                     /* only 0 or 1 accepted */
    s0 = RPC(0x420, DATA, 0x100, 0);
    int made = 0;
    uint32_t h[9];
    while ((h[made] = RPC(0x408, 1, 0, s0)) != 0) ++made;
    CHECK_EQ(made, 8);
    int sj = 0;
    for (int i = 0; i < PS2_CRI_RBF; ++i) sj += iop.cri->rbf[i].kind != 0;
    CHECK_EQ(sj, 9);
    RPC(0x409, h[3]);
    sj = 0;
    for (int i = 0; i < PS2_CRI_RBF; ++i) sj += iop.cri->rbf[i].kind != 0;
    CHECK_EQ(sj, 8);
    CHECK(RPC(0x408, 1, 0, s0) == h[3]);
}

/* ---- PSM: the sound output (DEC-041) ---- */
static int16_t cap[64 * 1024];   /* frames handed to the host, L R interleaved */
static uint32_t ncap;
static void capture(void* user, const int16_t* lr, uint32_t n) {
    (void)user;
    for (uint32_t i = 0; i < 2 * n && ncap * 2 + i < sizeof cap / 2; ++i) cap[ncap * 2 + i] = lr[i];
    ncap += n;
}
static void half(void) { c.clock = iop.cri->psm.next_half; ps2_iop_cri_audio(&iop); }
static int32_t rna_seq;
static void rna_cmd(uint32_t r, uint16_t type, uint32_t arg, uint32_t arg2) {
    ISW(WORK + 0x1000, 1);
    rna_rec(iop.ram + WORK + 0x1010, type, r, arg, arg2);
    rna_seq += 2;
    ee_send(WORK + 0x1000, 0x400, rna_seq);
    tick();
}
/* an SJRBF at addr holding n samples f(i) */
static uint32_t pcm_sj(uint32_t addr, uint32_t size, int n, int16_t (*f)(int)) {
    uint32_t sj = RPC(0x420, addr, size, 0);
    for (int i = 0; i < n; ++i) { iop.ram[addr + 2u * (uint32_t)i] = (uint8_t)f(i); iop.ram[addr + 2u * (uint32_t)i + 1] = (uint8_t)((uint16_t)f(i) >> 8); }
    RPC(0x426, sj, 0, 2u * (uint32_t)n);
    RPC(0x428, sj, 1, addr, 2u * (uint32_t)n);
    return sj;
}
static int16_t ramp(int i) { return (int16_t)(i * 16 - 0x4000); }
static int16_t ramp2(int i) { return (int16_t)(0x3000 - i * 8); }
static int16_t big(int i) { (void)i; return 0x7000; }
static int16_t nbig(int i) { (void)i; return -0x7000; }
static int frames_are(uint32_t at, int n, int16_t (*fl)(int), int16_t (*fr)(int), int from, int shift) {
    for (int i = 0; i < n; ++i)
        if (cap[2 * (at + (uint32_t)i)] != (int16_t)(fl(from + i) >> shift) || cap[2 * (at + (uint32_t)i) + 1] != (int16_t)(fr(from + i) >> shift))
            return 0;
    return 1;
}
static int frames_zero(uint32_t at, int n) {
    for (int i = 0; i < 2 * n; ++i) if (cap[2 * at + (uint32_t)i]) return 0;
    return 1;
}
static void psm(void) {
    setup("", 0);
    Ps2IopCri* x = iop.cri;
    ncap = 0;
    rna_seq = -1;
    iop.audio_out = capture;
    /* PSM_Init: output of core 0 started at once, 512 samples per half buffer */
    CHECK_EQ(x->psm.period, 3145728u);                 /* 294 912 000 Hz x 512 / 48000 */
    CHECK_EQ(x->psm.next_half, c.clock + 3145728u);
    CHECK_EQ(x->psm.qn[0][1], 4);
    CHECK_EQ(x->psm.qn[1][1], 4);
    c.clock = x->psm.next_half - 1;                    /* not yet due */
    ps2_iop_cri_audio(&iop);
    CHECK_EQ(ncap, 0);
    half();                                            /* #1: silence, blocks 0-3 mixed (no input) */
    CHECK_EQ(ncap, 512);
    CHECK_EQ(x->psm.next_half, c.clock + 3145728u);    /* one period later */
    CHECK(frames_zero(0, 512));
    CHECK_EQ(x->psm.side, 1);
    CHECK_EQ(x->psm.mixed_blocks, 4);
    CHECK(dtx(1, EEWK + 0x1000, WORK + 0x1000, 0x400) != 0);
    uint32_t s0 = pcm_sj(DATA, 0x1000, 2048, ramp), s1 = pcm_sj(DATA + 0x1000, 0x1000, 0, ramp);
    uint32_t r = RPC(0x408, 2, 0, s0, s1);
    Ps2CriRna* rr = &x->rna[0];
    /* PSM_Create: a ring per channel, one mixer input each, stereo volumes 0xff */
    CHECK(rr->slot_sj[0] != 0 && rr->slot_sj[1] != 0 && rr->slot_sj[0] != rr->slot_sj[1]);
    CHECK_EQ(rr->tap[0], 0);
    CHECK_EQ(rr->tap[1], 1);
    CHECK_EQ(x->psm.tap_vol[0][0], 255);
    CHECK_EQ(x->psm.tap_vol[0][1], 0);
    CHECK_EQ(x->psm.tap_vol[1][1], 255);
    CHECK_EQ(x->psm.tap_vol[1][0], 0);
    CHECK_EQ(rr->vol[0], 255);
    rna_cmd(r, 3, 1, 0);                               /* one channel: mono, to both outputs */
    CHECK_EQ(rr->numchan, 1);
    CHECK_EQ(x->psm.tap_vol[0][1], 255);
    CHECK_EQ(x->psm.tap_vol[1][0], 255);
    rna_cmd(r, 0, 0, 0);                               /* start: slot 0 only */
    CHECK_EQ(rr->started, 1);
    CHECK_EQ(rr->slot_on[0], 1);
    CHECK_EQ(rr->slot_on[1], 0);
    rna_cmd(r, 3, 2, 0);                               /* refused while started */
    CHECK_EQ(rr->numchan, 1);
    half();                                            /* #2: plays 4-7 (silence); copies 512 samples, mixes 0..511 into 4-7 */
    CHECK_EQ(rr->in_bytes, 0x400);
    CHECK_EQ(RPC(0x429, s0, 1), 0x1000 - 0x400);
    CHECK_EQ(RPC(0x429, s0, 0), 0x400);                /* given back to the game's SJ as room */
    half();                                            /* #3: plays 0-3 (silence); 512..1023 into 0-3 */
    half();                                            /* #4: plays 0..511 on both sides */
    CHECK(frames_zero(512, 3 * 512 - 512));
    CHECK(frames_are(3 * 512, 512, ramp, ramp, 0, 0));
    CHECK_EQ(RPC(0x429, s0, 1), 0x400);
    rna_cmd(r, 5, 0, 300);                             /* above 255: the mixer input is clamped, the value kept */
    CHECK_EQ(x->psm.tap_vol[0][0], 255);
    CHECK_EQ(rr->vol[0], 300);
    rna_cmd(r, 5, 0, 128);                             /* volume 128: >> 1 */
    CHECK_EQ(x->psm.tap_vol[0][0], 128);
    CHECK_EQ(x->psm.tap_vol[0][1], 128);
    half();                                            /* #5: plays 512..1023; 1536..2047 mixed at 128 */
    CHECK(frames_are(4 * 512, 512, ramp, ramp, 512, 0));
    half();                                            /* #6: plays 1024..1535 (mixed at 255) */
    CHECK(frames_are(5 * 512, 512, ramp, ramp, 1024, 0));
    half();                                            /* #7 */
    CHECK(frames_are(6 * 512, 512, ramp, ramp, 1536, 1));
    half();                                            /* #8: input exhausted, silence */
    CHECK(frames_zero(7 * 512, 512));
    CHECK_EQ(rr->in_bytes, 0x1000);
    /* 0x40 samples: copied into the ring, but less than a whole block: not mixed */
    RPC(0x426, s0, 0, 0x80);
    RPC(0x428, s0, 1, DATA, 0x80);
    half();
    CHECK_EQ(rr->in_bytes, 0x1080);
    CHECK_EQ(RPC(0x429, rr->slot_sj[0], 1), 0x80);
    half();
    CHECK_EQ(RPC(0x429, rr->slot_sj[0], 1), 0x80);
    CHECK(frames_zero(8 * 512, 2 * 512));
    /* fewer than 0x20 samples waiting: not copied */
    RPC(0x426, s0, 0, 0x30);
    RPC(0x428, s0, 1, DATA, 0x30);
    half();
    CHECK_EQ(rr->in_bytes, 0x1080);
    CHECK_EQ(RPC(0x429, s0, 1), 0x30);
    /* stop: nothing taken any more */
    rna_cmd(r, 1, 0, 0);
    CHECK_EQ(rr->slot_on[0], 0);
    RPC(0x426, s0, 0, 0x100);
    RPC(0x428, s0, 1, DATA + 0x30, 0x100);
    half();
    CHECK_EQ(rr->in_bytes, 0x1080);
    /* destroy: inputs and rings freed, reused by the next PSM */
    RPC(0x409, r);
    CHECK_EQ(x->psm.tap_sj[0], 0);
    CHECK_EQ(x->psm.tap_sj[1], 0);
    uint32_t r2 = RPC(0x408, 1, 0, s0);
    CHECK_EQ(x->rna[0].tap[0], 0);
    RPC(0x409, r2);

    /* stereo: channel 0 left only, channel 1 right only; 0x402 start (arg 1) */
    setup("", 0);
    x = iop.cri;
    ncap = 0;
    rna_seq = -1;
    iop.audio_out = capture;
    CHECK(dtx(1, EEWK + 0x1000, WORK + 0x1000, 0x400) != 0);
    s0 = pcm_sj(DATA, 0x1000, 2048, ramp);
    s1 = pcm_sj(DATA + 0x1000, 0x1000, 2048, ramp2);
    r = RPC(0x408, 2, 0, s0, s1);
    rna_cmd(r, 2, 1, 0);
    CHECK_EQ(x->rna[0].slot_on[1], 1);
    half();
    half();
    rna_cmd(r, 5, 0, 64);                              /* volume 64: >> 2, heard 3 halves later */
    CHECK_EQ(x->psm.tap_vol[0][0], 64);
    CHECK_EQ(x->psm.tap_vol[1][1], 64);
    half();
    half();
    CHECK(frames_zero(0, 2 * 512));                    /* data starts with the 3rd half after the start */
    CHECK(frames_are(2 * 512, 512, ramp, ramp2, 0, 0));
    CHECK(frames_are(3 * 512, 512, ramp, ramp2, 512, 0));
    half();
    CHECK(frames_are(4 * 512, 512, ramp, ramp2, 1024, 2));
    /* a late call catches up every half that fell due */
    c.clock = x->psm.next_half + 3145728u;
    uint32_t before = ncap;
    ps2_iop_cri_audio(&iop);
    CHECK_EQ(ncap - before, 2 * 512);
    CHECK_EQ(x->psm.next_half, c.clock + 3145728u);

    /* two outputs adding up: clipped to +-0x7fff; master volume of AMSOUND applied to the host's copy */
    setup("", 0);
    x = iop.cri;
    ncap = 0;
    rna_seq = -1;
    iop.audio_out = capture;
    CHECK(dtx(1, EEWK + 0x1000, WORK + 0x1000, 0x400) != 0);
    s0 = pcm_sj(DATA, 0x1000, 2048, big);
    s1 = pcm_sj(DATA + 0x1000, 0x1000, 2048, big);
    uint32_t s2 = pcm_sj(DATA + 0x2000, 0x1000, 2048, nbig), s3 = pcm_sj(DATA + 0x3000, 0x1000, 2048, nbig);
    r = RPC(0x408, 2, 0, s0, s2);                      /* left 0x7000, right -0x7000 */
    r2 = RPC(0x408, 2, 0, s1, s3);
    rna_cmd(r, 0, 0, 0);
    rna_cmd(r2, 0, 0, 0);
    for (int i = 0; i < 3; ++i) half();
    CHECK_EQ(cap[2 * 1024], 0x7fff);
    CHECK_EQ(cap[2 * 1024 + 1], -0x7fff);
    CHECK_EQ(x->psm.peak, 0x7fff);
    iop.am = calloc(1, sizeof(Ps2IopAm));              /* as if AMSOUND had set the master volume */
    CHECK(iop.am != NULL);
    half();                                            /* AMSOUND there, master volume never set: full */
    CHECK_EQ(cap[2 * 1536], 0x7fff);
    iop.am->master_vol_calls = 1;
    iop.am->master_vol[0][0] = 0x2000;                 /* half: x 0x4000 / 0x8000 */
    iop.am->master_vol[0][1] = 0x3fff;
    half();
    CHECK_EQ(cap[2 * 2048], 0x3fff);                   /* (0x7fff * 0x4000) >> 15 */
    CHECK_EQ(cap[2 * 2048 + 1], -0x7ffe);              /* (-0x7fff * 0x7ffe) >> 15 */
    iop.am->master_vol[0][0] = 0x8000;                 /* sweep mode: not reproduced, full volume */
    half();
    CHECK_EQ(cap[2 * 2560], 0x7fff);
    iop.audio_out = NULL;
}

/* ---- RCV twofold: 24 kHz input, 48 kHz output (rcv_twofold) ---- */
static int16_t tf_in(int i) { return (int16_t)((i * 7919) % 30000 - 15000); }
static int16_t tf_out(int j) { /* 0, then (prev + s) >> 1 and s for each input s (prev 0 at first) */
    if (j == 0) return 0;
    int i = (j - 1) / 2;
    int32_t s = tf_in(i), prev = i ? tf_in(i - 1) : 0;
    return (int16_t)((j - 1) % 2 ? s : (prev + s) >> 1);
}
static void twofold(void) {
    /* direct: odd rooms owe the input sample to the next call */
    Ps2CriRcv v = {2, 1, 0, 0, 0};
    uint8_t in[2 * 64], out[2 * 256];
    for (int i = 0; i < 64; ++i) { in[2 * i] = (uint8_t)tf_in(i); in[2 * i + 1] = (uint8_t)((uint16_t)tf_in(i) >> 8); }
    int32_t done_in = 0, done_out = 0, ok = 1;
    static const int32_t rooms[] = {5, 1, 2, 7, 4, 3, 10};
    for (size_t q = 0; q < sizeof rooms / sizeof rooms[0]; ++q) {
        int32_t nin = 64 - done_in, nout = rooms[q];
        ok &= ps2_iop_cri_rcv_twofold(&v, in + 2 * done_in, &nin, out + 2 * done_out, &nout);
        CHECK_EQ(nout, rooms[q]);                      /* every room filled */
        done_in += nin;
        done_out += nout;
    }
    CHECK(ok);
    CHECK_EQ(done_out, 32);
    CHECK_EQ(done_in, 16);                             /* 0 owed + 15 x 2 + an interpolated one: 16 taken */
    CHECK_EQ(v.pending, 1);
    CHECK_EQ(v.total_in, 16u);
    CHECK_EQ(v.total_out, 32u);
    int same = 1;
    for (int j = 0; j < done_out; ++j) same &= (int16_t)(out[2 * j] | out[2 * j + 1] << 8) == tf_out(j);
    CHECK(same);
    /* one input sample: the owed sample, then the room left is odd: interpolated from it */
    int32_t nin = 1, nout = 2;
    CHECK(ps2_iop_cri_rcv_twofold(&v, in + 2 * done_in, &nin, out, &nout));
    CHECK_EQ(nin, 1);
    CHECK_EQ(nout, 2);
    CHECK_EQ((int16_t)(out[0] | out[1] << 8), tf_out(32));
    CHECK_EQ((int16_t)(out[2] | out[3] << 8), tf_out(33));
    /* one input sample, even room after the owed sample: kept back, only the owed sample is written */
    nin = 1;
    nout = 3;
    CHECK(ps2_iop_cri_rcv_twofold(&v, in + 2 * (done_in + 1), &nin, out, &nout));
    CHECK_EQ(nin, 0);
    CHECK_EQ(nout, 1);
    CHECK_EQ((int16_t)(out[0] | out[1] << 8), tf_out(34));
    CHECK_EQ(v.pending, 0);
    nin = 0;
    nout = 4;
    CHECK(!ps2_iop_cri_rcv_twofold(&v, in, &nin, out, &nout)); /* no input: the module would run away */
    /* extremes: the sum is taken on 32 bits before the shift */
    Ps2CriRcv w = {2, 0, 0x7fff, 1, 0};
    uint8_t one[4] = {0xff, 0x7f, 0, 0};
    nin = 2;
    nout = 2;
    CHECK(ps2_iop_cri_rcv_twofold(&w, one, &nin, out, &nout));
    CHECK_EQ(nin, 1);
    CHECK_EQ((int16_t)(out[0] | out[1] << 8), 0x7fff);

    /* through PSM: a mono 24 kHz SJ comes out as the 48 kHz stream above */
    setup("", 0);
    Ps2IopCri* x = iop.cri;
    ncap = 0;
    rna_seq = -1;
    iop.audio_out = capture;
    CHECK(dtx(1, EEWK + 0x1000, WORK + 0x1000, 0x400) != 0);
    uint32_t s0 = pcm_sj(DATA, 0x1000, 2048, tf_in), s1 = pcm_sj(DATA + 0x1000, 0x1000, 0, tf_in);
    uint32_t r = RPC(0x408, 2, 0, s0, s1);
    rna_cmd(r, 3, 1, 0);
    rna_cmd(r, 4, 24000, 0);
    rna_cmd(r, 0, 0, 0);
    CHECK_EQ(x->rna[0].rcv[0].ratio, 2);
    CHECK_EQ(x->rna[0].rcv[0].pending, 1);
    for (int i = 0; i < 12; ++i) half();
    CHECK_EQ(x->rna[0].in_bytes, 2u * 2048u);
    uint32_t f = 0;
    while (f < ncap && !cap[2 * f]) ++f;
    CHECK(f >= 512 && f + 4095 < ncap);
    int match = 1;
    for (uint32_t j = 0; j + 1 < 4096 && f + j < ncap; ++j)
        match &= cap[2 * (f + j)] == tf_out((int)j + 1) && cap[2 * (f + j) + 1] == tf_out((int)j + 1);
    CHECK(match);
    /* a rate without a conversion yet: explicit fault, rate in the text */
    rna_cmd(r, 1, 0, 0);
    rna_cmd(r, 4, 44100, 0);
    fault_kind = 0;
    if (setjmp(jb) == 0) rna_cmd(r, 0, 0, 0);
    CHECK_EQ(fault_kind, PS2_FAULT_IOP);
    CHECK(strstr(iop.fault_what, "44100") != NULL);
    iop.audio_out = NULL;
}

/* ---- drivers 8.92 and 9.19 (DEC-187) ---- */
static void version8(void) {
    static const char v8[] = "\0..CRI ADX Driver Ver.8.92(%s %s)", v9[] = "CRI ADX Driver Ver.9.19(";
    CHECK_EQ(ps2_iop_cri_version((const uint8_t*)v8, sizeof v8), 8);
    CHECK_EQ(ps2_iop_cri_version((const uint8_t*)v9, sizeof v9), 9);
    CHECK_EQ(ps2_iop_cri_version((const uint8_t*)v9, 20), 7);        /* cut before the number */
    CHECK_EQ(ps2_iop_cri_version((const uint8_t*)"CRI ADX Driver", 14), 7);
    setup("", 0);
    CHECK_EQ(ps2_iop_cri_sid(&iop), PS2_CRI_SID);
    uint32_t base7 = iop.cri->base;
    uint32_t s = RPC(0x420, DATA, 0x100, 0);
    for (int i = 0; i < 8; ++i) CHECK(RPC(0x408, 1, 0, s) != 0);
    CHECK_EQ(RPC(0x408, 1, 0, s), 0);                                 /* 8 objects in 7.71 */
    setup("", 0);
    CHECK(ps2_iop_cri_start_version(&iop, "", 0, 8));
    Ps2IopCri* x = iop.cri;
    CHECK_EQ(ps2_iop_cri_sid(&iop), PS2_CRI_SID8);
    CHECK(x->base != base7 || x->version == 8);
    ncap = 0;
    rna_seq = -1;
    CHECK(dtx(1, EEWK + 0x1000, WORK + 0x1000, 0x400) != 0);
    s = RPC(0x420, DATA, 0x100, 0);
    uint32_t r = RPC(0x408, 2, 0, s, s), r2 = 0;
    CHECK(r != 0);
    for (int i = 1; i < 16; ++i) { r2 = RPC(0x408, 1, 0, s); CHECK(r2 != 0); }
    CHECK_EQ(RPC(0x408, 1, 0, s), 0);                                 /* 16 from 8.92 on */
    CHECK(x->rna[15].used);
    /* centred at creation: 255 x 180 / 255 on both outputs, in stereo too */
    CHECK_EQ(x->psm.tap_vol[0][0], 180); CHECK_EQ(x->psm.tap_vol[0][1], 180);
    CHECK_EQ(x->psm.tap_vol[1][0], 180); CHECK_EQ(x->psm.tap_vol[1][1], 180);
    rna_cmd(r, 9, 0, (uint32_t)-15);                                  /* channel 0 left, channel 1 beyond right */
    rna_cmd(r, 9, 1, 40);
    CHECK_EQ(x->rna[0].pan[1], 15);
    CHECK_EQ(x->psm.tap_vol[0][0], 255); CHECK_EQ(x->psm.tap_vol[0][1], 0);
    CHECK_EQ(x->psm.tap_vol[1][0], 0); CHECK_EQ(x->psm.tap_vol[1][1], 255);
    rna_cmd(r, 5, 0, 100);                                            /* volume keeps the pan */
    CHECK_EQ(x->psm.tap_vol[0][0], 100); CHECK_EQ(x->psm.tap_vol[1][0], 0);
    rna_cmd(r, 9, 0, 1);                                              /* 100 x 170 / 255 = 66.6 -> 67, 100 x 189 / 255 = 74.1 -> 74 */
    CHECK_EQ(x->psm.tap_vol[0][0], 67); CHECK_EQ(x->psm.tap_vol[0][1], 74);
    rna_cmd(r, 3, 1, 0);                                              /* mono: channel 0's pan everywhere */
    CHECK_EQ(x->psm.tap_vol[1][0], 67); CHECK_EQ(x->psm.tap_vol[1][1], 74);
    rna_cmd(r2, 0, 0, 0);
    CHECK_EQ(x->rna[15].started, 1);
    rna_cmd(r2, 10, 1, 0);                                            /* core 0: already there */
    fault_kind = 0;
    if (setjmp(jb) == 0) rna_cmd(r2, 10, 0, 0);
    CHECK_EQ(fault_kind, PS2_FAULT_IOP);
    CHECK(FAULTS(0x40a, 1, 0, 0));                                    /* live object */
    CHECK_EQ(RPC(0x40a, 0, 0, 0), 0);
    RPC(0x40c, 0);
    CHECK(FAULTS(0x40b, 0)); CHECK(FAULTS(0x40d, 0)); CHECK(FAULTS(0x40e, 0)); CHECK(FAULTS(0x40f, 0));
}

/* ---- function numbers the module ignores ---- */
static void ignored(void) {
    setup("", 0);
    ISW(BUF, 0x55);
    for (uint32_t f = 0; f < 2; ++f) CHECK_EQ(ps2_iop_cri_call(&iop, f, BUF, 4), BUF);
    CHECK_EQ(ps2_iop_cri_call(&iop, 0x404, BUF, 4), BUF);
    CHECK_EQ(ps2_iop_cri_call(&iop, 0x440, BUF, 4), BUF);
    CHECK_EQ(ps2_iop_cri_call(&iop, 0x3ff, BUF, 4), BUF);
    CHECK_EQ(iop.cri->ignored_calls, 5);
    CHECK_EQ(IW(BUF), 0x55);
}

int main(void) {
    ram = calloc(PS2_RAM_SIZE, 1);
    vram = calloc(PS2_GS_VRAM_WORDS, 4);
    if (!ram || !vram) return 2;
    rbf();
    mem();
    uni();
    dtx_sjx();
    rna();
    psm();
    twofold();
    version8();
    ignored();
    ps2_kernel_free(&k);
    ps2_iop_free(&iop);
    printf("iop-cri: %d checks, %d failures\n", checks, failures);
    free(vram);
    free(ram);
    return failures ? 1 : 0;
}
