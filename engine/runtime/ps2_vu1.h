/* VU1 state and the operations used by recompiled VU1 microprograms
 * (phase 5, milestone 5.4, DEC-017).
 *
 * Microprograms are recompiled ahead of time by ps2-vurecomp into C
 * functions (one per code image found in the executable). Nothing here
 * decodes or interprets VU instructions: ps2_vu1_start() only selects the
 * precompiled function whose code bytes equal the micro memory, and the
 * inline helpers below are the semantics the recompiler emits calls to.
 *
 * Model (docs/technical/VU1_PHASE5.md):
 *   - arithmetic: the EE/VU0 float core (ps2_fpu.c): truncation, no
 *     Inf/NaN, saturation, denormals as zero; MAC and status flags are not
 *     computed (instructions reading them are rejected at recompilation);
 *   - a pair: upper and lower read the state before the pair; the lower
 *     result is written first, then the upper one;
 *   - Q (DIV/SQRT 7 cycles, RSQRT 13) and the clipping flags (4 cycles)
 *     become visible after their latency, measured on the cycle counter
 *     the generated code advances by a cost fixed at recompilation;
 *   - the program runs to its end (E bit) synchronously; XGKICK sends the
 *     GIF packet immediately (PATH1). */
#ifndef PS2_VU1_H
#define PS2_VU1_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "runtime/ps2_float.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_VU1_MEM 16384u   /* data memory, bytes (1024 quadwords) */
#define PS2_VU1_CODE 16384u  /* micro memory, bytes (2048 instructions) */
#define PS2_VU_CLIP_QUEUE 8u

enum {
    PS2_VUU_NO_IMAGE = 0, /* MSCAL with micro memory matching no recompiled image (not run) */
    PS2_VUU_INSN,         /* instruction rejected at recompilation reached (program stopped) */
    PS2_VUU_PC,           /* jump outside the image (program stopped) */
    PS2_VUU_RUNAWAY,      /* more than max_pairs pairs in one run (program stopped) */
    PS2_VUU_KICK,         /* XGKICK packet without end within one memory wrap */
    PS2_VUU_ILW_DEST,     /* ILW/ILWR with a dest other than a single field */
    PS2_VUU_FCSET,        /* FCSET while CLIPW results were still pending */
    PS2_VUU_DEBUG,        /* D or T bit with FBRST.DE1 / TE1 set: debug halt (program stopped) */
    PS2_VUU_MAC,          /* FMAND: flags of an unknown instruction, or overflow / underflow flags */
    PS2_VUU_COUNT
};

struct Ps2Vu;
struct Ps2Gs;
/* Recompiled image: code[0..size) at micro address base; run() starts at
 * byte address pc and returns when the program ends or stops. */
typedef struct Ps2VuImage {
    uint32_t base, size;
    const uint8_t* code;
    void (*run)(struct Ps2Vu* v, uint32_t pc);
    const char* name;
} Ps2VuImage;

typedef struct Ps2Vu {
    uint32_t vf[32][4];   /* lanes x,y,z,w; vf[0] = (0,0,0,1.0), never written */
    uint32_t acc[4];
    uint16_t vi[16];      /* vi[0] = 0, never written */
    uint32_t q, i, p;
    uint32_t clip;        /* 24-bit clipping flags visible now (4 judgements of 6 bits) */
    uint32_t tpc;         /* address after the last program end (MSCNT) */
    uint32_t top, itop;   /* set by VIF1 at MSCAL (XTOP / XITOP) */
    uint32_t fbrst;       /* last value written to FBRST (vi28) by the EE: DE1/TE1 enable D/T halts */
    /* latency model */
    uint64_t cyc;         /* issue cycle of the current pair */
    int q_busy;
    uint32_t q_next;
    uint64_t q_ready;
    uint32_t clip_n, clip_val[PS2_VU_CLIP_QUEUE];
    uint64_t clip_ready[PS2_VU_CLIP_QUEUE];
    /* memories */
    uint8_t mem[PS2_VU1_MEM];
    uint8_t code[PS2_VU1_CODE];
    uint32_t code_gen;    /* bumped on every micro memory write */
    /* recompiled images (from the module) and lookup cache */
    const Ps2VuImage* images;
    size_t image_count;
    const Ps2VuImage* cached;
    uint32_t cached_gen;
    int cached_valid;
    /* PATH1 */
    struct Ps2Gs* gs;
    /* limits and diagnostics */
    uint64_t max_pairs, left;  /* max_pairs 0 = 1 << 26 */
    uint64_t runs, kicks, kick_qwords;
    uint64_t q_early, clip_early; /* reads that saw a value older than the latest write (latency effect) */
    uint64_t unsupported[PS2_VUU_COUNT];
    uint32_t last_unsupported_pc;
    /* PATH1 output when the GS runs on another host thread (ps2_pipe.h):
     * replaces ps2_gs_gif on gs. Same return value; *ended: a packet with
     * EOP has just ended. NULL: the GS is fed directly. (Last members: the
     * recompiled module only reaches the fields above.) */
    size_t (*gif_out)(void* user, const uint8_t* qw, size_t n, int* ended);
    void* gif_user;
    /* index in images of the microprogram running, -1 outside a run (tells
     * the GS thread which program a PATH1 packet comes from: diagnostics) */
    int32_t run_image;
    /* optional: called after each run of a recompiled image (index in
     * images, start address), on the thread running VU1 (native drawing of
     * a game's programs, DEC-145) */
    void (*after_run)(void* user, struct Ps2Vu* v, int32_t image, uint32_t pc);
    void* after_user;
    /* optional: does a run natively instead of the recompiled image (DEC-153);
     * returns 1 if it did, 0 to let the image run. Called on the VU1 thread
     * with run_image set; its packets go out with ps2_vu_send. */
    int (*native_run)(void* user, struct Ps2Vu* v, int32_t image, uint32_t pc);
    void* native_user;
    uint64_t native_runs;
    /* optional: sees every PATH1 packet piece sent (diagnostics) */
    void (*path1_tap)(void* user, const uint8_t* qw, size_t n);
    void* path1_tap_user;
} Ps2Vu;

void ps2_vu1_init(Ps2Vu* v, struct Ps2Gs* gs, const Ps2VuImage* images, size_t count);
/* Writes n 64-bit instructions to micro memory at instruction index addr (wraps). */
void ps2_vu1_mpg(Ps2Vu* v, uint32_t addr, const uint8_t* data, uint32_t n);
/* Runs the program at byte address pc (MSCAL imm*8, MSCNT tpc). Returns 0 if
 * no recompiled image matches the micro memory (nothing runs). */
int ps2_vu1_start(Ps2Vu* v, uint32_t pc);
/* Image whose code equals the micro memory (longest match), or NULL. */
const Ps2VuImage* ps2_vu1_find(Ps2Vu* v);

/* ---- helpers called by generated code ------------------------------------ */
uint32_t ps2f_ftoi(uint32_t a, unsigned shift); /* float * 2^shift -> int32, truncated, saturated */
uint32_t ps2f_itof(uint32_t a, unsigned shift); /* int32 -> float / 2^shift, truncated */
void ps2_vu_xgkick(Ps2Vu* v, uint32_t qaddr);
/* PATH1 from host memory: n quadwords of whole GIF packets (native runs) */
void ps2_vu_send(Ps2Vu* v, const uint8_t* qw, size_t n);
void ps2_vu_stop(Ps2Vu* v, int kind, uint32_t pc);

#define PS2_VU_ONE 0x3f800000u
static inline uint32_t ps2_vu_vf(const Ps2Vu* v, unsigned r, unsigned lane) {
    return r == 0 ? (lane == 3 ? PS2_VU_ONE : 0u) : v->vf[r][lane];
}
static inline void ps2_vu_put(Ps2Vu* v, unsigned r, unsigned dest, const uint32_t x[4]) {
    if (r == 0) return;
    for (unsigned k = 0; k < 4; ++k)
        if ((dest >> (3u - k)) & 1u) v->vf[r][k] = x[k];
}
static inline void ps2_vu_acc_put(Ps2Vu* v, unsigned dest, const uint32_t x[4]) {
    for (unsigned k = 0; k < 4; ++k)
        if ((dest >> (3u - k)) & 1u) v->acc[k] = x[k];
}
static inline void ps2_vu_vi_put(Ps2Vu* v, unsigned r, uint32_t x) {
    if (r != 0) v->vi[r] = (uint16_t)x;
}

/* Q as seen by an instruction issued now. */
static inline void ps2_vu_q_settle(Ps2Vu* v) {
    if (v->q_busy && v->cyc >= v->q_ready) { v->q = v->q_next; v->q_busy = 0; }
}
static inline uint32_t ps2_vu_q(Ps2Vu* v) {
    ps2_vu_q_settle(v);
    if (v->q_busy) ++v->q_early;
    return v->q;
}
/* DIV/SQRT/RSQRT: a new division waits for the previous one (FDIV busy). */
static inline void ps2_vu_q_start(Ps2Vu* v, uint32_t value, unsigned latency) {
    if (v->q_busy) {
        if (v->cyc < v->q_ready) v->cyc = v->q_ready;
        v->q = v->q_next;
    }
    v->q_busy = 1;
    v->q_next = value;
    v->q_ready = v->cyc + latency;
}
static inline void ps2_vu_waitq(Ps2Vu* v) {
    if (v->q_busy) {
        if (v->cyc < v->q_ready) v->cyc = v->q_ready;
        v->q = v->q_next;
        v->q_busy = 0;
    }
}
/* Clipping flags: each CLIPW shifts 6 bits in, visible 4 cycles later. */
static inline void ps2_vu_clip_settle(Ps2Vu* v) {
    uint32_t n = 0;
    while (n < v->clip_n && v->cyc >= v->clip_ready[n]) {
        v->clip = ((v->clip << 6) | v->clip_val[n]) & 0xffffffu;
        ++n;
    }
    if (n) {
        for (uint32_t k = n; k < v->clip_n; ++k) { v->clip_val[k - n] = v->clip_val[k]; v->clip_ready[k - n] = v->clip_ready[k]; }
        v->clip_n -= n;
    }
}
static inline uint32_t ps2_vu_clip(Ps2Vu* v) {
    ps2_vu_clip_settle(v);
    if (v->clip_n) ++v->clip_early;
    return v->clip;
}
static inline void ps2_vu_clip_push(Ps2Vu* v, uint32_t flags) {
    if (v->clip_n == PS2_VU_CLIP_QUEUE) { /* cannot happen with a 4-cycle latency; keep order */
        v->clip = ((v->clip << 6) | v->clip_val[0]) & 0xffffffu;
        for (uint32_t k = 1; k < v->clip_n; ++k) { v->clip_val[k - 1] = v->clip_val[k]; v->clip_ready[k - 1] = v->clip_ready[k]; }
        --v->clip_n;
    }
    v->clip_val[v->clip_n] = flags;
    v->clip_ready[v->clip_n] = v->cyc + 4u;
    ++v->clip_n;
}
static inline void ps2_vu_clip_set(Ps2Vu* v, uint32_t value) {
    if (v->clip_n) { ++v->unsupported[PS2_VUU_FCSET]; v->clip_n = 0; }
    v->clip = value & 0xffffffu;
}
/* End of the program: every pending result lands. */
static inline void ps2_vu_drain(Ps2Vu* v) {
    ps2_vu_waitq(v);
    v->cyc += 64u;
    ps2_vu_clip_settle(v);
}

/* Upper arithmetic: r = fs (op) operand, all four lanes (the dest mask is
 * applied when the result is written). sel: 0..3 broadcast lane of ft,
 * 4 = ft per lane, 5 = Q, 6 = I. op: 0 add 1 sub 2 mul 3 madd 4 msub 5 max 6 mini. */
#define PS2_VU_SEL_VEC 4u
#define PS2_VU_SEL_Q 5u
#define PS2_VU_SEL_I 6u
/* Always inlined: op, fs, ft and sel are constants at every call site of
 * the recompiled code, so the switch and the operand selection disappear
 * (DEC-042). */
#if defined(__GNUC__) || defined(__clang__)
#define PS2_VU_INLINE static inline __attribute__((always_inline))
#else
#define PS2_VU_INLINE static inline
#endif
PS2_VU_INLINE void ps2_vu_arith(Ps2Vu* v, uint32_t r[4], unsigned op, unsigned fs, unsigned ft, unsigned sel) {
    uint32_t b = 0, fl = 0;
    if (sel == PS2_VU_SEL_Q) b = ps2_vu_q(v);
    else if (sel == PS2_VU_SEL_I) b = v->i;
    else if (sel < 4) b = ps2_vu_vf(v, ft, sel);
    uint32_t x[4], y[4];
    for (unsigned k = 0; k < 4; ++k) {
        x[k] = ps2_vu_vf(v, fs, k);
        y[k] = sel == PS2_VU_SEL_VEC ? ps2_vu_vf(v, ft, k) : b;
    }
    switch (op) { /* four lanes at once (ps2fi_op4, DEC-058) */
    case 0: ps2fi_op4(r, x, y, 0, &fl); return;
    case 1: ps2fi_op4(r, x, y, 1, &fl); return;
    case 2: ps2fi_op4(r, x, y, 2, &fl); return;
    case 3: ps2fi_op4(x, x, y, 2, &fl); ps2fi_op4(r, v->acc, x, 0, &fl); return; /* two roundings (to confirm) */
    case 4: ps2fi_op4(x, x, y, 2, &fl); ps2fi_op4(r, v->acc, x, 1, &fl); return;
    default: break;
    }
    for (unsigned k = 0; k < 4; ++k)
        r[k] = op == 5 ? (ps2fi_key(x[k]) >= ps2fi_key(y[k]) ? x[k] : y[k]) : (ps2fi_key(x[k]) <= ps2fi_key(y[k]) ? x[k] : y[k]);
}
/* OPMULA / OPMSUB .xyz: outer product, r = fs.yzx * ft.zxy or ACC - fs.yzx * ft.zxy. */
static inline void ps2_vu_opm(Ps2Vu* v, uint32_t r[4], unsigned fs, unsigned ft, int sub) {
    uint32_t x[4] = {ps2_vu_vf(v, fs, 1), ps2_vu_vf(v, fs, 2), ps2_vu_vf(v, fs, 0), 0};
    const uint32_t y[4] = {ps2_vu_vf(v, ft, 2), ps2_vu_vf(v, ft, 0), ps2_vu_vf(v, ft, 1), 0};
    uint32_t fl = 0;
    if (!sub) { ps2fi_op4(r, x, y, 2, &fl); return; }
    ps2fi_op4(x, x, y, 2, &fl);
    ps2fi_op4(r, v->acc, x, 1, &fl);
}
/* MAC flags of a result: zero in bits 3..0, sign in bits 7..4 (x highest),
 * only for the fields of dest. Underflow and overflow (bits 15..8) are not
 * computed: ps2_vu_fmand refuses a mask that asks for them. */
#define PS2_VU_MAC_UNKNOWN 0x10000u
static inline uint32_t ps2_vu_mac(const uint32_t r[4], unsigned dest) {
    uint32_t f = 0;
    for (unsigned k = 0; k < 4; ++k) {
        if (!((dest >> (3u - k)) & 1u)) continue;
        if ((r[k] & 0x7f800000u) == 0) f |= 0x8u >> k;
        if (r[k] & 0x80000000u) f |= 0x80u >> k;
    }
    return f;
}
/* FMAND: an unknown writer (entry in the middle of a line) or an unsupported
 * mask is counted, never guessed silently. */
static inline uint32_t ps2_vu_fmand(Ps2Vu* v, uint32_t mac, uint32_t mask, uint32_t pc) {
    if ((mac & PS2_VU_MAC_UNKNOWN) || (mask & 0xff00u)) {
        ++v->unsupported[PS2_VUU_MAC];
        v->last_unsupported_pc = pc;
    }
    return mac & mask & 0xffu;
}
static inline void ps2_vu_abs(Ps2Vu* v, uint32_t r[4], unsigned fs) {
    for (unsigned k = 0; k < 4; ++k) r[k] = ps2_vu_vf(v, fs, k) & 0x7fffffffu;
}
static inline void ps2_vu_ftoi(Ps2Vu* v, uint32_t r[4], unsigned fs, unsigned shift) {
    for (unsigned k = 0; k < 4; ++k) r[k] = ps2f_ftoi(ps2_vu_vf(v, fs, k), shift);
}
static inline void ps2_vu_itof(Ps2Vu* v, uint32_t r[4], unsigned fs, unsigned shift) {
    for (unsigned k = 0; k < 4; ++k) r[k] = ps2f_itof(ps2_vu_vf(v, fs, k), shift);
}
/* CLIPW.xyz fs, ft.w: bits 0..5 = +x -x +y -y +z -z against |ft.w|. */
static inline uint32_t ps2_vu_clipw(Ps2Vu* v, unsigned fs, unsigned ft) {
    int64_t w = ps2fi_key(ps2_vu_vf(v, ft, 3) & 0x7fffffffu);
    uint32_t f = 0;
    for (unsigned k = 0; k < 3; ++k) {
        int64_t x = ps2fi_key(ps2_vu_vf(v, fs, k));
        if (x > w) f |= 1u << (2 * k);
        if (x < -w) f |= 2u << (2 * k);
    }
    return f;
}

/* Data memory: quadword address wraps at 16 KiB (to confirm). */
static inline uint8_t* ps2_vu_qw(Ps2Vu* v, uint32_t qaddr) { return v->mem + 16u * (qaddr & 0x3ffu); }
static inline uint32_t ps2_vu_rd32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline void ps2_vu_wr32(uint8_t* p, uint32_t x) {
    p[0] = (uint8_t)x; p[1] = (uint8_t)(x >> 8); p[2] = (uint8_t)(x >> 16); p[3] = (uint8_t)(x >> 24);
}
static inline void ps2_vu_lq(Ps2Vu* v, unsigned dest, unsigned ft, uint32_t qaddr) {
    const uint8_t* p = ps2_vu_qw(v, qaddr);
    uint32_t r[4];
    for (unsigned k = 0; k < 4; ++k) r[k] = ps2_vu_rd32(p + 4 * k);
    ps2_vu_put(v, ft, dest, r);
}
static inline void ps2_vu_sq(Ps2Vu* v, unsigned dest, unsigned fs, uint32_t qaddr) {
    uint8_t* p = ps2_vu_qw(v, qaddr);
    for (unsigned k = 0; k < 4; ++k)
        if ((dest >> (3u - k)) & 1u) ps2_vu_wr32(p + 4 * k, ps2_vu_vf(v, fs, k));
}
static inline uint32_t ps2_vu_ilw(Ps2Vu* v, unsigned dest, uint32_t qaddr) {
    const uint8_t* p = ps2_vu_qw(v, qaddr);
    unsigned lane = dest == 8 ? 0 : dest == 4 ? 1 : dest == 2 ? 2 : dest == 1 ? 3 : 4;
    if (lane == 4) { ++v->unsupported[PS2_VUU_ILW_DEST]; lane = 0; }
    return ps2_vu_rd32(p + 4 * lane) & 0xffffu;
}
static inline void ps2_vu_isw(Ps2Vu* v, unsigned dest, uint32_t qaddr, uint32_t x) {
    uint8_t* p = ps2_vu_qw(v, qaddr);
    for (unsigned k = 0; k < 4; ++k)
        if ((dest >> (3u - k)) & 1u) ps2_vu_wr32(p + 4 * k, x & 0xffffu);
}

#ifdef __cplusplus
}
#endif
#endif
