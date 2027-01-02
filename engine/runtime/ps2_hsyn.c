/* FR : Synthétiseur natif des bruitages (MODHSYN), voix SPU2 et réverbération. */
/* Native sound-effect synthesizer (DEC-065): see ps2_hsyn.h and
 * docs/technical/AMSOUND_PHASE5.md (jalon 5.40). Hex numbers in comments are
 * offsets of MODHSYN.IRX functions whose behaviour is reproduced. */
#include "runtime/ps2_hsyn.h"

#include <string.h>

#define VOICES_PER_CORE (PS2_HSYN_VOICES / 2)

static const uint32_t rev_size[PS2_HSYN_REV_MODES];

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
    for (int c = 0; c < 16; ++c) { h->mch[c].vol = 0x80; h->mch[c].expr = 0x80; } /* 0x760 */
    for (int c = 0; c < 2; ++c) h->rev[c].size = rev_size[0] * 4u; /* amInitSPU2: mode 0 (off), depth 0 */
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

/* one envelope tick per output sample, as psx-spx "Envelope Operation
 * depending on Shift/Step/Mode/Direction" describes it:
 *   step = 7 - step field (negated with NOT when decreasing: -8..-5),
 *          << max(0, 11 - shift);
 *   counter += 0x8000 >> max(0, shift - 11); one step when bit 15 is set;
 *   exponential and rising above 0x6000: shift < 10 -> step / 4,
 *          shift 10 -> step and increment / 2, shift >= 11 -> increment / 4;
 *   exponential and falling: step x level / 0x8000;
 *   increment at least 1, except shift 31 with step field 3 (never steps).
 * The decay (4 bits) and release (5 bits) shift fields are used as they are,
 * with the step field 0 (-8). ISSUE-108 / DEC-088: they were taken x 4 before
 * (decay and release far too slow, and a shift past 31 bits).
 * FR : un pas d'enveloppe ADSR par échantillon, règles de psx-spx. Les
 * champs « shift » du decay et du release sont pris tels quels (ils étaient
 * multipliés par 4 avant DEC-088 : fins de notes beaucoup trop longues). */
static void env_step(Ps2HsynVoice* v) {
    uint32_t exp, dec, shift, sv; /* sv: step field 0..3 */
    switch (v->env_phase) {
    case 0:
        exp = v->adsr1 >> 15; dec = 0; shift = (v->adsr1 >> 10) & 0x1fu; sv = (v->adsr1 >> 8) & 3u;
        break;
    case 1:
        exp = 1; dec = 1; shift = (v->adsr1 >> 4) & 0xfu; sv = 0;
        break;
    case 2:
        exp = v->adsr2 >> 15; dec = (v->adsr2 >> 14) & 1u; shift = (v->adsr2 >> 8) & 0x1fu; sv = (v->adsr2 >> 6) & 3u;
        break;
    default:
        exp = (v->adsr2 >> 5) & 1u; dec = 1; shift = v->adsr2 & 0x1fu; sv = 0;
        break;
    }
    int32_t step = 7 - (int32_t)sv;
    if (dec) step = ~step;
    if (shift < 11) step *= 1 << (11 - shift);
    uint32_t inc = 0x8000u >> (shift > 11 ? shift - 11 : 0); /* shift - 11 <= 20 */
    if (exp && !dec && v->env > 0x6000) {
        if (shift < 10) step /= 4;
        else if (shift >= 11) inc /= 4;
        else { step /= 2; inc /= 2; }
    } else if (exp && dec) {
        step = (int32_t)(((int64_t)step * v->env) >> 15);
    }
    if (inc == 0 && (sv | shift << 2) != 0x7fu) inc = 1;
    v->env_counter += inc;
    if (!(v->env_counter & 0x8000u)) return;
    v->env_counter = 0;
    int32_t e = v->env + step;
    v->env = e > 0x7fff ? 0x7fff : e < 0 ? 0 : e;
    if (v->env_phase == 0 && v->env >= 0x7fff) { v->env_phase = 1; v->env_counter = 0; }
    else if (v->env_phase == 1 && v->env <= (int32_t)(((v->adsr1 & 0xfu) + 1u) * 0x800u)) { v->env_phase = 2; v->env_counter = 0; }
    else if (v->env_phase == 3 && v->env == 0) v->on = 0;
}

static int32_t amp(uint16_t reg) { return (int16_t)(uint16_t)(reg << 1); } /* fixed volume: bits 0-14 = volume / 2 */

/* ---- reverb (jalon 5.41, DEC-066) -------------------------------------------
 * LIBSD.IRX data 0x4158: work size of each mode in units of 8 bytes
 * (SetEffectAttr 0x91c: ESA = EEA - (size x 8 - 1)); data 0x4180: 0x44-byte
 * presets, a mask word (0: every register) then the 32 registers in the psx-spx
 * order. 0x12c writes the address ones (fields 0-1, 10-29) shifted left by 2
 * as 32-bit SPU2 addresses in 16-bit units (0x100): the same byte distances
 * as psx-spx's "address / 8" registers, kept here in that unit. */
static const uint32_t rev_size[PS2_HSYN_REV_MODES] = {0x2, 0x4d8, 0x3e8, 0x908, 0xdfc, 0x15bc, 0x1ed8, 0x3008, 0x3008, 0x780};
static const uint16_t rev_preset[PS2_HSYN_REV_MODES][32] = {
    {0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0001, 0x0001, 0x0000, 0x0000, 0x0000, 0x0000,
     0x0000, 0x0000, 0x0001, 0x0001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000},
    {0x007d, 0x005b, 0x6d80, 0x54b8, 0xbed0, 0x0000, 0x0000, 0xba80, 0x5800, 0x5300, 0x04d6, 0x0333, 0x03f0, 0x0227, 0x0374, 0x01ef,
     0x0336, 0x01b7, 0x0335, 0x01b6, 0x0334, 0x01b5, 0x0334, 0x01b5, 0x0334, 0x01b5, 0x01b4, 0x0136, 0x00b8, 0x005c, 0x8000, 0x8000},
    {0x0033, 0x0025, 0x70f0, 0x4fa8, 0xbce0, 0x4410, 0xc0f0, 0x9c00, 0x5280, 0x4ec0, 0x03e4, 0x031b, 0x03a4, 0x02af, 0x0372, 0x0266,
     0x031c, 0x025d, 0x025c, 0x018e, 0x022f, 0x0135, 0x01d2, 0x00b7, 0x018f, 0x00b5, 0x00b4, 0x0080, 0x004c, 0x0026, 0x8000, 0x8000},
    {0x00b1, 0x007f, 0x70f0, 0x4fa8, 0xbce0, 0x4510, 0xbef0, 0xb4c0, 0x5280, 0x4ec0, 0x0904, 0x076b, 0x0824, 0x065f, 0x07a2, 0x0616,
     0x076c, 0x05ed, 0x05ec, 0x042e, 0x050f, 0x0305, 0x0462, 0x02b7, 0x042f, 0x0265, 0x0264, 0x01b2, 0x0100, 0x0080, 0x8000, 0x8000},
    {0x00e3, 0x00a9, 0x6f60, 0x4fa8, 0xbce0, 0x4510, 0xbef0, 0xa680, 0x5680, 0x52c0, 0x0dfb, 0x0b58, 0x0d09, 0x0a3c, 0x0bd9, 0x0973,
     0x0b59, 0x08da, 0x08d9, 0x05e9, 0x07ec, 0x04b0, 0x06ef, 0x03d2, 0x05ea, 0x031d, 0x031c, 0x0238, 0x0154, 0x00aa, 0x8000, 0x8000},
    {0x01a5, 0x0139, 0x6000, 0x5000, 0x4c00, 0xb800, 0xbc00, 0xc000, 0x6000, 0x5c00, 0x15ba, 0x11bb, 0x14c2, 0x10bd, 0x11bc, 0x0dc1,
     0x11c0, 0x0dc3, 0x0dc0, 0x09c1, 0x0bc4, 0x07c1, 0x0a00, 0x06cd, 0x09c2, 0x05c1, 0x05c0, 0x041a, 0x0274, 0x013a, 0x8000, 0x8000},
    {0x033d, 0x0231, 0x7e00, 0x5000, 0xb400, 0xb000, 0x4c00, 0xb000, 0x6000, 0x5400, 0x1ed6, 0x1a31, 0x1d14, 0x183b, 0x1bc2, 0x16b2,
     0x1a32, 0x15ef, 0x15ee, 0x1055, 0x1334, 0x0f2d, 0x11f6, 0x0c5d, 0x1056, 0x0ae1, 0x0ae0, 0x07a2, 0x0464, 0x0232, 0x8000, 0x8000},
    {0x0003, 0x0003, 0x7fff, 0x7fff, 0x0000, 0x0000, 0x0000, 0x8100, 0x0000, 0x0000, 0x1ffd, 0x0ffd, 0x1009, 0x0009, 0x0000, 0x0000,
     0x1009, 0x0009, 0x1fff, 0x1fff, 0x1ffe, 0x1ffe, 0x1ffe, 0x1ffe, 0x1ffe, 0x1ffe, 0x1008, 0x1004, 0x0008, 0x0004, 0x8000, 0x8000},
    {0x0003, 0x0003, 0x7fff, 0x7fff, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x1ffd, 0x0ffd, 0x1009, 0x0009, 0x0000, 0x0000,
     0x1009, 0x0009, 0x1fff, 0x1fff, 0x1ffe, 0x1ffe, 0x1ffe, 0x1ffe, 0x1ffe, 0x1ffe, 0x1008, 0x1004, 0x0008, 0x0004, 0x8000, 0x8000},
    {0x0017, 0x0013, 0x70f0, 0x4fa8, 0xbce0, 0x4510, 0xbef0, 0x8500, 0x5f80, 0x54c0, 0x0371, 0x02af, 0x02e5, 0x01df, 0x02b0, 0x01d7,
     0x0358, 0x026a, 0x01d6, 0x011e, 0x012d, 0x00b1, 0x011f, 0x0059, 0x01a0, 0x00e3, 0x0058, 0x0040, 0x0028, 0x0014, 0x8000, 0x8000},
};
/* psx-spx, "Reverb Buffer Resampling": 39-tap FIR on the input (48 -> 24 kHz)
 * and on the output (24 -> 48 kHz, zero-stuffed, so twice the gain ⚠). */
static const int16_t rev_fir[PS2_HSYN_REV_TAPS] = {
    -0x0001, 0, 0x0002, 0, -0x000a, 0, 0x0023, 0, -0x0067, 0, 0x010a, 0, -0x0268, 0, 0x0534, 0, -0x0b90, 0, 0x2806,
    0x4000, 0x2806, 0, -0x0b90, 0, 0x0534, 0, -0x0268, 0, 0x010a, 0, -0x0067, 0, 0x0023, 0, -0x000a, 0, 0x0002, 0, -0x0001};

enum { dAPF1, dAPF2, vIIR, vCOMB1, vCOMB2, vCOMB3, vCOMB4, vWALL, vAPF1, vAPF2, mLSAME, mRSAME, mLCOMB1, mRCOMB1,
       mLCOMB2, mRCOMB2, dLSAME, dRSAME, mLDIFF, mRDIFF, mLCOMB3, mRCOMB3, mLCOMB4, mRCOMB4, dLDIFF, dRDIFF,
       mLAPF1, mRAPF1, mLAPF2, mRAPF2, vLIN, vRIN };

uint32_t ps2_hsyn_rev_size(uint32_t mode) { return mode < PS2_HSYN_REV_MODES ? rev_size[mode] : 0; }
const uint16_t* ps2_hsyn_rev_preset(uint32_t mode) { return mode < PS2_HSYN_REV_MODES ? rev_preset[mode] : 0; }

static int32_t sat16(Ps2Hsyn* h, int32_t x) {
    if (x > 0x7fff) { ++h->rev_clips; return 0x7fff; }
    if (x < -0x8000) { ++h->rev_clips; return -0x8000; }
    return x;
}
static int32_t rvol(const Ps2HsynReverb* r, int i) { return (int16_t)r->reg[i]; }
/* sample at buffer address + a (16-bit units), wrapped within ESA..EEA */
static int16_t* rat(Ps2HsynReverb* r, int64_t a) {
    int64_t i = ((int64_t)r->pos + a) % (int64_t)r->size;
    return &r->buf[i < 0 ? i + r->size : i];
}
static int64_t raddr(const Ps2HsynReverb* r, int i) { return (int64_t)r->reg[i] * 4; } /* 8 bytes = 4 samples */
static int32_t rmul(int32_t a, int32_t v) { return (a * v) >> 15; }

/* One step of the psx-spx "SPU Reverb Formula" (24 kHz), in / out 16-bit. */
static void reverb_step(Ps2Hsyn* h, Ps2HsynReverb* r, const int32_t in[2], int32_t out[2]) {
    static const int ms[2] = {mLSAME, mRSAME}, ds[2] = {dLSAME, dRSAME};
    static const int md[2] = {mLDIFF, mRDIFF}, dd[2] = {dRDIFF, dLDIFF}; /* different side: crossed */
    static const int c1[2] = {mLCOMB1, mRCOMB1}, c2[2] = {mLCOMB2, mRCOMB2}, c3[2] = {mLCOMB3, mRCOMB3}, c4[2] = {mLCOMB4, mRCOMB4};
    static const int a1[2] = {mLAPF1, mRAPF1}, a2[2] = {mLAPF2, mRAPF2};
    int32_t vin[2] = {rmul(in[0], rvol(r, vLIN)), rmul(in[1], rvol(r, vRIN))};
    int32_t wall = rvol(r, vWALL), iir = rvol(r, vIIR);
    for (int s = 0; s < 2; ++s) {
        int32_t prev = *rat(r, raddr(r, ms[s]) - 1);
        *rat(r, raddr(r, ms[s])) = (int16_t)sat16(h, rmul(vin[s] + rmul(*rat(r, raddr(r, ds[s])), wall) - prev, iir) + prev);
    }
    for (int s = 0; s < 2; ++s) {
        int32_t prev = *rat(r, raddr(r, md[s]) - 1);
        *rat(r, raddr(r, md[s])) = (int16_t)sat16(h, rmul(vin[s] + rmul(*rat(r, raddr(r, dd[s])), wall) - prev, iir) + prev);
    }
    for (int s = 0; s < 2; ++s) {
        int32_t o = rmul(*rat(r, raddr(r, c1[s])), rvol(r, vCOMB1)) + rmul(*rat(r, raddr(r, c2[s])), rvol(r, vCOMB2)) +
                    rmul(*rat(r, raddr(r, c3[s])), rvol(r, vCOMB3)) + rmul(*rat(r, raddr(r, c4[s])), rvol(r, vCOMB4));
        int32_t t = *rat(r, raddr(r, a1[s]) - raddr(r, dAPF1));
        o -= rmul(t, rvol(r, vAPF1));
        *rat(r, raddr(r, a1[s])) = (int16_t)sat16(h, o);
        o = rmul(o, rvol(r, vAPF1)) + t;
        t = *rat(r, raddr(r, a2[s]) - raddr(r, dAPF2));
        o -= rmul(t, rvol(r, vAPF2));
        *rat(r, raddr(r, a2[s])) = (int16_t)sat16(h, o);
        out[s] = rmul(o, rvol(r, vAPF2)) + t;
    }
    r->pos = (r->pos + 1) % r->size;
    ++h->rev_steps;
}

static int32_t fir(const int32_t* hist, uint32_t at) { /* hist[at - 1] is the newest sample */
    int64_t acc = 0;
    for (uint32_t k = 0; k < PS2_HSYN_REV_TAPS; ++k) acc += (int64_t)rev_fir[k] * hist[(at + PS2_HSYN_REV_TAPS - 1 - k) % PS2_HSYN_REV_TAPS];
    return (int32_t)(acc >> 15);
}

/* Frame f of core c: its wet input enters the resampler; on even frames the
 * reverb steps; the upsampled output, scaled by EVOL, joins the core's dry mix. */
static void reverb_frame(Ps2Hsyn* h, uint32_t c, uint64_t f) {
    Ps2HsynReverb* r = &h->rev[c];
    const int32_t* w = h->wet[f % PS2_HSYN_RING][c];
    uint32_t at = r->hist_at;
    r->in_hist[0][at] = w[0];
    r->in_hist[1][at] = w[1];
    at = (at + 1) % PS2_HSYN_REV_TAPS;
    int32_t y[2] = {0, 0};
    if (!(f & 1)) {
        int32_t in[2];
        for (int s = 0; s < 2; ++s) in[s] = sat16(h, fir(r->in_hist[s], at));
        reverb_step(h, r, in, y);
    }
    r->out_hist[0][r->hist_at] = y[0];
    r->out_hist[1][r->hist_at] = y[1];
    r->hist_at = at;
    int32_t* o = h->ring[f % PS2_HSYN_RING][c];
    for (int s = 0; s < 2; ++s) o[s] += rmul(2 * fir(r->out_hist[s], at), r->evol[s]);
}

int ps2_hsyn_set_reverb(Ps2Hsyn* h, uint32_t core, uint32_t mode, uint16_t depth_l, uint16_t depth_r, uint64_t frame) {
    uint32_t m = mode & ~0x100u;
    if (core > 1 || m >= PS2_HSYN_REV_MODES) { ++h->rev_bad_mode; return -100; }
    ps2_hsyn_render_to(h, frame);
    Ps2HsynReverb* r = &h->rev[core];
    uint32_t size = rev_size[m] * 4u;
    if (mode & 0x100u) { /* sceSdClearEffectWorkArea (0x650) */
        memset(r->buf, 0, sizeof r->buf);
        memset(r->in_hist, 0, sizeof r->in_hist);
        memset(r->out_hist, 0, sizeof r->out_hist);
    }
    if (r->size != size) r->pos = 0; /* new ESA: the buffer address starts there (psx-spx) */
    r->mode = m;
    r->size = size;
    memcpy(r->reg, rev_preset[m], sizeof r->reg);
    r->evol[0] = (int16_t)depth_l;
    r->evol[1] = (int16_t)depth_r;
    ++h->rev_sets;
    return 0;
}

static Ps2HsynAux aux;
void ps2_hsyn_aux(const Ps2HsynAux* a) {
    if (a) aux = *a;
    else memset(&aux, 0, sizeof aux);
}
void ps2_hsyn_aux_tag(Ps2Hsyn* h, int port, int was, int tag, int (*want)(uint32_t d1)) {
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
        Ps2HsynVoice* v = &h->v[i];
        if (v->on && !v->midi && v->aux == was && (port < 0 || v->port == port) && (!want || want(v->d1))) v->aux = (uint8_t)tag;
    }
}

void ps2_hsyn_render_to(Ps2Hsyn* h, uint64_t frame) {
    if (!h->started) { h->started = 1; h->rendered = frame; return; }
    if (frame <= h->rendered) return;
    uint64_t from = h->rendered, keep = frame > PS2_HSYN_RING ? frame - PS2_HSYN_RING : 0;
    for (uint64_t f = from > keep ? from : keep; f < frame; ++f) {
        memset(h->ring[f % PS2_HSYN_RING], 0, sizeof h->ring[0]);
        h->aux[f % PS2_HSYN_RING] = 0;
        memset(h->wet[f % PS2_HSYN_RING], 0, sizeof h->wet[0]);
    }
    uint32_t sounding = 0;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
        Ps2HsynVoice* v = &h->v[i];
        if (!v->on) continue;
        ++sounding;
        int32_t vl = amp(v->vol_reg[0]), vr = amp(v->vol_reg[1]);
        int32_t al = (v->mix & 1) ? vl : 0, ar = (v->mix & 2) ? vr : 0;
        int32_t el = (v->mix & 4) ? vl : 0, er = (v->mix & 8) ? vr : 0; /* VMIXEL / VMIXER */
        for (uint64_t f = from; f < frame && v->on; ++f) {
            int32_t s = v->prev + (((v->cur - v->prev) * (int32_t)(v->counter & 0xfffu)) >> 12); /* ⚠ linear, not the SPU2's 4-point gaussian */
            s = (s * v->env) >> 15;
            if (f >= keep) {
                int32_t* o = h->ring[f % PS2_HSYN_RING][v->core];
                o[0] += (s * al) >> 15;
                o[1] += (s * ar) >> 15;
                int32_t* w = h->wet[f % PS2_HSYN_RING][v->core];
                w[0] += (s * el) >> 15;
                w[1] += (s * er) >> 15;
                if (v->aux) h->aux[f % PS2_HSYN_RING] += (s * ((vl < 0 ? -vl : vl) + (vr < 0 ? -vr : vr))) >> 17; /* room for several at once */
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
    for (uint32_t c = 0; c < 2; ++c) {
        if (!h->rev[c].mode) continue;
        for (uint64_t f = from > keep ? from : keep; f < frame; ++f) reverb_frame(h, c, f);
    }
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
    if (!aux.out) return;
    int16_t mono[256];
    for (uint32_t i = 0; i < n;) {
        uint32_t k = 0;
        for (; k < 256 && i < n; ++k, ++i) {
            const uint64_t f = end - n + i;
            const int lost = end < n || f + PS2_HSYN_RING < h->rendered || f >= h->rendered;
            const int64_t x = lost ? 0 : (int64_t)h->aux[f % PS2_HSYN_RING] * (gain[0] > gain[2] ? gain[0] : gain[2]) >> 15;
            mono[k] = (int16_t)(x > 0x7fff ? 0x7fff : x < -0x8000 ? -0x8000 : x);
        }
        aux.out(aux.user, mono, k);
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
static void voice_pan(const Ps2Hsyn* h, Ps2HsynVoice* v, int32_t entry_pan, int32_t pv) {
    v->pan_l = v->pan_r = 0x80;
    /* FR : en mono (sceHSyn_SetOutputMode 0), la voix reste centrée. */
    if (h->mono) { v->phase = 1; return; } /* 0x4b30: byte 0xf0c0 set -> both sides 0x80 (phase 1 from 0x5c00) */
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

static void voice_start(Ps2Hsyn* h, Ps2HsynVoice* v, uint32_t ssa) {
    v->addr = v->lsa = ssa & (h->spu_size - 1) & ~15u; /* SSA */
    voice_block(h, v);
    v->cur = voice_next(h, v);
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
    v->mix = (uint8_t)(u8at(h, e + 0xd) & 0xfu); /* 0x5650-0x5820: bits 0-3 -> VMIXL, VMIXR, VMIXEL, VMIXER */
    v->adsr1 = (uint16_t)u16at(h, e + 0xe);
    v->adsr2 = (uint16_t)u16at(h, e + 0x10);
    v->pitch = ps2_hsyn_pitch(rate, mod);
    v->base_vol = (uint16_t)(u8at(h, e + 3) * (vel ? vel : 1)); /* curve 0: identity (0x8f04), velocity 0 counts as 1 */
    int32_t pv = d3 == 0x80 ? 0 : (int8_t)d3 - 0x40; /* 0x52b0 */
    if (pv < -0x3f) pv = -0x3f;
    voice_pan(h, v, (int32_t)u8at(h, e + 4), pv);
    voice_volume(h, v);
    voice_start(h, v, b->bd + bd_off);
    ++h->note_ons;
    if (aux.pick) v->aux = (uint8_t)aux.pick(aux.user, h, port, d1);
}

static void key_off(Ps2HsynVoice* v) {
    if (!v->on || v->released) return;
    v->released = 1;
    v->env_phase = 3;
    v->env_counter = 0;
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

/* ---- MODHSYN, MIDI port (DEC-071) --------------------------------------------
 * Port 15 reads raw MIDI bytes (0x15cc). Its bank (record 0, sceHSyn_Load) is
 * an HD with "Prog" instruments: program -> splits (note range) -> Sset
 * (velocity range) -> Smpl (velocity range, sound) -> Vagi (sample). */

int ps2_hsyn_midi_put(Ps2Hsyn* h, const uint8_t* b, uint32_t n) {
    if (n > PS2_HSYN_STREAM - h->midi_n) { ++h->midi_overruns; return -1; }
    memcpy(h->midi_in + h->midi_n, b, n);
    h->midi_n += n;
    h->midi_bytes += n;
    return 0;
}

/* LIBSD.IRX data 0x4860 (12 semitones) and 0x4878 (128 steps of 1/128) */
static const uint16_t n2p_semi[12] = {0x8000, 0x879c, 0x8fac, 0x9837, 0xa145, 0xaadc, 0xb504, 0xbfc8, 0xcb2f, 0xd744, 0xe411, 0xf1a1};
static const uint16_t n2p_fine[128] = {
    0x8000, 0x800e, 0x801d, 0x802c, 0x803b, 0x804a, 0x8058, 0x8067, 0x8076, 0x8085, 0x8094, 0x80a3, 0x80b1, 0x80c0, 0x80cf, 0x80de,
    0x80ed, 0x80fc, 0x810b, 0x811a, 0x8129, 0x8138, 0x8146, 0x8155, 0x8164, 0x8173, 0x8182, 0x8191, 0x81a0, 0x81af, 0x81be, 0x81cd,
    0x81dc, 0x81eb, 0x81fa, 0x8209, 0x8218, 0x8227, 0x8236, 0x8245, 0x8254, 0x8263, 0x8272, 0x8282, 0x8291, 0x82a0, 0x82af, 0x82be,
    0x82cd, 0x82dc, 0x82eb, 0x82fa, 0x830a, 0x8319, 0x8328, 0x8337, 0x8346, 0x8355, 0x8364, 0x8374, 0x8383, 0x8392, 0x83a1, 0x83b0,
    0x83c0, 0x83cf, 0x83de, 0x83ed, 0x83fd, 0x840c, 0x841b, 0x842a, 0x843a, 0x8449, 0x8458, 0x8468, 0x8477, 0x8486, 0x8495, 0x84a5,
    0x84b4, 0x84c3, 0x84d3, 0x84e2, 0x84f1, 0x8501, 0x8510, 0x8520, 0x852f, 0x853e, 0x854e, 0x855d, 0x856d, 0x857c, 0x858b, 0x859b,
    0x85aa, 0x85ba, 0x85c9, 0x85d9, 0x85e8, 0x85f8, 0x8607, 0x8617, 0x8626, 0x8636, 0x8645, 0x8655, 0x8664, 0x8674, 0x8683, 0x8693,
    0x86a2, 0x86b2, 0x86c1, 0x86d1, 0x86e0, 0x86f0, 0x8700, 0x870f, 0x871f, 0x872e, 0x873e, 0x874e, 0x875d, 0x876d, 0x877d, 0x878c};

uint16_t ps2_hsyn_note2pitch(uint32_t center_note, uint32_t center_fine, uint32_t note, int32_t fine) {
    int32_t f = (int16_t)fine + (int32_t)(center_fine & 0xffffu);
    int32_t q = f / 128; /* sra 7 after + 0x7f for a negative sum: rounded towards 0 */
    int32_t n = (int16_t)(uint16_t)((note & 0xffffu) + (uint32_t)q - (center_note & 0xffffu));
    f -= q * 128;
    int32_t oct = n / 12, sh = oct - 2;
    int32_t r = (int16_t)(n - oct * 12);
    if (r < 0 || (r == 0 && f < 0)) { r += 12; sh = oct - 3; }
    if (f < 0) { r = r - 1 + q; f += (q + 1) * 128; } /* as LIBSD writes it (q again ⚠: unreachable from MODHSYN, which sends f >= 0) */
    if (r < 0 || r > 11 || f < 0 || f > 127) return 0; /* LIBSD would read outside its tables ⚠ */
    uint32_t p = (uint32_t)n2p_semi[r] * n2p_fine[f] >> 16;
    sh = (int16_t)sh;
    if (sh < 0) { /* rounded right shift; MIPS shifts use 5 bits */
        uint32_t s = (uint32_t)-sh;
        p = (p + (1u << ((s - 1u) & 31u))) >> (s & 31u);
    }
    return (uint16_t)p;
}

/* 0x9f8 / 0xa54: controller value x 128 / 127 (0x81020409 multiply) */
static uint8_t cc_scale(uint32_t val) {
    int32_t x = (int32_t)(val & 0xffu) << 7;
    int32_t hi = (int32_t)(((int64_t)x * (int32_t)0x81020409) >> 32);
    return (uint8_t)((hi + x) >> 6);
}

/* 0x43e8 (MIDI voice, v +0x59 = 0): note and fine to the pitch register */
static void midi_pitch(Ps2HsynVoice* v) {
    int32_t fine = v->bend_fine + v->fine, note = v->note_t;
    if (fine < 0) { /* 0x4554: into 0..127 with the note lowered */
        int32_t q = (fine + 0x7f) >> 7;
        note += q;
        fine -= q * 128;
        if (fine) { fine += 0x80; --note; }
    }
    uint32_t p = (uint32_t)ps2_hsyn_note2pitch(v->base, 0, (uint32_t)note & 0xffffu, (int16_t)fine) * v->k >> 16;
    v->pitch = (uint16_t)(p > 0x3fff ? 0x3fff : p);
}

/* 0x45f0: bend of the channel x range of the split (down or up) >> 13 */
static void midi_bend(Ps2HsynVoice* v, int32_t bend) {
    v->bend_fine = (int16_t)(((int32_t)(bend < 0 ? v->bend_dn : v->bend_up) * bend) / 8192);
}

/* 0x484c then 0x4644: v +0x18 = volume x expression x v +0x16 >> 14 */
static void midi_volume(Ps2Hsyn* h, Ps2HsynVoice* v) {
    const Ps2HsynMidiCh* c = &h->mch[v->ch];
    v->base_vol = (uint16_t)((uint32_t)c->vol * c->expr * v->bank_vol >> 14);
    voice_volume(h, v);
}

/* 0x4b14, clamped mode (program +0xc bit 0 clear, as in every Prog bank of the
 * game): pan of the bank + pan of the channel, no folding */
static void midi_pan(Ps2Hsyn* h, Ps2HsynVoice* v) {
    int32_t cp = h->mch[v->ch].pan;
    if (cp > 0x3f) cp = 0x3f;
    if (cp < -0x3f) cp = -0x3f;
    int32_t p = (int32_t)v->bank_pan + cp - 0x40;
    v->pan_l = v->pan_r = 0x80;
    v->phase = 1;
    if (h->mono) return; /* 0x4b30: centred in mono */
    if (p > 0) v->pan_l = (uint8_t)(p >= 0x3f ? 0 : ((0x3f - p) << 7) / 0x3f);
    else if (p < 0) v->pan_r = (uint8_t)(p <= -0x3f ? 0 : ((p + 0x3f) << 7) / 0x3f);
}

static int32_t s8at(const Ps2Hsyn* h, uint32_t a) { return (int8_t)(uint8_t)u8at(h, a); }
static uint32_t abs8(const Ps2Hsyn* h, uint32_t a) { int32_t x = s8at(h, a); return (uint32_t)(x < 0 ? -x : x); }

/* chunk of the port's HD: Head +0x14 Prog, +0x18 Sset, +0x1c Smpl, +0x20 Vagi; 0 if none */
static uint32_t hd_chunk(const Ps2Hsyn* h, uint32_t hd, uint32_t field) {
    if (!in_iop(h, hd, 0x38)) return 0;
    uint32_t o = u32at(h, hd + 0x10 + field);
    if (o == 0xffffffffu || !in_iop(h, hd + o, 0x10)) return 0;
    return hd + o;
}
/* entry i of a chunk (offset table at +0x10, highest index at +0xc); 0 if none */
static uint32_t chunk_entry(const Ps2Hsyn* h, uint32_t chunk, uint32_t i, uint32_t size) {
    if (!chunk || i > u32at(h, chunk + 0xc) || !in_iop(h, chunk + 0x10 + 4 * i, 4)) return 0;
    uint32_t o = u32at(h, chunk + 0x10 + 4 * i);
    if (o == 0xffffffffu || !in_iop(h, chunk + o, size)) return 0;
    return chunk + o;
}

/* 0x7dc: program of the channel, from bank record `bank` of the port (only
 * record 0 is loaded by AMSOUND) */
static void midi_program(Ps2Hsyn* h, uint32_t ch, uint32_t prog) {
    Ps2HsynMidiCh* c = &h->mch[ch];
    const struct Ps2HsynBank* b = &h->bank[PS2_HSYN_MIDI_PORT];
    uint32_t e = 0;
    ++h->midi_progs;
    if (c->bank == 0 && b->loaded) {
        e = chunk_entry(h, hd_chunk(h, b->hd, 0x14), prog, 0x24);
        if (e && u8at(h, e + 4) == 0) e = 0; /* no split */
    }
    if (!e) ++h->midi_prog_fail;
    c->prog = e;
}

/* 0x65bc then 0x3b94: note-on, one voice per split and sample that match */
static void midi_note_on(Ps2Hsyn* h, uint32_t ch, uint32_t note, uint32_t vel) {
    Ps2HsynMidiCh* c = &h->mch[ch];
    const struct Ps2HsynBank* b = &h->bank[PS2_HSYN_MIDI_PORT];
    ++h->midi_note_ons;
    if (!c->prog || !b->loaded) { ++h->midi_no_prog; return; }
    uint32_t pe = c->prog, sset = hd_chunk(h, b->hd, 0x18), smpl = hd_chunk(h, b->hd, 0x1c), vagi = hd_chunk(h, b->hd, 0x20);
    uint32_t nsplit = u8at(h, pe + 4), sp = pe + u32at(h, pe);
    if ((u8at(h, pe + 0xc) & 1) || u8at(h, pe + 0xe) || u8at(h, pe + 0xf)) ++h->midi_unsupported; /* folded pan mode, LFO waves */
    int found = 0;
    for (uint32_t s = 0; s < nsplit; ++s, sp += 0x14) { /* 0x6ac4: fixed stride (program +5 not read) */
        if (!in_iop(h, sp, 0x14)) { ++h->fail_lookup; return; }
        if ((u8at(h, sp + 2) & 0x7fu) > note || (u8at(h, sp + 4) & 0x7fu) < note) continue;
        uint32_t se = chunk_entry(h, sset, u16at(h, sp), 4);
        if (!se) continue;
        if (vel < u8at(h, se + 1) || vel > u8at(h, se + 2)) continue;
        uint32_t nsm = u8at(h, se + 3);
        if (!in_iop(h, se + 4, 2 * nsm)) { ++h->fail_lookup; continue; }
        for (uint32_t m = 0; m < nsm; ++m) {
            uint32_t me = chunk_entry(h, smpl, u16at(h, se + 4 + 2 * m), 0x2a);
            if (!me) continue;
            if ((u8at(h, me + 2) & 0x7fu) > vel || (u8at(h, me + 4) & 0x7fu) < vel) continue;
            uint32_t vag = chunk_entry(h, vagi, u16at(h, me), 8);
            if (!vag) { ++h->fail_sample; continue; } /* no sample: noise voice, not reproduced ⚠ */
            found = 1;
            /* not used by the game's 119 Prog banks: counted, not reproduced */
            if (u8at(h, se) || u8at(h, me + 5) || u8at(h, me + 8) || u8at(h, me + 0xe) || u8at(h, me + 0x28) ||
                (u8at(h, me + 4) & 0x80u) || (u8at(h, me + 2) & 0x80u) || (u8at(h, sp + 2) & 0x80u) || (u8at(h, sp + 4) & 0x80u))
                ++h->midi_unsupported;
            for (uint32_t kf = 0x16; kf < 0x20; kf += 2) if (u8at(h, me + kf)) { ++h->midi_unsupported; break; }
            uint32_t attr = u8at(h, me + 0x29);
            uint16_t prio = (uint16_t)u8at(h, me + 0xf); /* + port priority (env +0 = 0) */
            Ps2HsynVoice* v = alloc_voice(h, attr & 0x30u, prio);
            if (!v) { ++h->drops; continue; }
            int core = (int)(v - h->v) / VOICES_PER_CORE;
            memset(v, 0, sizeof *v);
            v->on = 1;
            v->midi = 1;
            v->pending = 1;
            v->port = PS2_HSYN_MIDI_PORT; v->ch = (uint8_t)ch; v->d1 = (uint8_t)note;
            v->core = (uint8_t)core;
            v->id = 0xff;
            v->prio = prio;
            v->age = ++h->next_age;
            v->mix = (uint8_t)(attr & 0xfu);
            v->adsr1 = (uint16_t)u16at(h, me + 0x12);
            v->adsr2 = (uint16_t)u16at(h, me + 0x14);
            /* pitch: 0x3ec4 (rate), 0x43e8 */
            v->k = (uint32_t)(((uint64_t)(u16at(h, vag + 4) << 16) * 0x057619F1u) >> 42);
            v->base = (uint8_t)u8at(h, me + 0xb);
            v->note_t = (int16_t)((int32_t)note + s8at(h, pe + 8) + s8at(h, sp + 0x12));
            v->fine = (int16_t)(s8at(h, pe + 9) + s8at(h, me + 0xc) + s8at(h, sp + 0x13));
            v->bend_dn = (uint16_t)u16at(h, sp + 6);
            v->bend_up = (uint16_t)u16at(h, sp + 8);
            midi_bend(v, c->bend);
            midi_pitch(v);
            /* volume: 0x3d78 (velocity curve 0: identity), 0x4c68 (no crossfade: 0x10000) */
            int32_t prod = (int32_t)(u8at(h, pe + 6) * u8at(h, sp + 0x10) * u8at(h, me + 0x10) * vel);
            v->bank_vol = (uint16_t)(prod / 16384);
            /* pan: 0x3dd4 key follow, 0x4a40 clamped mode */
            int32_t kf = ((int32_t)note - (int32_t)u8at(h, sp + 0xf)) * s8at(h, sp + 0xe) +
                         ((int32_t)note - (int32_t)u8at(h, pe + 0xb)) * s8at(h, pe + 0xa);
            int32_t bp = (int32_t)abs8(h, pe + 7) - 0x80 + (int32_t)abs8(h, sp + 0x11) + (int32_t)abs8(h, me + 0xd) + kf / 12;
            v->bank_pan = (uint8_t)(bp < 0 ? 0 : bp > 0x7f ? 0x7f : bp);
            midi_pan(h, v);
            midi_volume(h, v);
            voice_start(h, v, b->bd + u32at(h, vag));
            ++h->midi_voices;
        }
    }
    if (!found) ++h->midi_no_split;
}

/* a voice the pedal or a note-off lets go: freed if not keyed on yet (0x5e60), else key-off */
static void midi_release(Ps2Hsyn* h, Ps2HsynVoice* v) {
    if (v->pending) { v->on = 0; v->env = 0; ++h->midi_freed; return; }
    v->sustained = 0;
    key_off(v);
}

/* 0x5cb4: note-off of the channel's keyed voices of that note */
static void midi_note_off(Ps2Hsyn* h, uint32_t ch, uint32_t note) {
    ++h->midi_note_offs;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
        Ps2HsynVoice* v = &h->v[i];
        if (!v->on || !v->midi || v->ch != ch || v->d1 != note || v->released || v->sustained) continue;
        if (h->mch[ch].sustain) v->sustained = 1; /* 0x5d4c: held, still keyed on at the tick */
        else midi_release(h, v);
    }
}

static void midi_controller(Ps2Hsyn* h, uint32_t ch, uint32_t cc, uint32_t val);

/* channel state changed: its voices follow (keyed, held and released: 0x93c, 0x8f4, 0xd1c) */
static void midi_update(Ps2Hsyn* h, uint32_t ch, int what) {
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
        Ps2HsynVoice* v = &h->v[i];
        if (!v->on || !v->midi || v->ch != ch) continue;
        if (what == 1) midi_pan(h, v);
        if (what == 2) { midi_bend(v, h->mch[ch].bend); midi_pitch(v); continue; }
        midi_volume(h, v);
    }
}

/* 0x1130: controllers (jump table at data 0xb280) */
static void midi_controller(Ps2Hsyn* h, uint32_t ch, uint32_t cc, uint32_t val) {
    Ps2HsynMidiCh* c = &h->mch[ch];
    ++h->midi_cc[cc & 0x7fu];
    switch (cc) {
    case 0: c->bank = (uint8_t)val; return;
    case 7: case 11: { /* 0x9f8 / 0xa54 */
        uint8_t x = cc_scale(val);
        uint8_t* f = cc == 7 ? &c->vol : &c->expr;
        if (*f != x) { *f = x; midi_update(h, ch, 0); }
        return;
    }
    case 10: { /* 0xc98 */
        int32_t p = (int32_t)(val & 0xffu) - 0x40;
        if ((int8_t)p < -0x3f) p = -0x3f;
        if (c->pan != (int8_t)p) { c->pan = (int8_t)p; midi_update(h, ch, 1); }
        return;
    }
    case 64: /* 0x5f94 */
        if (val) { c->sustain = (uint8_t)val; return; }
        if (!c->sustain) return;
        c->sustain = 0;
        for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
            Ps2HsynVoice* v = &h->v[i];
            if (v->on && v->midi && v->ch == ch && v->sustained) midi_release(h, v);
        }
        return;
    case 120: /* 0x6214: quick release (ADSR2 0xc021), voice given back */
        for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
            Ps2HsynVoice* v = &h->v[i];
            if (!v->on || !v->midi || v->ch != ch) continue;
            if (v->pending) { v->on = 0; v->env = 0; ++h->midi_freed; continue; } /* 0x62f4: out of the key-on list */
            v->adsr2 = 0xc021;
            v->sustained = 0;
            key_off(v);
        }
        return;
    case 121: /* 0x10b0 */
        midi_controller(h, ch, 64, 0);
        if (c->bend) { c->bend = 0; midi_update(h, ch, 2); }
        midi_controller(h, ch, 7, 0x7f);
        midi_controller(h, ch, 10, 0x40);
        midi_controller(h, ch, 11, 0x7f);
        return;
    case 123: /* 0x60d4: keyed and held voices */
        for (int i = 0; i < PS2_HSYN_VOICES; ++i) {
            Ps2HsynVoice* v = &h->v[i];
            if (v->on && v->midi && v->ch == ch && !v->released) midi_release(h, v);
        }
        return;
    default: /* 1, 2 (LFO depths: LFOs are off), 5, 65, 84 (portamento), 6 / 98 / 99 (NRPN): not reproduced */
        ++h->midi_unsupported;
        return;
    }
}

/* 0x12e8: one channel message */
static void midi_message(Ps2Hsyn* h, uint32_t st, uint32_t d1, uint32_t d2) {
    uint32_t ch = st & 0xfu;
    ++h->midi_msgs;
    switch (st & 0xf0u) {
    case 0x90:
        if (d2) { midi_note_on(h, ch, d1, d2); return; }
        midi_note_off(h, ch, d1);
        return;
    case 0x80: midi_note_off(h, ch, d1); return;
    case 0xb0: midi_controller(h, ch, d1, d2); return;
    case 0xc0: midi_program(h, ch, d1); return;
    case 0xe0: { /* 0x878: d1 LSB, d2 MSB */
        int32_t bend = (int32_t)((d2 & 0xffu) << 7) + (int32_t)(d1 & 0xffu) - 0x2000;
        ++h->midi_bends;
        if (h->mch[ch].bend != (int16_t)bend) { h->mch[ch].bend = (int16_t)bend; midi_update(h, ch, 2); }
        return;
    }
    default: return; /* a0 / d0: ignored by MODHSYN */
    }
}

/* 0x15cc: the stream; data bytes before a status are skipped, a message cut
 * by the end of the stream is dropped */
static void midi_stream(Ps2Hsyn* h) {
    static const uint8_t two[8] = {0, 1, 1, 1, 0, 0, 1, 0}; /* data 0xb5e0: 9x ax bx ex take two data bytes, 8x only one (its velocity is then skipped) */
    const uint8_t* b = h->midi_in;
    uint32_t i = 0, n = h->midi_n;
    while (i < n) {
        uint32_t st = b[i++];
        if (!(st & 0x80u)) continue;
        if (st < 0xf0u) {
            if (i >= n) return;
            uint32_t d1 = b[i++], d2 = 0;
            if (two[(st - 0x80u) >> 4]) { if (i >= n) return; d2 = b[i++]; }
            midi_message(h, st, d1, d2);
        } else if (st == 0xf0u) { /* SysEx: skipped up to f7 (0x1410 does nothing) */
            while (i < n && b[i++] != 0xf7u) {}
        } else if (st == 0xf9u || st == 0xfdu) { /* SE messages inside a MIDI stream (0x1418) */
            i += st == 0xf9u ? 4u : 6u;
            ++h->midi_other;
        }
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
    midi_stream(h); /* port 15, in MIDI mode (0x15cc) */
    h->midi_n = 0;
    /* 0x37a4: the voices noted on are keyed on, from this frame */
    for (int i = 0; i < PS2_HSYN_VOICES; ++i) h->v[i].pending = 0;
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

int ps2_hsyn_set_output_mode(Ps2Hsyn* h, uint32_t mode) {
    ++h->output_mode_sets;
    if (mode > 1) return -1; /* 0x2044: neither 0 nor 1 */
    h->mono = mode == 0;
    return 0;
}

void ps2_hsyn_set_volume(Ps2Hsyn* h, uint32_t port, uint16_t vol) {
    if (port >= PS2_HSYN_PORTS) return;
    h->port_vol[port] = vol;
    for (int i = 0; i < PS2_HSYN_VOICES; ++i)
        if (h->v[i].on && h->v[i].port == port) voice_volume(h, &h->v[i]); /* ⚠ applied at once, MODHSYN at its next tick */
}
