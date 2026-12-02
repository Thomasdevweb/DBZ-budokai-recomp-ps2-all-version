/* FR : Minuteurs EE calculés depuis l'horloge invitée. */
/* See ps2_timer.h. */
#include "runtime/ps2_timer.h"

/* EE cycles per tick for clock selects 0-2: the bus clock is EE / 2
 * (147.456 MHz, ps2tek), then / 16 and / 256. */
static const uint64_t kdiv[3] = {2, 32, 512};

static uint64_t ticks(const Ps2Timers* ts, const Ps2Timer* t, uint64_t clock) {
    if (!(t->mode & PS2_TIM_CUE) || clock <= t->base) return 0;
    uint32_t clks = t->mode & PS2_TIM_CLKS;
    if (clks < 3) return (clock - t->base) / kdiv[clks];
    if (!ts->line_num || !ts->line_den) return 0;
    return (clock - t->base) * ts->line_den / ts->line_num;
}

/* Counter after T ticks from count0. With ZRET the counter goes back to 0
 * on the tick after it equals COMP (COMP is visible for one tick ⚠). */
static uint32_t value(const Ps2Timer* t, uint64_t T) {
    uint32_t c0 = t->count0;
    if (t->mode & PS2_TIM_ZRET) {
        uint64_t d = (t->comp - c0) & 0xffffu; /* ticks until COUNT == COMP */
        if (T <= d) return (uint32_t)((c0 + T) & 0xffffu);
        return (uint32_t)((T - d - 1) % ((uint64_t)t->comp + 1));
    }
    return (uint32_t)((c0 + T) & 0xffffu);
}

/* Compare / overflow events within the first T ticks after count0. */
static void events(Ps2Timer* t, uint64_t T) {
    if (!T) return;
    uint32_t c0 = t->count0;
    int zret = (t->mode & PS2_TIM_ZRET) != 0;
    uint64_t d = (t->comp - c0) & 0xffffu;
    uint64_t reach = d ? d : (zret ? (uint64_t)t->comp + 1 : 0x10000u);
    if (T >= reach) t->eq_seen = 1;
    if (zret ? (c0 > t->comp && T >= 0x10000u - c0) : (c0 + T > 0xffffu)) t->ovf_seen = 1;
}

/* Brings count0 / base up to clock; base keeps the sub-tick phase. */
static void sync(Ps2Timers* ts, Ps2Timer* t, uint64_t clock) {
    uint64_t T = ticks(ts, t, clock);
    if (!(t->mode & PS2_TIM_CUE) || clock <= t->base) { t->base = clock > t->base ? clock : t->base; return; }
    events(t, T);
    t->count0 = value(t, T);
    uint32_t clks = t->mode & PS2_TIM_CLKS;
    t->base += clks < 3 ? T * kdiv[clks] : T * ts->line_num / ts->line_den;
}

uint32_t ps2_timer_count(Ps2Timers* ts, int n, uint64_t clock) {
    const Ps2Timer* t = &ts->t[n & 3];
    return value(t, ticks(ts, t, clock));
}

static int reg_of(Ps2Timers* ts, uint32_t phys, uint32_t size, Ps2Timer** t, uint32_t* reg) {
    uint32_t off = phys - PS2_TIMER_BASE;
    *reg = off & 0x7ffu;
    *t = &ts->t[(off >> 11) & 3];
    if (size != 4 || (*reg != 0x00 && *reg != 0x10 && *reg != 0x20 && *reg != 0x30)) {
        ++ts->unsupported[PS2_TIMU_ACCESS];
        return 0;
    }
    if (*reg == 0x30) { ++ts->unsupported[PS2_TIMU_HOLD]; return 0; } /* HOLD: captured on SBUS interrupts */
    return 1;
}

int ps2_timer_load(Ps2Timers* ts, uint64_t clock, uint32_t phys, uint32_t size, uint64_t* v) {
    Ps2Timer* t;
    uint32_t reg;
    if (!reg_of(ts, phys, size, &t, &reg)) return 0;
    ++ts->loads;
    if (reg == 0x00) { *v = ps2_timer_count(ts, (int)(t - ts->t), clock); return 1; }
    if (reg == 0x20) { *v = t->comp; return 1; }
    sync(ts, t, clock);
    if (t->eq_seen || t->ovf_seen) ++ts->unsupported[PS2_TIMU_FLAG_READ];
    *v = t->mode;
    return 1;
}

int ps2_timer_store(Ps2Timers* ts, uint64_t clock, uint32_t phys, uint32_t size, uint64_t v) {
    Ps2Timer* t;
    uint32_t reg, x = (uint32_t)v;
    if (!reg_of(ts, phys, size, &t, &reg)) return 0;
    if (reg == 0x10) {
        if (x & PS2_TIM_GATE) { ++ts->unsupported[PS2_TIMU_GATE]; return 0; }
        if (x & (PS2_TIM_CMPE | PS2_TIM_OVFE)) { ++ts->unsupported[PS2_TIMU_IRQ]; return 0; }
    }
    ++ts->stores;
    sync(ts, t, clock);
    switch (reg) {
    case 0x00: /* COUNT: the counter takes the value (16 bits) */
        t->count0 = x & 0xffffu;
        t->base = clock;
        break;
    case 0x10: { /* MODE; whether COUNT is reset is not stated (kept ⚠) */
        uint32_t old = t->mode;
        t->mode = x & 0x3ffu;
        if (x & PS2_TIM_EQUF) t->eq_seen = 0;
        if (x & PS2_TIM_OVFF) t->ovf_seen = 0;
        if ((old ^ t->mode) & (PS2_TIM_CUE | PS2_TIM_CLKS)) t->base = clock; /* new rate: phase restarts */
        break;
    }
    default: /* 0x20 COMP */
        t->comp = x & 0xffffu;
        break;
    }
    return 1;
}
