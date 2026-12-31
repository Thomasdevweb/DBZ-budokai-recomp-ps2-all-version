/* FR : Fibres (piles des threads du jeu) pour Windows et Linux. */
#if defined(_WIN32)
/* Windows: the Fibers API (compiled and run by the CI on Windows; DEC-055).
 * The stack's guard page is the system's own. A fiber cannot be re-armed in
 * place: reset deletes it and creates it again (never the running one). */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "platform/ps2_fiber.h"

#include <stdlib.h>
#include <windows.h>

struct Ps2Fiber {
    void* h;
    size_t stack;
    void (*fn)(void*);
    void* arg;
};

static Ps2Fiber main_fiber;

Ps2Fiber* ps2_fiber_self_main(void) {
    if (!main_fiber.h) main_fiber.h = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(NULL);
    if (!main_fiber.h) abort();
    return &main_fiber;
}

static VOID CALLBACK trampoline(LPVOID p) {
    Ps2Fiber* f = (Ps2Fiber*)p;
    f->fn(f->arg);
    abort(); /* fn must not return */
}

static int arm(Ps2Fiber* f) {
    f->h = CreateFiberEx(0, f->stack, FIBER_FLAG_FLOAT_SWITCH, trampoline, f);
    return f->h != NULL;
}

Ps2Fiber* ps2_fiber_create(size_t stack_bytes, void (*fn)(void*), void* arg) {
    Ps2Fiber* f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->stack = stack_bytes;
    f->fn = fn;
    f->arg = arg;
    if (!arm(f)) { free(f); return NULL; }
    return f;
}

void ps2_fiber_reset(Ps2Fiber* f, void (*fn)(void*), void* arg) {
    if (f->h == GetCurrentFiber()) abort(); /* the running fiber cannot be deleted */
    DeleteFiber(f->h);
    f->fn = fn;
    f->arg = arg;
    if (!arm(f)) abort();
}

void ps2_fiber_switch(Ps2Fiber* from, Ps2Fiber* to, int final) {
    (void)from;
    (void)final;
    SwitchToFiber(to->h);
}

void ps2_fiber_on_main(void (*fn)(void*), void* arg) { fn(arg); } /* no Java VM here */

void ps2_fiber_destroy(Ps2Fiber* f) {
    if (!f || f == &main_fiber) return;
    DeleteFiber(f->h);
    free(f);
}

#elif !defined(__linux__)
#error "ps2_fiber.c: fibers exist for Linux (ucontext), Android / musl on arm64 (assembly) and Windows (Fibers API) only"
#else

/* Android's bionic and musl have no getcontext / makecontext / swapcontext:
 * on arm64 the switch is a few lines of assembly (DEC-109). It saves what
 * the AAPCS64 asks a callee to keep (x19-x30, d8-d15) on the running stack
 * and loads the other fiber's stack pointer.
 * FR : bionic (Android) et musl n'ont pas ucontext : changement de pile en
 * assembleur arm64, registres conservés par l'appelé sauvegardés sur la pile. */
#define _GNU_SOURCE
#include "platform/ps2_fiber.h"

#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <string.h>
#include <unistd.h> /* defines __GLIBC__ on glibc */
#if defined(__aarch64__) && (defined(__ANDROID__) || !defined(__GLIBC__))
#define PS2_FIBER_ASM 1
#elif defined(__ANDROID__) || !defined(__GLIBC__)
#error "ps2_fiber.c: no ucontext here and no assembly switch for this processor"
#endif
#ifndef PS2_FIBER_ASM
#include <ucontext.h>
#endif

#if defined(__SANITIZE_ADDRESS__)
#define PS2_FIBER_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PS2_FIBER_ASAN 1
#endif
#endif
#ifdef PS2_FIBER_ASAN
#include <sanitizer/common_interface_defs.h>
#endif

struct Ps2Fiber {
#ifdef PS2_FIBER_ASM
    void* sp;           /* saved stack pointer (frame of ps2_fiber_asm_switch) */
#else
    ucontext_t uc;
#endif
    void* map;          /* mmap'ed region (guard page + stack), NULL for the main fiber */
    size_t map_size;
    const void* bottom; /* usable stack, for ASan */
    size_t size;
    void (*fn)(void*);
    void* arg;
};

static Ps2Fiber main_fiber;
static int main_ready;
static Ps2Fiber* came_from; /* fiber that performed the last switch (ASan bookkeeping) */

Ps2Fiber* ps2_fiber_self_main(void) {
    if (!main_ready) main_ready = 1; /* uc filled by the first switch away from it */
    return &main_fiber;
}

static void after_switch(void* fake) {
#ifdef PS2_FIBER_ASAN
    const void* bottom;
    size_t size;
    __sanitizer_finish_switch_fiber(fake, &bottom, &size);
    if (came_from && !came_from->map) { came_from->bottom = bottom; came_from->size = size; } /* main stack bounds */
#else
    (void)fake;
#endif
}

#ifdef PS2_FIBER_ASM
/* frame: x19..x30 (96 bytes) then d8..d15 (64 bytes) */
#define FRAME 160
void ps2_fiber_asm_switch(void** save_sp, void* load_sp);
void ps2_fiber_asm_start(void);
__asm__(".text\n"
        ".p2align 2\n"
        ".globl ps2_fiber_asm_switch\n"
        ".hidden ps2_fiber_asm_switch\n"
        ".type ps2_fiber_asm_switch, %function\n"
        "ps2_fiber_asm_switch:\n"
        "  sub sp, sp, #160\n"
        "  stp x19, x20, [sp, #0]\n"
        "  stp x21, x22, [sp, #16]\n"
        "  stp x23, x24, [sp, #32]\n"
        "  stp x25, x26, [sp, #48]\n"
        "  stp x27, x28, [sp, #64]\n"
        "  stp x29, x30, [sp, #80]\n"
        "  stp d8, d9, [sp, #96]\n"
        "  stp d10, d11, [sp, #112]\n"
        "  stp d12, d13, [sp, #128]\n"
        "  stp d14, d15, [sp, #144]\n"
        "  mov x2, sp\n"
        "  str x2, [x0]\n"
        "  mov sp, x1\n"
        "  ldp x19, x20, [sp, #0]\n"
        "  ldp x21, x22, [sp, #16]\n"
        "  ldp x23, x24, [sp, #32]\n"
        "  ldp x25, x26, [sp, #48]\n"
        "  ldp x27, x28, [sp, #64]\n"
        "  ldp x29, x30, [sp, #80]\n"
        "  ldp d8, d9, [sp, #96]\n"
        "  ldp d10, d11, [sp, #112]\n"
        "  ldp d12, d13, [sp, #128]\n"
        "  ldp d14, d15, [sp, #144]\n"
        "  add sp, sp, #160\n"
        "  ret\n"
        ".size ps2_fiber_asm_switch, .-ps2_fiber_asm_switch\n"
        /* first switch to a fiber: x19 holds it (see arm) */
        ".p2align 2\n"
        ".globl ps2_fiber_asm_start\n"
        ".hidden ps2_fiber_asm_start\n"
        ".type ps2_fiber_asm_start, %function\n"
        "ps2_fiber_asm_start:\n"
        "  mov x0, x19\n"
        "  bl ps2_fiber_asm_entry\n"
        "  brk #0\n"
        ".size ps2_fiber_asm_start, .-ps2_fiber_asm_start\n");
#endif

#ifndef PS2_FIBER_ASM
static void trampoline(unsigned hi, unsigned lo) {
    Ps2Fiber* f = (Ps2Fiber*)(uintptr_t)(((uint64_t)hi << 32) | lo);
    after_switch(NULL);
    f->fn(f->arg);
    abort(); /* fn must not return */
}
#endif

#ifdef PS2_FIBER_ASM
void ps2_fiber_asm_entry(Ps2Fiber* f);
__attribute__((visibility("hidden"))) void ps2_fiber_asm_entry(Ps2Fiber* f) {
    after_switch(NULL);
    f->fn(f->arg);
    abort(); /* fn must not return */
}
static void arm(Ps2Fiber* f) {
    /* a frame as ps2_fiber_asm_switch leaves it, at the top of the stack:
     * x19 = the fiber, x29 = 0 (end of the frame chain), x30 = start */
    uintptr_t top = ((uintptr_t)f->bottom + f->size) & ~(uintptr_t)15;
    uint64_t* frame = (uint64_t*)(top - FRAME);
    memset(frame, 0, FRAME);
    frame[0] = (uint64_t)(uintptr_t)f;
    frame[11] = (uint64_t)(uintptr_t)ps2_fiber_asm_start;
    f->sp = frame;
}
#else
static void arm(Ps2Fiber* f) {
    getcontext(&f->uc);
    f->uc.uc_stack.ss_sp = (void*)f->bottom;
    f->uc.uc_stack.ss_size = f->size;
    f->uc.uc_link = NULL;
    uint64_t p = (uint64_t)(uintptr_t)f;
    makecontext(&f->uc, (void (*)(void))trampoline, 2, (unsigned)(p >> 32), (unsigned)p);
}
#endif

Ps2Fiber* ps2_fiber_create(size_t stack_bytes, void (*fn)(void*), void* arg) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    size_t size = (stack_bytes + page - 1) / page * page;
    Ps2Fiber* f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->map_size = size + page;
    f->map = mmap(NULL, f->map_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
    if (f->map == MAP_FAILED) { free(f); return NULL; }
    mprotect(f->map, page, PROT_NONE); /* guard: a host stack overflow faults instead of corrupting memory */
    f->bottom = (char*)f->map + page;
    f->size = size;
    ps2_fiber_reset(f, fn, arg);
    return f;
}

void ps2_fiber_reset(Ps2Fiber* f, void (*fn)(void*), void* arg) {
    f->fn = fn;
    f->arg = arg;
    arm(f);
}

static Ps2Fiber* running;           /* NULL: the main fiber (nothing switched yet) */
static void (*main_fn)(void*);      /* ps2_fiber_on_main: call asked by main_caller */
static void* main_arg;
static Ps2Fiber* main_caller;

static void switch_stacks(Ps2Fiber* from, Ps2Fiber* to, int final) {
#ifdef PS2_FIBER_ASAN
    void* fake = NULL;
    __sanitizer_start_switch_fiber(final ? NULL : &fake, to->bottom, to->size);
#else
    void* fake = NULL;
    (void)final;
#endif
    came_from = from;
    running = to;
#ifdef PS2_FIBER_ASM
    ps2_fiber_asm_switch(&from->sp, to->sp);
#else
    swapcontext(&from->uc, &to->uc);
#endif
    after_switch(fake);
}

void ps2_fiber_switch(Ps2Fiber* from, Ps2Fiber* to, int final) {
    switch_stacks(from, to, final);
    while (from == &main_fiber && main_fn) { /* woken only to make a call for another fiber */
        void (*fn)(void*) = main_fn;
        main_fn = NULL;
        fn(main_arg);
        switch_stacks(&main_fiber, main_caller, 0);
    }
}

void ps2_fiber_on_main(void (*fn)(void*), void* arg) {
    if (!running || running == &main_fiber) { fn(arg); return; }
    main_fn = fn;
    main_arg = arg;
    main_caller = running;
    switch_stacks(running, &main_fiber, 0);
}

void ps2_fiber_destroy(Ps2Fiber* f) {
    if (!f || f == &main_fiber) return;
    munmap(f->map, f->map_size);
    free(f);
}

#endif
