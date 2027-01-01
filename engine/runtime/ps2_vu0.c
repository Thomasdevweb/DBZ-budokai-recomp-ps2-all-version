/* FR : Instructions VU0 en mode macro (COP2). */
/* VU0 macro mode (COP2) for recompiled EE code. Each instruction becomes one
 * call with constant register numbers chosen at recompilation; no VU code is
 * decoded or executed here (VU0/VU1 microprograms are not supported).
 * Arithmetic reuses the EE FPU core (ps2_fpu.c); see docs/technical/VU0_MACRO.md. */
#include "runtime/ps2_float.h"

#define ONE 0x3f800000u

static uint32_t vget(const Ps2Ctx* c, unsigned r, unsigned lane) {
    if (r == 0) return lane == 3 ? ONE : 0;
    return c->vf[r][lane];
}
static int on(unsigned dest, unsigned lane) { return (dest >> (3u - lane)) & 1u; }
/* All lanes are computed before any is written (fd may alias fs/ft). */
static void vput(Ps2Ctx* c, unsigned r, unsigned dest, const uint32_t v[4]) {
    if (r == 0) return;
    for (unsigned i = 0; i < 4; ++i)
        if (on(dest, i)) c->vf[r][i] = v[i];
}
static void accput(Ps2Ctx* c, unsigned dest, const uint32_t v[4]) {
    for (unsigned i = 0; i < 4; ++i)
        if (on(dest, i)) c->vacc[i] = v[i];
}
static uint32_t opnd(const Ps2Ctx* c, unsigned ft, unsigned sel, unsigned lane) {
    if (sel == PS2_VSEL_Q) return c->vq;
    return vget(c, ft, sel == PS2_VSEL_VEC ? lane : sel);
}

/* a = fs lane, b = ft operand, x = ACC lane */
#define LANES(expr)                                                                \
    uint32_t r[4], fl = 0;                                                         \
    for (unsigned i = 0; i < 4; ++i) {                                             \
        uint32_t a = vget(c, fs, i), b = opnd(c, ft, sel, i), x = c->vacc[i];      \
        (void)x; (void)fl;                                                         \
        r[i] = (expr);                                                             \
    }
#define VFD(name, expr) \
    void name(Ps2Ctx* c, unsigned dest, unsigned fd, unsigned fs, unsigned ft, unsigned sel) { LANES(expr) vput(c, fd, dest, r); }
#define VACC(name, expr) \
    void name(Ps2Ctx* c, unsigned dest, unsigned fs, unsigned ft, unsigned sel) { LANES(expr) accput(c, dest, r); }

/* add / sub / mul and the multiply-adds: four lanes at once (ps2fi_op4,
 * DEC-058), same bits as lane by lane. op: 0 add, 1 sub, 2 mul, 3 madd,
 * 4 msub; multiply-add: product truncated, then sum truncated (two
 * roundings, to confirm). */
static void arith4(Ps2Ctx* c, uint32_t r[4], int op, unsigned fs, unsigned ft, unsigned sel) {
    uint32_t a[4], b[4], fl = 0;
    for (unsigned i = 0; i < 4; ++i) { a[i] = vget(c, fs, i); b[i] = opnd(c, ft, sel, i); }
    if (op < 3) { ps2fi_op4(r, a, b, op, &fl); return; }
    ps2fi_op4(a, a, b, 2, &fl);
    ps2fi_op4(r, c->vacc, a, op - 3, &fl);
}
#define VFD4(name, op) \
    void name(Ps2Ctx* c, unsigned dest, unsigned fd, unsigned fs, unsigned ft, unsigned sel) { uint32_t r[4]; arith4(c, r, op, fs, ft, sel); vput(c, fd, dest, r); }
#define VACC4(name, op) \
    void name(Ps2Ctx* c, unsigned dest, unsigned fs, unsigned ft, unsigned sel) { uint32_t r[4]; arith4(c, r, op, fs, ft, sel); accput(c, dest, r); }

VFD4(ps2_vadd, 0)
VFD4(ps2_vsub, 1)
VFD4(ps2_vmul, 2)
VFD4(ps2_vmadd, 3)
VFD4(ps2_vmsub, 4)
VFD(ps2_vmax, ps2fi_key(a) >= ps2fi_key(b) ? a : b)
VFD(ps2_vmini, ps2fi_key(a) <= ps2fi_key(b) ? a : b)
VACC4(ps2_vadda, 0)
VACC4(ps2_vsuba, 1)
VACC4(ps2_vmula, 2)
VACC4(ps2_vmadda, 3)
VACC4(ps2_vmsuba, 4)

/* Outer product halves: lane i uses fs[(i+1)%3] * ft[(i+2)%3]. */
void ps2_vopmula(Ps2Ctx* c, unsigned fs, unsigned ft) {
    uint32_t r[4] = {0, 0, 0, 0}, fl = 0;
    for (unsigned i = 0; i < 3; ++i) r[i] = ps2fi_mul(vget(c, fs, (i + 1) % 3), vget(c, ft, (i + 2) % 3), &fl);
    accput(c, 0xe, r);
}
void ps2_vopmsub(Ps2Ctx* c, unsigned fd, unsigned fs, unsigned ft) {
    uint32_t r[4] = {0, 0, 0, 0}, fl = 0;
    for (unsigned i = 0; i < 3; ++i)
        r[i] = ps2fi_sub(c->vacc[i], ps2fi_mul(vget(c, fs, (i + 1) % 3), vget(c, ft, (i + 2) % 3), &fl), &fl);
    vput(c, fd, 0xe, r);
}
void ps2_vmove(Ps2Ctx* c, unsigned dest, unsigned ft, unsigned fs) {
    uint32_t r[4];
    for (unsigned i = 0; i < 4; ++i) r[i] = vget(c, fs, i);
    vput(c, ft, dest, r);
}
uint32_t ps2f_ftoi(uint32_t a, unsigned shift); /* ps2_vu1.c: the same conversion */
void ps2_vftoi0(Ps2Ctx* c, unsigned dest, unsigned ft, unsigned fs) {
    uint32_t r[4];
    for (unsigned i = 0; i < 4; ++i) r[i] = ps2f_ftoi(vget(c, fs, i), 0);
    vput(c, ft, dest, r);
}
void ps2_vmr32(Ps2Ctx* c, unsigned dest, unsigned ft, unsigned fs) {
    uint32_t r[4];
    for (unsigned i = 0; i < 4; ++i) r[i] = vget(c, fs, (i + 1) & 3);
    vput(c, ft, dest, r);
}
/* Q results are available immediately: vwaitq has no native effect (to confirm:
 * code reading Q before vwaitq without an interlock would differ). */
void ps2_vdiv(Ps2Ctx* c, unsigned fs, unsigned fsf, unsigned ft, unsigned ftf) {
    uint32_t fl = 0;
    c->vq = ps2f_div(vget(c, fs, fsf), vget(c, ft, ftf), &fl);
}
void ps2_vsqrt(Ps2Ctx* c, unsigned ft, unsigned ftf) {
    uint32_t fl = 0;
    c->vq = ps2f_sqrt(vget(c, ft, ftf), &fl);
}
void ps2_vrsqrt(Ps2Ctx* c, unsigned fs, unsigned fsf, unsigned ft, unsigned ftf) {
    uint32_t fl = 0, q = ps2f_sqrt(vget(c, ft, ftf), &fl);
    c->vq = ps2f_div(vget(c, fs, fsf), q, &fl);
}

void ps2_qmtc2(Ps2Ctx* c, unsigned vf, const uint64_t* g) {
    uint32_t r[4] = {(uint32_t)g[0], (uint32_t)(g[0] >> 32), (uint32_t)g[1], (uint32_t)(g[1] >> 32)};
    vput(c, vf, 0xf, r);
}
void ps2_qmfc2(Ps2Ctx* c, uint64_t* g, unsigned vf) {
    uint64_t lo = (uint64_t)vget(c, vf, 1) << 32 | vget(c, vf, 0), hi = (uint64_t)vget(c, vf, 3) << 32 | vget(c, vf, 2);
    g[0] = lo;
    g[1] = hi;
}
void ps2_lqc2(Ps2Ctx* c, uint32_t a, unsigned vf, uint32_t pc) {
    uint8_t* p = ps2_mem(c, a, 16, pc);
    uint32_t r[4];
    for (unsigned i = 0; i < 4; ++i)
        r[i] = (uint32_t)p[4 * i] | (uint32_t)p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16 | (uint32_t)p[4 * i + 3] << 24;
    vput(c, vf, 0xf, r);
}
void ps2_sqc2(Ps2Ctx* c, uint32_t a, unsigned vf, uint32_t pc) {
    uint32_t r[4];
    for (unsigned i = 0; i < 4; ++i) r[i] = vget(c, vf, i);
    uint8_t* p = ps2_mem(c, a, 16, pc);
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned k = 0; k < 4; ++k) p[4 * i + k] = (uint8_t)(r[i] >> (8 * k));
}

uint32_t ps2_cfc2(Ps2Ctx* c, unsigned reg, uint32_t pc, uint32_t word) {
    uint32_t v = 0;
    if (!c->cop2_ctrl || !c->cop2_ctrl(c, reg, 0, &v)) ps2_fault(c, PS2_FAULT_UNSUPPORTED, pc, word);
    return v;
}
void ps2_ctc2(Ps2Ctx* c, unsigned reg, uint32_t v, uint32_t pc, uint32_t word) {
    if (!c->cop2_ctrl || !c->cop2_ctrl(c, reg, 1, &v)) ps2_fault(c, PS2_FAULT_UNSUPPORTED, pc, word);
}
