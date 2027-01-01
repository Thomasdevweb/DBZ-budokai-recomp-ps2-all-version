/* FR : Registres matériels : contrôleur DMA et GIF. */
/* See ps2_hw.h. Register layouts: EE User's Manual (DMAC, GIF chapters). */
#include "runtime/ps2_hw.h"

#include "runtime/ps2_pipe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHCR_DIR 0x001u
#define CHCR_MOD 0x00cu
#define CHCR_ASP 0x030u
#define CHCR_TTE 0x040u
#define CHCR_TIE 0x080u
#define CHCR_STR 0x100u
#define D_STAT_CIS1 (1u << 1)
#define D_STAT_CIS2 (1u << 2)
#define D_STAT_CIS8 (1u << 8)
#define D_STAT_CIS9 (1u << 9)

/* Quadword of guest memory seen by the DMA controller. MADR/TADR bit 31
 * selects the scratchpad; otherwise the address is physical RAM. */
static const uint8_t* dma_qword(Ps2Ctx* c, uint32_t a, uint32_t pc) {
    if (a & 0x80000000u) return c->spr + (a & (PS2_SPR_SIZE - 16u));
    uint32_t p = a & 0x7ffffff0u;
    if (p > PS2_RAM_SIZE - 16u) ps2_fault(c, PS2_FAULT_ADDRESS, pc, a);
    return c->ram + p;
}

/* Destination of a channel: GIF (channel 2) or VIF1 (channel 1). */
static void sink(Ps2Hw* hw, Ps2DmaChan* ch, const uint8_t* q, size_t words) {
    if (hw->pipe) {
        if (ch == &hw->d2) ps2_pipe_gif(hw->pipe, q, 1);
        else if (words == 4) ps2_pipe_vif_qwords(hw->pipe, q, 1);
        else ps2_pipe_vif_tag(hw->pipe, q + 8); /* counts the ignored lower half */
        return;
    }
    if (ch == &hw->d2) ps2_gs_gif(hw->gs, q, 1);
    else ps2_vif1_words(hw->vif1, q + 16 - 4 * words, words);
}

/* Sends qwc quadwords from address a; returns 0 if the runaway limit was hit. */
static int send(Ps2Ctx* c, Ps2Hw* hw, Ps2DmaChan* ch, uint32_t a, uint32_t qwc, uint64_t* budget, uint32_t pc) {
    if (hw->pipe) { /* worker threads: the same quadwords, handed over by runs */
        for (uint32_t i = 0; i < qwc;) {
            if (*budget == 0) { ++hw->unsupported[PS2_HWU_DMA_RUNAWAY]; return 0; }
            uint32_t at = a + 16u * i;
            const uint8_t* q = dma_qword(c, at, pc); /* checks the address as one by one */
            /* quadwords contiguous in host memory up to the end of RAM or of the
             * scratchpad (where the address wraps), at most 1024 at a time */
            uint32_t room = (at & 0x80000000u) ? (PS2_SPR_SIZE - (at & (PS2_SPR_SIZE - 16u))) / 16u
                                               : (PS2_RAM_SIZE - (at & 0x7ffffff0u)) / 16u;
            uint32_t n = qwc - i;
            if (n > room) n = room;
            if (n > 1024u) n = 1024u;
            if (n > *budget) n = (uint32_t)*budget;
            if (ch == &hw->d2) ps2_pipe_gif(hw->pipe, q, n);
            else ps2_pipe_vif_qwords(hw->pipe, q, n);
            *budget -= n;
            hw->dma_qwords += n;
            i += n;
        }
        return 1;
    }
    for (uint32_t i = 0; i < qwc; ++i) {
        if (*budget == 0) { ++hw->unsupported[PS2_HWU_DMA_RUNAWAY]; return 0; }
        --*budget;
        sink(hw, ch, dma_qword(c, a + 16u * i, pc), 4);
        ++hw->dma_qwords;
    }
    return 1;
}

static uint64_t rd64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

/* Source chain mode (EE User's Manual, DMAtag IDs). With CHCR.TTE on the
 * VIF channel, the upper 64 bits of each tag (two VIF codes) are sent
 * before the data. The whole tag quadword goes through the VIF, which
 * ignores its lower half: the stream position (DIRECT alignment) counts it. */
/* Diagnostics (DEC-145, finding the game's drawing code): PS2_DMA_TRACE=addr
 * prints, for the first 300 channel 1 CALL tags to addr, where the tag is,
 * the EE return address of the transfer start and the 16 tags that follow
 * the call's return. FR : trace des balises DMA autour d'un appel donné. */
static uint32_t trace_target, trace_left, trace_tags;
static int trace_init;
static void trace_tag(Ps2Hw* hw, Ps2DmaChan* ch, Ps2Ctx* c, uint32_t tadr, uint32_t id, uint32_t qwc, uint32_t addr) {
    if (!trace_init) {
        trace_init = 1;
        const char* e = getenv("PS2_DMA_TRACE");
        if (e && *e) { trace_target = (uint32_t)strtoul(e, NULL, 16); trace_left = 300; }
    }
    if (!trace_target || ch != &hw->d1) return;
    if (id == 5 && addr == trace_target && trace_left) {
        --trace_left;
        trace_tags = 17;
        fprintf(stderr, "dma-trace: call %08x from tag %08x ra=%08x\n", addr, tadr, (uint32_t)c->gpr[31][0]);
        return;
    }
    if (trace_tags) {
        --trace_tags;
        fprintf(stderr, "dma-trace:   tag %08x id=%u qwc=%u addr=%08x\n", tadr, id, qwc, addr);
    }
}

static void chain(Ps2Ctx* c, Ps2Hw* hw, Ps2DmaChan* ch, uint64_t* budget, uint32_t pc) {
    for (;;) {
        if (*budget == 0) { ++hw->unsupported[PS2_HWU_DMA_RUNAWAY]; return; }
        --*budget;
        const uint8_t* tq = dma_qword(c, ch->tadr, pc);
        uint64_t tag = rd64(tq);
        ++hw->dma_tags;
        uint32_t qwc = (uint32_t)(tag & 0xffff), id = (uint32_t)(tag >> 28) & 7, addr = (uint32_t)(tag >> 32);
        int irq = (int)((tag >> 31) & 1);
        trace_tag(hw, ch, c, ch->tadr, id, qwc, addr);
        ch->chcr = (ch->chcr & 0xffffu) | (uint32_t)(tag & 0xffff0000u); /* CHCR.TAG = tag bits 16..31 */
        if (ch == &hw->d1 && (ch->chcr & CHCR_TTE)) {
            if (hw->vif1 && !hw->pipe) hw->vif1->words_in += 2; /* DMAtag half, ignored by the VIF */
            sink(hw, ch, tq, 2);
        }
        uint32_t data = (id == 0 || id == 3 || id == 4) ? addr : ch->tadr + 16u;
        uint32_t after = data + 16u * qwc;
        if (!send(c, hw, ch, data, qwc, budget, pc)) return;
        ch->madr = after;
        int end = 0;
        switch (id) {
        case 0: end = 1; break;                       /* refe */
        case 1: ch->tadr = after; break;              /* cnt */
        case 2: ch->tadr = addr; break;               /* next */
        case 3: case 4: ch->tadr += 16u; break;       /* ref, refs (no stall control here) */
        case 5: {                                     /* call */
            uint32_t asp = (ch->chcr & CHCR_ASP) >> 4;
            if (asp >= 2) { ++hw->unsupported[PS2_HWU_DMA_STACK]; return; }
            ch->asr[asp] = after;
            ch->chcr = (ch->chcr & ~CHCR_ASP) | ((asp + 1) << 4);
            ch->tadr = addr;
            break;
        }
        case 6: {                                     /* ret */
            uint32_t asp = (ch->chcr & CHCR_ASP) >> 4;
            if (asp == 0) { end = 1; break; }
            ch->tadr = ch->asr[asp - 1];
            ch->chcr = (ch->chcr & ~CHCR_ASP) | ((asp - 1) << 4);
            break;
        }
        default: end = 1; break;                      /* end */
        }
        if (end || (irq && (ch->chcr & CHCR_TIE))) return;
    }
}

/* Channel 1 "to memory", normal mode, with VIF1_STAT.FDR = 1 (DEC-050): the
 * GS local->host data (TRXDIR = 1, ps2_gs_trx_read) is copied to MADR. With
 * the worker threads (DEC-046) both workers are drained first, so the GS has
 * seen every packet sent before (the TRXDIR write among them). If the GS has
 * fewer quadwords than QWC, the transfer stops there (counted). */
void ps2_hw_read_finish(Ps2Hw* hw) {
    if (!hw->read_dst) return;
    const size_t got = ps2_pipe_read_wait(hw->pipe);
    memcpy(hw->read_dst, hw->read_buf, 16u * got);
    if (got < hw->read_qwc) ++hw->unsupported[PS2_HWU_DMA_READ];
    hw->read_qwords += got;
    hw->read_dst = NULL;
}

static void read_gs(Ps2Ctx* c, Ps2Hw* hw, Ps2DmaChan* ch, uint32_t pc) {
    ps2_hw_read_finish(hw);
    ++hw->read_transfers;
    if (hw->pipe && hw->read_late && ch->madr == hw->read_late && ch->qwc && 16u * ch->qwc <= sizeof hw->read_buf &&
        ch->madr <= PS2_RAM_SIZE - 16u * ch->qwc) {
        hw->read_dst = c->ram + ch->madr;
        hw->read_qwc = ch->qwc;
        ps2_pipe_read(hw->pipe, hw->read_buf, ch->qwc);
        ch->madr += 16u * ch->qwc;
        return;
    }
    if (hw->pipe) ps2_pipe_sync(hw->pipe);
    uint32_t i = 0;
    for (; i < ch->qwc; ++i) {
        uint32_t p = (ch->madr + 16u * i) & 0x7ffffff0u;
        if ((ch->madr & 0x80000000u) || p > PS2_RAM_SIZE - 16u) ps2_fault(c, PS2_FAULT_ADDRESS, pc, ch->madr + 16u * i);
        if (ps2_gs_trx_read(hw->gs, c->ram + p, 1) != 1) { ++hw->unsupported[PS2_HWU_DMA_READ]; break; }
    }
    hw->read_qwords += i;
    ch->madr += 16u * i;
}

static void start_dma(Ps2Ctx* c, Ps2Hw* hw, Ps2DmaChan* ch, uint32_t pc) {
    uint64_t budget = hw->max_dma_qwords ? hw->max_dma_qwords : (UINT64_C(1) << 24);
    uint32_t mod = (ch->chcr & CHCR_MOD) >> 2;
    ++hw->dma_transfers;
    if (ch == &hw->d1 && !hw->vif1) {
        ++hw->unsupported[PS2_HWU_DMA_NOVIF];
    } else if (ch == &hw->d1 && !(ch->chcr & CHCR_DIR) && mod == 0 && hw->vif1_fdr) {
        read_gs(c, hw, ch, pc);
    } else if (!(ch->chcr & CHCR_DIR) || mod >= 2) {
        ++hw->unsupported[PS2_HWU_DMA_MODE];
    } else {
        if (ch == &hw->d2 && (ch->chcr & CHCR_TTE)) ++hw->unsupported[PS2_HWU_DMA_TTE];
        if (mod == 0) {
            if (send(c, hw, ch, ch->madr, ch->qwc, &budget, pc)) ch->madr += 16u * ch->qwc;
        } else {
            /* chain: a non-zero QWC is sent first from MADR (to confirm) */
            if (send(c, hw, ch, ch->madr, ch->qwc, &budget, pc)) {
                ch->madr += 16u * ch->qwc;
                ch->qwc = 0;
                chain(c, hw, ch, &budget, pc);
            }
        }
    }
    if (hw->pipe) ps2_pipe_flush(hw->pipe);
    ch->qwc = 0;
    ch->chcr &= ~CHCR_STR;
    hw->d_stat |= ch == &hw->d2 ? D_STAT_CIS2 : D_STAT_CIS1;
}

/* Scratchpad channels 8 (fromSPR, SPR -> RAM) and 9 (toSPR, RAM -> SPR),
 * DEC-047. The direction is fixed by the channel (CHCR.DIR ignored). Normal
 * mode only: QWC quadwords between MADR (physical RAM, bounds-checked) and
 * SADR (scratchpad offset, wraps at 16 KiB). Chain or interleave mode, or a
 * MADR with bit 31 (scratchpad on both sides), copies nothing and is
 * counted. Like channels 1 and 2 the copy is synchronous: the channel reads
 * back as finished and D_STAT.CIS8/CIS9 is set. */
static void spr_copy(Ps2Ctx* c, Ps2Hw* hw, Ps2SprChan* ch, uint32_t pc) {
    int to_spr = ch == &hw->d9;
    for (uint32_t i = 0; i < ch->qwc; ++i) {
        uint32_t p = (ch->madr + 16u * i) & 0x7ffffff0u;
        if (p > PS2_RAM_SIZE - 16u) ps2_fault(c, PS2_FAULT_ADDRESS, pc, ch->madr + 16u * i);
        uint8_t* spr = c->spr + ((ch->sadr + 16u * i) & (PS2_SPR_SIZE - 16u));
        if (to_spr) memcpy(spr, c->ram + p, 16);
        else memcpy(c->ram + p, spr, 16);
    }
    hw->spr_qwords[to_spr] += ch->qwc;
    ch->madr += 16u * ch->qwc;
    ch->sadr = (ch->sadr + 16u * ch->qwc) & (PS2_SPR_SIZE - 16u);
    ch->qwc = 0;
}
/* Source chain of channel 9 (Budokai 2 and 3 gather the reference macroblocks
 * of their videos with it, DEC-187): the tags stay out of the scratchpad
 * (TTE 0). call and ret need the address registers this channel lacks. */
static void spr_chain(Ps2Ctx* c, Ps2Hw* hw, Ps2SprChan* ch, uint32_t pc) {
    spr_copy(c, hw, ch, pc); /* what QWC says first, then the tags */
    for (uint32_t tags = 0;; ++tags) {
        if (tags == 65536u) { ++hw->unsupported[PS2_HWU_DMA_RUNAWAY]; return; }
        uint64_t both = rd64(dma_qword(c, ch->tadr, pc));
        uint32_t tag = (uint32_t)both, addr = (uint32_t)(both >> 32), id = (tag >> 28) & 7u, next = ch->tadr + 16u;
        ch->chcr = (ch->chcr & 0xffffu) | (tag & 0xffff0000u);
        if (id == 5 || id == 6) { ++hw->unsupported[PS2_HWU_DMA_SPR]; return; }
        ch->qwc = tag & 0xffffu;
        ch->madr = id == 0 || id == 3 || id == 4 ? addr : next; /* refe, ref, refs; else the data follows */
        if (ch->madr & 0x80000000u) { ++hw->unsupported[PS2_HWU_DMA_SPR]; return; }
        ch->tadr = id == 1 ? next + 16u * ch->qwc : id == 2 ? addr : next; /* cnt, next */
        spr_copy(c, hw, ch, pc);
        if (id == 0 || id == 7 || ((tag >> 31) && (ch->chcr & CHCR_TIE))) return;
    }
}
static void start_spr(Ps2Ctx* c, Ps2Hw* hw, Ps2SprChan* ch, uint32_t pc) {
    int to_spr = ch == &hw->d9;
    uint32_t mod = (ch->chcr & CHCR_MOD) >> 2;
    ++hw->spr_transfers[to_spr];
    if (to_spr && mod == 1 && !(ch->chcr & CHCR_TTE)) {
        spr_chain(c, hw, ch, pc);
    } else if (mod != 0 || (ch->madr & 0x80000000u)) {
        ++hw->unsupported[PS2_HWU_DMA_SPR];
    } else {
        spr_copy(c, hw, ch, pc);
    }
    ch->qwc = 0;
    ch->chcr &= ~CHCR_STR;
    hw->d_stat |= to_spr ? D_STAT_CIS9 : D_STAT_CIS8;
}

/* A channel starts when STR is set, DMAE is 1 and the controller is not held
 * (D_ENABLEW.CPND); one started during a hold starts at its end. */
#define D_ENABLE_CPND 0x10000u
static int dma_runs(const Ps2Hw* hw) { return (hw->d_ctrl & 1u) && !(hw->d_enable & D_ENABLE_CPND); }
static void dma_release(Ps2Ctx* c, Ps2Hw* hw, uint32_t pc) {
    if (!dma_runs(hw)) return;
    if (hw->d1.chcr & CHCR_STR) start_dma(c, hw, &hw->d1, pc);
    if (hw->d2.chcr & CHCR_STR) start_dma(c, hw, &hw->d2, pc);
    if (hw->d8.chcr & CHCR_STR) start_spr(c, hw, &hw->d8, pc);
    if (hw->d9.chcr & CHCR_STR) start_spr(c, hw, &hw->d9, pc);
    ps2_ipu_run(c, hw, pc);
}

/* IPU registers and FIFOs, DMA channels 3 and 4 */
static int is_ipu(uint32_t phys) {
    return phys - 0x10002000u < 0x1000u || phys - 0x10007000u < 0x1000u || phys - 0x1000b000u < 0x800u;
}

/* VIF1 register write (in order with the queued data when piped). */
static int vif_reg_write(Ps2Hw* hw, uint32_t off, uint32_t v) {
    if (!hw->pipe) return ps2_vif1_reg_write(hw->vif1, off, v);
    if (off != 0x10 && off != 0x20 && off != 0x30) return 0; /* the registers ps2_vif1_reg_write accepts */
    ps2_pipe_vif_reg(hw->pipe, off, v);
    return 1;
}

/* Privileged register write. With the pipe, IMR and the kernel's CSR bits
 * stay on the EE thread; the rest goes to the GS worker in order. */
static void gs_priv_write(Ps2Hw* hw, uint32_t off, uint64_t v) {
    if (!hw->pipe || off == PS2_GSP_IMR) { ps2_gs_priv_write(hw->gs, off, v); return; }
    if (off == PS2_GSP_CSR) hw->gs->csr_sys &= ~((uint32_t)v & 0x1fu);
    ps2_pipe_gs_priv(hw->pipe, off, v);
}

static int hw_store(Ps2Ctx* c, uint32_t phys, uint32_t size, uint64_t v, uint32_t pc) {
    Ps2Hw* hw = (Ps2Hw*)c->hw;
    uint32_t v32 = (uint32_t)v;
    c->deadline = 0; /* a store may complete a DMA or raise a GS event: interrupts checked at the next block */
    if (phys >= PS2_HW_GS_PRIV && phys < PS2_HW_GS_PRIV + 0x2000u) {
        uint32_t off = phys - PS2_HW_GS_PRIV;
        uint32_t base = off & ~15u;
        if (!ps2_gs_priv_valid(base)) return 0;
        if (size == 8 && (off & 15) == 0) {
            gs_priv_write(hw, base, v);
        } else if (size == 4 && (off & 15) == 0) {
            /* 32-bit halves (to confirm on hardware): the low half is kept
             * and the register is written when the high half arrives, or
             * immediately with a zero high half for CSR. */
            hw->priv_lo[base >> 4] = v32;
            if (base == PS2_GSP_CSR) gs_priv_write(hw, base, v32);
        } else if (size == 4 && (off & 15) == 4) {
            gs_priv_write(hw, base, (uint64_t)v32 << 32 | hw->priv_lo[base >> 4]);
        } else {
            ++hw->unsupported[PS2_HWU_ACCESS];
            return 0;
        }
        return 1;
    }
    if (phys == PS2_HW_GIF_FIFO && size == 8) { hw->fifo_lo = v; hw->fifo_half = 1; return 1; }
    if (phys == PS2_HW_GIF_FIFO + 8u && size == 8 && hw->fifo_half) {
        uint8_t q[16];
        for (int i = 0; i < 8; ++i) { q[i] = (uint8_t)(hw->fifo_lo >> (8 * i)); q[8 + i] = (uint8_t)(v >> (8 * i)); }
        hw->fifo_half = 0;
        if (hw->pipe) { ps2_pipe_gif(hw->pipe, q, 1); ps2_pipe_flush(hw->pipe); }
        else ps2_gs_gif(hw->gs, q, 1);
        return 1;
    }
    if (hw->vif1 && phys == PS2_HW_VIF1_FIFO && size == 8) { hw->vif_lo = v; hw->vif_half = 1; return 1; }
    if (hw->vif1 && phys == PS2_HW_VIF1_FIFO + 8u && size == 8 && hw->vif_half) { /* one quadword written by the EE (sq) */
        uint8_t q[16];
        for (int i = 0; i < 8; ++i) { q[i] = (uint8_t)(hw->vif_lo >> (8 * i)); q[8 + i] = (uint8_t)(v >> (8 * i)); }
        hw->vif_half = 0;
        if (hw->pipe) { ps2_pipe_vif_qwords(hw->pipe, q, 1); ps2_pipe_flush(hw->pipe); }
        else ps2_vif1_words(hw->vif1, q, 4);
        return 1;
    }
    if (hw->vif1 && size == 4 && phys == PS2_HW_VIF1_REGS) {
        /* VIF1_STAT: only FDR (bit 23, FIFO direction, 1 = VIF1 -> EE) is
         * writable (EE manual); kept here, on the EE side (DEC-049). The
         * transfer VIF1 -> EE itself is not written: channel 1 "to memory"
         * stays refused (PS2_HWU_DMA_MODE). */
        uint32_t fdr = (v32 >> 23) & 1u;
        if (fdr && !hw->vif1_fdr) ++hw->vif1_fdr_sets;
        hw->vif1_fdr = (uint8_t)fdr;
        ++hw->vif1_stat_writes;
        return 1;
    }
    if (hw->vif1 && size == 4 && phys >= PS2_HW_VIF1_REGS && phys < PS2_HW_VIF1_REGS + 0x180u &&
        vif_reg_write(hw, phys - PS2_HW_VIF1_REGS, v32)) {
        if ((phys - PS2_HW_VIF1_REGS) == 0x10 && (v32 & 1u)) hw->vif_half = 0; /* the FIFO is reset too */
        return 1;
    }
    if (is_ipu(phys) && ps2_ipu_store(c, hw, phys, size, v, pc)) return 1;
    if (size != 4) return hw->prev_store ? hw->prev_store(c, phys, size, v, pc) : 0;
    switch (phys) {
    case PS2_HW_D2_CHCR: case PS2_HW_D1_CHCR: {
        Ps2DmaChan* ch = phys == PS2_HW_D2_CHCR ? &hw->d2 : &hw->d1;
        ch->chcr = v32;
        if ((v32 & CHCR_STR) && dma_runs(hw)) start_dma(c, hw, ch, pc);
        return 1;
    }
    case PS2_HW_D2_MADR: hw->d2.madr = v32 & ~15u; return 1;
    case PS2_HW_D2_QWC: hw->d2.qwc = v32 & 0xffffu; return 1;
    case PS2_HW_D2_TADR: hw->d2.tadr = v32 & ~15u; return 1;
    case PS2_HW_D2_ASR0: hw->d2.asr[0] = v32 & ~15u; return 1;
    case PS2_HW_D2_ASR1: hw->d2.asr[1] = v32 & ~15u; return 1;
    case PS2_HW_D1_MADR: hw->d1.madr = v32 & ~15u; return 1;
    case PS2_HW_D1_QWC: hw->d1.qwc = v32 & 0xffffu; return 1;
    case PS2_HW_D1_TADR: hw->d1.tadr = v32 & ~15u; return 1;
    case PS2_HW_D1_ASR0: hw->d1.asr[0] = v32 & ~15u; return 1;
    case PS2_HW_D1_ASR1: hw->d1.asr[1] = v32 & ~15u; return 1;
    case PS2_HW_D1_SADR: ++hw->d1_sadr_writes; hw->d1_sadr_last = v32; return 1; /* no effect on channel 1 ⚠ */
    case PS2_HW_D2_SADR: ++hw->d2_sadr_writes; hw->d2_sadr_last = v32; return 1; /* no effect on channel 2 ⚠ */
    case PS2_HW_D8_CHCR: case PS2_HW_D9_CHCR: {
        Ps2SprChan* ch = phys == PS2_HW_D8_CHCR ? &hw->d8 : &hw->d9;
        ch->chcr = v32;
        if ((v32 & CHCR_STR) && dma_runs(hw)) start_spr(c, hw, ch, pc);
        return 1;
    }
    case PS2_HW_D8_MADR: hw->d8.madr = v32 & ~15u; return 1;
    case PS2_HW_D8_QWC: hw->d8.qwc = v32 & 0xffffu; return 1;
    case PS2_HW_D8_TADR: hw->d8.tadr = v32 & ~15u; return 1; /* the game's generic DMA routine writes it */
    case PS2_HW_D8_SADR: hw->d8.sadr = v32 & (PS2_SPR_SIZE - 16u); return 1;
    case PS2_HW_D9_MADR: hw->d9.madr = v32 & ~15u; return 1;
    case PS2_HW_D9_QWC: hw->d9.qwc = v32 & 0xffffu; return 1;
    case PS2_HW_D9_TADR: hw->d9.tadr = v32 & ~15u; return 1;
    case PS2_HW_D9_SADR: hw->d9.sadr = v32 & (PS2_SPR_SIZE - 16u); return 1;
    case PS2_HW_D_CTRL: hw->d_ctrl = v32; return 1;
    case PS2_HW_D_STAT: /* bits 0..15: write 1 to clear; bits 16..31: write 1 to toggle the mask */
        hw->d_stat = (hw->d_stat & ~(v32 & 0xffffu)) ^ (v32 & 0xffff0000u);
        return 1;
    case PS2_HW_D_ENABLEW: {
        uint32_t held = hw->d_enable & D_ENABLE_CPND;
        hw->d_enable = v32;
        if (held && !(v32 & D_ENABLE_CPND)) dma_release(c, hw, pc);
        return 1;
    }
    case PS2_HW_D_PCR: hw->d_pcr = v32; return 1;
    case PS2_HW_D_SQWC: hw->d_sqwc = v32; return 1;
    case PS2_HW_GIF_CTRL:
        if (v32 & 1) { /* RST */
            if (hw->pipe) ps2_pipe_gif_reset(hw->pipe);
            else hw->gs->tag_active = 0;
            hw->fifo_half = 0;
        }
        return 1;
    case PS2_HW_GIF_MODE: hw->gif_mode = v32; return 1;
    default:
        return hw->prev_store ? hw->prev_store(c, phys, size, v, pc) : 0;
    }
}

static int hw_load_own(Ps2Ctx* c, uint32_t phys, uint32_t size, uint64_t* v, uint32_t pc) {
    (void)pc;
    Ps2Hw* hw = (Ps2Hw*)c->hw;
    if (phys >= PS2_HW_GS_PRIV && phys < PS2_HW_GS_PRIV + 0x2000u) {
        uint32_t off = phys - PS2_HW_GS_PRIV, base = off & ~15u;
        if (!ps2_gs_priv_valid(base)) return 0;
        uint64_t r = ps2_hw_gs_priv_read(hw, base);
        if (size == 8 && (off & 15) == 0) *v = r;
        else if (size == 4 && (off & 15) == 0) *v = (uint32_t)r;
        else if (size == 4 && (off & 15) == 4) *v = r >> 32;
        else { ++hw->unsupported[PS2_HWU_ACCESS]; return 0; }
        return 1;
    }
    if (is_ipu(phys)) return ps2_ipu_load(c, hw, phys, size, v, pc);
    if (size != 4) return 0;
    if (hw->vif1 && phys >= PS2_HW_VIF1_REGS && phys < PS2_HW_VIF1_REGS + 0x180u) {
        uint32_t r;
        if (hw->pipe) ps2_pipe_sync_vif(hw->pipe);
        if (!ps2_vif1_reg_read(hw->vif1, phys - PS2_HW_VIF1_REGS, &r)) return 0;
        if (phys == PS2_HW_VIF1_REGS) r |= (uint32_t)hw->vif1_fdr << 23; /* STAT.FDR */
        *v = r;
        return 1;
    }
    switch (phys) {
    case PS2_HW_D2_CHCR: *v = hw->d2.chcr; return 1;
    case PS2_HW_D2_MADR: *v = hw->d2.madr; return 1;
    case PS2_HW_D2_QWC: *v = hw->d2.qwc; return 1;
    case PS2_HW_D2_TADR: *v = hw->d2.tadr; return 1;
    case PS2_HW_D2_ASR0: *v = hw->d2.asr[0]; return 1;
    case PS2_HW_D2_ASR1: *v = hw->d2.asr[1]; return 1;
    case PS2_HW_D1_CHCR: *v = hw->d1.chcr; return 1;
    case PS2_HW_D1_MADR: *v = hw->d1.madr; return 1;
    case PS2_HW_D1_QWC: *v = hw->d1.qwc; return 1;
    case PS2_HW_D1_TADR: *v = hw->d1.tadr; return 1;
    case PS2_HW_D1_ASR0: *v = hw->d1.asr[0]; return 1;
    case PS2_HW_D1_ASR1: *v = hw->d1.asr[1]; return 1;
    case PS2_HW_D8_CHCR: *v = hw->d8.chcr; return 1;
    case PS2_HW_D8_MADR: *v = hw->d8.madr; return 1;
    case PS2_HW_D8_QWC: *v = hw->d8.qwc; return 1;
    case PS2_HW_D8_TADR: *v = hw->d8.tadr; return 1;
    case PS2_HW_D8_SADR: *v = hw->d8.sadr; return 1;
    case PS2_HW_D9_CHCR: *v = hw->d9.chcr; return 1;
    case PS2_HW_D9_MADR: *v = hw->d9.madr; return 1;
    case PS2_HW_D9_QWC: *v = hw->d9.qwc; return 1;
    case PS2_HW_D9_TADR: *v = hw->d9.tadr; return 1;
    case PS2_HW_D9_SADR: *v = hw->d9.sadr; return 1;
    case PS2_HW_D_CTRL: *v = hw->d_ctrl; return 1;
    case PS2_HW_D_STAT: *v = hw->d_stat; return 1;
    case PS2_HW_D_ENABLER: *v = hw->d_enable; return 1;
    case PS2_HW_D_PCR: *v = hw->d_pcr; return 1;
    case PS2_HW_D_SQWC: *v = hw->d_sqwc; return 1;
    case PS2_HW_GIF_MODE: *v = hw->gif_mode; return 1;
    case PS2_HW_GIF_STAT: /* idle, FIFO empty: transfers complete synchronously (to confirm) */
        *v = 0;
        return 1;
    default:
        return 0;
    }
}

static int hw_load(Ps2Ctx* c, uint32_t phys, uint32_t size, uint64_t* v, uint32_t pc) {
    Ps2Hw* hw = (Ps2Hw*)c->hw;
    if (hw_load_own(c, phys, size, v, pc)) return 1;
    return hw->prev_load ? hw->prev_load(c, phys, size, v, pc) : 0; /* e.g. INTC registers (ps2_kernel.c) */
}

/* COP2 control registers seen by the EE (cfc2/ctc2), VU1 part only:
 * vi28 FBRST (write: reset/force-break bits have nothing to stop, since VU1
 * runs synchronously; DE1/TE1 kept for D/T bits), vi29 VPU-STAT (VU1 never
 * busy between EE instructions: reads 0). Other registers fault. */
static int cop2_ctrl(Ps2Ctx* c, unsigned reg, int write, uint32_t* v) {
    Ps2Hw* hw = (Ps2Hw*)c->hw;
    if (!hw || !hw->vif1) return 0;
    if (reg == 28) {
        if (write && hw->pipe) ps2_pipe_vu_fbrst(hw->pipe, *v & 0x0f0fu);
        else if (write) hw->vif1->vu->fbrst = *v & 0x0f0fu;
        else *v = 0;
        return 1;
    }
    if (reg == 29) {
        if (!write) *v = 0;
        return 1;
    }
    return 0;
}

void ps2_hw_attach_vif1(Ps2Ctx* c, Ps2Hw* hw, Ps2Vif1* vif1) {
    hw->vif1 = vif1;
    c->cop2_ctrl = cop2_ctrl;
}

void ps2_hw_install(Ps2Ctx* c, Ps2Hw* hw, Ps2Gs* gs) {
    memset(hw, 0, sizeof *hw);
    hw->gs = gs;
    hw->d_enable = 0x1201u; /* value after reset (to confirm) */
    hw->d_ctrl = 1; /* DMAE: enabled by the kernel at boot (to confirm) */
    hw->prev_store = c->io_store;
    hw->prev_load = c->io_load;
    c->hw = hw;
    c->io_store = hw_store;
    c->io_load = hw_load;
}

/* ---- worker threads (ps2_pipe.h) ------------------------------------------- */
int ps2_hw_pipe_start(Ps2Hw* hw) {
    if (hw->pipe) return 1;
    hw->pipe = ps2_pipe_create(hw->gs, hw->vif1);
    hw->gs_sig_by_pos = 0;
    return hw->pipe != NULL;
}

void ps2_hw_pipe_sync(Ps2Hw* hw) {
    if (hw->pipe) ps2_pipe_sync(hw->pipe);
}

void ps2_hw_pipe_stop(Ps2Hw* hw) {
    if (!hw->pipe) return;
    ps2_hw_read_finish(hw);
    ps2_pipe_sync(hw->pipe);
    if (hw->gs_sig_by_pos && hw->gs_sig) /* the synchronous path keeps the bits themselves */
        *hw->gs_sig = (*hw->gs_sig & ~3u) | ps2_pipe_stream_at(hw->pipe, hw->gs_sig_pos);
    hw->gs_sig_by_pos = 0;
    ps2_pipe_destroy(hw->pipe);
    hw->pipe = NULL;
}

uint64_t ps2_hw_gs_priv_read(Ps2Hw* hw, uint32_t off) {
    if (hw->pipe && off == PS2_GSP_CSR) { /* SIGNAL/FINISH: known once the VIF1 worker has relayed everything */
        ps2_pipe_sync_vif(hw->pipe);
        return ps2_gs_csr_value(ps2_pipe_stream_now(hw->pipe), hw->gs->csr_sys, hw->gs->csr_field);
    }
    if (hw->pipe && off != PS2_GSP_IMR && ps2_gs_priv_valid(off)) ps2_pipe_sync(hw->pipe);
    return ps2_gs_priv_read(hw->gs, off);
}

int ps2_hw_gs_irq(Ps2Hw* hw, uint32_t* signalled) {
    Ps2Gs* gs = hw->gs;
    uint32_t unmasked = ~((uint32_t)gs->priv[PS2_GSP_IMR >> 4] >> 8) & 0x1fu;
    hw->gs_sig = signalled;
    if (!hw->pipe) {
        uint32_t cur = gs->csr_events | gs->csr_sys;
        int raise = (cur & unmasked & ~*signalled) != 0;
        *signalled = cur;
        return raise;
    }
    /* Kernel bits: on this thread. SIGNAL/FINISH: only needed while
     * unmasked; otherwise the point of the stream is kept, and the bits of
     * that point are found in the GS worker's log when they are needed. */
    uint32_t sys = gs->csr_sys;
    int raise = (sys & unmasked & ~*signalled & ~3u) != 0;
    if (unmasked & 3u) {
        ps2_pipe_sync_vif(hw->pipe);
        uint32_t prev = hw->gs_sig_by_pos ? ps2_pipe_stream_at(hw->pipe, hw->gs_sig_pos) : (*signalled & 3u);
        uint32_t cur = ps2_pipe_stream_now(hw->pipe);
        raise = raise || (cur & unmasked & ~prev) != 0;
        hw->gs_sig_by_pos = 0;
        *signalled = sys | cur;
    } else {
        hw->gs_sig_pos = ps2_pipe_position(hw->pipe);
        hw->gs_sig_by_pos = 1;
        ps2_pipe_keep(hw->pipe, hw->gs_sig_pos);
        *signalled = (sys & ~3u) | (*signalled & 3u); /* low bits: see gs_sig_pos */
    }
    return raise;
}
