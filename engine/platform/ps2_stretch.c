/* FR : son etire ou raccourci sans changer la hauteur (DEC-175). */
#include "platform/ps2_stretch.h"

#include <math.h>
#include <string.h>

enum { FADE = PS2_STRETCH_FADE, LAG_MIN = PS2_STRETCH_LAG_MIN, LAG_MAX = PS2_STRETCH_LAG_MAX };

void ps2_stretch_init(Ps2Stretch* s) { memset(s, 0, sizeof *s); }

/* how well b goes on in place of a over the crossfade: normalised
 * correlation of the left + right sum, one frame in `step` */
static float likeness(const int16_t* a, const int16_t* b, uint32_t step) {
    float ab = 0, bb = 0;
    for (uint32_t i = 0; i < FADE; i += step) {
        const float x = (float)a[2 * i] + (float)a[2 * i + 1], y = (float)b[2 * i] + (float)b[2 * i + 1];
        ab += x * y;
        bb += y * y;
    }
    return ab / sqrtf(bb + 1.0f);
}

/* the lag whose piece at base + dir * lag looks most like the one at a */
static uint32_t best_lag(const int16_t* a, const int16_t* base, int dir, uint32_t lo, uint32_t hi) {
    uint32_t best = hi;
    float top = -1e30f;
    for (uint32_t l = lo; l <= hi; l += 4) {
        const float v = likeness(a, base + dir * 2 * (int)l, 4);
        if (v > top) { top = v; best = l; }
    }
    const uint32_t from = best > lo + 3 ? best - 3 : lo, to = best + 3 < hi ? best + 3 : hi;
    top = -1e30f;
    for (uint32_t l = from; l <= to; ++l) {
        const float v = likeness(a, base + dir * 2 * (int)l, 1);
        if (v > top) { top = v; best = l; }
    }
    return best;
}

static void crossfade(int16_t* out, const int16_t* a, const int16_t* b) {
    for (int i = 0; i < 2 * FADE; ++i) {
        const int w = i / 2; /* 0: all a (what follows the last frame played) */
        out[i] = (int16_t)((a[i] * (FADE - w) + b[i] * w) / FADE);
    }
}

static void remember(Ps2Stretch* s, const int16_t* in, uint32_t n) {
    if (n >= LAG_MAX) {
        memcpy(s->hist, in + 2 * (n - LAG_MAX), sizeof s->hist);
        s->have = LAG_MAX;
        return;
    }
    memmove(s->hist, s->hist + 2 * n, sizeof s->hist - 4u * n);
    memcpy(s->hist + 2 * (LAG_MAX - n), in, 4u * n);
    s->have = s->have + n < LAG_MAX ? s->have + n : LAG_MAX;
}

uint32_t ps2_stretch_run(Ps2Stretch* s, const int16_t* in, uint32_t n, int want, int16_t* out) {
    if (!n || n > PS2_STRETCH_IN_MAX) return 0;
    /* the room kept is that of one piece: no burst after a long quiet time */
    s->add_credit += (int32_t)n * PS2_STRETCH_ADD_PCT;
    if (s->add_credit > LAG_MAX * 100) s->add_credit = LAG_MAX * 100;
    s->cut_credit += (int32_t)n * PS2_STRETCH_CUT_PCT;
    if (s->cut_credit > LAG_MAX * 100) s->cut_credit = LAG_MAX * 100;
    uint32_t done = n;
    const uint32_t may_add = (uint32_t)s->add_credit / 100u, may_cut = (uint32_t)s->cut_credit / 100u;
    const uint32_t add_hi = may_add < s->have ? may_add : s->have;
    const uint32_t room = n > FADE ? n - FADE : 0, cut_hi = may_cut < room ? may_cut : room;
    if (want > 0 && n >= FADE && add_hi >= PS2_STRETCH_CHOICE) {
        /* ... hist | in: after hist, a piece from `lag` frames back, then in */
        int16_t x[2 * (LAG_MAX + FADE)]; /* the frames before in, and its first ones */
        memcpy(x, s->hist, sizeof s->hist);
        memcpy(x + 2 * LAG_MAX, in, 4u * FADE);
        const uint32_t lag = best_lag(in, x + 2 * LAG_MAX, -1, LAG_MIN, add_hi);
        const int16_t* back = x + 2 * (LAG_MAX - lag);
        crossfade(out, in, back);
        memcpy(out + 2 * FADE, back + 2 * FADE, 4u * (lag - FADE));
        memcpy(out + 2 * lag, in, 4u * n);
        done = n + lag;
        s->added += lag;
        s->add_credit -= (int32_t)lag * 100;
    } else if (want < 0 && cut_hi >= LAG_MIN) {
        const uint32_t lag = best_lag(in, in, 1, LAG_MIN, cut_hi);
        crossfade(out, in, in + 2 * lag);
        memcpy(out + 2 * FADE, in + 2 * (lag + FADE), 4u * (n - lag - FADE));
        done = n - lag;
        s->cut += lag;
        s->cut_credit -= (int32_t)lag * 100;
    } else {
        memcpy(out, in, 4u * n);
    }
    remember(s, in, n);
    return done;
}
