/* Host sound output (ps2_audio.c, DEC-041) with SDL's dummy audio driver:
 * frames are queued, the queue is bounded, nothing else is checked (no
 * sound device is needed). Exit 77 when no audio driver opens. */
#include "platform/ps2_audio.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

int main(void) {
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
