/* FR : Flottants de l'EE (COP1) reproduits exactement (arrondi vers zéro, pas de dénormaux). */
/* EE FPU (COP1) semantics, implemented with integer arithmetic only.
 *
 * Model (EE Core User's Manual, FPU chapter; see docs/technical/EE_FPU.md):
 *   - single precision only, rounding always toward zero;
 *   - denormal operands are zero; results below the normal range become
 *     a signed zero (U flag);
 *   - no infinities/NaNs: exponent 255 is an ordinary exponent, so values
 *     reach (2 - 2^-23) * 2^128; overflow saturates to +-0x7fffffff (O flag);
 *   - division by zero gives +-max (D flag; 0/0 sets I instead);
 *   - sqrt/rsqrt of a negative operand use |x| (I flag).
 * The result of an operation is the exact result truncated toward zero
 * (as IEEE round-toward-zero on the extended range). Real hardware is
 * reported to differ by 1 ulp in some add/mul cases: not reproduced
 * (unknown rule, ISSUE-018). */
#include "runtime/ps2_float.h"

#define SIGN PS2FI_SIGN
#define MAXV PS2FI_MAXV
typedef Ps2FiUnp Unp;
#define unpack ps2fi_unpack
#define pack ps2fi_pack

uint32_t ps2f_add(uint32_t a, uint32_t b, uint32_t* fl) { return ps2fi_add(a, b, fl); }
uint32_t ps2f_sub(uint32_t a, uint32_t b, uint32_t* fl) { return ps2fi_sub(a, b, fl); }
uint32_t ps2f_mul(uint32_t a, uint32_t b, uint32_t* fl) { return ps2fi_mul(a, b, fl); }

uint32_t ps2f_div(uint32_t a, uint32_t b, uint32_t* fl) {
    Unp x = unpack(a), y = unpack(b);
    uint32_t s = x.s ^ y.s;
    if (!y.m) { *fl |= x.m ? PS2_FCR31_D : PS2_FCR31_I; return s | MAXV; }
    if (!x.m) return s;
    if (x.m >= y.m) return pack(s, x.e - y.e + 127, (x.m << 23) / y.m, fl);
    return pack(s, x.e - y.e + 126, (x.m << 24) / y.m, fl);
}

static uint64_t isqrt64(uint64_t v) { /* floor(sqrt(v)), bit by bit */
    uint64_t r = 0, bit = UINT64_C(1) << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return r;
}
uint32_t ps2f_sqrt(uint32_t a, uint32_t* fl) {
    Unp x = unpack(a);
    if (x.s && x.m) *fl |= PS2_FCR31_I; /* sqrt(|x|) */
    if (!x.m) return 0;                  /* +0, also for -0 (to confirm) */
    int k = x.e - 150;
    uint64_t m = x.m;
    if (k & 1) { m <<= 1; k -= 1; }      /* k even, m in [2^23, 2^25) */
    int j = m < (UINT64_C(1) << 24) ? 12 : 11;
    uint64_t r = isqrt64(m << (2 * j)); /* [2^23, 2^24) */
    return pack(0, 150 + k / 2 - j, r, fl);
}

/* ---- register-level operations ------------------------------------------ */
static void arith_flags(Ps2Ctx* c, uint32_t fl) { /* add/sub/mul family: O and U */
    c->fcr31 &= ~(PS2_FCR31_O | PS2_FCR31_U);
    c->fcr31 |= fl & (PS2_FCR31_O | PS2_FCR31_U);
    if (fl & PS2_FCR31_O) c->fcr31 |= PS2_FCR31_SO;
    if (fl & PS2_FCR31_U) c->fcr31 |= PS2_FCR31_SU;
}
static void div_flags(Ps2Ctx* c, uint32_t fl) { /* div/sqrt/rsqrt: I and D */
    c->fcr31 &= ~(PS2_FCR31_I | PS2_FCR31_D);
    c->fcr31 |= fl & (PS2_FCR31_I | PS2_FCR31_D);
    if (fl & PS2_FCR31_I) c->fcr31 |= PS2_FCR31_SI;
    if (fl & PS2_FCR31_D) c->fcr31 |= PS2_FCR31_SD;
}
#define ARITH(name, expr, dest)                                     \
    void name(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) {      \
        uint32_t fl = 0;                                            \
        (void)d; (void)s; (void)t;                                  \
        uint32_t r = (expr);                                        \
        arith_flags(c, fl);                                         \
        dest = r;                                                   \
    }
ARITH(ps2_add_s, ps2f_add(c->fpr[s], c->fpr[t], &fl), c->fpr[d])
ARITH(ps2_sub_s, ps2f_sub(c->fpr[s], c->fpr[t], &fl), c->fpr[d])
ARITH(ps2_mul_s, ps2f_mul(c->fpr[s], c->fpr[t], &fl), c->fpr[d])
ARITH(ps2_adda_s, ps2f_add(c->fpr[s], c->fpr[t], &fl), c->acc)
ARITH(ps2_suba_s, ps2f_sub(c->fpr[s], c->fpr[t], &fl), c->acc)
ARITH(ps2_mula_s, ps2f_mul(c->fpr[s], c->fpr[t], &fl), c->acc)
/* multiply-accumulate: product truncated, then sum truncated (two roundings, to confirm) */
ARITH(ps2_madd_s, ps2f_add(c->acc, ps2f_mul(c->fpr[s], c->fpr[t], &fl), &fl), c->fpr[d])
ARITH(ps2_msub_s, ps2f_sub(c->acc, ps2f_mul(c->fpr[s], c->fpr[t], &fl), &fl), c->fpr[d])
ARITH(ps2_madda_s, ps2f_add(c->acc, ps2f_mul(c->fpr[s], c->fpr[t], &fl), &fl), c->acc)
ARITH(ps2_msuba_s, ps2f_sub(c->acc, ps2f_mul(c->fpr[s], c->fpr[t], &fl), &fl), c->acc)

void ps2_div_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) {
    uint32_t fl = 0, r = ps2f_div(c->fpr[s], c->fpr[t], &fl);
    div_flags(c, fl);
    c->fpr[d] = r;
}
void ps2_sqrt_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) {
    (void)s;
    uint32_t fl = 0, r = ps2f_sqrt(c->fpr[t], &fl);
    div_flags(c, fl);
    c->fpr[d] = r;
}
void ps2_rsqrt_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) { /* fs / sqrt(|ft|), two roundings (to confirm) */
    uint32_t fl = 0, q = ps2f_sqrt(c->fpr[t], &fl);
    uint32_t r = ps2f_div(c->fpr[s], q, &fl);
    div_flags(c, fl);
    c->fpr[d] = r;
}
void ps2_abs_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) {
    (void)t;
    c->fpr[d] = c->fpr[s] & MAXV;
    c->fcr31 &= ~(PS2_FCR31_O | PS2_FCR31_U);
}
void ps2_neg_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) {
    (void)t;
    c->fpr[d] = c->fpr[s] ^ SIGN;
    c->fcr31 &= ~(PS2_FCR31_O | PS2_FCR31_U);
}
void ps2_mov_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) { (void)t; c->fpr[d] = c->fpr[s]; }

void ps2_cvt_s_w(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) { /* int32 -> float, truncated */
    (void)t;
    uint32_t v = c->fpr[s], sign = v & SIGN, mag = sign ? 0u - v : v, fl = 0;
    if (!mag) { c->fpr[d] = 0; return; }
    int e = 150;
    uint64_t m = mag;
    while (m >= (UINT64_C(1) << 24)) { m >>= 1; ++e; }
    while (m < (UINT64_C(1) << 23)) { m <<= 1; --e; }
    c->fpr[d] = pack(sign, e, m, &fl);
}
void ps2_cvt_w_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) { /* float -> int32, truncated, saturated (to confirm) */
    (void)t;
    Unp x = unpack(c->fpr[s]);
    uint32_t r;
    if (!x.m || x.e < 127) r = 0;
    else if (x.e >= 158) r = x.s ? 0x80000000u : MAXV;
    else {
        uint32_t mag = x.e >= 150 ? (uint32_t)(x.m << (x.e - 150)) : (uint32_t)(x.m >> (150 - x.e));
        r = x.s ? 0u - mag : mag;
    }
    c->fpr[d] = r;
}

/* Ordered comparison key: sign-magnitude to signed integer, denormals = 0. */
int64_t ps2f_key(uint32_t v) { return ps2fi_key(v); }
#define key ps2f_key
void ps2_max_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) {
    c->fpr[d] = key(c->fpr[s]) >= key(c->fpr[t]) ? c->fpr[s] : c->fpr[t];
    c->fcr31 &= ~(PS2_FCR31_O | PS2_FCR31_U);
}
void ps2_min_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) {
    c->fpr[d] = key(c->fpr[s]) <= key(c->fpr[t]) ? c->fpr[s] : c->fpr[t];
    c->fcr31 &= ~(PS2_FCR31_O | PS2_FCR31_U);
}
static void setc(Ps2Ctx* c, int v) { c->fcr31 = v ? (c->fcr31 | PS2_FCR31_C) : (c->fcr31 & ~PS2_FCR31_C); }
void ps2_c_f_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) { (void)d; (void)s; (void)t; setc(c, 0); }
void ps2_c_eq_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) { (void)d; setc(c, key(c->fpr[s]) == key(c->fpr[t])); }
void ps2_c_lt_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) { (void)d; setc(c, key(c->fpr[s]) < key(c->fpr[t])); }
void ps2_c_le_s(Ps2Ctx* c, unsigned d, unsigned s, unsigned t) { (void)d; setc(c, key(c->fpr[s]) <= key(c->fpr[t])); }

/* FCR0: implementation 0x2e, revision (to confirm); FCR31: writable bits only. */
uint32_t ps2_cfc1(Ps2Ctx* c, unsigned fcr) { return fcr == 0 ? 0x2e00u : fcr == 31 ? c->fcr31 : 0; }
void ps2_ctc1(Ps2Ctx* c, unsigned fcr, uint32_t v) {
    const uint32_t writable = PS2_FCR31_C | PS2_FCR31_I | PS2_FCR31_D | PS2_FCR31_O | PS2_FCR31_U | PS2_FCR31_SI |
                              PS2_FCR31_SD | PS2_FCR31_SO | PS2_FCR31_SU;
    if (fcr == 31) c->fcr31 = v & writable;
}
