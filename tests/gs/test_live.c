/* Tests of the live presentation (engine/platform/ps2_live.c, DEC-028): the
 * pacing schedule is checked exactly; frames, black frames, waiting and the
 * close request are checked with SDL's offscreen video driver. Exit 77
 * without any video driver. */
#include "platform/ps2_live.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llu, expected %llu\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

int main(void) {
    /* schedule: NTSC 60000/1001 Hz, PAL 50 Hz, from the frame number (no drift) */
    CHECK_EQ(ps2_live_frame_ns(0, 0), 0);
    CHECK_EQ(ps2_live_frame_ns(1, 0), 16683333u);
    CHECK_EQ(ps2_live_frame_ns(60, 0), 1001000000u);
    CHECK_EQ(ps2_live_frame_ns(60000, 0), 1001000000000u);
    CHECK_EQ(ps2_live_frame_ns(1, 1), 20000000u);
    CHECK_EQ(ps2_live_frame_ns(50, 1), 1000000000u);
    /* waiting and resynchronisation */
    uint64_t start = 1000;
    int rs = -1;
    CHECK_EQ(ps2_live_wait_ns(&start, 1000, 0, 0, &rs), 0);
    CHECK_EQ(rs, 0);
    CHECK_EQ(ps2_live_wait_ns(&start, 1000, 1, 0, &rs), 16683333u);
    CHECK_EQ(ps2_live_wait_ns(&start, 1000 + 16683333u, 1, 0, &rs), 0); /* exactly due */
    CHECK_EQ(start, 1000);
    uint64_t late2 = 1000 + ps2_live_frame_ns(10, 0) + ps2_live_frame_ns(PS2_LIVE_RESYNC, 0) - 1; /* frame 10, just under the limit */
    CHECK_EQ(ps2_live_wait_ns(&start, late2, 10, 0, &rs), 0);
    CHECK_EQ(rs, 0);
    CHECK_EQ(start, 1000);
    uint64_t late3 = late2 + 1;
    CHECK_EQ(ps2_live_wait_ns(&start, late3, 10, 0, &rs), 0);
    CHECK_EQ(rs, 1);
    CHECK_EQ(start, late3 - ps2_live_frame_ns(10, 0)); /* frame 10 is due now */
    CHECK_EQ(ps2_live_wait_ns(&start, late3, 11, 0, &rs), ps2_live_frame_ns(1, 0));
    CHECK_EQ(ps2_live_wait_ns(&start, 0, 1, 1, &rs) > 0, 1);

    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    char err[256];
    Ps2Live* l = ps2_live_create("test", 1, err, sizeof err);
    if (!l) {
        printf("live: %d checks, %d failures; window skipped (%s)\n", checks, failures, err);
        return failures ? 1 : 77;
    }
    uint32_t* vram = calloc(PS2_GS_VRAM_WORDS, 4);
    static Ps2Gs gs;
    ps2_gs_init(&gs, vram);
    /* no circuit enabled: black frame */
    uint64_t t0 = SDL_GetTicksNS();
    CHECK_EQ(ps2_live_frame(l, &gs, 0), 1);
    Ps2LiveStats st = ps2_live_stats(l);
    CHECK_EQ(st.frames, 1);
    CHECK_EQ(st.black, 1);
    /* a 2 x 1 PSMCT16 picture (as in tests/gs/test_gs.c) */
    ps2_gs_priv_write(&gs, PS2_GSP_PMODE, 1);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPFB1, 1u << 9 | PS2_PSMCT16 << 15);
    ps2_gs_priv_write(&gs, PS2_GSP_DISPLAY1, (uint64_t)1 << 32);
    CHECK_EQ(ps2_live_frame(l, &gs, 0), 1);
    CHECK_EQ(ps2_live_frame(l, &gs, 0), 1);
    uint64_t dt = SDL_GetTicksNS() - t0;
    st = ps2_live_stats(l);
    CHECK_EQ(st.frames, 3);
    CHECK_EQ(st.black, 1);
    /* the pacing waits, unless the host is so slow that each frame already
     * takes a whole period (software presentation on the CI runners) */
    CHECK(st.waited_ns > 0 || dt >= 2 * 16683333u);
    CHECK(dt >= 2 * 16683333u - 1000000u); /* frames 1 and 2 not shown before their time (1 ms of timer slack) */
    /* close request: the next frame says stop */
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_QUIT;
    CHECK(SDL_PushEvent(&e));
    CHECK_EQ(ps2_live_frame(l, &gs, 0), 0);
    CHECK_EQ(ps2_live_stats(l).frames, 3);
    ps2_live_destroy(l);

    /* without pacing: no waiting */
    l = ps2_live_create("test", 0, err, sizeof err);
    CHECK(l != NULL);
    for (int i = 0; l && i < 10; ++i) CHECK_EQ(ps2_live_frame(l, &gs, 1), 1);
    if (l) {
        st = ps2_live_stats(l);
        CHECK_EQ(st.frames, 10);
        CHECK_EQ(st.waited_ns, 0);
        CHECK_EQ(st.black, 0);
        ps2_live_destroy(l);
    }
    free(vram);
    printf("live: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
