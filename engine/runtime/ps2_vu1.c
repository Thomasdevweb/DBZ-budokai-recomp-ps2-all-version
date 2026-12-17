/* FR : Exécution des microprogrammes VU1 recompilés en C. */
/* See ps2_vu1.h. */
#include "runtime/ps2_vu1.h"

#include "graphics/ps2_gs.h"

void ps2_vu1_init(Ps2Vu* v, struct Ps2Gs* gs, const Ps2VuImage* images, size_t count) {
    memset(v, 0, sizeof *v);
    v->gs = gs;
    v->images = images;
    v->image_count = count;
    v->run_image = -1;
}

void ps2_vu1_mpg(Ps2Vu* v, uint32_t addr, const uint8_t* data, uint32_t n) {
    for (uint32_t k = 0; k < n; ++k) memcpy(v->code + 8u * ((addr + k) & 0x7ffu), data + 8u * k, 8);
    ++v->code_gen;
}

const Ps2VuImage* ps2_vu1_find(Ps2Vu* v) {
    if (v->cached_valid && v->cached_gen == v->code_gen) return v->cached;
    const Ps2VuImage* best = NULL;
    for (size_t k = 0; k < v->image_count; ++k) {
        const Ps2VuImage* im = &v->images[k];
        if (im->base > PS2_VU1_CODE || im->size > PS2_VU1_CODE - im->base) continue;
        if (memcmp(v->code + im->base, im->code, im->size) != 0) continue;
        if (!best || im->size > best->size) best = im;
    }
    v->cached = best;
    v->cached_gen = v->code_gen;
    v->cached_valid = 1;
    return best;
}

int ps2_vu1_start(Ps2Vu* v, uint32_t pc) {
    const Ps2VuImage* im = ps2_vu1_find(v);
    if (!im) { ++v->unsupported[PS2_VUU_NO_IMAGE]; return 0; }
    ++v->runs;
    v->left = v->max_pairs ? v->max_pairs : (UINT64_C(1) << 26);
    v->run_image = (int32_t)(im - v->images);
    if (v->native_run && v->native_run(v->native_user, v, v->run_image, pc & 0x3ff8u)) ++v->native_runs;
    else im->run(v, pc & 0x3ff8u);
    ps2_vu_drain(v);
    if (v->after_run) v->after_run(v->after_user, v, v->run_image, pc & 0x3ff8u);
    v->run_image = -1;
    return 1;
}

void ps2_vu_stop(Ps2Vu* v, int kind, uint32_t pc) {
    ++v->unsupported[kind];
    v->last_unsupported_pc = pc;
    v->tpc = pc;
}

/* float * 2^shift, truncated toward zero, saturated to the int32 range
 * (same rule as CVT.W.S, to confirm for the VU). */
uint32_t ps2f_ftoi(uint32_t a, unsigned shift) {
    uint32_t s = a & 0x80000000u;
    int e = (int)((a >> 23) & 0xff);
    if (e == 0) return 0;
    e += (int)shift;
    uint64_t m = (a & 0x7fffffu) | 0x800000u; /* value = m * 2^(e - 150) */
    if (e < 127) return 0;
    if (e >= 158) return s ? 0x80000000u : 0x7fffffffu;
    uint32_t mag = e >= 150 ? (uint32_t)(m << (e - 150)) : (uint32_t)(m >> (150 - e));
    return s ? 0u - mag : mag;
}

/* int32 -> float truncated to 24 bits, then / 2^shift (exact unless it
 * leaves the normal range: then zero). */
uint32_t ps2f_itof(uint32_t a, unsigned shift) {
    uint32_t s = a & 0x80000000u, mag = s ? 0u - a : a;
    if (!mag) return 0;
    int e = 150;
    uint64_t m = mag;
    while (m >= (UINT64_C(1) << 24)) { m >>= 1; ++e; }
    while (m < (UINT64_C(1) << 23)) { m <<= 1; --e; }
    e -= (int)shift;
    if (e < 1) return s;
    return s | (uint32_t)e << 23 | ((uint32_t)m & 0x7fffffu);
}

/* PATH1: the GIF packet starting at quadword qaddr, up to the end of the
 * tag with EOP, wrapping at the end of data memory. */
void ps2_vu_xgkick(Ps2Vu* v, uint32_t qaddr) {
    ++v->kicks;
    if (!v->gs) return;
    uint32_t a = qaddr & 0x3ffu, sent = 0;
    while (sent < 1024u) {
        size_t n = 1024u - a;
        if (n > 1024u - sent) n = 1024u - sent;
        size_t used;
        int ended;
        if (v->gif_out) used = v->gif_out(v->gif_user, v->mem + 16u * a, n, &ended);
        else {
            used = ps2_gs_gif(v->gs, v->mem + 16u * a, n);
            ended = !v->gs->tag_active && v->gs->tag_eop;
        }
        if (v->path1_tap) v->path1_tap(v->path1_tap_user, v->mem + 16u * a, used);
        sent += (uint32_t)used;
        v->kick_qwords += used;
        if (ended) return;
        a = (a + (uint32_t)used) & 0x3ffu;
    }
    ++v->unsupported[PS2_VUU_KICK];
}

void ps2_vu_send(Ps2Vu* v, const uint8_t* qw, size_t n) {
    ++v->kicks;
    if (!v->gs) return;
    while (n) {
        size_t used;
        int ended;
        if (v->gif_out) used = v->gif_out(v->gif_user, qw, n, &ended);
        else used = ps2_gs_gif(v->gs, qw, n);
        if (!used) break;
        if (v->path1_tap) v->path1_tap(v->path1_tap_user, qw, used);
        v->kick_qwords += used;
        qw += 16u * used;
        n -= used;
    }
}
