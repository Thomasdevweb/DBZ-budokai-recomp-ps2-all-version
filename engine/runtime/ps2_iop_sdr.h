/* Native IOP side of Sony's SDR driver (SDRDRV.IRX, "SDR driver version
 * 4.0.1"), DEC-022: remote access from the EE to the sound library LIBSD
 * (SPU2). The module is never loaded or executed: its RPC protocol is
 * established by static analysis of the module (read as data; it has no
 * symbol table, the LIBSD functions it calls are named through the symbols
 * of AMSOUND.IRX, which imports the same exports) and of the game's EE
 * library (sceSdRemote), and reimplemented here in C.
 * docs/technical/SDR_PHASE5.md lists the rules. Any command not implemented
 * faults with PS2_FAULT_IOP (function = command) so that the boundary is
 * visible. */
#ifndef PS2_IOP_SDR_H
#define PS2_IOP_SDR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct Ps2Iop;

#define PS2_SDR_SID 0x80000701u /* sceSifRegisterRpc(.., 0x80000701, ..) in the module's main */
#define PS2_SDR_SVRBUF 0x40u    /* the EE library always sends 0x40 bytes; see SDR_PHASE5.md */

typedef struct Ps2IopSdr {
    uint32_t reply;           /* IOP address of the reply area (word 0: result) */
    int32_t main_prio, cb_prio; /* thread priorities: "thpri=MAIN[,CALLBACK]", command 0x8f10 */
    /* diagnostics */
    uint64_t calls, unknown, user_cmds, prio_cmds, cb_threads;
    uint64_t per_cmd[0x18];   /* LIBSD commands 0x8000-0x8170, by (cmd - 0x8000) >> 4 */
} Ps2IopSdr;

/* LoadModule of SDRDRV.IRX with its arguments. Returns 1. */
int ps2_iop_sdr_start(struct Ps2Iop* p, const char* args, uint32_t nargs);
/* RPC call to PS2_SDR_SID; returns the IOP address of the reply. */
uint32_t ps2_iop_sdr_call(struct Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize);

#ifdef __cplusplus
}
#endif
#endif
