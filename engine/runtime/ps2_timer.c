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

/* Ticks after count0 of the first compare and of the first overflow
 * (UINT64_MAX: none, the counter is cleared before it). */
static uint64_t eq_ticks(const Ps2Timer* t) {
    uint64_t d = (t->comp - t->count0) & 0xffffu;
    return d ? d : ((t->mode & PS2_TIM_ZRET) ? (uint64_t)t->comp + 1 : 0x10000u);
}
static uint64_t ovf_ticks(const Ps2Timer* t) {
    return (t->mode & PS2_TIM_ZRET) && t->count0 <= t->comp ? UINT64_MAX : 0x10000u - t->count0;
}

/* Compare / overflow events within the first T ticks after count0. */
static void events(Ps2Timers* ts, Ps2Timer* t, uint64_t T) {
    if (!T) return;
    uint32_t old = t->flags;
    if (T >= eq_ticks(t)) { if (t->mode & PS2_TIM_CMPE) t->flags |= PS2_TIM_EQUF; else t->eq_seen = 1; }
    if (T >= ovf_ticks(t)) { if (t->mode & PS2_TIM_OVFE) t->flags |= PS2_TIM_OVFF; else t->ovf_seen = 1; }
    if (t->flags != old) { ts->pending |= 1u << (t - ts->t); ++ts->irqs; }
}

/* Brings count0 / base up to clock; base keeps the sub-tick phase. */
static void sync(Ps2Timers* ts, Ps2Timer* t, uint64_t clock) {
    uint64_t T = ticks(ts, t, clock);
    if (!(t->mode & PS2_TIM_CUE) || clock <= t->base) { t->base = clock > t->base ? clock : t->base; return; }
    events(ts, t, T);
    t->count0 = value(t, T);
    uint32_t clks = t->mode & PS2_TIM_CLKS;
    t->base += clks < 3 ? T * kdiv[clks] : T * ts->line_num / ts->line_den;
}

uint64_t ps2_timer_next(const Ps2Timers* ts) {
    uint64_t next = UINT64_MAX;
    for (int n = 0; n < 4; ++n) {
        const Ps2Timer* t = &ts->t[n];
        uint32_t m = t->mode, clks = m & PS2_TIM_CLKS;
        if (!(m & (PS2_TIM_CMPE | PS2_TIM_OVFE)) || !(m & PS2_TIM_CUE)) continue;
        uint64_t T = UINT64_MAX;
        if ((m & PS2_TIM_CMPE) && !(t->flags & PS2_TIM_EQUF)) T = eq_ticks(t);
        if ((m & PS2_TIM_OVFE) && !(t->flags & PS2_TIM_OVFF) && ovf_ticks(t) < T) T = ovf_ticks(t);
        if (T == UINT64_MAX || (clks == 3 && (!ts->line_num || !ts->line_den))) continue;
        /* first clock at which ticks() gives T */
        uint64_t at = t->base + (clks < 3 ? T * kdiv[clks] : (T * ts->line_num + ts->line_den - 1) / ts->line_den);
        if (at < next) next = at;
    }
    return next;
}

uint32_t ps2_timer_poll(Ps2Timers* ts, uint64_t clock) {
    for (int n = 0; n < 4; ++n)
        if (ts->t[n].mode & (PS2_TIM_CMPE | PS2_TIM_OVFE)) sync(ts, &ts->t[n], clock);
    uint32_t p = ts->pending;
    ts->pending = 0;
    return p;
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
    *v = t->mode | t->flags;
    return 1;
}

int ps2_timer_store(Ps2Timers* ts, uint64_t clock, uint32_t phys, uint32_t size, uint64_t v) {
    Ps2Timer* t;
    uint32_t reg, x = (uint32_t)v;
    if (!reg_of(ts, phys, size, &t, &reg)) return 0;
    if (reg == 0x10 && (x & PS2_TIM_GATE)) { ++ts->unsupported[PS2_TIMU_GATE]; return 0; }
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
        t->flags &= ~(x & (PS2_TIM_EQUF | PS2_TIM_OVFF));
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
