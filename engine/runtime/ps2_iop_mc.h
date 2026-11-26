/* Native IOP side of Sony's memory card server MCSERV.IRX (over MCMAN.IRX),
 * DEC-023. The modules are never loaded or executed: the RPC protocol is
 * established by static analysis of the modules (read as data; they have no
 * symbol table) and of the game's EE library (libmc), and reimplemented here
 * in C. docs/technical/MC_PHASE5.md lists the rules. Any function not
 * implemented faults with PS2_FAULT_IOP so that the boundary is visible. */
#ifndef PS2_IOP_MC_H
#define PS2_IOP_MC_H

#include <stdint.h>

#include "runtime/ps2_mcard.h"

#ifdef __cplusplus
extern "C" {
#endif

struct Ps2Iop;

#define PS2_MC_SID 0x80000400u   /* sceSifRegisterRpc(.., 0x80000400, ..) in the module's main */
#define PS2_MC_SVRBUF 0x428u     /* server buffer (bss 0x32a0-0x36c8 of MCSERV.IRX) */
#define PS2_MC_SERV_VERSION 0x20fu /* MCSERV .data 0x1284 */
#define PS2_MC_MAN_VERSION 0x220u  /* MCMAN .data 0x10e08 (module info returned by its export 42) */

#define PS2_MC_RES_NO_CARD -11  /* MCMAN 0xa690: the PS1 probe fails 5 times (no card) */
#define PS2_MC_INFO_SIZE 0xc0u  /* block sent to the EE by function 1 */

typedef struct Ps2IopMc {
    uint32_t reply;           /* IOP address of the reply area */
    /* MCMAN's state of the card in each port (slot 0): type (+0x00 of its
     * table, 0 none / 2 PS2), cardform (+0x10: 0 not probed, 1 formatted,
     * -1 unformatted), and what it keeps of a valid superblock */
    struct Ps2McPort {
        uint8_t type;
        int8_t form;
        Ps2McInfo info;
        const struct Ps2McCard* card; /* image probed: another one is a new card (0x351c sees a changed card) */
    } port[2];
    uint64_t detects, infos;
    Ps2McDirSearch dir;        /* sceMcGetDir listing in progress (MCMAN globals, one for the module) */
    uint64_t getdirs, getdir_entries; /* sceMcGetDir calls, entries sent to the EE */
    Ps2McFile fh[PS2_MC_FILES]; /* MCMAN's file handles (module-wide) */
    uint8_t buf[0x2000];       /* MCSERV's module buffer (bss 0x12a0): staging of reads, writes, chdir */
    uint64_t opens, writes, written_bytes, reads, read_bytes; /* diagnostics */
    /* diagnostics */
    uint64_t calls, port_checks, unknown, per_fno[0x100];
} Ps2IopMc;

/* LoadModule of MCSERV.IRX. Returns 1. */
int ps2_iop_mc_start(struct Ps2Iop* p);
/* RPC call to PS2_MC_SID; returns the IOP address of the reply. */
uint32_t ps2_iop_mc_call(struct Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize);

#ifdef __cplusplus
}
#endif
#endif
