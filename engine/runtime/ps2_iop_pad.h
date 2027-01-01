/* Native IOP side of Sony's pad driver PADMAN.IRX ("padman", version
 * 0x403), DEC-024 and DEC-025. The module is never loaded or executed: its
 * RPC protocol, its per-slot state and its threads are established by static
 * analysis of the module (read as data; it has no symbol table) and of the
 * game's EE library (libpad), and reimplemented here in C. The pad itself is
 * a DualShock 2 description (engine/input/ps2_ds2.h) answering the commands
 * PADMAN sends; the SIO2 hardware is not modelled.
 * docs/technical/PAD_PHASE5.md lists the rules. Any command not implemented
 * faults with PS2_FAULT_IOP (function = command) so that the boundary is
 * visible. */
#ifndef PS2_IOP_PAD_H
#define PS2_IOP_PAD_H

#include <stdint.h>

#include "input/ps2_ds2.h"

#ifdef __cplusplus
extern "C" {
#endif

struct Ps2Iop;

#define PS2_PAD_SID 0x80000100u      /* command server (function 0x76fc) */
#define PS2_PAD_SID_EXT 0x80000101u  /* "Extend Service" server (function 0x792c) */
#define PS2_PAD_SVRBUF 0x80u         /* libpad always sends and receives 0x80 bytes */
#define PS2_PAD_VERSION 0x403u       /* .data 0x8074 */
#define PS2_PAD_CMDS 0x17            /* command codes 0x01-0x16 (jump table .rodata 0x7fb0) */
#define PS2_PAD_PORTS 2
#define PS2_PAD_SLOTS 4
#define PS2_PAD_SLOT_SIZE 0x1c4u     /* per-slot state, kept in IOP memory at the module's offsets */
#define PS2_PAD_PORT_SIZE 0x710u
#define PS2_PAD_FRAME 0x80u          /* frame sent to the EE at each VBLANK (0x340) */

/* pad states (slot +0x17c, frame +0x70) and request states (+0x17e, +0x71) */
enum { PS2_PAD_DISCONN = 0, PS2_PAD_FINDCTP1 = 2, PS2_PAD_BUSY = 5, PS2_PAD_STABLE = 6, PS2_PAD_ERROR = 7 };
enum { PS2_PAD_REQ_COMPLETE = 0, PS2_PAD_REQ_FAILED = 1, PS2_PAD_REQ_BUSY = 2 };

typedef struct Ps2PadSlot {
    uint8_t open;
    uint8_t worker;   /* thread signalled by the current activity (find, set mode, ...), 0 = none */
    uint8_t pc, idx, tries, id; /* that thread's position */
    int32_t poll_errors; /* poll thread: failed transfers since the last good one */
} Ps2PadSlot;

typedef struct Ps2IopPad {
    int32_t flag_8078;        /* .data 0x8078, set by command 0x14 (initial 1, 1 again at init) */
    uint8_t initialised;      /* command 0x10 done: VBLANK thread running */
    uint32_t init_arg;        /* word 4 of command 0x10 */
    uint32_t base;            /* IOP address of the slot states (2 ports x 0x710 bytes) */
    Ps2PadSlot slot[PS2_PAD_PORTS][PS2_PAD_SLOTS];
    Ps2Ds2 ds2[PS2_PAD_PORTS]; /* what is plugged in slot 0 of each port (DEC-025) */
    uint64_t last_vblank;
    /* diagnostics */
    uint64_t calls, invalid, ext_calls, inits, per_cmd[PS2_PAD_CMDS];
    uint64_t vblanks, frames, transfers, failed_transfers, finds;
} Ps2IopPad;

/* LoadModule of PADMAN.IRX with its arguments. Returns 1. A DualShock 2 is
 * plugged in port 0, port 1 is empty (DEC-025). */
int ps2_iop_pad_start(struct Ps2Iop* p, const char* args, uint32_t nargs);
/* RPC call to PS2_PAD_SID or PS2_PAD_SID_EXT; returns the IOP address of the reply. */
uint32_t ps2_iop_pad_call(struct Ps2Iop* p, uint32_t sid, uint32_t fno, uint32_t buf, uint32_t ssize);
/* The driver's VBLANK loop (0x92c), once per VBLANK after scePadInit. */
void ps2_iop_pad_vblank(struct Ps2Iop* p);
/* Multitap manager MTAPMAN.IRX (3.10, Budokai 3): nothing is plugged in it, so
 * every port reports "no multitap". RPC call to PS2_MTAP_SID. */
#define PS2_MTAP_SID 0x80000900u
#define PS2_MTAP_VERSION 0x310u      /* .data 0x1a84 */
typedef struct Ps2IopMtap {
    uint8_t loaded;
    uint8_t open[4];      /* sceMtapPortOpen done (ports 0, 1 and the two of the other SIO2 pair) */
    uint32_t ee;          /* EE address of the state block sent at each VBLANK, 0: none */
    uint32_t count;       /* blocks sent */
} Ps2IopMtap;
void ps2_iop_mtap_start(struct Ps2Iop* p);
uint32_t ps2_iop_mtap_call(struct Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize);
/* IOP address of a slot's state (for tests and diagnostics). */
uint32_t ps2_iop_pad_slot_addr(const struct Ps2Iop* p, int port, int slot);

#ifdef __cplusplus
}
#endif
#endif
