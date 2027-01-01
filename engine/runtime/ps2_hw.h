/* Native replacement of the EE hardware registers used to feed the GS
 * (phase 5, milestone 5.1): DMA channel 2 (GIF, PATH3), the GIF FIFO, the
 * GIF control registers and the GS privileged registers. Milestone 5.4:
 * DMA channel 1 (VIF1, ps2_vif.h) and the COP2 control registers that
 * command VU1 (FBRST vi28, VPU-STAT vi29).
 *
 * A DMA transfer is carried out synchronously when the program sets
 * CHCR.STR: the chain is walked in guest memory (bounds-checked), the
 * quadwords go to the GS data path, and the channel reads back as finished.
 * There is no cycle timing (to confirm per game: code that relies on a
 * transfer still running would behave differently).
 *
 * Milestone 5.32: scratchpad DMA channels 8 (fromSPR) and 9 (toSPR), normal
 * mode, as copies between RAM and the 16 KiB scratchpad (DEC-047).
 *
 * Install after ps2_kernel_install: the previous io_store hook (debug
 * serial port) is kept and called for addresses not handled here. */
#ifndef PS2_HW_H
#define PS2_HW_H

#include "graphics/ps2_gs.h"
#include "runtime/ps2_runtime.h"
#include "runtime/ps2_ipu.h"
#include "runtime/ps2_vif.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_HWU_ACCESS = 0,  /* access of a size not supported for this register */
    PS2_HWU_DMA_MODE,    /* interleave mode, or direction "to memory", on channel 1 or 2 */
    PS2_HWU_DMA_TTE,     /* CHCR.TTE set on the GIF channel (ignored) */
    PS2_HWU_DMA_NOVIF,   /* channel 1 started without a VIF1 attached (nothing sent) */
    PS2_HWU_DMA_STACK,   /* call tag with a full address stack (transfer stopped) */
    PS2_HWU_DMA_RUNAWAY, /* more than max_dma_qwords in one transfer (stopped) */
    PS2_HWU_DMA_SPR,     /* channel 8/9 started in chain or interleave mode, or with MADR bit 31 (nothing copied) */
    PS2_HWU_DMA_READ,    /* channel 1 "to memory" asking more quadwords than the GS read gives (transfer stopped) */
    PS2_HWU_COUNT
};

typedef struct Ps2DmaChan {
    uint32_t chcr, madr, qwc, tadr, asr[2];
} Ps2DmaChan;

/* Scratchpad channel: 8 copies SPR -> RAM, 9 copies RAM -> SPR. SADR is the
 * offset in the scratchpad (quadword-aligned, wraps at 16 KiB). */
typedef struct Ps2SprChan {
    uint32_t chcr, madr, qwc, tadr, sadr;
} Ps2SprChan;

typedef struct Ps2Hw {
    Ps2Gs* gs;
    Ps2Vif1* vif1;  /* may be NULL (no VU1 in the program) */
    /* DMA channel 2 (GIF) and 1 (VIF1) */
    Ps2DmaChan d2, d1;
    /* DMA controller */
    uint32_t d_ctrl, d_stat, d_pcr, d_sqwc;
    uint32_t d_enable; /* D_ENABLER/W (DEC-187): transfers here finish as they start, so a hold only
                        * delays the channels started while it lasts */
    /* GIF */
    uint32_t gif_mode;
    uint64_t fifo_lo;      /* low half of a quadword written to the GIF FIFO */
    int fifo_half;
    uint64_t vif_lo;       /* low half of a quadword written to the VIF1 FIFO */
    int vif_half;
    uint32_t priv_lo[0x110]; /* low half of a 32-bit GS privileged register write pair */
    /* limits and diagnostics */
    uint64_t max_dma_qwords; /* 0 = 1 << 24 */
    uint64_t dma_transfers, dma_qwords, dma_tags;
    uint64_t unsupported[PS2_HWU_COUNT];
    /* +0x80 of channel 1 (0x10009080): SADR exists only on the scratchpad
     * channels 8 and 9; the game's generic DMA queue (0x14f4c0) writes it for
     * every channel. Writes are accepted without effect on the transfer and
     * counted; reads fault (value not documented) ⚠ (ISSUE-051, DEC-026).
     * Channel 2 (0x1000a080) the same: first written by the same routine
     * after Piccolo beats Nappa (ISSUE-101). */
    uint64_t d1_sadr_writes, d2_sadr_writes;
    uint32_t d1_sadr_last, d2_sadr_last;
    /* VIF1_STAT.FDR (bit 23), the direction of the VIF1 FIFO (DEC-049) */
    uint8_t vif1_fdr;
    uint64_t vif1_stat_writes, vif1_fdr_sets;
    /* channel 1 "to memory" (VIF1 FIFO VIF1 -> EE, FDR = 1): GS local->host
     * data copied to RAM (DEC-050) */
    uint64_t read_transfers, read_qwords;
    /* DEC-165: a read to this address (0: none) of at most 8 quadwords may
     * land later, with worker threads: the program is known not to look at
     * it before a point that calls ps2_hw_read_finish. */
    uint32_t read_late;
    uint8_t* read_dst; /* RAM of the read under way, or NULL */
    uint32_t read_qwc;
    uint8_t read_buf[16 * 8];
    /* DMA channels 8 (fromSPR) and 9 (toSPR) */
    Ps2SprChan d8, d9;
    uint64_t spr_transfers[2], spr_qwords[2]; /* [0] channel 8, [1] channel 9 */
    int (*prev_store)(Ps2Ctx*, uint32_t, uint32_t, uint64_t, uint32_t);
    int (*prev_load)(Ps2Ctx*, uint32_t, uint32_t, uint64_t*, uint32_t);
    Ps2Ipu ipu;    /* video decoder and DMA channels 3 and 4 (DEC-187) */
    uint32_t intc; /* INTC causes raised, taken by the kernel */
    /* VIF1/VU1 and GS on host worker threads (ps2_pipe.h), NULL: synchronous */
    struct Ps2Pipe* pipe;
    int gs_sig_by_pos;       /* signalled SIGNAL/FINISH bits: those at gs_sig_pos */
    uint64_t gs_sig_pos;
    uint32_t* gs_sig;        /* last signalled set given to ps2_hw_gs_irq */
} Ps2Hw;

#define PS2_HW_D1_CHCR 0x10009000u
#define PS2_HW_D1_MADR 0x10009010u
#define PS2_HW_D1_QWC 0x10009020u
#define PS2_HW_D1_TADR 0x10009030u
#define PS2_HW_D1_ASR0 0x10009040u
#define PS2_HW_D1_ASR1 0x10009050u
#define PS2_HW_D1_SADR 0x10009080u /* not a register of channel 1, see d1_sadr_writes */
#define PS2_HW_D2_CHCR 0x1000a000u
#define PS2_HW_D2_MADR 0x1000a010u
#define PS2_HW_D2_QWC 0x1000a020u
#define PS2_HW_D2_TADR 0x1000a030u
#define PS2_HW_D2_ASR0 0x1000a040u
#define PS2_HW_D2_ASR1 0x1000a050u
#define PS2_HW_D2_SADR 0x1000a080u /* not a register of channel 2, see d2_sadr_writes */
#define PS2_HW_D8_CHCR 0x1000d000u
#define PS2_HW_D8_MADR 0x1000d010u
#define PS2_HW_D8_QWC 0x1000d020u
#define PS2_HW_D8_TADR 0x1000d030u /* not used by channel 8 (no source chain); kept as written ⚠ */
#define PS2_HW_D8_SADR 0x1000d080u
#define PS2_HW_D9_CHCR 0x1000d400u
#define PS2_HW_D9_MADR 0x1000d410u
#define PS2_HW_D9_QWC 0x1000d420u
#define PS2_HW_D9_TADR 0x1000d430u
#define PS2_HW_D9_SADR 0x1000d480u
#define PS2_HW_D_CTRL 0x1000e000u
#define PS2_HW_D_STAT 0x1000e010u
#define PS2_HW_D_PCR 0x1000e020u
#define PS2_HW_D_SQWC 0x1000e030u
#define PS2_HW_D_ENABLER 0x1000f520u /* read side of the DMA hold; bit 16 (CPND) = every channel held */
#define PS2_HW_D_ENABLEW 0x1000f590u /* write side */
#define PS2_HW_GIF_CTRL 0x10003000u
#define PS2_HW_GIF_MODE 0x10003010u
#define PS2_HW_GIF_STAT 0x10003020u
#define PS2_HW_GIF_FIFO 0x10006000u
#define PS2_HW_GS_PRIV 0x12000000u

/* Initialises hw around an initialised GS and hooks it into c. */
void ps2_hw_install(Ps2Ctx* c, Ps2Hw* hw, Ps2Gs* gs);
/* Connects VIF1 (and through it VU1) to DMA channel 1 and to cfc2/ctc2. */
void ps2_hw_attach_vif1(Ps2Ctx* c, Ps2Hw* hw, Ps2Vif1* vif1);

/* Moves VIF1/VU1 and the GS to host worker threads (ps2_pipe.h). After the
 * renderer is attached. Returns 0 (still synchronous) on failure. */
int ps2_hw_pipe_start(Ps2Hw* hw);
/* Finishes the queued work and returns to the synchronous path. */
void ps2_hw_pipe_stop(Ps2Hw* hw);
/* Waits for the queued work (the GS state may then be read). */
void ps2_hw_pipe_sync(Ps2Hw* hw);

/* GS privileged register read as the EE sees it (waits for the queued
 * work when the value depends on it). */
/* The data of a late read (read_late) are in RAM when it returns. */
void ps2_hw_read_finish(Ps2Hw* hw);
uint64_t ps2_hw_gs_priv_read(Ps2Hw* hw, uint32_t off);
/* GS interrupt edge: non-zero when a CSR event not masked by IMR was not
 * set at the previous call; *signalled holds the events of that call. */
int ps2_hw_gs_irq(Ps2Hw* hw, uint32_t* signalled);

#ifdef __cplusplus
}
#endif
#endif
