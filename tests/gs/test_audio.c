/* Host sound output (ps2_audio.c, DEC-041) with SDL's dummy audio driver:
 * frames are queued, the queue is bounded, nothing else is checked (no
 * sound device is needed). Exit 77 when no audio driver opens. */
#include "platform/ps2_audio.h"
#include "platform/ps2_stretch.h"

#include <SDL3/SDL.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

/* DEC-175: 20 s of a 220 Hz tone made by a game at `fps` pictures per
 * second (its sound comes at fps / 60 of the pace), played by a device that
 * takes 480 frames every 10 ms. No clock: the queue is counted. */
typedef struct Sim { int gaps; uint64_t added, cut; double hz; int max_step, max_q; } Sim;
static Sim simulate(double fps, double fps_after, int stretch_on) {
    #define SIM_N 512
    static Ps2Stretch st;
    static int16_t in[2 * SIM_N], out[2 * PS2_STRETCH_OUT_MAX];
    ps2_stretch_init(&st);
    Sim r = {0};
    int64_t q = 0;
    int playing = 0, now = 0, prev = 0, crossings = 0;
    double due = 0;
    uint64_t t = 0, given = 0;
    for (int tick = 0; tick < 2000; ++tick) { /* 10 ms */
        if (playing) { q -= 480; if (q <= 0) { q = 0; ++r.gaps; playing = 0; } }
        for (due += 480.0 * (tick < 1000 ? fps : fps_after) / 60.0; due >= SIM_N; due -= SIM_N) {
            for (int i = 0; i < SIM_N; ++i, ++t) in[2 * i] = in[2 * i + 1] = (int16_t)lround(8000 * sin(6.283185307179586 * 220.0 * (double)t / 48000.0));
            now = stretch_on && playing ? ps2_audio_stretch_for(now, (uint32_t)q) : 0;
            const uint32_t n = ps2_stretch_run(&st, in, SIM_N, now, out);
            for (uint32_t i = 0; i < n; ++i) {
                const int v = out[2 * i], d = abs(v - prev);
                if (d > r.max_step) r.max_step = d;
                if (prev < 0 && v >= 0) ++crossings;
                prev = v;
            }
            given += n;
            q += n;
            if (q > r.max_q) r.max_q = (int)q;
            if (q >= PS2_AUDIO_RATE / 1000 * PS2_AUDIO_LEAD_MS) playing = 1;
        }
    }
    r.added = st.added;
    r.cut = st.cut;
    r.hz = crossings * 48000.0 / (double)given;
    return r;
}

static void stretching(void) {
    /* asked nothing: the same sound, bit for bit */
    static Ps2Stretch st;
    static int16_t in[2 * 512], out[2 * PS2_STRETCH_OUT_MAX];
    ps2_stretch_init(&st);
    int same = 1;
    for (int k = 0; k < 20; ++k) {
        for (int i = 0; i < 1024; ++i) in[i] = (int16_t)((i * 7919 + k * 104729) & 0xffff);
        if (ps2_stretch_run(&st, in, 512, 0, out) != 512) same = 0;
        for (int i = 0; i < 1024; ++i) if (in[i] != out[i]) same = 0;
    }
    CHECK(same);
    CHECK(st.added == 0 && st.cut == 0);
    CHECK(ps2_stretch_run(&st, in, 0, 1, out) == 0);
    CHECK(ps2_stretch_run(&st, in, PS2_STRETCH_IN_MAX + 1, 1, out) == 0);
    /* every size, full scale noise: never outside the bounds */
    int bounds = 1;
    static int16_t big[2 * PS2_STRETCH_IN_MAX];
    for (int i = 0; i < 2 * PS2_STRETCH_IN_MAX; ++i) big[i] = (i * 7919) & 64 ? 32767 : -32768;
    for (uint32_t n = 1; n <= PS2_STRETCH_IN_MAX; ++n) {
        const uint32_t a = ps2_stretch_run(&st, big, n, 1, out), b = ps2_stretch_run(&st, big, n, -1, out);
        if (a < n || a > PS2_STRETCH_OUT_MAX || b > n || !b) bounds = 0;
    }
    CHECK(bounds);
    /* when to: with hysteresis */
    const uint32_t ms = PS2_AUDIO_RATE / 1000;
    CHECK(ps2_audio_stretch_for(0, 80 * ms) == 0);
    CHECK(ps2_audio_stretch_for(0, 50 * ms) == 0);
    CHECK(ps2_audio_stretch_for(0, 40 * ms) == 1);
    CHECK(ps2_audio_stretch_for(1, 50 * ms) == 1);
    CHECK(ps2_audio_stretch_for(1, 60 * ms) == 0);
    CHECK(ps2_audio_stretch_for(0, 140 * ms) == -1);
    CHECK(ps2_audio_stretch_for(-1, 100 * ms) == -1);
    CHECK(ps2_audio_stretch_for(-1, 80 * ms) == 0);
    /* full pace: untouched; 55, 50 and 45: no more gap, same pitch, no click */
    const Sim full = simulate(60, 60, 1);
    CHECK(full.gaps == 0 && full.added == 0 && full.cut == 0);
    static const double paces[] = {55, 50, 45};
    for (int i = 0; i < 3; ++i) {
        const Sim off = simulate(paces[i], paces[i], 0), on = simulate(paces[i], paces[i], 1);
        printf("stretch: %.0f pictures/s: gaps %d -> %d, added %.1f %%, tone %.1f Hz, step %d (untouched %d)\n", paces[i], off.gaps, on.gaps,
               100.0 * (double)on.added / (20.0 * 48000.0 * paces[i] / 60.0), on.hz, on.max_step, full.max_step);
        CHECK(off.gaps > 5);
        CHECK(on.gaps == 0);
        CHECK(on.hz > 217 && on.hz < 223);
        CHECK(on.max_step < 2 * full.max_step);
    }
    /* back to the full pace: the delay stays bounded; faster: shortened again */
    const Sim back = simulate(45, 60, 1), fast = simulate(45, 63, 1);
    CHECK(back.gaps == 0 && fast.gaps == 0 && fast.cut > 0);
    CHECK(fast.max_q < PS2_AUDIO_RATE / 1000 * PS2_AUDIO_MAX_QUEUE_MS);
}

int main(void) {
    stretching();
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    const char* why = NULL;
    Ps2Audio* a = ps2_audio_open(&why);
    if (!a) { printf("audio: skipped (%s)\n", why ? why : "?"); return 77; }
    static int16_t lr[2 * 512];
    for (int i = 0; i < 512; ++i) { lr[2 * i] = (int16_t)(i * 8); lr[2 * i + 1] = (int16_t)(-i * 8); }
    ps2_audio_push(a, lr, 512);
    SDL_Delay(100);                                    /* below the lead: the device has not started */
    CHECK(ps2_audio_queued(a) == 512);
    CHECK(ps2_audio_stats(a).frames_in == 512);
    CHECK(ps2_audio_stats(a).frames_dropped == 0);
    CHECK(ps2_audio_queued(a) <= 512);
    /* far more than the bound at once: the excess is dropped, the queue stays bounded */
    for (int k = 0; k < 100; ++k) ps2_audio_push(a, lr, 512);
    Ps2AudioStats st = ps2_audio_stats(a);
    CHECK(st.frames_in == 101 * 512);
    CHECK(st.frames_dropped > 0);
    CHECK(ps2_audio_queued(a) <= PS2_AUDIO_RATE / 1000 * PS2_AUDIO_MAX_QUEUE_MS);
    CHECK(st.underruns == 0);                          /* the first push never counts */
    /* the device plays the queue out: the next push counts one underrun (a gap) */
    for (int ms = 0; ms < 3000 && ps2_audio_queued(a); ms += 10) SDL_Delay(10);
    if (ps2_audio_queued(a) == 0) {
        ps2_audio_push(a, lr, 512);
        CHECK(ps2_audio_stats(a).underruns == 1);
        ps2_audio_push(a, lr, 512);                    /* queue not empty: no new underrun */
        CHECK(ps2_audio_stats(a).underruns == 1);
        SDL_Delay(200);                                /* paused below the lead (1024 < 2880 frames): nothing played */
        CHECK(ps2_audio_queued(a) == 1024);
        CHECK(ps2_audio_stats(a).underruns == 1);
    } else {
        printf("audio: the dummy driver did not play the queue out: underrun not checked\n");
    }
    ps2_audio_close(a);
    printf("audio: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
