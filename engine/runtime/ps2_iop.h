/* Native IOP side of the SIF protocol (DEC-019). No IOP code is read or
 * executed: the program's own SIF library (recompiled EE code) talks to
 * this module through the EE kernel services it uses on the console
 * (sceSifSetDma, sceSifDmaStat, sceSifSetDChain, sceSifSetReg,
 * sceSifGetReg, sceSifStopDma), and this module answers like the IOP
 * would: SIF command packets (INIT_CMD, CHANGE_SADDR, SET_SREG,
 * RESET_CMD) and RPC (BIND, CALL -> END) served by RPC servers written in
 * C (loadfile, IOP heap, cdvdfsv, fileio). Replies are written into EE
 * memory as the SIF0 DMA would, and signalled with DMAC channel 5 (CIS5).
 *
 * IOP memory (2 MiB) is a plain data buffer: transfer destinations, server
 * buffers and the IOP heap. Loading a module (LoadModule) checks that the
 * file exists on the disc and records it; nothing is loaded or executed.
 *
 * Anything without a native implementation (an RPC server, a function, a
 * SIF command, a module service) faults with PS2_FAULT_IOP so that missing
 * services are visible; nothing is guessed. Rules marked "to confirm" are
 * deduced from the documented EE side of the protocol (ps2sdk, used as
 * documentation) and are listed in docs/technical/SIF_PHASE5.md. */
#ifndef PS2_IOP_H
#define PS2_IOP_H

#include "runtime/ps2_hw.h"
#include "runtime/ps2_iop_pad.h"
#include "runtime/ps2_kernel.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Default start of the console clock (DEC-045, user's choice: a fixed date):
 * 2003-01-01 12:00:00, Japan time as the console keeps it ⚠ (project choice) */
#define PS2_IOP_CLOCK_DEFAULT_EPOCH 94737600 /* seconds from 2000-01-01 00:00:00 */

#define PS2_IOP_RAM_SIZE 0x00200000u
#define PS2_IOP_QUEUE 64
#define PS2_IOP_MODULES 64
#define PS2_IOP_HEAP_BLOCKS 256
#define PS2_IOP_BINDS 64

/* SIF registers (EE addresses) and flag bits */
#define PS2_SIF_MSCOM 0x1000f200u
#define PS2_SIF_SMCOM 0x1000f210u
#define PS2_SIF_MSFLG 0x1000f220u
#define PS2_SIF_SMFLG 0x1000f230u
#define PS2_SIF_STAT_SIFINIT 0x10000u
#define PS2_SIF_STAT_CMDINIT 0x20000u
#define PS2_SIF_STAT_BOOTEND 0x40000u
#define PS2_HW_D5_CHCR 0x1000c000u /* SIF0: IOP -> EE */
#define PS2_HW_D6_CHCR 0x1000c400u /* SIF1: EE -> IOP */
#define PS2_HW_D7_CHCR 0x1000c800u /* SIF2 */

/* IOP memory layout chosen by this module (the console's layout is not reproduced) */
#define PS2_IOP_CMD_BUF 0x00010000u    /* SIF command receive buffer (published in SMCOM) */
#define PS2_IOP_STATIC_BASE 0x00012000u /* server descriptors and buffers */
#define PS2_IOP_HEAP_BASE 0x00100000u
#define PS2_IOP_HEAP_END 0x001f0000u

enum Ps2IopUnsupported {
    PS2_IOPU_MODULE_NO_NATIVE = 0, /* module loaded (recorded) whose services have no native implementation */
    PS2_IOPU_RMODE0,               /* RPC call with rmode 0: answered with RPC_END anyway (to confirm) */
    PS2_IOPU_DROPPED,              /* packet sent while the IOP was rebooting (ignored) */
    PS2_IOPU_SIF_CHCR,             /* program started a SIF DMA channel itself (not performed) */
    PS2_IOPU_REG,                  /* SifGetReg/SifSetReg/register access outside the modelled set */
    PS2_IOPU_COUNT
};

struct Ps2Ds2; /* input/ps2_ds2.h */

typedef struct Ps2IopDisc {
    void* user;
    /* "/DIR/NAME.EXT", case-insensitive; 1 if found */
    int (*find)(void* user, const char* path, uint32_t* lsn, uint32_t* size);
    /* 2048-byte sectors; 1 on success */
    int (*read)(void* user, uint32_t lsn, uint32_t count, uint8_t* out);
} Ps2IopDisc;

typedef struct Ps2IopPacket {
    uint64_t due;
    uint32_t size;
    uint8_t data[128];
} Ps2IopPacket;

typedef struct Ps2IopModule {
    char name[32];   /* base name, upper case, no extension ("SIO2MAN") */
    char path[96];   /* as given by the program */
    int32_t id;
    int native;      /* 1: services implemented natively */
} Ps2IopModule;

typedef struct Ps2IopBind {
    uint32_t sid, sd, buf;
} Ps2IopBind;

typedef struct Ps2IopBlock {
    uint32_t addr, size;
} Ps2IopBlock;

typedef struct Ps2Iop {
    /* configuration (before ps2_iop_install; 0 = default) */
    Ps2IopDisc disc;          /* find == NULL: no disc */
    uint64_t reboot_cycles;   /* guest cycles from RESET_CMD to BOOTEND (default 0.1 s, to confirm) */
    /* cdvdfsv diagnostics: S-command calls by function, searches */
    uint64_t cd_scmd[0x40], cd_searches, cd_search_misses;
    /* sceCdReadClock (S-command 1, DEC-045): the console clock is a fixed start
     * date chosen by the user (PS2_IOP_CLOCK_* below; 0 = that default) plus the
     * guest time elapsed, so a run is the same every time and the seconds move. */
    int64_t clock_epoch;      /* seconds since 2000-01-01 00:00:00 of the start date (0: default) */
    uint64_t cd_ncmd[0x40], cd_reads, cd_read_sectors; /* N-commands; sceCdRead calls, sectors read */
    char cd_last_miss[256];

    /* SIF registers */
    uint32_t mscom, smcom, msflg, smflg;
    uint32_t sysreg[32];      /* EE kernel software registers 0x80000000 + i */
    uint32_t sif_chcr[3], sif_madr[3], sif_qwc[3], sif_tadr[3]; /* D5, D6, D7 */

    /* IOP side */
    uint8_t* ram;             /* PS2_IOP_RAM_SIZE bytes, data only */
    int up;                   /* 0 while rebooting */
    uint64_t boot_at;
    char image[96];           /* IOPRP image of the last reboot ("" = none) */
    char loadfile_version[5]; /* from the "PsIIloadfile" tag of the LOADFILE module in that image ("" = unknown) */
    uint32_t ee_pktbuf;       /* EE address of the EE command receive buffer (INIT_CMD / CHANGE_SADDR) */
    uint32_t sregs[32];       /* IOP-side software registers (SET_SREG from the EE) */
    Ps2IopPacket in[PS2_IOP_QUEUE];  /* received, waiting for processing */
    int nin;
    Ps2IopPacket out[PS2_IOP_QUEUE]; /* replies waiting for the EE to arm SIF0 */
    int nout;
    uint32_t next_trid;
    Ps2IopModule modules[PS2_IOP_MODULES];
    int nmodules;
    int32_t next_module_id;
    Ps2IopBind binds[PS2_IOP_BINDS];
    int nbinds;
    uint32_t static_top;
    Ps2IopBlock heap[PS2_IOP_HEAP_BLOCKS]; /* allocated blocks, sorted by address */
    int nheap;

    /* diagnostics */
    uint64_t transfers, transfer_bytes, commands, rpc_binds, rpc_calls, reboots, replies;
    uint64_t unsupported[PS2_IOPU_COUNT];
    uint32_t fault_sid, fault_fno; /* last PS2_FAULT_IOP: server (or command id) and function */
    const char* fault_what;
    uint32_t last_pc;

    struct Ps2IopCri* cri;    /* native CRI ADX driver (ps2_iop_cri.c), NULL until CRI_ADXI.IRX is loaded */
    struct Ps2IopAm* am;      /* native AMSOUND driver (ps2_iop_am.c), NULL until AMSOUND.IRX is loaded */
    struct Ps2IopSdr* sdr;    /* native SDR driver (ps2_iop_sdr.c), NULL until SDRDRV.IRX is loaded */
    struct Ps2IopMc* mc;      /* native memory card server (ps2_iop_mc.c), NULL until MCSERV.IRX is loaded */
    struct Ps2McCard* mcard[2]; /* card in each port (slot 0), set by the host; NULL: no card (not owned) */
    /* called by MCSERV after a request that changed the card in `port`, once no
     * handle is open for writing on it: the host may store the image (NULL: none) */
    void (*mcard_changed)(void* user, int port);
    void* mcard_changed_user;
    Ps2IopMtap mtap;          /* multitap manager, loaded = 0 until MTAPMAN.IRX is (ps2_iop_pad.c) */
    struct Ps2IopPad* pad;    /* native pad driver (ps2_iop_pad.c), NULL until PADMAN.IRX is loaded */
    /* Host input (DEC-027), may be NULL: called at each VBLANK of the pad
     * driver, before its polls, for every port with a DualShock 2 plugged in.
     * It fills d->in and may read d->small_motor / d->large_motor (motor
     * values of the previous VBLANK's poll). Kept across IOP reboots. */
    void (*pad_input)(void* user, int port, struct Ps2Ds2* d);
    void* pad_input_user;
    /* Host sound output (DEC-041), may be NULL: called with the frames the
     * SPU2 core "played" (16-bit, left / right interleaved, 48 kHz), in guest
     * time order. Kept across IOP reboots. */
    void (*audio_out)(void* user, const int16_t* lr, uint32_t frames);
    void* audio_out_user;

    /* internal */
    Ps2Ctx* c;
    Ps2Kernel* k;
    Ps2Hw* hw;
    int (*prev_store)(Ps2Ctx*, uint32_t, uint32_t, uint64_t, uint32_t);
    int (*prev_load)(Ps2Ctx*, uint32_t, uint32_t, uint64_t*, uint32_t);
} Ps2Iop;

/* After ps2_kernel_install and ps2_hw_install: takes over the SIF services
 * of the kernel (extension hooks) and the SIF registers. The IOP starts up
 * (booted by the console before the program), with the built-in servers. */
int ps2_iop_install(Ps2Ctx* c, Ps2Kernel* k, Ps2Hw* hw, Ps2Iop* iop);
void ps2_iop_free(Ps2Iop* iop);

/* For the native module drivers (ps2_iop_cri.c): checked IOP / EE memory,
 * IOP static area, PS2_FAULT_IOP naming a server and a function. */
uint8_t* ps2_iop_mem(Ps2Iop* p, uint32_t iop_addr, uint32_t n);
/* Console clock now (the sceCdReadClock time, DEC-045): sec, min, hour, day,
 * month, year (binary). MCMAN dates its directory entries with it. */
void ps2_iop_clock_now(const Ps2Iop* p, unsigned f[6]);
uint8_t* ps2_iop_ee_mem(Ps2Iop* p, uint32_t ee_addr, uint32_t n);
uint32_t ps2_iop_static(Ps2Iop* p, uint32_t size);
/* IOP heap (shared by SifAllocIopHeap and the native modules' AllocSysMemory):
 * 16-byte aligned block, 0 if no room; free returns 0 if addr is not a block. */
uint32_t ps2_iop_heap_alloc(Ps2Iop* p, uint32_t size);
int ps2_iop_heap_free(Ps2Iop* p, uint32_t addr);
PS2_NORETURN void ps2_iop_fault(Ps2Iop* p, uint32_t sid, uint32_t fno, const char* what);

#ifdef __cplusplus
}
#endif
#endif
