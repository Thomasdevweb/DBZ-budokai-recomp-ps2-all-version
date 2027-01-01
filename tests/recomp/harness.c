/* Execution tests of recompiled code (C backend output of ps2-gen-cases).
 *
 * References below are written directly from the MIPS III/IV + EE
 * specification with ordinary C arithmetic; they deliberately do not use
 * the runtime's helpers, so a wrong helper cannot validate itself.
 * The undefined-by-MIPS cases (division by zero, INT_MIN / -1) follow the
 * EE behaviour assumed in DEC-011 (to confirm on hardware). */
#include "runtime/ps2_runtime.h"
#include "cases.h"

#include <fenv.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>

extern const Ps2FuncEntry cases_functions[];
extern const size_t cases_function_count;

enum { V0 = 2, V1 = 3, A0 = 4, A1 = 5, SP = 29, RA = 31 };
#define G(n) C.gpr[n][0]
#define N_INPUTS 2000

static Ps2Ctx C;
static uint8_t* ram;
static uint8_t spr[PS2_SPR_SIZE];
static jmp_buf jb;
static int fault_kind;
static uint32_t fault_pc, fault_addr;
static long checks, failures, case_failures;
static const char* current = "";

static void on_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr) {
    (void)c;
    fault_kind = kind;
    fault_pc = pc;
    fault_addr = addr;
    longjmp(jb, 1);
}

static uint64_t rng = 0x9e3779b97f4a7c15u;
static uint64_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}
/* Random value biased towards edge cases. */
static uint64_t rval(void) {
    switch (rnd() % 10) {
    case 0: return 0;
    case 1: return UINT64_MAX;
    case 2: return UINT64_C(0xffffffff80000000);
    case 3: return 0x7fffffff;
    case 4: return rnd() % 64;
    case 5: return (uint64_t)(int64_t)(int32_t)(uint32_t)rnd(); /* canonical 32-bit value */
    case 6: return UINT64_C(1) << 63;
    default: return rnd();
    }
}
static uint32_t rn32(uint32_t n) { return (uint32_t)(rnd() % n); }
static uint64_t sx32(uint64_t x) { return (uint64_t)(int64_t)(int32_t)(uint32_t)x; }
static uint64_t sx16(uint64_t x) { return (uint64_t)(int64_t)(int16_t)(uint16_t)x; }
static uint64_t sx8(uint64_t x) { return (uint64_t)(int64_t)(int8_t)(uint8_t)x; }

static void reset(void) {
    memset(C.gpr, 0, sizeof C.gpr);
    memset(C.lo, 0, sizeof C.lo);
    memset(C.hi, 0, sizeof C.hi);
    C.sa = 0;
    C.intr_disabled = 0;
    memset(C.vf, 0, sizeof C.vf);
    memset(C.vacc, 0, sizeof C.vacc);
    C.vq = 0;
    G(SP) = 0x01f00000;
    G(RA) = 0x00abcde8;
    C.budget = 100000;
    C.syscall = NULL;
}
/* Returns 0 if the function returned normally, else the fault kind. */
static int run(uint32_t addr) {
    fault_kind = 0;
    C.depth = 0; /* a previous fault may have left it non-zero (longjmp) */
    if (setjmp(jb) == 0) {
        ps2_call(&C, addr, 0);
        return 0;
    }
    return fault_kind;
}

#define EXPECT(cond, ...)                                                       \
    do {                                                                        \
        ++checks;                                                               \
        if (!(cond)) {                                                          \
            ++failures;                                                         \
            if (case_failures++ < 5) {                                          \
                fprintf(stderr, "  %s: ", current);                             \
                fprintf(stderr, __VA_ARGS__);                                   \
                fputc('\n', stderr);                                            \
            }                                                                   \
        }                                                                       \
    } while (0)

static long case_start_failures;
static void begin(const char* name) { current = name; case_failures = 0; case_start_failures = failures; }
static void end(int inputs) {
    fprintf(stderr, "[%s] recomp: %s (%d inputs)\n", failures == case_start_failures ? " OK " : "FAIL", current, inputs);
}

/* ---- ALU cases: v0 = op(a0, a1[, old v0]); ovf = overflow exception expected */
typedef uint64_t (*Ref)(uint64_t a, uint64_t b, uint64_t old, int* ovf);
#define REF(name, expr) static uint64_t name(uint64_t a, uint64_t b, uint64_t old, int* ovf) { (void)a; (void)b; (void)old; (void)ovf; return (expr); }
REF(r_addu, sx32(a + b)) REF(r_subu, sx32(a - b)) REF(r_daddu, a + b) REF(r_dsubu, a - b)
REF(r_and, a & b) REF(r_or, a | b) REF(r_xor, a ^ b) REF(r_nor, ~(a | b))
REF(r_slt, (uint64_t)((int64_t)a < (int64_t)b)) REF(r_sltu, (uint64_t)(a < b))
REF(r_movz, b == 0 ? a : old) REF(r_movn, b != 0 ? a : old)
REF(r_addiu, sx32(a - 5)) REF(r_daddiu, a - 32768) REF(r_slti, (uint64_t)((int64_t)a < -100)) REF(r_sltiu, (uint64_t)(a < UINT64_MAX))
REF(r_andi, a & 0x8001) REF(r_ori, a | 0x8001) REF(r_xori, a ^ 0xf00f)
REF(r_lui, UINT64_C(0xffffffff87650000))
REF(r_sll, sx32((uint32_t)a << 7)) REF(r_srl, sx32((uint32_t)a >> 7)) REF(r_sra, sx32((uint64_t)((int32_t)(uint32_t)a >> 7)))
REF(r_dsll, a << 5) REF(r_dsrl, a >> 5) REF(r_dsra, (uint64_t)((int64_t)a >> 5))
REF(r_dsll32, a << 35) REF(r_dsrl32, a >> 35) REF(r_dsra32, (uint64_t)((int64_t)a >> 35))
REF(r_sllv, sx32((uint32_t)a << (b & 31))) REF(r_srlv, sx32((uint32_t)a >> (b & 31)))
REF(r_srav, sx32((uint64_t)((int32_t)(uint32_t)a >> (b & 31))))
REF(r_dsllv, a << (b & 63)) REF(r_dsrlv, a >> (b & 63)) REF(r_dsrav, (uint64_t)((int64_t)a >> (b & 63)))
REF(r_zero, sx32(a)) /* addu v0, zero, a0 is a 32-bit op */
static uint64_t r_add(uint64_t a, uint64_t b, uint64_t old, int* ovf) {
    int64_t s = (int64_t)(int32_t)(uint32_t)a + (int64_t)(int32_t)(uint32_t)b;
    *ovf = s != (int64_t)(int32_t)s;
    return *ovf ? old : (uint64_t)s;
}
static uint64_t r_sub(uint64_t a, uint64_t b, uint64_t old, int* ovf) {
    int64_t s = (int64_t)(int32_t)(uint32_t)a - (int64_t)(int32_t)(uint32_t)b;
    *ovf = s != (int64_t)(int32_t)s;
    return *ovf ? old : (uint64_t)s;
}
static uint64_t r_addi(uint64_t a, uint64_t b, uint64_t old, int* ovf) { (void)b; return r_add(a, 0x7fff, old, ovf); }
static uint64_t r_dadd(uint64_t a, uint64_t b, uint64_t old, int* ovf) {
    int64_t s;
    *ovf = __builtin_add_overflow((int64_t)a, (int64_t)b, &s);
    return *ovf ? old : (uint64_t)s;
}
static uint64_t r_dsub(uint64_t a, uint64_t b, uint64_t old, int* ovf) {
    int64_t s;
    *ovf = __builtin_sub_overflow((int64_t)a, (int64_t)b, &s);
    return *ovf ? old : (uint64_t)s;
}

static void alu(const char* name, uint32_t addr, Ref ref) {
    begin(name);
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = rval(), b = rval(), old = rnd(), up = rnd();
        if (n % 7 == 0) b = 0;
        G(A0) = a; G(A1) = b; G(V0) = old; C.gpr[V0][1] = up;
        int ovf = 0;
        uint64_t want = ref(a, b, old, &ovf);
        int f = run(addr);
        EXPECT(f == (ovf ? PS2_FAULT_OVERFLOW : 0), "a=%016llx b=%016llx fault %d (overflow expected: %d)",
               (unsigned long long)a, (unsigned long long)b, f, ovf);
        EXPECT(G(V0) == want, "a=%016llx b=%016llx got %016llx want %016llx", (unsigned long long)a,
               (unsigned long long)b, (unsigned long long)G(V0), (unsigned long long)want);
        EXPECT(C.gpr[V0][1] == up, "upper 64 bits of v0 not preserved");
        EXPECT(G(A0) == a && G(A1) == b && G(0) == 0, "sources or $zero modified");
    }
    end(N_INPUTS);
}

static void muldiv(void) {
    begin("mult/multu (3-operand) + mfhi");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = rval(), b = rval();
        G(A0) = a; G(A1) = b;
        int64_t p = (int64_t)(int32_t)(uint32_t)a * (int64_t)(int32_t)(uint32_t)b;
        run(CASE_MULT);
        EXPECT(G(V0) == sx32((uint64_t)p) && G(V1) == sx32((uint64_t)p >> 32) && C.lo[0] == G(V0),
               "mult %llx*%llx", (unsigned long long)a, (unsigned long long)b);
        reset();
        G(A0) = a; G(A1) = b;
        uint64_t q = (uint64_t)(uint32_t)a * (uint32_t)b;
        run(CASE_MULTU);
        EXPECT(G(V0) == sx32(q) && G(V1) == sx32(q >> 32), "multu %llx*%llx", (unsigned long long)a, (unsigned long long)b);
    }
    end(N_INPUTS);
    begin("div/divu + mflo/mfhi");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = rval(), b = (n % 5 == 0) ? 0 : rval();
        if (n % 11 == 0) { a = UINT64_C(0xffffffff80000000); b = UINT64_MAX; }
        G(A0) = a; G(A1) = b;
        int32_t x = (int32_t)(uint32_t)a, y = (int32_t)(uint32_t)b;
        uint64_t lo, hi;
        if (y == 0) { lo = x < 0 ? 1 : UINT64_MAX; hi = sx32(a); }
        else if (x == INT32_MIN && y == -1) { lo = sx32(a); hi = 0; }
        else { lo = sx32((uint64_t)(x / y)); hi = sx32((uint64_t)(x % y)); }
        run(CASE_DIV);
        EXPECT(G(V0) == lo && G(V1) == hi, "div %d/%d: got %llx,%llx", x, y, (unsigned long long)G(V0), (unsigned long long)G(V1));
        reset();
        G(A0) = a; G(A1) = b;
        uint32_t ux = (uint32_t)a, uy = (uint32_t)b;
        lo = uy ? sx32(ux / uy) : UINT64_MAX;
        hi = uy ? sx32(ux % uy) : sx32(ux);
        run(CASE_DIVU);
        EXPECT(G(V0) == lo && G(V1) == hi, "divu %u/%u", ux, uy);
    }
    end(N_INPUTS);
    begin("mtlo/mthi/mflo/mfhi");
    for (int n = 0; n < 200; ++n) {
        reset();
        uint64_t a = rnd(), b = rnd();
        G(A0) = a; G(A1) = b;
        run(CASE_MTLOHI);
        EXPECT(G(V0) == a && G(V1) == b, "64-bit LO/HI moves");
    }
    end(200);
}

/* ---- memory ------------------------------------------------------------ */
static uint64_t rd64(uint32_t p) { uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= (uint64_t)ram[p + (uint32_t)i] << (8 * i); return v; }

static void memory(void) {
    struct { const char* name; uint32_t addr; int kind; } L[] = {
        {"sd+ld", CASE_SD_LD, 0}, {"sd+lw (upper word)", CASE_SD_LW, 1}, {"sd+lwu", CASE_SD_LWU, 2},
        {"sd+lh (byte 6)", CASE_SD_LH, 3}, {"sd+lhu (byte 2)", CASE_SD_LHU, 4}, {"sd+lb (byte 7)", CASE_SD_LB, 5},
        {"sd+lbu (byte 5)", CASE_SD_LBU, 6}, {"sw+ld", CASE_SW_LD, 7}, {"sh+ld", CASE_SH_LD, 8}, {"sb+ld", CASE_SB_LD, 9},
    };
    for (size_t k = 0; k < sizeof L / sizeof L[0]; ++k) {
        begin(L[k].name);
        for (int n = 0; n < N_INPUTS; ++n) {
            reset();
            uint32_t p = 0x00200000u + (uint32_t)(rnd() % 0x10000) * 8;
            uint64_t v = rval(), pre = rnd();
            for (int i = 0; i < 8; ++i) ram[p + 8 + (uint32_t)i] = (uint8_t)(pre >> (8 * i));
            /* address through kseg0 half the time: same physical RAM */
            G(A0) = (n & 1) ? (uint64_t)(int64_t)(int32_t)(0x80000000u | p) : p;
            G(A1) = v;
            int f = run(L[k].addr);
            uint64_t want = 0, mem = 0;
            switch (L[k].kind) {
            case 0: want = v; mem = v; break;
            case 1: want = sx32(v >> 32); mem = v; break;
            case 2: want = (uint32_t)(v >> 32); mem = v; break;
            case 3: want = sx16(v >> 48); mem = v; break;
            case 4: want = (v >> 16) & 0xffff; mem = v; break;
            case 5: want = sx8(v >> 56); mem = v; break;
            case 6: want = (v >> 40) & 0xff; mem = v; break;
            case 7: mem = want = (pre & ~UINT64_C(0xffffffff)) | (uint32_t)v; break;
            case 8: mem = want = (pre & ~UINT64_C(0xffff)) | (v & 0xffff); break;
            case 9: mem = want = (pre & ~UINT64_C(0xff)) | (v & 0xff); break;
            }
            EXPECT(f == 0, "fault %d", f);
            EXPECT(G(V0) == want, "v=%016llx got %016llx want %016llx", (unsigned long long)v, (unsigned long long)G(V0), (unsigned long long)want);
            EXPECT(rd64(p + 8) == mem, "memory bytes (little-endian) differ");
        }
        end(N_INPUTS);
    }

    begin("sq+lq (128-bit, low address bits ignored)");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint32_t p = 0x00200000u + (uint32_t)(rnd() % 0x10000) * 16;
        uint64_t l = rnd(), h = rnd();
        G(A0) = p + (uint32_t)(rnd() % 16);
        C.gpr[A1][0] = l; C.gpr[A1][1] = h;
        int f = run(CASE_LQ_SQ);
        EXPECT(f == 0 && C.gpr[V0][0] == l && C.gpr[V0][1] == h, "128-bit round trip");
        EXPECT(rd64(p) == l && rd64(p + 8) == h, "128-bit memory layout");
    }
    end(N_INPUTS);

    /* Unaligned pairs: the architectural idiom must equal a plain unaligned access. */
    begin("lwl+lwr = unaligned 32-bit load");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint32_t p = 0x00200000u + (uint32_t)(rnd() % 0x80000);
        for (uint32_t i = 0; i < 4; ++i) ram[p + i] = (uint8_t)rnd();
        uint64_t old = rnd();
        G(A0) = p; G(V0) = old;
        uint32_t w = (uint32_t)ram[p] | (uint32_t)ram[p + 1] << 8 | (uint32_t)ram[p + 2] << 16 | (uint32_t)ram[p + 3] << 24;
        int f = run(CASE_LWL_LWR);
        EXPECT(f == 0 && G(V0) == sx32(w), "p=%08x (k=%u) got %016llx want %016llx", p, p & 3, (unsigned long long)G(V0),
               (unsigned long long)sx32(w));
    }
    end(N_INPUTS);
    begin("ldl+ldr = unaligned 64-bit load");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint32_t p = 0x00200000u + (uint32_t)(rnd() % 0x80000);
        for (uint32_t i = 0; i < 8; ++i) ram[p + i] = (uint8_t)rnd();
        G(A0) = p; G(V0) = rnd();
        int f = run(CASE_LDL_LDR);
        EXPECT(f == 0 && G(V0) == rd64(p), "p=%08x (k=%u)", p, p & 7);
    }
    end(N_INPUTS);
    struct { const char* name; uint32_t addr; uint32_t size; } S[] = {
        {"swl+swr = unaligned 32-bit store", CASE_SWL_SWR, 4}, {"sdl+sdr = unaligned 64-bit store", CASE_SDL_SDR, 8}};
    for (int k = 0; k < 2; ++k) {
        begin(S[k].name);
        for (int n = 0; n < N_INPUTS; ++n) {
            reset();
            uint32_t p = 0x00200010u + (uint32_t)(rnd() % 0x80000);
            uint8_t before[32];
            for (uint32_t i = 0; i < 32; ++i) before[i] = ram[p - 16 + i] = (uint8_t)rnd();
            uint64_t v = rnd();
            G(A0) = p; G(A1) = v;
            int f = run(S[k].addr);
            int ok = f == 0;
            for (uint32_t i = 0; i < 32; ++i) {
                uint32_t q = p - 16 + i;
                uint8_t want = (uint8_t)((q >= p && q < p + S[k].size) ? (v >> (8 * (q - p))) & 0xff : before[i]);
                if (ram[q] != want) ok = 0;
            }
            EXPECT(ok, "p=%08x (k=%u)", p, p & (S[k].size - 1));
        }
        end(N_INPUTS);
    }

    begin("address map and memory faults");
    reset();
    ram[0x200000] = 0x11; ram[0x200001] = 0x22; ram[0x200002] = 0x33; ram[0x200003] = 0x84;
    spr[0x10] = 0x78; spr[0x11] = 0x56; spr[0x12] = 0x34; spr[0x13] = 0x12;
    struct { uint32_t a; int fault; uint64_t v; } M[] = {
        {0x00200000u, 0, UINT64_C(0xffffffff84332211)},  /* kuseg */
        {0x80200000u, 0, UINT64_C(0xffffffff84332211)},  /* kseg0 alias */
        {0xa0200000u, 0, UINT64_C(0xffffffff84332211)},  /* kseg1 alias */
        {0x20200000u, 0, UINT64_C(0xffffffff84332211)},  /* uncached mirror */
        {0x30200000u, 0, UINT64_C(0xffffffff84332211)},  /* uncached-accelerated mirror (TLB of SLPS-25174) */
        {0x32000000u, PS2_FAULT_ADDRESS, 0},             /* mirror beyond 32 MiB */
        {0x70000010u, 0, 0x12345678},                    /* scratchpad */
        {0x00200002u, PS2_FAULT_ALIGN, 0},
        {0x02000000u, PS2_FAULT_ADDRESS, 0},             /* beyond 32 MiB */
        {0x10000000u, PS2_FAULT_ADDRESS, 0},             /* hardware registers: not mapped */
        {0x70004000u, PS2_FAULT_ADDRESS, 0},             /* beyond scratchpad */
    };
    for (size_t k = 0; k < sizeof M / sizeof M[0]; ++k) {
        reset();
        G(A0) = (uint64_t)(int64_t)(int32_t)M[k].a;
        G(V0) = 0x5a5a;
        int f = run(CASE_LW_FAULT);
        EXPECT(f == M[k].fault, "addr %08x: fault %d want %d", M[k].a, f, M[k].fault);
        EXPECT(G(V0) == (M[k].fault ? 0x5a5a : M[k].v), "addr %08x: value %016llx", M[k].a, (unsigned long long)G(V0));
        if (M[k].fault) EXPECT(fault_addr == M[k].a && fault_pc == CASE_LW_FAULT, "fault address/pc reported");
    }
    end((int)(sizeof M / sizeof M[0]));
}

/* ---- control flow ------------------------------------------------------ */
static void control(void) {
    begin("beq: delay slot always executed");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = rval(), b = (n & 1) ? a : rval();
        G(A0) = a; G(A1) = b;
        run(CASE_BEQ_DELAY);
        EXPECT(G(V0) == (a == b ? 1u : 111u), "a==b:%d v0=%llu", a == b, (unsigned long long)G(V0));
    }
    end(N_INPUTS);
    begin("beql: delay slot nullified when not taken");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = rval(), b = (n & 1) ? a : rval(), old = rval();
        G(A0) = a; G(A1) = b; G(V0) = old;
        run(CASE_BEQL_DELAY);
        EXPECT(G(V0) == (a == b ? 1u : sx32(sx32(old + 10) + 100)), "a==b:%d", a == b);
    }
    end(N_INPUTS);
    begin("branch condition read before its delay slot");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = (n & 1) ? 0 : rval();
        G(A0) = a;
        run(CASE_COND_BEFORE_DELAY);
        EXPECT(G(V0) == (a != 0 ? 3u : 2u) && G(A0) == 0, "a=%llx", (unsigned long long)a);
    }
    end(N_INPUTS);
    begin("loop (blez/bgtz)");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        int64_t a = (int64_t)(rnd() % 400) - 50;
        G(A0) = (uint64_t)a;
        int64_t want = a > 0 ? a * (a + 1) / 2 : 0;
        int f = run(CASE_LOOP_SUM);
        EXPECT(f == 0 && G(V0) == (uint64_t)want, "a=%lld", (long long)a);
    }
    end(N_INPUTS);
    begin("likely loop (bgtzl, work in delay slot)");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        int64_t a = (int64_t)(rnd() % 400) - 50, v = 0;
        G(A0) = (uint64_t)a;
        for (a = a - 1; a > 0; --a) v += 3;
        int f = run(CASE_LIKELY_LOOP);
        EXPECT(f == 0 && G(V0) == (uint64_t)v && G(A0) == (uint64_t)a, "v0=%lld want %lld", (long long)G(V0), (long long)v);
    }
    end(N_INPUTS);
    begin("jal call (delay slot, stack frame)");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = sx32(rnd());
        G(A0) = a;
        int f = run(CASE_JAL_CALL);
        EXPECT(f == 0 && G(V0) == sx32((a + 1) << 1), "a=%llx", (unsigned long long)a);
        EXPECT(G(SP) == 0x01f00000 && G(RA) == 0x00abcde8, "sp/ra restored");
        EXPECT((uint32_t)rd64(0x01f00000 - 16) == 0x00abcde8u, "ra saved on the stack");
    }
    end(N_INPUTS);
    begin("jalr call through register");
    reset();
    G(A1) = CASE_JALR_CALL + 32;
    EXPECT(run(CASE_JALR_CALL) == 0 && G(V0) == 77 && G(RA) == 0x00abcde8, "jalr");
    reset();
    G(A1) = CASE_JALR_CALL + 4; /* not a function entry */
    EXPECT(run(CASE_JALR_CALL) == PS2_FAULT_CALL && fault_addr == CASE_JALR_CALL + 4, "unknown target faults");
    end(2);
    begin("bltzal conditional call");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = rval(), old = rnd();
        G(A0) = a; G(V0) = old;
        run(CASE_BLTZAL);
        EXPECT(G(V0) == ((int64_t)a < 0 ? 7u : old) && G(RA) == 0x00abcde8, "a=%llx", (unsigned long long)a);
    }
    end(N_INPUTS);
    begin("jump table (switch)");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t b = (n % 3 == 0) ? rval() : rnd() % 3;
        G(A1) = b;
        int f = run(CASE_JUMP_TABLE);
        EXPECT(f == 0 && G(V0) == (b == 0 ? 10u : 20u), "a1=%llx", (unsigned long long)b);
    }
    {   /* corrupted table entry: target outside the resolved cases faults */
        uint32_t entry = CASE_JUMP_TABLE + 64 + 4;
        uint8_t saved[4];
        memcpy(saved, ram + entry, 4);
        uint32_t bad = CASE_JUMP_TABLE + 8;
        for (int i = 0; i < 4; ++i) ram[entry + (uint32_t)i] = (uint8_t)(bad >> (8 * i));
        reset();
        G(A1) = 1;
        EXPECT(run(CASE_JUMP_TABLE) == PS2_FAULT_JUMP && fault_addr == bad, "corrupted entry faults");
        memcpy(ram + entry, saved, 4);
    }
    end(N_INPUTS + 1);
}

/* ---- MMI: references computed byte by byte ----------------------------- */
static uint8_t byte_of(const uint64_t* q, int i) { return (uint8_t)(q[i / 8] >> (8 * (i % 8))); }
static void mmi_ref(int op, const uint64_t* s, const uint64_t* t, uint64_t* d) {
    d[0] = d[1] = 0;
    for (int i = 0; i < 16; ++i) {
        unsigned x = byte_of(s, i), y = byte_of(t, i), r = 0;
        switch (op) {
        case 0: r = (x - y) & 0xff; break;                 /* psubb */
        case 1: r = x + y > 0xff ? 0xff : x + y; break;    /* paddub */
        case 3: r = x & y; break;
        case 4: r = x ^ y; break;
        case 6: r = x | y; break;
        case 7: r = ~(x | y) & 0xff; break;
        }
        d[i / 8] |= (uint64_t)r << (8 * (i % 8));
    }
    if (op == 2) { d[0] = t[0]; d[1] = s[0]; }             /* pcpyld */
    if (op == 5) { d[0] = s[1]; d[1] = t[1]; }             /* pcpyud */
    if (op == 8)                                           /* psubw: 32-bit lanes */
        for (int w = 0; w < 4; ++w) {
            uint32_t x = (uint32_t)(s[w / 2] >> (32 * (w % 2))), y = (uint32_t)(t[w / 2] >> (32 * (w % 2)));
            d[w / 2] = (w % 2 ? d[w / 2] : 0) | (uint64_t)(uint32_t)(x - y) << (32 * (w % 2));
        }
    if (op == 9)                                           /* pcpyh: 16-bit lanes */
        for (int h = 0; h < 8; ++h) {
            uint64_t src = t[h / 4] & 0xffff;
            if (h % 4 == 0) d[h / 4] = 0;
            d[h / 4] |= src << (16 * (h % 4));
        }
}
/* DEC-187: references on arrays of bytes / halfwords, from the EE Core
 * Instruction Set Manual (no runtime helper used) */
static void half_ref(int op, unsigned n, const uint64_t* s, const uint64_t* t, uint64_t* d) {
    uint8_t b[16];
    for (int i = 0; i < 8; ++i) { /* halfword lanes */
        const uint32_t us = byte_of(s, 2 * i) | (uint32_t)byte_of(s, 2 * i + 1) << 8, ut = byte_of(t, 2 * i) | (uint32_t)byte_of(t, 2 * i + 1) << 8;
        const long x = us >= 0x8000u ? (long)us - 0x10000 : (long)us, y = ut >= 0x8000u ? (long)ut - 0x10000 : (long)ut;
        long r = 0;
        switch (op) {
        case 0: r = x + y; break;
        case 1: r = x + y; if (r > 32767) r = 32767; if (r < -32768) r = -32768; break;
        case 3: r = x > y ? -1 : 0; break;
        case 4: r = x > y ? x : y; break;
        case 5: r = x < y ? x : y; break;
        case 9: r = (long)((ut * (1u << n)) & 0xffffu); break;
        case 10: r = (long)(ut / (1u << n)); break;
        case 11: { const long div = 1L << n; r = y >= 0 ? y / div : -((-y + div - 1) / div); break; } /* floor */
        }
        b[2 * i] = (uint8_t)((unsigned long)r & 0xff);
        b[2 * i + 1] = (uint8_t)((unsigned long)r >> 8 & 0xff);
    }
    if (op == 2)
        for (int w = 0; w < 4; ++w) {
            uint64_t x = 0;
            for (int i = 0; i < 4; ++i) x += ((uint64_t)byte_of(s, 4 * w + i) + byte_of(t, 4 * w + i)) << (8 * i);
            if (x > 0xffffffffu) x = 0xffffffffu;
            for (int i = 0; i < 4; ++i) b[4 * w + i] = (uint8_t)(x >> (8 * i));
        }
    if (op == 6 || op == 7)
        for (int i = 0; i < 8; ++i) { b[2 * i] = byte_of(t, i + (op == 7 ? 8 : 0)); b[2 * i + 1] = byte_of(s, i + (op == 7 ? 8 : 0)); }
    if (op == 8)
        for (int i = 0; i < 8; ++i) { b[i] = byte_of(t, 2 * i); b[8 + i] = byte_of(s, 2 * i); }
    d[0] = d[1] = 0;
    for (int i = 0; i < 16; ++i) d[i / 8] |= (uint64_t)b[i] << (8 * (i % 8));
}
static void mmi_half(void) {
    static const struct { const char* n; uint32_t a; int op; unsigned k; int rd; } M[] = {
        {"paddh", CASE_PADDH, 0, 0, V0}, {"paddsh", CASE_PADDSH, 1, 0, V0}, {"padduw", CASE_PADDUW, 2, 0, V0}, {"pcgth", CASE_PCGTH, 3, 0, V0},
        {"pmaxh", CASE_PMAXH, 4, 0, V0}, {"pminh", CASE_PMINH, 5, 0, V0}, {"pextlb", CASE_PEXTLB, 6, 0, V0}, {"pextub", CASE_PEXTUB, 7, 0, V0},
        {"ppacb", CASE_PPACB, 8, 0, V0}, {"psllh 0", CASE_PSLLH_0, 9, 0, V0}, {"psllh 1", CASE_PSLLH_1, 9, 1, V0}, {"psllh 7", CASE_PSLLH_7, 9, 7, V0},
        {"psllh 15", CASE_PSLLH_15, 9, 15, V0}, {"psrlh 0", CASE_PSRLH_0, 10, 0, V0}, {"psrlh 1", CASE_PSRLH_1, 10, 1, V0},
        {"psrlh 7", CASE_PSRLH_7, 10, 7, V0}, {"psrlh 15", CASE_PSRLH_15, 10, 15, V0}, {"psrah 0", CASE_PSRAH_0, 11, 0, V0},
        {"psrah 1", CASE_PSRAH_1, 11, 1, V0}, {"psrah 7", CASE_PSRAH_7, 11, 7, V0}, {"psrah 15", CASE_PSRAH_15, 11, 15, V0},
        {"ppacb with rd == rt", CASE_PPACB_ALIAS, 8, 0, A1}, {"pextlb with rd == rs", CASE_PEXTLB_ALIAS, 6, 0, A0}};
    for (size_t k = 0; k < sizeof M / sizeof M[0]; ++k) {
        begin(M[k].n);
        for (int n = 0; n < N_INPUTS; ++n) {
            reset();
            uint64_t s[2] = {rval(), rval()}, t[2] = {rval(), rval()}, want[2];
            if (n % 7 == 0) { t[0] = s[0]; t[1] = ~s[1]; } /* equal lanes; sums of -1 */
            memcpy(C.gpr[A0], s, 16);
            memcpy(C.gpr[A1], t, 16);
            half_ref(M[k].op, M[k].k, s, t, want);
            const int f = run(M[k].a);
            EXPECT(f == 0 && C.gpr[M[k].rd][0] == want[0] && C.gpr[M[k].rd][1] == want[1], "s=%016llx:%016llx t=%016llx:%016llx",
                   (unsigned long long)s[1], (unsigned long long)s[0], (unsigned long long)t[1], (unsigned long long)t[0]);
        }
        end(N_INPUTS);
    }
}
static void mmi(void) {
    struct { const char* n; uint32_t a; } M[] = {
        {"psubb", CASE_PSUBB}, {"paddub", CASE_PADDUB}, {"pcpyld", CASE_PCPYLD}, {"pand", CASE_PAND},
        {"pxor", CASE_PXOR}, {"pcpyud", CASE_PCPYUD}, {"por", CASE_POR}, {"pnor", CASE_PNOR},
        {"psubw", CASE_PSUBW}, {"pcpyh (rs unused)", CASE_PCPYH}};
    for (int k = 0; k < 10; ++k) {
        begin(M[k].n);
        for (int n = 0; n < N_INPUTS; ++n) {
            reset();
            uint64_t s[2] = {rval(), rval()}, t[2] = {rval(), rval()}, want[2];
            C.gpr[A0][0] = s[0]; C.gpr[A0][1] = s[1];
            C.gpr[A1][0] = t[0]; C.gpr[A1][1] = t[1];
            C.gpr[V0][0] = rnd(); C.gpr[V0][1] = rnd();
            mmi_ref(k, s, t, want);
            int f = run(M[k].a);
            EXPECT(f == 0 && C.gpr[V0][0] == want[0] && C.gpr[V0][1] == want[1], "s=%016llx:%016llx t=%016llx:%016llx",
                   (unsigned long long)s[1], (unsigned long long)s[0], (unsigned long long)t[1], (unsigned long long)t[0]);
            EXPECT(C.gpr[A0][0] == s[0] && C.gpr[A0][1] == s[1] && C.gpr[A1][0] == t[0] && C.gpr[A1][1] == t[1], "sources kept");
        }
        end(N_INPUTS);
    }
    mmi_half();
    begin("pcpyud with rd == rs (aliasing)");
    for (int n = 0; n < 200; ++n) {
        reset();
        uint64_t s[2] = {rnd(), rnd()}, t[2] = {rnd(), rnd()};
        C.gpr[A0][0] = s[0]; C.gpr[A0][1] = s[1];
        C.gpr[A1][0] = t[0]; C.gpr[A1][1] = t[1];
        run(CASE_PCPYUD_ALIAS);
        EXPECT(C.gpr[A0][0] == s[1] && C.gpr[A0][1] == t[1], "alias");
    }
    end(200);
}

/* ---- COP1 (EE FPU) -------------------------------------------------------
 * Reference 1 (normal range): the host FPU in round-toward-zero mode, which
 * implements IEEE RTZ; for operands and results in the normal range this is
 * what the EE model specifies. Reference 2 (EE-specific cases): a table
 * derived by hand from the EE FPU rules (no infinity, saturation, flush). */
static float bf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
/* In the range where IEEE RTZ and the EE model agree: normal (not FLT_MAX, which
 * is also what IEEE RTZ returns on overflow, where the EE continues to exponent 255) or zero. */
static int normal_or_zero(uint32_t u) {
    uint32_t e = (u >> 23) & 0xff;
    return ((e != 0 && e != 255) && (u & 0x7fffffffu) != 0x7f7fffffu) || (u & 0x7fffffffu) == 0;
}
/* random single with exponent in [lo, hi] */
static uint32_t rf(int lo, int hi) {
    uint32_t e = (uint32_t)(lo + (int)rn32((uint32_t)(hi - lo + 1)));
    return (uint32_t)(rnd() & 1) << 31 | e << 23 | (uint32_t)(rnd() & 0x7fffff);
}
static uint32_t frun(uint32_t addr, uint32_t a, uint32_t b, uint32_t c2, uint32_t d, uint32_t* fcr) {
    reset();
    C.fcr31 = 0;
    G(A0) = sx32(a); G(A1) = sx32(b); C.gpr[6][0] = sx32(c2); C.gpr[7][0] = sx32(d);
    run(addr);
    *fcr = (uint32_t)G(V1);
    return (uint32_t)G(V0);
}
typedef float (*HostOp)(float, float, float, float);
static float h_add(float a, float b, float c, float d) { (void)c; (void)d; volatile float r = a + b; return r; }
static float h_sub(float a, float b, float c, float d) { (void)c; (void)d; volatile float r = a - b; return r; }
static float h_mul(float a, float b, float c, float d) { (void)c; (void)d; volatile float r = a * b; return r; }
static float h_div(float a, float b, float c, float d) { (void)c; (void)d; volatile float r = a / b; return r; }
static float h_sqrt(float a, float b, float c, float d) { (void)a; (void)c; (void)d; volatile float r = sqrtf(fabsf(b)); return r; }
static float h_rsqrt(float a, float b, float c, float d) { (void)c; (void)d; volatile float q = sqrtf(fabsf(b)); volatile float r = a / q; return r; }
/* two roundings: product, then sum */
static float h_madd(float a, float b, float c, float d) { volatile float p = a * b, q = c * d, r = p + q; return r; }
static float h_msub(float a, float b, float c, float d) { volatile float p = a * b, q = c * d, r = p - q; return r; }
static float h_madda(float a, float b, float c, float d) { return h_madd(a, b, c, d); }
static float h_msuba(float a, float b, float c, float d) { return h_msub(a, b, c, d); }
static float h_adda(float a, float b, float c, float d) { (void)a; (void)b; volatile float r = c + d; return r; }
static float h_suba(float a, float b, float c, float d) { (void)a; (void)b; volatile float r = c - d; return r; }

static void fpu_random(const char* name, uint32_t addr, HostOp ref, int lo, int hi, int acc_inputs) {
    begin(name);
    int tested = 0, attempts = 0;
    while (tested < N_INPUTS && attempts < 20 * N_INPUTS) {
        ++attempts;
        uint32_t a = rf(lo, hi), b = rf(lo, hi), c2 = rf(lo, hi), d = rf(lo, hi);
        switch (rnd() % 8) { /* cancellation and near-equal operands */
        case 0: b = a ^ 0x80000000u; break;
        case 1: b = (a & 0xff800000u) | (uint32_t)(rnd() & 0x7fffff); break;
        case 2: b = a + (uint32_t)(rnd() % 5); break;
        case 3: d = c2 ^ 0x80000000u; break;
        default: break;
        }
        float r = ref(bf(a), bf(b), bf(c2), bf(d));
        uint32_t want = fb(r);
        int ok_range = normal_or_zero(want);
        if (acc_inputs) { /* intermediate products must stay normal too */
            ok_range = ok_range && normal_or_zero(fb(h_mul(bf(a), bf(b), 0, 0))) && normal_or_zero(fb(h_mul(bf(c2), bf(d), 0, 0)));
        }
        if (!ok_range) continue; /* outside the range where IEEE RTZ and EE agree by definition */
        ++tested;
        uint32_t fcr, got = frun(addr, a, b, c2, d, &fcr);
        EXPECT(got == want, "a=%08x b=%08x c=%08x d=%08x got %08x want %08x", a, b, c2, d, got, want);
        EXPECT((fcr & (PS2_FCR31_O | PS2_FCR31_U)) == 0, "unexpected O/U flags %08x", fcr);
    }
    EXPECT(tested == N_INPUTS, "only %d inputs in range", tested);
    end(tested);
}

static void fpu(void) {
    fesetround(FE_TOWARDZERO);
    fpu_random("add.s (RTZ)", CASE_ADD_S, h_add, 1, 254, 0);
    fpu_random("sub.s (RTZ)", CASE_SUB_S, h_sub, 1, 254, 0);
    fpu_random("mul.s (RTZ)", CASE_MUL_S, h_mul, 64, 190, 0);
    fpu_random("div.s (RTZ)", CASE_DIV_S, h_div, 64, 190, 0);
    fpu_random("sqrt.s (RTZ, |x|)", CASE_SQRT_S, h_sqrt, 1, 254, 0);
    fpu_random("rsqrt.s (two roundings)", CASE_RSQRT_S, h_rsqrt, 64, 190, 0);
    fpu_random("madd.s", CASE_MADD_S, h_madd, 64, 190, 1);
    fpu_random("msub.s", CASE_MSUB_S, h_msub, 64, 190, 1);
    fpu_random("madda.s", CASE_MADDA_S, h_madda, 64, 190, 1);
    fpu_random("msuba.s", CASE_MSUBA_S, h_msuba, 64, 190, 1);
    fpu_random("adda.s", CASE_ADDA_S, h_adda, 64, 190, 1);
    fpu_random("suba.s", CASE_SUBA_S, h_suba, 64, 190, 1);

    begin("cvt.s.w / cvt.w.s / abs / neg / mov / min / max");
    for (int n = 0; n < N_INPUTS; ++n) {
        uint32_t fcr, i = (uint32_t)rval();
        if (n & 1) i = (uint32_t)(rnd() % 100000) - 50000u;
        volatile float hf = (float)(int32_t)i;
        EXPECT(frun(CASE_CVT_S_W, i, 0, 0, 0, &fcr) == fb(hf), "cvt.s.w %d", (int32_t)i);
        uint32_t f = rf(100, 157);
        int32_t hi = (int32_t)bf(f); /* C conversion truncates; |f| < 2^31 */
        EXPECT(frun(CASE_CVT_W_S, f, 0, 0, 0, &fcr) == (uint32_t)hi, "cvt.w.s %08x", f);
        EXPECT(frun(CASE_ABS_S, f, 0, 0, 0, &fcr) == (f & 0x7fffffffu), "abs");
        EXPECT(frun(CASE_NEG_S, f, 0, 0, 0, &fcr) == (f ^ 0x80000000u), "neg");
        EXPECT(frun(CASE_MOV_S, f, 0, 0, 0, &fcr) == f, "mov");
        uint32_t g = rf(100, 157);
        EXPECT(frun(CASE_MAX_S, f, g, 0, 0, &fcr) == (bf(f) >= bf(g) ? f : g), "max %08x %08x", f, g);
        EXPECT(frun(CASE_MIN_S, f, g, 0, 0, &fcr) == (bf(f) <= bf(g) ? f : g), "min %08x %08x", f, g);
    }
    end(N_INPUTS);

    begin("c.f / c.eq / c.lt / c.le + bc1t, bc1fl (delay slot)");
    for (int n = 0; n < N_INPUTS; ++n) {
        uint32_t fcr, f = rf(1, 254), g = (n % 3 == 0) ? f : rf(1, 254);
        if (n % 17 == 0) { f = 0; g = 0x80000000u; } /* +0 == -0 */
        EXPECT(frun(CASE_C_F_S, f, g, 0, 0, &fcr) == 0, "c.f");
        EXPECT(frun(CASE_C_EQ_S, f, g, 0, 0, &fcr) == (bf(f) == bf(g)), "c.eq %08x %08x", f, g);
        EXPECT(frun(CASE_C_LT_S, f, g, 0, 0, &fcr) == (bf(f) < bf(g)), "c.lt %08x %08x", f, g);
        EXPECT(frun(CASE_C_LE_S, f, g, 0, 0, &fcr) == (bf(f) <= bf(g)), "c.le %08x %08x", f, g);
        EXPECT(frun(CASE_BC1FL, f, g, 0, 0, &fcr) == (bf(f) < bf(g) ? 20u : 10u), "bc1fl %08x %08x", f, g);
    }
    end(N_INPUTS);

    /* EE-specific behaviour, expected values derived by hand from the rules. */
    begin("EE FPU special cases (no Inf/NaN, saturation, flush to zero, flags)");
    struct { const char* what; uint32_t addr, a, b, want, flags; } T[] = {
        {"exp 255 is a number: 2^128 * 0.5", CASE_MUL_S, 0x7f800000u, 0x3f000000u, 0x7f000000u, 0},
        {"exp 255 + exp 255 overflows to max", CASE_ADD_S, 0x7f800000u, 0x7f800000u, 0x7fffffffu, PS2_FCR31_O | PS2_FCR31_SO},
        {"IEEE max * 2 is representable (exp 255)", CASE_MUL_S, 0x7f7fffffu, 0x40000000u, 0x7fffffffu, 0},
        {"EE max * 2 saturates", CASE_MUL_S, 0x7fffffffu, 0x40000000u, 0x7fffffffu, PS2_FCR31_O | PS2_FCR31_SO},
        {"-EE max * 2 saturates negative", CASE_MUL_S, 0xffffffffu, 0x40000000u, 0xffffffffu, PS2_FCR31_O | PS2_FCR31_SO},
        {"denormal operand is zero", CASE_ADD_S, 0x00000001u, 0x3f800000u, 0x3f800000u, 0},
        {"denormal * 1 = 0", CASE_MUL_S, 0x007fffffu, 0x3f800000u, 0x00000000u, 0},
        {"underflow flushes to +0", CASE_MUL_S, 0x00800000u, 0x3f000000u, 0x00000000u, PS2_FCR31_U | PS2_FCR31_SU},
        {"underflow keeps the sign", CASE_MUL_S, 0x80800000u, 0x3f000000u, 0x80000000u, PS2_FCR31_U | PS2_FCR31_SU},
        {"x/0 = +max, D", CASE_DIV_S, 0x3f800000u, 0x00000000u, 0x7fffffffu, PS2_FCR31_D | PS2_FCR31_SD},
        {"-x/0 = -max, D", CASE_DIV_S, 0xbf800000u, 0x00000000u, 0xffffffffu, PS2_FCR31_D | PS2_FCR31_SD},
        {"0/0 = +max, I", CASE_DIV_S, 0x00000000u, 0x00000000u, 0x7fffffffu, PS2_FCR31_I | PS2_FCR31_SI},
        {"sqrt(-4) = 2, I", CASE_SQRT_S, 0, 0xc0800000u, 0x40000000u, PS2_FCR31_I | PS2_FCR31_SI},
        {"1 - 1 = +0", CASE_SUB_S, 0x3f800000u, 0x3f800000u, 0x00000000u, 0},
        {"truncation: 1 + 2^-24 = 1", CASE_ADD_S, 0x3f800000u, 0x33800000u, 0x3f800000u, 0},
        {"truncation: 1 - 2^-30 = 1 - 2^-24", CASE_SUB_S, 0x3f800000u, 0x30800000u, 0x3f7fffffu, 0},
        {"cvt.w.s 1e10 saturates", CASE_CVT_W_S, 0x501502f9u, 0, 0x7fffffffu, 0},
        {"cvt.w.s -1e10 saturates", CASE_CVT_W_S, 0xd01502f9u, 0, 0x80000000u, 0},
        {"cvt.w.s -2.75 = -2", CASE_CVT_W_S, 0xc0300000u, 0, 0xfffffffeu, 0},
        {"cvt.w.s exp 255 saturates", CASE_CVT_W_S, 0x7f800000u, 0, 0x7fffffffu, 0},
        {"cvt.s.w 16777217 truncates", CASE_CVT_S_W, 16777217u, 0, 0x4b800000u, 0},
        {"c.eq +0 -0", CASE_C_EQ_S, 0x00000000u, 0x80000000u, 1, 0},
        {"c.eq denormal 0", CASE_C_EQ_S, 0x00000005u, 0x00000000u, 1, 0},
        {"c.lt exp 255 values are ordered", CASE_C_LT_S, 0x7f000000u, 0x7f800000u, 1, 0},
    };
    for (size_t k = 0; k < sizeof T / sizeof T[0]; ++k) {
        uint32_t fcr, got = frun(T[k].addr, T[k].a, T[k].b, 0, 0, &fcr);
        EXPECT(got == T[k].want, "%s: got %08x want %08x", T[k].what, got, T[k].want);
        if (T[k].addr != CASE_C_EQ_S && T[k].addr != CASE_C_LT_S)
            EXPECT((fcr & ~PS2_FCR31_C) == T[k].flags, "%s: flags %08x want %08x", T[k].what, fcr, T[k].flags);
    }
    end((int)(sizeof T / sizeof T[0]));

    begin("lwc1/swc1, ctc1/cfc1");
    for (int n = 0; n < 200; ++n) {
        reset();
        uint32_t p = 0x00200000u + (uint32_t)(rnd() % 0x1000) * 16, v = (uint32_t)rnd();
        for (int i = 0; i < 4; ++i) ram[p + (uint32_t)i] = (uint8_t)(v >> (8 * i));
        G(A0) = p;
        EXPECT(run(CASE_LWC1_SWC1) == 0 && (uint32_t)G(V0) == v && G(V0) == sx32(v) && (uint32_t)rd64(p + 8) == v, "lwc1/swc1");
        reset();
        G(A0) = sx32(v);
        run(CASE_CTC1_CFC1);
        EXPECT((uint32_t)G(V0) == (v & 0x0083c078u) && (uint32_t)G(V1) == 0x2e00u, "fcr31 writable mask / fcr0");
    }
    end(200);
    fesetround(FE_TONEAREST);
}

static uint32_t sys_pc, sys_code;
static uint64_t sys_v1;
static void on_syscall(Ps2Ctx* c, uint32_t pc, uint32_t code) { sys_pc = pc; sys_code = code; sys_v1 = c->gpr[V1][0]; }

static void faults(void) {
    begin("teq trap");
    for (int n = 0; n < N_INPUTS; ++n) {
        reset();
        uint64_t a = rval(), b = (n & 1) ? a : rval();
        G(A0) = a; G(A1) = b;
        int f = run(CASE_TEQ);
        EXPECT(f == (a == b ? PS2_FAULT_TRAP : 0) && G(V0) == (a == b ? 0u : 1u), "a==b:%d", a == b);
    }
    end(N_INPUTS);
    begin("syscall handler / break / unsupported / budget / unknown call");
    reset();
    C.syscall = on_syscall;
    EXPECT(run(CASE_SYSCALL) == 0 && G(V0) == 5 && sys_code == 0x123 && sys_pc == CASE_SYSCALL + 4 && sys_v1 == 0x3c, "syscall");
    reset();
    EXPECT(run(CASE_SYSCALL) == PS2_FAULT_SYSCALL, "syscall without handler faults");
    reset();
    EXPECT(run(CASE_BREAK_) == PS2_FAULT_BREAK && fault_addr == 7, "break");
    reset();
    EXPECT(run(CASE_MMI_UNSUPPORTED) == PS2_FAULT_UNSUPPORTED && fault_pc == CASE_MMI_UNSUPPORTED, "unsupported");
    reset();
    C.budget = 1000;
    EXPECT(run(CASE_INFINITE_LOOP) == PS2_FAULT_BUDGET, "budget");
    reset();
    EXPECT(run(0x12345678u) == PS2_FAULT_CALL, "unknown call");
    reset();
    C.budget = INT64_C(1) << 40;
    EXPECT(run(CASE_SELF_RECURSION) == PS2_FAULT_DEPTH && fault_addr == PS2_DEFAULT_MAX_DEPTH + 1, "runaway recursion faults (host stack protected)");
    reset();
    C.max_depth = 10;
    EXPECT(run(CASE_SELF_RECURSION) == PS2_FAULT_DEPTH && fault_addr == 11, "configurable depth limit");
    C.max_depth = 0;
    end(8);
}

/* ---- pipeline 1, multiply-add, SA/qfsrv, COP0 subset ------------------- */
/* References written from the EE Core Instruction Set Manual, without the
 * runtime helpers: 64-bit signed arithmetic, byte arrays for qfsrv. */
static void div_ref(uint64_t a, uint64_t b, int u, uint64_t* lo, uint64_t* hi) {
    if (u) {
        uint32_t x = (uint32_t)a, y = (uint32_t)b;
        *lo = y ? sx32(x / y) : UINT64_MAX;
        *hi = y ? sx32(x % y) : sx32(x);
        return;
    }
    int32_t x = (int32_t)(uint32_t)a, y = (int32_t)(uint32_t)b;
    if (y == 0) { *lo = x < 0 ? 1 : UINT64_MAX; *hi = sx32(a); }
    else if (x == INT32_MIN && y == -1) { *lo = sx32(a); *hi = 0; }
    else { *lo = sx32((uint64_t)(x / y)); *hi = sx32((uint64_t)(x % y)); }
}
static void qfsrv_ref(const uint64_t* s, const uint64_t* t, unsigned n, uint64_t* d) {
    uint8_t b[32];
    for (int i = 0; i < 16; ++i) { b[i] = (uint8_t)(t[i / 8] >> (8 * (i % 8))); b[16 + i] = (uint8_t)(s[i / 8] >> (8 * (i % 8))); }
    d[0] = d[1] = 0;
    for (unsigned i = 0; i < 16; ++i) d[i / 8] |= (uint64_t)b[i + n] << (8 * (i % 8));
}
static void ee_units(void) {
    struct { const char* n; uint32_t a; int pipe, kind; } M[] = { /* kind: 0 mult 1 multu 2 madd 3 maddu */
        {"mult1 (pipeline 1) + mfhi1", CASE_MULT1, 1, 0}, {"multu1 + mfhi1", CASE_MULTU1, 1, 1},
        {"madd (HI:LO accumulate)", CASE_MADD, 0, 2}, {"maddu", CASE_MADDU, 0, 3},
        {"madd1 + mfhi1", CASE_MADD1, 1, 2}, {"maddu1 + mfhi1", CASE_MADDU1, 1, 3}};
    for (int k = 0; k < 6; ++k) {
        begin(M[k].n);
        for (int n = 0; n < N_INPUTS; ++n) {
            reset();
            uint64_t a = rval(), b = rval(), l0 = rnd(), h0 = rnd(), l1 = rnd(), h1 = rnd();
            G(A0) = a; G(A1) = b;
            C.lo[0] = l0; C.hi[0] = h0; C.lo[1] = l1; C.hi[1] = h1;
            int u = M[k].kind & 1, acc = M[k].kind >= 2, p = M[k].pipe;
            uint64_t prod = u ? (uint64_t)(uint32_t)a * (uint32_t)b
                              : (uint64_t)((int64_t)(int32_t)(uint32_t)a * (int64_t)(int32_t)(uint32_t)b);
            uint64_t base = acc ? ((uint64_t)(uint32_t)(p ? h1 : h0) << 32 | (uint32_t)(p ? l1 : l0)) : 0;
            uint64_t r = base + prod, wl = sx32(r), wh = sx32(r >> 32);
            int f = run(M[k].a);
            EXPECT(f == 0 && G(V0) == wl && G(V1) == wh && C.lo[p] == wl && C.hi[p] == wh, "%s %llx,%llx", M[k].n,
                   (unsigned long long)a, (unsigned long long)b);
            EXPECT(p ? (C.lo[0] == l0 && C.hi[0] == h0) : (C.lo[1] == l1 && C.hi[1] == h1), "other pipeline untouched");
        }
        end(N_INPUTS);
    }
    struct { const char* n; uint32_t a; int u; } D[] = {{"div1 + mflo1/mfhi1", CASE_DIV1, 0}, {"divu1 + mflo1/mfhi1", CASE_DIVU1, 1}};
    for (int k = 0; k < 2; ++k) {
        begin(D[k].n);
        for (int n = 0; n < N_INPUTS; ++n) {
            reset();
            uint64_t a = rval(), b = (n % 5 == 0) ? 0 : rval(), lo, hi;
            if (n % 11 == 0) { a = UINT64_C(0xffffffff80000000); b = UINT64_MAX; }
            G(A0) = a; G(A1) = b;
            C.lo[0] = 0x1111; C.hi[0] = 0x2222;
            div_ref(a, b, D[k].u, &lo, &hi);
            int f = run(D[k].a);
            EXPECT(f == 0 && G(V0) == lo && G(V1) == hi && C.lo[0] == 0x1111 && C.hi[0] == 0x2222, "%s %llx/%llx", D[k].n,
                   (unsigned long long)a, (unsigned long long)b);
        }
        end(N_INPUTS);
    }
    begin("mtlo1/mthi1/mflo1/mfhi1");
    for (int n = 0; n < 200; ++n) {
        reset();
        uint64_t a = rnd(), b = rnd();
        G(A0) = a; G(A1) = b;
        int f = run(CASE_MTLOHI1);
        EXPECT(f == 0 && G(V0) == a && G(V1) == b && C.lo[1] == a && C.hi[1] == b && C.lo[0] == 0 && C.hi[0] == 0, "LO1/HI1 moves");
    }
    end(200);
    struct { const char* n; uint32_t a; int mode; } S[] = { /* mode: 0 mtsab^5, 1 mtsah^3, 2 round trip, 3 alias */
        {"mtsab + qfsrv (+ mfsa)", CASE_MTSAB_QFSRV, 0}, {"mtsah + qfsrv (+ mfsa)", CASE_MTSAH_QFSRV, 1},
        {"mfsa/mtsa round trip + qfsrv", CASE_SA_ROUNDTRIP, 2}, {"qfsrv with rd == rs", CASE_QFSRV_ALIAS, 3}};
    for (int k = 0; k < 4; ++k) {
        begin(S[k].n);
        for (int n = 0; n < N_INPUTS; ++n) {
            reset();
            uint64_t s[2] = {rval(), rval()}, t[2] = {rval(), rval()}, want[2], sel = rnd();
            C.gpr[A0][0] = s[0]; C.gpr[A0][1] = s[1];
            C.gpr[A1][0] = t[0]; C.gpr[A1][1] = t[1];
            G(6) = sel;
            unsigned bytes = S[k].mode == 0 ? (unsigned)((sel ^ 5) & 15) : S[k].mode == 1 ? (unsigned)(((sel ^ 3) & 7) * 2)
                                                                       : (unsigned)(sel & 15);
            qfsrv_ref(s, t, bytes, want);
            int f = run(S[k].a);
            int dst = S[k].mode == 3 ? A0 : V0;
            EXPECT(f == 0 && C.gpr[dst][0] == want[0] && C.gpr[dst][1] == want[1], "%s shift %u bytes", S[k].n, bytes);
            if (S[k].mode < 2) EXPECT(G(V1) == bytes, "mfsa reads the byte count (representation, to confirm)");
        }
        end(N_INPUTS);
    }
    begin("COP0 subset: di/ei, Status.EIE, TagLo, Wired; others rejected");
    reset();
    G(6) = 0x1234;
    EXPECT(run(CASE_COP0_INTR) == 0 && G(V0) == 1 && G(V1) == 0x10001 && G(6) == 0 && C.intr_disabled == 0, "di/ei/Status/TagLo/Wired");
    reset();
    EXPECT(run(CASE_COP0_DI) == 0 && C.intr_disabled == 1, "di leaves delivery disabled");
    reset();
    EXPECT(run(CASE_COP0_COUNT_UNSUPPORTED) == PS2_FAULT_UNSUPPORTED, "mfc0 Count: no native meaning yet");
    reset();
    EXPECT(run(CASE_COP0_STATUS_WRITE_UNSUPPORTED) == PS2_FAULT_UNSUPPORTED, "mtc0 Status: not supported");
    end(4);
    begin("COP0: Status, ErrorEPC = ra, eret as a return (DEC-187)");
    for (int k = 0; k < 2; ++k) {
        reset();
        G(A0) = 4u | (k ? 0x10000u : 0u); /* ERL, EIE */
        G(A1) = UINT64_C(0x1122334455667788); G(6) = 0x00200000u;
        C.intr_disabled = !k;
        EXPECT(run(CASE_COP0_ERET_RETURN) == 0 && C.intr_disabled == !k && rd64(0x00200000u) == UINT64_C(0x1122334455667788), "eret returns, EIE=%d", k);
    }
    reset();
    G(6) = 0x00200000u; G(A0) = 0x10000u;
    EXPECT(run(CASE_COP0_ERET_RETURN) == PS2_FAULT_UNSUPPORTED, "without ERL: EPC, refused");
    reset();
    EXPECT(run(CASE_COP0_ERET_OTHER_UNSUPPORTED) == PS2_FAULT_UNSUPPORTED, "ErrorEPC from another register");
    reset();
    EXPECT(run(CASE_COP0_ERET_ALONE_UNSUPPORTED) == PS2_FAULT_UNSUPPORTED, "eret alone");
    end(5);
}

/* ---- VU0 macro mode ------------------------------------------------------
 * Reference: host FPU in round-toward-zero, lane by lane, in the normal range
 * (as for COP1), plus hand-written cases: dest masks, broadcast, Q, vf0,
 * aliasing, transfers. Written from the VU User's Manual, without the runtime. */
enum { VADD, VSUB, VMUL, VMADD, VMSUB, VMAX, VMIN };
static float vref(int op, float a, float b, float x) {
    volatile float p = a * b, r = 0;
    switch (op) {
    case VADD: r = a + b; break;
    case VSUB: r = a - b; break;
    case VMUL: r = p; break;
    case VMADD: r = x + p; break;
    case VMSUB: r = x - p; break;
    case VMAX: r = a >= b ? a : b; break;
    case VMIN: r = a <= b ? a : b; break;
    }
    return r;
}
static void vrand(uint32_t* v) { for (int i = 0; i < 4; ++i) v[i] = rf(64, 190); }
static void vu_lanes(void) {
    /* sel: 0..3 broadcast, 4 vector, 5 Q; acc: result goes to ACC */
    struct { const char* n; uint32_t a; int op; unsigned dest, sel; int acc; } T[] = {
        {"vadd.xyzw", CASE_VADD_XYZW, VADD, 0xf, 4, 0}, {"vsub.xz", CASE_VSUB_XZ, VSUB, 0xa, 4, 0},
        {"vmul.xyzw", CASE_VMUL_XYZW, VMUL, 0xf, 4, 0}, {"vmadd.yzw", CASE_VMADD_YZW, VMADD, 0x7, 4, 0},
        {"vmsub.xyzw", CASE_VMSUB_XYZW, VMSUB, 0xf, 4, 0}, {"vmaddw.xyzw (bc)", CASE_VMADDW_XYZW, VMADD, 0xf, 3, 0},
        {"vmsubx.yw (bc)", CASE_VMSUBX_YW, VMSUB, 0x5, 0, 0}, {"vaddy.x (bc)", CASE_VADDY_X, VADD, 0x8, 1, 0},
        {"vsubz.w (bc)", CASE_VSUBZ_W, VSUB, 0x1, 2, 0}, {"vmulx.xyz (bc)", CASE_VMULX_XYZ, VMUL, 0xe, 0, 0},
        {"vmaxy.xyzw (bc)", CASE_VMAXY_XYZW, VMAX, 0xf, 1, 0}, {"vmini.xyzw", CASE_VMINI_XYZW, VMIN, 0xf, 4, 0},
        {"vminiw.xyzw (bc)", CASE_VMINIW_XYZW, VMIN, 0xf, 3, 0}, {"vmax.xyzw", CASE_VMAX_XYZW, VMAX, 0xf, 4, 0},
        {"vmulq.xyz", CASE_VMULQ_XYZ, VMUL, 0xe, 5, 0}, {"vaddq.xyzw", CASE_VADDQ_XYZW, VADD, 0xf, 5, 0},
        {"vmaddq.xyzw", CASE_VMADDQ_XYZW, VMADD, 0xf, 5, 0}, {"vsubq.xyzw", CASE_VSUBQ_XYZW, VSUB, 0xf, 5, 0},
        {"vmsubq.xyzw", CASE_VMSUBQ_XYZW, VMSUB, 0xf, 5, 0},
        {"vadda.xyzw", CASE_VADDA_XYZW, VADD, 0xf, 4, 1}, {"vsuba.xyzw", CASE_VSUBA_XYZW, VSUB, 0xf, 4, 1},
        {"vmula.xz", CASE_VMULA_XZ, VMUL, 0xa, 4, 1}, {"vmadda.xyzw", CASE_VMADDA_XYZW, VMADD, 0xf, 4, 1},
        {"vmsuba.xyzw", CASE_VMSUBA_XYZW, VMSUB, 0xf, 4, 1}, {"vaddax.xyzw (bc)", CASE_VADDAX_XYZW, VADD, 0xf, 0, 1},
        {"vmulaw.xyzw (bc)", CASE_VMULAW_XYZW, VMUL, 0xf, 3, 1}, {"vmadday.xyw (bc)", CASE_VMADDAY_XYW, VMADD, 0xd, 1, 1},
        {"vmsubaz.xyzw (bc)", CASE_VMSUBAZ_XYZW, VMSUB, 0xf, 2, 1}, {"vsubay.xyzw (bc)", CASE_VSUBAY_XYZW, VSUB, 0xf, 1, 1},
        {"vmulaq.xyzw", CASE_VMULAQ_XYZW, VMUL, 0xf, 5, 1}, {"vmaddaq.xyzw", CASE_VMADDAQ_XYZW, VMADD, 0xf, 5, 1},
    };
    for (size_t k = 0; k < sizeof T / sizeof T[0]; ++k) {
        begin(T[k].n);
        int tested = 0, attempts = 0;
        while (tested < N_INPUTS && attempts < 20 * N_INPUTS) {
            ++attempts;
            uint32_t fs[4], ft[4], acc[4], old[4], q = rf(64, 190), want[4];
            vrand(fs); vrand(ft); vrand(acc); vrand(old);
            if (rnd() % 4 == 0) ft[rn32(4)] = fs[rn32(4)] ^ 0x80000000u; /* cancellation */
            int in_range = 1;
            for (int i = 0; i < 4; ++i) {
                uint32_t b = T[k].sel == 5 ? q : T[k].sel == 4 ? ft[i] : ft[T[k].sel];
                want[i] = fb(vref(T[k].op, bf(fs[i]), bf(b), bf(acc[i])));
                if (!(T[k].dest & (8u >> i))) continue;
                in_range = in_range && normal_or_zero(want[i]) && normal_or_zero(fb(vref(VMUL, bf(fs[i]), bf(b), 0)));
            }
            if (!in_range) continue;
            ++tested;
            reset();
            memcpy(C.vf[1], fs, 16); memcpy(C.vf[2], ft, 16); memcpy(C.vf[3], old, 16); memcpy(C.vacc, acc, 16);
            C.vq = q;
            int f = run(T[k].a);
            const uint32_t* out = T[k].acc ? C.vacc : C.vf[3];
            const uint32_t* keep = T[k].acc ? acc : old;
            int ok = f == 0;
            for (int i = 0; i < 4; ++i) ok = ok && out[i] == ((T[k].dest & (8u >> i)) ? want[i] : keep[i]);
            EXPECT(ok, "%s fs=%08x.. got %08x %08x %08x %08x want %08x %08x %08x %08x", T[k].n, fs[0], out[0], out[1], out[2], out[3],
                   want[0], want[1], want[2], want[3]);
            EXPECT(memcmp(C.vf[1], fs, 16) == 0 && memcmp(C.vf[2], ft, 16) == 0 && C.vq == q, "sources kept");
            if (T[k].acc) EXPECT(memcmp(C.vf[3], old, 16) == 0, "fd untouched by ACC form");
            else EXPECT(memcmp(C.vacc, acc, 16) == 0, "ACC untouched");
        }
        EXPECT(tested == N_INPUTS, "only %d inputs in range", tested);
        end(tested);
    }
}
static void vu_misc(void) {
    begin("vopmula.xyz + vopmsub.xyz (cross product, two roundings)");
    int tested = 0;
    for (int n = 0; n < 20 * N_INPUTS && tested < N_INPUTS; ++n) {
        uint32_t a[4], b[4], want[3];
        vrand(a); vrand(b);
        int ok_range = 1;
        for (int i = 0; i < 3; ++i) {
            volatile float p = bf(a[(i + 1) % 3]) * bf(b[(i + 2) % 3]), r = bf(b[(i + 1) % 3]) * bf(a[(i + 2) % 3]);
            volatile float d = p - r;
            want[i] = fb(d);
            ok_range = ok_range && normal_or_zero(fb(p)) && normal_or_zero(fb(r)) && normal_or_zero(want[i]);
        }
        if (!ok_range) continue;
        ++tested;
        reset();
        memcpy(C.vf[1], a, 16); memcpy(C.vf[2], b, 16);
        C.vf[3][3] = 0x12345678u;
        int f = run(CASE_VOPM_CROSS);
        EXPECT(f == 0 && C.vf[3][0] == want[0] && C.vf[3][1] == want[1] && C.vf[3][2] == want[2] && C.vf[3][3] == 0x12345678u,
               "cross a=%08x b=%08x", a[0], b[0]);
    }
    end(tested);

    begin("vftoi0 (truncation, saturation)");
    for (int n = 0; n < N_INPUTS; ++n) {
        uint32_t a[4];
        int32_t want[4];
        for (int i = 0; i < 4; ++i) {
            const float x = (float)(int32_t)(uint32_t)rnd() / (float)(1u << (rnd() % 32)); /* never out of int32's range */
            const float y = n % 9 == 0 ? (i & 1 ? 3.0e9f : -3.0e9f) : x;
            memcpy(&a[i], &y, 4);
            want[i] = y >= 2147483648.0f ? INT32_MAX : y < -2147483648.0f ? INT32_MIN : (int32_t)y;
        }
        reset();
        memcpy(C.vf[1], a, 16);
        EXPECT(run(CASE_VFTOI0_XYZW) == 0 && memcmp(C.vf[3], want, 16) == 0, "vftoi0 %08x", a[0]);
    }
    end(N_INPUTS);
    begin("vmove / vmr32 (dest masks, aliasing), vf0 constant and read-only");
    for (int n = 0; n < 500; ++n) {
        uint32_t a[4], b[4], old[4];
        for (int i = 0; i < 4; ++i) { a[i] = (uint32_t)rnd(); b[i] = (uint32_t)rnd(); old[i] = (uint32_t)rnd(); }
        reset(); memcpy(C.vf[1], a, 16); memcpy(C.vf[3], old, 16);
        EXPECT(run(CASE_VMOVE_XYZW) == 0 && memcmp(C.vf[3], a, 16) == 0, "vmove.xyzw");
        reset(); memcpy(C.vf[1], a, 16); memcpy(C.vf[3], old, 16);
        EXPECT(run(CASE_VMOVE_YW) == 0 && C.vf[3][0] == old[0] && C.vf[3][1] == a[1] && C.vf[3][2] == old[2] && C.vf[3][3] == a[3], "vmove.yw");
        reset(); memcpy(C.vf[1], a, 16);
        EXPECT(run(CASE_VMR32_XYZW) == 0 && C.vf[3][0] == a[1] && C.vf[3][1] == a[2] && C.vf[3][2] == a[3] && C.vf[3][3] == a[0], "vmr32");
        reset(); memcpy(C.vf[1], a, 16);
        EXPECT(run(CASE_VMR32_ALIAS) == 0 && C.vf[1][0] == a[1] && C.vf[1][1] == a[2] && C.vf[1][2] == a[3] && C.vf[1][3] == a[0], "vmr32 in place");
        reset(); memcpy(C.vf[1], a, 16); memcpy(C.vf[0], b, 16); /* the runtime must never read vf[0] */
        EXPECT(run(CASE_VMOVE_TO_VF0) == 0 && run(CASE_QMTC2_QMFC2) == 0 && G(V1) == 0 && C.gpr[V1][1] == UINT64_C(0x3f80000000000000),
               "vf0 reads (0,0,0,1) and ignores writes");
    }
    end(500);

    begin("vadd with vf0 / with fd == fs");
    fesetround(FE_TOWARDZERO);
    tested = 0;
    for (int n = 0; n < 20 * N_INPUTS && tested < N_INPUTS; ++n) {
        uint32_t a[4], b[4], w0[4], w1[4];
        vrand(a); vrand(b);
        int ok_range = 1;
        for (int i = 0; i < 4; ++i) {
            w0[i] = fb(vref(VADD, i == 3 ? 1.0f : 0.0f, bf(b[i]), 0));
            w1[i] = fb(vref(VADD, bf(a[i]), bf(b[i]), 0));
            ok_range = ok_range && normal_or_zero(w0[i]) && normal_or_zero(w1[i]);
        }
        if (!ok_range) continue;
        ++tested;
        reset(); memcpy(C.vf[2], b, 16);
        EXPECT(run(CASE_VADD_VF0) == 0 && memcmp(C.vf[3], w0, 16) == 0, "vf3 = vf0 + vf2");
        reset(); memcpy(C.vf[1], a, 16); memcpy(C.vf[2], b, 16);
        EXPECT(run(CASE_VADD_ALIAS) == 0 && memcmp(C.vf[1], w1, 16) == 0, "vf1 = vf1 + vf2");
    }
    end(tested);

    begin("vdiv / vsqrt / vrsqrt -> Q (lane selectors fsf/ftf)");
    tested = 0;
    for (int n = 0; n < 20 * N_INPUTS && tested < N_INPUTS; ++n) {
        uint32_t a[4], b[4];
        vrand(a); vrand(b);
        volatile float d = bf(a[0]) / bf(b[1]), sq = sqrtf(fabsf(bf(b[2]))), q2 = sqrtf(fabsf(bf(b[0]))), rs = bf(a[3]) / q2;
        if (!normal_or_zero(fb(d)) || !normal_or_zero(fb(rs))) continue;
        ++tested;
        reset(); memcpy(C.vf[1], a, 16); memcpy(C.vf[2], b, 16);
        EXPECT(run(CASE_VDIV_Q) == 0 && C.vq == fb(d), "vdiv Q, vf1x, vf2y");
        EXPECT(run(CASE_VSQRT_Q) == 0 && C.vq == fb(sq), "vsqrt Q, vf2z");
        EXPECT(run(CASE_VRSQRT_Q) == 0 && C.vq == fb(rs), "vrsqrt Q, vf1w, vf2x");
    }
    end(tested);
    begin("vdiv EE rules: x/0 = +-max, 0/0 = +max");
    reset(); C.vf[1][0] = 0x3f800000u; C.vf[2][1] = 0;
    EXPECT(run(CASE_VDIV_Q) == 0 && C.vq == 0x7fffffffu, "1/0");
    reset(); C.vf[1][0] = 0xbf800000u; C.vf[2][1] = 0;
    EXPECT(run(CASE_VDIV_Q) == 0 && C.vq == 0xffffffffu, "-1/0");
    reset();
    EXPECT(run(CASE_VDIV_Q) == 0 && C.vq == 0x7fffffffu, "0/0");
    end(3);

    begin("qmtc2/qmfc2 (128 bits, lane order x..w), lqc2/sqc2, misaligned lqc2 faults");
    for (int n = 0; n < 500; ++n) {
        reset();
        uint64_t lo = rnd(), hi = rnd();
        C.gpr[A0][0] = lo; C.gpr[A0][1] = hi;
        EXPECT(run(CASE_QMTC2_QMFC2) == 0 && C.vf[4][0] == (uint32_t)lo && C.vf[4][1] == (uint32_t)(lo >> 32) &&
                   C.vf[4][2] == (uint32_t)hi && C.vf[4][3] == (uint32_t)(hi >> 32) && C.gpr[V0][0] == lo && C.gpr[V0][1] == hi,
               "qmtc2/qmfc2");
        reset();
        uint32_t base = 0x00200000u + 16u * rn32(1000);
        uint8_t src[16];
        for (int i = 0; i < 16; ++i) src[i] = (uint8_t)rnd();
        memcpy(ram + base, src, 16);
        memset(ram + base + 16, 0xaa, 48);
        G(A0) = base;
        int ok = run(CASE_LQC2_SQC2) == 0 && memcmp(ram + base + 16, src, 16) == 0;
        uint32_t x0 = (uint32_t)src[0] | (uint32_t)src[1] << 8 | (uint32_t)src[2] << 16 | (uint32_t)src[3] << 24;
        static const uint8_t vf0_bytes[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0x3f};
        EXPECT(ok && C.vf[5][0] == x0 && memcmp(ram + base + 32, vf0_bytes, 16) == 0 && ram[base + 48] == 0xaa, "lqc2/sqc2 bytes");
        reset();
        G(A0) = base;
        EXPECT(run(CASE_LQC2_MISALIGNED) == PS2_FAULT_ALIGN, "misaligned lqc2");
    }
    end(500);

    begin("VU0 forms without native meaning are rejected (fault)");
    reset();
    EXPECT(run(CASE_CFC2_VI28_UNSUPPORTED) == PS2_FAULT_UNSUPPORTED, "cfc2 vi28 (VU1/FBRST control)");
    reset();
    EXPECT(run(CASE_VADDI_UNSUPPORTED) == PS2_FAULT_UNSUPPORTED, "I register forms");
    reset();
    EXPECT(run(CASE_VOPMULA_XYZW_UNSUPPORTED) == PS2_FAULT_UNSUPPORTED, "vopmula with w in dest");
    end(3);
}
static void vu0(void) {
    fesetround(FE_TOWARDZERO);
    vu_lanes();
    vu_misc();
}

int main(void) {
    ram = calloc(PS2_RAM_SIZE, 1);
    if (!ram) return 1;
    memcpy(ram + CASE_IMAGE_BASE, case_image, sizeof case_image);
    C.ram = ram;
    C.spr = spr;
    C.funcs = cases_functions;
    C.func_count = cases_function_count;
    C.fault = on_fault;

    struct { const char* n; uint32_t a; Ref r; } A[] = {
        {"addu", CASE_ADDU, r_addu}, {"subu", CASE_SUBU, r_subu}, {"daddu", CASE_DADDU, r_daddu}, {"dsubu", CASE_DSUBU, r_dsubu},
        {"and", CASE_AND_, r_and}, {"or", CASE_OR_, r_or}, {"xor", CASE_XOR_, r_xor}, {"nor", CASE_NOR_, r_nor},
        {"slt", CASE_SLT, r_slt}, {"sltu", CASE_SLTU, r_sltu}, {"add (overflow trap)", CASE_ADD, r_add},
        {"sub (overflow trap)", CASE_SUB, r_sub}, {"dadd (overflow trap)", CASE_DADD, r_dadd}, {"dsub (overflow trap)", CASE_DSUB, r_dsub},
        {"movz", CASE_MOVZ, r_movz}, {"movn", CASE_MOVN, r_movn}, {"addiu", CASE_ADDIU, r_addiu}, {"daddiu", CASE_DADDIU, r_daddiu},
        {"slti", CASE_SLTI, r_slti}, {"sltiu", CASE_SLTIU, r_sltiu}, {"andi", CASE_ANDI, r_andi}, {"ori", CASE_ORI, r_ori},
        {"xori", CASE_XORI, r_xori}, {"addi (overflow trap)", CASE_ADDI, r_addi}, {"lui", CASE_LUI, r_lui},
        {"sll", CASE_SLL, r_sll}, {"srl", CASE_SRL, r_srl}, {"sra", CASE_SRA, r_sra}, {"dsll", CASE_DSLL, r_dsll},
        {"dsrl", CASE_DSRL, r_dsrl}, {"dsra", CASE_DSRA, r_dsra}, {"dsll32", CASE_DSLL32, r_dsll32}, {"dsrl32", CASE_DSRL32, r_dsrl32},
        {"dsra32", CASE_DSRA32, r_dsra32}, {"sllv", CASE_SLLV, r_sllv}, {"srlv", CASE_SRLV, r_srlv}, {"srav", CASE_SRAV, r_srav},
        {"dsllv", CASE_DSLLV, r_dsllv}, {"dsrlv", CASE_DSRLV, r_dsrlv}, {"dsrav", CASE_DSRAV, r_dsrav},
        {"writes to $zero discarded", CASE_ZERO_REG, r_zero},
    };
    for (size_t k = 0; k < sizeof A / sizeof A[0]; ++k) alu(A[k].n, A[k].a, A[k].r);
    muldiv();
    memory();
    mmi();
    ee_units();
    fpu();
    vu0();
    control();
    faults();
    fprintf(stderr, "recomp execution: %ld checks, %ld failures\n", checks, failures);
    free(ram);
    return failures ? 1 : 0;
}
