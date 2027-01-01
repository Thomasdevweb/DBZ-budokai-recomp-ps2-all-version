/* Tests of the native IOP side of SIF (ps2_iop.c, DEC-019).
 *
 * The EE side is written here in C with the shape of recompiled code (as in
 * test_kernel.c): it builds SIF command and RPC packets with the layouts of
 * the documented EE libraries (ps2sdk sifcmd/sifrpc, used as documentation),
 * sends them with the kernel services sceSifSetDma / sceSifSetDChain, and
 * receives replies with a DMAC channel 5 handler that copies the packet and
 * re-arms SIF0, like the console's SIF command handler. A fake disc supplies
 * files. The game's own Sony library is the other check (test game-boot). */
#include "runtime/ps2_hw.h"
#include "runtime/ps2_iop.h"
#include "runtime/ps2_iop_cri.h"
#include "runtime/ps2_iop_am.h"
#include "runtime/ps2_iop_sdr.h"
#include "runtime/ps2_iop_mc.h"
#include "runtime/ps2_iop_pad.h"
#include "runtime/ps2_kernel.h"
#include "mcard_fixture.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llx, expected %llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

enum { V0 = 2, V1 = 3, A0 = 4, A1 = 5, A2 = 6, A3 = 7 };

static Ps2Ctx c;
static Ps2Kernel k;
static Ps2Gs gs;
static Ps2Hw hw;
static Ps2Iop iop;
static uint32_t* vram;
static jmp_buf jb;
static int fault_kind;
static uint32_t fault_addr;

static void on_fault(Ps2Ctx* cc, int kind, uint32_t pc, uint32_t addr) {
    (void)cc; (void)pc;
    fault_kind = kind;
    fault_addr = addr;
    longjmp(jb, 1);
}
static uint32_t sys(int32_t n, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    c.gpr[V1][0] = ps2_sext32((uint32_t)n);
    c.gpr[A0][0] = ps2_sext32(a0);
    c.gpr[A1][0] = ps2_sext32(a1);
    c.gpr[A2][0] = ps2_sext32(a2);
    c.gpr[A3][0] = ps2_sext32(a3);
    ps2_syscall(&c, 0x1000, 0);
    return (uint32_t)c.gpr[V0][0];
}
static void block(uint32_t n) { PS2_BLOCK(&c, 0x2000u, n); }
static uint32_t ld(uint32_t a) { return (uint32_t)ps2_ld(&c, a, 4, 0, 0); }
static void st(uint32_t a, uint32_t v) { ps2_st(&c, a, 4, v, 0); }

/* ---- fake disc ---- */
#define LSN_IRX 100u
#define LSN_IMG 200u
#define LSN_BIN 300u
static int unsafe_lookups; /* paths with "." or ".." components that reached the disc */
static int disc_find(void* u, const char* path, uint32_t* lsn, uint32_t* size) {
    (void)u;
    if (strstr(path, "/../") || strstr(path, "/./")) { ++unsafe_lookups; *lsn = LSN_IRX; *size = 1000; return 1; } /* a lax lookup */
    static const struct { const char* p; uint32_t l, s; } files[] = {
        {"/MODULES/TEST.IRX", LSN_IRX, 1000}, {"/MODULES/IMG.IMG", LSN_IMG, 4096}, {"/DATA/FILE.BIN", LSN_BIN, 5000},
        {"/MODULES/CRI_ADXI.IRX", LSN_IRX, 1000}, {"/MODULES/AMSOUND.IRX", LSN_IRX, 1000}, {"/MODULES/SDRDRV.IRX", LSN_IRX, 1000}, {"/MODULES/MCSERV.IRX", LSN_IRX, 1000}, {"/MODULES/PADMAN.IRX", LSN_IRX, 1000}, {"/MODULES/MTAPMAN.IRX", LSN_IRX, 1000}};
    for (size_t i = 0; i < sizeof files / sizeof files[0]; ++i)
        if (!strcmp(path, files[i].p)) { *lsn = files[i].l; *size = files[i].s; return 1; }
    return 0;
}
#define LSN_OUTSIDE 900000u /* sectors past the end of the fake image */
static int disc_read(void* u, uint32_t lsn, uint32_t n, uint8_t* out) {
    (void)u;
    if (lsn >= LSN_OUTSIDE) return 0;
    for (uint32_t i = 0; i < n * 2048u; ++i) out[i] = (uint8_t)(lsn + i);
    if (lsn == LSN_IMG) memcpy(out + 100, "PsIIloadfile2431", 16);
    return 1;
}

/* ---- EE side ---- */
#define PKTBUF 0x00210000u /* EE command receive buffer */
#define SEND 0x00211000u
#define DMAT 0x00212000u
#define XDATA 0x00213000u
#define RECV 0x00214000u
#define CD 0x00215000u
#define FILE_OUT 0x00216000u
#define CD_INFO 0x00217000u
#define CD_WORD 0x00217100u
#define CD_BUF 0x00220004u /* not 64-byte aligned */
#define F_MAIN 0x00100000u
#define F_SIFH 0x00100100u
#define F_MAIN_B 0x00100200u
#define F_MAIN_C 0x00100300u
#define F_MAIN_D 0x00100400u
#define F_MAIN_E 0x00100500u
#define F_MAIN_F 0x00100600u
#define F_MAIN_G 0x00100700u
#define F_MAIN_H 0x00100800u
#define F_MAIN_I 0x00100900u
#define F_MAIN_J 0x00100a00u
#define F_MAIN_K 0x00100b00u
#define F_MAIN_L 0x00100c00u
#define F_MAIN_M 0x00100d00u
#define F_MAIN_N 0x00100e00u
#define F_MAIN_G2 0x00100f00u
#define F_MAIN_J2 0x00101000u
#define F_MAIN_J3 0x00101100u
#define F_MAIN_J4 0x00101200u
#define F_MAIN_J5 0x00101300u

static uint8_t rec[16][64]; /* packets received by the EE handler */
static int nrec, no_rearm;
static uint32_t w(int i, int off) { return (uint32_t)rec[i][off] | (uint32_t)rec[i][off + 1] << 8 | (uint32_t)rec[i][off + 2] << 16 | (uint32_t)rec[i][off + 3] << 24; }

static void f_sifh(Ps2Ctx* cc) { /* DMAC channel 5 handler */
    (void)cc;
    CHECK_EQ(c.gpr[A0][0], 5);
    uint32_t psize = ld(PKTBUF) & 0xffu;
    if (psize && nrec < 16) {
        for (int i = 0; i < 64; i += 4) {
            uint32_t v = ld(PKTBUF + (uint32_t)i);
            rec[nrec][i] = (uint8_t)v; rec[nrec][i + 1] = (uint8_t)(v >> 8); rec[nrec][i + 2] = (uint8_t)(v >> 16); rec[nrec][i + 3] = (uint8_t)(v >> 24);
        }
        ++nrec;
        st(PKTBUF, 0);
    }
    if (!no_rearm) sys(-0x78, 0, 0, 0, 0); /* isceSifSetDChain */
    c.gpr[V0][0] = 0;
}
/* header + words at SEND, optional extra data, header to the IOP command buffer */
static void send(uint32_t cid, uint32_t psize, const uint32_t* words, int nwords, uint32_t extra_src, uint32_t extra_dest, uint32_t esize) {
    st(SEND, psize | esize << 8);
    st(SEND + 4, esize ? extra_dest : 0);
    st(SEND + 8, cid);
    for (int i = 0; i < nwords; ++i) st(SEND + 12 + 4u * (uint32_t)i, words[i]);
    uint32_t n = 0;
    if (esize) { st(DMAT, extra_src); st(DMAT + 4, extra_dest); st(DMAT + 8, esize); st(DMAT + 12, 0); n = 1; }
    uint32_t to = sys(0x7a, 0x80000000u, 0, 0, 0); /* SIF_SYSREG_SUBADDR */
    st(DMAT + 16 * n, SEND); st(DMAT + 16 * n + 4, to); st(DMAT + 16 * n + 8, psize); st(DMAT + 16 * n + 12, 0x44); /* ERT | INT_O */
    CHECK(sys(0x77, DMAT, n + 1, 0, 0) != 0);
}
static void wait_rec(int n) { for (int i = 0; i < 1000 && nrec < n; ++i) block(10); CHECK_EQ(nrec, n); }
static void sif_init(void) {
    CHECK(sys(0x12, 5, F_SIFH, 0, 0) > 0); /* AddDmacHandler(SIF0) */
    sys(0x16, 5, 0, 0, 0);                  /* EnableDmac */
    sys(0x78, 0, 0, 0, 0);                  /* sceSifSetDChain */
    sys(0x79, 0x80000000u, sys(0x7a, 2, 0, 0, 0), 0, 0); /* SIF_SYSREG_SUBADDR = SMCOM */
    uint32_t initw[2] = {0, PKTBUF};        /* opt 0, buf */
    send(0x80000002u, 20, initw, 2, 0, 0, 0);
}
/* RPC: bind sid, returns the server descriptor (sd) and buffer */
static uint32_t bind(uint32_t sid, uint32_t* buf) {
    int n0 = nrec;
    uint32_t b[6] = {0, 0x11, SEND, 7, CD, sid}; /* opt, rec_id, pkt_addr, rpc_id, cd, sid */
    send(0x80000009u, 64, b, 6, 0, 0, 0);
    wait_rec(n0 + 1);
    CHECK_EQ(w(n0, 8), 0x80000008u);  /* RPC_END */
    CHECK_EQ(w(n0, 0x10), 0x11);      /* request ids copied back */
    CHECK_EQ(w(n0, 0x14), SEND);
    CHECK_EQ(w(n0, 0x18), 7);
    CHECK_EQ(w(n0, 0x1c), CD);
    CHECK_EQ(w(n0, 0x20), 0x80000009u);
    if (buf) *buf = w(n0, 0x28);
    return w(n0, 0x24);
}
static void call(uint32_t sd, uint32_t buf, uint32_t fno, uint32_t ssize, uint32_t rsize) {
    if (nrec == 16) nrec = 0; /* long scenarios (N): every reply has been checked, recycle the buffer */
    int n0 = nrec;
    uint32_t b[13] = {0, 0x11, SEND, 8, CD, fno, ssize, RECV, rsize, 1, sd, 0, 0};
    send(0x8000000au, 64, b, 11, XDATA, buf, ssize);
    wait_rec(n0 + 1);
    CHECK_EQ(w(n0, 8), 0x80000008u);
    CHECK_EQ(w(n0, 0x20), 0x8000000au);
    CHECK_EQ(w(n0, 4), rsize ? RECV : 0); /* result data sent to the receive buffer */
}
static void put_str(uint32_t a, const char* s) {
    size_t n = strlen(s) + 1;
    for (size_t i = 0; i < n; ++i) ps2_st(&c, a + (uint32_t)i, 1, (uint8_t)s[i], 0);
}

/* A: registers, command handshake, RPC init, IOP heap */
static void f_main(Ps2Ctx* cc) {
    (void)cc;
    CHECK_EQ(sys(0x7a, 4, 0, 0, 0), PS2_SIF_STAT_SIFINIT | PS2_SIF_STAT_CMDINIT | PS2_SIF_STAT_BOOTEND); /* booted */
    CHECK_EQ(sys(0x7a, 2, 0, 0, 0), PS2_IOP_CMD_BUF);
    CHECK_EQ(ld(PS2_SIF_SMFLG), PS2_SIF_STAT_SIFINIT | PS2_SIF_STAT_CMDINIT | PS2_SIF_STAT_BOOTEND);
    sys(0x79, 3, 5, 0, 0);
    CHECK_EQ(sys(0x7a, 3, 0, 0, 0), 5);      /* MSFLG: EE writes set */
    sys(0x79, 3, 2, 0, 0);
    CHECK_EQ(sys(0x7a, 3, 0, 0, 0), 7);
    sys(0x79, 0x80000001u, 0x1234, 0, 0);
    CHECK_EQ(sys(0x7a, 0x80000001u, 0, 0, 0), 0x1234);
    CHECK_EQ((int32_t)sys(0x76, 1, 0, 0, 0) < 0, 1); /* DmaStat: complete */
    CHECK_EQ(sys(0x77, DMAT, 0, 0, 0), 0);      /* no transfer */

    sif_init();
    CHECK_EQ(iop.ee_pktbuf, 0);      /* processed at the next event point, not inside the service */
    block(1);
    CHECK_EQ(iop.ee_pktbuf, PKTBUF);
    CHECK_EQ(nrec, 0);
    uint32_t rpcinit[1] = {1};                  /* INIT_CMD opt 1 (SifInitRpc) */
    send(0x80000002u, 16, rpcinit, 1, 0, 0, 0);
    wait_rec(1);
    CHECK_EQ(w(0, 8), 0x80000001u);             /* SET_SREG */
    CHECK_EQ(w(0, 0) & 0xff, 24);
    CHECK_EQ(w(0, 16), 0);                      /* SIF_SREG_RPCINIT */
    CHECK_EQ(w(0, 20), 1);
    CHECK_EQ(ld(PS2_HW_D5_CHCR) & 0x100, 0x100); /* re-armed by the handler */
    sys(0x6b, 0, 0, 0, 0);                      /* sceSifStopDma */
    CHECK_EQ(ld(PS2_HW_D5_CHCR) & 0x100, 0);
    sys(0x78, 0, 0, 0, 0);

    uint32_t hbuf, sd = bind(0x80000003u, &hbuf);
    CHECK(sd != 0 && hbuf != 0 && hbuf < PS2_IOP_HEAP_BASE);
    CHECK_EQ(bind(0x80000003u, NULL), sd);      /* the same server again */
    st(XDATA, 100);
    call(sd, hbuf, 1, 4, 4);
    uint32_t a1 = ld(RECV);
    CHECK(a1 >= PS2_IOP_HEAP_BASE && a1 < PS2_IOP_HEAP_END && !(a1 & 15));
    call(sd, hbuf, 1, 4, 4);
    uint32_t a2 = ld(RECV);
    CHECK_EQ(a2, a1 + 112);                     /* 100 rounded to 16 */
    st(XDATA, a1);
    call(sd, hbuf, 2, 4, 4);
    CHECK_EQ(ld(RECV), 0);                      /* freed */
    call(sd, hbuf, 2, 4, 4);
    CHECK_EQ(ld(RECV), 0xffffffffu);            /* not allocated any more */
    st(XDATA, 50);
    call(sd, hbuf, 1, 4, 4);
    CHECK_EQ(ld(RECV), a1);                     /* first fit */
    st(XDATA, 0x00200000u);
    call(sd, hbuf, 1, 4, 4);
    CHECK_EQ(ld(RECV), 0);                      /* more than the heap */
    st(XDATA, a2);                              /* load a file into IOP memory */
    put_str(XDATA + 4, "cdrom0:\\DATA\\FILE.BIN;1");
    call(sd, hbuf, 3, 256, 4);
    CHECK_EQ(ld(RECV), 0);
    CHECK_EQ(iop.ram[a2], (uint8_t)LSN_BIN);
    CHECK_EQ(iop.ram[a2 + 4999], (uint8_t)(LSN_BIN + 4999));
    sys(4, 0, 0, 0, 0);
}

/* B: loadfile before any reboot */
static void f_main_b(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\TEST.IRX;1");
    call(sd, buf, 0, 512, 8);
    CHECK_EQ(ld(RECV), 1);                      /* module id */
    CHECK_EQ(ld(RECV + 4), 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\NONE.IRX");
    call(sd, buf, 0, 512, 8);
    CHECK_EQ((int32_t)ld(RECV), -203);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\..\\MODULES\\TEST.IRX");
    call(sd, buf, 0, 512, 8);
    CHECK_EQ((int32_t)ld(RECV), -203);          /* unsafe path refused */
    CHECK_EQ(unsafe_lookups, 0);                /* ... before any disc lookup */
    put_str(XDATA + 8, "cdrom0:\\MODULES\\TEST.IRX");
    call(sd, buf, 0, 512, 8);
    CHECK_EQ(ld(RECV), 2);                      /* second module: next id */
    CHECK_EQ(iop.nmodules, 2);
    CHECK_EQ(iop.unsupported[PS2_IOPU_MODULE_NO_NATIVE], 2);
    CHECK(!strcmp(iop.modules[0].name, "TEST"));
    call(sd, buf, 0xff, 0, 4);                  /* version: no image booted -> fault */
}

/* C: IOP reset with an image, version from the image, packets during reboot */
static void f_main_c(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    const char* arg = "rom0:UDNL cdrom0:\\MODULES\\IMG.IMG;1";
    uint32_t words[2] = {(uint32_t)strlen(arg), 0}; /* opt, arglen, mode */
    st(SEND + 12, 0);
    for (int i = 0; i < 80; i += 4) st(SEND + 24 + (uint32_t)i, 0);
    put_str(SEND + 24, arg);
    st(SEND, 104);
    st(SEND + 4, 0);
    st(SEND + 8, 0x80000003u);
    st(SEND + 16, words[0]);
    st(SEND + 20, words[1]);
    sys(0x79, 4, PS2_SIF_STAT_BOOTEND, 0, 0);   /* the EE clears BOOTEND before the reset */
    st(DMAT, SEND); st(DMAT + 4, sys(0x7a, 0x80000000u, 0, 0, 0)); st(DMAT + 8, 104); st(DMAT + 12, 0x44);
    uint64_t t0 = c.clock;
    sys(0x77, DMAT, 1, 0, 0);
    sys(0x79, 4, PS2_SIF_STAT_SIFINIT | PS2_SIF_STAT_CMDINIT, 0, 0);
    sys(0x79, 0x80000000u, 0, 0, 0);
    block(10);
    CHECK_EQ(iop.reboots, 1);
    CHECK_EQ(iop.up, 0);
    CHECK_EQ(sys(0x7a, 4, 0, 0, 0) & PS2_SIF_STAT_BOOTEND, 0);
    uint32_t initw[2] = {0, PKTBUF};
    sys(0x79, 0x80000000u, PS2_IOP_CMD_BUF, 0, 0);
    send(0x80000002u, 20, initw, 2, 0, 0, 0);   /* sent while rebooting: ignored */
    CHECK_EQ(iop.unsupported[PS2_IOPU_DROPPED], 1);
    while (!(sys(0x7a, 4, 0, 0, 0) & PS2_SIF_STAT_BOOTEND)) block(100);
    CHECK(c.clock >= t0 + iop.reboot_cycles && c.clock < t0 + iop.reboot_cycles + 1000);
    CHECK_EQ(sys(0x7a, 4, 0, 0, 0), PS2_SIF_STAT_SIFINIT | PS2_SIF_STAT_CMDINIT | PS2_SIF_STAT_BOOTEND);
    CHECK_EQ(iop.ee_pktbuf, 0);                 /* a new IOP */
    CHECK(!strcmp(iop.image, "cdrom0:\\MODULES\\IMG.IMG;1"));
    send(0x80000002u, 20, initw, 2, 0, 0, 0);
    uint32_t buf, sd = bind(0x80000006u, &buf);
    call(sd, buf, 0xff, 0, 4);
    CHECK_EQ(ld(RECV), 0x31333432u);            /* "2431" from the image's PsIIloadfile tag */
    sys(4, 0, 0, 0, 0);
}

/* D: bind to a server without native implementation */
static void f_main_d(Ps2Ctx* cc) { (void)cc; sif_init(); bind(0x80000999u, NULL); }
/* E: SIF command without native implementation */
static void f_main_e(Ps2Ctx* cc) { (void)cc; sif_init(); send(0x80000004u, 16, NULL, 0, 0, 0, 0); block(10); }

/* F: one packet per arming of SIF0 */
static void f_main_f(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    no_rearm = 1;
    uint32_t rpcinit[1] = {1};
    send(0x80000002u, 16, rpcinit, 1, 0, 0, 0);
    send(0x80000002u, 16, rpcinit, 1, 0, 0, 0);
    for (int i = 0; i < 50; ++i) block(10);
    CHECK_EQ(nrec, 1);
    CHECK_EQ(iop.nout, 1);                      /* the second waits */
    sys(0x78, 0, 0, 0, 0);
    wait_rec(2);
    sys(4, 0, 0, 0, 0);
}

/* G: cdvdfsv */
/* sceCdReadClock oracle: civil date of a day count from 2000-01-01 by H. Hinnant's
 * civil_from_days (a different method from the runtime's loop), then BCD */
static unsigned tbcd(unsigned v) { return (v / 10u) << 4 | v % 10u; }
static int clock_is(int64_t t) {
    int64_t z = t / 86400 + 10957 + 719468;      /* days from 1970-01-01, shifted to 0000-03-01 */
    int64_t era = z / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    unsigned d = (unsigned)(doy - (153 * mp + 2) / 5 + 1), m = (unsigned)(mp < 10 ? mp + 3 : mp - 9);
    unsigned y = (unsigned)(yoe + era * 400 + (m <= 2));
    uint32_t w0 = ld(RECV), w1 = ld(RECV + 4), w2 = ld(RECV + 8), w3 = ld(RECV + 12);
    uint32_t e1 = tbcd((unsigned)(t % 60)) << 8 | tbcd((unsigned)(t / 60 % 60)) << 16 | tbcd((unsigned)(t / 3600 % 24)) << 24;
    uint32_t e2 = tbcd(d) << 8 | tbcd(m) << 16 | tbcd(y % 100u) << 24;
    return w0 == 1 && w1 == e1 && w2 == e2 && w3 == 0;
}
static int clock_now(int64_t epoch) {           /* the server ran at most a second before c.clock */
    int64_t s = (int64_t)(c.clock / PS2_EE_HZ);
    return clock_is(epoch + s) || (s > 0 && clock_is(epoch + s - 1));
}

static void f_main_g(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x8000059au, &buf);
    st(XDATA, 0);
    call(sd, buf, 0, 4, 4);
    CHECK_EQ(ld(RECV), 2);                      /* SCECdComplete */
    sd = bind(0x8000059cu, &buf);               /* the newer libcdvd's, DEC-187 */
    st(XDATA, 0);
    st(RECV, 0x5a5a5a5au);
    call(sd, buf, 0, 4, 4);
    CHECK_EQ(ld(RECV), 2);
    sd = bind(0x80000593u, &buf);
    st(XDATA, 2);
    call(sd, buf, 0x22, 4, 4);
    CHECK_EQ(ld(RECV), 1);                      /* sceCdMmode */
    st(RECV, 0x5a5a5a5au);
    call(sd, buf, 0x0c, 0, 4);
    CHECK_EQ(ld(RECV), 0x0a);                   /* sceCdStatus: SCECdStatPause, tray closed */
    st(RECV, 0x5a5a5a5au);
    call(sd, buf, 0x04, 0, 4);
    CHECK_EQ(ld(RECV), 0);                      /* sceCdGetError: SCECdErNO */
    /* sceCdReadClock: result 1, then stat, sec, min, hour, pad, day, month, year
     * in BCD: the fixed start date (2003-01-01 12:00:00 by default) + guest time */
    for (int i = 0; i < 16; i += 4) st(RECV + (uint32_t)i, 0x5a5a5a5au);
    call(sd, buf, 0x01, 0, 16);
    CHECK(clock_now(PS2_IOP_CLOCK_DEFAULT_EPOCH));
    if (c.clock < PS2_EE_HZ) {                  /* under a second of guest time: the start date itself */
        CHECK_EQ(ld(RECV + 4), 0x12000000u);
        CHECK_EQ(ld(RECV + 8), 0x03010100u);
    }
    static const int64_t epochs[] = {131414399, 131327999, 189302399, 3155759999, 0x7fffffff, 1,
                                     3160857600, 3160857599, 3160771199, 3163449600, 3187209600, 3187296000};  /* 2100: not a leap year */
    for (size_t i = 0; i < sizeof epochs / sizeof epochs[0]; ++i) {  /* leap days, ends of years, 2099 */
        iop.clock_epoch = epochs[i] - (int64_t)(c.clock / PS2_EE_HZ);
        call(sd, buf, 0x01, 0, 16);
        CHECK(clock_now(iop.clock_epoch));
    }
    iop.clock_epoch = 0;
    memset(ps2_iop_mem(&iop, buf, 16), 0xa5, 16); /* the whole reply is written, padding included */
    block(3 * PS2_EE_HZ);                       /* guest time moves the clock on */
    CHECK(c.clock >= 3ull * PS2_EE_HZ);
    call(sd, buf, 0x01, 0, 16);
    CHECK(clock_now(PS2_IOP_CLOCK_DEFAULT_EPOCH));
    CHECK(!clock_is(PS2_IOP_CLOCK_DEFAULT_EPOCH));
    CHECK_EQ(iop.cd_scmd[1], 14);
    sd = bind(0x80000597u, &buf);
    for (int i = 0; i < 292; i += 4) st(XDATA + (uint32_t)i, 0);
    put_str(XDATA + 32, "\\DATA\\FILE.BIN;1");
    st(XDATA + 288, FILE_OUT);
    call(sd, buf, 0, 292, 4);
    CHECK_EQ(ld(RECV), 1);
    CHECK_EQ(ld(FILE_OUT), LSN_BIN);            /* sceCdlFILE.lsn */
    CHECK_EQ(ld(FILE_OUT + 4), 5000);
    CHECK_EQ(ld(FILE_OUT + 8), 0x454c4946u);    /* sceCdlFILE.name: last component, "FILE.BIN;1" */
    put_str(XDATA + 32, "\\DATA\\NONE.BIN;1");
    call(sd, buf, 0, 292, 4);
    CHECK_EQ(ld(RECV), 0);
    /* 296-byte layout (SLPS-25174's libcdvd): name at +0x24, destination at +0x124, 36-byte sceCdlFILE */
    for (int i = 0; i < 0x128; i += 4) st(XDATA + (uint32_t)i, 0);
    for (int i = 0; i < 48; i += 4) st(FILE_OUT + (uint32_t)i, 0x5a5a5a5au);
    put_str(XDATA + 0x24, "\\DATA\\FILE.BIN;1");
    st(XDATA + 0x124, FILE_OUT);
    call(sd, buf, 0, 0x128, 4);
    CHECK_EQ(ld(RECV), 1);
    CHECK_EQ(ld(FILE_OUT), LSN_BIN);
    CHECK_EQ(ld(FILE_OUT + 4), 5000);
    CHECK_EQ(ld(FILE_OUT + 8), 0x454c4946u);    /* "FILE" */
    CHECK_EQ(ld(FILE_OUT + 0x18), 0);           /* date: not provided */
    CHECK_EQ(ld(FILE_OUT + 0x20), 0);           /* 9th word: 0 */
    CHECK_EQ(ld(FILE_OUT + 0x24), 0x5a5a5a5au); /* nothing past 36 bytes */
    put_str(XDATA + 0x24, "\\DATA\\NONE.BIN;1");
    call(sd, buf, 0, 0x128, 4);
    CHECK_EQ(ld(RECV), 0);
    /* 300-byte layout (SLPS-25330's libcdvd): the same, then the disc layer */
    put_str(XDATA + 0x24, "\\DATA\\FILE.BIN;1");
    st(XDATA + 0x128, 0);
    put_str(XDATA + 0x24, "\\\\DATA\\FILE.BIN;1"); /* doubled separator, as the games write it */
    st(FILE_OUT, 0);
    call(sd, buf, 0, 0x12c, 4);
    CHECK_EQ(ld(RECV), 1);
    CHECK_EQ(ld(FILE_OUT), LSN_BIN);
    sd = bind(0x80000595u, &buf);
    st(XDATA, 0);
    st(RECV, 0x5a5a5a5au);
    call(sd, buf, 0x0e, 4, 4);
    CHECK_EQ(ld(RECV), 2);                      /* N-command 14, sceCdDiskReady: SCECdComplete */
    /* sceCdRead (N-command 1): 2 sectors of FILE.BIN to an unaligned EE buffer */
    for (uint32_t i = 0; i < 0x90; i += 4) st(CD_INFO + i, 0x5a5a5a5au);
    st(CD_WORD, 0x5a5a5a5au);
    st(CD_BUF - 4, 0xa5a5a5a5u);
    st(CD_BUF + 2 * 2048, 0xa5a5a5a5u);
    st(XDATA, LSN_BIN);
    st(XDATA + 4, 2);
    st(XDATA + 8, CD_BUF);
    st(XDATA + 12, 0x00000100u);                /* mode: trycount 0, spindle 1, datapattern 0 (2048 bytes) */
    st(XDATA + 16, CD_INFO);
    st(XDATA + 20, CD_WORD);
    call(sd, buf, 1, 24, 0);
    CHECK_EQ(iop.cd_reads, 1);
    CHECK_EQ(iop.cd_read_sectors, 2);
    CHECK_EQ(iop.cd_ncmd[1], 1);
    CHECK_EQ(iop.cd_ncmd[0x0e], 1);
    CHECK_EQ(c.ram[CD_BUF], (uint8_t)LSN_BIN);                 /* fake disc: byte i of the read = lsn + i */
    CHECK_EQ(c.ram[CD_BUF + 2048], (uint8_t)(LSN_BIN + 2048));
    CHECK_EQ(c.ram[CD_BUF + 4095], (uint8_t)(LSN_BIN + 4095));
    CHECK_EQ(ld(CD_BUF - 4), 0xa5a5a5a5u);      /* nothing written around the buffer */
    CHECK_EQ(ld(CD_BUF + 4096), 0xa5a5a5a5u);
    for (uint32_t i = 0; i < 16; i += 4) CHECK_EQ(ld(CD_INFO + i), 0); /* head / tail sizes 0: all read in place */
    CHECK_EQ(ld(CD_INFO + 16), 0x5a5a5a5au);    /* head / tail bytes not written */
    CHECK_EQ(ld(CD_WORD), 0x5a5a5a5au);         /* second EE word left untouched */
    /* 2340-byte sectors (datapattern 2): not supported -> fault */
    st(XDATA + 12, 0x00020100u);
    call(sd, buf, 1, 24, 0);
}

/* G2: sceCdRead requests refused: no sector, sectors outside the image, no disc */
static uint32_t g2_case;
static void f_main_g2(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x80000595u, &buf);
    st(XDATA, g2_case == 1 ? LSN_OUTSIDE : LSN_BIN);
    st(XDATA + 4, g2_case == 0 ? 0 : 1);
    st(XDATA + 8, CD_BUF);
    st(XDATA + 12, 0);
    st(XDATA + 16, CD_INFO);
    st(XDATA + 20, CD_WORD);
    if (g2_case == 2) iop.disc.read = NULL;
    call(sd, buf, 1, 24, 0);
}

/* sends an IOP reset (rom0:UDNL with an image) and lets the command arrive */
static void iop_reset(void) {
    const char* arg = "rom0:UDNL cdrom0:\\MODULES\\IMG.IMG;1";
    st(SEND + 12, 0);
    for (int i = 0; i < 80; i += 4) st(SEND + 24 + (uint32_t)i, 0);
    put_str(SEND + 24, arg);
    st(SEND, 104); st(SEND + 4, 0); st(SEND + 8, 0x80000003u);
    st(SEND + 16, (uint32_t)strlen(arg)); st(SEND + 20, 0);
    sys(0x79, 4, PS2_SIF_STAT_BOOTEND, 0, 0);
    st(DMAT, SEND); st(DMAT + 4, sys(0x7a, 0x80000000u, 0, 0, 0)); st(DMAT + 8, 104); st(DMAT + 12, 0x44);
    sys(0x77, DMAT, 1, 0, 0);
    block(10);
}

/* H: CRI ADX driver (DEC-020): LoadModule with arguments makes the DTX server
 * available; calls go through SIF RPC; a reboot removes it */
static void f_main_h(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 19);                              /* arg_len */
    put_str(XDATA + 8, "cdrom0:\\MODULES\\CRI_ADXI.IRX;1");
    put_str(XDATA + 260, "thpri=33");
    put_str(XDATA + 269, "spucore=1");
    call(sd, buf, 0, 512, 8);
    CHECK_EQ(ld(RECV), 1);
    CHECK(iop.cri != NULL);
    CHECK_EQ(iop.modules[0].native, 1);
    CHECK_EQ(iop.unsupported[PS2_IOPU_MODULE_NO_NATIVE], 0);
    CHECK_EQ(iop.cri->thpri, 33);
    CHECK_EQ(iop.cri->spucore, 1);
    uint32_t cbuf, csd = bind(PS2_CRI_SID, &cbuf);
    CHECK(csd != 0 && cbuf != 0);
    st(XDATA, 0x00150000u); st(XDATA + 4, 0x100); st(XDATA + 8, 0);
    call(csd, cbuf, 0x420, 12, 4);              /* SJRBF create */
    uint32_t sj = ld(RECV);
    CHECK(sj != 0);
    st(XDATA, sj); st(XDATA + 4, 0);
    call(csd, cbuf, 0x429, 8, 4);               /* free bytes */
    CHECK_EQ(ld(RECV), 0x100);
    CHECK_EQ(iop.cri->calls, 2);
    uint32_t v0 = (uint32_t)k.vblank_count;
    while ((uint32_t)k.vblank_count < v0 + 2) block(1000);
    block(10);
    CHECK(iop.cri->ticks >= 2);                 /* the driver's loop runs once per VBLANK */
    iop_reset();                                /* a new IOP has no CRI driver */
    CHECK_EQ(iop.reboots, 1);
    CHECK(iop.cri == NULL);
    sys(4, 0, 0, 0, 0);
}
/* I: the DTX server exists only once CRI_ADXI.IRX is loaded */
static void f_main_i(Ps2Ctx* cc) { (void)cc; sif_init(); bind(PS2_CRI_SID, NULL); }

/* J: AMSOUND driver (DEC-021). am_case 0: load, bind, functions 0 and 1, reset;
 * 1: a function not implemented faults; 2: a number past the module's table
 * faults; 3: a reply expected from a NULL buffer faults; 4: no server without
 * the module */
static int am_case;
static uint32_t ld_iop(uint32_t a) {
    const uint8_t* b = ps2_iop_mem(&iop, a, 4);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static void wr_iop(uint32_t a, uint32_t v) {
    uint8_t* b = ps2_iop_mem(&iop, a, 4);
    for (int i = 0; i < 4; ++i) b[i] = (uint8_t)(v >> (8 * i));
}
static void am_effect(uint32_t sd, uint32_t buf, uint32_t cores, uint32_t mode, uint32_t dl, uint32_t dr, uint32_t delay, uint32_t fb) {
    st(XDATA, cores); st(XDATA + 4, mode); st(XDATA + 8, dl | dr << 16); st(XDATA + 12, delay); st(XDATA + 16, fb);
    call(sd, buf, 0x22, 0x14, 0);
}
static void f_main_j(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    if (am_case == 4) bind(PS2_AM_SID, NULL);
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);                               /* arg_len */
    put_str(XDATA + 8, "cdrom0:\\MODULES\\AMSOUND.IRX;1");
    call(sd, buf, 0, 512, 8);
    CHECK_EQ(ld(RECV), 1);
    CHECK(iop.am != NULL);
    CHECK_EQ(iop.modules[0].native, 1);
    CHECK_EQ(iop.unsupported[PS2_IOPU_MODULE_NO_NATIVE], 0);
    uint32_t abuf, asd = bind(PS2_AM_SID, &abuf);
    CHECK(asd != 0 && abuf != 0);
    if (am_case == 1) call(asd, abuf, 2, 0, 0);
    if (am_case == 2) call(asd, abuf, 0x23, 0, 0);  /* the module's table has 0x23 entries */
    if (am_case == 3) call(asd, abuf, 0, 0, 4);
    call(asd, abuf, 0, 0, 0);                   /* NULL entry: "Illegal request", no effect */
    CHECK_EQ(iop.am->illegal, 1);
    CHECK_EQ(iop.am->init, 0);
    call(asd, abuf, 1, 0, 0);                   /* amInitModules */
    CHECK_EQ(iop.am->init, 1);
    CHECK_EQ(iop.am->calls, 2);
    CHECK_EQ(iop.am->per_fno[1], 1);
    /* amHsynSetup defaults: 0x5010 + i * 0x1cff8 (values from the module's code) */
    CHECK_EQ(iop.am->spu_adrs[0], 0x5010u);
    CHECK_EQ(iop.am->spu_adrs[1], 0x22008u);
    CHECK_EQ(iop.am->spu_adrs[7], 0xcffd8u);
    CHECK_EQ(iop.am->spu_adrs[15], 0x1b7f98u);
    CHECK_EQ(iop.am->spu_adrs[16], 0x1cff80u);
    for (int i = 0; i < 16; ++i) CHECK_EQ(iop.am->hd_adrs[i], 0);
    /* function 3, amHsynSetSpuMap: 16 words + 0x5010, entry 16 kept, no reply */
    for (uint32_t i = 0; i < 16; ++i) st(XDATA + 4 * i, i * 0x11000u + 0x30u);
    st(XDATA + 4 * 15, 0xfffffff0u);            /* wraps like the module's addiu */
    st(XDATA + 0x40, 0x77777777u);              /* a 17th word is not read */
    call(asd, abuf, 3, 0x44, 0);
    CHECK_EQ(iop.am->spu_maps, 1);
    CHECK_EQ(iop.am->per_fno[3], 1);
    for (uint32_t i = 0; i < 15; ++i) CHECK_EQ(iop.am->spu_adrs[i], i * 0x11000u + 0x5040u);
    CHECK_EQ(iop.am->spu_adrs[15], 0x5000u);
    CHECK_EQ(iop.am->spu_adrs[16], 0x1cff80u);
    /* function 0x22, amHsynSetEffectAttr: {cores, mode, depth L/R, delay, feedback} */
    CHECK_EQ(iop.am->effect[0].set, 0);
    am_effect(asd, abuf, 2, 0x5, 0x1234, 0x2345, 0x7f, 0x40);  /* core 1 only */
    CHECK_EQ(iop.am->effect[0].set, 0);
    CHECK_EQ(iop.am->effect[0].cleared, 0);
    CHECK_EQ(iop.am->effect[1].set, 1);
    CHECK_EQ(iop.am->effect[1].cleared, 1);
    CHECK_EQ(iop.am->effect[1].mode, 0x105);
    CHECK_EQ(iop.am->effect[1].clear_mode, 0x5);
    CHECK_EQ(iop.am->effect[1].depth_l, 0x1234);
    CHECK_EQ(iop.am->effect[1].depth_r, 0x2345);
    CHECK_EQ(iop.am->effect[1].delay, 0x7f);
    CHECK_EQ(iop.am->effect[1].feedback, 0x40);
    CHECK_EQ(iop.am->sd_param_800[0], 0xff0);
    CHECK_EQ(iop.am->sd_param_800[1], 0xfcc);
    CHECK_EQ(ld_iop(abuf), 1);                  /* buf->core = last core handled */
    CHECK_EQ(ld_iop(abuf + 4), 0x105);          /* mode | 0x100 written back */
    am_effect(asd, abuf, 1, 0x3, 0x11, 0x22, 0x33, 0x44);      /* core 0 only */
    CHECK_EQ(iop.am->effect[0].set, 1);
    CHECK_EQ(iop.am->effect[0].mode, 0x103);
    CHECK_EQ(iop.am->effect[0].depth_l, 0x11);
    CHECK_EQ(iop.am->effect[0].depth_r, 0x22);
    CHECK_EQ(iop.am->effect[0].delay, 0x33);
    CHECK_EQ(iop.am->effect[0].feedback, 0x44);
    CHECK_EQ(iop.am->effect[1].mode, 0x105);    /* core 1 unchanged */
    CHECK_EQ(ld_iop(abuf), 0);
    am_effect(asd, abuf, 0, 0x9, 1, 2, 3, 4);  /* no core: only the mode write-back */
    CHECK_EQ(iop.am->effect[0].mode, 0x103);
    CHECK_EQ(iop.am->effect[1].mode, 0x105);
    CHECK_EQ(ld_iop(abuf), 0);                  /* mask left as sent */
    CHECK_EQ(ld_iop(abuf + 4), 0x109);
    am_effect(asd, abuf, 0xfffffffeu, 0x6, 5, 6, 7, 8);  /* bit 1 only: arithmetic shift */
    CHECK_EQ(iop.am->effect[0].mode, 0x103);
    CHECK_EQ(iop.am->effect[1].mode, 0x106);
    CHECK_EQ(ld_iop(abuf), 1);
    am_effect(asd, abuf, 3, 0x0, 9, 10, 11, 12);   /* both cores */
    CHECK_EQ(iop.am->effect[0].delay, 11);
    CHECK_EQ(iop.am->effect[1].delay, 11);
    CHECK_EQ(ld_iop(abuf), 1);
    CHECK_EQ(iop.am->effect_calls, 5);
    CHECK_EQ(iop.am->per_fno[0x22], 5);
    iop_reset();
    CHECK(iop.am == NULL);
    sys(4, 0, 0, 0, 0);
}

/* J2: AMSOUND banks, functions 0x17-0x1b (DEC-032). bd_case 0: HD/BD
 * allocation, a 3-block BD sent through the two buffers across 240 Hz ticks,
 * the bank handed to MODHSYN, assignment; 1: buffer number 2; 2: bank 16 at
 * 0x17; 3: BD one byte past the end of SPU2 memory; 4: bank 16 at 0x1b;
 * 5: function 0x1e (not written; 0x1c is, DEC-100); 6: negative BD size (signed compare in the module) */
static int bd_case;
static void fill_iop(uint32_t a, uint32_t n, uint8_t seed) {
    uint8_t* b = ps2_iop_mem(&iop, a, n);
    for (uint32_t i = 0; i < n; ++i) b[i] = (uint8_t)(seed + i * 7u);
}
static int spu_is(uint32_t spu, uint32_t n, uint8_t seed) {
    for (uint32_t i = 0; i < n; ++i)
        if (iop.am->spu_ram[spu + i] != (uint8_t)(seed + i * 7u)) return 0;
    return 1;
}
static int32_t am_req(uint32_t sd, uint32_t buf, uint32_t fno, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w5) {
    st(XDATA, w0); st(XDATA + 4, w1); st(XDATA + 8, w2); st(XDATA + 12, 0); st(XDATA + 16, 0); st(XDATA + 20, w5);
    st(RECV, 0x5a5a5a5au);
    call(sd, buf, fno, 0x18, 16);
    return (int32_t)ld(RECV);
}
static void am_next_tick(void) { /* advances the guest clock to the next amSoundATick */
    if (iop.am->next_tick > c.clock) block((uint32_t)(iop.am->next_tick - c.clock));
}
static void f_main_j2(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\AMSOUND.IRX;1");
    call(sd, buf, 0, 512, 8);
    uint32_t abuf, asd = bind(PS2_AM_SID, &abuf);
    Ps2IopAm* a = iop.am;
    CHECK_EQ(a->voice_trans, -1);
    CHECK_EQ(a->bd_buf[0], 0);
    call(asd, abuf, 1, 0, 0);                   /* amInitModules: two 0x8000 buffers on the IOP heap */
    uint32_t b0 = a->bd_buf[0], b1 = a->bd_buf[1];
    CHECK(b0 != 0 && b1 != 0);
    CHECK(b0 + PS2_AM_BD_BLOCK <= b1 || b1 + PS2_AM_BD_BLOCK <= b0);
    CHECK_EQ(a->tick_period, (uint64_t)PS2_EE_HZ * 4167u / 1000000u);
    CHECK(a->next_tick > c.clock);
    if (bd_case == 5) call(asd, abuf, 0x1e, 0, 0);
    if (bd_case == 1) { st(XDATA, 2); st(XDATA + 4, 0x100); call(asd, abuf, 0x1a, 8, 16); }
    if (bd_case == 2) am_req(asd, abuf, 0x17, 16, 0x100, 0, 0);
    if (bd_case == 3) {                         /* bank 0 at 0x1faef0 + 0x5010 = 0x1fff00: 0x101 bytes pass 2 MiB by one */
        for (uint32_t i = 0; i < 16; ++i) st(XDATA + 4 * i, 0x1faef0u);
        call(asd, abuf, 3, 0x40, 0);
        am_req(asd, abuf, 0x18, 0, 0, 0x101, 0);
    }
    if (bd_case == 6) am_req(asd, abuf, 0x18, 0, 0, 0x80000000u, 0); /* min() keeps the size: a 2 GiB copy */
    if (bd_case == 4) { st(XDATA, 1); st(XDATA + 4, 16); call(asd, abuf, 0x1b, 8, 0); }
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), -1);  /* no transfer */
    /* 0x17: HD of bank 1 allocated, reply {hd, buffer 0, buffer 1} */
    am_req(asd, abuf, 0x17, 1, 0x100, 0, 0);
    uint32_t hd = ld(RECV);
    CHECK(hd != 0);
    CHECK_EQ(ld(RECV + 4), b0);
    CHECK_EQ(ld(RECV + 8), b1);
    CHECK_EQ(a->hd_adrs[1], hd);
    CHECK_EQ(a->sound_offs, 1);
    int nheap = iop.nheap;
    am_req(asd, abuf, 0x17, 1, 0x200, 0, 0);    /* again: a new HD, the old one freed */
    CHECK_EQ(iop.nheap, nheap);
    uint32_t hd2 = ld(RECV);
    CHECK(hd2 != 0 && hd2 != hd);
    CHECK_EQ(a->hd_adrs[1], hd2);
    CHECK_EQ(ps2_iop_heap_free(&iop, hd), 0);   /* no longer a block */
    CHECK_EQ(a->sound_offs, 2);
    /* 0x18: BD of 0x14000 bytes (3 blocks), buffer 0 sent at once */
    fill_iop(b0, PS2_AM_BD_BLOCK, 0x10);
    CHECK_EQ(am_req(asd, abuf, 0x18, 1, 0, 0x14000, 0x1234), 1);
    uint32_t spu = 0x22008u;                    /* amHsynSetup default for bank 1 */
    CHECK_EQ(a->voice_trans, 1);
    CHECK_EQ(a->hd_trans, 0x1234);
    CHECK_EQ(a->transfers, 1);
    CHECK(spu_is(spu, PS2_AM_BD_BLOCK, 0x10));
    CHECK_EQ(a->spu_ram[spu - 1], 0);
    CHECK_EQ(am_req(asd, abuf, 0x18, 2, 0, 0x100, 0), 0);  /* busy: refused */
    CHECK_EQ(a->voice_trans, 1);
    CHECK_EQ(am_req(asd, abuf, 0x17, 2, 0x100, 0, 0), -1); /* busy */
    CHECK_EQ(a->hd_adrs[2], 0);
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), 0);      /* buffer 0 in transfer */
    /* tick 1: buffer 0 done and freed; buffer 1 not filled yet, nothing starts */
    uint64_t t0 = a->ticks;
    am_next_tick();
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), 0);
    CHECK_EQ(a->ticks, t0 + 1);
    CHECK_EQ(a->filled[0], 0);
    CHECK_EQ(a->transfers, 1);
    am_next_tick();                             /* waiting ticks change nothing */
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), 0);
    CHECK_EQ(a->ticks, t0 + 2);
    CHECK_EQ(a->transfers, 1);
    /* the EE fills buffer 1 (0x1a); the next tick sends it */
    fill_iop(b1, PS2_AM_BD_BLOCK, 0x55);
    st(XDATA, 1); st(XDATA + 4, PS2_AM_BD_BLOCK); st(RECV, 0x5a5a5a5au);
    call(asd, abuf, 0x1a, 8, 16);
    CHECK_EQ(ld(RECV), 0);
    CHECK_EQ(a->filled[1], PS2_AM_BD_BLOCK);
    CHECK_EQ(a->transfers, 1);                  /* not before the tick */
    am_next_tick();
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), 1);
    CHECK_EQ(a->transfers, 2);
    CHECK_EQ(a->done, PS2_AM_BD_BLOCK);
    CHECK(spu_is(spu + PS2_AM_BD_BLOCK, PS2_AM_BD_BLOCK, 0x55));
    /* last block: 0x4000 bytes from buffer 0 */
    fill_iop(b0, PS2_AM_BD_BLOCK, 0x99);
    st(XDATA, 0); st(XDATA + 4, 0x4000); call(asd, abuf, 0x1a, 8, 16);
    am_next_tick();
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), 0);
    CHECK_EQ(a->transfers, 3);
    CHECK_EQ(a->spu_bytes, 0x14000);
    CHECK(spu_is(spu + 0x10000, 0x4000, 0x99));
    CHECK_EQ(a->spu_ram[spu + 0x14000], 0);     /* nothing past the BD */
    CHECK(spu_is(spu, PS2_AM_BD_BLOCK, 0x10));  /* earlier blocks intact */
    CHECK_EQ(a->loads, 0);
    /* next tick: the bank goes to MODHSYN with the HD of 0x17 */
    am_next_tick();
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), -1);
    CHECK_EQ(a->loads, 1);
    CHECK_EQ(a->bank[1].loaded, 1);
    CHECK_EQ(a->bank[1].spu, spu);
    CHECK_EQ(a->bank[1].hd, hd2);
    CHECK_EQ(a->bank[0].loaded, 0);
    /* idle ticks are counted, not run one by one */
    t0 = a->ticks;
    block((uint32_t)(a->tick_period * 10));
    am_req(asd, abuf, 0x19, 0, 0, 0, 0);
    CHECK(a->ticks >= t0 + 10 && a->ticks <= t0 + 11);
    CHECK(a->next_tick > c.clock);
    /* 0x1b: bank 3 gets the BD and HD of bank 1; no reply */
    st(XDATA, 1); st(XDATA + 4, 3); call(asd, abuf, 0x1b, 8, 0);
    CHECK_EQ(a->bank[3].loaded, 1);
    CHECK_EQ(a->bank[3].spu, spu);
    CHECK_EQ(a->bank[3].hd, hd2);
    CHECK_EQ(a->loads, 2);
    CHECK_EQ(a->sound_offs, 3);
    /* 0x1b from the bank in transfer takes the HD given to 0x18 */
    fill_iop(b0, 0x100, 0x22);
    CHECK_EQ(am_req(asd, abuf, 0x18, 2, 0, 0x100, 0x5678), 1);
    CHECK(spu_is(0x3f000u, 0x100, 0x22));       /* bank 2: 0x5010 + 2 * 0x1cff8 */
    st(XDATA, 2); st(XDATA + 4, 4); call(asd, abuf, 0x1b, 8, 0);
    CHECK_EQ(a->bank[4].hd, 0x5678);
    CHECK_EQ(a->bank[4].spu, 0x3f000u);
    am_next_tick();                             /* single block: done at the next tick */
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), -1);
    CHECK_EQ(a->bank[2].loaded, 1);
    CHECK_EQ(a->bank[2].hd, 0);                 /* no 0x17 for bank 2: hd_adrs[2] */
    /* a BD of exactly two blocks: loaded right after the second one */
    fill_iop(b0, PS2_AM_BD_BLOCK, 0x31);
    CHECK_EQ(am_req(asd, abuf, 0x18, 5, 0, 0x10000, 0), 1);
    fill_iop(b1, PS2_AM_BD_BLOCK, 0x32);
    st(XDATA, 1); st(XDATA + 4, PS2_AM_BD_BLOCK); call(asd, abuf, 0x1a, 8, 16);
    am_next_tick();
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), 1);
    CHECK_EQ(a->bank[5].loaded, 0);
    uint64_t tr = a->transfers;
    am_next_tick();
    CHECK_EQ(am_req(asd, abuf, 0x19, 0, 0, 0, 0), -1);
    CHECK_EQ(a->bank[5].loaded, 1);
    CHECK_EQ(a->transfers, tr);                 /* no empty third block */
    CHECK(spu_is(0x5010u + 5 * 0x1cff8u + PS2_AM_BD_BLOCK, PS2_AM_BD_BLOCK, 0x32));
    /* a BD that ends exactly at the end of SPU2 memory is accepted */
    for (uint32_t i = 0; i < 16; ++i) st(XDATA + 4 * i, 0x1faef0u);
    call(asd, abuf, 3, 0x40, 0);
    fill_iop(b0, 0x100, 0x44);
    CHECK_EQ(am_req(asd, abuf, 0x18, 6, 0, 0x100, 0), 1);
    CHECK(spu_is(0x1fff00u, 0x100, 0x44));
    CHECK_EQ(a->per_fno[0x17], 3);
    CHECK_EQ(a->per_fno[0x18], 5);
    CHECK_EQ(a->per_fno[0x1a], 3);
    CHECK_EQ(a->per_fno[0x1b], 2);
    iop_reset();
    CHECK(iop.am == NULL);
    sys(4, 0, 0, 0, 0);
}

/* J3: AMSOUND sound-effect sequences, functions 4 and 5 (DEC-033). sq_case 0:
 * block allocated, ports reset, data attached and the previous one freed,
 * refused while a BD is in transfer; 1: group 7 at 4; 2: group 7 at 5;
 * 3: function 0x1e (not written); 4: a reply asked of 0x1d (NULL in the
 * module); 5: same for 0x21; 6: 0x14 with a sequence id other than 0 / -1;
 * 7: a reply asked of 0x14; 8: a reply asked of 0x1f; 9: group 7 at 8; 10, 11: a
 * reply asked of 8 (one sequence; a group with its notes cut); 12: a reply asked of 0x0f; 13, 14: groups 7 and -1 at 0x0a; 15, 16: groups 7 and -2 at 9; 17, 18: a reply asked of 9 (one group, all);
 * 19, 20: MIDI ids 1 and -1 at 0x11; 0x0f, 0x1d, 0x21, 0x14, 0x11 and 0x1f in case 0 */
static int sq_case;
static void f_main_j3(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\AMSOUND.IRX;1");
    call(sd, buf, 0, 512, 8);
    uint32_t abuf, asd = bind(PS2_AM_SID, &abuf);
    Ps2IopAm* a = iop.am;
    call(asd, abuf, 1, 0, 0);
    if (sq_case == 1) am_req(asd, abuf, 4, 7, 0x100, 0, 0);
    if (sq_case == 2) { st(XDATA, 7); st(XDATA + 12, 0x1000); call(asd, abuf, 5, 0x10, 0); }
    if (sq_case == 3) call(asd, abuf, 0x1e, 0, 0);
    if (sq_case == 4) call(asd, abuf, 0x1d, 2, 4);
    if (sq_case == 5) call(asd, abuf, 0x21, 4, 4);
    if (sq_case == 6) { st(XDATA, 1); call(asd, abuf, 0x14, 8, 0); }
    if (sq_case == 7) { st(XDATA, 0); call(asd, abuf, 0x14, 8, 4); }
    if (sq_case == 8) { st(XDATA, 0); call(asd, abuf, 0x1f, 12, 4); }
    if (sq_case == 9) { st(XDATA, 7); st(XDATA + 4, 0xffffffffu); call(asd, abuf, 8, 12, 0); }
    if (sq_case == 10) { st(XDATA, 0); st(XDATA + 4, 0); call(asd, abuf, 8, 12, 4); }
    if (sq_case == 11) { st(XDATA, 0); st(XDATA + 4, 0xffffffffu); st(XDATA + 8, 1); call(asd, abuf, 8, 12, 4); }
    if (sq_case == 12) { st(XDATA, 0); st(XDATA + 0x10, 1); call(asd, abuf, 0x0f, 28, 4); }
    if (sq_case == 13) am_req(asd, abuf, 0x0a, 7, 0, 0, 0);
    if (sq_case == 14) am_req(asd, abuf, 0x0a, 0xffffffffu, 0, 0, 0);
    if (sq_case == 15) { st(XDATA, 7); call(asd, abuf, 9, 12, 0); }
    if (sq_case == 16) { st(XDATA, 0xfffffffeu); call(asd, abuf, 9, 12, 0); }
    if (sq_case == 17) { st(XDATA, 0); call(asd, abuf, 9, 12, 4); }
    if (sq_case == 18) { st(XDATA, 0xffffffffu); call(asd, abuf, 9, 12, 4); }
    if (sq_case == 19) am_req(asd, abuf, 0x11, 1, 0x100, 0, 0);
    if (sq_case == 20) am_req(asd, abuf, 0x11, 0xffffffffu, 0x100, 0, 0);
    /* 0x0a amSesqGetVolume {grp}: the group's volume byte, 0 before function 5 */
    for (uint32_t g = 0; g < PS2_AM_SESQ_GROUPS; ++g) CHECK_EQ(am_req(asd, abuf, 0x0a, g, 0, 0, 0), 0);
    /* 4: a block of the requested size on the IOP heap, ports of the group to 0xff */
    int nheap = iop.nheap;
    uint32_t m = (uint32_t)am_req(asd, abuf, 4, 2, 0x100, 0, 0);
    CHECK(m != 0);
    CHECK_EQ(iop.nheap, nheap + 1);
    CHECK_EQ(a->sesq[2].ready, m);
    CHECK_EQ(a->sesq[2].loaded, 0);
    for (int i = 0; i < PS2_AM_SESQ_PORTS; ++i) CHECK_EQ(a->sesq[2].port[i], 0xff);
    CHECK_EQ(a->sesq[1].port[0], 0xff);        /* other groups untouched (sceSESq_Init: 0xff) */
    CHECK_EQ(a->sesq[1].def_port, 0xff);
    CHECK_EQ(a->sesq[2].def_port, 2);
    CHECK_EQ(a->sesq_stop_alls, 1);
    /* again before 5: a second block, the first one is not freed (as the module) */
    uint32_t m2 = (uint32_t)am_req(asd, abuf, 4, 2, 0x80, 0, 0);
    CHECK(m2 != 0 && m2 != m);
    CHECK_EQ(iop.nheap, nheap + 2);
    CHECK_EQ(a->sesq_readies, 2);
    /* 5: data attached, MODSESQ load recorded, default volume / panpot / time scale */
    st(XDATA, 2); st(XDATA + 4, 0x100); st(XDATA + 8, 0x00300000u); st(XDATA + 12, m);
    call(asd, abuf, 5, 0x10, 0);
    CHECK_EQ(a->sesq[2].data, m);
    CHECK_EQ(a->sesq[2].loaded, 1);
    CHECK_EQ(a->sesq[2].volume, 0x7f);
    CHECK_EQ(a->sesq[2].panpot, 0x40);
    CHECK_EQ(a->sesq[2].timescale, 1000);
    CHECK_EQ(a->sesq_loads, 1);
    CHECK_EQ(am_req(asd, abuf, 0x0a, 2, 0, 0, 0), 0x7f);
    CHECK_EQ(am_req(asd, abuf, 0x0a, 1, 0, 0, 0), 0);
    CHECK_EQ(am_req(asd, abuf, 0x0a, 3, 0, 0, 0), 0);
    a->sesq[6].volume = 0xc3;                  /* a full byte, read unsigned */
    CHECK_EQ(am_req(asd, abuf, 0x0a, 6, 0, 0, 0), 0xc3);
    a->sesq[0].volume = 0x11;
    CHECK_EQ(am_req(asd, abuf, 0x0a, 0, 0, 0, 0), 0x11);
    a->sesq[6].volume = a->sesq[0].volume = 0;
    CHECK_EQ(a->sesq_get_volume_calls, 12);
    CHECK_EQ(a->per_fno[0x0a], 12);
    /* 9 amSesqSetVolume {grp, -, u16 vol}: the low byte to the group, -1 all 7; no reply */
    st(XDATA, 3); st(XDATA + 4, 0x55); st(XDATA + 8, 0xdead1234u); call(asd, abuf, 9, 12, 0);
    CHECK_EQ(a->sesq[3].volume, 0x34);
    CHECK_EQ(am_req(asd, abuf, 0x0a, 3, 0, 0, 0), 0x34);
    CHECK_EQ(a->sesq[2].volume, 0x7f);
    CHECK_EQ(a->sesq[4].volume, 0);
    st(XDATA, 0xffffffffu); st(XDATA + 8, 0x0190); call(asd, abuf, 9, 12, 0);
    for (int g = 0; g < PS2_AM_SESQ_GROUPS; ++g) CHECK_EQ(a->sesq[g].volume, 0x90);
    st(XDATA, 6); st(XDATA + 8, 0x7f); call(asd, abuf, 9, 12, 0);
    CHECK_EQ(a->sesq[6].volume, 0x7f);
    CHECK_EQ(a->sesq[5].volume, 0x90);
    st(XDATA, 0); st(XDATA + 8, 0x7f); call(asd, abuf, 9, 12, 0);
    CHECK_EQ(a->sesq[0].volume, 0x7f);
    st(XDATA, 0xffffffffu); st(XDATA + 8, 0x7f); call(asd, abuf, 9, 12, 0);  /* back to the default */
    CHECK_EQ(a->sesq_set_volume_calls, 5);
    CHECK_EQ(a->per_fno[9], 5);
    CHECK_EQ(iop.nheap, nheap + 2);            /* nothing to free the first time */
    st(XDATA, 2); st(XDATA + 12, m2);           /* new data: the previous block is freed */
    call(asd, abuf, 5, 0x10, 0);
    CHECK_EQ(a->sesq[2].data, m2);
    CHECK_EQ(iop.nheap, nheap + 1);
    CHECK_EQ(ps2_iop_heap_free(&iop, m), 0);
    CHECK_EQ(a->sesq_loads, 2);
    CHECK_EQ(a->sesq[0].loaded, 0);
    /* 4 while a BD is in transfer: {-1}, nothing allocated or reset */
    CHECK_EQ(am_req(asd, abuf, 0x18, 0, 0, 0x100, 0), 1);
    a->sesq[3].port[5] = 0x12;
    CHECK_EQ(am_req(asd, abuf, 4, 3, 0x100, 0, 0), -1);
    CHECK_EQ(iop.nheap, nheap + 1);
    CHECK_EQ(a->sesq[3].port[5], 0x12);
    CHECK_EQ(a->sesq[3].ready, 0);
    CHECK_EQ(a->sesq_readies, 2);
    CHECK_EQ(a->sesq_stop_alls, 2);
    CHECK_EQ(a->per_fno[4], 3);
    CHECK_EQ(a->per_fno[5], 2);
    /* 0x1d: one 16-bit value for both sides of both cores, no reply */
    CHECK_EQ(a->master_vol[0][0], 0);
    st(XDATA, 0xabcd3fffu);                     /* only the low half is read */
    call(asd, abuf, 0x1d, 2, 0);
    for (int core = 0; core < 2; ++core) { CHECK_EQ(a->master_vol[core][0], 0x3fff); CHECK_EQ(a->master_vol[core][1], 0x3fff); }
    st(XDATA, 0x1010u);
    call(asd, abuf, 0x1d, 2, 0);
    CHECK_EQ(a->master_vol[0][1], 0x1010);
    CHECK_EQ(a->master_vol[1][0], 0x1010);
    CHECK_EQ(a->master_vol_calls, 2);
    /* 0x21 amHsynSoundOff: -1 all 16 ports, 0-14 SE note-off, 15 all note-off,
     * refused by MODHSYN when 2 * port + 1 (32 bits) >= 0x20: 16, -2; 0x80000000
     * is port 0 there, 0x8000000f port 15 (signed < 15: SE note-off); no reply */
    st(XDATA, 0xffffffffu); call(asd, abuf, 0x21, 4, 0);
    for (int i = 0; i < PS2_AM_HSYN_PORTS - 1; ++i) CHECK_EQ(a->se_note_offs[i], 1);
    CHECK_EQ(a->all_note_offs, 1);
    st(XDATA, 0); call(asd, abuf, 0x21, 4, 0);
    st(XDATA, 14); call(asd, abuf, 0x21, 4, 0);
    st(XDATA, 15); call(asd, abuf, 0x21, 4, 0);
    st(XDATA, 16); call(asd, abuf, 0x21, 4, 0);
    st(XDATA, 0xfffffffeu); call(asd, abuf, 0x21, 4, 0);
    st(XDATA, 0x80000000u); call(asd, abuf, 0x21, 4, 0);
    st(XDATA, 0x8000000fu); call(asd, abuf, 0x21, 4, 0);
    st(XDATA, 0x7fffffffu); call(asd, abuf, 0x21, 4, 0);  /* 2p+1 = 0xffffffff: refused */
    CHECK_EQ(a->se_note_offs[0], 3);
    CHECK_EQ(a->se_note_offs[1], 1);
    CHECK_EQ(a->se_note_offs[13], 1);
    CHECK_EQ(a->se_note_offs[14], 2);
    CHECK_EQ(a->se_note_offs[15], 1);
    CHECK_EQ(a->all_note_offs, 2);
    CHECK_EQ(a->sound_off_ignored, 3);
    CHECK_EQ(a->sound_off_calls, 9);
    CHECK_EQ(a->per_fno[0x21], 9);
    /* 0x14 amMidiStopSq {id, off}: -1 stops sequence 0 and cuts port 15
     * (buf[0] rewritten to 15); 0 stops it and cuts port 0 only if off != 0;
     * MODMIDI play switch only while sequence 0 plays (flag of amMidiPlaySq) */
    a->midi_playing = 1;
    st(XDATA, 0xffffffffu); st(XDATA + 4, 0); call(asd, abuf, 0x14, 8, 0);
    CHECK_EQ(a->midi_playing, 0);
    CHECK_EQ(a->midi_play_switch_offs, 1);
    CHECK_EQ(a->all_note_offs, 3);
    CHECK_EQ(a->se_note_offs[0], 3);
    CHECK_EQ(ld_iop(abuf), 15);                 /* written in the IOP server buffer */
    st(XDATA, 0); st(XDATA + 4, 0); call(asd, abuf, 0x14, 8, 0);
    CHECK_EQ(a->midi_play_switch_offs, 1);      /* not playing: no switch */
    CHECK_EQ(a->se_note_offs[0], 3);            /* off == 0: no cut */
    CHECK_EQ(a->sound_off_calls, 10);
    a->midi_playing = 1;
    st(XDATA, 0); st(XDATA + 4, 0x100); call(asd, abuf, 0x14, 8, 0);
    CHECK_EQ(a->midi_play_switch_offs, 2);
    CHECK_EQ(a->se_note_offs[0], 4);
    CHECK_EQ(a->all_note_offs, 3);
    CHECK_EQ(a->sound_off_calls, 11);
    CHECK_EQ(a->midi_stop_calls, 3);
    CHECK_EQ(a->per_fno[0x14], 3);
    /* 0x11 amMidiReadySq {id, size}: stops sequence 0 (MODMIDI play switch if it
     * plays), allocates size bytes and replies the address in _am_midi_ret; the
     * previous block is kept (0x12 frees it); while a BD is in transfer, -1
     * and nothing else (no stop, so no id check either) */
    int32_t vt = a->voice_trans;
    a->voice_trans = -1;
    wr_iop(a->sesq_reply, 0x5eb05eb0u);
    a->midi_playing = 1;
    int32_t mb1 = am_req(asd, abuf, 0x11, 0, 0x100, 0, 0);
    CHECK(mb1 != 0 && mb1 != -1);
    CHECK_EQ(a->midi_ready, (uint32_t)mb1);
    CHECK_EQ(a->midi_playing, 0); CHECK_EQ(a->midi_play_switch_offs, 3);
    CHECK_EQ(ld_iop(a->midi_reply), (uint32_t)mb1);
    CHECK(a->midi_reply != a->sesq_reply && a->midi_reply != a->reply);
    CHECK_EQ(ld_iop(a->sesq_reply), 0x5eb05eb0u);
    int32_t mb2 = am_req(asd, abuf, 0x11, 0, 0x100, 0, 0);
    CHECK(mb2 != 0 && mb2 != -1 && mb2 != mb1);
    CHECK_EQ(a->midi_play_switch_offs, 3);        /* not playing: no switch */
    CHECK_EQ(a->midi_ready, (uint32_t)mb2);
    a->voice_trans = 3;
    a->midi_playing = 1;
    CHECK_EQ(am_req(asd, abuf, 0x11, 1, 0x100, 0, 0), -1);
    CHECK_EQ(a->midi_playing, 1); CHECK_EQ(a->midi_ready, (uint32_t)mb2);
    CHECK_EQ(ld_iop(a->midi_reply), 0xffffffffu); CHECK_EQ(ld_iop(a->sesq_reply), 0x5eb05eb0u);
    a->voice_trans = vt;
    a->midi_playing = 0;
    CHECK_EQ(a->midi_readies, 2); CHECK_EQ(a->midi_ready_refused, 1);
    CHECK_EQ(a->per_fno[0x11], 3);
    /* 0x1f amHsynSetVolume {port, -, u16 vol at +8}: -1 every port 0-15, else
     * one port through MODHSYN's lookup; no reply */
    CHECK_EQ(a->port_vol_set, 0);
    st(XDATA, 0xffffffffu); st(XDATA + 4, 0x55555555u); st(XDATA + 8, 0xdead7f00u); call(asd, abuf, 0x1f, 12, 0);
    CHECK_EQ(a->port_vol_set, 0xffff);
    for (int i = 0; i < PS2_AM_HSYN_PORTS; ++i) CHECK_EQ(a->port_vol[i], 0x7f00);  /* the low half only */
    CHECK_EQ(a->set_volume_ignored, 0);
    st(XDATA, 3); st(XDATA + 8, 0x1234); call(asd, abuf, 0x1f, 12, 0);
    CHECK_EQ(a->port_vol[3], 0x1234);
    CHECK_EQ(a->port_vol[2], 0x7f00);
    CHECK_EQ(a->port_vol[4], 0x7f00);
    st(XDATA, 15); st(XDATA + 8, 0x15); call(asd, abuf, 0x1f, 12, 0);
    CHECK_EQ(a->port_vol[15], 0x15);
    st(XDATA, 0x80000002u); st(XDATA + 8, 0x22); call(asd, abuf, 0x1f, 12, 0);   /* port 2 for MODHSYN */
    CHECK_EQ(a->port_vol[2], 0x22);
    st(XDATA, 16); st(XDATA + 8, 0x99); call(asd, abuf, 0x1f, 12, 0);
    st(XDATA, 0xfffffffeu); call(asd, abuf, 0x1f, 12, 0);
    CHECK_EQ(a->set_volume_ignored, 2);
    for (int i = 0; i < PS2_AM_HSYN_PORTS; ++i) CHECK(a->port_vol[i] != 0x99);
    CHECK_EQ(a->set_volume_calls, 6);
    CHECK_EQ(a->per_fno[0x1f], 6);
    /* 0x0f amSeinNoteOn {port, id, b8, b12, vel, ext, mod}: message 0xa0 |
     * b8 << 8 | b12 << 16 | vel << 24 (7 bits each) and 3 extra bytes, recorded
     * per SEIn port; vel 0: extra 0; mod < 0: extra = ext; port >= 6 refused */
    {
        uint64_t recs0 = a->hsyn.recs;   /* records handed to the native MODHSYN (DEC-065) */
        static const uint32_t w[7] = {2, 0x12345678u, 0x1ff, 0x2c5, 0x80 | 0x64, 0xaa0003u, 0x3f80u | 0x55};
        for (int i = 0; i < 7; ++i) st(XDATA + 4u * (uint32_t)i, w[i]);
        call(asd, abuf, 0x0f, 28, 0);
        static const uint8_t want[7] = {0xa0, 0x7f, 0x45, 0x64, 0x03, 0x55 | 0x00, 0xaa | 0x7f};
        CHECK_EQ(a->sein_msgs[2], 1);
        CHECK_EQ(a->sein_last_id[2], 0x12345678u);
        for (int i = 0; i < 7; ++i) CHECK_EQ(a->sein_last[2][i], want[i]);
        st(XDATA + 0x18, 0xffffffffu);                           /* mod < 0: extra = ext alone */
        st(XDATA + 0x14, 0x11223344u);
        call(asd, abuf, 0x0f, 28, 0);
        CHECK_EQ(a->sein_last[2][4], 0x44); CHECK_EQ(a->sein_last[2][5], 0x33); CHECK_EQ(a->sein_last[2][6], 0x22);
        st(XDATA + 0x10, 0x100);                                 /* vel 0x100: byte 0 but not zero: extra kept */
        call(asd, abuf, 0x0f, 28, 0);
        CHECK_EQ(a->sein_last[2][3], 0); CHECK_EQ(a->sein_last[2][4], 0x44);
        st(XDATA + 0x10, 0);                                     /* vel 0: extra 0 */
        st(XDATA + 0x18, 5);
        call(asd, abuf, 0x0f, 28, 0);
        CHECK_EQ(a->sein_last[2][4], 0); CHECK_EQ(a->sein_last[2][5], 0); CHECK_EQ(a->sein_last[2][6], 0);
        CHECK_EQ(a->sein_last[2][0], 0xa0); CHECK_EQ(a->sein_last[2][1], 0x7f);
        CHECK_EQ(a->sein_msgs[2], 4);
        st(XDATA, 5); st(XDATA + 4, 9); call(asd, abuf, 0x0f, 28, 0);
        CHECK_EQ(a->sein_msgs[5], 1); CHECK_EQ(a->sein_last_id[5], 9);
        st(XDATA, 6); st(XDATA + 4, 10); call(asd, abuf, 0x0f, 28, 0);
        st(XDATA, 0xffffffffu); call(asd, abuf, 0x0f, 28, 0);
        CHECK_EQ(a->sein_ignored, 2);
        CHECK_EQ(a->sein_calls, 7);
        CHECK_EQ(a->sein_msgs[0] + a->sein_msgs[1] + a->sein_msgs[3] + a->sein_msgs[4], 0);
        CHECK_EQ(a->sein_last_id[2], 0x12345678u);
        CHECK_EQ(a->per_fno[0x0f], 7);
        CHECK_EQ(a->hsyn.recs - recs0, 5); /* the 5 accepted messages go to HSYN ports 11 and 14 */
        CHECK_EQ(a->sein_overruns, 0);
    }
    /* 8 amSesqStopSq {grp, seq, off}: -1 stops the 7 groups and cuts ports 0-8
     * (buf[0] left at 8); seq < 0 stops the group and, if off, cuts port grp then
     * each port of the group not cut yet (mask on the low 5 bits); seq >= 0
     * switches off a sequence in play (none plays yet); no reply */
    {
        uint64_t se[PS2_AM_HSYN_PORTS], alls = a->sesq_stop_alls, ign = a->sound_off_ignored, offs = a->sound_off_calls;
        for (int i = 0; i < PS2_AM_HSYN_PORTS; ++i) se[i] = a->se_note_offs[i];
        st(XDATA, 0xffffffffu); st(XDATA + 4, 0); st(XDATA + 8, 0); call(asd, abuf, 8, 12, 0);
        CHECK_EQ(a->sesq_stop_alls, alls + 7);
        for (int i = 0; i < 9; ++i) CHECK_EQ(a->se_note_offs[i], se[i] + 1);
        CHECK_EQ(a->se_note_offs[9], se[9]);
        CHECK_EQ(ld_iop(abuf), 8);
        CHECK_EQ(a->sound_off_calls, offs + 9);
        st(XDATA, 2); st(XDATA + 4, 0xffffffffu); st(XDATA + 8, 0); call(asd, abuf, 8, 12, 0);  /* off 0: no cut */
        CHECK_EQ(a->sesq_stop_alls, alls + 8);
        CHECK_EQ(a->sound_off_calls, offs + 9);
        memset(a->sesq[2].port, 0xff, sizeof a->sesq[2].port);
        a->sesq[2].port[0] = 3;
        a->sesq[2].port[1] = 2;                 /* the group's own port: already cut */
        a->sesq[2].port[2] = 3;                 /* twice: cut once */
        a->sesq[2].port[5] = 34;                /* 34 & 31 = 2: counted as cut */
        a->sesq[2].port[9] = 40;                /* 40 & 31 = 8: cut asked, MODHSYN refuses port 40 */
        a->sesq[2].port[31] = 4;
        st(XDATA, 2); st(XDATA + 4, 0x80000000u); st(XDATA + 8, 0x100); call(asd, abuf, 8, 12, 0);
        CHECK_EQ(a->sesq_stop_alls, alls + 9);
        CHECK_EQ(a->se_note_offs[2], se[2] + 2);   /* each: once by -1, once here */
        CHECK_EQ(a->se_note_offs[3], se[3] + 2);
        CHECK_EQ(a->se_note_offs[4], se[4] + 2);    /* once by -1, once as the group's last port */
        CHECK_EQ(a->se_note_offs[8], se[8] + 1);   /* by -1 only: 40 is not port 8 for MODHSYN */
        CHECK_EQ(a->sound_off_ignored, ign + 1);
        CHECK_EQ(a->sound_off_calls, offs + 9 + 4);
        CHECK_EQ(ld_iop(abuf), 4);              /* last port written */
        st(XDATA, 2); st(XDATA + 4, 0); st(XDATA + 8, 1); call(asd, abuf, 8, 12, 0);  /* one sequence: nothing plays */
        CHECK_EQ(a->sesq_seq_stops, 1);
        CHECK_EQ(a->sesq_stop_alls, alls + 9);
        CHECK_EQ(a->sound_off_calls, offs + 13);
        CHECK_EQ(a->sesq_stop_calls, 4);
        CHECK_EQ(a->per_fno[8], 4);
    }
    a->midi_playing = 1;                        /* amInitModules (amMidiSetup) clears it */
    call(asd, abuf, 1, 0, 0);
    CHECK_EQ(a->midi_playing, 0);
    iop_reset();
    CHECK(iop.am == NULL);
    sys(4, 0, 0, 0, 0);
}

/* J4: native MODSESQ behind AMSOUND function 7 (DEC-052). Synthetic sequence
 * data (layout of AMSOUND_PHASE5.md, milestone 5.37): set 0 with sequences
 * 0 (two notes 100 steps apart, ff), 1 (Bx, Cx 31, Cx 7f, Cx 1f, then an
 * unknown status) and 2 (a byte without bit 7); set 2 with sequences 0 (notes
 * and messages through the set and sequence volume and pan, Bx 6/7, Cx 10, an
 * unknown Bx) and 1 (a note, ff); a Sesg chunk at +0x200 (unused until the test
 * points Sequ at it). j4_case 0: all checks; 1: time scale 0 (division trap);
 * 2: group 7 at 7; 3: a set offset outside IOP memory; 4: slot 32 */
static int j4_case;
#define SQ_TAG(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
static void put32(uint8_t* b, uint32_t v) { for (int i = 0; i < 4; ++i) b[i] = (uint8_t)(v >> (8 * i)); }
static void sesq_data(uint32_t m, uint16_t ts0) {
    uint8_t d[0x280];
    memset(d, 0, sizeof d);
    put32(d + 0x00, SQ_TAG('S', 'C', 'E', 'I')); put32(d + 0x04, SQ_TAG('V', 'e', 'r', 's')); put32(d + 0x08, 0x10);
    put32(d + 0x10, SQ_TAG('S', 'C', 'E', 'I')); put32(d + 0x14, SQ_TAG('S', 'e', 'q', 'u'));
    put32(d + 0x28, 0x40); put32(d + 0x2c, 0xffffffffu);
    uint8_t* q = d + 0x40;                                   /* Sesq */
    put32(q, SQ_TAG('S', 'C', 'E', 'I')); put32(q + 4, SQ_TAG('S', 'e', 's', 'q'));
    put32(q + 0xc, 2); put32(q + 0x10, 0x10); q[0x14] = 0x7f; q[0x15] = 0x40; q[0x16] = 1000 & 0xff; q[0x17] = 1000 >> 8;
    put32(q + 0x20, 0x30); put32(q + 0x24, j4_case == 3 ? 0x40000000u : 0xffffffffu); /* set table: set 0 at +0x30, set 1 none */
    put32(q + 0x28, 0x120);                                  /* set 2 */
    put32(q + 0x30, 3); put32(q + 0x34, 0xc); q[0x38] = 0x7f; q[0x39] = 0x40; q[0x3a] = 1000 & 0xff; q[0x3b] = 1000 >> 8;
    put32(q + 0x40, 0x60); put32(q + 0x44, 0xa0); put32(q + 0x48, 0xe0); put32(q + 0x4c, 0xffffffffu);
    uint8_t* s0 = q + 0x60;
    put32(s0, 0x10); s0[4] = 0x7f; s0[5] = 0x40; s0[6] = (uint8_t)ts0; s0[7] = (uint8_t)(ts0 >> 8); put32(s0 + 8, 0x1234);
    static const uint8_t m0[] = {0x00, 0x90, 0x01, 0x3c, 0x64, 0x64, 0x90, 0x01, 0x3c, 0x00, 0x00, 0xff};
    memcpy(s0 + 0x10, m0, sizeof m0);
    uint8_t* s1 = q + 0xa0;
    put32(s1, 0x10); s1[4] = 0x40; s1[5] = 0x60; s1[6] = 500 & 0xff; s1[7] = 500 >> 8; put32(s1 + 8, 0x5678);
    static const uint8_t m1[] = {0x00, 0xb0, 0x01, 0x02, 0x00, 0x81, 0x02, 0x03,  /* Bx sub 0: C3, V(2), C1 */
                                 0x00, 0xc0, 0x31, 0x85, 0x06, 0x07, 0x08,        /* Cx 31: C1, V(2), C2 */
                                 0x81, 0x00, 0xc0, 0x7f,                          /* delta 128, Cx 7f: skipped */
                                 0x00, 0xc0, 0x1f, 0x00, 0x00,                    /* Cx 1f: set 0, sequence 0 */
                                 0x00, 0x80};                                     /* unknown status */
    memcpy(s1 + 0x10, m1, sizeof m1);
    uint8_t* s2 = q + 0xe0;
    put32(s2, 0x10); s2[4] = 0x7f; s2[5] = 0x40; s2[6] = 1000 & 0xff; s2[7] = 1000 >> 8;
    s2[0x10] = 0x00; s2[0x11] = 0x05;
    uint8_t* t = q + 0x120;                                  /* set 2: max sequence 1, volume 0xff, pan 0x7f */
    put32(t, 1); put32(t + 4, 0xc); t[8] = 0xff; t[9] = 0x7f; t[0xa] = 1000 & 0xff; t[0xb] = 1000 >> 8;
    put32(t + 0x10, 0x140); put32(t + 0x14, 0x1a0);
    uint8_t* ta = q + 0x140;
    put32(ta, 0x10); ta[4] = 0xff; ta[5] = 0x7f; ta[6] = 1000 & 0xff; ta[7] = 1000 >> 8;
    static const uint8_t ma[] = {0x00, 0x90, 0x01, 0x3c, 0x10,                         /* velocity 0x40, pan 0x7f (clamped) */
                                 0x00, 0x90, 0x01, 0x3c, 0x7f,                         /* velocity 0x7f (clamped from 512) */
                                 0x00, 0xb0, 0x01, 0x02, 0x06, 0x81, 0x02, 0x83, 0x04, /* Bx 6: C3, V(2), V(2) */
                                 0x00, 0xb0, 0x01, 0x02, 0x07, 0x81, 0x02, 0x50,       /* Bx 7: C3, V(2), velocity */
                                 0x00, 0xc0, 0x10, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, /* Cx 10: C7 */
                                 0x00, 0xb0, 0x81, 0x02, 0x30, 0x01};                  /* Bx 0x30: unknown (81: a status if read again) */
    memcpy(ta + 0x10, ma, sizeof ma);
    uint8_t* tb = q + 0x1a0;
    put32(tb, 0x10); tb[4] = 0x7f; tb[5] = 0x80; tb[6] = 1000 & 0xff; tb[7] = 1000 >> 8;
    static const uint8_t mb[] = {0x00, 0x90, 0x01, 0x3c, 0x40, 0x00, 0xff};
    memcpy(tb + 0x10, mb, sizeof mb);
    put32(d + 0x200, SQ_TAG('S', 'C', 'E', 'I')); put32(d + 0x204, SQ_TAG('S', 'e', 's', 'g'));
    memcpy(ps2_iop_mem(&iop, m, sizeof d), d, sizeof d);
}
static const uint8_t* sq_log(const Ps2IopAm* a, uint32_t back) { return a->sesq_log[(a->sesq_log_n - 1 - back) % 8]; }
static int sq_rec(const Ps2IopAm* a, uint32_t back, uint8_t port, const uint8_t* want, uint8_t len) {
    const uint8_t* l = sq_log(a, back);
    return l[0] == port && l[1] == len && memcmp(l + 2, want, len) == 0;
}
static void sq_ticks(Ps2IopAm* a, int n) { for (int i = 0; i < n; ++i) ps2_sesq_tick(&iop, a); }
static void f_main_j4(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\AMSOUND.IRX;1");
    call(sd, buf, 0, 512, 8);
    uint32_t abuf, asd = bind(PS2_AM_SID, &abuf);
    Ps2IopAm* a = iop.am;
    call(asd, abuf, 1, 0, 0);
    uint32_t m = (uint32_t)am_req(asd, abuf, 4, 2, 0x280, 0, 0);
    CHECK(m != 0);
    sesq_data(m, j4_case == 1 ? 0 : 1000);
    st(XDATA, 2); st(XDATA + 12, m); call(asd, abuf, 5, 0x10, 0);
    struct Ps2AmSesq* g = &a->sesq[2];
    /* Load: chunks found, defaults from the Sesq chunk */
    CHECK_EQ(g->flags, 1);
    CHECK_EQ(g->sequ, m + 0x10); CHECK_EQ(g->sesq, m + 0x40); CHECK_EQ(g->sesg, 0);
    CHECK_EQ(g->bvol2, 0x7f); CHECK_EQ(g->bpan2, 0x40); CHECK_EQ(g->bts, 1000);
    if (j4_case == 2) am_req(asd, abuf, 7, 7, 0, 0, 0);
    if (j4_case == 3) am_req(asd, abuf, 7, 2, 1, 0, 0);
    /* set 1 has no entry, sequence 3 none, set 2 past the table (only case 3 faults: read past it) */
    CHECK_EQ(am_req(asd, abuf, 7, 2, 1, 0, 0), -1);
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 3, 0), -1);
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 4, 0), -1);         /* past max sequence 3 */
    CHECK_EQ(a->sesq_play_refused, 3);
    CHECK_EQ(a->sesq_last_slot, 2);                          /* a slot is taken before the lookup fails */
    CHECK_EQ(g->mask, 0);
    a->sesq_last_slot = 0x1f;
    /* sequence 0 of set 0: slot 0, playing, handle in the reply */
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 0, 0), 0);
    CHECK_EQ(g->mask, 1); CHECK_EQ(g->play, 1); CHECK_EQ(g->flags, 3);
    CHECK_EQ(g->sqid[0], 0); CHECK_EQ(g->count, 1);
    struct Ps2AmSesqSlot* s = &g->slot[0];
    CHECK_EQ(s->status, 3); CHECK_EQ(s->handle, 0x1234); CHECK_EQ(s->incr, 128000);
    CHECK_EQ(s->at, 0); CHECK_EQ(s->data, m + 0xb0); CHECK_EQ(s->rd, m + 0xb1);
    /* first tick: the note, 4 steps (533376 / 128000), remainder kept */
    sq_ticks(a, 1);
    static const uint8_t on[] = {0xfe, 1, 2, 2, 0, 0xf1, 0x90, 0x01, 0x3c, 0x64, 0x40, 0, 0};
    CHECK(sq_rec(a, 0, 2, on, sizeof on));
    CHECK_EQ(a->sesq_out[2].msgs, 1);
    CHECK_EQ(s->now, 4); CHECK_EQ(s->frac, 533376u - 4u * 128000u); CHECK_EQ(s->at, 100);
    CHECK_EQ(a->sesq_out[2].pos, 0);                         /* emptied by MODHSYN's tick */
    sq_ticks(a, 22);
    CHECK_EQ(a->sesq_out[2].msgs, 1);
    CHECK_EQ(s->now, 95);                                    /* 23 * 533376 / 128000 */
    sq_ticks(a, 1);                                          /* 24 * 533376 >= 100 * 128000 */
    static const uint8_t off[] = {0xfe, 1, 2, 2, 0, 0xf1, 0x90, 0x01, 0x3c, 0x00, 0x40, 0, 0};
    CHECK(sq_rec(a, 0, 2, off, sizeof off));
    CHECK_EQ(s->status, 5); CHECK_EQ(g->play, 0); CHECK_EQ(g->flags, 1);
    CHECK_EQ(a->sesq_ends, 1); CHECK_EQ(a->sesq_cuts, 0);
    CHECK_EQ(g->mask, 1); CHECK_EQ(g->count, 1);
    /* amSesqCheckSqEnd at the next AMSOUND tick: unselected, handle freed */
    am_next_tick();
    CHECK_EQ(am_req(asd, abuf, 0x0a, 2, 0, 0, 0), 0x7f);
    CHECK_EQ(g->mask, 0); CHECK_EQ(g->count, 0); CHECK_EQ(g->sqid[0], -1); CHECK_EQ(g->flags, 0);
    CHECK_EQ(s->set, 0xff);
    /* volume 0x40: velocity 0x64 * 0x40 * 0x7f / 16129 = 50; slot 1 (round robin) */
    st(XDATA, 2); st(XDATA + 8, 0x40); call(asd, abuf, 9, 12, 0);
    uint64_t t0 = a->ticks;
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 0, 0), 1);
    CHECK_EQ(a->ticks, t0);
    sq_ticks(a, 1);
    CHECK_EQ(sq_log(a, 0)[2 + 9], 50);
    CHECK_EQ(sq_log(a, 0)[2 + 3], 2);                        /* group 2 */
    CHECK_EQ(sq_log(a, 0)[2 + 4], 1);                        /* slot 1 */
    /* sequence 1 in slot 2: time scale 500 -> steps of 512000; Bx, Cx 31, then
     * after 128 steps Cx 7f (nothing), Cx 1f to slot 1, an unknown status: cut */
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 1, 0), 2);
    struct Ps2AmSesqSlot* s2 = &g->slot[2];
    CHECK_EQ(s2->incr, 512000); CHECK_EQ(s2->vol[0], 0x40); CHECK_EQ(s2->pan[0], 0x60); CHECK_EQ(s2->handle, 0x5678);
    uint32_t n0 = a->sesq_log_n;
    sq_ticks(a, 1);
    CHECK_EQ(a->sesq_log_n, n0 + 2);
    static const uint8_t bx[] = {0xfe, 1, 2, 2, 2, 0xf1, 0xb0, 0x01, 0x02, 0x00, 0x81, 0x02, 0x03, 0x00};
    static const uint8_t c31[] = {0xfe, 1, 2, 2, 2, 0xf1, 0xc0, 0x31, 0x85, 0x06, 0x07, 0x08};
    CHECK(sq_rec(a, 1, 2, bx, sizeof bx));
    CHECK(sq_rec(a, 0, 2, c31, sizeof c31));
    CHECK_EQ(s2->at, 128); CHECK_EQ(s2->now, 1);
    sq_ticks(a, 122);                                        /* 123 * 533376 / 512000 = 128.1 */
    CHECK_EQ(s2->now, 128);
    static const uint8_t c1f[] = {0xfe, 1, 2, 2, 1, 0xf1, 0xc0, 0x1f};
    static const uint8_t cut[] = {0xfe, 1, 2, 2, 2, 0xf1, 0xc0, 0x1f};
    CHECK(sq_rec(a, 1, 2, c1f, sizeof c1f));                 /* to slot 1 (set 0, sequence 0; ended, still selected) */
    CHECK(sq_rec(a, 0, 2, cut, sizeof cut));                 /* end without ff */
    CHECK_EQ(a->sesq_unknown, 1); CHECK_EQ(a->sesq_cuts, 1);
    CHECK_EQ(s2->status, 1); CHECK_EQ(g->slot[1].status, 5); CHECK_EQ(g->play, 0);
    /* a byte without bit 7 ends sequence 2 at once, with a cut */
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 2, 0), 3);
    sq_ticks(a, 1);
    CHECK_EQ(g->slot[3].status, 1); CHECK_EQ(a->sesq_cuts, 2); CHECK_EQ(a->sesq_unknown, 1);
    /* function 8: an ended slot (1) is left; a playing one (4) is switched off
     * with a cut; a free slot (9) is refused quietly */
    st(XDATA, 2); st(XDATA + 4, 1); st(XDATA + 8, 0); call(asd, abuf, 8, 12, 0);
    CHECK_EQ(a->sesq_cuts, 2); CHECK_EQ(g->slot[1].status, 5);
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 0, 0), 4);
    CHECK_EQ(g->play, 0x10); CHECK_EQ(g->flags, 3);
    st(XDATA, 2); st(XDATA + 4, 4); st(XDATA + 8, 0); call(asd, abuf, 8, 12, 0);
    CHECK_EQ(g->slot[4].status, 1); CHECK_EQ(g->play, 0); CHECK_EQ(g->flags, 1); CHECK_EQ(a->sesq_cuts, 3);
    static const uint8_t cut4[] = {0xfe, 1, 2, 2, 4, 0xf1, 0xc0, 0x1f};
    CHECK(sq_rec(a, 0, 2, cut4, sizeof cut4));
    st(XDATA, 2); st(XDATA + 4, 9); call(asd, abuf, 8, 12, 0);
    CHECK_EQ(a->sesq_cuts, 3);
    am_next_tick();
    CHECK_EQ(am_req(asd, abuf, 0x0a, 2, 0, 0, 0), 0x40);    /* none plays: all four unselected */
    CHECK_EQ(g->count, 0); CHECK_EQ(g->mask, 0);
    /* an output-port pair: set 0 goes to port 5; a BD transfer to bank 5 refuses it */
    g->pset[0] = 0; g->port[0] = 5;
    a->voice_trans = 5;
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 0, 0), -1);
    a->voice_trans = -1;
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 0, 0), 5);
    sq_ticks(a, 1);
    CHECK_EQ(sq_log(a, 0)[0], 5); CHECK_EQ(sq_log(a, 0)[2 + 2], 5);
    CHECK_EQ(a->sesq_out[5].msgs, 1);
    /* function 4 stops the group (amSesqStopAll) */
    am_req(asd, abuf, 4, 2, 0x10, 0, 0);
    CHECK_EQ(g->play, 0); CHECK_EQ(a->sesq_cuts, 4);
    g->pset[0] = 0xff;
    /* 16 handles per group: the 17th is refused */
    am_next_tick();
    am_req(asd, abuf, 0x0a, 2, 0, 0, 0);
    CHECK_EQ(g->count, 0);
    st(XDATA, 2); st(XDATA + 12, m); call(asd, abuf, 5, 0x10, 0);
    for (int i = 0; i < 16; ++i) CHECK(am_req(asd, abuf, 7, 2, 0, 0, 0) >= 0);
    CHECK_EQ(g->count, 16);
    uint64_t ref = a->sesq_play_refused;
    CHECK_EQ(am_req(asd, abuf, 7, 2, 0, 0, 0), -1);
    CHECK_EQ(a->sesq_play_refused, ref + 1);
    /* grp -1 at 8 stops every group */
    st(XDATA, 0xffffffffu); st(XDATA + 4, 0); st(XDATA + 8, 0); call(asd, abuf, 8, 12, 0);
    CHECK_EQ(g->play, 0);
    CHECK_EQ(a->per_fno[7], 27);
    /* reload: Sesq time scale, Sesg chunk (kept when its header is right) */
    am_next_tick();
    am_req(asd, abuf, 0x0a, 2, 0, 0, 0);                     /* amSesqCheckSqEnd frees the 16 stopped handles */
    CHECK_EQ(g->count, 0);
    uint8_t* mm = ps2_iop_mem(&iop, m, 0x280);
    put32(mm + 0x2c, 0x200); mm[0x56] = 2000 & 0xff; mm[0x57] = 2000 >> 8;
    st(XDATA, 2); st(XDATA + 12, m); call(asd, abuf, 5, 0x10, 0);
    CHECK_EQ(g->sesg, m + 0x200); CHECK_EQ(g->bts, 2000); CHECK_EQ(g->bts2, 2000);
    mm[0x204] = 0;
    st(XDATA, 2); st(XDATA + 12, m); call(asd, abuf, 5, 0x10, 0);
    CHECK_EQ(g->sesg, 0); CHECK_EQ(g->sesq, m + 0x40);
    put32(mm + 0x2c, 0xffffffffu); mm[0x56] = 1000 & 0xff; mm[0x57] = 1000 >> 8;
    st(XDATA, 2); st(XDATA + 12, m); call(asd, abuf, 5, 0x10, 0);
    CHECK_EQ(g->bts, 1000);
    /* set 2, sequence 0: all its messages in one tick, then the unknown Bx ends it with a cut */
    int32_t r = am_req(asd, abuf, 7, 2, 2, 0, 0);
    CHECK(r >= 0 && r < 32);
    if (j4_case == 4) ps2_sesq_status(&iop, a, 10, 2, r + 32);
    uint8_t kk = (uint8_t)r;
    uint64_t u0 = a->sesq_unknown, c0 = a->sesq_cuts;
    n0 = a->sesq_log_n;
    sq_ticks(a, 1);
    CHECK_EQ(a->sesq_log_n, n0 + 6);
    const uint8_t a1[] = {0xfe, 1, 2, 2, kk, 0xf1, 0x90, 0x01, 0x3c, 0x40, 0x7f, 0, 0};
    const uint8_t a2[] = {0xfe, 1, 2, 2, kk, 0xf1, 0x90, 0x01, 0x3c, 0x7f, 0x7f, 0, 0};
    const uint8_t a3[] = {0xfe, 1, 2, 2, kk, 0xf1, 0xb0, 0x01, 0x02, 0x06, 0x81, 0x02, 0x83, 0x04};
    const uint8_t a4[] = {0xfe, 1, 2, 2, kk, 0xf1, 0xb0, 0x01, 0x02, 0x07, 0x81, 0x02, 0x7f, 0x00};
    const uint8_t a5[] = {0xfe, 1, 2, 2, kk, 0xf1, 0xc0, 0x10, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    const uint8_t a6[] = {0xfe, 1, 2, 2, kk, 0xf1, 0xc0, 0x1f};
    CHECK(sq_rec(a, 5, 2, a1, sizeof a1)); CHECK(sq_rec(a, 4, 2, a2, sizeof a2)); CHECK(sq_rec(a, 3, 2, a3, sizeof a3));
    CHECK(sq_rec(a, 2, 2, a4, sizeof a4)); CHECK(sq_rec(a, 1, 2, a5, sizeof a5)); CHECK(sq_rec(a, 0, 2, a6, sizeof a6));
    CHECK_EQ(a->sesq_unknown, u0 + 1); CHECK_EQ(a->sesq_cuts, c0 + 1);
    struct Ps2AmSesqSlot* sa = &g->slot[r];
    CHECK_EQ(sa->status, 1); CHECK_EQ(sa->frac, 0);
    /* PlaySwitch: 0 on a slot that does not play sends nothing; 2 always cuts;
     * 1 with bit 8 (free at the end); 1 again and Unselect are refused while it plays */
    CHECK_EQ(ps2_sesq_play_switch(&iop, a, 9, 2, r, 0), 0); CHECK_EQ(a->sesq_cuts, c0 + 1);
    CHECK_EQ(ps2_sesq_play_switch(&iop, a, 9, 2, r, 2), 0); CHECK_EQ(a->sesq_cuts, c0 + 2);
    CHECK_EQ(ps2_sesq_play_switch(&iop, a, 9, 2, r, 0x101), 0);
    CHECK_EQ(sa->status, 0x103);
    CHECK_EQ(ps2_sesq_play_switch(&iop, a, 9, 2, r, 1), -1);
    CHECK_EQ(ps2_sesq_unselect(&iop, a, 8, 2, r), -1);
    sq_ticks(a, 1);                                          /* a byte without bit 7: cut, then the slot is freed */
    CHECK_EQ(a->sesq_cuts, c0 + 3); CHECK_EQ(g->mask >> r & 1, 0);
    CHECK_EQ(g->count, 1);
    am_next_tick();
    am_req(asd, abuf, 0x0a, 2, 0, 0, 0);                     /* a handle whose slot was freed (status -1) is removed */
    CHECK_EQ(g->count, 0);
    /* set 2, sequence 1 (the last one: max 1): the group's pan byte counts, clamp at -0x7f; ff; play again from the start */
    g->panpot = 0x80;
    int32_t r2 = am_req(asd, abuf, 7, 2, 2, 1, 0);
    CHECK(r2 >= 0 && r2 < 32);
    sq_ticks(a, 1);
    CHECK_EQ(sq_log(a, 0)[2 + 10], 0x81); CHECK_EQ(sq_log(a, 0)[2 + 9], 0x7f);
    struct Ps2AmSesqSlot* sb = &g->slot[r2];
    CHECK_EQ(sb->status, 5); CHECK_EQ(sb->frac, 0);
    g->panpot = 0x40;
    CHECK_EQ(ps2_sesq_play_switch(&iop, a, 9, 2, r2, 1), 0);
    CHECK_EQ(sb->status, 3); CHECK_EQ(sb->rd, sb->data + 1); CHECK_EQ(sb->now, 0);
    ps2_sesq_play_switch(&iop, a, 9, 2, r2, 0);
    /* a remainder that reaches exactly n steps runs n steps */
    int32_t r3 = am_req(asd, abuf, 7, 2, 0, 0, 0);
    sq_ticks(a, 1);
    struct Ps2AmSesqSlot* s3 = &g->slot[r3];
    CHECK_EQ(s3->now, 4);
    s3->frac = 5u * 128000u - 533376u;
    sq_ticks(a, 1);
    CHECK_EQ(s3->now, 9); CHECK_EQ(s3->frac, 0);
    /* the group's time scale counts in the step */
    g->timescale = 500;
    int32_t r4 = am_req(asd, abuf, 7, 2, 0, 0, 0);
    CHECK_EQ(g->slot[r4].incr, 256000);
    g->timescale = 1000;
    /* overrun: a 7-byte message needs pos + 7 + 0xe <= 0x408 */
    a->sesq_out[2].pos = 0x408 - 0xe - 7 + 1;
    uint64_t ov = a->sesq_out[2].overruns, ms = a->sesq_out[2].msgs;
    sq_ticks(a, 1);                                          /* note of r4 */
    CHECK_EQ(a->sesq_out[2].overruns, ov + 1); CHECK_EQ(a->sesq_out[2].msgs, ms);
    am_req(asd, abuf, 7, 2, 0, 0, 0);
    a->sesq_out[2].pos = 0x408 - 0xe - 7;
    sq_ticks(a, 1);
    CHECK_EQ(a->sesq_out[2].overruns, ov + 1); CHECK_EQ(a->sesq_out[2].msgs, ms + 1);
    /* port of a set: the pairs count only when the first one is used */
    g->port[0] = 0xff; g->pset[1] = 0; g->port[1] = 5;
    am_req(asd, abuf, 7, 2, 0, 0, 0);
    sq_ticks(a, 1);
    CHECK_EQ(sq_log(a, 0)[0], 2);
    g->pset[1] = 0xff; g->port[1] = 0xff;
    /* function 7: the pair test compares the whole set word; a pair with port 0xff keeps the group's port */
    g->pset[0] = 0; g->port[0] = 5; a->voice_trans = 5;
    CHECK(am_req(asd, abuf, 7, 2, 0x100, 0, 0) >= 0);
    g->port[0] = 0xff; a->voice_trans = 0xff;
    CHECK(am_req(asd, abuf, 7, 2, 0, 0, 0) >= 0);
    a->voice_trans = -1; g->pset[0] = 0xff;
    st(XDATA, 0xffffffffu); st(XDATA + 4, 0); st(XDATA + 8, 0); call(asd, abuf, 8, 12, 0);
    am_next_tick();
    am_req(asd, abuf, 0x0a, 2, 0, 0, 0);
    CHECK_EQ(g->count, 0); CHECK_EQ(g->play, 0);
    iop_reset();
    sys(4, 0, 0, 0, 0);
}

/* J5: native MODMIDI behind AMSOUND functions 0x12-0x16 (DEC-054). Synthetic
 * MIDI data: Vers, Sequ, Midi with 6 blocks (480 steps per quarter note unless
 * said): 0 every kind of event (Cx, Bx stored and volume, a data byte with bit
 * 7 = no delta, Ex, running status, Ax without table, metas, F7, F0, Bx 0x20 to
 * a missing stream, 8x with one data byte, tempo, end); 1 the Ax table (96
 * steps); 2 an NRPN loop of 2 repeats; 3 an endless loop; 4 a running status
 * missing; 5 nine loop starts. j5_case 0: all checks; 1-8: faults. */
static int j5_case;
#define MD 0x300u
static uint32_t md_blk(uint32_t i) { static const uint32_t o[6] = {0x80, 0x140, 0x180, 0x1c0, 0x200, 0x240}; return o[i]; }
static void midi_data(uint32_t m) {
    uint8_t d[MD];
    memset(d, 0, sizeof d);
    put32(d + 0x00, SQ_TAG('S', 'C', 'E', 'I')); put32(d + 0x04, SQ_TAG('V', 'e', 'r', 's')); put32(d + 0x08, 0x10);
    put32(d + 0x10, SQ_TAG('S', 'C', 'E', 'I')); put32(d + 0x14, SQ_TAG('S', 'e', 'q', 'u'));
    put32(d + 0x20, 0xffffffffu); put32(d + 0x24, 0x40);
    put32(d + 0x40, SQ_TAG('S', 'C', 'E', 'I')); put32(d + 0x44, SQ_TAG('M', 'i', 'd', 'i'));
    put32(d + 0x4c, 5);
    for (uint32_t i = 0; i < 6; ++i) put32(d + 0x50 + 4 * i, md_blk(i) - 0x40);
    static const uint8_t e0[] = {
        0x00, 0xc0, 0x05,  0x00, 0xb0, 0x00, 0x02,  0x00, 0xb0, 0x07, 0x64,  0x00, 0xb0, 0x0a, 0x20,
        0x00, 0xb0, 0x0b, 0x85, /* no delta follows */ 0xe0, 0x00, 0x40,  0x00, 0x90, 0x3c, 0x64,
        0x00, 0x3e, 0x50,  0x00, 0xa0, 0x3c, 0x10,  0x00, 0xff, 0x01, 0x02, 0x41, 0x42,
        0x00, 0xf7, 0x02, 0x05, 0x05,  0x00, 0xf0, 0x05, 0x02, 0x7e, 0x7f,
        0x00, 0xb1, 0x20, 0x01,  0x00, 0x91, 0x40, 0x40,  0x0a, 0x80, 0x3c,
        0x00, 0xff, 0x51, 0x03, 0x03, 0xd0, 0x90,  0x00, 0xff, 0x2f, 0x00};
    static const uint8_t e1[] = {0x00, 0xa0, 0x05, 0x00, 0xa0, 0x13, 0x00, 0xa1, 0x02, 0x00, 0x45, 0x00, 0xa2, 0x01, 0x00, 0xff, 0x2f, 0x00};
    static const uint8_t e2[] = {0x00, 0xb0, 0x63, 0x00, 0x00, 0xb0, 0x06, 0x07, 0x00, 0x90, 0x3c, 0x64, 0x00, 0xb0, 0x63, 0x01,
                                 0x00, 0xb0, 0x06, 0x07, 0x00, 0xb0, 0x26, 0x02,
                                 0x00, 0xb0, 0x63, 0x01, 0x00, 0xb0, 0x26, 0x02,  /* no 06 since 63: nothing */
                                 0x00, 0xb0, 0x63, 0x00, 0x00, 0xb0, 0x06, 0x05, 0x00, 0xb0, 0x26, 0x01, /* 26 with 63 = 0: nothing */
                                 0x00, 0xff, 0x2f, 0x00};
    static const uint8_t e3[] = {0x00, 0xb0, 0x63, 0x00, 0x00, 0xb0, 0x06, 0x01, 0x08, 0x90, 0x3c, 0x64, 0x00, 0xb0, 0x63, 0x01,
                                 0x00, 0xb0, 0x06, 0x01, 0x00, 0xb0, 0x26, 0x00, 0x00, 0xff, 0x2f, 0x00};
    static const uint8_t e4[] = {0x00, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x81, 0x05, 0xff, 0x2f, 0x00};
    const uint8_t* ev[] = {e0, e1, e2, e3, e4};
    const size_t en[] = {sizeof e0, sizeof e1, sizeof e2, sizeof e3, sizeof e4};
    for (uint32_t i = 0; i < 5; ++i) {
        uint8_t* b = d + md_blk(i);
        uint32_t at = i == 1 ? 0x10 : 8;
        put32(b, at);
        b[4] = (uint8_t)(i == 1 ? 96 : 480); b[5] = (uint8_t)((i == 1 ? 96 : 480) >> 8);
        memcpy(b + at, ev[i], en[i]);
    }
    uint8_t* t = d + md_blk(1); /* table: +6 = 1, +8 = 4 (size), +10 = entries */
    t[6] = 1; t[8] = 4; t[10] = 0xb2; t[11] = 0x10; t[12] = 0x93; t[13] = 0x45;
    uint8_t* b5 = d + md_blk(5);
    put32(b5, 8); b5[4] = 480 & 0xff; b5[5] = 480 >> 8;
    uint8_t* q = b5 + 8;
    static const uint8_t st0[] = {0x00, 0xb0, 0x63, 0x00};
    memcpy(q, st0, 4); q += 4;
    for (uint8_t i = 0; i < 9; ++i) { q[0] = 0; q[1] = 0xb0; q[2] = 0x06; q[3] = i; q += 4; }
    q[0] = 0; q[1] = 0xff; q[2] = 0x2f; q[3] = 0;
    memcpy(ps2_iop_mem(&iop, m, sizeof d), d, sizeof d);
}
static int mrec(const Ps2IopAm* a, uint32_t back, uint8_t n, uint8_t b0, uint8_t b1, uint8_t b2) {
    const uint8_t* l = a->midi_out.log[(a->midi_out.log_n - 1 - back) % 16];
    return l[0] == n && l[1] == b0 && l[2] == b1 && l[3] == b2;
}
static void wr_iop8(uint32_t a, uint8_t v) { *ps2_iop_mem(&iop, a, 1) = v; }
static void md_set(uint32_t asd, uint32_t abuf, uint32_t id, uint32_t m) {
    st(XDATA, id); st(XDATA + 4, 0); st(XDATA + 8, 0); st(XDATA + 12, m);
    call(asd, abuf, 0x12, 0x10, 0);
}
static void md_vol(uint32_t asd, uint32_t abuf, uint32_t id, uint32_t ch, uint32_t vol) {
    st(XDATA, id); st(XDATA + 4, 0); st(XDATA + 8, ch); st(XDATA + 12, vol);
    call(asd, abuf, 0x15, 0x10, 0);
}
static void md_tempo(uint32_t asd, uint32_t abuf, uint32_t id, uint32_t bpm) {
    st(XDATA, id); st(XDATA + 4, 0); st(XDATA + 8, bpm);
    call(asd, abuf, 0x16, 0x0c, 0);
}
static void f_main_j5(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\AMSOUND.IRX;1");
    call(sd, buf, 0, 512, 8);
    uint32_t abuf, asd = bind(PS2_AM_SID, &abuf);
    Ps2IopAm* a = iop.am;
    call(asd, abuf, 1, 0, 0);
    a->next_tick = UINT64_MAX; /* the ticks are run by hand until the end-of-sequence check */
    struct Ps2AmMidi* e = &a->midi;
    /* amMidiSetup: sceMidi_Init(ctx, 0x1047) */
    CHECK_EQ(a->midi_step, 0x1047u << 7);
    CHECK_EQ(e->chmask[0], 1); CHECK_EQ(e->chmask[15], 1); CHECK_EQ(e->sysmask, 1);
    CHECK_EQ(e->block, -1); CHECK_EQ(e->flags, 0); CHECK_EQ(e->vol2[5], 0x80); CHECK_EQ(e->master, 0x80);
    uint32_t m = (uint32_t)am_req(asd, abuf, 0x11, 0, MD, 0, 0);
    CHECK(m != 0);
    midi_data(m);
    if (j5_case == 7) { wr_iop8(m + md_blk(0) + 4, 0); wr_iop8(m + md_blk(0) + 5, 0); }
    if (j5_case == 3) md_set(asd, abuf, 1, m);
    md_set(asd, abuf, 0, m);
    /* function 0x12: loaded, block 0 selected at time 0 */
    CHECK_EQ(a->midi_set_calls, 1); CHECK_EQ(a->midi_data, m);
    CHECK_EQ(e->flags, 1); CHECK_EQ(e->block, 0);
    CHECK_EQ(e->sequ, m + 0x10); CHECK_EQ(e->midi, m + 0x40); CHECK_EQ(e->song, 0);
    CHECK_EQ(e->table, 0); CHECK_EQ(e->div, 480); CHECK_EQ(e->tempo, 500000); CHECK_EQ(e->rel, 0x100);
    CHECK_EQ(e->incr, 133333); CHECK_EQ(e->start, m + md_blk(0) + 8); CHECK_EQ(e->rd, m + md_blk(0) + 9);
    CHECK_EQ(e->now, 0); CHECK_EQ(e->at, 0); CHECK_EQ(e->used, 0); CHECK_EQ(a->midi_out.msgs, 0);
    CHECK_EQ(e->nrpn_msb, 0xff); CHECK_EQ(e->vol[3], 0x7f); CHECK_EQ(e->ch[3].prog, 0xff); CHECK_EQ(e->ch[3].pitch, 0xffff);
    CHECK_EQ(e->loop[7].id, 0xff); CHECK_EQ(e->loop[7].count, 0xff);
    CHECK_EQ(ps2_midi_get_tempo(a, 0), 500000); CHECK_EQ(ps2_midi_get_abs_tempo(a, 0), 120); CHECK_EQ(ps2_midi_get_rel_tempo(a, 0), 0x100);
    if (j5_case == 1) { ps2_midi_select(&iop, a, 0x77, 0, 5); ps2_midi_set_location(&iop, a, 0x77, 0, 10); }
    if (j5_case == 4) am_req(asd, abuf, 0x13, 1, 0, 0, 0);
    if (j5_case == 5) md_tempo(asd, abuf, 2, 60);
    if (j5_case == 6) ps2_midi_set_rel_tempo(&iop, a, 0x77, 0, 0x10000);
    CHECK_EQ(ps2_midi_volume2(a, 0, 0, 0x40), 0);  /* not playing: nothing sent; controller 7 of the data scaled */
    CHECK_EQ(a->midi_out.msgs, 0);
    /* function 0x13: refused while a BD transfer runs on port 0 (channels' masks 1) */
    a->voice_trans = 0;
    CHECK_EQ(am_req(asd, abuf, 0x13, 0, 0, 0, 0), 0);
    CHECK_EQ(a->midi_play_refused, 1); CHECK_EQ(a->midi_playing, 0); CHECK_EQ(e->flags, 1);
    a->voice_trans = 5;
    CHECK_EQ(am_req(asd, abuf, 0x13, 0, 0, 0, 0), 1);
    a->voice_trans = -1;
    CHECK_EQ(a->midi_playing, 1); CHECK_EQ(e->flags, 3); CHECK_EQ(a->midi_out.msgs, 0); /* nothing known to resend */
    if (j5_case == 2) md_tempo(asd, abuf, 0, 0x100);
    if (j5_case == 8) { ps2_midi_set_tempo(&iop, a, 0x77, 0, 0); ps2_midi_tick(&iop, a); }
    /* first tick: the events at time 0, then 4 steps (533376 / 133333) */
    CHECK_EQ(ps2_midi_tick(&iop, a), 1);
    CHECK_EQ(a->midi_out.msgs, 9);
    CHECK(mrec(a, 8, 2, 0xc0, 0x05, 0));
    CHECK(mrec(a, 7, 3, 0xb0, 0x00, 0x02));
    CHECK(mrec(a, 6, 3, 0xb0, 0x07, 0x32));  /* 0x64 * 0x40 * 0x80 >> 14 */
    CHECK(mrec(a, 5, 3, 0xb0, 0x0a, 0x20));
    CHECK(mrec(a, 4, 3, 0xb0, 0x0b, 0x05));  /* bit 7 cleared */
    CHECK(mrec(a, 3, 3, 0xe0, 0x00, 0x40));
    CHECK(mrec(a, 2, 3, 0x90, 0x3c, 0x64));
    CHECK(mrec(a, 1, 3, 0x90, 0x3e, 0x50));  /* running status */
    CHECK(mrec(a, 0, 3, 0xa0, 0x3c, 0x10));  /* Ax without table: two data bytes */
    CHECK_EQ(a->midi_out.sysex, 1); CHECK_EQ(a->midi_out.bytes, 2 + 8 * 3 + 3);
    CHECK_EQ(a->midi_out.pos, 0); CHECK_EQ(a->midi_out.overruns, 0);
    CHECK_EQ(e->now, 4); CHECK_EQ(e->frac, 533376u - 4u * 133333u); CHECK_EQ(e->at, 10);
    CHECK_EQ(e->used, 3); CHECK_EQ(e->chmask[1], 2); CHECK_EQ(e->running, 0x91);
    CHECK_EQ(e->ch[0].prog, 5); CHECK_EQ(e->ch[0].bank, 2); CHECK_EQ(e->ch[0].vol, 0x64); CHECK_EQ(e->vol[0], 0x64);
    CHECK_EQ(e->ch[0].pan, 0x20); CHECK_EQ(e->ch[0].expr, 5); CHECK_EQ(e->ch[0].pitch, 0x4000); CHECK_EQ(e->ch[0].mod, 0xff);
    /* volumes while playing (controller 7 sent; channel 1 goes to stream 1: none) */
    md_vol(asd, abuf, 0, 0, 0x40);
    CHECK_EQ(a->midi_volume_calls, 1); CHECK_EQ(e->vol[0], 0x40); CHECK_EQ(e->ch[0].vol, 0x40);
    CHECK(mrec(a, 0, 3, 0xb0, 0x07, 0x20));
    CHECK_EQ(ps2_midi_volume2(a, 0, 0, 0x40), 0);
    CHECK(mrec(a, 0, 3, 0xb0, 0x07, 0x20));
    uint64_t n0 = a->midi_out.msgs;
    CHECK_EQ(ps2_midi_volume2(a, 0, 0xff, 0xff), 0);
    CHECK_EQ(e->master, 0xff); CHECK_EQ(a->midi_out.msgs, n0 + 15);
    CHECK(mrec(a, 14, 3, 0xb0, 0x07, 0x3f)); /* 0x40 * 0x40 * 0xff >> 14 */
    CHECK(mrec(a, 0, 3, 0xbf, 0x07, 0x7f));  /* 0x7f * 0x80 * 0xff >> 14, clamped */
    CHECK_EQ(ps2_midi_volume2(a, 0, 0x10, 1), -1); CHECK_EQ(ps2_midi_volume2(a, 1, 0, 1), -1);
    CHECK_EQ(ps2_midi_volume_change(a, 0, 0x20, 1), -1); CHECK_EQ(ps2_midi_volume_change(a, 1, 0, 1), -1);
    CHECK_EQ(ps2_midi_volume_change(a, 0, 0, 0x90), 0);
    CHECK_EQ(e->vol[0], 0x7f);
    CHECK(mrec(a, 0, 3, 0xb0, 0x07, 0x7e));
    ps2_midi_volume_change(a, 0, 0, 0x40); ps2_midi_volume2(a, 0, 0, 0xff); ps2_midi_volume2(a, 0, 0xff, 0x81);
    CHECK(mrec(a, 14, 3, 0xb0, 0x07, 0x7f)); /* 0x40 * 0xff * 0x81 >> 14 = 0x80: clamped */
    ps2_midi_volume2(a, 0, 0xff, 0x80); ps2_midi_volume2(a, 0, 0, 0x80);
    n0 = a->midi_out.msgs;
    md_vol(asd, abuf, 0xffffffffu, 0xffffffffu, 0x10);
    CHECK_EQ(a->midi_out.msgs, n0 + 15); CHECK_EQ(e->vol[5], 0x10); CHECK_EQ(e->ch[5].vol, 0x10); CHECK_EQ(e->vol[0], 0x10);
    md_vol(asd, abuf, 1, 0, 0x22);
    CHECK_EQ(e->vol[0], 0x10); CHECK_EQ(a->midi_out.msgs, n0 + 15);
    /* ticks 2 and 3: 8x (one data byte), tempo 250000, end: notes off on the used channels */
    CHECK_EQ(ps2_midi_tick(&iop, a), 1);
    CHECK_EQ(e->now, 8);
    n0 = a->midi_out.msgs;
    CHECK_EQ(ps2_midi_tick(&iop, a), 0);
    CHECK_EQ(a->midi_out.msgs, n0 + 31);   /* the volumes marked the 16 channels used (channel 1 has no stream) */
    CHECK(mrec(a, 1, 3, 0xbf, 0x40, 0x00));
    CHECK(mrec(a, 0, 3, 0xbf, 0x7b, 0x00));
    CHECK_EQ(e->tempo, 250000); CHECK_EQ(e->incr, 66666);
    CHECK_EQ(e->flags, 5); CHECK_EQ(e->used, 0); CHECK_EQ(e->frac, 0); CHECK_EQ(a->midi_ends, 1);
    CHECK_EQ(a->midi_playing, 1);  /* until amMidiCheckSqEnd */
    n0 = a->midi_out.msgs;
    CHECK_EQ(ps2_midi_tick(&iop, a), 0);
    CHECK_EQ(ps2_midi_volume_change(a, 0, 0, 0x30), 0);
    CHECK_EQ(a->midi_out.msgs, n0);         /* not playing: no tick, no controller 7 */
    /* SetLocation: events run unsent up to time 10, then PlaySwitch resends the channels' state */
    CHECK_EQ(ps2_midi_select(&iop, a, 0x77, 0, 0), 0);
    CHECK_EQ(e->flags, 1); CHECK_EQ(e->tempo, 500000); CHECK_EQ(e->ch[0].prog, 0xff);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 10), 0);
    CHECK_EQ(e->now, 10); CHECK_EQ(e->at, 10); CHECK_EQ(a->midi_out.msgs, n0); CHECK_EQ(a->midi_out.sysex, 1);
    CHECK_EQ(e->used, 3); CHECK_EQ(e->ch[0].prog, 5);
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 0, 1), 0);
    CHECK_EQ(a->midi_out.msgs, n0 + 5);
    CHECK(mrec(a, 4, 3, 0xb0, 0x00, 0x02));
    CHECK(mrec(a, 3, 2, 0xc0, 0x05, 0));
    CHECK(mrec(a, 2, 3, 0xb0, 0x0a, 0x20));
    CHECK(mrec(a, 1, 3, 0xb0, 0x0b, 0x05));
    CHECK(mrec(a, 0, 3, 0xe0, 0x00, 0x40));
    CHECK_EQ(e->vol[0], 0x64); CHECK_EQ(e->flags, 3);
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 0, 2), 0); CHECK_EQ(e->flags, 3);
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 0, 1), 0);   /* again while playing: controller 7 too */
    CHECK_EQ(a->midi_out.msgs, n0 + 11);
    CHECK(mrec(a, 3, 3, 0xb0, 0x07, 0x64));
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 0, 0), 0);
    CHECK_EQ(e->flags, 1); CHECK_EQ(a->midi_out.msgs, n0 + 13); CHECK_EQ(e->used, 0);
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 0, 0), 0); CHECK_EQ(a->midi_out.msgs, n0 + 13);
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 1, 0), -1);
    /* backwards: from the start again; past the end: -1 */
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 5), 0);
    CHECK_EQ(e->now, 5); CHECK_EQ(e->at, 10);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 100), -1);
    CHECK_EQ(e->now, 10); CHECK_EQ(e->flags, 5); CHECK_EQ(e->tempo, 250000);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 200), -1);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 10), 0);
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 0, 1), -1); /* ended (flag 4) */
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 1, 10), -1);
    /* tempo exports */
    CHECK_EQ(ps2_midi_set_abs_tempo(&iop, a, 0x77, 0, 0x178), 0);
    CHECK_EQ(e->tempo, 500000); CHECK_EQ(e->incr, 133333); CHECK_EQ(ps2_midi_get_abs_tempo(a, 0), 120);
    CHECK_EQ(ps2_midi_set_tempo(&iop, a, 0x77, 0, 1000000), 0);
    CHECK_EQ(ps2_midi_get_abs_tempo(a, 0), 60); CHECK_EQ(ps2_midi_get_tempo(a, 0), 1000000);
    ps2_midi_set_tempo(&iop, a, 0x77, 0, 100000);
    CHECK_EQ(ps2_midi_get_abs_tempo(a, 0), 255);
    ps2_midi_set_tempo(&iop, a, 0x77, 0, 6000000);
    CHECK_EQ(ps2_midi_get_abs_tempo(a, 0), 20);
    CHECK_EQ(ps2_midi_set_rel_tempo(&iop, a, 0x77, 0, 0x10200), 0);
    CHECK_EQ(e->rel, 0x200); CHECK_EQ(ps2_midi_get_rel_tempo(a, 0), 0x200); CHECK_EQ(e->incr, 800000);
    CHECK_EQ(ps2_midi_set_abs_tempo(&iop, a, 0x77, 1, 60), -1); CHECK_EQ(ps2_midi_set_tempo(&iop, a, 0x77, 1, 1), -1);
    CHECK_EQ(ps2_midi_set_rel_tempo(&iop, a, 0x77, 1, 1), -1);
    CHECK_EQ(ps2_midi_get_abs_tempo(a, 1), 0); CHECK_EQ(ps2_midi_get_tempo(a, 1), 0); CHECK_EQ(ps2_midi_get_rel_tempo(a, 1), 0);
    CHECK_EQ(ps2_midi_get_rel_tempo(a, 0x80000000u), 0x200); /* 2 * id + 1 wraps to the entry of sequence 0 */
    /* a block past the maximum: none selected */
    CHECK_EQ(ps2_midi_select(&iop, a, 0x77, 0, 6), -1);
    CHECK_EQ(e->block, -1);
    CHECK_EQ(ps2_midi_get_tempo(a, 0), 0); CHECK_EQ(ps2_midi_get_abs_tempo(a, 0), 0); CHECK_EQ(ps2_midi_get_rel_tempo(a, 0), 0);
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 0, 1), -1);
    CHECK_EQ(ps2_midi_select(&iop, a, 0x77, 1, 0), -1);
    /* block 1: the Ax table gives two message bytes, the third from the data byte */
    CHECK_EQ(ps2_midi_select(&iop, a, 0x77, 0, 1), 0);
    CHECK_EQ(e->table, m + md_blk(1) + 6); CHECK_EQ(e->div, 96); CHECK_EQ(e->incr, 666666); CHECK_EQ(e->start, m + md_blk(1) + 0x10);
    ps2_midi_play_switch(&iop, a, 0x77, 0, 1);
    n0 = a->midi_out.msgs;
    CHECK_EQ(ps2_midi_tick(&iop, a), 0);
    CHECK_EQ(a->midi_out.msgs, n0 + 8);    /* channel 0 still marked by SetLocation: SelectMidi keeps it */
    CHECK(mrec(a, 7, 3, 0xb2, 0x10, 0x2f));  /* entry 0, (5 << 3) | 7 */
    CHECK(mrec(a, 6, 3, 0x93, 0x45, 0x17));  /* entry 1 (channel 1), (2 << 3) | 7 */
    CHECK(mrec(a, 5, 3, 0xb0, 0x40, 0x00)); CHECK(mrec(a, 3, 3, 0xb2, 0x40, 0x00)); CHECK(mrec(a, 0, 3, 0xb3, 0x7b, 0x00));
    wr_iop8(m + md_blk(1) + 6, 2);
    ps2_midi_select(&iop, a, 0x77, 0, 1); CHECK_EQ(e->table, 0);
    wr_iop8(m + md_blk(1) + 6, 1); wr_iop8(m + md_blk(1) + 8, 0);
    ps2_midi_select(&iop, a, 0x77, 0, 1); CHECK_EQ(e->table, 0);
    wr_iop8(m + md_blk(1) + 8, 4); wr_iop(m + md_blk(1), 0xb);
    ps2_midi_select(&iop, a, 0x77, 0, 1); CHECK_EQ(e->table, 0);
    wr_iop(m + md_blk(1), 0xc);
    ps2_midi_select(&iop, a, 0x77, 0, 1); CHECK_EQ(e->table, m + md_blk(1) + 6);
    wr_iop(m + md_blk(1), 0x10);
    /* block 2: an NRPN loop played 3 times; within SetLocation no jump */
    ps2_midi_select(&iop, a, 0x77, 0, 2);
    ps2_midi_play_switch(&iop, a, 0x77, 0, 1);
    n0 = a->midi_out.msgs;
    CHECK_EQ(ps2_midi_tick(&iop, a), 0);
    CHECK_EQ(a->midi_loops, 2); CHECK_EQ(a->midi_out.msgs, n0 + 21);
    CHECK(mrec(a, 2, 3, 0xb0, 0x26, 0x01));
    CHECK_EQ(e->loop[0].id, 7); CHECK_EQ(e->loop[0].count, 0xff); CHECK_EQ(e->loop[1].id, 5); CHECK_EQ(e->loop[1].count, 0xff);
    CHECK_EQ(e->loop[2].id, 0xff);
    CHECK_EQ(e->loop[0].rd, m + md_blk(2) + 16); CHECK_EQ(e->loop[0].running, 0xb0);
    ps2_midi_select(&iop, a, 0x77, 0, 2);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 5), -1);
    CHECK_EQ(a->midi_loops, 2); CHECK_EQ(e->flags, 5); CHECK_EQ(e->nrpn_msb, 0); CHECK_EQ(e->nrpn_val, 5);
    /* block 3: a loop for ever (count 0), 8 steps per pass */
    ps2_midi_select(&iop, a, 0x77, 0, 3);
    ps2_midi_play_switch(&iop, a, 0x77, 0, 1);
    for (int i = 0; i < 10; ++i) CHECK_EQ(ps2_midi_tick(&iop, a), 1);
    CHECK(a->midi_loops >= 2 + 4); CHECK_EQ(e->loop[0].count, 0); CHECK_EQ(e->flags, 3);
    /* a step that divides the tick: the remainder reaches 0 exactly */
    ps2_midi_select(&iop, a, 0x77, 0, 3);
    ps2_midi_play_switch(&iop, a, 0x77, 0, 1);
    ps2_midi_set_tempo(&iop, a, 0x77, 0, 500040);
    CHECK_EQ(e->incr, 533376u / 4u);
    ps2_midi_tick(&iop, a);
    CHECK_EQ(e->now, 4); CHECK_EQ(e->frac, 0);
    /* output stream full: the message is dropped */
    uint64_t ov = a->midi_out.overruns;
    n0 = a->midi_out.msgs;
    a->midi_out.pos = 0x3fe;
    ps2_midi_volume_change(a, 0, 0, 0x30);
    CHECK_EQ(a->midi_out.overruns, ov + 1); CHECK_EQ(a->midi_out.msgs, n0);
    a->midi_out.pos = 0x3fd;
    ps2_midi_volume_change(a, 0, 0, 0x30);
    CHECK_EQ(a->midi_out.overruns, ov + 1); CHECK_EQ(a->midi_out.msgs, n0 + 1); CHECK_EQ(a->midi_out.pos, 0x400);
    ps2_midi_select(&iop, a, 0x77, 0, 0);
    CHECK_EQ(e->flags, 1);                   /* SelectMidi stops the sequence */
    ps2_midi_play_switch(&iop, a, 0x77, 0, 1);
    a->midi_out.pos = 0x3ff;
    ps2_midi_tick(&iop, a);
    CHECK_EQ(a->midi_out.overruns, ov + 1 + 2 + 10); /* notes off of SelectMidi (pos 0x400), 9 messages, SysEx */
    CHECK_EQ(a->midi_out.sysex, 1);
    /* SysEx of 2 bytes after 26 bytes of messages: sent while pos + 2 + 9 <= 0x408 */
    ps2_midi_select(&iop, a, 0x77, 0, 0); ps2_midi_play_switch(&iop, a, 0x77, 0, 1);
    ov = a->midi_out.overruns;
    a->midi_out.pos = 0x3e3;
    ps2_midi_tick(&iop, a);
    CHECK_EQ(a->midi_out.sysex, 2); CHECK_EQ(a->midi_out.overruns, ov);
    ps2_midi_select(&iop, a, 0x77, 0, 0); ps2_midi_play_switch(&iop, a, 0x77, 0, 1);
    a->midi_out.pos = 0x3e4;
    ps2_midi_tick(&iop, a);
    CHECK_EQ(a->midi_out.sysex, 2); CHECK_EQ(a->midi_out.overruns, ov + 1);
    /* block 4: running status missing, unknown status, tempo of length 2: the sequence stops */
    ps2_midi_select(&iop, a, 0x77, 0, 4);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 1), -1);
    CHECK_EQ(e->now, 0); CHECK_EQ(e->flags & 4, 0);
    wr_iop8(m + md_blk(4) + 9, 0xf1);
    ps2_midi_select(&iop, a, 0x77, 0, 4);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 1), -1);
    CHECK_EQ(e->rd, m + md_blk(4) + 11);
    wr_iop8(m + md_blk(4) + 9, 0xff); wr_iop8(m + md_blk(4) + 10, 0x51); wr_iop8(m + md_blk(4) + 11, 0x02);
    ps2_midi_select(&iop, a, 0x77, 0, 4);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 1), -1);
    CHECK_EQ(e->tempo, 500000); CHECK_EQ(e->flags & 4, 0);
    wr_iop8(m + md_blk(4) + 11, 0x03);
    ps2_midi_select(&iop, a, 0x77, 0, 4);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 1), 0);
    CHECK_EQ(e->tempo, 0x000000); CHECK_EQ(e->rd, m + md_blk(4) + 17); CHECK_EQ(e->at, 133); /* delta 81 05 */
    /* Ex whose first data byte has bit 7: no delta follows, and the pitch is not resent */
    static const uint8_t ex[] = {0x00, 0xe0, 0x81, 0x40, 0xc0, 0x01, 0x05, 0xff, 0x2f, 0x00};
    memcpy(ps2_iop_mem(&iop, m + md_blk(4) + 8, sizeof ex), ex, sizeof ex);
    ps2_midi_select(&iop, a, 0x77, 0, 4);
    CHECK_EQ(ps2_midi_set_location(&iop, a, 0x77, 0, 1), 0);
    CHECK_EQ(e->ch[0].pitch, 0x4081); CHECK_EQ(e->ch[0].prog, 1); CHECK_EQ(e->at, 5);
    n0 = a->midi_out.msgs;
    CHECK_EQ(ps2_midi_play_switch(&iop, a, 0x77, 0, 1), 0);
    CHECK_EQ(a->midi_out.msgs, n0 + 1); CHECK(mrec(a, 0, 2, 0xc0, 0x01, 0));
    ps2_midi_play_switch(&iop, a, 0x77, 0, 0);
    /* Load: the chunks */
    a->midi_data = m;
    wr_iop(m + 0x20, 0x2e0); wr_iop(m + 0x2e0, SQ_TAG('S', 'C', 'E', 'I')); wr_iop(m + 0x2e4, SQ_TAG('S', 'o', 'n', 'g'));
    e->vol2[3] = 5; e->master = 6;
    CHECK_EQ(ps2_midi_load(&iop, a, 0), 0);
    CHECK_EQ(e->song, m + 0x2e0); CHECK_EQ(e->vol2[3], 0x80); CHECK_EQ(e->master, 0x80); CHECK_EQ(e->block, -1); CHECK_EQ(e->flags, 1);
    wr_iop(m + 0x2e4, 0);
    CHECK_EQ(ps2_midi_load(&iop, a, 0), 0); CHECK_EQ(e->song, 0);
    wr_iop(m + 0x2e0, 0); wr_iop(m + 0x2e4, SQ_TAG('S', 'o', 'n', 'g'));
    CHECK_EQ(ps2_midi_load(&iop, a, 0), 0); CHECK_EQ(e->song, 0);
    wr_iop(m + 0x20, 0xffffffffu);
    static const struct { uint32_t off, bad; } bad[] = {{0x24, 0xffffffffu}, {0x44, 0}, {0x40, 0}, {0x14, 0}, {0x10, 0}, {0x04, 0}, {0x00, 0}};
    for (int i = 0; i < 7; ++i) {
        uint32_t keep = ld_iop(m + bad[i].off);
        wr_iop(m + bad[i].off, bad[i].bad);
        e->flags = 7;
        CHECK_EQ(ps2_midi_load(&iop, a, 0), -1);
        CHECK_EQ(e->flags, 0); CHECK_EQ(e->sequ, 0); CHECK_EQ(e->midi, 0);
        wr_iop(m + bad[i].off, keep);
    }
    CHECK_EQ(ps2_midi_select(&iop, a, 0x77, 0, 0), -1);
    CHECK_EQ(ps2_midi_load(&iop, a, 1), -1); CHECK_EQ(e->flags, 0);
    a->midi_data = 0;
    CHECK_EQ(ps2_midi_load(&iop, a, 0), -1);
    a->midi_data = m;
    CHECK_EQ(ps2_midi_load(&iop, a, 0), 0);
    /* function 0x16: only while the sequence plays (byte of amMidiPlaySq) */
    wr_iop8(m + md_blk(4) + 11, 0x02);
    md_set(asd, abuf, 0, m);
    CHECK_EQ(e->chmask[1], 1);               /* every channel back to stream 0 (block 0 had set 2) */
    CHECK_EQ(ps2_iop_heap_free(&iop, m), 0); /* the previous data (the same block) was freed, then used: as the module */
    CHECK_EQ(a->midi_playing, 1);           /* amMidiSetSq leaves the byte: the tempo still applies */
    CHECK_EQ(e->flags, 1);
    md_tempo(asd, abuf, 0, 60);
    CHECK_EQ(e->tempo, 1000000); CHECK_EQ(a->midi_tempo_calls, 1);
    st(XDATA, 0); st(XDATA + 4, 0); call(asd, abuf, 0x14, 8, 0);
    CHECK_EQ(a->midi_playing, 0);
    md_tempo(asd, abuf, 0, 90);
    CHECK_EQ(e->tempo, 1000000);
    CHECK_EQ(am_req(asd, abuf, 0x13, 0, 0, 0, 0), 1);
    md_tempo(asd, abuf, 0, 0x13c);
    CHECK_EQ(e->tempo, 1000000);
    md_tempo(asd, abuf, 0xffffffffu, 30);
    CHECK_EQ(e->tempo, 2000000);
    /* amMidiCheckSqEnd at the AMSOUND ticks: the byte cleared once the sequence ended */
    CHECK_EQ(am_req(asd, abuf, 0x13, 0, 0, 0, 0), 1);   /* from the start, 500000 us */
    CHECK_EQ(e->tempo, 500000);
    uint64_t ends = a->midi_ends;
    for (int i = 0; i < 2; ++i) { a->next_tick = c.clock; call(asd, abuf, 0, 0, 0); }
    CHECK_EQ(a->midi_playing, 1); CHECK_EQ(e->flags & 2, 2);
    a->next_tick = c.clock; call(asd, abuf, 0, 0, 0);
    CHECK_EQ(a->midi_ends, ends + 1); CHECK_EQ(a->midi_playing, 0); CHECK_EQ(e->flags & 2, 0);
    a->next_tick = UINT64_MAX;
    /* function 0x14 while playing: PlaySwitch(0), notes off */
    CHECK_EQ(am_req(asd, abuf, 0x13, 0, 0, 0, 0), 1);
    ps2_midi_tick(&iop, a);
    n0 = a->midi_out.msgs;
    uint64_t offs = a->midi_play_switch_offs;
    st(XDATA, 0); st(XDATA + 4, 0); call(asd, abuf, 0x14, 8, 0);
    CHECK_EQ(a->midi_playing, 0); CHECK_EQ(e->flags & 2, 0); CHECK_EQ(a->midi_play_switch_offs, offs + 1);
    CHECK_EQ(a->midi_out.msgs, n0 + 2); CHECK(mrec(a, 0, 3, 0xb0, 0x7b, 0x00));
    /* function 0x11 while playing stops it too; 0x12 then frees the previous data */
    CHECK_EQ(am_req(asd, abuf, 0x13, 0, 0, 0, 0), 1);
    uint32_t m2 = (uint32_t)am_req(asd, abuf, 0x11, 0, MD, 0, 0);
    CHECK_EQ(m2, m);                         /* m was freed by the second 0x12 (above) */
    CHECK_EQ(a->midi_playing, 0); CHECK_EQ(e->flags & 2, 0);
    midi_data(m2);
    wr_iop(m2, 0);                           /* not loadable: 0x13 refused */
    md_set(asd, abuf, 0, m2);
    CHECK_EQ(a->midi_data, m2); CHECK_EQ(ps2_iop_heap_free(&iop, m), 0);
    CHECK_EQ(e->flags, 0); CHECK_EQ(e->block, -1);
    uint64_t refused = a->midi_play_refused;
    CHECK_EQ(am_req(asd, abuf, 0x13, 0, 0, 0, 0), 0);
    CHECK_EQ(a->midi_play_refused, refused + 1); CHECK_EQ(a->midi_playing, 0);
    CHECK_EQ(a->midi_set_calls, 3); CHECK_EQ(a->midi_play_calls, 7);
    iop_reset();
    sys(4, 0, 0, 0, 0);
}

/* K: SDR driver (DEC-022). sdr_case 0: module arguments, commands handled by
 * the module itself, reset; 1: a LIBSD command faults; 2: same with the core
 * in the low bits; 3: no server without the module; 4-6: other arguments */
static int sdr_case;
static const char* const sdr_args[] = {"thpri=40,30", "thpri=40,30", "thpri=40,30", "", "thpri=200", "thpri=9,123", "thpri=8,7"};
static int32_t sdr_cmd(uint32_t sd, uint32_t buf, uint32_t cmd, uint32_t w1, uint32_t w2) {
    st(XDATA, cmd); st(XDATA + 4, w1); st(XDATA + 8, w2);
    st(RECV, 0x5a5a5a5au);
    call(sd, buf, cmd, 0x40, 0x10);
    return (int32_t)ld(RECV);
}
static void f_main_k(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    if (sdr_case == 3) bind(PS2_SDR_SID, NULL);
    uint32_t buf, sd = bind(0x80000006u, &buf);
    const char* a = sdr_args[sdr_case];
    for (int i = 0; i < 64; i += 4) st(XDATA + 260 + (uint32_t)i, 0);
    st(XDATA, (uint32_t)strlen(a) + (a[0] ? 1 : 0)); /* arg_len, with the final NUL */
    put_str(XDATA + 8, "cdrom0:\\MODULES\\SDRDRV.IRX;1");
    put_str(XDATA + 260, a);
    call(sd, buf, 0, 512, 8);
    CHECK_EQ(ld(RECV), 1);
    CHECK(iop.sdr != NULL);
    CHECK_EQ(iop.modules[0].native, 1);
    CHECK_EQ(iop.unsupported[PS2_IOPU_MODULE_NO_NATIVE], 0);
    if (sdr_case == 4) { CHECK_EQ(iop.sdr->main_prio, 0x18); CHECK_EQ(iop.sdr->cb_prio, 0x18); sys(4, 0, 0, 0, 0); }
    if (sdr_case == 5) { CHECK_EQ(iop.sdr->main_prio, 9); CHECK_EQ(iop.sdr->cb_prio, 123); sys(4, 0, 0, 0, 0); }
    if (sdr_case == 6) { CHECK_EQ(iop.sdr->main_prio, 0x18); CHECK_EQ(iop.sdr->cb_prio, 0x18); sys(4, 0, 0, 0, 0); }
    CHECK_EQ(iop.sdr->main_prio, 40);
    CHECK_EQ(iop.sdr->cb_prio, 40);             /* callback above main: raised to main */
    uint32_t sbuf, ssd = bind(PS2_SDR_SID, &sbuf);
    CHECK(ssd != 0 && sbuf != 0);
    if (sdr_case == 1) sdr_cmd(ssd, sbuf, 0x8010, 0, 0);   /* sceSdSetParam */
    if (sdr_case == 2) sdr_cmd(ssd, sbuf, 0x8131, 0, 0);   /* sceSdSetEffectAttr, core 1 */
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x8f10, 50, 60), 0);       /* thread priorities */
    CHECK_EQ(iop.sdr->main_prio, 50);
    CHECK_EQ(iop.sdr->cb_prio, 60);
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x8f10, 8, 60), -0x193);   /* out of range: refused */
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x8f10, 50, 124), -0x193);
    CHECK_EQ(iop.sdr->main_prio, 50);
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x8f1f, 70, 60), 0);       /* low bits ignored; callback raised */
    CHECK_EQ(iop.sdr->main_prio, 70);
    CHECK_EQ(iop.sdr->cb_prio, 70);
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x9030, 1, 2), 0);         /* user command, none registered */
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x90f0, 1, 2), 0);
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0xe620, 0, 0), 0);         /* callback thread */
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x8110, 0, 0), 0);         /* no LIBSD function there: unknown */
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x1234, 0, 0), 0);
    CHECK_EQ(sdr_cmd(ssd, sbuf, 0x9100, 0, 0), 0);
    CHECK_EQ(iop.sdr->user_cmds, 2);
    CHECK_EQ(iop.sdr->cb_threads, 1);
    CHECK_EQ(iop.sdr->unknown, 3);
    CHECK_EQ(iop.sdr->prio_cmds, 4);
    CHECK_EQ(iop.sdr->calls, 10);
    iop_reset();
    CHECK(iop.sdr == NULL);
    sys(4, 0, 0, 0, 0);
}

/* L: memory card server (DEC-023). mc_case 0: init, port checks, unknown
 * function, sceMcGetInfo on the card images (DEC-035), file functions, reset;
 * 1: a function not implemented (format) faults; 2: no server without the module */
static int mc_case;
#define MC_INFO 0x00219000u
/* sceMcGetInfo(port, slot, &type, &free, &format): result, then the 0xc0-byte
 * block MCSERV sends to the EE (type +0, free +4, format +0x90) */
static int32_t mc_info(uint32_t sd, uint32_t buf, uint32_t port, uint32_t slot, int want) {
    for (uint32_t i = 0; i < 0xc4; i += 4) st(MC_INFO + i, 0x5a5a5a5au);
    st(XDATA + 4, port);
    st(XDATA + 8, slot);
    st(XDATA + 0xc, want & 1);           /* format */
    st(XDATA + 0x10, (want >> 1) & 1);   /* free clusters */
    st(XDATA + 0x14, (want >> 2) & 1);   /* type */
    st(XDATA + 0x1c, MC_INFO);
    st(RECV, 0x12345678u);
    call(sd, buf, 1, 0x30, 4);
    int zero = 1;
    for (uint32_t i = 8; i < 0xc0; i += 4) zero &= i == 0x90 || ld(MC_INFO + i) == 0;
    CHECK(zero);                         /* fields not set: 0 here (undefined in the module) */
    CHECK_EQ(ld(MC_INFO + 0xc0), 0x5a5a5a5au); /* nothing past the block */
    return (int32_t)ld(RECV);
}
static void mc_expect(uint32_t type, uint32_t freec, uint32_t format) {
    CHECK_EQ(ld(MC_INFO), type);
    CHECK_EQ(ld(MC_INFO + 4), freec);
    CHECK_EQ(ld(MC_INFO + 0x90), format);
}
#define MC_TABLE 0x00219400u
/* sceMcGetDir(port, slot, name, flags, maxent, table): the result word */
static int32_t mc_dir(uint32_t sd, uint32_t buf, uint32_t port, const char* name, uint32_t flags, int32_t maxent) {
    st(XDATA, port);
    st(XDATA + 4, 0);
    st(XDATA + 8, flags);
    st(XDATA + 0xc, (uint32_t)maxent);
    st(XDATA + 0x10, MC_TABLE);
    put_str(XDATA + 0x14, name);
    st(RECV, 0x12345678u);
    call(sd, buf, 0xd, 0x14 + (uint32_t)strlen(name) + 1, 4);
    return (int32_t)ld(RECV);
}
static void mc_table_fill(void) { for (uint32_t i = 0; i < 0x140; i += 4) st(MC_TABLE + i, 0xeeeeeeeeu); }
static Ps2McCard mc_fx, mc_blank; /* freed by the caller of run(): case 3 leaves through a fault */
static void mc_getdir(uint32_t sd, uint32_t buf) {
    CHECK(ps2_mcard_init_blank(&mc_fx) && ps2_mcard_init_blank(&mc_blank));
    fx_build(&mc_fx);
    mc_table_fill();
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 0, 4), -11);           /* no card */
    iop.mcard[0] = &mc_fx;
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 0, 4), -1);            /* never probed: probed first ⚠ */
    CHECK_EQ(ld(MC_TABLE), 0xeeeeeeeeu);
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 1, 4), -4);            /* nothing to continue yet (0xf50 = -1) */
    CHECK_EQ(mc_dir(sd, buf, 0, "/BISLPS-25174DBZ/BISLPS-25174DBZ", 0, 1), 1);
    CHECK_EQ(ld(MC_TABLE + 0x10), 5000);
    CHECK_EQ(ld(MC_TABLE + 0x18), 0x12345678u);
    CHECK_EQ(ld(MC_TABLE + 0x20), 0x4c534942u);             /* "BISL" */
    CHECK_EQ(ld(MC_TABLE + 0x40), 0xeeeeeeeeu);
    mc_table_fill();
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 0, 8), 2);
    CHECK_EQ(ld(MC_TABLE + 0x60), 0x41444542u);             /* "BEDA" */
    CHECK_EQ(ld(MC_TABLE + 0x50), 1234);
    CHECK_EQ(ld(MC_TABLE + 0x80), 0xeeeeeeeeu);              /* two entries sent */
    mc_table_fill();
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 0, 0), 0);
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 0, -1), 2);            /* count only: nothing sent */
    CHECK_EQ(ld(MC_TABLE), 0xeeeeeeeeu);
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 0, 1), 1);             /* one entry, then continued by the EE */
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 1, 4), 1);
    CHECK_EQ(ld(MC_TABLE + 0x20), 0x41444542u);
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 1, 4), 0);
    CHECK_EQ(mc_dir(sd, buf, 0, "/*", 0x10000, 8), 2);      /* only the low 16 bits of flags count */
    CHECK_EQ(mc_dir(sd, buf, 0, "/NOPE/*", 0, 4), -4);
    CHECK_EQ(mc_dir(sd, buf, 0, "", 0, 4), -4);
    st(XDATA + 4, 1);                                        /* slot 1 */
    call(sd, buf, 0xd, 0x18, 4);
    CHECK_EQ((int32_t)ld(RECV), -11);
    iop.mcard[1] = &mc_blank;
    CHECK_EQ(mc_dir(sd, buf, 1, "/*", 0, 4), -2);            /* unformatted: -2 at each call */
    CHECK_EQ(mc_dir(sd, buf, 1, "/*", 0, 4), -2);
    CHECK_EQ(iop.mc->getdirs, 16);
    CHECK_EQ(iop.mc->getdir_entries, 7);
    if (mc_case == 3) {                                      /* a broken chain: fault */
        fx_fat(&mc_fx, 1, 0x7fffffffu);
        mc_dir(sd, buf, 0, "/*", 0, 4);
    }
    iop.mcard[0] = iop.mcard[1] = NULL;
}
/* file functions over RPC on a formatted card (port 0) */
#define MC_DATA 0x0021a000u
#define MC_RDATA 0x00219800u
static int32_t mc_rpc(uint32_t sd, uint32_t buf, uint32_t fno, const uint32_t w[6], const char* name) {
    for (int i = 0; i < 6; ++i) st(XDATA + 4u * (uint32_t)i, w[i]);
    if (name) put_str(XDATA + 0x14, name);
    st(RECV, 0x12345678u);
    call(sd, buf, fno, name ? 0x14 + (uint32_t)strlen(name) + 1 : 0x60, 4);
    return (int32_t)ld(RECV);
}
static uint8_t mc_pat(uint32_t i) { return (uint8_t)(i * 13u + 5u); }
static void mc_files(uint32_t sd, uint32_t buf) {
    static const Ps2McTime t = {0, 0, 12, 1, 1, 2026};
    Ps2McCard card;
    CHECK(ps2_mcard_init_blank(&card));
    ps2_mcard_format(&card, &t);
    iop.mcard[0] = &card;
    CHECK_EQ(mc_info(sd, buf, 0, 0, 7), -1);
    const uint32_t mk[6] = {0, 0, 0x40, 0, 0, 0}, cr[6] = {0, 0, 0x203, 0, 0, 0}, rd[6] = {0, 0, 1, 0, 0, 0};
    CHECK_EQ(mc_rpc(sd, buf, 2, mk, "/BISLPS-25174DBZ"), 0);                 /* mkdir */
    int32_t fd = mc_rpc(sd, buf, 2, cr, "/BISLPS-25174DBZ/save");
    CHECK_EQ(fd, 0);
    /* write 300 bytes: 16 in the packet (head), the rest from EE memory */
    for (uint32_t i = 0; i < 16; ++i) ps2_st(&c, XDATA + 0x20 + i, 1, mc_pat(i), 0);
    for (uint32_t i = 16; i < 300; ++i) ps2_st(&c, MC_DATA + 0x100 + i - 16, 1, mc_pat(i), 0);
    const uint32_t wr[6] = {(uint32_t)fd, 0, 0, 284, 0, 16};
    for (int i = 0; i < 6; ++i) st(XDATA + 4u * (uint32_t)i, wr[i]);
    st(XDATA + 0x18, MC_DATA + 0x100);
    st(RECV, 0);
    call(sd, buf, 6, 0x60, 4);
    CHECK_EQ((int32_t)ld(RECV), 300);
    const uint32_t cl[6] = {(uint32_t)fd, 0, 0, 0, 0, 0};
    CHECK_EQ(mc_rpc(sd, buf, 3, cl, NULL), 0);                               /* close */
    CHECK_EQ(mc_rpc(sd, buf, 3, cl, NULL), -5);                              /* closed already */
    /* read back to an EE buffer 0x30 into a line: head 16, lines 256, tail 28 */
    fd = mc_rpc(sd, buf, 2, rd, "/BISLPS-25174DBZ/save");
    CHECK_EQ(fd, 0);
    for (uint32_t i = 0; i < 0x200; i += 4) st(MC_DATA + 0x400 + i, 0xeeeeeeeeu);
    for (uint32_t i = 0; i < 0xc0; i += 4) st(MC_RDATA + i, 0x5a5a5a5au);
    uint32_t ea = MC_DATA + 0x430;
    st(XDATA, (uint32_t)fd); st(XDATA + 0xc, 300); st(XDATA + 0x18, ea); st(XDATA + 0x1c, MC_RDATA);
    call(sd, buf, 5, 0x60, 4);
    CHECK_EQ((int32_t)ld(RECV), 300);
    CHECK_EQ(ld(MC_RDATA), 16); CHECK_EQ(ld(MC_RDATA + 4), 28);
    CHECK_EQ(ld(MC_RDATA + 8), ea); CHECK_EQ(ld(MC_RDATA + 0xc), ea + 272);
    int ok = 1;
    for (uint32_t i = 0; i < 16; ++i) ok &= ps2_ld(&c, MC_RDATA + 0x10 + i, 1, 0, 0) == mc_pat(i);
    for (uint32_t i = 0; i < 256; ++i) ok &= ps2_ld(&c, ea + 16 + i, 1, 0, 0) == mc_pat(16 + i);
    for (uint32_t i = 0; i < 28; ++i) ok &= ps2_ld(&c, MC_RDATA + 0x50 + i, 1, 0, 0) == mc_pat(272 + i);
    CHECK(ok);
    CHECK_EQ(ld(ea), 0xeeeeeeeeu);                                           /* the head is libmc's to copy */
    CHECK_EQ(ld(ea + 272), 0xeeeeeeeeu);
    CHECK_EQ(ld(MC_RDATA + 0x90), 0);                                        /* the rest of the block (stack) */
    /* seek back, a read past the end: the short chunk's partial line goes to the tail */
    const uint32_t sk[6] = {(uint32_t)fd, 0, 0, 0, 0, 0};
    CHECK_EQ(mc_rpc(sd, buf, 4, sk, NULL), 0);
    ea = MC_DATA + 0x400;
    st(XDATA, (uint32_t)fd); st(XDATA + 0xc, 400); st(XDATA + 0x18, ea); st(XDATA + 0x1c, MC_RDATA);
    call(sd, buf, 5, 0x60, 4);
    CHECK_EQ((int32_t)ld(RECV), 300);
    CHECK_EQ(ld(MC_RDATA), 0); CHECK_EQ(ld(MC_RDATA + 4), 44); CHECK_EQ(ld(MC_RDATA + 0xc), ea + 256);
    CHECK_EQ(ps2_ld(&c, ea + 255, 1, 0, 0), mc_pat(255));
    CHECK_EQ(ps2_ld(&c, MC_RDATA + 0x50 + 43, 1, 0, 0), mc_pat(299));
    const uint32_t sk2[6] = {(uint32_t)fd, 0, 0, 0, 0xfffffff6u, 2};       /* SEEK_END - 10 */
    CHECK_EQ(mc_rpc(sd, buf, 4, sk2, NULL), 290);
    st(XDATA, (uint32_t)fd); st(XDATA + 4, 0); st(XDATA + 8, 0);
    call(sd, buf, 0xa, 0x60, 4);                                             /* flush */
    CHECK_EQ((int32_t)ld(RECV), 0);
    /* a write on a read-only handle; delete while open */
    st(XDATA, (uint32_t)fd); st(XDATA + 0xc, 4); st(XDATA + 0x14, 0); st(XDATA + 0x18, MC_DATA);
    call(sd, buf, 6, 0x60, 4);
    CHECK_EQ((int32_t)ld(RECV), -5);
    const uint32_t dl[6] = {0, 0, 0, 0, 0, 0};
    CHECK_EQ(mc_rpc(sd, buf, 0xf, dl, "/BISLPS-25174DBZ/save"), -5);
    CHECK_EQ(mc_rpc(sd, buf, 3, cl, NULL), 0);
    /* entry space, chdir (the path goes to the EE), file info, delete */
    CHECK_EQ(mc_rpc(sd, buf, 0x12, dl, "/BISLPS-25174DBZ"), 1);
    const uint32_t cd[6] = {0, 0, 0, 0, MC_DATA + 0x800, 0};
    CHECK_EQ(mc_rpc(sd, buf, 0xc, cd, "/BISLPS-25174DBZ"), 0);
    CHECK_EQ(ld(MC_DATA + 0x800), 0x5349422fu);              /* "/BIS" */
    CHECK_EQ(mc_rpc(sd, buf, 0xc, cd, "/"), 0);
    for (uint32_t i = 0; i < 0x40; i += 4) st(MC_DATA + 0xc00 + i, 0);
    put_str(MC_DATA + 0xc20, "other");
    const uint32_t si[6] = {0, 0, 0x10, 0, MC_DATA + 0xc00, 0};
    CHECK_EQ(mc_rpc(sd, buf, 0xe, si, "/BISLPS-25174DBZ/save"), 0);
    CHECK_EQ(mc_dir(sd, buf, 0, "/BISLPS-25174DBZ/o*", 0, 4), 1);
    CHECK_EQ(ld(MC_TABLE + 0x10), 300);
    CHECK_EQ(mc_rpc(sd, buf, 0xf, dl, "/BISLPS-25174DBZ/other"), 0);
    CHECK_EQ(mc_dir(sd, buf, 0, "/BISLPS-25174DBZ/o*", 0, 4), 0);
    CHECK_EQ(mc_rpc(sd, buf, 0xf, dl, "/BISLPS-25174DBZ"), 0);
    CHECK(card.dirty);
    CHECK_EQ(iop.mc->opens, 3);
    CHECK_EQ(iop.mc->written_bytes, 300);
    iop.mcard[0] = NULL;
    ps2_mcard_free(&card);
}
static void mc_getinfo(uint32_t sd, uint32_t buf) {
    static const Ps2McTime t = {0, 0, 12, 1, 1, 2026};
    Ps2McCard fmt, blank, broken;
    CHECK(ps2_mcard_init_blank(&fmt) && ps2_mcard_init_blank(&blank) && ps2_mcard_init_blank(&broken));
    ps2_mcard_format(&fmt, &t);
    ps2_mcard_format(&broken, &t);
    uint8_t sb[512];
    memcpy(sb, ps2_mcard_page(&broken, 0), 512);
    sb[0x50] = 0x28; sb[0x51] = 0x23;    /* indirect FAT cluster 9000: past the card */
    ps2_mcard_write_page(&broken, 0, sb);
    /* no card */
    CHECK_EQ(mc_info(sd, buf, 0, 0, 7), -11);
    mc_expect(0, 0, 0);
    /* formatted card: "changed" on the first probe, then 0 */
    iop.mcard[0] = &fmt;
    CHECK_EQ(mc_info(sd, buf, 0, 0, 7), -1);
    mc_expect(2, 8000, 1);
    CHECK_EQ(iop.mc->port[0].info.max_allocatable, 8001);
    CHECK_EQ(mc_info(sd, buf, 0, 0, 7), 0);
    mc_expect(2, 8000, 1);
    CHECK_EQ(mc_info(sd, buf, 0, 0, 0), 0);   /* nothing asked: block cleared */
    mc_expect(0, 0, 0);
    CHECK_EQ(mc_info(sd, buf, 0, 0, 4), 0);
    mc_expect(2, 0, 0);
    CHECK_EQ(mc_info(sd, buf, 0, 0, 2), 0);
    mc_expect(0, 8000, 0);
    CHECK_EQ(mc_info(sd, buf, 0, 0, 1), 0);
    mc_expect(0, 0, 1);
    /* other slots and port 1 are empty; slot 0 keeps its state */
    CHECK_EQ(mc_info(sd, buf, 0, 1, 7), -11);
    mc_expect(0, 0, 0);
    CHECK_EQ(mc_info(sd, buf, 1, 0, 7), -11);
    mc_expect(0, 0, 0);
    CHECK_EQ(mc_info(sd, buf, 2, 0, 7), -11);
    CHECK_EQ(mc_info(sd, buf, 0, 0, 7), 0);
    mc_expect(2, 8000, 1);
    /* card removed, then inserted again: probed again */
    iop.mcard[0] = NULL;
    CHECK_EQ(mc_info(sd, buf, 0, 0, 7), -11);
    mc_expect(0, 0, 0);
    CHECK_EQ(iop.mc->port[0].form, 0);
    iop.mcard[0] = &fmt;
    CHECK_EQ(mc_info(sd, buf, 0, 0, 7), -1);
    /* unformatted card: -2 once, then 0; no free space, not formatted */
    iop.mcard[1] = &blank;
    CHECK_EQ(mc_info(sd, buf, 1, 0, 7), -2);
    mc_expect(2, 0, 0);
    CHECK_EQ(mc_info(sd, buf, 1, 0, 7), 0);
    mc_expect(2, 0, 0);
    /* unreadable FAT: the free-cluster error replaces the result, fields cleared */
    iop.mc->port[1].form = 0;
    iop.mcard[1] = &broken;
    CHECK_EQ(mc_info(sd, buf, 1, 0, 7), -0xb);
    mc_expect(0, 0, 0);
    CHECK_EQ(mc_info(sd, buf, 1, 0, 5), 0); /* without the count: no error */
    mc_expect(2, 0, 1);
    CHECK_EQ(iop.mc->infos, 17);
    CHECK_EQ(iop.mc->detects, 17);
    iop.mcard[0] = iop.mcard[1] = NULL;
    ps2_mcard_free(&fmt);
    ps2_mcard_free(&blank);
    ps2_mcard_free(&broken);
}
static void f_main_l(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    if (mc_case == 2) bind(PS2_MC_SID, NULL);
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\MCSERV.IRX;1");
    call(sd, buf, 0, 512, 8);
    CHECK_EQ(ld(RECV), 1);
    CHECK(iop.mc != NULL);
    CHECK_EQ(iop.modules[0].native, 1);
    CHECK_EQ(iop.unsupported[PS2_IOPU_MODULE_NO_NATIVE], 0);
    uint32_t mbuf, msd = bind(PS2_MC_SID, &mbuf);
    CHECK(msd != 0 && mbuf != 0);
    if (mc_case == 1) call(msd, mbuf, 0x10, 0x30, 4);
    for (int i = 0; i < 12; i += 4) st(XDATA + (uint32_t)i, 0x5a5a5a5au);
    call(msd, mbuf, 0xfe, 0x30, 0xc);           /* sceMcInit: result, MCSERV and MCMAN versions */
    CHECK_EQ(ld(RECV), 0);
    CHECK_EQ(ld(RECV + 4), 0x20f);
    CHECK_EQ(ld(RECV + 8), 0x220);
    st(XDATA + 4, 0);
    call(msd, mbuf, 0x15, 0x30, 4);             /* port 0: no multitap hook */
    CHECK_EQ(ld(RECV), 1);
    st(XDATA + 4, 1);
    call(msd, mbuf, 0x15, 0x30, 4);
    CHECK_EQ(ld(RECV), 1);
    st(RECV, 0);
    call(msd, mbuf, 0x40, 0x30, 4);             /* not dispatched: the reply keeps its contents */
    CHECK_EQ(ld(RECV), 1);
    call(msd, mbuf, 0x16, 0x30, 4);
    CHECK_EQ(ld(RECV), 1);
    CHECK_EQ(iop.mc->port_checks, 2);
    CHECK_EQ(iop.mc->unknown, 2);
    CHECK_EQ(iop.mc->calls, 5);
    mc_getinfo(msd, mbuf);
    CHECK_EQ(iop.mc->calls, 22);
    CHECK_EQ(iop.mc->per_fno[1], 17);
    mc_getdir(msd, mbuf);
    CHECK_EQ(iop.mc->per_fno[0xd], 16);
    mc_files(msd, mbuf);
    iop_reset();
    CHECK(iop.mc == NULL);
    sys(4, 0, 0, 0, 0);
}

/* M: pad driver (DEC-024). pad_case 0: version, init, command 0x14, invalid
 * codes, "Extend" server, reset; 1: command 0xb faults; 2: another command
 * faults; 3: no server without the module */
static int pad_case;
static void pad_cmd(uint32_t sd, uint32_t buf, uint32_t cmd, uint32_t w1, uint32_t w4) {
    for (int i = 0; i < 0x80; i += 4) st(XDATA + (uint32_t)i, 0x5a5a5a5au);
    st(XDATA, cmd); st(XDATA + 4, w1); st(XDATA + 0x10, w4);
    call(sd, buf, 1, 0x80, 0x80);
}
static void f_main_m(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    if (pad_case == 3) bind(PS2_PAD_SID, NULL);
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\PADMAN.IRX;1");
    call(sd, buf, 0, 512, 8);
    CHECK_EQ(ld(RECV), 1);
    CHECK(iop.pad != NULL);
    CHECK_EQ(iop.modules[0].native, 1);
    CHECK_EQ(iop.unsupported[PS2_IOPU_MODULE_NO_NATIVE], 0);
    uint32_t pbuf, psd = bind(PS2_PAD_SID, &pbuf), xbuf, xsd = bind(PS2_PAD_SID_EXT, &xbuf);
    CHECK(psd != 0 && pbuf != 0 && xsd != 0 && xbuf != 0);
    if (pad_case == 1) pad_cmd(psd, pbuf, 0xb, 0, 0);
    if (pad_case == 2) pad_cmd(psd, pbuf, 0xd, 0, 0);
    pad_cmd(psd, pbuf, 0x12, 0, 0);             /* version: word 3, rest of the buffer echoed */
    CHECK_EQ(ld(RECV), 0x12);
    CHECK_EQ(ld(RECV + 0xc), 0x403);
    CHECK_EQ(ld(RECV + 8), 0x5a5a5a5au);
    CHECK_EQ(ld(RECV + 0x7c), 0x5a5a5a5au);
    pad_cmd(psd, pbuf, 0x14, 7, 0);              /* .data 0x8078 = 7, result 1 in word 2 */
    CHECK_EQ(ld(RECV + 8), 1);
    CHECK_EQ(iop.pad->flag_8078, 7);
    pad_cmd(psd, pbuf, 0x10, 0, 0x1234);         /* scePadInit: result 1 in word 3; 0x8078 = 1 */
    CHECK_EQ(ld(RECV + 0xc), 1);
    CHECK_EQ(iop.pad->flag_8078, 1);
    CHECK_EQ(iop.pad->init_arg, 0x1234);
    CHECK_EQ(iop.pad->initialised, 1);
    pad_cmd(psd, pbuf, 0x13, 0, 0);              /* nothing: buffer echoed */
    CHECK_EQ(ld(RECV + 0xc), 0x5a5a5a5au);
    pad_cmd(psd, pbuf, 2, 0, 0);                 /* invalid codes: buffer echoed */
    CHECK_EQ(ld(RECV + 0xc), 0x5a5a5a5au);
    pad_cmd(psd, pbuf, 0x11, 0, 0);
    pad_cmd(psd, pbuf, 0, 0, 0);
    pad_cmd(psd, pbuf, 0x17, 0, 0);
    CHECK_EQ(ld(RECV), 0x17);
    pad_cmd(xsd, xbuf, 0x12, 0, 0);              /* "Extend Service": not supported, buffer echoed */
    CHECK_EQ(ld(RECV + 0xc), 0x5a5a5a5au);
    CHECK_EQ(iop.pad->invalid, 4);
    CHECK_EQ(iop.pad->ext_calls, 1);
    CHECK_EQ(iop.pad->calls, 8);
    CHECK_EQ(iop.pad->inits, 1);
    /* multitap manager (DEC-187): nothing plugged, a state block at each VBLANK */
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\MTAPMAN.IRX;1");
    call(sd, buf, 0, 512, 8);
    uint32_t tbuf, tsd = bind(PS2_MTAP_SID, &tbuf);
    call(tsd, tbuf, 5, 0x80, 0x80); CHECK_EQ(ld(RECV), 0x310);
    st(XDATA, 1); call(tsd, tbuf, 1, 0x80, 0x80); CHECK_EQ(ld(RECV + 4), 1);
    st(XDATA, 4); call(tsd, tbuf, 1, 0x80, 0x80); CHECK_EQ(ld(RECV + 4), 0);
    st(XDATA, 1); call(tsd, tbuf, 3, 0x80, 0x80); CHECK_EQ(ld(RECV + 4), 0);
    st(XDATA, 20); st(XDATA + 4, 9); call(tsd, tbuf, 4, 0x80, 0x80); CHECK_EQ(ld(RECV + 8), 1);
    st(XDATA, 20); st(XDATA + 4, 124); call(tsd, tbuf, 4, 0x80, 0x80); CHECK_EQ(ld(RECV + 8), 0);
    st(FILE_OUT, 0x5a5a5a5au);
    ps2_iop_pad_vblank(&iop); CHECK_EQ(ld(FILE_OUT), 0x5a5a5a5au);      /* no address yet */
    st(XDATA + 4, FILE_OUT); call(tsd, tbuf, 6, 0x80, 0x80); CHECK_EQ(ld(RECV), 1);
    uint32_t n0 = iop.mtap.count;
    ps2_iop_pad_vblank(&iop);
    CHECK_EQ(ld(FILE_OUT), n0 + 1); CHECK_EQ(ld(FILE_OUT + 4), 1);
    CHECK_EQ(ld(FILE_OUT + 8), 0); CHECK_EQ(ld(FILE_OUT + 12), 1);      /* port 1 open */
    CHECK_EQ(ld(FILE_OUT + 0x1c), 0); CHECK_EQ(ld(FILE_OUT + 0x2c), 1); /* no multitap, error */
    st(XDATA, 1); call(tsd, tbuf, 2, 0x80, 0x80); CHECK_EQ(iop.mtap.open[1], 0);
    iop_reset();
    CHECK(iop.pad == NULL);
    CHECK_EQ(iop.mtap.loaded, 0);
    sys(4, 0, 0, 0, 0);
}

/* N: DualShock 2 through PADMAN (DEC-025): scePadPortOpen, search, stable
 * state, analog mode, motor alignment and values, pressure mode, empty port,
 * as libpad sees them in its EE frames. n_case 1: scePadInit with an open
 * port faults. */
static int n_case;
#define PAD_AREA0 0x00218000u
#define PAD_AREA1 0x00218100u
#define PAD_AREA2 0x00218200u
static uint32_t n_sd, n_buf;
static void pad_req(uint32_t cmd, uint32_t w1, uint32_t w2, uint32_t w3, uint32_t w4, const uint8_t* bytes) {
    for (int i = 0; i < 0x80; i += 4) st(XDATA + (uint32_t)i, 0);
    st(XDATA, cmd); st(XDATA + 4, w1); st(XDATA + 8, w2); st(XDATA + 0xc, w3); st(XDATA + 0x10, w4);
    if (bytes) for (uint32_t i = 0; i < 6; ++i) ps2_st(&c, XDATA + 0xc + i, 1, bytes[i], 0);
    call(n_sd, n_buf, 1, 0x80, 0x80);
}
static void pad_vbl(int n) {
    uint64_t t = iop.pad->vblanks + (uint64_t)n;
    for (int i = 0; i < 2000000 && iop.pad->vblanks < t; ++i) block(1000);
    CHECK_EQ(iop.pad->vblanks, t);
}
static void libpad_init(uint32_t area) { /* what libpad's scePadPortOpen (0x10ac88) does to the two frames */
    for (uint32_t f = 0; f < 2; ++f) {
        uint32_t a = area + 0x80 * f;
        for (uint32_t i = 0; i < 0x80; i += 4) st(a + i, 0xeeeeeeeeu);
        st(a + 0x58, 0);
        ps2_st(&c, a + 0x70, 1, 5, 0); ps2_st(&c, a + 0x71, 1, 2, 0); ps2_st(&c, a + 0x67, 1, 0, 0);
        for (uint32_t i = 0; i < 0x20; i += 4) st(a + i, 0xffffffffu);
        st(a + 0x60, 0);
    }
}
static uint32_t newest(uint32_t area) { return ld(area + 0x58) < ld(area + 0xd8) ? area + 0x80 : area; } /* 0x10af28 */
static uint32_t fb(uint32_t area, uint32_t off) { return (uint32_t)ps2_ld(&c, newest(area) + off, 1, 0, 0); }
static uint32_t fw(uint32_t area, uint32_t off) { return ld(newest(area) + off); }
static uint8_t* slot_mem(int port) { return ps2_iop_mem(&iop, ps2_iop_pad_slot_addr(&iop, port, 0), PS2_PAD_SLOT_SIZE); }

/* host input hook (DEC-027) */
static int hook_calls, hook_ports;
static uint8_t hook_seen[8];
static void hook(void* user, int port, Ps2Ds2* d) {
    CHECK(user == &hook_calls);
    if (hook_calls < 8) hook_seen[hook_calls] = d->large_motor;
    ++hook_calls;
    hook_ports |= 1 << port;
    d->in.buttons = PS2_DS2_CROSS;
    d->in.pressure[PS2_DS2_P_CROSS] = 0x77;
}

static void f_main_n(Ps2Ctx* cc) {
    (void)cc;
    sif_init();
    uint32_t buf, sd = bind(0x80000006u, &buf);
    st(XDATA, 0);
    put_str(XDATA + 8, "cdrom0:\\MODULES\\PADMAN.IRX;1");
    call(sd, buf, 0, 512, 8);
    n_sd = bind(PS2_PAD_SID, &n_buf);
    Ps2Ds2* ds2 = &iop.pad->ds2[0];
    CHECK_EQ(ds2->connected, 1);
    CHECK_EQ(iop.pad->ds2[1].connected, 0);
    pad_req(0x10, 0, 0, 0, 0, NULL); /* scePadInit */
    CHECK_EQ(ld(RECV + 0xc), 1);
    libpad_init(PAD_AREA0);
    libpad_init(PAD_AREA1);

    if (n_case == 2) {
        /* pad left in analog mode: the first search puts it back to digital
         * (0x44 00 00) without leaving configuration mode (0x12e4), the next
         * poll sees 0xf3 and searches again */
        ds2->analog = 1;
        pad_req(1, 0, 0, 0, PAD_AREA0, NULL);
        CHECK_EQ(ld(RECV + 0xc), 1);
        pad_vbl(4);                         /* poll, ID 0x73, configuration mode, status: LED on */
        CHECK_EQ(fb(PAD_AREA0, 0x69), 1);
        CHECK_EQ(fb(PAD_AREA0, 0x72), 2);
        CHECK_EQ(ds2->analog, 1);
        pad_vbl(1);                         /* 0x44 00 00 */
        CHECK_EQ(ds2->analog, 0);
        CHECK_EQ(ds2->locked, 0);
        CHECK_EQ(ds2->config, 1);
        CHECK_EQ(ds2->per_cmd[0x6], 0);     /* no 0x46: the search ended there */
        CHECK_EQ(fb(PAD_AREA0, 0x72), 1);
        CHECK_EQ(fb(PAD_AREA0, 0x65), 0);
        pad_vbl(1);                         /* poll: 0xf3 -> search again */
        CHECK_EQ(fb(PAD_AREA0, 0x72), 2);
        pad_vbl(13);                        /* ID 0xf3, 0x43 01, 0x45 (LED off), ..., leave, ID */
        CHECK_EQ(fb(PAD_AREA0, 0x72), 1);
        CHECK_EQ(fb(PAD_AREA0, 0x69), 0);
        CHECK_EQ(fb(PAD_AREA0, 0x65), 0x41);
        CHECK_EQ(ds2->config, 0);
        CHECK_EQ(ds2->per_cmd[0x6], 2);
        pad_vbl(1);
        CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_STABLE);
        CHECK_EQ(iop.pad->finds, 2);
        iop_reset();
        sys(4, 0, 0, 0, 0);
        return;
    }

    /* scePadPortOpen: out of range, then ports 0 and 1, then port 0 again */
    pad_req(1, 2, 0, 0, PAD_AREA0, NULL);
    CHECK_EQ(ld(RECV + 0xc), 0);
    pad_req(1, 0, 4, 0, PAD_AREA0, NULL);
    CHECK_EQ(ld(RECV + 0xc), 0);
    pad_req(1, 0, 0, 0, PAD_AREA0, NULL);
    CHECK_EQ(ld(RECV + 0xc), 1);
    uint32_t actbuf = ld(RECV + 0x14);
    CHECK_EQ(actbuf, ps2_iop_pad_slot_addr(&iop, 0, 0) + 0x80);
    pad_req(1, 1, 0, 0, PAD_AREA1, NULL);
    CHECK_EQ(ld(RECV + 0xc), 1);
    CHECK_EQ(ld(RECV + 0x14), ps2_iop_pad_slot_addr(&iop, 1, 0) + 0x80);
    pad_req(1, 0, 0, 0, PAD_AREA0, NULL);
    CHECK_EQ(ld(RECV + 0xc), 0);           /* already open */
    CHECK_EQ(ld(RECV + 0x14), actbuf);     /* address given anyway */
    if (n_case == 1) pad_req(0x10, 0, 0, 0, 0, NULL);
    CHECK_EQ(ld(PAD_AREA0 + 0x58), 0);     /* nothing sent before a VBLANK */
    CHECK_EQ(ps2_ld(&c, PAD_AREA0 + 0x70, 1, 0, 0), 5);

    /* VBLANK 1: poll with ID 0 -> another pad: search started */
    pad_vbl(1);
    CHECK_EQ(newest(PAD_AREA0), PAD_AREA0); /* counter 0: first frame */
    CHECK_EQ(fw(PAD_AREA0, 0x58), 0);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_BUSY);
    CHECK_EQ(fb(PAD_AREA0, 0x72), 2);       /* activity: search */
    CHECK_EQ(fb(PAD_AREA0, 0x65), 0);
    CHECK_EQ(fw(PAD_AREA0, 0x60), 0);       /* no button data */
    CHECK_EQ(fb(PAD_AREA1, 0x70), PS2_PAD_ERROR); /* empty port: transfer failed */
    CHECK_EQ(fw(PAD_AREA1, 0x5c), 1);
    CHECK_EQ(fb(PAD_AREA1, 0x72), 1);
    /* 2: ID read, 3: configuration mode, 4: status (0x45) */
    pad_vbl(3);
    CHECK_EQ(fw(PAD_AREA0, 0x58), 3);
    CHECK_EQ(newest(PAD_AREA0), PAD_AREA0 + 0x80); /* odd counter: second frame */
    CHECK_EQ(fb(PAD_AREA0, 0x64), 2);       /* configuration mode */
    CHECK_EQ(fb(PAD_AREA0, 0x66), 3);       /* model */
    CHECK_EQ(fb(PAD_AREA0, 0x68), 2);       /* modes */
    CHECK_EQ(fb(PAD_AREA0, 0x69), 0);       /* LED off */
    CHECK_EQ(fb(PAD_AREA0, 0x6a), 2);       /* actuators */
    CHECK_EQ(fb(PAD_AREA0, 0x6b), 1);       /* combinations */
    CHECK_EQ(fb(PAD_AREA0, 0x65), 0);
    CHECK_EQ(fb(PAD_AREA0, 0x2a), 0xff);    /* first search: alignment all 0xff */
    CHECK_EQ(ds2->config, 1);
    /* 5-6: 0x46 x2, 7: 0x47, 8-9: 0x4c x2, 10: 0x4d, 11: 0x41, 12: leave, 13: ID */
    pad_vbl(6);
    CHECK_EQ(fb(PAD_AREA1, 0x72), 2);       /* empty port: 10 failed polls -> search */
    CHECK_EQ(fb(PAD_AREA1, 0x70), PS2_PAD_ERROR);
    pad_vbl(2);
    CHECK_EQ(fb(PAD_AREA1, 0x70), PS2_PAD_DISCONN);
    CHECK_EQ(ds2->config, 0);
    CHECK_EQ(fb(PAD_AREA0, 0x72), 2);
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA0, 0x72), 1);       /* search done */
    CHECK_EQ(fb(PAD_AREA0, 0x65), 0x41);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_BUSY);
    static const uint8_t act[16] = {0x01, 0x02, 0x00, 0x0a, 0x01, 0x01, 0x01, 0x14, 0, 0, 0, 0, 0, 0, 0, 0};
    for (uint32_t i = 0; i < 16; ++i) CHECK_EQ(fb(PAD_AREA0, 0x30 + i), act[i]);
    static const uint8_t comb[4] = {0x02, 0x00, 0x01, 0x00};
    for (uint32_t i = 0; i < 4; ++i) CHECK_EQ(fb(PAD_AREA0, 0x40 + i), comb[i]);
    CHECK_EQ(fw(PAD_AREA0, 0x50), 0x00070004u); /* mode table */
    CHECK_EQ(fw(PAD_AREA0, 0x79 - 1) >> 8, 0);  /* 0x41 in digital mode: no pressure capability */
    /* 14: stable, with button data */
    ds2->in.buttons = PS2_DS2_START | PS2_DS2_CIRCLE;
    pad_vbl(1);
    CHECK_EQ(fw(PAD_AREA0, 0x58), 13);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_STABLE);
    CHECK_EQ(fb(PAD_AREA0, 0x67), 1);
    CHECK_EQ(fw(PAD_AREA0, 0x60), 0x20);
    CHECK_EQ(fb(PAD_AREA0, 0), 0);
    CHECK_EQ(fb(PAD_AREA0, 1), 0x41);
    CHECK_EQ(fb(PAD_AREA0, 2), 0xf7);
    CHECK_EQ(fb(PAD_AREA0, 3), 0xdf);
    CHECK_EQ(fb(PAD_AREA0, 4), 0);
    CHECK_EQ(fb(PAD_AREA0, 0x1f), 0x5a);
    CHECK_EQ(fb(PAD_AREA0, 0x71), PS2_PAD_REQ_COMPLETE);
    CHECK_EQ(fb(PAD_AREA0, 0x74), 0);
    ds2->in.buttons = 0;

    /* scePadSetMainMode: refused (mode 2 of 2, other port), accepted, refused while busy */
    pad_req(6, 0, 0, 2, 0, NULL);
    CHECK_EQ(ld(RECV + 0x14), 0);
    pad_req(6, 1, 0, 1, 0, NULL);
    CHECK_EQ(ld(RECV + 0x14), 0);
    pad_req(6, 0, 0, 1, 3, NULL);
    CHECK_EQ(ld(RECV + 0x14), 1);
    pad_req(6, 0, 0, 1, 3, NULL);
    CHECK_EQ(ld(RECV + 0x14), 0);
    pad_vbl(1);                             /* thread started: configuration mode */
    CHECK_EQ(fb(PAD_AREA0, 0x72), 4);
    CHECK_EQ(fb(PAD_AREA0, 0x71), PS2_PAD_REQ_BUSY);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_BUSY);
    CHECK_EQ(fb(PAD_AREA0, 0x6d), 1);
    CHECK_EQ(fb(PAD_AREA0, 0x6e), 3);
    CHECK_EQ(fw(PAD_AREA0, 0x60), 0);
    pad_vbl(2);                             /* 0x44, leave */
    CHECK_EQ(ds2->analog, 1);
    CHECK_EQ(ds2->locked, 1);
    CHECK_EQ(fb(PAD_AREA0, 0x72), 1);
    pad_vbl(1);                             /* poll: ID 0x73 -> search again */
    CHECK_EQ(fb(PAD_AREA0, 0x72), 2);
    CHECK_EQ(fb(PAD_AREA0, 0x71), PS2_PAD_REQ_BUSY);
    pad_vbl(13);
    CHECK_EQ(fb(PAD_AREA0, 0x72), 1);
    CHECK_EQ(fb(PAD_AREA0, 0x65), 0x73);
    CHECK_EQ(fb(PAD_AREA0, 0x69), 1);       /* LED on: mode offset 1 */
    CHECK_EQ(fb(PAD_AREA0, 0x2a), 0xff);
    CHECK_EQ(fw(PAD_AREA0, 0x79 - 1) >> 8, 0x03ffffu); /* 0x41: FF FF 03 00 */
    ds2->in.rx = 0x11; ds2->in.ry = 0x22; ds2->in.lx = 0x33; ds2->in.ly = 0x44;
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_STABLE);
    CHECK_EQ(fb(PAD_AREA0, 0x71), PS2_PAD_REQ_COMPLETE);
    CHECK_EQ(fb(PAD_AREA0, 1), 0x73);
    CHECK_EQ(fw(PAD_AREA0, 4), 0x44332211u);
    CHECK_EQ(fb(PAD_AREA0, 8), 0);

    /* scePadSetActAlign: 0x4d 00 01 ff ff ff ff */
    static const uint8_t align[6] = {0x00, 0x01, 0xff, 0xff, 0xff, 0xff};
    pad_req(8, 0, 0, 0, 0, align);
    CHECK_EQ(ld(RECV + 0x14), 1);
    pad_req(8, 0, 0, 0, 0, align);
    CHECK_EQ(ld(RECV + 0x14), 0);           /* busy */
    pad_vbl(3);
    CHECK_EQ(ds2->motor_map[0], 0);
    CHECK_EQ(ds2->motor_map[1], 1);
    CHECK_EQ(ds2->motor_map[2], 0xff);
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_STABLE);
    CHECK_EQ(fb(PAD_AREA0, 0x71), PS2_PAD_REQ_COMPLETE);
    CHECK_EQ(fb(PAD_AREA0, 0x28), 0); CHECK_EQ(fb(PAD_AREA0, 0x29), 1); CHECK_EQ(fb(PAD_AREA0, 0x2a), 0xff);

    /* motor values by the EE's DMA buffers (newer counter wins), then by command 7 */
    uint8_t* ib = ps2_iop_mem(&iop, actbuf, 0x40);
    ib[0x20] = 1; ib[0x24] = 1; ib[0x28] = 6; ib[0x2c] = 0xff; ib[0x2d] = 0x80;
    ib[0x04] = 1; ib[0x0c] = 0x00; ib[0x0d] = 0x33; /* older buffer: ignored */
    pad_vbl(1);
    CHECK_EQ(ds2->small_motor, 1);
    CHECK_EQ(ds2->large_motor, 0x80);
    CHECK_EQ(ib[0x24], 0);                  /* flag cleared */
    CHECK_EQ(ib[0x04], 1);
    CHECK_EQ(fb(PAD_AREA0, 0x20), 0xff);
    CHECK_EQ(fb(PAD_AREA0, 0x21), 0x80);
    CHECK_EQ(fb(PAD_AREA0, 0x6f), 6);
    static const uint8_t motors[6] = {0x00, 0x20, 0, 0, 0, 0};
    pad_req(7, 0, 0, 0, 0, motors);
    CHECK_EQ(ld(RECV + 0x14), 1);
    pad_vbl(1);
    CHECK_EQ(ds2->small_motor, 0);
    CHECK_EQ(ds2->large_motor, 0x20);
    /* current budget: the large motor would take the total to 0x3d or more */
    uint8_t* sm = slot_mem(0);
    sm[0xcf] = 0x33;                        /* actuator 1 current */
    static const uint8_t both[6] = {0xff, 0xff, 0, 0, 0, 0};
    pad_req(7, 0, 0, 0, 0, both);
    CHECK_EQ(ld(RECV + 0x14), 1);
    CHECK_EQ(ld(RECV + 0xc), 0x00ffu);      /* the module clears the refused byte in place */
    pad_vbl(1);
    CHECK_EQ(ds2->small_motor, 1);
    CHECK_EQ(ds2->large_motor, 0);
    sm[0xcf] = 0x32;                        /* 0x0a + 0x32 = 0x3c: allowed */
    pad_req(7, 0, 0, 0, 0, both);
    pad_vbl(1);
    CHECK_EQ(ds2->large_motor, 0xff);
    sm[0xcf] = 0x14;
    pad_req(7, 0, 0, 0, 0, NULL);
    pad_req(7, 1, 0, 0, 0, both);           /* empty port: refused */
    CHECK_EQ(ld(RECV + 0x14), 0);
    pad_vbl(1);
    CHECK_EQ(ds2->large_motor, 0);

    /* pressure mode: mask 0xfff -> 0x4f FF FF 03 00, twelve 0x40, leave, ID 0x79 */
    pad_req(0xa, 1, 0, 0xfff, 0, NULL);
    CHECK_EQ(ld(RECV + 0x10), 0);           /* empty port */
    pad_req(0xa, 0, 0, 0xfff, 0, NULL);
    CHECK_EQ(ld(RECV + 0x10), 1);
    CHECK_EQ(sm[0xf0], 0xff); CHECK_EQ(sm[0xf1], 0xff); CHECK_EQ(sm[0xf2], 0x03); CHECK_EQ(sm[0xf3], 0);
    pad_vbl(15);
    CHECK_EQ(fb(PAD_AREA0, 0x72), 1);
    CHECK_EQ(fb(PAD_AREA0, 0x6c), 1);       /* pressure mode entered */
    CHECK_EQ(ds2->per_cmd[0], 12);
    CHECK_EQ(ps2_ds2_id(ds2), 0x79);
    pad_vbl(14);                            /* poll: new ID -> search (13) */
    CHECK_EQ(fb(PAD_AREA0, 0x65), 0x79);
    ds2->in.buttons = PS2_DS2_CROSS;
    ds2->in.pressure[PS2_DS2_P_CROSS] = 0;      /* pressed, no pressure: 1 */
    ds2->in.pressure[PS2_DS2_P_TRIANGLE] = 0x50; /* released, pressure: 0 */
    ds2->in.pressure[PS2_DS2_P_R2] = 0x00;
    ds2->in.pressure[PS2_DS2_P_SQUARE] = 0x00;
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_STABLE);
    CHECK_EQ(fb(PAD_AREA0, 0x71), PS2_PAD_REQ_COMPLETE);
    CHECK_EQ(fb(PAD_AREA0, 1), 0x79);
    CHECK_EQ(fb(PAD_AREA0, 3), 0xbf);
    CHECK_EQ(fb(PAD_AREA0, 4), 0x11);
    CHECK_EQ(fb(PAD_AREA0, 8 + PS2_DS2_P_CROSS), 1);
    CHECK_EQ(fb(PAD_AREA0, 8 + PS2_DS2_P_TRIANGLE), 0);
    ds2->in.buttons = PS2_DS2_SQUARE | PS2_DS2_UP;
    ds2->in.pressure[PS2_DS2_P_SQUARE] = 0x90;
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA0, 8 + PS2_DS2_P_SQUARE), 0x90);
    CHECK_EQ(fb(PAD_AREA0, 8 + PS2_DS2_P_UP), 1);
    CHECK_EQ(fb(PAD_AREA0, 8 + PS2_DS2_P_CROSS), 0);
    CHECK_EQ(fb(PAD_AREA0, 0x14), 0);       /* past the 18 data bytes */
    ds2->in.buttons = PS2_DS2_RIGHT;        /* order of the pressure bytes: R L U D */
    ds2->in.pressure[PS2_DS2_P_RIGHT] = 0;
    ds2->in.pressure[PS2_DS2_P_LEFT] = 0x40;
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA0, 8 + PS2_DS2_P_RIGHT), 1);
    CHECK_EQ(fb(PAD_AREA0, 8 + PS2_DS2_P_LEFT), 0);
    ds2->in.buttons = 0;

    /* fields the DualShock 2 never produces, set in the slot state: a model
     * without bit 1 refuses the pressure mode; no configuration mode (+0xc0 = 1):
     * polls give FINDCTP1 and scePadSetMainMode is refused */
    sm[0xc2] = 1;
    pad_req(0xa, 0, 0, 0, 0, NULL);
    CHECK_EQ(ld(RECV + 0x10), 0);
    sm[0xc2] = 3;
    sm[0xc0] = 1;
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_FINDCTP1);
    CHECK_EQ(fb(PAD_AREA0, 0x64), 1);
    pad_req(6, 0, 0, 0, 0, NULL);
    CHECK_EQ(ld(RECV + 0x14), 0);
    sm[0xc0] = 2;
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_STABLE);

    /* slot 1 of port 0: no multitap, nothing answers */
    libpad_init(PAD_AREA2);
    pad_req(1, 0, 1, 0, PAD_AREA2, NULL);
    CHECK_EQ(ld(RECV + 0xc), 1);
    uint64_t t0 = ds2->transfers;
    pad_vbl(1);
    CHECK_EQ(fb(PAD_AREA2, 0x70), PS2_PAD_ERROR);
    CHECK_EQ(fw(PAD_AREA2, 0x5c), 1);
    CHECK_EQ(ds2->transfers, t0 + 1);       /* only the poll of slot 0 */
    CHECK_EQ(fb(PAD_AREA0, 0x70), PS2_PAD_STABLE);
    CHECK_EQ(fb(PAD_AREA1, 0x70), PS2_PAD_DISCONN);
    CHECK_EQ(iop.pad->finds, 4);            /* port 0: 3 searches, port 1: 1, then retried in place */

    /* host input hook: once per VBLANK before the polls, port 0 only; motor
     * values of the previous VBLANK's poll */
    static const uint8_t m30[6] = {0x00, 0x30, 0, 0, 0, 0};
    pad_req(7, 0, 0, 0, 0, m30);
    CHECK_EQ(ld(RECV + 0x14), 1);
    ds2->in.buttons = 0;
    hook_calls = hook_ports = 0;
    iop.pad_input = hook;
    iop.pad_input_user = &hook_calls;
    pad_vbl(1);
    CHECK_EQ(hook_calls, 1);
    CHECK_EQ(hook_ports, 1);
    CHECK_EQ(hook_seen[0], 0);              /* before this VBLANK's poll */
    CHECK_EQ(ds2->large_motor, 0x30);
    CHECK_EQ(fb(PAD_AREA0, 3), 0xbf);       /* Cross, in this VBLANK's frame */
    CHECK_EQ(fb(PAD_AREA0, 8 + PS2_DS2_P_CROSS), 0x77);
    pad_vbl(2);
    CHECK_EQ(hook_calls, 3);
    CHECK_EQ(hook_seen[1], 0x30);
    iop_reset();
    CHECK(iop.pad == NULL);
    CHECK(iop.pad_input == hook);           /* kept across the reboot */
    iop.pad_input = NULL;
    sys(4, 0, 0, 0, 0);
}

static const Ps2FuncEntry funcs[] = {
    {F_MAIN, f_main}, {F_SIFH, f_sifh}, {F_MAIN_B, f_main_b}, {F_MAIN_C, f_main_c},
    {F_MAIN_D, f_main_d}, {F_MAIN_E, f_main_e}, {F_MAIN_F, f_main_f}, {F_MAIN_G, f_main_g},
    {F_MAIN_H, f_main_h}, {F_MAIN_I, f_main_i}, {F_MAIN_J, f_main_j}, {F_MAIN_K, f_main_k}, {F_MAIN_L, f_main_l}, {F_MAIN_M, f_main_m}, {F_MAIN_N, f_main_n}, {F_MAIN_G2, f_main_g2}, {F_MAIN_J2, f_main_j2}, {F_MAIN_J3, f_main_j3}, {F_MAIN_J4, f_main_j4}, {F_MAIN_J5, f_main_j5},
};
static uint8_t* ram;
static int run(uint32_t entry) {
    static uint8_t spr[PS2_SPR_SIZE];
    memset(&c, 0, sizeof c);
    memset(&k, 0, sizeof k);
    memset(&iop, 0, sizeof iop);
    memset(ram, 0, PS2_RAM_SIZE);
    c.ram = ram;
    c.spr = spr;
    c.funcs = funcs;
    c.func_count = sizeof funcs / sizeof funcs[0];
    c.fault = on_fault;
    fault_kind = 0;
    nrec = no_rearm = unsafe_lookups = 0;
    k.main_prio = 64;
    k.idle_limit = (uint64_t)PS2_EE_HZ;
    ps2_kernel_install(&c, &k);
    memset(vram, 0, (size_t)PS2_GS_VRAM_WORDS * 4);
    ps2_gs_init(&gs, vram);
    ps2_hw_install(&c, &hw, &gs);
    iop.disc = (Ps2IopDisc){NULL, disc_find, disc_read};
    iop.reboot_cycles = 50000;
    if (!ps2_iop_install(&c, &k, &hw, &iop)) return -1;
    if (setjmp(jb) == 0) ps2_kernel_run(&c, &k, entry);
    ps2_kernel_free(&k);
    return fault_kind;
}

int main(void) {
    ram = calloc(PS2_RAM_SIZE, 1);
    vram = calloc(PS2_GS_VRAM_WORDS, 4);
    if (!ram || !vram) return 2;

    CHECK_EQ(run(F_MAIN), PS2_FAULT_EXIT);
    CHECK(k.interrupts >= 8);
    ps2_iop_free(&iop);

    CHECK_EQ(run(F_MAIN_B), PS2_FAULT_IOP);
    CHECK_EQ(fault_addr, 0x80000006u);
    CHECK_EQ(iop.fault_fno, 0xff);
    ps2_iop_free(&iop);

    CHECK_EQ(run(F_MAIN_C), PS2_FAULT_EXIT);
    ps2_iop_free(&iop);

    CHECK_EQ(run(F_MAIN_D), PS2_FAULT_IOP);
    CHECK_EQ(fault_addr, 0x80000999u);
    ps2_iop_free(&iop);

    CHECK_EQ(run(F_MAIN_E), PS2_FAULT_IOP);
    CHECK_EQ(fault_addr, 0x80000004u);
    ps2_iop_free(&iop);

    CHECK_EQ(run(F_MAIN_F), PS2_FAULT_EXIT);
    ps2_iop_free(&iop);

    CHECK_EQ(run(F_MAIN_G), PS2_FAULT_IOP);
    CHECK_EQ(fault_addr, 0x80000595u);
    CHECK_EQ(iop.fault_fno, 1);
    CHECK(iop.fault_what && strstr(iop.fault_what, "2048"));
    CHECK_EQ(iop.cd_reads, 1);
    ps2_iop_free(&iop);

    static const char* const g2_what[3] = {"sector count", "outside the image", "no disc"};
    for (g2_case = 0; g2_case < 3; ++g2_case) {
        CHECK_EQ(run(F_MAIN_G2), PS2_FAULT_IOP);
        CHECK_EQ(fault_addr, 0x80000595u);
        CHECK(iop.fault_what && strstr(iop.fault_what, g2_what[g2_case]));
        CHECK_EQ(iop.cd_reads, 0);
        ps2_iop_free(&iop);
    }

    CHECK_EQ(run(F_MAIN_H), PS2_FAULT_EXIT);
    ps2_iop_free(&iop);

    CHECK_EQ(run(F_MAIN_I), PS2_FAULT_IOP);
    CHECK_EQ(fault_addr, PS2_CRI_SID);
    ps2_iop_free(&iop);

    for (am_case = 0; am_case <= 4; ++am_case) {
        CHECK_EQ(run(F_MAIN_J), am_case ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (am_case) CHECK_EQ(fault_addr, PS2_AM_SID);
        if (am_case == 1) CHECK_EQ(iop.fault_fno, 2);
        if (am_case == 1) CHECK(strstr(iop.fault_what, "not implemented") != NULL);
        if (am_case == 2) CHECK_EQ(iop.fault_fno, 0x23);
        if (am_case == 2) CHECK(strstr(iop.fault_what, "past the module's table") != NULL);
        if (am_case == 3) CHECK_EQ(iop.fault_fno, 0);
        ps2_iop_free(&iop);
    }

    static const struct { uint32_t fno; const char* what; } bd_fault[7] = {
        {0, NULL}, {0x1a, "buffer number"}, {0x17, "bank number"}, {0x18, "outside SPU2 memory"}, {0x1b, "bank number"}, {0x1e, "not implemented"}, {0x18, "outside SPU2 memory"}};
    for (bd_case = 0; bd_case <= 6; ++bd_case) {
        CHECK_EQ(run(F_MAIN_J2), bd_case ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (bd_case) {
            CHECK_EQ(fault_addr, PS2_AM_SID);
            CHECK_EQ(iop.fault_fno, bd_fault[bd_case].fno);
            CHECK(iop.fault_what && strstr(iop.fault_what, bd_fault[bd_case].what));
        }
        if (bd_case == 3 || bd_case == 6) CHECK_EQ(iop.am->transfers, 0);
        ps2_iop_free(&iop);
    }

    static const struct { uint32_t fno; const char* what; } sq_fault[21] = {
        {0, NULL}, {4, "sequence group"}, {5, "sequence group"}, {0x1e, "not implemented"}, {0x1d, "NULL buffer"},
        {0x21, "NULL buffer"}, {0x14, "MIDI sequence id"}, {0x14, "NULL buffer"}, {0x1f, "NULL buffer"}, {8, "sequence group"}, {8, "NULL buffer"}, {8, "NULL buffer"}, {0x0f, "NULL buffer"},
        {0x0a, "sequence group"}, {0x0a, "sequence group"},
        {9, "sequence group"}, {9, "sequence group"}, {9, "NULL buffer"}, {9, "NULL buffer"},
        {0x11, "MIDI sequence id"}, {0x11, "MIDI sequence id"}};
    for (sq_case = 0; sq_case <= 20; ++sq_case) {
        CHECK_EQ(run(F_MAIN_J3), sq_case ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (sq_case) {
            CHECK_EQ(fault_addr, PS2_AM_SID);
            CHECK_EQ(iop.fault_fno, sq_fault[sq_case].fno);
            CHECK(iop.fault_what && strstr(iop.fault_what, sq_fault[sq_case].what));
            CHECK_EQ(iop.am->sesq_readies + iop.am->sesq_loads, 0);
        }
        ps2_iop_free(&iop);
    }

    for (j4_case = 0; j4_case <= 4; ++j4_case) {
        CHECK_EQ(run(F_MAIN_J4), j4_case ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (j4_case == 1 || j4_case == 2) {
            CHECK_EQ(fault_addr, PS2_AM_SID);
            CHECK_EQ(iop.fault_fno, 7);
            CHECK(iop.fault_what && strstr(iop.fault_what, j4_case == 1 ? "time scale 0" : "sequence group"));
        }
        if (j4_case == 3) CHECK(iop.fault_what && strstr(iop.fault_what, "outside IOP RAM"));
        if (j4_case == 4) {
            CHECK_EQ(fault_addr, PS2_AM_SID);
            CHECK_EQ(iop.fault_fno, 10);
            CHECK(iop.fault_what && strstr(iop.fault_what, "slot past the table"));
        }
        ps2_iop_free(&iop);
    }

    static const struct { uint32_t fno; const char* what; } j5_fault[] = {
        {0, ""}, {0x77, "ninth loop"}, {0x16, "0 BPM"}, {0x12, "MIDI sequence id"}, {0x13, "MIDI sequence id"},
        {0x16, "0 or -1"}, {0x77, "relative tempo 0"}, {0x12, "0 steps"}, {0x13, "MIDI step of 0"}};
    for (j5_case = 0; j5_case <= 8; ++j5_case) {
        CHECK_EQ(run(F_MAIN_J5), j5_case ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (j5_case) {
            CHECK_EQ(fault_addr, PS2_AM_SID);
            CHECK_EQ(iop.fault_fno, j5_fault[j5_case].fno);
            CHECK(iop.fault_what && strstr(iop.fault_what, j5_fault[j5_case].what));
        }
        ps2_iop_free(&iop);
    }

    for (sdr_case = 0; sdr_case <= 6; ++sdr_case) {
        int faults = sdr_case >= 1 && sdr_case <= 3;
        CHECK_EQ(run(F_MAIN_K), faults ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (faults) CHECK_EQ(fault_addr, PS2_SDR_SID);
        if (sdr_case == 1) CHECK_EQ(iop.fault_fno, 0x8010);
        if (sdr_case == 2) CHECK_EQ(iop.fault_fno, 0x8131);
        if (sdr_case == 1 || sdr_case == 2) CHECK(strstr(iop.fault_what, "LIBSD") != NULL);
        ps2_iop_free(&iop);
    }

    for (mc_case = 0; mc_case <= 3; ++mc_case) {
        CHECK_EQ(run(F_MAIN_L), mc_case ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (mc_case) CHECK_EQ(fault_addr, PS2_MC_SID);
        if (mc_case == 1) CHECK_EQ(iop.fault_fno, 0x10);
        if (mc_case == 3) CHECK_EQ(iop.fault_fno, 0xd);
        if (mc_case == 3) CHECK(strstr(iop.fault_what, "unreadable") != NULL);
        ps2_mcard_free(&mc_fx);
        ps2_mcard_free(&mc_blank);
        ps2_iop_free(&iop);
    }

    for (pad_case = 0; pad_case <= 3; ++pad_case) {
        CHECK_EQ(run(F_MAIN_M), pad_case ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (pad_case) CHECK_EQ(fault_addr, PS2_PAD_SID);
        if (pad_case == 1) CHECK_EQ(iop.fault_fno, 0xb);
        if (pad_case == 1) CHECK(strstr(iop.fault_what, "not implemented yet") != NULL);
        if (pad_case == 2) CHECK_EQ(iop.fault_fno, 0xd);
        ps2_iop_free(&iop);
    }

    for (n_case = 0; n_case <= 2; ++n_case) {
        CHECK_EQ(run(F_MAIN_N), n_case == 1 ? PS2_FAULT_IOP : PS2_FAULT_EXIT);
        if (n_case == 1) CHECK_EQ(iop.fault_fno, 0x10);
        ps2_iop_free(&iop);
    }

    printf("iop: %d checks, %d failures\n", checks, failures);
    free(vram);
    free(ram);
    return failures ? 1 : 0;
}
