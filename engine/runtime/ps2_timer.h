/* EE timers 0-3 (0x10000000 + n * 0x800), reimplemented natively from the
 * guest clock (DEC-030, docs/technical/TIMER_PHASE5.md). Register layout
 * from ps2tek: COUNT +0x00, MODE +0x10, COMP +0x20 (16 bits each), HOLD
 * +0x30 (timers 0 and 1). The counter is not ticked: its value is derived
 * on access from the clock (no drift, no cost while nobody reads it).
 *
 * Implemented: clock select (bus clock = EE / 2, / 16, / 256, H-BLANK),
 * count enable (bit 7), clear on compare (bit 6), COUNT / MODE / COMP
 * writes, 32-bit accesses, compare and overflow interrupts (bits 8, 9,
 * DEC-187: the event sets its flag, bit 10 or 11, and raises INTC cause
 * 9 + n when the flag was clear). Not implemented, refused (the access
 * faults and is counted by reason): gate (bit 2), HOLD, other access sizes.
 * The flag of an event whose interrupt is off reads 0 and the read is
 * counted as uncertain (PS2_TIMU_FLAG_READ), since ps2tek does not say
 * whether it is set then. */
#ifndef PS2_TIMER_H
#define PS2_TIMER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_TIMER_BASE 0x10000000u
#define PS2_TIMER_END  0x10002000u /* timers 0-3, 0x800 apart */

enum {
    PS2_TIM_CLKS = 3u << 0,  /* 0 bus, 1 bus/16, 2 bus/256, 3 H-BLANK */
    PS2_TIM_GATE = 1u << 2,
    PS2_TIM_GATS = 1u << 3,
    PS2_TIM_GATM = 3u << 4,
    PS2_TIM_ZRET = 1u << 6,  /* clear the counter when it reaches COMP */
    PS2_TIM_CUE  = 1u << 7,  /* count enable */
    PS2_TIM_CMPE = 1u << 8,
    PS2_TIM_OVFE = 1u << 9,
    PS2_TIM_EQUF = 1u << 10, /* write 1: clear */
    PS2_TIM_OVFF = 1u << 11, /* write 1: clear */
};

enum Ps2TimUnsupported {
    PS2_TIMU_ACCESS = 0,  /* size other than 4, or not a register (access faults) */
    PS2_TIMU_GATE,        /* MODE with the gate enabled (faults) */
    PS2_TIMU_IRQ,         /* was: MODE with an interrupt; unused since DEC-187 (numbering kept) */
    PS2_TIMU_HOLD,        /* HOLD register (faults) */
    PS2_TIMU_FLAG_READ,   /* MODE read after a compare or overflow: flags returned as 0, uncertain */
    PS2_TIMU_COUNT
};

typedef struct Ps2Timer {
    uint32_t mode;        /* bits 0-9 as written */
    uint32_t comp;        /* 16 bits */
    uint32_t count0;      /* counter value at base */
    uint64_t base;        /* guest clock (cycles) of count0 */
    uint8_t eq_seen, ovf_seen; /* events with their interrupt off, since the flags were last cleared */
    uint32_t flags;       /* PS2_TIM_EQUF / PS2_TIM_OVFF set by an event with its interrupt on */
} Ps2Timer;

typedef struct Ps2Timers {
    Ps2Timer t[4];
    /* H-BLANK rate: one line = line_num / line_den EE cycles (set by the kernel) */
    uint64_t line_num, line_den;
    uint64_t loads, stores;
    uint64_t irqs;        /* interrupts raised */
    uint32_t pending;     /* bit n: timer n raised its interrupt (taken by ps2_timer_poll) */
    uint64_t unsupported[PS2_TIMU_COUNT];
} Ps2Timers;

/* Accesses at physical address phys in [PS2_TIMER_BASE, PS2_TIMER_END) at
 * guest clock `clock`. Return 1 if handled, 0 if refused (counted). */
int ps2_timer_load(Ps2Timers* ts, uint64_t clock, uint32_t phys, uint32_t size, uint64_t* v);
int ps2_timer_store(Ps2Timers* ts, uint64_t clock, uint32_t phys, uint32_t size, uint64_t v);
/* Guest clock of the next interrupt, UINT64_MAX if none is armed. */
uint64_t ps2_timer_next(const Ps2Timers* ts);
/* Timers with an interrupt enabled brought up to clock; returns the timers
 * (bit n) that raised their interrupt since the last call. */
uint32_t ps2_timer_poll(Ps2Timers* ts, uint64_t clock);
/* Counter value of timer n at clock (exposed for tests). */
uint32_t ps2_timer_count(Ps2Timers* ts, int n, uint64_t clock);

#ifdef __cplusplus
}
#endif
#endif
