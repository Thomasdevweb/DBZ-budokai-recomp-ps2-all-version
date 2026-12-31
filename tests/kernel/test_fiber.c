/* FR : Test des fibres : allers-retours, valeurs gardées par l'appelé, remise à zéro, pile profonde. */
/* Fibers (DEC-018; arm64 assembly switch of Android / musl: DEC-109).
 * Ping-pong between the main fiber and two others, values kept in
 * callee-saved registers (integers and doubles live across switches),
 * reset and restart of a finished fiber, a deep call chain on a fiber's own
 * stack. Run on x86-64 glibc (ucontext) here, and on arm64 (assembly) by
 * scripts/package_android.sh under qemu-aarch64. */
#include "platform/ps2_fiber.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } \
    } while (0)

static Ps2Fiber *main_f, *fa, *fb;
static int trace[64], ntrace;

static void note(int v) {
    if (ntrace < 64) trace[ntrace++] = v;
}

/* Values live across the switches, in callee-saved registers: inputs read
 * from volatiles (the compiler cannot fold the checks), many integers and
 * doubles at once (more than the caller-saved registers hold). The results
 * go to globals and are checked by main against its own computation. */
static volatile long vk[2] = {7, 11};
static volatile double vd[2] = {0.25, 1.0009765625}, vdb[2] = {1.0, 0.5}; /* a and b: different values */
static long res_a_l[8];
static double res_a_d[8], res_b_d[8];

static void worker_a(void* arg) {
    (void)arg;
    long k0 = vk[0], k1 = vk[1], k2 = k0 * 3, k3 = k1 * 5, k4 = k0 + 100, k5 = k1 + 200, k6 = k0 ^ 0x55, k7 = k1 ^ 0xaa;
    double y = vd[0], m = vd[1];
    double d0 = 1.5, d1 = 2.5, d2 = 3.5, d3 = 4.5, d4 = 5.5, d5 = 6.5, d6 = 7.5, d7 = 8.5;
    for (int i = 0; i < 5; ++i) {
        k0 += i; k1 += 2 * i; k2 += 3 * i; k3 += 4 * i; k4 += 5 * i; k5 += 6 * i; k6 += 7 * i; k7 += 8 * i;
        d0 = d0 * m + y; d1 = d1 * m + y; d2 = d2 * m + y; d3 = d3 * m + y;
        d4 = d4 * m - y; d5 = d5 * m - y; d6 = d6 * m - y; d7 = d7 * m - y;
        note(100 + i);
        ps2_fiber_switch(fa, fb, 0);
    }
    long rl[8] = {k0, k1, k2, k3, k4, k5, k6, k7};
    double rd[8] = {d0, d1, d2, d3, d4, d5, d6, d7};
    for (int i = 0; i < 8; ++i) { res_a_l[i] = rl[i]; res_a_d[i] = rd[i]; }
    note(199);
    ps2_fiber_switch(fa, main_f, 1);
    abort();
}

static void worker_b(void* arg) {
    (void)arg;
    double y = vdb[0], m = vdb[1];
    double e0 = 3.0, e1 = -3.0, e2 = 10.0, e3 = -10.0, e4 = 0.125, e5 = 64.0, e6 = 1e6, e7 = -1e-3;
    for (int i = 0; i < 5; ++i) {
        e0 = e0 * m + y; e1 = e1 * m + y; e2 = e2 * m + y; e3 = e3 * m + y;
        e4 = e4 * m - y; e5 = e5 * m - y; e6 = e6 * m - y; e7 = e7 * m - y;
        note(200 + i);
        ps2_fiber_switch(fb, fa, 0);
    }
    double rd[8] = {e0, e1, e2, e3, e4, e5, e6, e7};
    for (int i = 0; i < 8; ++i) res_b_d[i] = rd[i];
    note(299);
    ps2_fiber_switch(fb, main_f, 1);
    abort();
}

static void check_results(void) {
    long k[8] = {vk[0], vk[1], vk[0] * 3, vk[1] * 5, vk[0] + 100, vk[1] + 200, vk[0] ^ 0x55, vk[1] ^ 0xaa};
    double d[8] = {1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5};
    double e[8] = {3.0, -3.0, 10.0, -10.0, 0.125, 64.0, 1e6, -1e-3};
    double y = vd[0], m = vd[1], yb = vdb[0], mb = vdb[1];
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 8; ++j) {
            k[j] += (j + 1) * i;
            d[j] = j < 4 ? d[j] * m + y : d[j] * m - y;
            e[j] = j < 4 ? e[j] * mb + yb : e[j] * mb - yb;
        }
    for (int j = 0; j < 8; ++j) {
        CHECK(res_a_l[j] == k[j]);
        CHECK(res_a_d[j] == d[j]);
        CHECK(res_b_d[j] == e[j]);
    }
}

#if defined(__aarch64__)
/* arm64: every callee-saved register (x19-x28, d8-d15) loaded with known
 * values, a switch, then stored: they must come back unchanged whatever the
 * other fiber did with them. 18 words in, 18 words out. */
void regs_switch(Ps2Fiber* from, Ps2Fiber* to, const uint64_t in[18], uint64_t out[18]);
__asm__(".text\n.p2align 2\n.globl regs_switch\n.type regs_switch, %function\nregs_switch:\n"
        "  sub sp, sp, #176\n"
        "  stp x19, x20, [sp, #0]\n  stp x21, x22, [sp, #16]\n  stp x23, x24, [sp, #32]\n"
        "  stp x25, x26, [sp, #48]\n  stp x27, x28, [sp, #64]\n  stp x29, x30, [sp, #80]\n"
        "  stp d8, d9, [sp, #96]\n  stp d10, d11, [sp, #112]\n  stp d12, d13, [sp, #128]\n  stp d14, d15, [sp, #144]\n"
        "  str x3, [sp, #160]\n"
        "  ldp x19, x20, [x2, #0]\n  ldp x21, x22, [x2, #16]\n  ldp x23, x24, [x2, #32]\n"
        "  ldp x25, x26, [x2, #48]\n  ldp x27, x28, [x2, #64]\n"
        "  ldp d8, d9, [x2, #80]\n  ldp d10, d11, [x2, #96]\n  ldp d12, d13, [x2, #112]\n  ldp d14, d15, [x2, #128]\n"
        "  mov x2, #0\n"
        "  bl ps2_fiber_switch\n"
        "  ldr x3, [sp, #160]\n"
        "  stp x19, x20, [x3, #0]\n  stp x21, x22, [x3, #16]\n  stp x23, x24, [x3, #32]\n"
        "  stp x25, x26, [x3, #48]\n  stp x27, x28, [x3, #64]\n"
        "  stp d8, d9, [x3, #80]\n  stp d10, d11, [x3, #96]\n  stp d12, d13, [x3, #112]\n  stp d14, d15, [x3, #128]\n"
        "  ldp x19, x20, [sp, #0]\n  ldp x21, x22, [sp, #16]\n  ldp x23, x24, [sp, #32]\n"
        "  ldp x25, x26, [sp, #48]\n  ldp x27, x28, [sp, #64]\n  ldp x29, x30, [sp, #80]\n"
        "  ldp d8, d9, [sp, #96]\n  ldp d10, d11, [sp, #112]\n  ldp d12, d13, [sp, #128]\n  ldp d14, d15, [sp, #144]\n"
        "  add sp, sp, #176\n  ret\n.size regs_switch, .-regs_switch\n");

static int regs_bad;
static void regs_worker(void* arg) {
    uint64_t seed = (uint64_t)(uintptr_t)arg, in[18], out[18];
    for (int round = 0; round < 4; ++round) {
        for (int i = 0; i < 18; ++i) in[i] = seed * 0x9e3779b97f4a7c15ull + (uint64_t)(round * 18 + i) * 0x100000001b3ull;
        regs_switch(seed == 1 ? fa : fb, seed == 1 ? fb : fa, in, out);
        for (int i = 0; i < 18; ++i) regs_bad += in[i] != out[i];
    }
    ps2_fiber_switch(seed == 1 ? fa : fb, main_f, 1);
    abort();
}

/* a and b each switch 4 times with their own register values */
static void test_registers(void) {
    ps2_fiber_reset(fa, regs_worker, (void*)(uintptr_t)1);
    ps2_fiber_reset(fb, regs_worker, (void*)(uintptr_t)2);
    ps2_fiber_switch(main_f, fa, 0); /* a, b, a, ..., b ends to main after a */
    ps2_fiber_switch(main_f, fb, 0);
    CHECK(regs_bad == 0);
    printf("fiber: arm64 callee-saved registers checked\n");
}
#else
static void test_registers(void) {}
#endif

static int deep(int n) {
    volatile char pad[256];
    pad[0] = (char)n;
    return n == 0 ? pad[0] : deep(n - 1) + 1 + pad[0] - (char)n;
}

static int deep_result;
static void worker_deep(void* arg) {
    deep_result = deep((int)(intptr_t)arg);
    ps2_fiber_switch(fa, main_f, 1);
    abort();
}

/* ps2_fiber_on_main: the call runs outside the fiber's stack (but on Windows,
 * a plain call), several times, and the fiber goes on where it was */
static int on_main_calls, on_main_outside;
static uintptr_t fiber_sp;
static void on_main_fn(void* arg) {
    volatile char here = 0;
    const uintptr_t sp = (uintptr_t)&here;
    on_main_calls += *(int*)arg;
    on_main_outside += sp > fiber_sp + 64 * 1024 || sp + 64 * 1024 < fiber_sp;
}
static void worker_on_main(void* arg) {
    volatile char here = 0;
    (void)arg;
    fiber_sp = (uintptr_t)&here;
    for (int i = 1; i <= 3; ++i) { int v = i; ps2_fiber_on_main(on_main_fn, &v); note(300 + i); }
    ps2_fiber_switch(fa, main_f, 1);
    abort();
}

int main(void) {
    main_f = ps2_fiber_self_main();
    fa = ps2_fiber_create(64 * 1024, worker_a, NULL);
    fb = ps2_fiber_create(64 * 1024, worker_b, NULL);
    CHECK(fa && fb);
    long kept = vk[0] * 1000;
    double kd = vd[0] * 11.0;
    ps2_fiber_switch(main_f, fa, 0); /* a, b, a, b ... then a returns to main */
    CHECK(kept == 7000 && kd == 2.75);
    /* order: a0 b0 a1 b1 ... a4 b4 a-end */
    int ok = ntrace == 11;
    for (int i = 0; ok && i < 5; ++i) ok = trace[2 * i] == 100 + i && trace[2 * i + 1] == 200 + i;
    CHECK(ok && trace[10] == 199);
    /* b is still waiting in its loop end: resume it to its end */
    ps2_fiber_switch(main_f, fb, 0);
    CHECK(ntrace == 12 && trace[11] == 299);
    check_results();
    /* reset a finished fiber: runs from the start on the same stack */
    ps2_fiber_reset(fa, worker_deep, (void*)(intptr_t)150); /* ~40 KiB of frames on 64 KiB */
    ps2_fiber_switch(main_f, fa, 0);
    CHECK(deep_result == 150);
    ps2_fiber_reset(fa, worker_deep, (void*)(intptr_t)3);
    ps2_fiber_switch(main_f, fa, 0);
    CHECK(deep_result == 3);
    test_registers();
    ntrace = 0;
    ps2_fiber_reset(fa, worker_on_main, NULL);
    ps2_fiber_switch(main_f, fa, 0);
    CHECK(on_main_calls == 6 && ntrace == 3 && trace[2] == 303);
#ifndef _WIN32
    CHECK(on_main_outside == 3);
#endif
    { int v = 10; ps2_fiber_on_main(on_main_fn, &v); } /* from the main fiber */
    CHECK(on_main_calls == 16);
    ps2_fiber_destroy(fa);
    ps2_fiber_destroy(fb);
    if (failures) { fprintf(stderr, "fiber: %d failure(s)\n", failures); return 1; }
    printf("fiber: OK\n");
    return 0;
}
