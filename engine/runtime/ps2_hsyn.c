/* Native sound-effect synthesizer (DEC-065): see ps2_hsyn.h and
 * docs/technical/AMSOUND_PHASE5.md (jalon 5.40). Hex numbers in comments are
 * offsets of MODHSYN.IRX functions whose behaviour is reproduced. */
#include "runtime/ps2_hsyn.h"

#include <string.h>

#define VOICES_PER_CORE (PS2_HSYN_VOICES / 2)

/* ---- bound-checked reads of the HD (IOP memory) --------------------------- */
static int in_iop(const Ps2Hsyn* h, uint32_t a, uint32_t n) {
    a &= 0x1fffffffu; /* kseg addresses as the IOP sees them */
    return a < h->iop_size && n <= h->iop_size - a;
}
static uint32_t u8at(const Ps2Hsyn* h, uint32_t a) { return h->iop[a & 0x1fffffffu]; }
static uint32_t u16at(const Ps2Hsyn* h, uint32_t a) {
    const uint8_t* b = h->iop + (a & 0x1fffffffu);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8;
}
static uint32_t u32at(const Ps2Hsyn* h, uint32_t a) {
    const uint8_t* b = h->iop + (a & 0x1fffffffu);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

void ps2_hsyn_init(Ps2Hsyn* h, const uint8_t* iop, uint32_t iop_size, const uint8_t* spu, uint32_t spu_size) {
    memset(h, 0, sizeof *h);
    h->iop = iop;
    h->iop_size = iop_size;
    h->spu = spu;
    h->spu_size = spu_size;
    for (int i = 0; i < PS2_HSYN_PORTS; ++i) h->port_vol[i] = 0x100; /* 0x50: env +0x14 */
}

void ps2_hsyn_load(Ps2Hsyn* h, uint32_t port, uint32_t bd, uint32_t hd) {
    if (port >= PS2_HSYN_PORTS) return;
    h->bank[port].loaded = hd != 0; /* 0x47c: hd 0 clears the record */
    h->bank[port].hd = hd;
    h->bank[port].bd = bd;
}

uint32_t ps2_hsyn_voices(const Ps2Hsyn* h) {
    uint32_t n = 0;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) n += h->v[i].on;
    return n;
}

/* ---- SPU2 voice (psx-spx "SPU ADPCM", "SPU Volume and ADSR") --------------- */
void ps2_hsyn_adpcm(const uint8_t* blk, int16_t* out, int32_t* old, int32_t* older) {
    static const int32_t pos[5] = {0, 60, 115, 98, 122}, neg[5] = {0, 0, -52, -55, -60};
    uint32_t shift = blk[0] & 0xfu, f = (blk[0] >> 4) & 7u;
    if (shift > 12) shift = 9;   /* psx-spx: shift 13-15 act like 9 */
    if (f > 4) f = 0;            /* ⚠ filters 5-7 undefined in the descriptions */
    int32_t o = *old, oo = *older;
    for (int i = 0; i < 28; ++i) {
        int32_t nib = (blk[2 + i / 2] >> ((i & 1) * 4)) & 0xf;
        int32_t s = (int32_t)(int16_t)(uint16_t)(nib << 12) >> shift;
        s += (o * pos[f] + oo * neg[f] + 32) >> 6;
        s = s > 0x7fff ? 0x7fff : s < -0x8000 ? -0x8000 : s;
        out[i] = (int16_t)s;
        oo = o;
        o = s;
    }
    *old = o;
    *older = oo;
}

static void voice_block(Ps2Hsyn* h, Ps2HsynVoice* v) {
    const uint8_t* b = h->spu + (v->addr & (h->spu_size - 1) & ~15u);
    v->flags = b[1];
    if (v->flags & 4) v->lsa = v->addr; /* loop start */
    ps2_hsyn_adpcm(b, v->dec, &v->old, &v->older);
    v->idx = 0;
}

/* next sample; at the end of a block with the end flag the voice jumps to its
 * loop start, and stops at once (ENVX 0) when the repeat flag is clear */
static int32_t voice_next(Ps2Hsyn* h, Ps2HsynVoice* v) {
    if (v->idx >= 28) {
        if (v->flags & 1) {
            if (!(v->flags & 2)) { v->on = 0; v->env = 0; ++h->ends; return 0; }
            v->addr = v->lsa;
        } else {
            v->addr = (v->addr + 16) & (h->spu_size - 1);
        }
        voice_block(h, v);
    }
    return v->dec[v->idx++];
}

/* one envelope step per sample (psx-spx: cycles = 1 << max(0, shift - 11),
 * step << max(0, 11 - shift); exponential: x4 slower above 0x6000 when
 * rising, step scaled by the level when falling) */
static void env_step(Ps2HsynVoice* v) {
    uint32_t exp, dec, shift;
    int32_t step;
    switch (v->env_phase) {
    case 0:
        exp = v->adsr1 >> 15; dec = 0; shift = (v->adsr1 >> 10) & 0x1fu; step = 7 - (int32_t)((v->adsr1 >> 8) & 3u);
        break;
    case 1:
        exp = 1; dec = 1; shift = ((v->adsr1 >> 4) & 0xfu) * 4u; step = -8;
        break;
    case 2:
        exp = v->adsr2 >> 15; dec = (v->adsr2 >> 14) & 1u; shift = (v->adsr2 >> 8) & 0x1fu;
        step = dec ? -8 + (int32_t)((v->adsr2 >> 6) & 3u) : 7 - (int32_t)((v->adsr2 >> 6) & 3u);
        break;
    default:
        exp = (v->adsr2 >> 5) & 1u; dec = 1; shift = (v->adsr2 & 0x1fu) * 4u; step = -8;
        break;
    }
    if (v->env_wait > 1) { --v->env_wait; return; }
    uint32_t cycles = 1u << (shift > 11 ? shift - 11 : 0);
    step = shift < 11 ? step * (1 << (11 - shift)) : step;
    if (exp && !dec && v->env > 0x6000) cycles *= 4;
    if (exp && dec) step = (int32_t)(((int64_t)step * v->env) >> 15);
    v->env_wait = cycles;
    int32_t e = v->env + step;
    v->env = e > 0x7fff ? 0x7fff : e < 0 ? 0 : e;
    if (v->env_phase == 0 && v->env >= 0x7fff) { v->env_phase = 1; v->env_wait = 0; }
    else if (v->env_phase == 1 && v->env <= (int32_t)(((v->adsr1 & 0xfu) + 1u) * 0x800u)) { v->env_phase = 2; v->env_wait = 0; }
    else if (v->env_phase == 3 && v->env == 0) v->on = 0;
}

static int32_t amp(uint16_t reg) { return (int16_t)(uint16_t)(reg << 1); } /* fixed volume: bits 0-14 = volume / 2 */

void ps2_hsyn_render_to(Ps2Hsyn* h, uint64_t frame) {
    if (!h->started) { h->started = 1; h->rendered = frame; return; }
    if (frame <= h->rendered) return;
    uint64_t from = h->rendered, keep = frame > PS2_HSYN_RING ? frame - PS2_HSYN_RING : 0;
    for (uint64_t f = from > keep ? from : keep; f < frame; ++f) memset(h->ring[f % PS2_HSYN_RING], 0, sizeof h->ring[0]);
    uint32_t sounding = 0;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
        Ps2HsynVoice* v = &h->v[i];
        if (!v->on) continue;
        ++sounding;
        int32_t al = (v->mix & 1) ? amp(v->vol_reg[0]) : 0, ar = (v->mix & 2) ? amp(v->vol_reg[1]) : 0;
        for (uint64_t f = from; f < frame && v->on; ++f) {
            int32_t s = v->prev + (((v->cur - v->prev) * (int32_t)(v->counter & 0xfffu)) >> 12); /* ⚠ linear, not the SPU2's 4-point gaussian */
            s = (s * v->env) >> 15;
            if (f >= keep) {
                int32_t* o = h->ring[f % PS2_HSYN_RING][v->core];
                o[0] += (s * al) >> 15;
                o[1] += (s * ar) >> 15;
            }
            env_step(v);
            v->counter += v->pitch;
            while (v->counter >= 0x1000u && v->on) {
                v->counter -= 0x1000u;
                v->prev = v->cur;
                v->cur = voice_next(h, v);
            }
        }
    }
    if (sounding > h->peak_voices) h->peak_voices = sounding;
    h->rendered = frame;
}

void ps2_hsyn_mix(Ps2Hsyn* h, uint64_t end, int16_t* lr, uint32_t n, const int32_t* gain) {
    ps2_hsyn_render_to(h, end);
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t f = end - n + i;
        if (end < n || f + PS2_HSYN_RING < h->rendered || f >= h->rendered) { ++h->late_frames; continue; }
        int32_t(*r)[2] = h->ring[f % PS2_HSYN_RING];
        for (uint32_t s = 0; s < 2; ++s) {
            int64_t x = lr[2 * i + s] + (((int64_t)r[0][s] * gain[s] + (int64_t)r[1][s] * gain[2 + s]) >> 15);
            lr[2 * i + s] = (int16_t)(x > 0x7fff ? 0x7fff : x < -0x8000 ? -0x8000 : x);
        }
        ++h->mixed_frames;
    }
}

/* ---- MODHSYN, SE ports ----------------------------------------------------- */
int ps2_hsyn_put(Ps2Hsyn* h, uint32_t port, uint32_t id, const uint8_t* msg, uint32_t n) {
    if (port >= PS2_HSYN_SE_PORTS || n == 0 || n > sizeof h->in[0].r[0].m) return -1;
    struct Ps2HsynQueue* q = &h->in[port];
    if (q->bytes + n + 0xe > PS2_HSYN_STREAM || q->n >= PS2_HSYN_QUEUE) { ++h->overruns; return -1; }
    Ps2HsynRec* r = &q->r[q->n++];
    r->id = id;
    r->n = (uint8_t)n;
    memcpy(r->m, msg, n);
    q->bytes += n + 6;
    ++h->recs;
    return 0;
}

/* volume registers (0x4644) from v +0x18, the port volume and the pan */
static void voice_volume(Ps2Hsyn* h, Ps2HsynVoice* v) {
    uint32_t vol = (uint32_t)v->base_vol * h->port_vol[v->port] >> 8; /* LFO factor 1: LFOs are off in the game's SE banks */
    uint32_t pan[2] = {v->pan_l, v->pan_r};
    for (int s = 0; s < 2; ++s) {
        uint32_t x = vol * pan[s] >> 7;
        if (x > 0x3fff) x = 0x3fff;
        v->vol_reg[s] = (uint16_t)(v->phase ? x : (0u - x) & 0x7fffu);
    }
}

/* 0x4b14 with entry +0xc bit 0 set (every SE entry): pan of the entry
 * (+4, 0x40 = centre) plus the note's, folded at the edges (the phase flips) */
static void voice_pan(Ps2HsynVoice* v, int32_t entry_pan, int32_t pv) {
    v->pan_l = v->pan_r = 0x80;
    if (pv > 0x3f) pv = 0x3f;
    if (pv < -0x3f) pv = -0x3f;
    int32_t b = (int8_t)(uint8_t)entry_pan; /* 0x5b7c: wrapped to -0x80..0x7f */
    uint8_t ph = 1;
    if (b < 0) { b = -b; ph = 0; }
    int32_t s = b + pv;
    if (s < 0) { ph ^= 1; s = -s; }
    else if (s >= 0x80) { ph ^= 1; s = 0x100 - s; }
    v->phase = ph;
    int32_t p = s - 0x40;
    if (p > 0) v->pan_l = (uint8_t)(p >= 0x3f ? 0 : ((0x3f - p) << 7) / 0x3f);
    else if (p < 0) v->pan_r = (uint8_t)(p <= -0x3f ? 0 : ((p + 0x3f) << 7) / 0x3f);
}

uint16_t ps2_hsyn_pitch(uint32_t rate, uint32_t mod) {
    if (mod) return (uint16_t)(mod > 0x3fff ? 0x3fff : mod); /* 0x43e8: the note's value is the pitch */
    uint32_t k = (uint32_t)(((uint64_t)(rate << 16) * 0x057619F1u) >> 42); /* 0x52b0: v +0x3c */
    /* sceSdNote2Pitch(note, 0, note, 0) = 0x1000 (entries have no note or fine offset) ⚠ LIBSD not read */
    uint32_t p = (0x1000u * k) >> 16;
    return (uint16_t)(p > 0x3fff ? 0x3fff : p);
}

static Ps2HsynVoice* alloc_voice(Ps2Hsyn* h, uint32_t cores, uint16_t prio) {
    /* 0x6b3c: a free voice of the allowed core (both: the one with more free voices) */
    int nfree[2] = {0, 0};
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) nfree[i / VOICES_PER_CORE] += !h->v[i].on;
    int core = cores == 0x10 ? 0 : cores == 0x20 ? 1 : nfree[0] < nfree[1];
    for (int i = 0; i < VOICES_PER_CORE; ++i)
        if (!h->v[core * VOICES_PER_CORE + i].on) return &h->v[core * VOICES_PER_CORE + i];
    /* 0x8674 / 0x86d0: a sounding voice of the allowed cores whose priority is not
     * above the new note's; released first, then lower priority, then oldest ⚠ */
    Ps2HsynVoice* best = NULL;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
        Ps2HsynVoice* v = &h->v[i];
        int c = i / VOICES_PER_CORE;
        if (cores == 0x10 && c != 0) continue;
        if (cores == 0x20 && c != 1) continue;
        if (v->prio > prio) continue;
        if (!best || v->released > best->released ||
            (v->released == best->released && (v->prio < best->prio || (v->prio == best->prio && v->age < best->age))))
            best = v;
    }
    if (best) ++h->steals;
    return best;
}

/* 0x7f84: note-on of a port in Setb mode (bank record 0 of the port) */
static void note_on(Ps2Hsyn* h, uint32_t port, uint32_t ch, uint32_t d0, uint32_t d1, uint32_t vel, uint8_t d3,
                    uint32_t mod, uint32_t id) {
    const struct Ps2HsynBank* b = &h->bank[port];
    uint32_t hd = b->hd;
    if (!b->loaded || !in_iop(h, hd, 0x38) || u8at(h, hd + 0xe) < 2) { ++h->fail_bank; return; }
    uint32_t so = u32at(h, hd + 0x10 + 0x24), vo = u32at(h, hd + 0x10 + 0x20);
    if (so == 0xffffffffu || vo == 0xffffffffu) { ++h->fail_bank; return; }
    uint32_t setb = hd + so, vagi = hd + vo;
    if (!in_iop(h, setb, 0x10) || ch > u32at(h, setb + 0xc) || !in_iop(h, setb + 0x10 + 4 * ch, 4)) { ++h->fail_lookup; return; }
    uint32_t o = u32at(h, setb + 0x10 + 4 * ch);
    if (o == 0xffffffffu || !in_iop(h, setb + o, 4)) { ++h->fail_lookup; return; }
    uint32_t set = setb + o;
    if (d0 > u8at(h, set) || !in_iop(h, set + 4 + 4 * d0, 4)) { ++h->fail_lookup; return; }
    o = u32at(h, set + 4 + 4 * d0);
    if (o == 0xffffffffu || !in_iop(h, setb + o, 8)) { ++h->fail_lookup; return; }
    uint32_t tb = setb + o, stride = u8at(h, tb + 4), lo = u8at(h, tb + 5), hi = u8at(h, tb + 6);
    if (d1 < lo || d1 > hi || stride < 0x12) { ++h->fail_lookup; return; }
    uint32_t e = tb + u32at(h, tb) + (d1 - lo) * stride;
    if (!in_iop(h, e, 0x12)) { ++h->fail_lookup; return; }
    uint32_t vi = u16at(h, e);
    if (!in_iop(h, vagi, 0x10) || vi > u32at(h, vagi + 0xc) || !in_iop(h, vagi + 0x10 + 4 * vi, 4)) { ++h->fail_sample; return; }
    o = u32at(h, vagi + 0x10 + 4 * vi);
    if (o == 0xffffffffu || !in_iop(h, vagi + o, 8)) { ++h->fail_sample; return; } /* no sample: noise voice, not reproduced ⚠ */
    uint32_t vag = vagi + o, bd_off = u32at(h, vag), rate = u16at(h, vag + 4);
    uint32_t curve = u8at(h, e + 2);
    if (curve != 0 || u8at(h, e + 7) != 0) ++h->unsupported_curve; /* 0x8fe4 tables / 0x8820 groups: unused by the game, identity kept */
    uint16_t prio = (uint16_t)u8at(h, e + 9);
    Ps2HsynVoice* v = alloc_voice(h, u8at(h, e + 0xd) & 0x30u, prio);
    if (!v) { ++h->drops; return; }
    int core = (int)(v - h->v) / VOICES_PER_CORE;
    memset(v, 0, sizeof *v);
    v->on = 1;
    v->port = (uint8_t)port; v->ch = (uint8_t)ch; v->d0 = (uint8_t)d0; v->d1 = (uint8_t)d1;
    v->core = (uint8_t)core;
    v->id = id;
    v->prio = prio;
    v->age = ++h->next_age;
    v->mix = (uint8_t)(u8at(h, e + 0xd) & 3u);
    v->adsr1 = (uint16_t)u16at(h, e + 0xe);
    v->adsr2 = (uint16_t)u16at(h, e + 0x10);
    v->pitch = ps2_hsyn_pitch(rate, mod);
    v->base_vol = (uint16_t)(u8at(h, e + 3) * (vel ? vel : 1)); /* curve 0: identity (0x8f04), velocity 0 counts as 1 */
    int32_t pv = d3 == 0x80 ? 0 : (int8_t)d3 - 0x40; /* 0x52b0 */
    if (pv < -0x3f) pv = -0x3f;
    voice_pan(v, (int32_t)u8at(h, e + 4), pv);
    voice_volume(h, v);
    v->addr = v->lsa = (b->bd + bd_off) & (h->spu_size - 1) & ~15u; /* SSA */
    voice_block(h, v);
    v->cur = voice_next(h, v);
    ++h->note_ons;
}

static void key_off(Ps2HsynVoice* v) {
    if (!v->on || v->released) return;
    v->released = 1;
    v->env_phase = 3;
    v->env_wait = 0;
}

/* 0x713c: key-off of the voices of the note (id 0xff: any id) */
static void note_off(Ps2Hsyn* h, uint32_t port, uint32_t ch, uint32_t d0, uint32_t d1, uint32_t id) {
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
        Ps2HsynVoice* v = &h->v[i];
        if (v->on && v->port == port && (v->id == id || id == 0xff) && v->ch == ch && v->d0 == d0 && v->d1 == d1) key_off(v);
    }
    ++h->note_offs;
}

/* 0x7564 / 0x76e0: key-off of the voices whose id matches (under a mask ⚠) */
static void cut_id(Ps2Hsyn* h, uint32_t port, uint32_t id, uint32_t mask) {
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
        Ps2HsynVoice* v = &h->v[i];
        if (v->on && v->port == port && (v->id & mask) == (id & mask)) key_off(v);
    }
    ++h->cuts;
}

static uint32_t rd32m(const uint8_t* m) { return (uint32_t)m[0] | (uint32_t)m[1] << 8 | (uint32_t)m[2] << 16 | (uint32_t)m[3] << 24; }

/* 0x2764: one record of an SE port (type 1: six data bytes after a note status) */
static void se_record(Ps2Hsyn* h, uint32_t port, const Ps2HsynRec* r) {
    const uint8_t* m = r->m;
    uint32_t st = m[0], ch = st & 0xfu;
    switch (st & 0xf0u) {
    case 0x90: case 0xa0: {
        if (r->n < 7) { ++h->other_status; return; }
        uint32_t mod = (uint32_t)m[5] | (uint32_t)m[6] << 7;
        if ((st & 0xf0u) == 0xa0 && m[3] == 0) note_off(h, port, ch, m[1], m[2], r->id);
        else note_on(h, port, ch, m[1], m[2], m[3], m[4], mod, r->id);
        return;
    }
    case 0xb0: /* controllers (jump table at 0xb490): not reproduced, counted */
        if (r->n >= 4 && m[3] < 0x23) ++h->ctrl[m[3]];
        else ++h->ctrl_other;
        return;
    case 0xc0:
        if (r->n >= 2 && m[1] == 0x1f) { cut_id(h, port, r->id, 0xffffffffu); return; }
        if (r->n >= 10 && m[1] == 0x1e) { cut_id(h, port, rd32m(m + 2), rd32m(m + 6)); return; }
        ++h->cx_other;
        return;
    default:
        ++h->other_status;
        return;
    }
}

int ps2_hsyn_tick(Ps2Hsyn* h, uint64_t frame) {
    ps2_hsyn_render_to(h, frame);
    for (uint32_t p = 0; p < PS2_HSYN_SE_PORTS; ++p) { /* 0x173c: every port, in order; the stream is emptied */
        struct Ps2HsynQueue* q = &h->in[p];
        for (uint32_t i = 0; i < q->n; ++i) se_record(h, p, &q->r[i]);
        q->n = 0;
        q->bytes = 0;
    }
    return ps2_hsyn_voices(h) != 0;
}

void ps2_hsyn_note_off_all(Ps2Hsyn* h, uint32_t port, uint64_t frame) {
    ps2_hsyn_render_to(h, frame);
    for (int i = 0; i < PS2_HSYN_VOICES; ++i)
        if (h->v[i].port == port) key_off(&h->v[i]);
    ++h->all_offs;
}

void ps2_hsyn_sound_off(Ps2Hsyn* h, uint32_t port, uint64_t frame) {
    ps2_hsyn_render_to(h, frame);
    for (int i = 0; i < PS2_HSYN_VOICES; ++i)
        if (h->v[i].on && h->v[i].port == port) { h->v[i].on = 0; h->v[i].env = 0; }
    ++h->sound_offs;
}

void ps2_hsyn_set_volume(Ps2Hsyn* h, uint32_t port, uint16_t vol) {
    if (port >= PS2_HSYN_PORTS) return;
    h->port_vol[port] = vol;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i)
        if (h->v[i].on && h->v[i].port == port) voice_volume(h, &h->v[i]); /* ⚠ applied at once, MODHSYN at its next tick */
}
