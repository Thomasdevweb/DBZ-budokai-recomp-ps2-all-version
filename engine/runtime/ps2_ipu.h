/* FR : Décodeur vidéo (IPU) : commandes MPEG exécutées nativement en C. */
/* Native side of the EE's image processing unit (DEC-187): the games hand it
 * MPEG-1 macroblocks (Sofdec and libmpeg videos) through registers, two FIFOs
 * and DMA channels 3 (to memory) and 4 (from memory). Each command is run to
 * its end when it is written; it stays "busy" only while input is missing or
 * output cannot leave. Rules: docs/technical/IPU_PHASE5.md, from the EE
 * User's Manual (IPU chapter) and ISO/IEC 11172-2.
 * Not implemented, faults: PACK, MPEG-2 intra VLC table (IVF). */
#ifndef PS2_IPU_H
#define PS2_IPU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct Ps2Ctx;
struct Ps2Hw;

#define PS2_IPU_CMD 0x10002000u
#define PS2_IPU_CTRL 0x10002010u
#define PS2_IPU_BP 0x10002020u
#define PS2_IPU_TOP 0x10002030u
#define PS2_IPU_FIFO_OUT 0x10007000u
#define PS2_IPU_FIFO_IN 0x10007010u
#define PS2_IPU_D3 0x1000b000u /* CHCR; MADR +0x10, QWC +0x20 */
#define PS2_IPU_D4 0x1000b400u /* CHCR; MADR +0x10, QWC +0x20, TADR +0x30 */
#define PS2_IPU_IN_QW 10       /* input FIFO (8) and internal buffer (2) */
#define PS2_IPU_OUT_QW 72      /* one RGB32 macroblock and the output FIFO */

typedef struct Ps2Ipu {
    uint32_t ctrl;          /* writable bits, ECD (14), SCD (15) and CBP (13-8) */
    uint32_t cmd, data;     /* command written; result of VDEC and FDEC */
    int busy, step;         /* command under way and where it stopped */
    uint8_t in[16 * PS2_IPU_IN_QW + 8];
    int in_qw, bp;          /* quadwords held; bit position in the first one (0..127) */
    int skip;               /* bits still to skip (FB) */
    uint8_t out[16 * PS2_IPU_OUT_QW];
    int out_qw;
    uint64_t half[2];       /* low halves of quadwords written to / read from the FIFOs */
    /* decoder */
    uint8_t iq[2][64];      /* intra, non-intra, natural order */
    uint8_t vq[32];
    uint32_t th0, th1;
    int32_t dc[3];
    int32_t quant, intra, cbp, dt, blk, n, left; /* scale; macroblock; block; coefficient; macroblocks or bytes left */
    int16_t mb[384];        /* Y 16x16, Cb 8x8, Cr 8x8 */
    int16_t co[64];
    uint8_t raw[384];
    /* DMA channels */
    uint32_t chcr3, madr3, qwc3, chcr4, madr4, qwc4, tadr4;
    /* diagnostics */
    uint64_t cmds[16], macroblocks, errors, qw_in, qw_out;
} Ps2Ipu;

/* Register access (32 or 64 bits); 0 if the address is not one of the IPU's. */
int ps2_ipu_store(struct Ps2Ctx* c, struct Ps2Hw* hw, uint32_t phys, uint32_t size, uint64_t v, uint32_t pc);
int ps2_ipu_load(struct Ps2Ctx* c, struct Ps2Hw* hw, uint32_t phys, uint32_t size, uint64_t* v, uint32_t pc);
/* Goes on as far as the data allows (channel started, end of a DMA hold). */
void ps2_ipu_run(struct Ps2Ctx* c, struct Ps2Hw* hw, uint32_t pc);

#ifdef __cplusplus
}
#endif
#endif
