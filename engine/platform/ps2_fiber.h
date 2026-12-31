/* Fibers: one native stack per guest thread (DEC-018).
 *
 * Recompiled guest functions are ordinary C functions, so a guest thread
 * that blocks in the middle of a call chain (WaitSema deep inside the game)
 * must keep its native frames somewhere: each guest thread runs on its own
 * host stack, and the kernel switches stacks explicitly. Nothing runs in
 * parallel: exactly one fiber executes at a time, on the calling host
 * thread, and switches happen only where the kernel decides (cooperative).
 *
 * Implementation: POSIX ucontext (Linux, tested); Windows Fibers API
 * (built and tested by the CI only, DEC-055).
 * Under AddressSanitizer the stack switches are announced to ASan. */
#ifndef PS2_FIBER_H
#define PS2_FIBER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2Fiber Ps2Fiber;

/* The calling host thread, as a fiber (created on first use; never freed). */
Ps2Fiber* ps2_fiber_self_main(void);
/* A fiber that will run fn(arg) on its own stack of stack_bytes (rounded
 * up to pages, plus one guard page) the first time it is switched to.
 * fn must never return: it switches away for good instead. NULL on failure. */
Ps2Fiber* ps2_fiber_create(size_t stack_bytes, void (*fn)(void*), void* arg);
/* Re-arms a fiber that will not be resumed any more (its stack is reused):
 * the next switch to it starts fn(arg) from the beginning. */
void ps2_fiber_reset(Ps2Fiber* f, void (*fn)(void*), void* arg);
/* Saves the current execution into `from` (which must be the running
 * fiber) and continues `to`. Returns when something switches back to
 * `from`. final != 0: `from` will never be resumed (only reset). */
void ps2_fiber_switch(Ps2Fiber* from, Ps2Fiber* to, int final);
void ps2_fiber_destroy(Ps2Fiber* f);
/* Runs fn(arg) on the host thread's own stack, then comes back to the
 * running fiber (called from the main fiber: a plain call). For host code
 * that must see the thread's real stack: Android's Java VM takes any other
 * stack for an overflow (StackOverflowError on each JNI call, DEC-162).
 * fn must return normally and must not switch fibers. Windows: a plain call. */
void ps2_fiber_on_main(void (*fn)(void*), void* arg);

#ifdef __cplusplus
}
#endif
#endif
