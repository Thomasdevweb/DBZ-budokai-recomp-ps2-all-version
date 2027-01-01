/* Tests of the native EE timers (engine/runtime/ps2_timer.c, DEC-030): rates
 * of the four clock selects, count enable, clear on compare, wrap, writes,
 * read-back, refused cases. Values are worked out from ps2tek's register
 * description and the EE clock (bus = EE / 2). */
#include "runtime/ps2_timer.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llx, expected %llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static Ps2Timers ts;
#define T(n, r) (PS2_TIMER_BASE + (n) * 0x800u + (r))
static void wr(uint64_t clk, uint32_t a, uint32_t v) { CHECK_EQ(ps2_timer_store(&ts, clk, a, 4, v), 1); }
static uint32_t rd(uint64_t clk, uint32_t a) {
    uint64_t v = 0xdeadbeefu;
    CHECK_EQ(ps2_timer_load(&ts, clk, a, 4, &v), 1);
    return (uint32_t)v;
}
static void reset(void) {
    memset(&ts, 0, sizeof ts);
    ts.line_num = 24600576u * 2u; /* NTSC: 2 x field period in fifths of a cycle */
    ts.line_den = 5u * 525u;      /* -> 18743.3 cycles per line */
}

int main(void) {
    /* stopped after reset: COUNT does not move */
    reset();
    CHECK_EQ(rd(1000000, T(0, 0)), 0);
    /* rates: bus = 2 EE cycles, / 16 = 32, / 256 = 512 */
    static const uint32_t div[3] = {2, 32, 512};
    for (uint32_t clks = 0; clks < 3; ++clks) {
        reset();
        wr(100, T(1, 0x10), 0x80 | clks);
        CHECK_EQ(rd(100, T(1, 0)), 0);
        CHECK_EQ(rd(100 + div[clks] - 1, T(1, 0)), 0);
        CHECK_EQ(rd(100 + div[clks], T(1, 0)), 1);
        CHECK_EQ(rd(100 + 1000 * div[clks] + div[clks] - 1, T(1, 0)), 1000);
        CHECK_EQ(rd(100 + 0x10000u * div[clks], T(1, 0)), 0);        /* 16-bit wrap */
        CHECK_EQ(rd(100 + 0x10005u * div[clks], T(1, 0)), 5);
    }
    /* H-BLANK: one line = 18743.3 cycles, 1000 lines = 18 743 296 */
    reset();
    wr(0, T(1, 0x10), 0x83);
    CHECK_EQ(rd(18743, T(1, 0)), 0);
    CHECK_EQ(rd(18744, T(1, 0)), 1);
    CHECK_EQ(rd(18743296, T(1, 0)), 1000);
    CHECK_EQ(rd(18743295, T(1, 0)), 999);
    CHECK_EQ(rd(18743296ull * 2625 / 5, T(1, 0)), 525000 & 0xffff);  /* exact over long times: no drift */
    /* COUNT write sets the counter; counting goes on from it */
    reset();
    wr(0, T(0, 0x10), 0x82);
    wr(5120, T(0, 0x00), 0x1234);
    CHECK_EQ(rd(5120, T(0, 0)), 0x1234);
    CHECK_EQ(rd(5120 + 512 * 3, T(0, 0)), 0x1237);
    wr(0, T(2, 0x00), 0x12345);   /* 16 bits kept ⚠ */
    CHECK_EQ(rd(0, T(2, 0)), 0x2345);
    /* MODE read-back: bits 0-9, flags written as 1 are not stored */
    CHECK_EQ(rd(0, T(0, 0x10)), 0x82);
    wr(0, T(3, 0x10), 0xc7b & ~0x4u);
    CHECK_EQ(rd(0, T(3, 0x10)), 0x7b & ~0x4u);
    /* COMP: 16 bits */
    wr(0, T(3, 0x20), 0x1ffff);
    CHECK_EQ(rd(0, T(3, 0x20)), 0xffff);
    /* count enable off: frozen; on again: counts from the frozen value */
    reset();
    wr(0, T(0, 0x10), 0x80);          /* bus clock */
    CHECK_EQ(rd(200, T(0, 0)), 100);
    wr(200, T(0, 0x10), 0x00);
    CHECK_EQ(rd(10000, T(0, 0)), 100);
    wr(10000, T(0, 0x10), 0x80);
    CHECK_EQ(rd(10010, T(0, 0)), 105);
    /* rate change keeps the count */
    wr(10010, T(0, 0x10), 0x81);
    CHECK_EQ(rd(10010 + 31, T(0, 0)), 105);
    CHECK_EQ(rd(10010 + 32, T(0, 0)), 106);
    /* phase kept across a COMP write (no rate change): sub-tick not lost */
    reset();
    wr(0, T(0, 0x10), 0x82);          /* 512 cycles per tick */
    wr(700, T(0, 0x20), 10);          /* mid-tick */
    CHECK_EQ(rd(1023, T(0, 0)), 1);
    CHECK_EQ(rd(1024, T(0, 0)), 2);
    /* ZRET: 0 .. COMP, COMP visible for one tick */
    reset();
    wr(0, T(2, 0x20), 3);
    wr(0, T(2, 0x10), 0xc0);          /* bus clock, ZRET */
    static const uint32_t seq[10] = {0, 1, 2, 3, 0, 1, 2, 3, 0, 1};
    for (uint32_t i = 0; i < 10; ++i) CHECK_EQ(ps2_timer_count(&ts, 2, 2 * i), seq[i]);
    /* ZRET from above COMP: up to 0xffff, wrap, then 0 .. COMP */
    reset();
    wr(0, T(2, 0x20), 2);
    wr(0, T(2, 0x00), 0xfffe);
    wr(0, T(2, 0x10), 0xc0);
    static const uint32_t seq2[7] = {0xfffe, 0xffff, 0, 1, 2, 0, 1};
    for (uint32_t i = 0; i < 7; ++i) CHECK_EQ(ps2_timer_count(&ts, 2, 2 * i), seq2[i]);
    /* sync keeps ZRET state: read after a COMP write mid-cycle */
    wr(4, T(2, 0x20), 5);             /* count is 0 at clock 4 */
    CHECK_EQ(ps2_timer_count(&ts, 2, 4 + 2 * 5), 5);
    CHECK_EQ(ps2_timer_count(&ts, 2, 4 + 2 * 6), 0);
    /* flags: a MODE read after a compare or overflow is counted as uncertain; cleared by writing 1 */
    reset();
    wr(0, T(0, 0x20), 10);
    wr(0, T(0, 0x10), 0x80);
    CHECK_EQ(rd(2 * 9, T(0, 0x10)), 0x80);
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 0);
    CHECK_EQ(rd(2 * 10, T(0, 0x10)), 0x80);   /* COUNT == COMP reached */
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 1);
    wr(20, T(0, 0x10), 0x80 | PS2_TIM_EQUF);
    CHECK_EQ(rd(22, T(0, 0x10)), 0x80);
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 1);
    CHECK_EQ(rd(2 * 0x10000u, T(0, 0x10)), 0x80); /* overflow */
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 2);
    wr(2 * 0x10000u, T(0, 0x10), 0x80 | PS2_TIM_EQUF);  /* overflow flag still set */
    CHECK_EQ(rd(2 * 0x10000u, T(0, 0x10)), 0x80);
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 3);
    wr(2 * 0x10000u, T(0, 0x10), 0x80 | PS2_TIM_OVFF);
    CHECK_EQ(rd(2 * 0x10000u + 2, T(0, 0x10)), 0x80);
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 3);
    /* reaching 0xffff is not an overflow; going past it is */
    reset();
    wr(0, T(0, 0x20), 0x10);
    wr(0, T(0, 0x00), 0xfffe);
    wr(0, T(0, 0x10), 0x80);
    CHECK_EQ(rd(2, T(0, 0x10)), 0x80);
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 0);
    CHECK_EQ(rd(4, T(0, 0x10)), 0x80);
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 1);
    /* a COUNT write above 16 bits is not an overflow either */
    reset();
    wr(0, T(0, 0x20), 0x10);
    wr(0, T(0, 0x10), 0x80);
    wr(0, T(0, 0x00), 0x10002);
    CHECK_EQ(rd(2, T(0, 0x10)), 0x80);
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 0);
    CHECK_EQ(rd(2, T(0, 0)), 3);
    /* a COUNT write restarts the tick phase (mid-tick write) */
    reset();
    wr(0, T(0, 0x10), 0x82);            /* 512 cycles per tick */
    wr(700, T(0, 0x00), 0x40);
    CHECK_EQ(rd(1211, T(0, 0)), 0x40);
    CHECK_EQ(rd(1212, T(0, 0)), 0x41);
    /* a clock change restarts the phase at the write (odd clock: mid-tick of bus clock) */
    reset();
    wr(0, T(1, 0x10), 0x80);            /* 2 cycles per tick */
    wr(10011, T(1, 0x10), 0x81);        /* 32 cycles per tick from 10011 */
    CHECK_EQ(rd(10011, T(1, 0)), 5005);
    CHECK_EQ(rd(10042, T(1, 0)), 5005);
    CHECK_EQ(rd(10043, T(1, 0)), 5006);
    /* interrupts (DEC-187): compare, 512 cycles per tick from clock 100 */
    reset();
    CHECK_EQ(ps2_timer_next(&ts), UINT64_MAX);
    wr(0, T(2, 0x20), 10);
    wr(100, T(2, 0x10), 0x182);
    CHECK_EQ(ps2_timer_next(&ts), 100 + 5120);
    CHECK_EQ(ps2_timer_poll(&ts, 5219), 0);
    CHECK_EQ(rd(5219, T(2, 0x10)), 0x182);
    CHECK_EQ(ps2_timer_poll(&ts, 5220), 1u << 2);
    CHECK_EQ(ps2_timer_poll(&ts, 5220), 0);                 /* taken once */
    CHECK_EQ(rd(5220, T(2, 0x10)), 0x182 | PS2_TIM_EQUF);
    CHECK_EQ(ps2_timer_next(&ts), UINT64_MAX);              /* flag still set: no new interrupt */
    CHECK_EQ(ps2_timer_poll(&ts, 100 + 512ull * 0x1000a), 0);
    wr(100 + 512ull * 0x1000a, T(2, 0x10), 0x182 | PS2_TIM_OVFF); /* the other flag: nothing */
    CHECK_EQ(ps2_timer_next(&ts), UINT64_MAX);
    wr(100 + 512ull * 0x1000a, T(2, 0x10), 0x182 | PS2_TIM_EQUF);
    CHECK_EQ(ps2_timer_next(&ts), 100 + 512ull * 0x2000a);  /* COUNT == COMP now: next time round */
    CHECK_EQ(ts.irqs, 1);
    /* overflow, and both at once; the overflow is the wrap to 0 */
    reset();
    wr(0, T(3, 0x20), 0);
    wr(0, T(3, 0x00), 0xfff0);
    wr(0, T(3, 0x10), 0x280);
    CHECK_EQ(ps2_timer_next(&ts), 32);
    CHECK_EQ(ps2_timer_poll(&ts, 31), 0);
    CHECK_EQ(ps2_timer_poll(&ts, 32), 1u << 3);
    CHECK_EQ(rd(32, T(3, 0x10)), 0x280 | PS2_TIM_OVFF);
    CHECK_EQ(ts.unsupported[PS2_TIMU_FLAG_READ], 1);        /* the compare's flag, interrupt off */
    reset();
    wr(0, T(3, 0x00), 0xfff0);
    wr(0, T(3, 0x10), 0x380);
    CHECK_EQ(ps2_timer_poll(&ts, 32), 1u << 3);
    CHECK_EQ(ts.irqs, 1);
    CHECK_EQ(rd(32, T(3, 0x10)), 0x380 | PS2_TIM_EQUF | PS2_TIM_OVFF);
    /* ZRET: compare every COMP + 1 ticks, never an overflow from below; stopped: nothing */
    reset();
    wr(0, T(0, 0x20), 3);
    wr(0, T(0, 0x10), 0x3c0);
    for (uint32_t i = 0; i < 4; ++i) {
        CHECK_EQ(ps2_timer_next(&ts), 6 + 8 * i);
        CHECK_EQ(ps2_timer_poll(&ts, 6 + 8 * i), 1);
        wr(6 + 8 * i, T(0, 0x10), 0x3c0 | PS2_TIM_EQUF);
    }
    wr(30, T(0, 0x10), 0x340);
    CHECK_EQ(ps2_timer_next(&ts), UINT64_MAX);
    /* H-BLANK: the clock given is the first one at which the tick is counted */
    reset();
    for (uint32_t comp = 1; comp < 9; ++comp) {
        reset();
        wr(0, T(1, 0x20), comp);
        wr(0, T(1, 0x10), 0x183);
        uint64_t at = ps2_timer_next(&ts);
        CHECK_EQ(ps2_timer_count(&ts, 1, at), comp);
        CHECK_EQ(ps2_timer_count(&ts, 1, at - 1), comp - 1);
        CHECK_EQ(ps2_timer_poll(&ts, at), 2);
    }
    /* an event met by a register access is not lost */
    reset();
    wr(0, T(1, 0x20), 5);
    wr(0, T(1, 0x10), 0x180);
    CHECK_EQ(rd(10, T(1, 0x10)), 0x180 | PS2_TIM_EQUF);
    CHECK_EQ(ps2_timer_poll(&ts, 10), 2);
    /* refused: gate, HOLD, sizes, holes; nothing changes */
    reset();
    uint64_t v = 0;
    CHECK_EQ(ps2_timer_store(&ts, 0, T(0, 0x10), 4, 0x84), 0);
    CHECK_EQ(ts.unsupported[PS2_TIMU_GATE], 1);
    CHECK_EQ(rd(0, T(0, 0x10)), 0);
    CHECK_EQ(rd(0, T(1, 0x10)), 0);
    CHECK_EQ(ps2_timer_load(&ts, 0, T(0, 0x30), 4, &v), 0);
    CHECK_EQ(ps2_timer_store(&ts, 0, T(1, 0x30), 4, 1), 0);
    CHECK_EQ(ts.unsupported[PS2_TIMU_HOLD], 2);
    CHECK_EQ(ps2_timer_load(&ts, 0, T(0, 0x00), 8, &v), 0);
    CHECK_EQ(ps2_timer_store(&ts, 0, T(0, 0x00), 2, 1), 0);
    CHECK_EQ(ps2_timer_load(&ts, 0, T(0, 0x04), 4, &v), 0);
    CHECK_EQ(ps2_timer_load(&ts, 0, T(3, 0x40), 4, &v), 0);
    CHECK_EQ(ts.unsupported[PS2_TIMU_ACCESS], 4);
    CHECK_EQ(ts.stores, 0);
    CHECK_EQ(ts.loads, 2);
    printf("timer: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
