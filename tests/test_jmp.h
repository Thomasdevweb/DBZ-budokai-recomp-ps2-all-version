/* Long jumps of the tests' fault handlers (a faulting call is left by a
 * jump back to the test).
 *
 * MinGW-w64 x86-64: setjmp / longjmp of the C library unwind the stack
 * through SEH (RtlUnwindEx), which crashed at random with GCC 16 (MSYS2
 * UCRT64): iop-cri failed one run in three (2026-12-11). The runner had the
 * same problem (ps2_runner.c, RUNNER_SETJMP). The GCC builtins only restore
 * the registers: enough, the jump always goes back to a caller's frame that
 * is still live. TEST_LONGJMP always makes TEST_SETJMP return 1. */
#ifndef PS2_TEST_JMP_H
#define PS2_TEST_JMP_H

#if defined(_WIN32) && defined(__GNUC__)
typedef void* test_jmp_buf[5];
#define TEST_SETJMP(b) __builtin_setjmp(b)
#define TEST_LONGJMP(b) __builtin_longjmp(b, 1)
#else
#include <setjmp.h>
typedef jmp_buf test_jmp_buf;
#define TEST_SETJMP(b) setjmp(b)
#define TEST_LONGJMP(b) longjmp(b, 1)
#endif

#endif
