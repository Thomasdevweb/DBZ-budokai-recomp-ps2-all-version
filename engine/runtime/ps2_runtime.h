/* Native runtime for recompiled EE code (C11, also usable from C++).
 *
 * This is not an emulator: no guest instruction is decoded or interpreted
 * at run time. Recompiled functions are ordinary C functions; this header
 * only provides the guest state they operate on (registers, memory) and
 * the helpers whose semantics the IR fixes (sign extension, partial loads,
 * EE division rules). Every guest memory access is bounds-checked against
 * the guest RAM / scratchpad buffers: recompiled code can never touch host
 * memory outside them (sandbox, see DEC-011).
 *
 * Assumptions documented in docs/technical/RECOMP_PHASE3.md:
 *   - 64-bit operations preserve the upper 64 bits of 128-bit GPRs;
 *   - division by zero / overflow follow the EE rules below (to confirm);
 *   - hardware register space (0x10000000...) faults unless an io_load /
 *     io_store hook (ps2_hw.h: DMA, GIF, GS) replaces the register natively.
 */
#ifndef PS2_RUNTIME_H
#define PS2_RUNTIME_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#define PS2_NORETURN [[noreturn]]
#else
#define PS2_NORETURN _Noreturn
#endif

#define PS2_RAM_SIZE (32u * 1024u * 1024u)
#define PS2_SPR_SIZE (16u * 1024u)

enum Ps2Fault {
    PS2_FAULT_ADDRESS = 1,  /* unmapped guest address */
    PS2_FAULT_ALIGN,        /* misaligned access */
    PS2_FAULT_OVERFLOW,     /* add/sub overflow exception */
    PS2_FAULT_TRAP,         /* conditional trap taken */
    PS2_FAULT_BREAK,
    PS2_FAULT_SYSCALL,      /* syscall without handler */
    PS2_FAULT_UNSUPPORTED,  /* instruction outside the recompiled subset (addr = word) */
    PS2_FAULT_CALL,         /* call/jump to an address that is not a known function */
    PS2_FAULT_JUMP,         /* jump-table index outside the resolved table */
    PS2_FAULT_BUDGET,       /* block budget exhausted (test harnesses only) */
    PS2_FAULT_EXIT,         /* not an error: the program called the kernel Exit (addr = status) */
    PS2_FAULT_DEPTH,        /* guest call nesting above max_depth (addr = depth): protects the host stack */
    PS2_FAULT_DEADLOCK,     /* every guest thread waits and no event can wake one (ps2_kernel.c) */
    PS2_FAULT_IOP,          /* IOP service without native implementation (addr = RPC server id or SIF command id, ps2_iop.h) */
    PS2_FAULT_STOP,         /* not an error: the host asked to stop (window closed; addr = 0) */
};

/* Default guest call-nesting limit when Ps2Ctx.max_depth is 0. Each guest
 * call is a native C call; the limit turns runaway recursion into a fault
 * instead of a host stack overflow. */
#define PS2_DEFAULT_MAX_DEPTH 1024u

struct Ps2Ctx;
typedef void (*Ps2Fn)(struct Ps2Ctx*);
typedef struct Ps2FuncEntry {
    uint32_t addr;
    Ps2Fn fn;
} Ps2FuncEntry;

typedef struct Ps2Ctx {
    uint64_t gpr[32][2]; /* [n][0] = bits 0..63, [n][1] = bits 64..127 */
    uint64_t lo[2], hi[2];
    uint32_t sa;         /* SA: funnel-shift amount in bytes (0..15), see ps2_qfsrv */
    uint32_t fpr[32];    /* COP1 registers (raw single-precision bits) */
    uint32_t fcr31;      /* COP1 control/status: C bit 23, flags (see ps2_fpu.c) */
    uint32_t acc;        /* COP1 accumulator (EE) */
    uint32_t vf[32][4];  /* VU0 vector registers, lanes x,y,z,w (raw bits); vf[0] is never read */
    uint32_t vacc[4];    /* VU0 ACC */
    uint32_t vq;         /* VU0 Q */
    uint8_t* ram;        /* PS2_RAM_SIZE bytes */
    uint8_t* spr;        /* PS2_SPR_SIZE bytes */
    int64_t budget;      /* decremented per block when PS2_BUDGET is defined */
    const Ps2FuncEntry* funcs; /* sorted by addr */
    size_t func_count;
    /* Must not return (e.g. longjmp); if it does, the runtime aborts. */
    void (*fault)(struct Ps2Ctx*, int kind, uint32_t pc, uint32_t addr);
    void (*syscall)(struct Ps2Ctx*, uint32_t pc, uint32_t code);
    /* Native replacement of a hardware-register store (e.g. debug serial port).
     * Returns non-zero if handled; unhandled accesses fault. */
    int (*io_store)(struct Ps2Ctx*, uint32_t phys, uint32_t size, uint64_t v, uint32_t pc);
    /* Same for loads: returns non-zero and sets *v (zero-extended) if handled. */
    int (*io_load)(struct Ps2Ctx*, uint32_t phys, uint32_t size, uint64_t* v, uint32_t pc);
    void* user;
    void* hw;            /* native hardware-register replacement (ps2_hw.h), may be NULL */
    /* COP2 control register access by cfc2/ctc2 (VU1 control, ps2_hw.c).
     * Returns non-zero if handled; unhandled accesses fault. */
    int (*cop2_ctrl)(struct Ps2Ctx*, unsigned reg, int write, uint32_t* v);
    uint32_t intr_disabled; /* ei/di: interrupt handlers (ps2_kernel.c) deferred when non-zero */
    uint32_t depth;      /* current guest call nesting (reset it after a fault) */
    uint32_t max_depth;  /* 0 = PS2_DEFAULT_MAX_DEPTH */
    /* Guest clock (DEC-018): EE cycles, estimated as one per executed guest
     * instruction (PS2_BLOCK adds each block's instruction count). When it
     * reaches `deadline`, ps2_tick calls `tick` (the kernel: VSync, alarms,
     * pending interrupts, preemption) at that block boundary, where the
     * whole guest state is in this structure. */
    uint64_t clock;
    uint64_t deadline;
    void (*tick)(struct Ps2Ctx*, uint32_t pc);
    /* Idle-wait loops (DEC-038, ps2_idle). idle_seq changes at every event
     * point (ps2_tick) and at every load from a device register whose handler
     * did not set io_stable (its value may change with the clock alone, e.g.
     * the EE timers). io_stable: set by an io_load handler when the value it
     * returns can only change at an event point or through a store of the
     * program (INTC_STAT, INTC_MASK). idle_skipped: guest cycles skipped. */
    uint64_t idle_seq, idle_mark, idle_clock, idle_skipped;
    uint32_t idle_head;
    int io_stable;
    /* Code variant (DEC-130): bits read by the immediates that ps2-recomp
     * compiled with an alternative value (ps2_module_code_variants), e.g. bit
     * 0 = 60 Hz timing of a PAL game. Set once before the game starts.
     * FR : variante de code choisie au demarrage (bit 0 = PAL en 60 Hz). */
    uint32_t variant;
} Ps2Ctx;

PS2_NORETURN void ps2_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr);
void ps2_call(Ps2Ctx* c, uint32_t addr, uint32_t pc);
/* Native replacement of recompiled functions (DEC-076). Copies the sorted
 * table `f` (n entries) and points each listed address at its native
 * function; orig[i] receives the replaced recompiled function (NULL when
 * ov[i].addr is not in the table: that entry is ignored). Only calls that go
 * through the table (ps2_call: indirect calls, function pointers, calls
 * between separately compiled parts) reach the replacement; a direct call
 * inside the recompiled module does not. Returns NULL if out of memory; the
 * copy is the caller's (free). */
typedef struct Ps2Override {
    uint32_t addr;
    Ps2Fn fn;
} Ps2Override;
Ps2FuncEntry* ps2_override_table(const Ps2FuncEntry* f, size_t n, const Ps2Override* ov, size_t nov, Ps2Fn* orig);
/* Calls the guest function at `addr` from native code with up to 8 integer
 * arguments in a0..a3, t0..t3 (EE calling convention; values sign-extended
 * like the program's 32-bit registers) and returns v0. Callee-saved
 * registers are the callee's business, the others may change. */
uint32_t ps2_guest_call(Ps2Ctx* c, uint32_t addr, uint32_t pc, unsigned nargs, const int32_t* args);
void ps2_syscall(Ps2Ctx* c, uint32_t pc, uint32_t code);
const char* ps2_fault_name(int kind);
/* Event point reached (clock >= deadline): calls c->tick, or, without a
 * kernel, pushes the deadline out of reach. */
void ps2_tick(Ps2Ctx* c, uint32_t pc);
/* Back edge of an idle-wait loop (DEC-038): a loop the recompiler proved
 * pure (ir/idle.hpp: no store, no call, no system call, nothing carried
 * between iterations). Two iterations then differ only if memory or a device
 * value it reads changed, which happens only at an event point (interrupt,
 * thread switch, device event: ps2_tick) or for device registers that follow
 * the clock (they change idle_seq). When the previous back edge of the same
 * loop was reached with no such change in between, the clock delta is the
 * cycle cost of one iteration and every following iteration until the next
 * event point would be the same: the clock advances by the whole iterations
 * that end before `deadline`. The next event point is then reached at the
 * same block with the same clock as without the skip: nothing the program
 * can observe changes. Pacing to real time (ps2_live) is unaffected. */
void ps2_idle(Ps2Ctx* c, uint32_t head);
#ifdef PS2_BUDGET
/* budget harnesses count blocks: no skip, so that the budget keeps its meaning */
#define PS2_IDLE(c, head) (void)0
#define PS2_IDLE_ENTER(c) (void)0
#else
#define PS2_IDLE(c, head) ps2_idle((c), (head))
#define PS2_IDLE_ENTER(c) ((c)->idle_head = 0) /* entering the loop: no previous iteration */
#endif

static inline void ps2_enter(Ps2Ctx* c, uint32_t pc) {
    uint32_t limit = c->max_depth ? c->max_depth : PS2_DEFAULT_MAX_DEPTH;
    if (++c->depth > limit) ps2_fault(c, PS2_FAULT_DEPTH, pc, c->depth);
}
static inline void ps2_leave(Ps2Ctx* c) { --c->depth; }

/* ---- COP1: EE FPU (implemented in ps2_fpu.c). Register numbers as operands. */
#define PS2_FCR31_C (1u << 23)
#define PS2_FCR31_I (1u << 17)
#define PS2_FCR31_D (1u << 16)
#define PS2_FCR31_O (1u << 15)
#define PS2_FCR31_U (1u << 14)
#define PS2_FCR31_SI (1u << 6)
#define PS2_FCR31_SD (1u << 5)
#define PS2_FCR31_SO (1u << 4)
#define PS2_FCR31_SU (1u << 3)
#define PS2_FPU_OP(name) void name(Ps2Ctx* c, unsigned d, unsigned s, unsigned t);
PS2_FPU_OP(ps2_add_s) PS2_FPU_OP(ps2_sub_s) PS2_FPU_OP(ps2_mul_s) PS2_FPU_OP(ps2_div_s)
PS2_FPU_OP(ps2_sqrt_s) PS2_FPU_OP(ps2_rsqrt_s) PS2_FPU_OP(ps2_abs_s) PS2_FPU_OP(ps2_neg_s)
PS2_FPU_OP(ps2_mov_s) PS2_FPU_OP(ps2_adda_s) PS2_FPU_OP(ps2_suba_s) PS2_FPU_OP(ps2_mula_s)
PS2_FPU_OP(ps2_madd_s) PS2_FPU_OP(ps2_msub_s) PS2_FPU_OP(ps2_madda_s) PS2_FPU_OP(ps2_msuba_s)
PS2_FPU_OP(ps2_cvt_w_s) PS2_FPU_OP(ps2_cvt_s_w) PS2_FPU_OP(ps2_max_s) PS2_FPU_OP(ps2_min_s)
PS2_FPU_OP(ps2_c_f_s) PS2_FPU_OP(ps2_c_eq_s) PS2_FPU_OP(ps2_c_lt_s) PS2_FPU_OP(ps2_c_le_s)
#undef PS2_FPU_OP
uint32_t ps2_cfc1(Ps2Ctx* c, unsigned fcr);
void ps2_ctc1(Ps2Ctx* c, unsigned fcr, uint32_t v);
/* Pure bit-level operations (exposed for tests): flags returned in *fl as PS2_FCR31_O/U/I/D. */
uint32_t ps2f_add(uint32_t a, uint32_t b, uint32_t* fl);
uint32_t ps2f_sub(uint32_t a, uint32_t b, uint32_t* fl);
uint32_t ps2f_mul(uint32_t a, uint32_t b, uint32_t* fl);
uint32_t ps2f_div(uint32_t a, uint32_t b, uint32_t* fl);
uint32_t ps2f_sqrt(uint32_t a, uint32_t* fl);
int64_t ps2f_key(uint32_t v); /* ordering key: denormal = 0, +0 = -0 */

/* ---- COP2: VU0 macro mode (implemented in ps2_vu0.c) --------------------
 * Same arithmetic core as the FPU (truncation, no Inf/NaN, saturation,
 * flush to zero). MAC/status/clip flags are not modelled: reading them is
 * rejected at recompilation. dest: bit 3 = x .. bit 0 = w. sel: 0..3 =
 * broadcast lane x..w of ft, 4 = ft per lane, 5 = Q. vf0 reads (0,0,0,1)
 * and ignores writes. */
#define PS2_VSEL_VEC 4u
#define PS2_VSEL_Q 5u
#define PS2_VU_FD_OP(name) void name(Ps2Ctx* c, unsigned dest, unsigned fd, unsigned fs, unsigned ft, unsigned sel);
#define PS2_VU_ACC_OP(name) void name(Ps2Ctx* c, unsigned dest, unsigned fs, unsigned ft, unsigned sel);
PS2_VU_FD_OP(ps2_vadd) PS2_VU_FD_OP(ps2_vsub) PS2_VU_FD_OP(ps2_vmul) PS2_VU_FD_OP(ps2_vmadd) PS2_VU_FD_OP(ps2_vmsub)
PS2_VU_FD_OP(ps2_vmax) PS2_VU_FD_OP(ps2_vmini)
PS2_VU_ACC_OP(ps2_vadda) PS2_VU_ACC_OP(ps2_vsuba) PS2_VU_ACC_OP(ps2_vmula) PS2_VU_ACC_OP(ps2_vmadda) PS2_VU_ACC_OP(ps2_vmsuba)
void ps2_vopmula(Ps2Ctx* c, unsigned fs, unsigned ft);               /* ACC.xyz = fs.yzx * ft.zxy */
void ps2_vopmsub(Ps2Ctx* c, unsigned fd, unsigned fs, unsigned ft);  /* fd.xyz = ACC.xyz - fs.yzx * ft.zxy */
void ps2_vmove(Ps2Ctx* c, unsigned dest, unsigned ft, unsigned fs);  /* ft = fs */
void ps2_vftoi0(Ps2Ctx* c, unsigned dest, unsigned ft, unsigned fs); /* ft = int32(fs), truncated, saturated (DEC-187) */
void ps2_vmr32(Ps2Ctx* c, unsigned dest, unsigned ft, unsigned fs);  /* ft = fs.yzwx */
void ps2_vdiv(Ps2Ctx* c, unsigned fs, unsigned fsf, unsigned ft, unsigned ftf);   /* Q = fs.fsf / ft.ftf */
void ps2_vsqrt(Ps2Ctx* c, unsigned ft, unsigned ftf);                             /* Q = sqrt(|ft.ftf|) */
void ps2_vrsqrt(Ps2Ctx* c, unsigned fs, unsigned fsf, unsigned ft, unsigned ftf); /* Q = fs.fsf / sqrt(|ft.ftf|) */
uint32_t ps2_cfc2(Ps2Ctx* c, unsigned reg, uint32_t pc, uint32_t word);         /* through cop2_ctrl, else fault */
void ps2_ctc2(Ps2Ctx* c, unsigned reg, uint32_t v, uint32_t pc, uint32_t word);
void ps2_qmtc2(Ps2Ctx* c, unsigned vf, const uint64_t* g);
void ps2_qmfc2(Ps2Ctx* c, uint64_t* g, unsigned vf);
void ps2_lqc2(Ps2Ctx* c, uint32_t a, unsigned vf, uint32_t pc);      /* 16-byte aligned, else alignment fault (to confirm) */
void ps2_sqc2(Ps2Ctx* c, uint32_t a, unsigned vf, uint32_t pc);

/* ---- integer helpers (portable: no implementation-defined conversions) */
static inline uint64_t ps2_sext32(uint64_t x) { return ((x & 0xffffffffu) ^ 0x80000000u) - UINT64_C(0x80000000); }
static inline uint64_t ps2_sar32(uint64_t x, uint64_t s) {
    uint32_t v = (uint32_t)x, n = (uint32_t)(s & 31);
    uint32_t r = v >> n;
    if (v & 0x80000000u) r |= ~(0xffffffffu >> n);
    return ps2_sext32(r);
}
static inline uint64_t ps2_sar64(uint64_t x, uint64_t s) {
    unsigned n = (unsigned)(s & 63);
    uint64_t r = x >> n;
    if (x >> 63) r |= ~(UINT64_MAX >> n);
    return r;
}
static inline uint64_t ps2_slts(uint64_t a, uint64_t b) { return (a ^ (UINT64_C(1) << 63)) < (b ^ (UINT64_C(1) << 63)); }

static inline uint64_t ps2_add32ov(Ps2Ctx* c, uint64_t a, uint64_t b, uint32_t pc) {
    uint32_t x = (uint32_t)a, y = (uint32_t)b, r = x + y;
    if (((x ^ r) & (y ^ r)) >> 31) ps2_fault(c, PS2_FAULT_OVERFLOW, pc, 0);
    return ps2_sext32(r);
}
static inline uint64_t ps2_sub32ov(Ps2Ctx* c, uint64_t a, uint64_t b, uint32_t pc) {
    uint32_t x = (uint32_t)a, y = (uint32_t)b, r = x - y;
    if (((x ^ y) & (x ^ r)) >> 31) ps2_fault(c, PS2_FAULT_OVERFLOW, pc, 0);
    return ps2_sext32(r);
}
static inline uint64_t ps2_add64ov(Ps2Ctx* c, uint64_t a, uint64_t b, uint32_t pc) {
    uint64_t r = a + b;
    if (((a ^ r) & (b ^ r)) >> 63) ps2_fault(c, PS2_FAULT_OVERFLOW, pc, 0);
    return r;
}
static inline uint64_t ps2_sub64ov(Ps2Ctx* c, uint64_t a, uint64_t b, uint32_t pc) {
    uint64_t r = a - b;
    if (((a ^ b) & (a ^ r)) >> 63) ps2_fault(c, PS2_FAULT_OVERFLOW, pc, 0);
    return r;
}

/* Multiply/divide unit. p selects the pipeline: 0 = LO/HI, 1 = LO1/HI1
 * (bits 64..127 of LO/HI on the EE; mult1, div1, madd1, ...). */
/* MULT/MULTU: LO/HI = sign-extended low/high words of the 64-bit product. */
static inline void ps2_mult(Ps2Ctx* c, unsigned p, uint64_t a, uint64_t b) {
    /* low 64 bits of the two's-complement product, computed unsigned */
    uint64_t r = ps2_sext32(a) * ps2_sext32(b);
    c->lo[p] = ps2_sext32(r);
    c->hi[p] = ps2_sext32(r >> 32);
}
static inline void ps2_multu(Ps2Ctx* c, unsigned p, uint64_t a, uint64_t b) {
    uint64_t r = (uint64_t)(uint32_t)a * (uint32_t)b;
    c->lo[p] = ps2_sext32(r);
    c->hi[p] = ps2_sext32(r >> 32);
}
/* MADD/MADDU: HI:LO (low words) += product, modulo 2^64; halves sign-extended. */
static inline void ps2_madd(Ps2Ctx* c, unsigned p, uint64_t a, uint64_t b) {
    uint64_t acc = ((uint64_t)(uint32_t)c->hi[p] << 32) | (uint32_t)c->lo[p];
    acc += ps2_sext32(a) * ps2_sext32(b);
    c->lo[p] = ps2_sext32(acc);
    c->hi[p] = ps2_sext32(acc >> 32);
}
static inline void ps2_maddu(Ps2Ctx* c, unsigned p, uint64_t a, uint64_t b) {
    uint64_t acc = ((uint64_t)(uint32_t)c->hi[p] << 32) | (uint32_t)c->lo[p];
    acc += (uint64_t)(uint32_t)a * (uint32_t)b;
    c->lo[p] = ps2_sext32(acc);
    c->hi[p] = ps2_sext32(acc >> 32);
}
/* DIV/DIVU. EE results for the undefined cases (to confirm on hardware):
 *   DIV  x/0       : LO = (x < 0) ? 1 : -1, HI = x
 *   DIV  INT_MIN/-1: LO = INT_MIN,          HI = 0
 *   DIVU x/0       : LO = -1 (0xffffffff sign-extended), HI = x */
static inline void ps2_div(Ps2Ctx* c, unsigned p, uint64_t a, uint64_t b) {
    uint32_t x = (uint32_t)a, y = (uint32_t)b;
    if (y == 0) {
        c->lo[p] = (x >> 31) ? 1u : UINT64_MAX;
        c->hi[p] = ps2_sext32(x);
    } else if (x == 0x80000000u && y == 0xffffffffu) {
        c->lo[p] = ps2_sext32(x);
        c->hi[p] = 0;
    } else {
        /* truncating signed division on magnitudes (C99 semantics) */
        uint32_t nx = x >> 31, ny = y >> 31;
        uint32_t ax = nx ? 0u - x : x, ay = ny ? 0u - y : y;
        uint32_t q = ax / ay, r = ax % ay;
        c->lo[p] = ps2_sext32((nx ^ ny) ? 0u - q : q);
        c->hi[p] = ps2_sext32(nx ? 0u - r : r);
    }
}
static inline void ps2_divu(Ps2Ctx* c, unsigned p, uint64_t a, uint64_t b) {
    uint32_t x = (uint32_t)a, y = (uint32_t)b;
    if (y == 0) {
        c->lo[p] = UINT64_MAX;
        c->hi[p] = ps2_sext32(x);
    } else {
        c->lo[p] = ps2_sext32(x / y);
        c->hi[p] = ps2_sext32(x % y);
    }
}

/* ---- COP0: only registers with a native meaning (DEC-013) --------------
 * 12 Status : EIE (bit 16) reflects the native interrupt-delivery flag
 *             (ei/di); IE (bit 0) reads 1: di never clears it, and the
 *             StartThread of a newer libkernel refuses to work without it
 *             (Budokai 3, DEC-187). All other bits read 0 (to confirm).
 * 28 TagLo  : 0. Caches do not exist for native code, so a cache-tag read
 *             after `cache` reports an invalid line. */
#define PS2_STATUS_EIE 0x00010000u
#define PS2_STATUS_IE 0x1u
static inline uint64_t ps2_cop0_read(Ps2Ctx* c, unsigned reg) {
    return reg != 12 ? 0 : c->intr_disabled ? PS2_STATUS_IE : PS2_STATUS_EIE | PS2_STATUS_IE;
}
/* Status written in kernel mode just before `mtc0 $ra, ErrorEPC; eret`
 * (libkernel's atomic writes to timer 2, DEC-187): the function returns to
 * its caller with the interrupt flag of the value written. Without ERL the
 * eret would go to EPC, which has no native meaning. */
#define PS2_STATUS_ERL 0x4u
static inline void ps2_status_return(Ps2Ctx* c, uint32_t status, uint32_t pc, uint32_t word) {
    if (!(status & PS2_STATUS_ERL)) ps2_fault(c, PS2_FAULT_UNSUPPORTED, pc, word);
    c->intr_disabled = (status & PS2_STATUS_EIE) ? 0 : 1;
    if (status & PS2_STATUS_EIE) c->deadline = 0;
}

/* ---- guest memory ------------------------------------------------------
 * Fixed map, the one the kernel and libkernel's TLB set-up give user code
 * (ps2_kernel.c checks the program's TLB entries against it):
 *   0x70000000-0x70003fff  scratchpad;
 *   0x20000000-0x3fffffff  uncached (0x2) and uncached-accelerated (0x3)
 *                          mirrors of RAM: physical = addr & 0x0fffffff;
 *   otherwise              physical = addr & 0x1fffffff (kuseg 0x0/0x1,
 *                          kseg0, kseg1): RAM below 32 MiB, hardware
 *                          registers from 0x10000000. */
static inline uint32_t ps2_phys(uint32_t a) { return (a >> 29) == 1 ? a & 0x0fffffffu : a & 0x1fffffffu; }
static inline uint8_t* ps2_mem(Ps2Ctx* c, uint32_t a, uint32_t size, uint32_t pc) {
    if (a & (size - 1)) ps2_fault(c, PS2_FAULT_ALIGN, pc, a);
    if ((a >> 28) == 7) {
        uint32_t o = a & 0x0fffffffu;
        if (o < PS2_SPR_SIZE) return c->spr + o; /* aligned: o + size <= PS2_SPR_SIZE */
        ps2_fault(c, PS2_FAULT_ADDRESS, pc, a);
    }
    uint32_t p = ps2_phys(a);
    if (p < PS2_RAM_SIZE) return c->ram + p;
    ps2_fault(c, PS2_FAULT_ADDRESS, pc, a);
}
static inline uint64_t ps2_ld(Ps2Ctx* c, uint32_t a, uint32_t size, int sign, uint32_t pc) {
    uint64_t v = 0;
    if ((a >> 28) != 7 && ps2_phys(a) >= 0x10000000u && c->io_load && !(a & (size - 1)) &&
        (c->io_stable = 0, c->io_load(c, ps2_phys(a), size, &v, pc))) {
        if (!c->io_stable) ++c->idle_seq; /* a value that may follow the clock: no idle skip across it */
        if (size < 8) v &= (UINT64_C(1) << (8 * size)) - 1;
    } else {
        const uint8_t* p = ps2_mem(c, a, size, pc);
        for (uint32_t i = 0; i < size; ++i) v |= (uint64_t)p[i] << (8 * i); /* little-endian, host independent */
    }
    if (sign && size < 8) {
        uint64_t m = UINT64_C(1) << (8 * size - 1);
        v = (v ^ m) - m;
    }
    return v;
}
static inline void ps2_st(Ps2Ctx* c, uint32_t a, uint32_t size, uint64_t v, uint32_t pc) {
    if ((a >> 28) != 7 && ps2_phys(a) >= 0x10000000u && c->io_store && !(a & (size - 1)) &&
        c->io_store(c, ps2_phys(a), size, v, pc))
        return;
    uint8_t* p = ps2_mem(c, a, size, pc);
    for (uint32_t i = 0; i < size; ++i) p[i] = (uint8_t)(v >> (8 * i));
}
/* LQ/SQ ignore the low 4 address bits (EE rule). */
static inline void ps2_lq(Ps2Ctx* c, uint32_t a, uint64_t* dst, uint32_t pc) {
    a &= ~15u;
    uint64_t l = ps2_ld(c, a, 8, 0, pc), h = ps2_ld(c, a + 8, 8, 0, pc);
    if (dst) { dst[0] = l; dst[1] = h; }
}
static inline void ps2_sq(Ps2Ctx* c, uint32_t a, const uint64_t* src, uint32_t pc) {
    a &= ~15u;
    ps2_st(c, a, 8, src[0], pc);
    ps2_st(c, a + 8, 8, src[1], pc);
}

/* Unaligned partial accesses (little-endian MIPS). k = byte offset in the
 * aligned word/doubleword. LWR with k != 0 keeps bits 32..63 of rt
 * (R4000-style behaviour, to confirm); LWL and LWR with k == 0 sign-extend. */
static inline uint64_t ps2_lwl(Ps2Ctx* c, uint32_t a, uint64_t rt, uint32_t pc) {
    uint32_t k = a & 3, w = (uint32_t)ps2_ld(c, a & ~3u, 4, 0, pc);
    uint32_t r = ((uint32_t)rt & (0x00ffffffu >> (8 * k))) | (w << (24 - 8 * k));
    return ps2_sext32(r);
}
static inline uint64_t ps2_lwr(Ps2Ctx* c, uint32_t a, uint64_t rt, uint32_t pc) {
    uint32_t k = a & 3, w = (uint32_t)ps2_ld(c, a & ~3u, 4, 0, pc);
    uint32_t r = ((uint32_t)rt & ~(0xffffffffu >> (8 * k))) | (w >> (8 * k));
    return k == 0 ? ps2_sext32(r) : ((rt & ~UINT64_C(0xffffffff)) | r);
}
static inline uint64_t ps2_ldl(Ps2Ctx* c, uint32_t a, uint64_t rt, uint32_t pc) {
    uint32_t k = a & 7;
    uint64_t d = ps2_ld(c, a & ~7u, 8, 0, pc);
    return (rt & (UINT64_C(0x00ffffffffffffff) >> (8 * k))) | (d << (56 - 8 * k));
}
static inline uint64_t ps2_ldr(Ps2Ctx* c, uint32_t a, uint64_t rt, uint32_t pc) {
    uint32_t k = a & 7;
    uint64_t d = ps2_ld(c, a & ~7u, 8, 0, pc);
    return (rt & ~(UINT64_MAX >> (8 * k))) | (d >> (8 * k));
}
static inline void ps2_swl(Ps2Ctx* c, uint32_t a, uint64_t rt, uint32_t pc) {
    uint32_t k = a & 3, w = (uint32_t)ps2_ld(c, a & ~3u, 4, 0, pc);
    uint32_t r = (w & (uint32_t)(0xffffff00u << (8 * k))) | ((uint32_t)rt >> (24 - 8 * k));
    ps2_st(c, a & ~3u, 4, r, pc);
}
static inline void ps2_swr(Ps2Ctx* c, uint32_t a, uint64_t rt, uint32_t pc) {
    uint32_t k = a & 3, w = (uint32_t)ps2_ld(c, a & ~3u, 4, 0, pc);
    uint32_t r = (w & ~(uint32_t)(0xffffffffu << (8 * k))) | (uint32_t)((uint32_t)rt << (8 * k));
    ps2_st(c, a & ~3u, 4, r, pc);
}
static inline void ps2_sdl(Ps2Ctx* c, uint32_t a, uint64_t rt, uint32_t pc) {
    uint32_t k = a & 7;
    uint64_t d = ps2_ld(c, a & ~7u, 8, 0, pc);
    ps2_st(c, a & ~7u, 8, (d & (UINT64_C(0xffffffffffffff00) << (8 * k))) | (rt >> (56 - 8 * k)), pc);
}
static inline void ps2_sdr(Ps2Ctx* c, uint32_t a, uint64_t rt, uint32_t pc) {
    uint32_t k = a & 7;
    uint64_t d = ps2_ld(c, a & ~7u, 8, 0, pc);
    ps2_st(c, a & ~7u, 8, (d & ~(UINT64_MAX << (8 * k))) | (rt << (8 * k)), pc);
}

/* ---- 128-bit MMI subset (d may alias s or t) ---------------------------- */
static inline void ps2_pand(uint64_t* d, const uint64_t* s, const uint64_t* t) { uint64_t l = s[0] & t[0], h = s[1] & t[1]; d[0] = l; d[1] = h; }
static inline void ps2_por(uint64_t* d, const uint64_t* s, const uint64_t* t) { uint64_t l = s[0] | t[0], h = s[1] | t[1]; d[0] = l; d[1] = h; }
static inline void ps2_pxor(uint64_t* d, const uint64_t* s, const uint64_t* t) { uint64_t l = s[0] ^ t[0], h = s[1] ^ t[1]; d[0] = l; d[1] = h; }
static inline void ps2_pnor(uint64_t* d, const uint64_t* s, const uint64_t* t) { uint64_t l = ~(s[0] | t[0]), h = ~(s[1] | t[1]); d[0] = l; d[1] = h; }
/* PCPYLD: d.lo = t.lo, d.hi = s.lo.   PCPYUD: d.lo = s.hi, d.hi = t.hi. */
static inline void ps2_pcpyld(uint64_t* d, const uint64_t* s, const uint64_t* t) { uint64_t l = t[0], h = s[0]; d[0] = l; d[1] = h; }
static inline void ps2_pcpyud(uint64_t* d, const uint64_t* s, const uint64_t* t) { uint64_t l = s[1], h = t[1]; d[0] = l; d[1] = h; }
/* PSUBB: 16 independent wrapping byte subtractions (SWAR, no carry between bytes). */
static inline uint64_t ps2_subb64(uint64_t a, uint64_t b) {
    const uint64_t H = UINT64_C(0x8080808080808080);
    return ((a | H) - (b & ~H)) ^ ((a ^ ~b) & H);
}
static inline void ps2_psubb(uint64_t* d, const uint64_t* s, const uint64_t* t) {
    uint64_t l = ps2_subb64(s[0], t[0]), h = ps2_subb64(s[1], t[1]);
    d[0] = l; d[1] = h;
}
/* PADDUB: 16 unsigned byte additions saturating at 0xff. */
static inline uint64_t ps2_addub64(uint64_t a, uint64_t b) {
    uint64_t r = 0;
    for (unsigned i = 0; i < 64; i += 8) {
        unsigned v = (unsigned)((a >> i) & 0xff) + (unsigned)((b >> i) & 0xff);
        r |= (uint64_t)(v > 0xff ? 0xff : v) << i;
    }
    return r;
}
static inline void ps2_paddub(uint64_t* d, const uint64_t* s, const uint64_t* t) {
    uint64_t l = ps2_addub64(s[0], t[0]), h = ps2_addub64(s[1], t[1]);
    d[0] = l; d[1] = h;
}

/* PSUBW: 4 wrapping 32-bit subtractions. */
static inline uint64_t ps2_subw64(uint64_t a, uint64_t b) {
    uint32_t l = (uint32_t)a - (uint32_t)b, h = (uint32_t)(a >> 32) - (uint32_t)(b >> 32);
    return (uint64_t)h << 32 | l;
}
static inline void ps2_psubw(uint64_t* d, const uint64_t* s, const uint64_t* t) {
    uint64_t l = ps2_subw64(s[0], t[0]), h = ps2_subw64(s[1], t[1]);
    d[0] = l; d[1] = h;
}
/* PCPYH rd, rt: halfword 0 of t replicated over d's low doubleword,
 * halfword 4 of t over d's high doubleword (s is unused, encoded as $zero). */
static inline void ps2_pcpyh(uint64_t* d, const uint64_t* s, const uint64_t* t) {
    (void)s;
    uint64_t l = (t[0] & 0xffff) * UINT64_C(0x0001000100010001), h = (t[1] & 0xffff) * UINT64_C(0x0001000100010001);
    d[0] = l; d[1] = h;
}
/* QFSRV: rd = low 128 bits of (rs:rt) >> (8 * sa); rs is the high quadword. */
static inline void ps2_qfsrv(uint64_t* d, const uint64_t* s, const uint64_t* t, uint32_t sa) {
    uint64_t w[4] = {t[0], t[1], s[0], s[1]}, r[2];
    unsigned bits = (sa & 15u) * 8u, q = bits / 64u, k = bits % 64u;
    for (unsigned i = 0; i < 2; ++i)
        r[i] = k ? (w[i + q] >> k) | (w[i + q + 1] << (64u - k)) : w[i + q];
    d[0] = r[0];
    d[1] = r[1];
}

/* ---- halfword / byte MMI (DEC-187: Budokai 2 and 3) ----------------------
 * Lane by lane on 64-bit halves; results are complete before d is written
 * (d may alias s or t). */
static inline uint64_t ps2_h64(uint64_t a, uint64_t b, int op) { /* op: 0 addh 1 addsh 2 cgth 3 maxh 4 minh */
    uint64_t r = 0;
    for (unsigned i = 0; i < 64; i += 16) {
        const int32_t x = (int32_t)((((uint32_t)(a >> i) & 0xffffu) ^ 0x8000u)) - 0x8000;
        const int32_t y = (int32_t)((((uint32_t)(b >> i) & 0xffffu) ^ 0x8000u)) - 0x8000;
        int32_t v = x + y;
        if (op == 1) v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        else if (op == 2) v = x > y ? 0xffff : 0;
        else if (op == 3) v = x > y ? x : y;
        else if (op == 4) v = x < y ? x : y;
        r |= (uint64_t)((uint32_t)v & 0xffffu) << i;
    }
    return r;
}
#define PS2_MMI_H(name, op)                                                                \
    static inline void name(uint64_t* d, const uint64_t* s, const uint64_t* t) {           \
        const uint64_t l = ps2_h64(s[0], t[0], op), h = ps2_h64(s[1], t[1], op);           \
        d[0] = l; d[1] = h;                                                                \
    }
PS2_MMI_H(ps2_paddh, 0)  /* wrapping */
PS2_MMI_H(ps2_paddsh, 1) /* signed saturation */
PS2_MMI_H(ps2_pcgth, 2)  /* signed s > t: all ones */
PS2_MMI_H(ps2_pmaxh, 3)
PS2_MMI_H(ps2_pminh, 4)
#undef PS2_MMI_H
/* PADDUW: 4 unsigned 32-bit additions saturating at 0xffffffff. */
static inline uint64_t ps2_adduw64(uint64_t a, uint64_t b) {
    const uint64_t l = (a & 0xffffffffu) + (b & 0xffffffffu), h = (a >> 32) + (b >> 32);
    return (h >> 32 ? UINT64_C(0xffffffff) : h) << 32 | (l >> 32 ? UINT64_C(0xffffffff) : l);
}
static inline void ps2_padduw(uint64_t* d, const uint64_t* s, const uint64_t* t) {
    const uint64_t l = ps2_adduw64(s[0], t[0]), h = ps2_adduw64(s[1], t[1]);
    d[0] = l; d[1] = h;
}
/* The low 4 bytes of x, each in the low byte of a halfword; and back. */
static inline uint64_t ps2_spread4(uint64_t x) {
    x &= 0xffffffffu;
    x = (x | x << 16) & UINT64_C(0x0000ffff0000ffff);
    return (x | x << 8) & UINT64_C(0x00ff00ff00ff00ff);
}
static inline uint64_t ps2_even4(uint64_t x) {
    x &= UINT64_C(0x00ff00ff00ff00ff);
    x = (x | x >> 8) & UINT64_C(0x0000ffff0000ffff);
    return (x | x >> 16) & 0xffffffffu;
}
/* PEXTLB / PEXTUB: bytes of the low / high doublewords, t in the even places, s in the odd ones. */
static inline void ps2_pextlb(uint64_t* d, const uint64_t* s, const uint64_t* t) {
    const uint64_t a = s[0], b = t[0];
    d[0] = ps2_spread4(a) << 8 | ps2_spread4(b);
    d[1] = ps2_spread4(a >> 32) << 8 | ps2_spread4(b >> 32);
}
static inline void ps2_pextub(uint64_t* d, const uint64_t* s, const uint64_t* t) {
    const uint64_t a = s[1], b = t[1];
    d[0] = ps2_spread4(a) << 8 | ps2_spread4(b);
    d[1] = ps2_spread4(a >> 32) << 8 | ps2_spread4(b >> 32);
}
/* PPACB: even bytes of t in the low doubleword, of s in the high one. */
static inline void ps2_ppacb(uint64_t* d, const uint64_t* s, const uint64_t* t) {
    const uint64_t l = ps2_even4(t[0]) | ps2_even4(t[1]) << 32, h = ps2_even4(s[0]) | ps2_even4(s[1]) << 32;
    d[0] = l; d[1] = h;
}
/* PSLLH / PSRLH / PSRAH: 8 halfword shifts, n = 0..15. */
static inline void ps2_psllh(uint64_t* d, const uint64_t* t, unsigned n) {
    const uint64_t m = (UINT64_C(0xffff) << n & 0xffffu) * UINT64_C(0x0001000100010001);
    d[0] = t[0] << n & m; d[1] = t[1] << n & m;
}
static inline void ps2_psrlh(uint64_t* d, const uint64_t* t, unsigned n) {
    const uint64_t m = (UINT64_C(0xffff) >> n) * UINT64_C(0x0001000100010001);
    d[0] = t[0] >> n & m; d[1] = t[1] >> n & m;
}
static inline void ps2_psrah(uint64_t* d, const uint64_t* t, unsigned n) {
    const uint64_t m = (UINT64_C(0xffff) >> n) * UINT64_C(0x0001000100010001), ones = UINT64_C(0xffff) & ~(UINT64_C(0xffff) >> n);
    for (unsigned k = 0; k < 2; ++k) {
        const uint64_t sign = t[k] >> 15 & UINT64_C(0x0001000100010001);
        d[k] = (t[k] >> n & m) | sign * ones;
    }
}

/* Start of a guest basic block of n instructions: guest clock, event point. */
#ifdef PS2_BUDGET
#define PS2_BUDGET_STEP(c, pc) if (--(c)->budget < 0) ps2_fault((c), PS2_FAULT_BUDGET, (pc), 0)
#else
#define PS2_BUDGET_STEP(c, pc) (void)0
#endif
#define PS2_BLOCK(c, pc, n)                                    \
    do {                                                       \
        PS2_BUDGET_STEP(c, pc);                                \
        (c)->clock += (n);                                     \
        if ((c)->clock >= (c)->deadline) ps2_tick((c), (pc)); \
    } while (0)

#ifdef __cplusplus
}
#endif
#endif /* PS2_RUNTIME_H */
