/* EE / VU float core (add, sub, mul, ordering key) as inline functions, so
 * that recompiled VU1 microprograms and VU0 macro code use them without a
 * call per lane (DEC-042, ISSUE-068). Same rules as before, moved here
 * unchanged from ps2_fpu.c, which keeps the exported ps2f_* functions and
 * describes the model (truncation toward zero, no Inf/NaN, denormals as
 * zero, saturation). */
#ifndef PS2_FLOAT_H
#define PS2_FLOAT_H

#include "runtime/ps2_runtime.h"


#define PS2FI_SIGN 0x80000000u
#define PS2FI_MAXV 0x7fffffffu

typedef struct { uint32_t s; int e; uint64_t m; } Ps2FiUnp; /* value = m * 2^(e - 150); m = 0 means zero */

static inline Ps2FiUnp ps2fi_unpack(uint32_t x) {
    Ps2FiUnp u;
    u.s = x & PS2FI_SIGN;
    u.e = (int)((x >> 23) & 0xff);
    u.m = u.e ? (uint64_t)((x & 0x7fffffu) | 0x800000u) : 0; /* denormal = zero */
    return u;
}
/* m normalised to [2^23, 2^24); e is the biased exponent */
static inline uint32_t ps2fi_pack(uint32_t s, int e, uint64_t m, uint32_t* fl) {
    if (e > 255) { *fl |= PS2_FCR31_O; return s | PS2FI_MAXV; }
    if (e < 1) { *fl |= PS2_FCR31_U; return s; }
    return s | (uint32_t)e << 23 | ((uint32_t)m & 0x7fffffu);
}

static inline uint32_t ps2fi_addsub(uint32_t a, uint32_t b, int negate_b, uint32_t* fl) {
    Ps2FiUnp x = ps2fi_unpack(a), y = ps2fi_unpack(b);
    if (negate_b) y.s ^= PS2FI_SIGN;
    if (y.m == 0 && x.m == 0) return (x.s & y.s); /* -0 only for -0 + -0 (round toward zero) */
    if (y.m == 0) return a;               /* x + 0 = x exactly */
    if (x.m == 0) return y.s | (b & PS2FI_MAXV); /* 0 + y = y (sign flipped for subtraction) */
    if (y.e > x.e || (y.e == x.e && y.m > x.m)) { Ps2FiUnp t = x; x = y; y = t; } /* |x| >= |y| */
    int d = x.e - y.e;
    uint64_t mx = x.m << 32, my = y.m << 32; /* 32 guard bits */
    if (d >= 60) my = 1;                      /* sticky only */
    else if (d) { uint64_t lost = my & ((UINT64_C(1) << d) - 1); my = (my >> d) | (lost != 0); }
    uint64_t m;
    int e = x.e;
    if (x.s == y.s) m = mx + my;
    else m = mx - my;
    if (m == 0) return 0; /* exact cancellation: +0 */
    if (m >= UINT64_C(1) << 56) { m = (m >> 1) | (m & 1); ++e; }
    while (m < UINT64_C(1) << 55) { m <<= 1; --e; }
    return ps2fi_pack(x.s, e, m >> 32, fl);
}
static inline uint32_t ps2fi_mul(uint32_t a, uint32_t b, uint32_t* fl) {
    Ps2FiUnp x = ps2fi_unpack(a), y = ps2fi_unpack(b);
    uint32_t s = x.s ^ y.s;
    if (!x.m || !y.m) return s;
    uint64_t p = x.m * y.m; /* [2^46, 2^48) */
    if (p >= UINT64_C(1) << 47) return ps2fi_pack(s, x.e + y.e - 126, p >> 24, fl);
    return ps2fi_pack(s, x.e + y.e - 127, p >> 23, fl);
}

static inline uint32_t ps2fi_add(uint32_t a, uint32_t b, uint32_t* fl) { return ps2fi_addsub(a, b, 0, fl); }
static inline uint32_t ps2fi_sub(uint32_t a, uint32_t b, uint32_t* fl) { return ps2fi_addsub(a, b, 1, fl); }

/* Ordered comparison key: sign-magnitude to signed integer, denormals = 0. */
static inline int64_t ps2fi_key(uint32_t v) {
    Ps2FiUnp x = ps2fi_unpack(v);
    int64_t k = x.m ? (int64_t)(v & PS2FI_MAXV) : 0;
    return x.s ? -k : k;
}

#endif
