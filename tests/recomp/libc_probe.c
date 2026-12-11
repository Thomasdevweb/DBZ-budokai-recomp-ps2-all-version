/* Behavioural identification of recompiled game functions.
 *
 * Input: a module produced by `ps2-recomp --select leaf` (table
 * ps2_module_functions) and the executable's segments (--image-out).
 * Every recompiled function is called natively with randomised arguments
 * and compared with reference C implementations of common libc routines.
 * A function is reported as matching a routine only if it is correct on
 * every one of PROBE_TRIALS random inputs (output, return value, and no
 * write outside the destination: guard bytes are checked).
 *
 * The recompiled code runs inside the guest memory sandbox: every access is
 * bounds-checked by the runtime, faults are caught, loops are bounded by a
 * block budget. Nothing from the game is executed outside this model.
 *
 * Usage: libc_probe <image.bin>
 * Exit 0 if at least one routine is identified and every function that
 * passed a screen but then produced a wrong result (not an unsupported-
 * instruction fault) fully matches some other routine (e.g. strcasecmp
 * failing the strcmp probe on letters that differ only by case).
 */
#include "runtime/ps2_runtime.h"

#include "../test_jmp.h"
#include <stdio.h>
#include <stdlib.h>

extern const Ps2FuncEntry ps2_module_functions[];
extern const size_t ps2_module_function_count;

#define SCREEN_TRIALS 20
#define PROBE_TRIALS 1000
#define ARENA 0x01000000u /* probe buffers live in [ARENA, ARENA + 8 MiB) */
#define MAXLEN 300
enum { V0 = 2, A0 = 4, A1 = 5, A2 = 6, A3 = 7, SP = 29, RA = 31 };

static Ps2Ctx C;
static uint8_t *ram, *pristine;
static uint8_t spr[PS2_SPR_SIZE];
static uint32_t image_lo = 0xffffffffu, image_hi = 0;
static test_jmp_buf jb;

static int last_fault;
static uint32_t last_fault_pc, last_fault_addr;
static void on_fault(Ps2Ctx* c, int kind, uint32_t pc, uint32_t addr) {
    (void)c;
    last_fault = kind;
    last_fault_pc = pc;
    last_fault_addr = addr;
    TEST_LONGJMP(jb); /* call() returns last_fault */
}

static uint64_t rng = 0x243f6a8885a308d3u;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static uint32_t rn(uint32_t n) { return (uint32_t)(rnd() % n); }

/* Call guest function f(a0..a3); returns 0 or fault kind. */
static int call(uint32_t f, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    memset(C.gpr, 0, sizeof C.gpr);
    C.lo[0] = C.hi[0] = 0;
    C.gpr[A0][0] = (uint64_t)(int64_t)(int32_t)a0; /* pointers/ints are passed sign-extended */
    C.gpr[A1][0] = (uint64_t)(int64_t)(int32_t)a1;
    C.gpr[A2][0] = (uint64_t)(int64_t)(int32_t)a2;
    C.gpr[A3][0] = (uint64_t)(int64_t)(int32_t)a3;
    C.gpr[SP][0] = 0x01f00000;
    C.gpr[RA][0] = 0x00000008;
    C.budget = 4000000;
    C.depth = 0; /* a previous fault may have left it non-zero (longjmp) */
    last_fault = 0;
    if (TEST_SETJMP(jb) == 0) {
        ps2_call(&C, f, 0);
        return 0;
    }
    return last_fault;
}
static uint32_t ret32(void) { return (uint32_t)C.gpr[V0][0]; }
static int32_t rets(void) { return (int32_t)ret32(); }
static int sign(int v) { return (v > 0) - (v < 0); }

/* Buffers: random placement and alignment inside the arena, surrounded by
 * random guard bytes that must survive the call. */
#define GUARD 32
typedef struct { uint32_t addr, len; } Buf;
static Buf place(uint32_t len, uint32_t slot) {
    Buf b;
    b.len = len;
    b.addr = ARENA + slot * 0x1000u + GUARD + rn(64);
    for (uint32_t i = 0; i < len + 2 * GUARD; ++i) ram[b.addr - GUARD + i] = (uint8_t)rnd();
    return b;
}
static void snapshot(uint8_t* out) { memcpy(out, ram + ARENA, 3 * 0x1000); }
static int same_except(const uint8_t* before, uint32_t lo, uint32_t hi) {
    for (uint32_t a = ARENA; a < ARENA + 3 * 0x1000; ++a)
        if ((a < lo || a >= hi) && ram[a] != before[a - ARENA]) return 0;
    return 1;
}
static void fill_str(Buf b, uint32_t n, uint8_t lo, uint8_t hi) {
    for (uint32_t i = 0; i < n; ++i) ram[b.addr + i] = (uint8_t)(lo + rn((uint32_t)(hi - lo) + 1));
    ram[b.addr + n] = 0;
}
static uint8_t before[3 * 0x1000];

/* Each probe returns 1 if the function behaved like the routine on one random input. */
static int p_strlen(uint32_t f) {
    uint32_t n = rn(MAXLEN);
    Buf s = place(n + 1, 0);
    fill_str(s, n, 1, 255);
    snapshot(before);
    return call(f, s.addr, 0, 0, 0) == 0 && ret32() == n && same_except(before, 0, 0);
}
static int str_cmp_ref(const uint8_t* a, const uint8_t* b, uint32_t limit) {
    for (uint32_t i = 0; i < limit; ++i) {
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
        if (a[i] == 0) return 0;
    }
    return 0;
}
static void two_strings(Buf* a, Buf* b) {
    uint32_t n = rn(MAXLEN), m = rn(MAXLEN);
    *a = place(MAXLEN + 1, 0);
    *b = place(MAXLEN + 1, 1);
    fill_str(*a, n, 1, 127); /* 7-bit text: avoids depending on char signedness */
    switch (rn(4)) {
    case 0: memcpy(ram + b->addr, ram + a->addr, n + 1); break;                       /* equal */
    case 1: memcpy(ram + b->addr, ram + a->addr, n + 1); if (n) ram[b->addr + rn(n)] = (uint8_t)(1 + rn(127)); break;
    case 2: memcpy(ram + b->addr, ram + a->addr, n + 1); ram[b->addr + (n ? rn(n + 1) : 0)] = 0; break; /* prefix */
    default: fill_str(*b, m, 1, 127); break;
    }
}
static int p_strcmp(uint32_t f) {
    Buf a, b;
    two_strings(&a, &b);
    int want = str_cmp_ref(ram + a.addr, ram + b.addr, 0xffffffffu);
    snapshot(before);
    return call(f, a.addr, b.addr, 0, 0) == 0 && sign(rets()) == want && same_except(before, 0, 0);
}
static int p_strncmp(uint32_t f) {
    Buf a, b;
    two_strings(&a, &b);
    uint32_t n = rn(MAXLEN + 20);
    int want = str_cmp_ref(ram + a.addr, ram + b.addr, n);
    snapshot(before);
    return call(f, a.addr, b.addr, n, 0) == 0 && sign(rets()) == want && same_except(before, 0, 0);
}
static int lower_ascii(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int p_strcasecmp(uint32_t f) {
    Buf a, b;
    two_strings(&a, &b);
    if (rn(2)) /* flip the case of some letters of b */
        for (uint32_t i = 0; ram[b.addr + i]; ++i)
            if (rn(3) == 0 && ((ram[b.addr + i] | 32) >= 'a' && (ram[b.addr + i] | 32) <= 'z')) ram[b.addr + i] ^= 32;
    int want = 0;
    for (uint32_t i = 0;; ++i) {
        int x = lower_ascii(ram[a.addr + i]), y = lower_ascii(ram[b.addr + i]);
        if (x != y) { want = x < y ? -1 : 1; break; }
        if (x == 0) break;
    }
    snapshot(before);
    return call(f, a.addr, b.addr, 0, 0) == 0 && sign(rets()) == want && same_except(before, 0, 0);
}
static int p_strcpy(uint32_t f) {
    uint32_t n = rn(MAXLEN);
    Buf s = place(n + 1, 0), d = place(MAXLEN + 1, 1);
    fill_str(s, n, 1, 255);
    snapshot(before);
    if (call(f, d.addr, s.addr, 0, 0) != 0 || ret32() != d.addr) return 0;
    return memcmp(ram + d.addr, ram + s.addr, n + 1) == 0 && same_except(before, d.addr, d.addr + n + 1);
}
static int p_memcpy(uint32_t f) {
    uint32_t n = rn(MAXLEN);
    Buf s = place(n, 0), d = place(n, 1);
    snapshot(before);
    if (call(f, d.addr, s.addr, n, 0) != 0 || ret32() != d.addr) return 0;
    return memcmp(ram + d.addr, ram + s.addr, n) == 0 && same_except(before, d.addr, d.addr + n);
}
static int p_memset(uint32_t f) {
    uint32_t n = rn(MAXLEN), v = rn(256);
    Buf d = place(n, 1);
    snapshot(before);
    if (call(f, d.addr, v, n, 0) != 0 || ret32() != d.addr) return 0;
    for (uint32_t i = 0; i < n; ++i)
        if (ram[d.addr + i] != v) return 0;
    return same_except(before, d.addr, d.addr + n);
}
static int p_memcmp(uint32_t f) {
    uint32_t n = rn(MAXLEN);
    Buf a = place(n + 1, 0), b = place(n + 1, 1);
    memcpy(ram + b.addr, ram + a.addr, n);
    if (n && rn(3)) ram[b.addr + rn(n)] = (uint8_t)rnd();
    int want = 0;
    for (uint32_t i = 0; i < n && !want; ++i)
        if (ram[a.addr + i] != ram[b.addr + i]) want = ram[a.addr + i] < ram[b.addr + i] ? -1 : 1;
    snapshot(before);
    return call(f, a.addr, b.addr, n, 0) == 0 && sign(rets()) == want && same_except(before, 0, 0);
}
static int p_strchr(uint32_t f) {
    uint32_t n = rn(MAXLEN);
    Buf s = place(n + 1, 0);
    fill_str(s, n, 1, 255);
    uint32_t c = rn(4) == 0 ? 0 : (n && rn(2) ? ram[s.addr + rn(n)] : 1 + rn(255));
    uint32_t want = 0;
    for (uint32_t i = 0; i <= n; ++i)
        if (ram[s.addr + i] == c) { want = s.addr + i; break; }
    snapshot(before);
    return call(f, s.addr, c, 0, 0) == 0 && ret32() == want && same_except(before, 0, 0);
}

typedef struct { const char* name; int (*probe)(uint32_t); } Probe;
static const Probe probes[] = {
    {"strlen", p_strlen}, {"strcmp", p_strcmp}, {"strncmp", p_strncmp}, {"strcpy", p_strcpy},
    {"memcpy", p_memcpy}, {"memset", p_memset}, {"memcmp", p_memcmp},   {"strchr", p_strchr},
    {"strcasecmp", p_strcasecmp},
};
#define NPROBES (sizeof probes / sizeof probes[0])

static int load_image(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t h[12];
    int ok = fread(h, 1, 12, f) == 12 && memcmp(h, "PS2IMG01", 8) == 0;
    uint32_t count = ok ? (uint32_t)h[8] | (uint32_t)h[9] << 8 | (uint32_t)h[10] << 16 | (uint32_t)h[11] << 24 : 0;
    for (uint32_t s = 0; ok && s < count; ++s) {
        uint8_t r[12];
        if (fread(r, 1, 12, f) != 12) { ok = 0; break; }
        uint32_t v[3];
        for (int k = 0; k < 3; ++k) v[k] = (uint32_t)r[4 * k] | (uint32_t)r[4 * k + 1] << 8 | (uint32_t)r[4 * k + 2] << 16 | (uint32_t)r[4 * k + 3] << 24;
        uint32_t vaddr = v[0] & 0x1fffffffu, mem = v[1], file = v[2];
        /* segments must fit below the probe arena */
        if (file > mem || vaddr >= ARENA || mem > ARENA - vaddr || fread(ram + vaddr, 1, file, f) != file) { ok = 0; break; }
        if (vaddr < image_lo) image_lo = vaddr;
        if (vaddr + mem > image_hi) image_hi = vaddr + mem;
    }
    fclose(f);
    return ok && count > 0;
}

int main(int argc, char** argv) {
    if (argc != 2) { fprintf(stderr, "usage: libc_probe <image.bin>\n"); return 2; }
    ram = calloc(PS2_RAM_SIZE, 1);
    pristine = malloc(ARENA);
    if (!ram || !pristine) return 2;
    if (!load_image(argv[1])) { fprintf(stderr, "libc_probe: bad image file\n"); return 2; }
    memcpy(pristine, ram, ARENA);
    C.ram = ram;
    C.spr = spr;
    C.funcs = ps2_module_functions;
    C.func_count = ps2_module_function_count;
    C.fault = on_fault;

    int identified = 0, inconsistent = 0, unexplained = 0;
    size_t found[NPROBES] = {0};
    for (size_t i = 0; i < ps2_module_function_count; ++i) {
        uint32_t f = ps2_module_functions[i].addr;
        int matched = 0, partial_wrong = 0;
        memcpy(ram, pristine, image_hi); /* undo anything a previous function wrote */
        memset(spr, 0, sizeof spr);
        for (size_t p = 0; p < NPROBES; ++p) {
            int n = 0;
            while (n < SCREEN_TRIALS && probes[p].probe(f)) ++n;
            if (n < SCREEN_TRIALS) continue;
            while (n < PROBE_TRIALS && probes[p].probe(f)) ++n;
            if (n == PROBE_TRIALS) {
                printf("MATCH %08x %s (%d/%d random inputs)\n", f, probes[p].name, n, PROBE_TRIALS);
                ++found[p];
                ++identified;
                matched = 1;
            } else {
                printf("PARTIAL %08x %s (failed at input %d after passing the %d-input screen; ", f, probes[p].name, n + 1, SCREEN_TRIALS);
                if (last_fault) printf("%s fault at pc=%08x addr=%08x)\n", ps2_fault_name(last_fault), last_fault_pc, last_fault_addr);
                else printf("wrong result, no fault)\n");
                ++inconsistent;
                /* An unsupported-instruction fault only means the path needs more of the ISA;
                 * a wrong result is explained only if the function fully matches another routine. */
                if (last_fault != PS2_FAULT_UNSUPPORTED) partial_wrong = 1;
            }
        }
        if (partial_wrong && !matched) {
            printf("UNEXPLAINED %08x: wrong result on a probe without matching any routine\n", f);
            ++unexplained;
        }
    }
    printf("functions probed: %zu\n", ps2_module_function_count);
    for (size_t p = 0; p < NPROBES; ++p) printf("  %-10s : %zu function(s)\n", probes[p].name, found[p]);
    printf("identified: %d, partial: %d, unexplained: %d\n", identified, inconsistent, unexplained);
    free(ram);
    free(pristine);
    return identified > 0 && unexplained == 0 ? 0 : 1;
}
