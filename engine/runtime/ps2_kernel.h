/* EE kernel services reimplemented natively (HLE, DEC-018). No kernel code
 * from the console is used or executed: each service is a C function
 * selected by the syscall number the program places in $v1, following the
 * libkernel ABI (structure layouts and numbers from the public ps2sdk
 * headers, used as documentation). Any number without an implementation
 * faults (PS2_FAULT_SYSCALL, addr = number) so that missing services are
 * visible.
 *
 * Threads: each guest thread runs recompiled code on its own native stack
 * (ps2_fiber.h). Scheduling follows the EE kernel rules: fixed priorities
 * (0 = highest), FIFO within a priority, no time slicing; a switch happens
 * only in a kernel service or after an interrupt.
 *
 * Time and interrupts: the guest clock (Ps2Ctx.clock, one cycle per
 * executed instruction, to confirm) drives VBLANK start/end and alarms.
 * Interrupt handlers are recompiled guest functions, called at the next
 * event point (start of a block, kernel service, hardware register store)
 * with the interrupted state saved and restored, as the kernel does. When
 * every thread waits, the clock jumps to the next event (idle). */
#ifndef PS2_KERNEL_H
#define PS2_KERNEL_H

#include "runtime/ps2_runtime.h"
#include "runtime/ps2_timer.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_K_THREADS 256
#define PS2_K_SEMAS 256
#define PS2_K_HANDLERS 128
#define PS2_K_ALARMS 64
#define PS2_K_TLB 48

/* EE clock and video timing (to confirm: ps2tek / ps2sdk give these
 * rates; the start of VBLANK end is an estimate). */
#define PS2_EE_HZ 294912000u

enum Ps2KUnsupported {
    PS2_KU_TLB = 0,       /* TLB entry that differs from the runtime's fixed address map */
    PS2_KU_VIDEO_MODE,    /* SetGsCrt mode other than NTSC (2) or PAL (3): NTSC timing kept */
    PS2_KU_HANDLER_STOP,  /* a handler returned a negative value: following handlers skipped (to confirm) */
    PS2_KU_COUNT
};

struct Ps2Kernel;
struct Ps2Fiber;

typedef struct Ps2KThread {
    struct Ps2Kernel* k;
    int used;
    uint32_t status;      /* THS_* */
    uint32_t wait_type;   /* TSW_NONE / TSW_SLEEP / TSW_SEMA */
    uint32_t wait_id;
    uint32_t func, stack, stack_size, gp, init_prio, prio, attr, option, arg;
    uint32_t wakeup_count;
    int32_t wait_result;  /* returned by the blocking service when the thread is released */
    uint64_t seq;         /* FIFO order among threads of the same priority */
    uint8_t regs[offsetof(Ps2Ctx, ram)]; /* saved guest registers (gpr .. vq) */
    uint32_t depth, intr_disabled;
    struct Ps2Fiber* fiber;
} Ps2KThread;

typedef struct Ps2KSema {
    int used;
    int32_t count, max_count, init_count;
    uint32_t attr, option;
} Ps2KSema;

typedef struct Ps2KHandler {
    int used;
    int dmac;             /* 0: INTC cause, 1: DMAC channel */
    uint32_t cause, func, arg, gp;
    uint64_t order;       /* position in the cause's chain */
} Ps2KHandler;

typedef struct Ps2KAlarm {
    int used;
    uint64_t at;          /* guest clock */
    uint32_t time, func, arg, gp;
} Ps2KAlarm;

#define PS2_K_SYS_TABLE 0x80015000u /* guest address of the table of system-call handlers (DEC-187; the console's differs by version) */
typedef struct Ps2Kernel {
    void (*tty)(void* user, const char* s, size_t n); /* debug console output (SIO), may be NULL */
    void* tty_user;
    uint32_t heap_end;
    uint32_t stack_top;
    uint32_t gs_crt[3];   /* last SetGsCrt(interlace, mode, ffmd) */
    int gs_crt_set;
    uint64_t calls[256];  /* per syscall number (low 8 bits), diagnostics */

    /* configuration (set before ps2_kernel_run; 0 = default) */
    size_t fiber_stack;   /* native stack per guest thread (default 8 MiB, reserved lazily) */
    uint32_t intr_sp;     /* guest stack of interrupt handlers (default 0x00074ff0, kernel-reserved RAM) */
    uint64_t idle_limit;  /* guest cycles of idleness before PS2_FAULT_DEADLOCK (default 60 s) */
    uint32_t main_prio;   /* priority of the program's first thread (default 0, to confirm) */

    /* threads */
    Ps2KThread threads[PS2_K_THREADS];
    Ps2KThread* cur;      /* running thread, NULL while idle */
    uint64_t seq;
    int need_resched;
    int in_handler;
    uint64_t switches;
    uint64_t sema_overflows;    /* SignalSema refused at max_count */
    uint64_t deci2_refused;     /* Deci2Call: no development host in this project, every request refused */
    Ps2KSema semas[PS2_K_SEMAS];

    /* interrupts */
    uint32_t intc_stat, intc_mask;
    Ps2KHandler handlers[PS2_K_HANDLERS];
    uint64_t handler_order;
    Ps2KAlarm alarms[PS2_K_ALARMS];
    uint64_t vblank_count;      /* VBLANK starts so far */
    uint64_t next_vbs, next_vbe;
    int pal;
    /* DEC-130: a PAL video mode keeps the NTSC field rate (59.94 Hz) when the
     * game runs its 60 Hz code variant; the picture stays PAL (512 lines).
     * Set by the host before the game starts. FR : PAL affiche a 59,94 Hz. */
    int pal60;
    uint32_t vsync_flag, vsync_csr; /* SetVSyncFlag addresses (0 = none) */
    uint64_t interrupts;        /* handler invocations */
    uint64_t idle_cycles;

    /* kernel patches installed by the program (SetSyscall) */
    int sys_table;              /* the table at PS2_K_SYS_TABLE has been written (first SetSyscall) */
    uint32_t sys_override[256]; /* 0 = none; user address: recompiled function; kernel address: native */
    uint32_t tlb[PS2_K_TLB][4];
    uint32_t osd_config;
    uint64_t unsupported[PS2_KU_COUNT];
    Ps2Timers timers;       /* EE timers 0-3 (DEC-030) */

    /* extension (the native IOP side, ps2_iop.h): services the kernel does
     * not own, timed events and work done at every event point */
    void* ext_user;
    int (*ext_syscall)(Ps2Ctx* c, void* user, int32_t n, uint32_t pc); /* 1 if the service was handled */
    uint64_t (*ext_next_event)(void* user);                            /* guest clock, UINT64_MAX if none */
    void (*ext_poll)(Ps2Ctx* c, void* user);                           /* at each event point, before interrupts */
    /* host side (presentation, DEC-028), may be NULL: called at each VBLANK
     * start, after the GS and INTC state for it is set; may stop the run with
     * ps2_fault(c, PS2_FAULT_STOP, ...) */
    void (*vblank_hook)(Ps2Ctx* c, void* user);
    void* vblank_user;

    /* internal */
    Ps2Ctx* c;
    struct Ps2Fiber* main_fiber;
    struct Ps2Fiber* running;   /* fiber executing now */
    uint32_t gs_signalled;      /* GS CSR events already signalled to the INTC */
    void (*user_fault)(Ps2Ctx*, int kind, uint32_t pc, uint32_t addr);
    int fault_kind;
    uint32_t fault_pc, fault_addr;
    int (*prev_load)(Ps2Ctx*, uint32_t, uint32_t, uint64_t*, uint32_t);
} Ps2Kernel;

/* Installs the syscall handler, the SIO debug port and the INTC registers
 * on c; c->user must point to the Ps2Kernel (zero-initialised). */
void ps2_kernel_install(Ps2Ctx* c, Ps2Kernel* k);
/* Runs the program from `entry` as the first guest thread until a fault
 * (including Exit): c->fault (the caller's handler, typically a longjmp)
 * is then called on the caller's stack. Install ps2_hw (if any) between
 * ps2_kernel_install and this call. Does not return. */
PS2_NORETURN void ps2_kernel_run(Ps2Ctx* c, Ps2Kernel* k, uint32_t entry);
/* Releases the native stacks (after ps2_kernel_run ended by a fault). */
void ps2_kernel_free(Ps2Kernel* k);

#define PS2_SYS_SET_GS_CRT 2
#define PS2_SYS_EXIT 4
#define PS2_SYS_SETUP_THREAD 60
#define PS2_SYS_SETUP_HEAP 61
#define PS2_SYS_FLUSH_CACHE 100

/* INTC causes and registers */
#define PS2_INTC_GS 0
#define PS2_INTC_VBLANK_S 2
#define PS2_INTC_VBLANK_E 3
#define PS2_INTC_TIMER0 9 /* timers 0-3: causes 9-12 (ps2tek) */
#define PS2_INTC_STAT 0x1000f000u
#define PS2_INTC_MASK 0x1000f010u

#ifdef __cplusplus
}
#endif
#endif
