/* FR : Noyau EE natif : threads, sémaphores, interruptions, appels système. */
#include "runtime/ps2_kernel.h"

#include "platform/ps2_fiber.h"
#include "runtime/ps2_hw.h"

#include <stdlib.h>
#include <string.h>

enum { V0 = 2, V1 = 3, A0 = 4, A1 = 5, A2 = 6, A3 = 7, T0 = 8, GP = 28, SP = 29, RA = 31 };
#define SIO_TXFIFO 0x1000f180u /* EE serial port transmit register (debug console) */

/* thread states and wait types (ps2sdk kernel.h) */
#define THS_RUN 0x01u
#define THS_READY 0x02u
#define THS_WAIT 0x04u
#define THS_SUSPEND 0x08u
#define THS_WAITSUSPEND 0x0cu
#define THS_DORMANT 0x10u
#define TSW_NONE 0u
#define TSW_SLEEP 1u
#define TSW_SEMA 2u

/* Estimates (to confirm): stack space the kernel keeps at the top of a
 * thread stack, VBLANK length in lines. */
#define THREAD_STACK_RESERVE 0x2a0u
#define VBLANK_LINES_NTSC 22u
#define VBLANK_LINES_PAL 25u

static Ps2Kernel* K(Ps2Ctx* c) { return (Ps2Kernel*)c->user; }
static uint32_t arg(Ps2Ctx* c, int r) { return (uint32_t)c->gpr[r][0]; }
static void ret(Ps2Ctx* c, uint32_t v) { c->gpr[V0][0] = ps2_sext32(v); }
static uint32_t rd32(Ps2Ctx* c, uint32_t a, uint32_t pc) { return (uint32_t)ps2_ld(c, a, 4, 0, pc); }
static void wr32(Ps2Ctx* c, uint32_t a, uint32_t v, uint32_t pc) { ps2_st(c, a, 4, v, pc); }

/* ---- video timing --------------------------------------------------------
 * Field period in fifths of a cycle (exact): NTSC 294912000 * 1001 / 60000
 * = 4920115.2 cycles (59.94 Hz), PAL 294912000 / 50 (or the NTSC period
 * with pal60, DEC-130). Lines per frame (x2): NTSC 525, PAL 625. */
static uint64_t period5(const Ps2Kernel* k) {
    return k->pal && !k->pal60 ? (uint64_t)PS2_EE_HZ / 50u * 5u : (uint64_t)PS2_EE_HZ * 1001u * 5u / 60000u;
}
static uint64_t lines_to_cycles(const Ps2Kernel* k, uint64_t lines) {
    return lines * period5(k) * 2u / (5u * (k->pal ? 625u : 525u));
}
static uint64_t next_vbs(const Ps2Kernel* k) { return k->next_vbs / 5u; } /* next_vbs is kept in fifths */

static uint64_t next_event(const Ps2Kernel* k) {
    uint64_t e = next_vbs(k);
    if (k->next_vbe < e) e = k->next_vbe;
    for (int i = 0; i < PS2_K_ALARMS; ++i)
        if (k->alarms[i].used == 1 && k->alarms[i].at < e) e = k->alarms[i].at;
    if (k->ext_next_event) {
        uint64_t x = k->ext_next_event(k->ext_user);
        if (x < e) e = x;
    }
    uint64_t t = ps2_timer_next(&k->timers);
    if (t < e) e = t;
    return e;
}

/* ---- scheduling ---------------------------------------------------------- */
static void save_regs(Ps2Ctx* c, Ps2KThread* t) {
    memcpy(t->regs, c, sizeof t->regs);
    t->depth = c->depth;
    t->intr_disabled = c->intr_disabled;
}
static void load_regs(Ps2Ctx* c, const Ps2KThread* t) {
    memcpy(c, t->regs, sizeof t->regs);
    c->depth = t->depth;
    c->intr_disabled = t->intr_disabled;
}
static int32_t tid_of(const Ps2Kernel* k, const Ps2KThread* t) { return (int32_t)(t - k->threads); }
static Ps2KThread* thread(Ps2Kernel* k, int32_t id) {
    if (id == 0) return k->cur; /* TH_SELF */
    if (id < 1 || id >= PS2_K_THREADS || !k->threads[id].used) return NULL;
    return &k->threads[id];
}

static Ps2KThread* best_ready(Ps2Kernel* k) {
    Ps2KThread* b = NULL;
    for (int i = 1; i < PS2_K_THREADS; ++i) {
        Ps2KThread* t = &k->threads[i];
        if (t->used && t->status == THS_READY && (!b || t->prio < b->prio || (t->prio == b->prio && t->seq < b->seq))) b = t;
    }
    return b;
}
static void make_ready(Ps2Kernel* k, Ps2KThread* t) {
    t->status = THS_READY;
    t->seq = ++k->seq;
    k->need_resched = 1;
}
static void release_wait(Ps2Kernel* k, Ps2KThread* t, int32_t result) {
    t->wait_type = TSW_NONE;
    t->wait_id = 0;
    t->wait_result = result;
    if (t->status == THS_WAITSUSPEND) t->status = THS_SUSPEND;
    else make_ready(k, t);
}

static void fiber_switch(Ps2Kernel* k, Ps2Fiber* from, Ps2Fiber* to, int final) {
    k->running = to;
    ps2_fiber_switch(from, to, final);
}

/* From the running thread's fiber: continue `to` (NULL: idle loop on the
 * host stack). Returns when the current thread is scheduled again. */
static void switch_to(Ps2Ctx* c, Ps2Kernel* k, Ps2KThread* to) {
    Ps2KThread* from = k->cur;
    save_regs(c, from);
    int final = !from->used || from->status == THS_DORMANT;
    ++k->switches;
    if (to) {
        to->status = THS_RUN;
        k->cur = to;
        load_regs(c, to);
        fiber_switch(k, from->fiber, to->fiber, final);
    } else {
        k->cur = NULL;
        fiber_switch(k, from->fiber, k->main_fiber, final);
    }
    /* resumed: whoever scheduled us loaded our registers */
}

/* After a kernel service or interrupts, in thread context: give the CPU to
 * a higher-priority ready thread, or to any thread if the current one can
 * no longer run. Deferred while handlers run. */
static void resched(Ps2Ctx* c, Ps2Kernel* k) {
    if (k->in_handler || !k->cur) { k->need_resched = 1; return; }
    k->need_resched = 0;
    Ps2KThread* cur = k->cur;
    Ps2KThread* b = best_ready(k);
    if (cur->used && cur->status == THS_RUN) {
        if (!b || b->prio >= cur->prio) return;
        cur->status = THS_READY; /* preempted: keeps its place at the head of its priority */
    }
    switch_to(c, k, b);
}

static void need_thread(Ps2Ctx* c, Ps2Kernel* k, uint32_t pc, int32_t n) {
    if (!k->cur || k->in_handler) ps2_fault(c, PS2_FAULT_SYSCALL, pc, (uint32_t)n); /* blocking outside a thread */
}

/* Blocks the current thread; returns the wait result when released. */
static int32_t block(Ps2Ctx* c, Ps2Kernel* k, uint32_t type, uint32_t id) {
    Ps2KThread* t = k->cur;
    t->status = THS_WAIT;
    t->wait_type = type;
    t->wait_id = id;
    t->seq = ++k->seq; /* waiting order (FIFO wake-up, to confirm) */
    resched(c, k);
    return t->wait_result;
}

static void thread_main(void* p) {
    Ps2KThread* t = (Ps2KThread*)p;
    Ps2Kernel* k = t->k;
    Ps2Ctx* c = k->c;
    ps2_call(c, t->func, t->func);
    /* the entry function returned: same as ExitThread */
    t->status = THS_DORMANT;
    resched(c, k);
    abort(); /* a dormant thread is never resumed (StartThread restarts its fiber) */
}

static void start_thread(Ps2Kernel* k, Ps2KThread* t, uint32_t a) {
    memset(t->regs, 0, sizeof t->regs);
    Ps2Ctx* r = (Ps2Ctx*)(void*)t->regs; /* same layout as the start of Ps2Ctx */
    r->gpr[A0][0] = ps2_sext32(a);
    r->gpr[GP][0] = ps2_sext32(t->gp);
    r->gpr[SP][0] = ps2_sext32(t->stack + t->stack_size - THREAD_STACK_RESERVE);
    t->depth = 0;
    t->intr_disabled = 0;
    t->arg = a;
    t->prio = t->init_prio;
    t->wakeup_count = 0;
    t->wait_type = TSW_NONE;
    if (t->fiber) ps2_fiber_reset(t->fiber, thread_main, t);
    else t->fiber = ps2_fiber_create(k->fiber_stack, thread_main, t);
    make_ready(k, t);
}

/* ---- interrupts ---------------------------------------------------------- */
static int32_t call_handler(Ps2Ctx* c, Ps2Kernel* k, uint32_t func, uint32_t gp, uint32_t a0, uint32_t a1, uint32_t a2) {
    uint8_t save[offsetof(Ps2Ctx, ram)];
    memcpy(save, c, sizeof save);
    uint32_t depth = c->depth, dis = c->intr_disabled;
    c->gpr[A0][0] = ps2_sext32(a0);
    c->gpr[A1][0] = ps2_sext32(a1);
    c->gpr[A2][0] = ps2_sext32(a2);
    c->gpr[GP][0] = ps2_sext32(gp);
    c->gpr[SP][0] = ps2_sext32(k->intr_sp);
    c->gpr[RA][0] = 0;
    c->intr_disabled = 1; /* EXL: ei inside the handler does not allow nesting (k->in_handler) */
    ++k->interrupts;
    ps2_call(c, func, func);
    int32_t r = (int32_t)c->gpr[V0][0];
    memcpy(c, save, sizeof save);
    c->depth = depth;
    c->intr_disabled = dis;
    return r;
}

/* Handlers of one cause, in chain order; a negative return value stops
 * the chain (to confirm). */
static void run_chain(Ps2Ctx* c, Ps2Kernel* k, int dmac, uint32_t cause) {
    uint64_t last = 0;
    for (;;) {
        Ps2KHandler* h = NULL;
        for (int i = 0; i < PS2_K_HANDLERS; ++i) {
            Ps2KHandler* x = &k->handlers[i];
            if (x->used && x->dmac == dmac && x->cause == cause && x->order > last && (!h || x->order < h->order)) h = x;
        }
        if (!h) return;
        last = h->order;
        if (call_handler(c, k, h->func, h->gp, cause, h->arg, 0) < 0) { ++k->unsupported[PS2_KU_HANDLER_STOP]; return; }
    }
}

static Ps2Hw* hw_of(Ps2Ctx* c) { return (Ps2Hw*)c->hw; }

/* GS interrupt: a CSR event (SIGNAL, FINISH, HSINT, VSINT, EDWINT) not
 * masked by IMR bits 8..12 raises INTC cause 0, once per event. */
static void gs_events(Ps2Ctx* c, Ps2Kernel* k) {
    Ps2Hw* hw = hw_of(c);
    if (!hw) return;
    k->intc_stat |= hw->intc; /* video decoder (DEC-187) */
    hw->intc = 0;
    if (!hw->gs) return;
    if (ps2_hw_gs_irq(hw, &k->gs_signalled)) k->intc_stat |= 1u << PS2_INTC_GS;
}

static void vblank_start(Ps2Ctx* c, Ps2Kernel* k, uint64_t at) {
    k->intc_stat |= 1u << PS2_INTC_VBLANK_S;
    ++k->vblank_count;
    k->next_vbs += period5(k);
    k->next_vbe = at + lines_to_cycles(k, k->pal ? VBLANK_LINES_PAL : VBLANK_LINES_NTSC);
    Ps2Hw* hw = hw_of(c);
    if (hw && hw->gs) {
        hw->gs->csr_sys |= 8u;    /* VSINT */
        hw->gs->csr_field ^= 1u;  /* FIELD (to confirm for progressive modes) */
    }
    if (k->vsync_flag) wr32(c, k->vsync_flag, 1, 0);
    if (k->vsync_csr && hw && hw->gs) ps2_st(c, k->vsync_csr, 8, ps2_hw_gs_priv_read(hw, PS2_GSP_CSR), 0);
    if (k->vblank_hook) k->vblank_hook(c, k->vblank_user);
}

/* Timed events up to the current clock, in time order. */
static void advance(Ps2Ctx* c, Ps2Kernel* k) {
    for (;;) {
        if (k->ext_poll) k->ext_poll(c, k->ext_user); /* work due at or before the current clock */
        uint64_t e = next_event(k);
        if (e > c->clock) break;
        if (k->ext_next_event && e == k->ext_next_event(k->ext_user)) continue; /* polled above */
        k->intc_stat |= ps2_timer_poll(&k->timers, e) << PS2_INTC_TIMER0; /* DEC-187 */
        if (e == next_vbs(k)) vblank_start(c, k, e);
        else if (e == k->next_vbe) { k->intc_stat |= 1u << PS2_INTC_VBLANK_E; k->next_vbe = UINT64_MAX; }
        else
            for (int i = 0; i < PS2_K_ALARMS; ++i)
                if (k->alarms[i].used == 1 && k->alarms[i].at == e) k->alarms[i].used = 2; /* fired, callback pending */
    }
    if (k->timers.pending) k->intc_stat |= ps2_timer_poll(&k->timers, c->clock) << PS2_INTC_TIMER0;
    gs_events(c, k);
}

static void deliver(Ps2Ctx* c, Ps2Kernel* k) {
    advance(c, k);
    if (k->in_handler || c->intr_disabled) return;
    k->in_handler = 1;
    for (int round = 0; round < 64; ++round) {
        int any = 0;
        uint32_t pend = k->intc_stat & k->intc_mask;
        for (uint32_t cause = 0; cause < 15; ++cause)
            if (pend & (1u << cause)) {
                k->intc_stat &= ~(1u << cause); /* acknowledged by the kernel before the handlers (to confirm) */
                run_chain(c, k, 0, cause);
                any = 1;
            }
        Ps2Hw* hw = hw_of(c);
        if (hw) {
            uint32_t d = hw->d_stat & (hw->d_stat >> 16) & 0x3ffu; /* CIS & CIM */
            for (uint32_t ch = 0; ch < 10; ++ch)
                if (d & (1u << ch)) {
                    hw->d_stat &= ~(1u << ch);
                    run_chain(c, k, 1, ch);
                    any = 1;
                }
        }
        for (int i = 0; i < PS2_K_ALARMS; ++i)
            if (k->alarms[i].used == 2) {
                Ps2KAlarm a = k->alarms[i];
                k->alarms[i].used = 0; /* one-shot (to confirm) */
                call_handler(c, k, a.func, a.gp, (uint32_t)i, a.time, a.arg);
                any = 1;
            }
        advance(c, k);
        if (!any) break;
    }
    k->in_handler = 0;
}

static void kernel_tick(Ps2Ctx* c, uint32_t pc) {
    (void)pc;
    Ps2Kernel* k = K(c);
    deliver(c, k);
    if (k->need_resched && k->cur && !k->in_handler) resched(c, k);
    c->deadline = next_event(k);
}

/* No thread can run: the clock jumps to the next event (idle thread). */
static void idle(Ps2Ctx* c, Ps2Kernel* k) {
    uint64_t start = c->clock;
    c->intr_disabled = 0;
    c->depth = 0;
    while (!best_ready(k)) {
        uint64_t e = next_event(k);
        if (e > c->clock) { k->idle_cycles += e - c->clock; c->clock = e; }
        deliver(c, k);
        if (c->clock - start > k->idle_limit) ps2_fault(c, PS2_FAULT_DEADLOCK, 0, (uint32_t)(c->clock - start));
    }
}

/* ---- faults ---------------------------------------------------------------
 * A fault inside a guest thread (its own native stack) is carried back to
 * the host stack of ps2_kernel_run before the caller's handler runs: the
 * handler typically longjmps, which must not cross stacks. */
static void kernel_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr) {
    Ps2Kernel* k = K(c);
    if (k->running && k->running != k->main_fiber) {
        k->fault_kind = kind;
        k->fault_pc = pc;
        k->fault_addr = addr;
        fiber_switch(k, k->running, k->main_fiber, 1);
        abort();
    }
    c->fault = k->user_fault;
    c->tick = NULL;
    if (c->fault) c->fault(c, kind, pc, addr);
    abort();
}

/* ---- TLB ------------------------------------------------------------------
 * The runtime's address map is fixed (ps2_phys). An entry set by the
 * program is accepted if it maps its pages the same way; kernel-only
 * mappings (0x80000000 and above) are recorded only. */
static void check_tlb(Ps2Kernel* k, uint32_t pagemask, uint32_t hi, uint32_t lo0, uint32_t lo1) {
    uint32_t size = ((pagemask >> 13) + 1u) * 4096u;
    uint32_t vpn = hi & ~0x1fffu;
    if (lo0 & 0x80000000u) { /* S bit: scratchpad */
        if (vpn != 0x70000000u) ++k->unsupported[PS2_KU_TLB];
        return;
    }
    for (int half = 0; half < 2; ++half) {
        uint32_t lo = half ? lo1 : lo0;
        uint32_t va = vpn + (uint32_t)half * size;
        if (!(lo & 2u) || va >= 0x80000000u) continue; /* invalid, or kernel-only */
        uint32_t pa = ((lo >> 6) & 0xfffffu) << 12;
        if (pa != ps2_phys(va)) ++k->unsupported[PS2_KU_TLB];
    }
}

/* ---- services ------------------------------------------------------------ */
static int32_t add_handler(Ps2Ctx* c, Ps2Kernel* k, int dmac) {
    uint32_t cause = arg(c, A0), func = arg(c, A1), next = arg(c, A2), a = arg(c, A3);
    for (int i = 0; i < PS2_K_HANDLERS; ++i) {
        Ps2KHandler* h = &k->handlers[i];
        if (h->used) continue;
        h->used = 1;
        h->dmac = dmac;
        h->cause = cause;
        h->func = func;
        h->arg = a;
        h->gp = arg(c, GP);
        /* next = 0: head of the chain, otherwise its end (to confirm) */
        uint64_t lo = UINT64_MAX;
        for (int j = 0; j < PS2_K_HANDLERS; ++j)
            if (j != i && k->handlers[j].used && k->handlers[j].dmac == dmac && k->handlers[j].cause == cause && k->handlers[j].order < lo)
                lo = k->handlers[j].order;
        k->handler_order += 2;
        h->order = (next == 0 && lo != UINT64_MAX) ? lo - 1 : (UINT64_C(1) << 40) + k->handler_order;
        if (next == 0 && lo == UINT64_MAX) h->order = (UINT64_C(1) << 40) + k->handler_order;
        return i + 1;
    }
    return -1;
}

static int32_t remove_handler(Ps2Ctx* c, Ps2Kernel* k, int dmac) {
    int32_t id = (int32_t)arg(c, A1);
    if (id < 1 || id > PS2_K_HANDLERS) return -1;
    Ps2KHandler* h = &k->handlers[id - 1];
    if (!h->used || h->dmac != dmac || h->cause != arg(c, A0)) return -1;
    h->used = 0;
    return 0;
}

static int32_t sema_signal(Ps2Kernel* k, int32_t id) {
    if (id < 1 || id >= PS2_K_SEMAS || !k->semas[id].used) return -1;
    Ps2KThread* w = NULL;
    for (int i = 1; i < PS2_K_THREADS; ++i) {
        Ps2KThread* t = &k->threads[i];
        if (t->used && (t->status & THS_WAIT) && t->wait_type == TSW_SEMA && t->wait_id == (uint32_t)id && (!w || t->seq < w->seq)) w = t;
    }
    if (w) release_wait(k, w, id);
    else if (k->semas[id].count >= k->semas[id].max_count) {
        ++k->sema_overflows; /* refused with an error, count unchanged (to confirm: KE_SEMA_OVF) */
        return -1;
    } else ++k->semas[id].count;
    return id;
}

/* i-versions (interrupt context) share the implementation: rescheduling
 * is deferred while handlers run. Negative numbers -> service. */
static int32_t normalise(int32_t n) {
    switch (n) {
    case -0x1a: return 0x14; /* iEnableIntc */
    case -0x1b: return 0x15; /* iDisableIntc */
    case -0x1c: return 0x16; /* iEnableDmac */
    case -0x1d: return 0x17; /* iDisableDmac */
    case -0x26: return 0x25; /* iTerminateThread */
    case -0x2a: return 0x29; /* iChangeThreadPriority */
    case -0x2c: return 0x2b; /* iRotateThreadReadyQueue */
    case -0x2e: return 0x2d; /* iReleaseWaitThread */
    case -0x2f: return 0x2f; /* iGetThreadId */
    case -0x31: return 0x30; /* iReferThreadStatus */
    case -0x34: return 0x33; /* iWakeupThread */
    case -0x36: return 0x35; /* iCancelWakeupThread */
    case -0x38: return 0x37; /* iSuspendThread */
    case -0x3a: return 0x39; /* iResumeThread */
    case -0x43: return 0x42; /* iSignalSema */
    case -0x46: return 0x45; /* iPollSema */
    case -0x68: return PS2_SYS_FLUSH_CACHE; /* iFlushCache ⚠ name (libkernel stub after FlushCache, called from SLPS-25174's VBLANK handler with 0) */
    default: return n;
    }
}

static void syscall_handler(Ps2Ctx* c, uint32_t pc, uint32_t code) {
    (void)code; /* the service number is in $v1, not in the instruction */
    Ps2Kernel* k = K(c);
    int32_t n = (int32_t)(uint32_t)c->gpr[V1][0];
    k->calls[(uint8_t)n]++;
    c->deadline = 0; /* an event point follows every service */
    if (n > 0 && n < 256 && k->sys_override[n] && k->sys_override[n] < 0x80000000u) {
        ps2_call(c, k->sys_override[n], pc); /* service replaced by the program's own (recompiled) code */
        return;
    }
    int32_t s = normalise(n);
    switch (s) {
    case PS2_SYS_EXIT:
        ps2_fault(c, PS2_FAULT_EXIT, pc, arg(c, A0));
    case PS2_SYS_SETUP_THREAD: {
        /* SetupThread(gp, stack, stack_size, args, root): sets $gp, returns the
         * initial stack pointer. stack == -1 places the stack at the end of RAM.
         * Exact kernel layout (reserved words above sp) not reproduced (to confirm). */
        uint32_t stack = arg(c, A1), size = arg(c, A2);
        c->gpr[GP][0] = c->gpr[A0][0];
        uint32_t top = (stack == 0xffffffffu) ? PS2_RAM_SIZE : stack + size;
        k->stack_top = top;
        if (k->cur) { k->cur->stack = top - size; k->cur->stack_size = size; k->cur->gp = arg(c, A0); }
        ret(c, top - 16);
        return;
    }
    case PS2_SYS_SETUP_HEAP: {
        /* SetupHeap(heap_start, heap_size): returns the heap end; -1 = up to the stack. */
        uint32_t start = arg(c, A0), size = arg(c, A1);
        uint32_t end = (size == 0xffffffffu) ? (k->stack_top ? k->stack_top - 0x10000u : PS2_RAM_SIZE) : start + size;
        k->heap_end = end;
        ret(c, end);
        return;
    }
    case 0x3e: ret(c, k->heap_end); return; /* EndOfHeap */
    case PS2_SYS_SET_GS_CRT: {
        /* SetGsCrt(interlace, mode, ffmd): the video mode sets the VBLANK rate
         * (2 NTSC, 3 PAL). No video encoder register is modelled. */
        k->gs_crt[0] = arg(c, A0);
        k->gs_crt[1] = arg(c, A1);
        k->gs_crt[2] = arg(c, A2);
        k->gs_crt_set = 1;
        int pal = arg(c, A1) == 3;
        if (arg(c, A1) != 2 && arg(c, A1) != 3) ++k->unsupported[PS2_KU_VIDEO_MODE];
        if (pal != k->pal) { k->pal = pal; k->next_vbs = c->clock * 5u + period5(k); }
        return;
    }
    case PS2_SYS_FLUSH_CACHE:
        return; /* caches do not exist for native code: no effect */

    /* threads */
    case 0x20: { /* CreateThread(ee_thread_t*) */
        uint32_t p = arg(c, A0);
        uint32_t prio = rd32(c, p + 20, pc);
        if (prio >= 128) { ret(c, (uint32_t)-1); return; }
        for (int i = 1; i < PS2_K_THREADS; ++i) {
            Ps2KThread* t = &k->threads[i];
            if (t->used) continue;
            Ps2Fiber* f = t->fiber;
            memset(t, 0, sizeof *t);
            t->fiber = f;
            t->k = k;
            t->used = 1;
            t->status = THS_DORMANT;
            t->func = rd32(c, p + 4, pc);
            t->stack = rd32(c, p + 8, pc);
            t->stack_size = rd32(c, p + 12, pc);
            t->gp = rd32(c, p + 16, pc);
            t->init_prio = t->prio = prio;
            t->attr = rd32(c, p + 28, pc);
            t->option = rd32(c, p + 32, pc);
            ret(c, (uint32_t)i);
            return;
        }
        ret(c, (uint32_t)-1);
        return;
    }
    case 0x21: { /* DeleteThread(id) */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t || t == k->cur || t->status != THS_DORMANT) { ret(c, (uint32_t)-1); return; }
        t->used = 0;
        ret(c, arg(c, A0));
        return;
    }
    case 0x22: { /* StartThread(id, args) */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t || t == k->cur || t->status != THS_DORMANT) { ret(c, (uint32_t)-1); return; }
        start_thread(k, t, arg(c, A1));
        if (!t->fiber) ps2_fault(c, PS2_FAULT_DEPTH, pc, 0); /* host could not reserve a stack */
        ret(c, arg(c, A0));
        resched(c, k);
        return;
    }
    case 0x23: case 0x24: /* ExitThread, ExitDeleteThread */
        need_thread(c, k, pc, n);
        k->cur->status = THS_DORMANT;
        if (s == 0x24) k->cur->used = 0;
        resched(c, k);
        abort(); /* never resumed */
    case 0x25: { /* TerminateThread(id): another thread becomes dormant */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t || t == k->cur || t->status == THS_DORMANT) { ret(c, (uint32_t)-1); return; }
        t->status = THS_DORMANT;
        t->wait_type = TSW_NONE;
        ret(c, arg(c, A0));
        return;
    }
    case 0x29: { /* ChangeThreadPriority(id, prio) -> previous priority */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        uint32_t prio = arg(c, A1);
        if (!t || prio >= 128 || t->status == THS_DORMANT) { ret(c, (uint32_t)-1); return; }
        uint32_t old = t->prio;
        t->prio = prio;
        if (t->status == THS_READY) t->seq = ++k->seq; /* to the end of its new priority (to confirm) */
        ret(c, old);
        k->need_resched = 1;
        if (t == k->cur && !k->in_handler) {
            /* lowered below a ready thread: give way */
            Ps2KThread* b = best_ready(k);
            if (b && b->prio < prio) { t->status = THS_READY; switch_to(c, k, b); return; }
        }
        resched(c, k);
        return;
    }
    case 0x2b: { /* RotateThreadReadyQueue(prio) */
        uint32_t prio = arg(c, A0);
        if (prio >= 128) { ret(c, (uint32_t)-1); return; }
        ret(c, prio);
        Ps2KThread* cur = k->cur;
        if (cur && cur->prio == prio && !k->in_handler) {
            cur->status = THS_READY;
            cur->seq = ++k->seq;
            Ps2KThread* b = best_ready(k);
            if (b == cur) cur->status = THS_RUN;
            else switch_to(c, k, b);
            return;
        }
        Ps2KThread* h = NULL; /* head of that ready queue goes to its end */
        for (int i = 1; i < PS2_K_THREADS; ++i) {
            Ps2KThread* t = &k->threads[i];
            if (t->used && t->status == THS_READY && t->prio == prio && (!h || t->seq < h->seq)) h = t;
        }
        if (h) h->seq = ++k->seq;
        return;
    }
    case 0x2d: { /* ReleaseWaitThread(id) */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t || !(t->status & THS_WAIT)) { ret(c, (uint32_t)-1); return; }
        release_wait(k, t, -1);
        ret(c, arg(c, A0));
        resched(c, k);
        return;
    }
    case 0x2f: ret(c, k->cur ? (uint32_t)tid_of(k, k->cur) : (uint32_t)-1); return; /* GetThreadId */
    case 0x30: { /* ReferThreadStatus(id, ee_thread_status_t*) -> status */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t) { ret(c, (uint32_t)-1); return; }
        uint32_t p = arg(c, A1);
        if (p) {
            uint32_t v[12] = {t->status, t->func, t->stack, t->stack_size, t->gp, t->init_prio, t->prio, t->attr, t->option,
                              t->wait_type, t->wait_id, t->wakeup_count};
            for (int i = 0; i < 12; ++i) wr32(c, p + 4u * (uint32_t)i, v[i], pc);
        }
        ret(c, t->status);
        return;
    }
    case 0x32: { /* SleepThread */
        need_thread(c, k, pc, n);
        Ps2KThread* t = k->cur;
        if (t->wakeup_count) { --t->wakeup_count; ret(c, (uint32_t)tid_of(k, t)); return; }
        int32_t r = block(c, k, TSW_SLEEP, 0);
        ret(c, (uint32_t)r);
        return;
    }
    case 0x33: { /* WakeupThread(id) */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t || t == k->cur || t->status == THS_DORMANT || arg(c, A0) == 0) { ret(c, (uint32_t)-1); return; }
        if ((t->status & THS_WAIT) && t->wait_type == TSW_SLEEP) release_wait(k, t, (int32_t)arg(c, A0));
        else ++t->wakeup_count;
        ret(c, arg(c, A0));
        resched(c, k);
        return;
    }
    case 0x35: { /* CancelWakeupThread(id) -> previous count */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t) { ret(c, (uint32_t)-1); return; }
        ret(c, t->wakeup_count);
        t->wakeup_count = 0;
        return;
    }
    case 0x37: { /* SuspendThread(id) */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t || t == k->cur || arg(c, A0) == 0) { ret(c, (uint32_t)-1); return; }
        if (t->status == THS_READY) t->status = THS_SUSPEND;
        else if (t->status == THS_WAIT) t->status = THS_WAITSUSPEND;
        else { ret(c, (uint32_t)-1); return; }
        ret(c, arg(c, A0));
        return;
    }
    case 0x39: { /* ResumeThread(id) */
        Ps2KThread* t = thread(k, (int32_t)arg(c, A0));
        if (!t || t == k->cur) { ret(c, (uint32_t)-1); return; }
        if (t->status == THS_SUSPEND) make_ready(k, t);
        else if (t->status == THS_WAITSUSPEND) t->status = THS_WAIT;
        else { ret(c, (uint32_t)-1); return; }
        ret(c, arg(c, A0));
        resched(c, k);
        return;
    }

    /* semaphores */
    case 0x40: { /* CreateSema(ee_sema_t*) */
        uint32_t p = arg(c, A0);
        for (int i = 1; i < PS2_K_SEMAS; ++i) {
            Ps2KSema* m = &k->semas[i];
            if (m->used) continue;
            m->used = 1;
            m->max_count = (int32_t)rd32(c, p + 4, pc);
            m->init_count = (int32_t)rd32(c, p + 8, pc);
            m->count = m->init_count;
            m->attr = rd32(c, p + 16, pc);
            m->option = rd32(c, p + 20, pc);
            ret(c, (uint32_t)i);
            return;
        }
        ret(c, (uint32_t)-1);
        return;
    }
    case 0x41: { /* DeleteSema(id): waiting threads released with an error */
        int32_t id = (int32_t)arg(c, A0);
        if (id < 1 || id >= PS2_K_SEMAS || !k->semas[id].used) { ret(c, (uint32_t)-1); return; }
        for (int i = 1; i < PS2_K_THREADS; ++i) {
            Ps2KThread* t = &k->threads[i];
            if (t->used && (t->status & THS_WAIT) && t->wait_type == TSW_SEMA && t->wait_id == (uint32_t)id) release_wait(k, t, -1);
        }
        k->semas[id].used = 0;
        ret(c, (uint32_t)id);
        resched(c, k);
        return;
    }
    case 0x42: /* SignalSema / iSignalSema */
        ret(c, (uint32_t)sema_signal(k, (int32_t)arg(c, A0)));
        resched(c, k);
        return;
    case 0x44: { /* WaitSema */
        int32_t id = (int32_t)arg(c, A0);
        if (id < 1 || id >= PS2_K_SEMAS || !k->semas[id].used) { ret(c, (uint32_t)-1); return; }
        if (k->semas[id].count > 0) { --k->semas[id].count; ret(c, (uint32_t)id); return; }
        need_thread(c, k, pc, n);
        ret(c, (uint32_t)block(c, k, TSW_SEMA, (uint32_t)id));
        return;
    }
    case 0x45: { /* PollSema: -1 if the count is 0 */
        int32_t id = (int32_t)arg(c, A0);
        if (id < 1 || id >= PS2_K_SEMAS || !k->semas[id].used || k->semas[id].count <= 0) { ret(c, (uint32_t)-1); return; }
        --k->semas[id].count;
        ret(c, (uint32_t)id);
        return;
    }

    /* interrupts */
    case 0x10: ret(c, (uint32_t)add_handler(c, k, 0)); return; /* AddIntcHandler(2)(cause, func, next, arg) */
    case 0x11: ret(c, (uint32_t)remove_handler(c, k, 0)); return;
    case 0x12: ret(c, (uint32_t)add_handler(c, k, 1)); return; /* AddDmacHandler(2) */
    case 0x13: ret(c, (uint32_t)remove_handler(c, k, 1)); return;
    case 0x14: case 0x15: { /* _EnableIntc / _DisableIntc(cause): 1 if the mask changed (to confirm) */
        uint32_t cause = arg(c, A0), bit = cause < 15 ? 1u << cause : 0u;
        uint32_t old = k->intc_mask;
        k->intc_mask = s == 0x14 ? old | bit : old & ~bit;
        ret(c, old != k->intc_mask);
        return;
    }
    case 0x16: case 0x17: { /* _EnableDmac / _DisableDmac(channel): CIM bit */
        Ps2Hw* hw = hw_of(c);
        uint32_t ch = arg(c, A0), bit = ch < 10 ? 1u << (16 + ch) : 0u;
        if (!hw) { ret(c, 0); return; }
        uint32_t old = hw->d_stat;
        hw->d_stat = s == 0x16 ? old | bit : old & ~bit;
        ret(c, old != hw->d_stat);
        return;
    }
    case 0xfc: { /* SetAlarm(time in HSYNC lines, callback(id, time, common), common) */
        for (int i = 0; i < PS2_K_ALARMS; ++i) {
            Ps2KAlarm* a = &k->alarms[i];
            if (a->used) continue;
            a->used = 1;
            a->time = arg(c, A0) & 0xffffu;
            a->func = arg(c, A1);
            a->arg = arg(c, A2);
            a->gp = arg(c, GP);
            a->at = c->clock + lines_to_cycles(k, a->time);
            ret(c, (uint32_t)i);
            return;
        }
        ret(c, (uint32_t)-1);
        return;
    }
    case 0x70: { /* GsGetIMR */
        Ps2Hw* hw = hw_of(c);
        c->gpr[V0][0] = hw && hw->gs ? hw->gs->priv[PS2_GSP_IMR >> 4] : 0;
        return;
    }
    case 0x71: { /* GsPutIMR(imr) -> previous */
        Ps2Hw* hw = hw_of(c);
        if (!hw || !hw->gs) ps2_fault(c, PS2_FAULT_SYSCALL, pc, (uint32_t)n);
        uint64_t old = hw->gs->priv[PS2_GSP_IMR >> 4];
        ps2_gs_priv_write(hw->gs, PS2_GSP_IMR, c->gpr[A0][0]);
        c->gpr[V0][0] = old;
        return;
    }
    case 0x73: /* SetVSyncFlag(u32* flag, u64* csr): written at each VBLANK start (to confirm) */
        k->vsync_flag = arg(c, A0);
        k->vsync_csr = arg(c, A1);
        return;

    /* kernel patches and configuration */
    case 0x74: { /* SetSyscall(number, address) */
        int32_t num = (int32_t)arg(c, A0);
        if (num > 0 && num < 256) k->sys_override[num] = arg(c, A1);
        /* DEC-187: the libkernel of Budokai 2 and 3 looks for the kernel's
         * table of handlers in kernel memory (two known entries at the right
         * distance) and keeps its address: the table is kept there, unread by
         * this kernel, native services as the tokens of GetEntryAddress. */
        if (!k->sys_table)
            for (uint32_t i = 0; i < 256; ++i) wr32(c, PS2_K_SYS_TABLE + 4u * i, 0x80000000u | i, pc);
        k->sys_table = 1;
        if (num >= 0 && num < 256) wr32(c, PS2_K_SYS_TABLE + 4u * (uint32_t)num, arg(c, A1), pc);
        return;
    }
    case 0x5b: /* GetEntryAddress(number): token of a native service (kernel address) */
        ret(c, 0x80000000u | (arg(c, A0) & 0xffu));
        return;
    case 0x56: { /* SetTLBEntry(index, pagemask, entryhi, entrylo0, entrylo1), from libkernel's kernel patch */
        uint32_t i = arg(c, A0);
        if (i >= PS2_K_TLB) { ret(c, (uint32_t)-1); return; }
        k->tlb[i][0] = arg(c, A1);
        k->tlb[i][1] = arg(c, A2);
        k->tlb[i][2] = arg(c, A3);
        k->tlb[i][3] = arg(c, T0);
        check_tlb(k, arg(c, A1), arg(c, A2), arg(c, A3), arg(c, T0));
        ret(c, i);
        return;
    }
    case 0x7c: /* Deci2Call(function, param): no DECI2 host (development kit) exists: refused (to confirm: retail value) */
        ++k->deci2_refused;
        ret(c, (uint32_t)-1);
        return;
    case 0x4a: k->osd_config = rd32(c, arg(c, A0), pc); return; /* SetOsdConfigParam */
    case 0x4b: wr32(c, arg(c, A0), k->osd_config, pc); return;  /* GetOsdConfigParam (default 0: Japanese, 4:3, to confirm) */
    default:
        if (k->ext_syscall && k->ext_syscall(c, k->ext_user, n, pc)) return;
        ps2_fault(c, PS2_FAULT_SYSCALL, pc, (uint32_t)n);
    }
}

/* ---- hardware registers owned by the kernel model ------------------------ */
/* EE timers: H-BLANK rate = one line of the current video mode */
static Ps2Timers* timers(Ps2Kernel* k) {
    k->timers.line_num = period5(k) * 2u;
    k->timers.line_den = 5u * (k->pal ? 625u : 525u);
    return &k->timers;
}
static int io_store(Ps2Ctx* c, uint32_t phys, uint32_t size, uint64_t v, uint32_t pc) {
    (void)pc;
    Ps2Kernel* k = K(c);
    if (phys == SIO_TXFIFO && size == 1) {
        char ch = (char)(v & 0xff);
        if (k->tty) k->tty(k->tty_user, &ch, 1);
        return 1;
    }
    if ((phys == PS2_INTC_STAT || phys == PS2_INTC_MASK) && (size == 4 || size == 8)) {
        uint32_t x = (uint32_t)v & 0x7fffu;
        if (phys == PS2_INTC_STAT) k->intc_stat &= ~x; /* write 1 to clear */
        else k->intc_mask ^= x;                         /* write 1 to reverse */
        c->deadline = 0;
        return 1;
    }
    if (phys >= PS2_TIMER_BASE && phys < PS2_TIMER_END) {
        int done = ps2_timer_store(timers(k), c->clock, phys, size, v);
        if (ps2_timer_next(&k->timers) != UINT64_MAX) c->deadline = 0; /* interrupt armed or moved */
        return done;
    }
    return 0;
}

static int io_load(Ps2Ctx* c, uint32_t phys, uint32_t size, uint64_t* v, uint32_t pc) {
    Ps2Kernel* k = K(c);
    if ((phys == PS2_INTC_STAT || phys == PS2_INTC_MASK) && (size == 4 || size == 8)) {
        advance(c, k);
        *v = phys == PS2_INTC_STAT ? k->intc_stat : k->intc_mask;
        c->io_stable = 1; /* changes only at events (all before the deadline are processed) or by a store (DEC-038) */
        return 1;
    }
    if (phys >= PS2_TIMER_BASE && phys < PS2_TIMER_END) {
        if (ps2_timer_next(&k->timers) <= c->clock) advance(c, k); /* the flags follow the interrupts due */
        return ps2_timer_load(timers(k), c->clock, phys, size, v);
    }
    return k->prev_load ? k->prev_load(c, phys, size, v, pc) : 0;
}

void ps2_kernel_install(Ps2Ctx* c, Ps2Kernel* k) {
    c->user = k;
    k->c = c;
    c->syscall = syscall_handler;
    k->prev_load = c->io_load;
    c->io_store = io_store;
    c->io_load = io_load;
    c->tick = kernel_tick;
    c->deadline = 0;
    if (!k->fiber_stack) k->fiber_stack = (size_t)8 << 20;
    if (!k->intr_sp) k->intr_sp = 0x00074ff0u;
    if (!k->idle_limit) k->idle_limit = (uint64_t)PS2_EE_HZ * 60u;
    k->next_vbs = period5(k);
    k->next_vbe = UINT64_MAX;
}

void ps2_kernel_run(Ps2Ctx* c, Ps2Kernel* k, uint32_t entry) {
    k->user_fault = c->fault;
    c->fault = kernel_fault;
    k->main_fiber = ps2_fiber_self_main();
    k->running = k->main_fiber;
    /* the program's first thread */
    Ps2KThread* t = &k->threads[1];
    memset(t, 0, sizeof *t);
    t->k = k;
    t->used = 1;
    t->func = entry;
    t->init_prio = t->prio = k->main_prio;
    save_regs(c, t); /* registers as the loader left them */
    t->fiber = ps2_fiber_create(k->fiber_stack, thread_main, t);
    if (!t->fiber) kernel_fault(c, PS2_FAULT_DEPTH, entry, 0);
    make_ready(k, t);
    for (;;) {
        Ps2KThread* n = best_ready(k);
        if (!n) idle(c, k); /* may fault (deadlock): handled on this stack */
        n = best_ready(k);
        n->status = THS_RUN;
        k->cur = n;
        load_regs(c, n);
        ++k->switches;
        fiber_switch(k, k->main_fiber, n->fiber, 0);
        k->running = k->main_fiber;
        if (k->fault_kind) {
            int kind = k->fault_kind;
            k->fault_kind = 0;
            k->running = k->main_fiber;
            kernel_fault(c, kind, k->fault_pc, k->fault_addr);
        }
    }
}

void ps2_kernel_free(Ps2Kernel* k) {
    for (int i = 0; i < PS2_K_THREADS; ++i) {
        ps2_fiber_destroy(k->threads[i].fiber);
        k->threads[i].fiber = NULL;
    }
}
