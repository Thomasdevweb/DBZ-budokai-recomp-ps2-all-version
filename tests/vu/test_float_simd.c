/* FR : Test des chemins AVX (DEC-090) et NEON (DEC-164) des calculs flottants VU. */
/* DEC-090: the game module is built with -march=native, so ps2fi_op4 takes
 * its AVX path there, which the ordinary build (baseline x86-64) never
 * compiles. This file is built with -mavx2 and checks that path against the
 * integer reference model (ps2fi_*_ref), lane by lane, bits and flags.
 * Skipped (exit 0, "skipped") on a processor without AVX2.
 * DEC-164: on ARM64 the same check for the NEON path, the ordinary one there. */
#include "runtime/ps2_float.h"

#include <stdio.h>
#include <string.h>

#if defined(PS2FI_NEON)
#define FAST ps2fi_op4_neon
#define NAME "neon"
#elif defined(__AVX__)
#define FAST ps2fi_op4_sse2
#define NAME "avx"
#else
#error "built without AVX or NEON: the test would not check these paths"
#endif

static uint64_t st = 0x2545f4914f6cdd1dull;
static uint32_t rnd(void) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return (uint32_t)st; }

int main(void) {
#if defined(__AVX__) && (defined(__GNUC__) || defined(__clang__))
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("avx2")) { printf("float-avx: skipped (no AVX2)\n"); return 0; }
#endif
    unsigned long long bad = 0, n = 0, fast = 0;
    for (uint32_t i = 0; i < 4000000u; ++i) {
        uint32_t a[4], b[4], r[4], e[4];
        for (unsigned k = 0; k < 4; ++k) {
            a[k] = rnd();
            if ((i & 3u) == 3u && (rnd() & 1u)) a[k] = (a[k] & 0x80ffffffu) | 0x7f000000u; /* exponents 254-255 */
            if ((i & 7u) == 5u) a[k] = (a[k] & 0x807fffffu) | (rnd() % 3u) << 23;          /* near 2^-126 */
            if ((rnd() & 31u) == 0) a[k] &= 0x807fffffu;                                    /* zero / denormal */
            b[k] = rnd();
            if ((i & 3u) == 1u) b[k] = (b[k] & 0x807fffffu) | ((a[k] & 0x7f800000u) ^ (rnd() % 32u) << 23);
            if ((i & 3u) == 2u) b[k] = a[k] ^ (rnd() & 0xffu) ^ (rnd() & 1u) << 31;     /* cancellations */
            if ((rnd() & 31u) == 0) b[k] &= 0x807fffffu;
        }
        for (int op = 0; op < 3; ++op) {
            uint32_t f1 = 0, f2 = 0;
            fast += (unsigned)FAST(r, a, b, op);
            ps2fi_op4(r, a, b, op, &f1);
            for (unsigned k = 0; k < 4; ++k) e[k] = op == 2 ? ps2fi_mul_ref(a[k], b[k], &f2) : ps2fi_addsub_ref(a[k], b[k], op, &f2);
            if (memcmp(r, e, sizeof r) != 0 || f1 != f2) {
                if (bad < 5)
                    printf("FAIL op %d: %08x %08x %08x %08x . %08x %08x %08x %08x -> %08x (want %08x) fl %x/%x\n", op, a[0], a[1], a[2],
                           a[3], b[0], b[1], b[2], b[3], r[0], e[0], f1, f2);
                ++bad;
            }
            ++n;
        }
    }
    /* r may be an operand */
    uint32_t a[4] = {0x3f800000u, 0x40000000u, 0u, 0x80000000u}, b[4] = {0x3f800000u, 0x3f800000u, 0x3f800000u, 0x80000000u}, fl = 0;
    ps2fi_op4(a, a, b, 0, &fl);
    if (a[0] != 0x40000000u || a[1] != 0x40400000u || a[2] != 0x3f800000u || a[3] != 0x80000000u || fl) ++bad;
    printf("float-" NAME ": %llu four-lane operations (%llu on the fast path), %llu failures\n", n, fast, bad);
    return bad != 0;
}
