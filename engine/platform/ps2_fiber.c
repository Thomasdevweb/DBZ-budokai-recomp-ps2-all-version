#if !defined(__linux__)
#error "ps2_fiber.c: only the POSIX ucontext implementation exists (Linux); Windows Fibers not written yet"
#endif
#define _GNU_SOURCE
#include "platform/ps2_fiber.h"

#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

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
    ucontext_t uc;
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

static void trampoline(unsigned hi, unsigned lo) {
    Ps2Fiber* f = (Ps2Fiber*)(uintptr_t)(((uint64_t)hi << 32) | lo);
    after_switch(NULL);
    f->fn(f->arg);
    abort(); /* fn must not return */
}

static void arm(Ps2Fiber* f) {
    getcontext(&f->uc);
    f->uc.uc_stack.ss_sp = (void*)f->bottom;
    f->uc.uc_stack.ss_size = f->size;
    f->uc.uc_link = NULL;
    uint64_t p = (uint64_t)(uintptr_t)f;
    makecontext(&f->uc, (void (*)(void))trampoline, 2, (unsigned)(p >> 32), (unsigned)p);
}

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

void ps2_fiber_switch(Ps2Fiber* from, Ps2Fiber* to, int final) {
#ifdef PS2_FIBER_ASAN
    void* fake = NULL;
    __sanitizer_start_switch_fiber(final ? NULL : &fake, to->bottom, to->size);
#else
    void* fake = NULL;
    (void)final;
#endif
    came_from = from;
    swapcontext(&from->uc, &to->uc);
    after_switch(fake);
}

void ps2_fiber_destroy(Ps2Fiber* f) {
    if (!f || f == &main_fiber) return;
    munmap(f->map, f->map_size);
    free(f);
}
