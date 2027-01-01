/* Tests of the native EE kernel (ps2_kernel.c, DEC-018): threads on native
 * stacks, semaphores, sleep/wakeup, suspend, priorities, interrupts at
 * event points, VSync timing on the guest clock, alarms, DMAC handlers,
 * faults inside threads, deadlock, TLB check, SetSyscall, INTC registers.
 *
 * The "guest functions" are C functions with the shape of recompiled code:
 * they work on the Ps2Ctx registers, call kernel services through
 * ps2_syscall with the number in $v1, and advance the guest clock with
 * block(), which is what PS2_BLOCK does at the start of each block. Expected
 * values come from the EE kernel rules (ps2sdk kernel.h, used as
 * documentation) and from the timing constants of ps2_kernel.h. */
#include "runtime/ps2_hw.h"
#include "runtime/ps2_kernel.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llu, expected %llu\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

enum { V0 = 2, V1 = 3, A0 = 4, A1 = 5, A2 = 6, A3 = 7, T0 = 8, GP = 28, SP = 29 };

static Ps2Ctx c;
static Ps2Kernel k;
static Ps2Gs gs;
static Ps2Hw hw;
static uint32_t* vram;
static jmp_buf jb;
static int fault_kind;
static uint32_t fault_pc, fault_addr;
static char trace[256];
static size_t ntrace;

static void on_fault(Ps2Ctx* cc, int kind, uint32_t pc, uint32_t addr) {
    (void)cc;
    fault_kind = kind;
    fault_pc = pc;
    fault_addr = addr;
    longjmp(jb, 1);
}
static void log_c(char ch) { if (ntrace + 1 < sizeof trace) { trace[ntrace++] = ch; trace[ntrace] = 0; } }

static uint32_t sys(int32_t n, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    c.gpr[V1][0] = ps2_sext32((uint32_t)n);
    c.gpr[A0][0] = ps2_sext32(a0);
    c.gpr[A1][0] = ps2_sext32(a1);
    c.gpr[A2][0] = ps2_sext32(a2);
    c.gpr[A3][0] = ps2_sext32(a3);
    ps2_syscall(&c, 0x1000, 0);
    return (uint32_t)c.gpr[V0][0];
}
static void block(uint32_t n) { PS2_BLOCK(&c, 0x2000u, n); }
static uint32_t ld(uint32_t a) { return (uint32_t)ps2_ld(&c, a, 4, 0, 0); }
static void st(uint32_t a, uint32_t v) { ps2_st(&c, a, 4, v, 0); }

/* guest addresses */
#define DATA 0x00200000u      /* counters */
#define PARAM 0x00201000u     /* ee_thread_t / ee_sema_t built by the tests */
#define STATUS 0x00202000u    /* ee_thread_status_t */
#define STACKS 0x00300000u
static uint32_t th_param(uint32_t func, uint32_t stack_slot, uint32_t prio) {
    uint32_t p = PARAM + 0x40u * stack_slot;
    uint32_t v[9] = {0, func, STACKS + 0x10000u * stack_slot, 0x8000u, 0x00123450u, prio, 0, 0, 0};
    for (int i = 0; i < 9; ++i) st(p + 4u * (uint32_t)i, v[i]);
    return p;
}
static uint32_t sema_param(int32_t init, int32_t max) {
    uint32_t p = PARAM + 0x800u;
    uint32_t v[6] = {0, (uint32_t)max, (uint32_t)init, 0, 0, 0};
    for (int i = 0; i < 6; ++i) st(p + 4u * (uint32_t)i, v[i]);
    return p;
}
static uint32_t create_thread(uint32_t func, uint32_t slot, uint32_t prio) { return sys(0x20, th_param(func, slot, prio), 0, 0, 0); }
static uint32_t create_sema(int32_t init, int32_t max) { return sys(0x40, sema_param(init, max), 0, 0, 0); }
static void sys_exit(uint32_t code) { sys(4, code, 0, 0, 0); }

/* guest function table (addresses are arbitrary, sorted) */
#define F_MAIN_A 0x00100000u
#define F_A1 0x00100100u
#define F_A2 0x00100200u
#define F_MAIN_V 0x00100300u
#define F_VHANDLER 0x00100400u
#define F_MAIN_P 0x00100500u
#define F_P_HIGH 0x00100600u
#define F_MAIN_S 0x00100700u
#define F_ALARM 0x00100800u
#define F_MAIN_R 0x00100900u
#define F_R 0x00100a00u
#define F_MAIN_F 0x00100b00u
#define F_FAULTY 0x00100c00u
#define F_MAIN_D 0x00100d00u
#define F_MAIN_T 0x00100e00u
#define F_COPY 0x00100f00u
#define F_MAIN_G 0x00101000u
#define F_GSHANDLER 0x00101100u
#define F_DMAHANDLER 0x00101200u
#define F_MAIN_W 0x00101300u
#define F_W 0x00101400u

static uint32_t sema1, th1, th2;

/* A: priorities and semaphores. main (prio 64) starts T2 (prio 20): T2
 * preempts at once, logs b, waits on the semaphore; main starts T1 (prio
 * 10): T1 logs a, signals (T2 becomes ready but is less urgent), exits; T2
 * resumes (c), exits; main logs m. */
static void f_a2(Ps2Ctx* cc) { (void)cc; log_c('b'); CHECK_EQ(sys(0x44, sema1, 0, 0, 0), sema1); log_c('c'); }
static void f_a1(Ps2Ctx* cc) {
    (void)cc;
    CHECK_EQ(c.gpr[A0][0], 0x77);     /* StartThread argument */
    CHECK_EQ(c.gpr[GP][0], 0x00123450u);
    CHECK_EQ(c.gpr[SP][0], STACKS + 0x10000u + 0x8000u - 0x2a0u);
    log_c('a');
    CHECK_EQ(sys(0x42, sema1, 0, 0, 0), sema1);
    log_c('s');
    sys(0x23, 0, 0, 0, 0); /* ExitThread */
    log_c('X');            /* never reached */
}
static void f_main_a(Ps2Ctx* cc) {
    (void)cc;
    sema1 = create_sema(0, 1);
    CHECK(sema1 > 0);
    th1 = create_thread(F_A1, 1, 10);
    th2 = create_thread(F_A2, 2, 20);
    CHECK(th1 > 0 && th2 > 0 && th1 != th2);
    CHECK_EQ(sys(0x30, th1, STATUS, 0, 0), 0x10); /* dormant */
    CHECK_EQ(sys(0x22, th2, 0, 0, 0), th2);
    log_c('1');
    CHECK_EQ(sys(0x22, th1, 0x77, 0, 0), th1);
    log_c('m');
    CHECK_EQ(sys(0x30, th2, STATUS, 0, 0), 0x10); /* T2 returned from its function: dormant */
    CHECK_EQ(sys(0x22, th2, 0, 0, 0), th2);        /* restartable */
    log_c('2');
    CHECK_EQ(sys(0x2f, 0, 0, 0, 0), 1);            /* GetThreadId: first thread */
    sys_exit(5);
}

/* B: VSync handler signals a semaphore; main waits 10 times: the clock
 * jumps from VBLANK to VBLANK while every thread waits. */
static uint32_t vsema;
static void f_vhandler(Ps2Ctx* cc) {
    (void)cc;
    CHECK_EQ(c.gpr[A0][0], PS2_INTC_VBLANK_S);
    CHECK_EQ(c.gpr[A1][0], 0xabcd);             /* AddIntcHandler2 argument */
    CHECK_EQ(c.gpr[GP][0], 0x5555);             /* $gp of the caller of AddIntcHandler */
    CHECK_EQ(c.gpr[SP][0], 0x00074ff0u);
    st(DATA, ld(DATA) + 1);
    st(DATA + 4, (uint32_t)c.clock);
    sys(-0x68, 0, 0, 0, 0);     /* iFlushCache(0), as SLPS-25174's VBLANK handler: no effect, no fault */
    sys(-0x43, vsema, 0, 0, 0); /* iSignalSema */
    c.gpr[V0][0] = 0;
}
static void f_main_v(Ps2Ctx* cc) {
    (void)cc;
    vsema = create_sema(0, 100);
    c.gpr[GP][0] = 0x5555;
    CHECK(sys(0x10, PS2_INTC_VBLANK_S, F_VHANDLER, 0, 0xabcd) > 0);
    CHECK_EQ(sys(0x14, PS2_INTC_VBLANK_S, 0, 0, 0), 1); /* _EnableIntc: mask changed */
    CHECK_EQ(sys(0x14, PS2_INTC_VBLANK_S, 0, 0, 0), 0);
    for (int i = 0; i < 10; ++i) sys(0x44, vsema, 0, 0, 0);
    sys_exit(0);
}

/* C (same program, other entry): busy loop polling a counter in RAM. The
 * handler runs at a block boundary once the clock passes the VBLANK; with
 * interrupts disabled (di) it is held until ei. */
static void f_main_p(Ps2Ctx* cc) {
    (void)cc;
    vsema = create_sema(0, 100);
    c.gpr[GP][0] = 0x5555;
    sys(0x10, PS2_INTC_VBLANK_S, F_VHANDLER, 0, 0xabcd);
    sys(0x14, PS2_INTC_VBLANK_S, 0, 0, 0);
    c.gpr[GP][0] = 0x7777; /* the handler must get the $gp of AddIntcHandler's caller, not this one */
    while (ld(DATA) == 0) block(7);
    st(DATA + 8, (uint32_t)c.clock);
    c.intr_disabled = 1; /* di */
    uint64_t t0 = c.clock;
    while (c.clock < t0 + 3u * 4920116u) block(100);
    CHECK_EQ(ld(DATA), 1);        /* held */
    c.intr_disabled = 0;          /* ei, as emitted: */
    c.deadline = 0;
    block(1);
    CHECK_EQ(ld(DATA), 2);        /* pending VBLANK start delivered once (one INTC bit) */
    sys_exit(0);
}

/* D: preemption by an interrupt. A high-priority thread waits on the VSync
 * semaphore; the low-priority main thread spins. After the handler, the
 * high thread runs before the spin continues. */
static void f_p_high(Ps2Ctx* cc) {
    (void)cc;
    for (int i = 0; i < 3; ++i) {
        sys(0x44, vsema, 0, 0, 0);
        log_c('H');
    }
}
static void f_main_s(Ps2Ctx* cc) {
    (void)cc;
    vsema = create_sema(0, 100);
    c.gpr[GP][0] = 0x5555;
    sys(0x10, PS2_INTC_VBLANK_S, F_VHANDLER, 0, 0xabcd);
    sys(0x14, PS2_INTC_VBLANK_S, 0, 0, 0);
    uint32_t t = create_thread(F_P_HIGH, 1, 5);
    sys(0x22, t, 0, 0, 0);
    uint32_t seen = 0;
    while (ld(DATA) < 3) {
        block(1000);
        if (ld(DATA) != seen) { seen = ld(DATA); log_c('L'); }
    }
    sys_exit(0);
}

/* E: alarm wakes a sleeping thread after 100 lines; wakeup counting. */
static uint32_t sleeper;
static void f_alarm(Ps2Ctx* cc) {
    (void)cc;
    CHECK_EQ(c.gpr[A1][0], 100); /* time */
    CHECK_EQ(c.gpr[A2][0], 0x42);
    st(DATA + 12, (uint32_t)c.clock);
    sys(-0x34, sleeper, 0, 0, 0); /* iWakeupThread */
}
static void f_main_alarm(Ps2Ctx* cc) {
    (void)cc;
    sleeper = sys(0x2f, 0, 0, 0, 0);
    uint64_t t0 = c.clock;
    CHECK(sys(0xfc, 100, F_ALARM, 0x42, 0) < 64);
    CHECK_EQ(sys(0x32, 0, 0, 0, 0), sleeper);
    /* 100 NTSC lines = 100 * 4920115.2 / 262.5 cycles */
    CHECK_EQ(c.clock - t0, (uint64_t)100 * 24600576u * 2u / (5u * 525u));
    /* wakeups counted while running: two sleeps return at once */
    uint32_t other = create_thread(F_R, 3, 100);
    CHECK_EQ(sys(0x33, other, 0, 0, 0), (uint32_t)-1); /* dormant: error */
    CHECK_EQ(sys(0x33, sleeper, 0, 0, 0), (uint32_t)-1);                     /* self: error */
    sys_exit(0);
}

/* F: RotateThreadReadyQueue between three threads of one priority; suspend,
 * resume, sleep/wakeup counts, ReferThreadStatus, PollSema, DeleteSema. */
static void f_r(Ps2Ctx* cc) {
    (void)cc;
    char me = (char)('0' + (char)c.gpr[A0][0]);
    for (int i = 0; i < 3; ++i) {
        log_c(me);
        sys(0x2b, 30, 0, 0, 0); /* RotateThreadReadyQueue(own priority) */
    }
}
static void f_main_r(Ps2Ctx* cc) {
    (void)cc;
    uint32_t t[3];
    for (uint32_t i = 0; i < 3; ++i) t[i] = create_thread(F_R, i + 1, 30);
    CHECK_EQ(sys(0x29, 0, 20, 0, 0), 64);                           /* main above them while starting them */
    for (uint32_t i = 0; i < 3; ++i) sys(0x22, t[i], i + 1, 0, 0);
    CHECK_EQ(ntrace, 0);
    CHECK_EQ(sys(0x29, 0, 64, 0, 0), 20);                           /* main gives way: they rotate */
    log_c('|');
    /* suspend / resume */
    uint32_t s = create_thread(F_R, 4, 70);
    sys(0x22, s, 9, 0, 0);
    CHECK_EQ(sys(0x37, s, 0, 0, 0), s);
    CHECK_EQ(sys(0x30, s, STATUS, 0, 0), 0x08);
    CHECK_EQ(ld(STATUS + 4), F_R);
    CHECK_EQ(ld(STATUS + 20), 70);
    CHECK_EQ(sys(0x39, s, 0, 0, 0), s);
    CHECK_EQ(sys(0x30, s, STATUS, 0, 0), 0x02);
    CHECK_EQ(sys(0x29, s, 10, 0, 0), 70);  /* ChangeThreadPriority -> old: s now preempts */
    log_c('|');
    /* sleep / wakeup counter */
    uint32_t me = sys(0x2f, 0, 0, 0, 0);
    CHECK_EQ(sys(0x33, s, 0, 0, 0), (uint32_t)-1); /* dormant now */
    (void)me;
    /* semaphores */
    uint32_t m = create_sema(2, 2);
    CHECK_EQ(sys(0x45, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x45, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x45, m, 0, 0, 0), (uint32_t)-1);
    CHECK_EQ(sys(0x42, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x44, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x42, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x42, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x42, m, 0, 0, 0), (uint32_t)-1);  /* at max_count: refused */
    CHECK_EQ(k.sema_overflows, 1);
    CHECK_EQ(sys(0x45, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x45, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x45, m, 0, 0, 0), (uint32_t)-1);  /* count stayed 2 */
    CHECK_EQ(sys(0x41, m, 0, 0, 0), m);
    CHECK_EQ(sys(0x44, m, 0, 0, 0), (uint32_t)-1); /* deleted */
    sys_exit(0);
}

/* G: a waiter released with an error by DeleteSema; ReleaseWaitThread. */
static uint32_t wsema;
static void f_w(Ps2Ctx* cc) {
    (void)cc;
    uint32_t r = sys(0x44, wsema, 0, 0, 0);
    log_c(r == (uint32_t)-1 ? 'e' : 'k');
    r = sys(0x32, 0, 0, 0, 0); /* SleepThread */
    log_c(r == (uint32_t)-1 ? 'r' : 'w');
}
static void f_main_w(Ps2Ctx* cc) {
    (void)cc;
    wsema = create_sema(0, 1);
    uint32_t t = create_thread(F_W, 1, 10);
    sys(0x22, t, 0, 0, 0);                  /* waits on wsema */
    CHECK_EQ(sys(0x30, t, STATUS, 0, 0), 0x04);
    CHECK_EQ(ld(STATUS + 36), 2);           /* waitType TSW_SEMA */
    CHECK_EQ(ld(STATUS + 40), wsema);
    sys(0x41, wsema, 0, 0, 0);              /* DeleteSema: waiter gets -1, runs (prio 10), sleeps */
    CHECK_EQ(ld(STATUS + 36), 2);           /* (old copy) */
    CHECK_EQ(sys(0x30, t, STATUS, 0, 0), 0x04);
    CHECK_EQ(ld(STATUS + 36), 1);           /* TSW_SLEEP */
    CHECK_EQ(sys(0x2d, t, 0, 0, 0), t);     /* ReleaseWaitThread */
    sys(0x33, t, 0, 0, 0);
    sys_exit(0);
}

/* H: a fault inside a thread reaches the caller's handler on its own stack. */
static void f_faulty(Ps2Ctx* cc) { (void)cc; log_c('f'); (void)ps2_ld(&c, 0x05000000u, 4, 0, 0x1234); }
static void f_main_f(Ps2Ctx* cc) {
    (void)cc;
    uint32_t t = create_thread(F_FAULTY, 1, 10);
    sys(0x22, t, 0, 0, 0);
    log_c('X');
}

/* I: every thread waits forever: deadlock reported. */
static void f_main_d(Ps2Ctx* cc) {
    (void)cc;
    uint32_t m = create_sema(0, 1);
    sys(0x44, m, 0, 0, 0);
}

/* J: libkernel's kernel patch: TLB entries of SLPS-25174's table checked
 * against the fixed map; SetSyscall to a user function; GetEntryAddress. */
static void f_copy(Ps2Ctx* cc) { (void)cc; c.gpr[V0][0] = 0x99; log_c('C'); }
static void f_main_t(Ps2Ctx* cc) {
    (void)cc;
    c.gpr[T0][0] = 0x7;
    CHECK_EQ(sys(0x56, 0, 0, 0x70000000u, 0x80000007u), 0);  /* scratchpad */
    c.gpr[T0][0] = 0x1f1f;
    sys(0x56, 1, 0x6000, 0xffff8000u, 0x1e1f);                /* kernel-only mapping */
    c.gpr[T0][0] = 0x400053;
    sys(0x56, 2, 0, 0x10000000u, 0x400017);                  /* I/O */
    c.gpr[T0][0] = 0x503f;
    sys(0x56, 3, 0x7e000, 0x30100000u, 0x403f);              /* uncached accelerated RAM */
    c.gpr[T0][0] = 0x301f;
    sys(0x56, 4, 0x7e000, 0x80000u, 0x201f);                 /* cached RAM */
    CHECK_EQ(k.unsupported[PS2_KU_TLB], 0);
    c.gpr[T0][0] = 0x301f;
    sys(0x56, 5, 0x7e000, 0x00400000u, 0x201f);              /* 0x400000 -> 0x80000: not the fixed map */
    CHECK_EQ(k.unsupported[PS2_KU_TLB], 2);
    sys(0x74, 0x5a, F_COPY, 0, 0);                            /* SetSyscall(0x5a, user function) */
    CHECK_EQ(sys(0x5a, 1, 2, 3, 0), 0x99);
    CHECK_EQ(sys(0x5b, 0x55, 0, 0, 0), 0x80000055u);
    CHECK_EQ(ld(0x80015000u + 4 * 0x5a), F_COPY);              /* table read by libkernel (DEC-187) */
    CHECK_EQ(ld(0x80015000u + 4 * 0x5b), 0x8000005bu);        /* others: tokens of GetEntryAddress */
    sys(0x74, 0x55, 0x80000055u, 0, 0);                       /* kernel address: native service */
    sys_exit(0);
}

/* K: GS: VSINT/FIELD in CSR, GS interrupt when IMR unmasks VSINT; INTC
 * registers; DMAC handler on channel 2 completion. */
static void f_gshandler(Ps2Ctx* cc) { (void)cc; log_c('G'); ps2_st(&c, 0x12001000u, 8, 8, 0); /* clear VSINT */ }
static void f_dmahandler(Ps2Ctx* cc) { (void)cc; CHECK_EQ(c.gpr[A0][0], 2); log_c('D'); }
static void f_main_g(Ps2Ctx* cc) {
    (void)cc;
    uint64_t csr0 = ps2_ld(&c, 0x12001000u, 8, 0, 0);
    sys(0x10, PS2_INTC_GS, F_GSHANDLER, 0, 0);
    sys(0x14, PS2_INTC_GS, 0, 0, 0);
    sys(0x71, 0x7f00, 0, 0, 0);                              /* GsPutIMR: everything masked */
    uint64_t t0 = c.clock;
    while (c.clock < t0 + 4920116u) block(1000);
    uint64_t csr1 = ps2_ld(&c, 0x12001000u, 8, 0, 0);
    CHECK_EQ(csr1 & 8, 8);                                   /* VSINT */
    CHECK_EQ((csr0 ^ csr1) >> 13 & 1, 1);                    /* FIELD toggled */
    CHECK_EQ(ntrace, 0);                                     /* masked: no GS interrupt */
    ps2_st(&c, 0x12001000u, 8, 8, 0);                        /* clear VSINT */
    sys(0x71, 0x7700, 0, 0, 0);                              /* unmask VSMSK (bit 11) */
    while (c.clock < t0 + 2u * 4920116u) block(1000);
    CHECK_EQ(ntrace, 1);
    /* INTC registers */
    CHECK_EQ(ps2_ld(&c, PS2_INTC_MASK, 4, 0, 0), 1u << PS2_INTC_GS);
    ps2_st(&c, PS2_INTC_MASK, 4, 1u << 9, 0);                /* toggle */
    CHECK_EQ(ps2_ld(&c, PS2_INTC_MASK, 4, 0, 0), (1u << PS2_INTC_GS) | (1u << 9));
    CHECK_EQ(ps2_ld(&c, PS2_INTC_STAT, 4, 0, 0) & 0xc, 0xc);  /* VBLANK start and end seen, unmasked */
    ps2_st(&c, PS2_INTC_STAT, 4, 0x4, 0);
    CHECK_EQ(ps2_ld(&c, PS2_INTC_STAT, 4, 0, 0) & 0xc, 0x8);
    /* DMAC: channel 2 handler, after a one-quadword normal transfer */
    sys(0x12, 2, F_DMAHANDLER, 0, 0);
    CHECK_EQ(sys(0x16, 2, 0, 0, 0), 1);                      /* _EnableDmac: CIM2 */
    ps2_st(&c, 0x00210000u, 8, UINT64_C(0x8000), 0);         /* empty GIF packet, EOP */
    ps2_st(&c, 0x00210008u, 8, 0, 0);
    ps2_st(&c, PS2_HW_D2_MADR, 4, 0x00210000u, 0);
    ps2_st(&c, PS2_HW_D2_QWC, 4, 1, 0);
    ps2_st(&c, PS2_HW_D2_CHCR, 4, 0x101, 0);
    block(1);
    CHECK_EQ(ntrace, 2);
    CHECK_EQ(trace[1], 'D');
    CHECK_EQ(ps2_ld(&c, PS2_HW_D_STAT, 4, 0, 0) & 4, 0);     /* CIS2 cleared by the kernel */
    sys_exit(0);
}

/* H: chain order (next == 0 puts the handler at the head), VBLANK end
 * 22 lines after VBLANK start. */
#define F_MAIN_H 0x00101600u
#define F_H1 0x00101700u
#define F_H2 0x00101800u
#define F_HE 0x00101900u
static void f_h1(Ps2Ctx* cc) { (void)cc; log_c('1'); if (!ld(DATA + 16)) st(DATA + 16, (uint32_t)c.clock); c.gpr[V0][0] = 0; }
static void f_h2(Ps2Ctx* cc) { (void)cc; log_c('2'); c.gpr[V0][0] = 0; }
static void f_he(Ps2Ctx* cc) {
    (void)cc;
    CHECK_EQ(c.gpr[A0][0], PS2_INTC_VBLANK_E);
    log_c('e');
    if (!ld(DATA + 12)) st(DATA + 12, (uint32_t)c.clock);
    c.gpr[V0][0] = 0;
}
static void f_main_h(Ps2Ctx* cc) {
    (void)cc;
    CHECK(sys(0x10, PS2_INTC_VBLANK_S, F_H1, (uint32_t)-1, 0) > 0); /* next != 0: end of the chain */
    CHECK(sys(0x10, PS2_INTC_VBLANK_S, F_H2, 0, 0) > 0);            /* next == 0: head */
    CHECK(sys(0x10, PS2_INTC_VBLANK_E, F_HE, 0, 0) > 0);
    sys(0x14, PS2_INTC_VBLANK_S, 0, 0, 0);
    sys(0x14, PS2_INTC_VBLANK_E, 0, 0, 0);
    while (ld(DATA + 12) == 0) block(7);
    sys_exit(0);
}

/* Q: no preemption at equal priority: StartThread of a thread of the same
 * priority as the caller does not switch. */
#define F_MAIN_Q 0x00101a00u
#define F_Q 0x00101b00u
static uint32_t qsema;
static void f_q(Ps2Ctx* cc) { (void)cc; log_c('x'); sys(0x42, qsema, 0, 0, 0); }
static void f_main_q(Ps2Ctx* cc) {
    (void)cc;
    qsema = create_sema(0, 1);
    uint32_t t = create_thread(F_Q, 1, 64); /* main runs at 64 too */
    sys(0x22, t, 0, 0, 0);
    log_c('m');
    sys(0x44, qsema, 0, 0, 0);
    log_c('e');
    sys_exit(0);
}

/* I: idle-wait loops (DEC-039). The loops have the shape the recompiler
 * marks (ir/idle.hpp) and the markers it emits: SLPS-25174's VBLANK wait at
 * 0x101f50 (lw INTC_STAT; andi 4; bne out; lw flag; beq loop), first with the
 * VBLANK cause masked (the INTC bit ends the loop), then with a handler that
 * sets the flag; last a loop on timer 0, whose value follows the clock (no
 * skip allowed). Run with and without the markers: every clock the program
 * sees must be the same. */
#define F_MAIN_I 0x00101c00u
#define F_IHANDLER 0x00101d00u
static int idle_markers;
static uint64_t idle_trace[8];
static void f_ihandler(Ps2Ctx* cc) { (void)cc; st(DATA + 28, 1); st(DATA + 20, (uint32_t)c.clock); c.gpr[V0][0] = 0; }
static void idle_poll(uint32_t flag) {
    if (idle_markers) PS2_IDLE_ENTER(&c);
    for (;;) {
        PS2_BLOCK(&c, 0x101f50u, 3u);
        if (ld(PS2_INTC_STAT) & 4u) break;
        PS2_BLOCK(&c, 0x101f60u, 2u);
        if (ld(flag)) break;
        if (idle_markers) PS2_IDLE(&c, 0x101f50u);
    }
}
static void f_main_i(Ps2Ctx* cc) {
    (void)cc;
    int n = 0;
    for (int f = 0; f < 3; ++f) {
        st(PS2_INTC_STAT, 1u << PS2_INTC_VBLANK_S); /* write 1 to clear, as the game */
        idle_poll(DATA + 24);                       /* never set */
        idle_trace[n++] = c.clock;
    }
    sys(0x10, PS2_INTC_VBLANK_S, F_IHANDLER, 0, 0);
    sys(0x14, PS2_INTC_VBLANK_S, 0, 0, 0);
    for (int f = 0; f < 3; ++f) {
        st(DATA + 28, 0);
        idle_poll(DATA + 28);
        idle_trace[n++] = c.clock;
    }
    uint64_t before = c.idle_skipped;
    st(PS2_TIMER_BASE + 0x10u, 0x80u); /* T0_MODE: count enable, bus clock */
    st(PS2_TIMER_BASE, 0);             /* T0_COUNT */
    if (idle_markers) PS2_IDLE_ENTER(&c);
    for (;;) {
        PS2_BLOCK(&c, 0x2000u, 4u);
        if (ld(PS2_TIMER_BASE) >= 30000u) break;
        if (idle_markers) PS2_IDLE(&c, 0x2000u);
    }
    idle_trace[n++] = c.clock;
    idle_trace[n++] = c.idle_skipped - before;
    sys_exit(0);
}

/* W: timer 2 interrupts (DEC-187), used as Budokai 2's libkernel does: the
 * overflow of the bus / 256 clock counts the high part of a system clock.
 * The handler reads its flag in MODE and clears it by writing it back. */
#define F_MAIN_TM 0x00101e00u
#define F_WHANDLER 0x00101f00u
#define T2 (PS2_TIMER_BASE + 0x1000u)
static uint64_t t_at[3], t_start;
static int t_n;
static void f_whandler(Ps2Ctx* cc) {
    (void)cc;
    CHECK_EQ((uint32_t)c.gpr[A0][0], PS2_INTC_TIMER0 + 2);
    uint32_t mode = ld(T2 + 0x10u);
    CHECK_EQ(mode, 0x282u | PS2_TIM_OVFF);
    st(T2 + 0x10u, mode & ~(uint32_t)PS2_TIM_EQUF);
    CHECK_EQ(ld(T2 + 0x10u), 0x282u);
    if (t_n < 3) t_at[t_n] = c.clock;
    ++t_n;
    c.gpr[V0][0] = 0;
}
static void f_main_tm(Ps2Ctx* cc) {
    (void)cc;
    t_n = 0;
    sys(0x10, PS2_INTC_TIMER0 + 2, F_WHANDLER, 0, 0);
    sys(0x14, PS2_INTC_TIMER0 + 2, 0, 0, 0);
    st(T2, 0xfff0u);
    t_start = c.clock;
    st(T2 + 0x10u, 0x282u | PS2_TIM_EQUF | PS2_TIM_OVFF);
    while (t_n < 2) block(5);
    st(T2 + 0x10u, 0); /* stopped: no third one */
    for (uint64_t e = c.clock + 40000000u; c.clock < e;) block(1000);
    sys_exit(0);
}

/* ps2_idle on its own: skip only after two back edges of the same loop with
 * no event point and no clock-dependent read in between, never past the
 * deadline, never after a re-entry. */
static void idle_unit(void) {
    Ps2Ctx x;
    memset(&x, 0, sizeof x);
    x.deadline = 1000;
    x.clock = 10;
    ps2_idle(&x, 5);
    CHECK_EQ(x.clock, 10);   /* first back edge: recorded only */
    x.clock = 20;
    ps2_idle(&x, 5);
    CHECK_EQ(x.clock, 990);  /* 97 iterations of 10 cycles; the next one ends at the deadline */
    CHECK_EQ(x.idle_skipped, 970);
    x.clock = 1000;
    ps2_idle(&x, 5);         /* deadline reached: nothing to skip */
    CHECK_EQ(x.clock, 1000);
    x.deadline = 2000;
    PS2_IDLE_ENTER(&x);      /* a new entry into the loop */
    x.clock = 1005;
    ps2_idle(&x, 5);
    CHECK_EQ(x.clock, 1005); /* the span since the last back edge is not one iteration */
    x.clock = 1015;
    ++x.idle_seq;            /* event point or clock-dependent read in the iteration */
    ps2_idle(&x, 5);
    CHECK_EQ(x.clock, 1015);
    x.clock = 1025;
    ps2_idle(&x, 6);         /* another loop */
    CHECK_EQ(x.clock, 1025);
    x.clock = 1035;
    ps2_idle(&x, 6);
    CHECK_EQ(x.clock, 1995);
    x.deadline = UINT64_MAX; /* no kernel: no event will come, nothing skipped */
    x.clock = 2005;
    ps2_idle(&x, 6);
    CHECK_EQ(x.clock, 2005);
    x.clock = 2015;
    ps2_idle(&x, 6);
    CHECK_EQ(x.clock, 2015);
}

static void f_main_alarm(Ps2Ctx* cc);
static const Ps2FuncEntry funcs[] = {
    {F_MAIN_A, f_main_a}, {F_A1, f_a1}, {F_A2, f_a2}, {F_MAIN_V, f_main_v}, {F_VHANDLER, f_vhandler},
    {F_MAIN_P, f_main_p}, {F_P_HIGH, f_p_high}, {F_MAIN_S, f_main_s}, {F_ALARM, f_alarm}, {F_MAIN_R, f_main_r},
    {F_R, f_r}, {F_MAIN_F, f_main_f}, {F_FAULTY, f_faulty}, {F_MAIN_D, f_main_d}, {F_MAIN_T, f_main_t},
    {F_COPY, f_copy}, {F_MAIN_G, f_main_g}, {F_GSHANDLER, f_gshandler}, {F_DMAHANDLER, f_dmahandler},
    {F_MAIN_W, f_main_w}, {F_W, f_w}, {F_MAIN_H, f_main_h}, {F_H1, f_h1}, {F_H2, f_h2}, {F_HE, f_he},
    {F_MAIN_Q, f_main_q}, {F_Q, f_q}, {F_MAIN_I, f_main_i}, {F_IHANDLER, f_ihandler}, {F_MAIN_TM, f_main_tm}, {F_WHANDLER, f_whandler},
};
#define F_MAIN_ALARM 0x00101500u
static Ps2FuncEntry table[sizeof funcs / sizeof funcs[0] + 1];

static int by_addr(const void* x, const void* y) {
    uint32_t a = ((const Ps2FuncEntry*)x)->addr, b = ((const Ps2FuncEntry*)y)->addr;
    return a < b ? -1 : a > b;
}
static uint8_t* ram;
/* host VBLANK hook (DEC-028): counts its calls, stops the run at hook_stop */
static uint64_t hook_calls, hook_bad, hook_stop;
static int hook_on;
static void vblank_hook(Ps2Ctx* cc, void* user) {
    CHECK(user == &hook_calls);
    ++hook_calls;
    if (k.vblank_count != hook_calls || !(k.intc_stat & 1u << PS2_INTC_VBLANK_S)) ++hook_bad; /* called once the VBLANK is set */
    if (hook_calls == hook_stop) ps2_fault(cc, PS2_FAULT_STOP, 0, 0);
}
static int run(uint32_t entry, uint32_t main_prio) {
    static uint8_t spr[PS2_SPR_SIZE];
    memset(&c, 0, sizeof c);
    memset(&k, 0, sizeof k);
    memset(ram, 0, PS2_RAM_SIZE);
    c.ram = ram;
    c.spr = spr;
    c.funcs = table;
    c.func_count = sizeof table / sizeof table[0];
    c.fault = on_fault;
    ntrace = 0;
    trace[0] = 0;
    fault_kind = 0;
    k.main_prio = main_prio;
    k.idle_limit = (uint64_t)PS2_EE_HZ; /* 1 s of guest time */
    ps2_kernel_install(&c, &k);
    memset(vram, 0, (size_t)PS2_GS_VRAM_WORDS * 4);
    ps2_gs_init(&gs, vram);
    ps2_hw_install(&c, &hw, &gs);
    if (hook_on) { k.vblank_hook = vblank_hook; k.vblank_user = &hook_calls; }
    if (setjmp(jb) == 0) ps2_kernel_run(&c, &k, entry);
    ps2_kernel_free(&k);
    return fault_kind;
}

/* ---- native replacement of recompiled functions (DEC-076) */
static Ps2Fn ov_orig[2];
static void ov_a(Ps2Ctx* x) { x->gpr[2][0] = x->gpr[4][0] + x->gpr[11][0]; }  /* v0 = a0 + t3 */
static void ov_b(Ps2Ctx* x) { x->gpr[2][0] = 0xb; }
static void ov_native(Ps2Ctx* x) {                                              /* wraps ov_a */
    ov_orig[0](x);
    x->gpr[2][0] += 1000;
}
static void test_override(void) {
    static const Ps2FuncEntry t[2] = {{0x1000, ov_a}, {0x2000, ov_b}};
    static const Ps2Override ov[2] = {{0x1000, ov_native}, {0x3000, ov_b}};
    Ps2FuncEntry* nt = ps2_override_table(t, 2, ov, 2, ov_orig);
    CHECK(nt != NULL);
    if (!nt) return;
    CHECK(ov_orig[0] == ov_a && ov_orig[1] == NULL); /* 0x3000 is not a function: ignored */
    CHECK(nt[0].fn == ov_native && nt[1].fn == ov_b && t[0].fn == ov_a);
    Ps2Ctx x;
    memset(&x, 0, sizeof x);
    x.funcs = nt;
    x.func_count = 2;
    const int32_t args[8] = {5, 0, 0, 0, 0, 0, 0, -3};
    CHECK_EQ(ps2_guest_call(&x, 0x1000, 0x1234, 8, args), 1002u);
    CHECK(x.gpr[11][0] == (uint64_t)-3); /* sign-extended like a 32-bit register */
    CHECK_EQ(ps2_guest_call(&x, 0x2000, 0x1234, 0, NULL), 0xbu);
    CHECK_EQ(x.depth, 0u);
    free(nt);
}

int main(void) {
    ram = calloc(PS2_RAM_SIZE, 1);
    vram = calloc(PS2_GS_VRAM_WORDS, 4);
    if (!ram || !vram) return 2;
    memcpy(table, funcs, sizeof funcs);
    table[sizeof funcs / sizeof funcs[0]] = (Ps2FuncEntry){F_MAIN_ALARM, f_main_alarm};
    qsort(table, sizeof table / sizeof table[0], sizeof table[0], by_addr); /* the runtime looks functions up by binary search */
#define RUN(entry, prio) run(entry, prio)

    CHECK_EQ(RUN(F_MAIN_A, 64), PS2_FAULT_EXIT);
    CHECK_EQ(fault_addr, 5);
    printf("priorities: %s\n", trace);
    CHECK(strcmp(trace, "b1ascmb2") == 0);

    CHECK_EQ(RUN(F_MAIN_V, 64), PS2_FAULT_EXIT);
    CHECK_EQ(ld(DATA), 10);
    CHECK_EQ(k.vblank_count, 10);
    /* 10th VBLANK start: floor(10 * 4920115.2) */
    CHECK_EQ(ld(DATA + 4), 49201152u);
    CHECK(k.idle_cycles > 49000000u);
    /* host VBLANK hook: once per VBLANK; PS2_FAULT_STOP from it ends the run
     * before the guest handler of that VBLANK */
    hook_on = 1; hook_calls = hook_bad = 0; hook_stop = 0;
    CHECK_EQ(RUN(F_MAIN_V, 64), PS2_FAULT_EXIT);
    CHECK_EQ(hook_calls, 10);
    CHECK_EQ(hook_bad, 0);
    CHECK_EQ(ld(DATA), 10);
    hook_calls = 0; hook_stop = 4;
    CHECK_EQ(RUN(F_MAIN_V, 64), PS2_FAULT_STOP);
    CHECK_EQ(hook_calls, 4);
    CHECK_EQ(k.vblank_count, 4);
    CHECK_EQ(ld(DATA), 3);
    hook_on = 0;

    CHECK_EQ(RUN(F_MAIN_P, 64), PS2_FAULT_EXIT);
    CHECK_EQ(ld(DATA + 8), 4920118u); /* first block boundary at or after the VBLANK at 4920115 (7-cycle blocks) */
    CHECK(ld(DATA + 4) >= 4920118u + 3u * 4920116u); /* second call: only after ei */
    CHECK_EQ(k.idle_cycles, 0);

    CHECK_EQ(RUN(F_MAIN_S, 64), PS2_FAULT_EXIT);
    printf("preemption: %s\n", trace);
    CHECK(strcmp(trace, "HLHLHL") == 0);

    CHECK_EQ(RUN(F_MAIN_ALARM, 64), PS2_FAULT_EXIT);
    CHECK_EQ(k.interrupts, 1);

    CHECK_EQ(RUN(F_MAIN_R, 64), PS2_FAULT_EXIT);
    printf("rotation: %s\n", trace);
    CHECK(strcmp(trace, "123123123|" "999|") == 0);

    CHECK_EQ(RUN(F_MAIN_W, 64), PS2_FAULT_EXIT);
    printf("release: %s\n", trace);
    CHECK(strcmp(trace, "er") == 0);

    CHECK_EQ(RUN(F_MAIN_F, 64), PS2_FAULT_ADDRESS);
    CHECK_EQ(fault_pc, 0x1234);
    CHECK_EQ(fault_addr, 0x05000000u);
    CHECK(strcmp(trace, "f") == 0);

    CHECK_EQ(RUN(F_MAIN_D, 64), PS2_FAULT_DEADLOCK);

    CHECK_EQ(RUN(F_MAIN_T, 64), PS2_FAULT_EXIT);
    CHECK(strcmp(trace, "C") == 0);
    CHECK_EQ(k.sys_override[0x55], 0x80000055u);

    CHECK_EQ(RUN(F_MAIN_G, 64), PS2_FAULT_EXIT);
    printf("gs/dmac: %s\n", trace);

    CHECK_EQ(RUN(F_MAIN_H, 64), PS2_FAULT_EXIT);
    printf("chain/vblank end: %s\n", trace);
    CHECK(strcmp(trace, "21e") == 0);
    /* VBLANK start at 4920115 (handler at the next 7-cycle block boundary);
     * end 22 lines later: 22 * 24600576 * 2 / (5 * 525) = 412352 cycles */
    CHECK(ld(DATA + 16) >= 4920115u && ld(DATA + 16) < 4920115u + 7u);
    CHECK(ld(DATA + 12) >= 4920115u + 412352u && ld(DATA + 12) < 4920115u + 412352u + 7u);

    CHECK_EQ(RUN(F_MAIN_Q, 64), PS2_FAULT_EXIT);
    printf("equal priority: %s\n", trace);
    CHECK(strcmp(trace, "mxe") == 0);

    idle_unit();
    {
        uint64_t ref[8], ref_int, ref_vbl;
        idle_markers = 0;
        CHECK_EQ(RUN(F_MAIN_I, 64), PS2_FAULT_EXIT);
        memcpy(ref, idle_trace, sizeof ref);
        ref_int = k.interrupts;
        ref_vbl = k.vblank_count;
        CHECK_EQ(c.idle_skipped, 0);
        CHECK_EQ(ref[0], 4920115u + 3u); /* first 3-cycle block boundary at or after the VBLANK, INTC bit seen there */
        CHECK(ref[3] > ref[2] && ref[5] > ref[4]);
        idle_markers = 1;
        CHECK_EQ(RUN(F_MAIN_I, 64), PS2_FAULT_EXIT);
        for (int i = 0; i < 7; ++i) CHECK_EQ(idle_trace[i], ref[i]); /* same clock at every exit */
        CHECK_EQ(idle_trace[7], 0);                                  /* timer loop: never skipped */
        CHECK_EQ(k.interrupts, ref_int);
        CHECK_EQ(k.vblank_count, ref_vbl);
        printf("idle loops: %llu of %llu cycles skipped\n", (unsigned long long)c.idle_skipped, (unsigned long long)c.clock);
        CHECK(c.idle_skipped > c.clock / 10u * 9u);
        idle_markers = 0;
    }

    CHECK_EQ(RUN(F_MAIN_TM, 64), PS2_FAULT_EXIT);
    CHECK_EQ(t_n, 2);
    CHECK(t_at[0] - t_start >= 16u * 512u && t_at[0] - t_start < 16u * 512u + 40u);
    CHECK(t_at[1] - t_at[0] >= 65536u * 512u - 40u && t_at[1] - t_at[0] <= 65536u * 512u + 40u);

    test_override();
    printf("kernel: %d checks, %d failures\n", checks, failures);
    free(vram);
    free(ram);
    return failures ? 1 : 0;
}
