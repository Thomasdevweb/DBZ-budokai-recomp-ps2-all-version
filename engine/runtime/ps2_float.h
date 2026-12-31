/* EE / VU float core (add, sub, mul, ordering key) as inline functions, so
 * that recompiled VU1 microprograms and VU0 macro code use them without a
 * call per lane (DEC-042, ISSUE-068). Same rules as before, moved here
 * unchanged from ps2_fpu.c, which keeps the exported ps2f_* functions and
 * describes the model (truncation toward zero, no Inf/NaN, denormals as
 * zero, saturation). add / sub / mul take an exact host-double path when
 * it gives the same bits (DEC-058); *_ref is the integer model. */
#ifndef PS2_FLOAT_H
#define PS2_FLOAT_H

#include "runtime/ps2_runtime.h"

#include <string.h>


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

/* Reference model of add / sub: integer arithmetic, any operands. */
static inline uint32_t ps2fi_addsub_ref(uint32_t a, uint32_t b, int negate_b, uint32_t* fl) {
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
/* Reference model of mul: integer arithmetic, any operands. */
static inline uint32_t ps2fi_mul_ref(uint32_t a, uint32_t b, uint32_t* fl) {
    Ps2FiUnp x = ps2fi_unpack(a), y = ps2fi_unpack(b);
    uint32_t s = x.s ^ y.s;
    if (!x.m || !y.m) return s;
    uint64_t p = x.m * y.m; /* [2^46, 2^48) */
    if (p >= UINT64_C(1) << 47) return ps2fi_pack(s, x.e + y.e - 126, p >> 24, fl);
    return ps2fi_pack(s, x.e + y.e - 127, p >> 23, fl);
}

/* Fast path (DEC-058). The model's result is the exact result truncated
 * toward zero (ps2_fpu.c). A normal PS2 value (exponent 1..255, 24-bit
 * mantissa) is an exact host double, whatever the exponent (255 included:
 * the double range is far wider). The product of two of them (48 bits) is
 * exact in a double, and so is the sum when the exponents differ by 24 or
 * less (at most 49 bits): no host rounding happens, whatever the host
 * rounding mode or precision (x87 included). The exact double is then
 * truncated to 24 bits and to the PS2 range, as the model packs it. Zero and
 * denormal operands, and exponents further apart (sticky bits), take the
 * reference model. Checked against the reference on 1.2 billion operand
 * pairs (random, close exponents, cancellations, exponent 255, overflow) and
 * by the unit test, without one difference. */
static inline double ps2fi_to_double(uint32_t x) { /* x normal: e in 1..255 */
    uint64_t b = (uint64_t)(x & PS2FI_SIGN) << 32 | (uint64_t)(((x >> 23) & 0xffu) + 896u) << 52 |
                 (uint64_t)(x & 0x7fffffu) << 29;
    double d;
    memcpy(&d, &b, sizeof d);
    return d;
}
/* d: exact non-zero result of normal operands (never a host denormal) */
static inline uint32_t ps2fi_from_double(double d, uint32_t* fl) {
    uint64_t b;
    memcpy(&b, &d, sizeof b);
    uint32_t s = (uint32_t)(b >> 32) & PS2FI_SIGN;
    int e = (int)((b >> 52) & 0x7ffu) - 896;
    if (e > 255) { *fl |= PS2_FCR31_O; return s | PS2FI_MAXV; }
    if (e < 1) { *fl |= PS2_FCR31_U; return s; }
    return s | (uint32_t)e << 23 | ((uint32_t)(b >> 29) & 0x7fffffu);
}
static inline uint32_t ps2fi_addsub(uint32_t a, uint32_t b, int negate_b, uint32_t* fl) {
    uint32_t ea = (a >> 23) & 0xffu, eb = (b >> 23) & 0xffu;
    if (ea && eb && ea - eb + 24u <= 48u) {
        double r = negate_b ? ps2fi_to_double(a) - ps2fi_to_double(b) : ps2fi_to_double(a) + ps2fi_to_double(b);
        if (r == 0) return 0; /* exact cancellation: +0 */
        return ps2fi_from_double(r, fl);
    }
    return ps2fi_addsub_ref(a, b, negate_b, fl);
}
static inline uint32_t ps2fi_mul(uint32_t a, uint32_t b, uint32_t* fl) {
    if (!((a >> 23) & 0xffu) || !((b >> 23) & 0xffu)) return (a ^ b) & PS2FI_SIGN; /* zero or denormal */
    return ps2fi_from_double(ps2fi_to_double(a) * ps2fi_to_double(b), fl);
}

static inline uint32_t ps2fi_add(uint32_t a, uint32_t b, uint32_t* fl) { return ps2fi_addsub(a, b, 0, fl); }
static inline uint32_t ps2fi_sub(uint32_t a, uint32_t b, uint32_t* fl) { return ps2fi_addsub(a, b, 1, fl); }

/* Four lanes at once (VU vector operations, DEC-058): r = a + b (op 0),
 * a - b (op 1) or a * b (op 2), the same bits and flags as four calls of
 * the functions above. r may be a or b. With SSE2 (every x86-64 host): a PS2
 * value of exponent 1..254 is the IEEE single of the same value, and zero or
 * denormal operands are made signed zeros; the four results are computed
 * exactly in double (as above), truncated toward zero to 24 bits by clearing
 * the 29 low mantissa bits, and converted back to single, which is then
 * exact. When one lane needs more (an operand of exponent 255, exponents
 * more than 24 apart in an add, a result of 2^128 or more, or a non-zero one
 * below 2^-126, which are the only cases that set a flag), all four lanes
 * take the scalar functions. Checked against the reference model on 1.2
 * billion lane operations without a difference (and by the unit test). */
#if defined(__GNUC__) || defined(__clang__)
#define PS2FI_ALWAYS_INLINE static inline __attribute__((always_inline))
#define PS2FI_NOINLINE static __attribute__((noinline, unused))
#else
#define PS2FI_ALWAYS_INLINE static inline
#define PS2FI_NOINLINE static
#endif
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define PS2FI_SSE2 1
#include <emmintrin.h>
#ifdef __AVX__
#include <immintrin.h>
#endif
PS2FI_ALWAYS_INLINE int ps2fi_op4_sse2(uint32_t r[4], const uint32_t a[4], const uint32_t b[4], int op) {
    const __m128i expm = _mm_set1_epi32(0x7f800000), sign = _mm_set1_epi32((int)0x80000000u), zero = _mm_setzero_si128();
    __m128i va = _mm_loadu_si128((const __m128i*)a), vb = _mm_loadu_si128((const __m128i*)b);
    __m128i ea = _mm_and_si128(va, expm), eb = _mm_and_si128(vb, expm);
    __m128i za = _mm_cmpeq_epi32(ea, zero), zb = _mm_cmpeq_epi32(eb, zero);
    __m128i bad = _mm_or_si128(_mm_cmpeq_epi32(ea, expm), _mm_cmpeq_epi32(eb, expm)); /* exponent 255 */
    if (op != 2) { /* both non-zero and exponents more than 24 apart: the double sum would round */
        __m128i d = _mm_sub_epi32(_mm_srli_epi32(ea, 23), _mm_srli_epi32(eb, 23));
        __m128i far = _mm_or_si128(_mm_cmpgt_epi32(d, _mm_set1_epi32(24)), _mm_cmplt_epi32(d, _mm_set1_epi32(-24)));
        bad = _mm_or_si128(bad, _mm_andnot_si128(_mm_or_si128(za, zb), far));
    }
    va = _mm_or_si128(_mm_and_si128(za, _mm_and_si128(va, sign)), _mm_andnot_si128(za, va)); /* denormal: signed zero */
    vb = _mm_or_si128(_mm_and_si128(zb, _mm_and_si128(vb, sign)), _mm_andnot_si128(zb, vb));
    if (op == 1) vb = _mm_xor_si128(vb, sign);
    __m128 fa = _mm_castsi128_ps(va), fb = _mm_castsi128_ps(vb);
#ifdef __AVX__
    /* AVX (game module built for the host CPU, DEC-090): the four lanes in
     * one 256-bit double register, same operations as below. */
    __m256d da = _mm256_cvtps_pd(fa), db = _mm256_cvtps_pd(fb);
    __m256d rr = op == 2 ? _mm256_mul_pd(da, db) : _mm256_add_pd(da, db);
    rr = _mm256_and_pd(rr, _mm256_castsi256_pd(_mm256_set1_epi64x((long long)0xffffffffe0000000ull)));
    __m256d m = _mm256_and_pd(rr, _mm256_castsi256_pd(_mm256_set1_epi64x(0x7fffffffffffffffll)));
    __m256d o = _mm256_or_pd(_mm256_cmp_pd(m, _mm256_castsi256_pd(_mm256_set1_epi64x(0x47f0000000000000ll)), _CMP_GE_OQ),
                             _mm256_and_pd(_mm256_cmp_pd(m, _mm256_castsi256_pd(_mm256_set1_epi64x(0x3810000000000000ll)), _CMP_LT_OQ),
                                           _mm256_cmp_pd(m, _mm256_setzero_pd(), _CMP_NEQ_OQ)));
    if (_mm_movemask_epi8(bad) | _mm256_movemask_pd(o)) return 0;
    _mm_storeu_si128((__m128i*)r, _mm_castps_si128(_mm256_cvtpd_ps(rr)));
    return 1;
#else
    __m128d alo = _mm_cvtps_pd(fa), ahi = _mm_cvtps_pd(_mm_movehl_ps(fa, fa));
    __m128d blo = _mm_cvtps_pd(fb), bhi = _mm_cvtps_pd(_mm_movehl_ps(fb, fb));
    __m128d rlo, rhi;
    if (op == 2) { rlo = _mm_mul_pd(alo, blo); rhi = _mm_mul_pd(ahi, bhi); }
    else { rlo = _mm_add_pd(alo, blo); rhi = _mm_add_pd(ahi, bhi); }
    const __m128d trunc = _mm_castsi128_pd(_mm_set1_epi64x((long long)0xffffffffe0000000ull));
    const __m128d absm = _mm_castsi128_pd(_mm_set1_epi64x(0x7fffffffffffffffll));
    const __m128d hi = _mm_castsi128_pd(_mm_set1_epi64x(0x47f0000000000000ll)); /* 2^128 */
    const __m128d lo = _mm_castsi128_pd(_mm_set1_epi64x(0x3810000000000000ll)); /* 2^-126 */
    rlo = _mm_and_pd(rlo, trunc);
    rhi = _mm_and_pd(rhi, trunc);
    __m128d mlo = _mm_and_pd(rlo, absm), mhi = _mm_and_pd(rhi, absm);
    __m128d olo = _mm_or_pd(_mm_cmpge_pd(mlo, hi), _mm_and_pd(_mm_cmplt_pd(mlo, lo), _mm_cmpneq_pd(mlo, _mm_setzero_pd())));
    __m128d ohi = _mm_or_pd(_mm_cmpge_pd(mhi, hi), _mm_and_pd(_mm_cmplt_pd(mhi, lo), _mm_cmpneq_pd(mhi, _mm_setzero_pd())));
    if (_mm_movemask_epi8(bad) | _mm_movemask_pd(olo) | _mm_movemask_pd(ohi)) return 0;
    _mm_storeu_si128((__m128i*)r, _mm_castps_si128(_mm_movelh_ps(_mm_cvtpd_ps(rlo), _mm_cvtpd_ps(rhi))));
    return 1;
#endif
}
#endif
#if !defined(PS2FI_SSE2) && defined(__aarch64__) && !defined(__AARCH64EB__)
/* ARM64 (phones; every ARMv8-A processor has these instructions): the same
 * operations and the same rejected cases as the SSE2 version (DEC-164). */
#define PS2FI_NEON 1
#include <arm_neon.h>
PS2FI_ALWAYS_INLINE int ps2fi_op4_neon(uint32_t r[4], const uint32_t a[4], const uint32_t b[4], int op) {
    const uint32x4_t expm = vdupq_n_u32(0x7f800000u), sign = vdupq_n_u32(PS2FI_SIGN);
    uint32x4_t va = vld1q_u32(a), vb = vld1q_u32(b);
    const uint32x4_t ea = vandq_u32(va, expm), eb = vandq_u32(vb, expm);
    const uint32x4_t za = vceqzq_u32(ea), zb = vceqzq_u32(eb);
    uint32x4_t bad = vorrq_u32(vceqq_u32(ea, expm), vceqq_u32(eb, expm)); /* exponent 255 */
    if (op != 2) /* both non-zero and exponents more than 24 apart: the double sum would round */
        bad = vorrq_u32(bad, vbicq_u32(vcgtq_u32(vabdq_u32(ea, eb), vdupq_n_u32(24u << 23)), vorrq_u32(za, zb)));
    va = vbicq_u32(va, vbicq_u32(za, sign)); /* denormal: signed zero */
    vb = vbicq_u32(vb, vbicq_u32(zb, sign));
    if (op == 1) vb = veorq_u32(vb, sign);
    const float32x4_t fa = vreinterpretq_f32_u32(va), fb = vreinterpretq_f32_u32(vb);
    const float64x2_t alo = vcvt_f64_f32(vget_low_f32(fa)), ahi = vcvt_high_f64_f32(fa);
    const float64x2_t blo = vcvt_f64_f32(vget_low_f32(fb)), bhi = vcvt_high_f64_f32(fb);
    const float64x2_t slo = op == 2 ? vmulq_f64(alo, blo) : vaddq_f64(alo, blo);
    const float64x2_t shi = op == 2 ? vmulq_f64(ahi, bhi) : vaddq_f64(ahi, bhi);
    const uint64x2_t trunc = vdupq_n_u64(0xffffffffe0000000u), absm = vdupq_n_u64(0x7fffffffffffffffu);
    const uint64x2_t rlo = vandq_u64(vreinterpretq_u64_f64(slo), trunc), rhi = vandq_u64(vreinterpretq_u64_f64(shi), trunc);
    /* out of range unless 0 or 2^-126 <= |r| < 2^128 (below: the difference wraps) */
    const uint64x2_t lo = vdupq_n_u64(0x3810000000000000u), span = vdupq_n_u64(0x47f0000000000000u - 0x3810000000000000u);
    const uint64x2_t mlo = vandq_u64(rlo, absm), mhi = vandq_u64(rhi, absm);
    const uint64x2_t olo = vbicq_u64(vcgeq_u64(vsubq_u64(mlo, lo), span), vceqzq_u64(mlo));
    const uint64x2_t ohi = vbicq_u64(vcgeq_u64(vsubq_u64(mhi, lo), span), vceqzq_u64(mhi));
    const uint32x4_t out = vcombine_u32(vmovn_u64(olo), vmovn_u64(ohi));
    if (vmaxvq_u32(vorrq_u32(bad, out))) return 0;
    vst1q_u32(r, vreinterpretq_u32_f32(vcvt_high_f32_f64(vcvt_f32_f64(vreinterpretq_f64_u64(rlo)), vreinterpretq_f64_u64(rhi))));
    return 1;
}
#endif
/* Rare lanes (flags, exponent 255, far exponents): out of line, so that the
 * fast path above is inlined at every VU instruction with op constant
 * (DEC-090). */
PS2FI_NOINLINE void ps2fi_op4_slow(uint32_t r[4], const uint32_t a[4], const uint32_t b[4], int op, uint32_t* fl) {
    for (unsigned k = 0; k < 4; ++k) r[k] = op == 2 ? ps2fi_mul(a[k], b[k], fl) : ps2fi_addsub(a[k], b[k], op, fl);
}
PS2FI_ALWAYS_INLINE void ps2fi_op4(uint32_t r[4], const uint32_t a[4], const uint32_t b[4], int op, uint32_t* fl) {
#ifdef PS2FI_SSE2
    if (ps2fi_op4_sse2(r, a, b, op)) return;
#elif defined(PS2FI_NEON)
    if (ps2fi_op4_neon(r, a, b, op)) return;
#endif
    ps2fi_op4_slow(r, a, b, op, fl);
}

/* Ordered comparison key: sign-magnitude to signed integer, denormals = 0. */
static inline int64_t ps2fi_key(uint32_t v) {
    Ps2FiUnp x = ps2fi_unpack(v);
    int64_t k = x.m ? (int64_t)(v & PS2FI_MAXV) : 0;
    return x.s ? -k : k;
}

#endif
