/* Native IOP side of the CRI ADX sound driver (CRI_ADXI.IRX, "CRI ADX
 * Driver Ver.7.71"), DEC-020. The module is never loaded or executed: its
 * protocol was established by static analysis of the module (read as data,
 * with its symbol table) and of the game's EE library, and is reimplemented
 * here in C. docs/technical/CRI_ADX_PHASE5.md lists the rules.
 *
 * The EE side (ADX decoding, recompiled game code) talks to the driver
 * through one RPC server (DTX, 0x7d000000) and through DTX channels: shared
 * work buffers exchanged in ping-pong by SIF DMA, one exchange per IOP
 * VBLANK.
 *   - SJRMT (functions 0x420-0x42a): stream joints (SJ) in IOP memory:
 *     ring buffers (SJRBF), memory sources (SJMEM), chained chunks (SJUNI).
 *   - SJX (0x400-0x403, DTX channel 0): chunks of IOP SJs handed to the EE
 *     and given back.
 *   - IOPRNA (0x408-0x40a, DTX channel 1): sound outputs (PSM) reading PCM
 *     from SJs, controlled by commands (start, stop, volume...).
 *   - PSM (DEC-041): the sound output itself, as the module builds it:
 *     per channel a slot (PSMSLT) copies the PCM of the game's SJ into a
 *     0x400-byte ring (RCV), a mixer (PSMMIX) mixes 256-sample blocks of the
 *     slots into the 0x1000-byte block-transfer buffer of the SPU2 core
 *     (PSMOUT: 8 blocks of 512 bytes, left / right alternating, 48 kHz). The
 *     SPU2 is not reproduced: every half buffer (512 samples, timed by the
 *     guest clock) the half just "played" is handed to the host
 *     (Ps2Iop.audio_out) and the module's interrupt work is done.
 * Anything not implemented (sampling rates other than 48 kHz) faults with
 * PS2_FAULT_IOP so that the boundary is visible. */
#ifndef PS2_IOP_CRI_H
#define PS2_IOP_CRI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct Ps2Iop;

#define PS2_CRI_SID 0x7d000000u /* dtx_rpc_id, driver 7.71 (Budokai 1) */
#define PS2_CRI_SID8 0x90000200u /* dtx_rpc_id, drivers 8.92 and 9.19 (Budokai 2 and 3, DEC-187) */
#define PS2_CRI_SVRBUF 0x100u   /* dtx_svrbuf */
#define PS2_CRI_DTX 8
#define PS2_CRI_SJX 32
#define PS2_CRI_RNA7 8            /* ioprna_obj of 7.71 */
#define PS2_CRI_RNA 16            /* ioprna_obj from 8.92 on */
#define PS2_CRI_RBF 256
#define PS2_CRI_MEM 32
#define PS2_CRI_UNI 64
#define PS2_CRI_RATE 48000          /* PSMOUT output rate (RCV_SetOutSfreq, PSM_Create) */
#define PS2_CRI_BLOCK 256           /* samples per 512-byte block (PSMOUT, PSMMIX) */
#define PS2_CRI_BLOCKS 8            /* psm_create_core: 0x1000-byte buffer = 8 blocks */
#define PS2_CRI_HALF (PS2_CRI_BLOCKS / 2 / 2 * PS2_CRI_BLOCK) /* samples per channel in half a buffer: 512 */
#define PS2_CRI_SLOT_RING 0x400u    /* PSMTBF buffer of each PSM channel: SJRBF of 0x400 bytes */
#define PS2_CRI_TAPS 32             /* PSMMIX inputs */

enum Ps2CriSjKind { PS2_CRI_SJ_FREE = 0, PS2_CRI_SJ_RBF, PS2_CRI_SJ_MEM, PS2_CRI_SJ_UNI };

typedef struct Ps2CriSj {
    uint8_t kind;
    uint32_t buf, size, xtr;    /* IOP addresses / bytes */
    int32_t data, room;         /* RBF: bytes in line 1 / line 0. MEM: data = bytes left */
    int32_t pos_room, pos_data; /* RBF: offsets of line 0 / line 1. MEM: pos_data = read offset */
    /* UNI: chunk lists; nodes {next, unused, ptr, len} of 16 bytes live in the
     * work buffer in IOP memory (buf), as in the module */
    uint8_t mode;               /* 1: contiguous chunks merged, large chunks split */
    int32_t nodes;
    uint32_t free_head, line_head[4];
} Ps2CriSj;

typedef struct Ps2CriDtx {
    uint8_t used, waiting;      /* waiting: the IOP has sent its buffer and waits for the EE's */
    uint8_t cb;                 /* callbacks: 0 none, 1 SJX, 2 IOPRNA (cleared by destroy) */
    int32_t seq;
    uint32_t eewk, iopwk, wklen;
} Ps2CriDtx;

typedef struct Ps2CriSjx {
    uint8_t used;
    uint16_t tag;               /* set by reset (0x402), echoed in every record */
    uint32_t sj, ee_obj, ee_id; /* SJ handle, request words 0 and 3 */
    int32_t line;               /* line whose chunks are handed to the EE */
} Ps2CriSjx;

/* RCV object of one PSMSLT slot (rate conversion to 48 kHz), the fields the
 * conversions use: +0x14 pending, +0x18 previous sample, +0x2c / +0x30 totals,
 * +0x3c ratio. Zero at PSM_Create (RCV_Destroy clears the object). */
typedef struct Ps2CriRcv {
    int32_t ratio;              /* output samples per input sample (copy 1, twofold 2) */
    int32_t pending;            /* twofold: an interpolated sample is owed to the output */
    int32_t prev;               /* last input sample (sign-extended) */
    uint32_t total_in, total_out;
} Ps2CriRcv;

typedef struct Ps2CriRna {
    uint8_t used, discard;
    int32_t nch, core;
    uint32_t sj[2];
    uint32_t slot_sj[2];        /* per channel: SJRBF (0x400 bytes) written by the slot, read by the mixer */
    uint8_t slot_on[2];         /* PSMSLT started (RCV running) */
    Ps2CriRcv rcv[2];
    int32_t tap[2];             /* mixer input of each channel, -1 none */
    int32_t started, sfreq, numchan;
    int32_t vol[2];             /* as given to PSM_SetVol (+0x38) */
    int32_t pan[2];             /* from 8.92 on, -15 (left) .. 15 (right), 0 at creation (+0x40) */
    uint64_t in_bytes;          /* PCM taken from the game's SJs */
} Ps2CriRna;

/* PSMOUT + PSMMIX of the core spucore (psm_create_core, PSM_Init). The other
 * core's output is created by the module but never started, so it never
 * mixes: not kept. */
typedef struct Ps2CriPsm {
    int16_t buf[PS2_CRI_BLOCKS * PS2_CRI_BLOCK]; /* block-transfer buffer (module memory, not IOP RAM here) */
    /* the two output SJUNIs (mode 0, 512-byte chunks): FIFO of block numbers,
     * line 0 free and line 1 data, per side (0 left, 1 right) */
    uint8_t q[2][2][PS2_CRI_BLOCKS / 2];
    uint8_t qn[2][2];
    int32_t side;               /* half being transferred (sceSdBlockTransStatus >> 24) */
    uint32_t tap_sj[PS2_CRI_TAPS];  /* SJ of each mixer input, 0 free */
    int32_t tap_vol[PS2_CRI_TAPS][2]; /* 0..255 per output */
    uint64_t next_half;         /* guest clock of the next half-buffer interrupt */
    uint64_t period;            /* guest cycles per half buffer */
    /* diagnostics */
    uint64_t halves, mixed_blocks, nonzero_frames;
    int32_t peak;
} Ps2CriPsm;

typedef struct Ps2IopCri {
    uint32_t base;              /* IOP area whose addresses serve as object handles */
    int32_t version;            /* major version of the disc's driver: 7, 8 or 9 */
    int32_t rna_max;            /* IOPRNA objects of that version */
    int32_t thpri, spucore;     /* module arguments "thpri=" and "spucore=" */
    Ps2CriDtx dtx[PS2_CRI_DTX];
    Ps2CriSjx sjx[PS2_CRI_SJX];
    Ps2CriRna rna[PS2_CRI_RNA];
    Ps2CriPsm psm;
    uint32_t slot_ring;         /* IOP area: PS2_CRI_RNA x 2 rings of PS2_CRI_SLOT_RING bytes */
    Ps2CriSj rbf[PS2_CRI_RBF];
    Ps2CriSj mem[PS2_CRI_MEM];
    Ps2CriSj uni[PS2_CRI_UNI];
    uint64_t last_vblank;
    /* diagnostics */
    uint64_t calls, ticks, to_ee, from_ee, records_in, records_out, ignored_calls, sj_errors;
} Ps2IopCri;

/* LoadModule of CRI_ADXI.IRX: module start with its arguments
 * ("arg\0arg\0...", nargs bytes). Returns 1. */
int ps2_iop_cri_start(struct Ps2Iop* p, const char* args, uint32_t nargs);
/* The same for a driver of another major version (8, 9: the differences used
 * here are listed in docs/technical/CRI_ADX_PHASE5.md). */
int ps2_iop_cri_start_version(struct Ps2Iop* p, const char* args, uint32_t nargs, int32_t version);
/* Major version in the image of CRI_ADXI.IRX ("CRI ADX Driver Ver.N."), 7 if not found. */
int32_t ps2_iop_cri_version(const uint8_t* irx, uint32_t size);
/* RPC server number of the driver started. */
uint32_t ps2_iop_cri_sid(const struct Ps2Iop* p);
/* RPC call to PS2_CRI_SID; returns the IOP address of the reply (the server buffer). */
uint32_t ps2_iop_cri_call(struct Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize);
/* One pass of the driver's main loop (once per VBLANK). */
void ps2_iop_cri_tick(struct Ps2Iop* p);
/* The PSM half-buffer interrupts due by the guest clock (also done by
 * ps2_iop_cri_call and ps2_iop_cri_tick). */
void ps2_iop_cri_audio(struct Ps2Iop* p);

#ifdef __cplusplus
}
#endif
/* rcv_twofold of CRI_ADXI (24 -> 48 kHz) on little-endian 16-bit samples:
 * takes at most *nin samples from src, writes at most *nout to dst, and sets
 * both to what it took and wrote. Returns 0 where the module would run past
 * its buffers (no input). Used by the PSM slots; exposed for the tests. */
int ps2_iop_cri_rcv_twofold(Ps2CriRcv* v, const uint8_t* src, int32_t* nin, uint8_t* dst, int32_t* nout);

#endif
