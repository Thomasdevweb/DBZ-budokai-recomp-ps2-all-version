/* Native replacement of VIF1 (phase 5, milestone 5.4, DEC-017).
 *
 * VIF1 receives 32-bit words (VIF codes and their data) from DMA channel 1
 * and acts on VU1 and on the GIF:
 *   - UNPACK -> VU1 data memory; MPG -> VU1 micro memory;
 *   - DIRECT / DIRECTHL -> GIF (PATH2);
 *   - MSCAL / MSCALF / MSCNT -> runs the recompiled microprogram (ps2_vu1.h)
 *     to its end, synchronously;
 *   - STCYCL, OFFSET, BASE, ITOP, STMOD, STMASK, STROW, STCOL, MARK,
 *     MSKPATH3, FLUSH* -> registers (FLUSH* have nothing to wait for).
 * Sources: ps2tek VIF pages (community documentation); points they leave
 * open are listed in docs/technical/VU1_PHASE5.md and counted below when
 * reached instead of being guessed. */
#ifndef PS2_VIF_H
#define PS2_VIF_H

#include "runtime/ps2_vu1.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_VIFU_CMD = 0,     /* undefined VIF command (rest of the transfer ignored) */
    PS2_VIFU_IRQ,         /* interrupt bit set (no interrupt delivered, no stall) */
    PS2_VIFU_UNPACK_FMT,  /* V4-5 or undefined UNPACK format (data skipped) */
    PS2_VIFU_UNPACK_MASK, /* UNPACK with write masking (data written unmasked) */
    PS2_VIFU_UNPACK_MODE, /* UNPACK with STMOD mode 1..3 (no addition done) */
    PS2_VIFU_UNPACK_CYCLE,/* UNPACK with CL != WL (written contiguously) */
    PS2_VIFU_ALIGN,       /* DIRECT data not starting on a quadword boundary */
    PS2_VIFU_FBRST,       /* FBRST force break / stop (FBK, STP): nothing runs asynchronously, ignored */
    PS2_VIFU_COUNT
};

struct Ps2Gs;
typedef struct Ps2Vif1 {
    Ps2Vu* vu;
    struct Ps2Gs* gs;
    /* registers */
    uint32_t cycle, mode, mask, row[4], col[4];
    uint32_t base, ofst, tops, itops, top, itop, dbf, mark;
    uint32_t mskpath3;
    uint32_t err;               /* ERR register (MII, ME0, ME1): stored; no error is ever raised */
    /* command in progress (left == 0: next word is a VIF code) */
    uint32_t code, left, pos;   /* left: data words still expected; pos: words already received */
    uint64_t words_in;          /* words received since reset (for quadword alignment) */
    uint32_t buf[4];
    /* UNPACK in progress */
    uint32_t up_addr, up_count, up_vn, up_bits, up_signed, up_lane;
    uint32_t up_vec[4];
    uint64_t up_acc;
    uint32_t up_nacc;
    /* counters */
    uint64_t commands, unpacked, mpg_insns, direct_qwords, starts;
    uint64_t unsupported[PS2_VIFU_COUNT];
    /* DIRECT output when the GS runs on another host thread (see Ps2Vu.gif_out) */
    size_t (*gif_out)(void* user, const uint8_t* qw, size_t n, int* ended);
    void* gif_user;
} Ps2Vif1;

void ps2_vif1_init(Ps2Vif1* f, Ps2Vu* vu, struct Ps2Gs* gs);
/* Feeds n 32-bit little-endian words. */
void ps2_vif1_words(Ps2Vif1* f, const uint8_t* w, size_t n);
/* Feeds n quadwords: the same result as ps2_vif1_words on each quadword in
 * turn (an undefined command drops the rest of its quadword only), with
 * whole runs of DIRECT, UNPACK V4-32 and MPG data handled in blocks. */
void ps2_vif1_qwords(Ps2Vif1* f, const uint8_t* q, size_t n);

/* Memory-mapped VIF1 registers (EE addresses 0x10003c00 + off, 32-bit).
 * STAT: VPS = 1 while a command waits for data, else 0 (idle); DBF (bit 7);
 * FIFO count 0 (the FIFO is always drained at once). FBRST: RST abandons the
 * command in progress (registers keep their values, to confirm); STC has
 * nothing to cancel; FBK/STP are counted. ERR, MARK: read/write. CYCLE ..
 * TOP, R0..R3, C0..C3: read only. Returns 0 for an offset outside this set
 * (the access then faults). */
int ps2_vif1_reg_read(const Ps2Vif1* f, uint32_t off, uint32_t* v);
int ps2_vif1_reg_write(Ps2Vif1* f, uint32_t off, uint32_t v);
#define PS2_HW_VIF1_REGS 0x10003c00u
#define PS2_HW_VIF1_FIFO 0x10005000u

#ifdef __cplusplus
}
#endif
#endif
