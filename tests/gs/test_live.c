/* Tests of the live presentation (engine/platform/ps2_live.c, DEC-028): the
 * pacing schedule is checked exactly; frames, black frames, waiting and the
 * close request are checked with SDL's offscreen video driver. Exit 77
 * without any video driver. */
#include "platform/ps2_live.h"
#include "platform/ps2_window.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

static int checks, failures;

/* settings saved without a menu (DEC-075): F11 driven by scripted keys */
static Ps2Live* g_live;
static int g_set_calls, g_last_set;
static int fake_set_scale(void* user, int scale) {
    (void)user;
    ++g_set_calls;
    g_last_set = scale < 1 ? 1 : scale > 4 ? 4 : scale;
    return g_last_set;
}
static int g_native_w, g_native_h, g_native_calls;
static void fake_set_native(void* user, int w, int h) {
    (void)user;
    ++g_native_calls;
    g_native_w = w;
    g_native_h = h;
}
static void key(SDL_Keycode k) {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.key = k;
    SDL_PushEvent(&e);
}
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llu, expected %llu\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

int main(void) {
    /* DEC-120: pictures per second limit, shown pictures, cadence */
    CHECK_EQ(ps2_live_cap_mhz(PS2_FPS_AUTO, 144000, 1), 144000u);
    CHECK_EQ(ps2_live_cap_mhz(PS2_FPS_AUTO, 144000, 0), 0u);     /* VSync off: no limit */
    CHECK_EQ(ps2_live_cap_mhz(PS2_FPS_AUTO, 0, 1), 0u);          /* refresh unknown */
    CHECK_EQ(ps2_live_cap_mhz(PS2_FPS_MAX, 50000, 1), 0u);
    CHECK_EQ(ps2_live_cap_mhz(30, 144000, 1), 30000u);
    CHECK_EQ(ps2_live_cap_mhz(5, 144000, 0), 0u);                /* out of range */
    {
        struct { uint32_t game, cap, want; } cases[] = {
            {59940, 0, 59940}, {59940, 144000, 59940}, {59940, 60000, 59940}, {59940, 59940, 59940},
            {59940, 30000, 29970}, {50000, 25000, 25000}, {59940, 20000, 19980},
            {59940, 50000, 50000}, {59940, 45000, 45000}, {50000, 30000, 30000}, {59940, 10000, 9990},
        };
        for (size_t c = 0; c < sizeof cases / sizeof cases[0]; ++c) {
            /* 1000 s of the game's VBLANKs (in mHz units: game_mhz VBLANKs) */
            uint64_t acc = 0, shown = 0, run = 0, max_run = 0, min_gap = ~0ull, last = 0, first = 1;
            for (uint64_t n = 0; n < cases[c].game; ++n) {
                if (ps2_live_pick(&acc, cases[c].game, cases[c].cap)) {
                    ++shown;
                    if (!first && n - last < min_gap) min_gap = n - last;
                    last = n;
                    first = 0;
                    run = 0;
                } else if (++run > max_run) max_run = run;
            }
            /* pictures shown per second within 0.1 % of the limit (or all) */
            const uint64_t want = cases[c].want;
            CHECK_EQ(shown + want / 1000u >= want && shown <= want + want / 1000u, 1);
            /* spread evenly: never more than ceil(game / cap) - 1 left out
             * in a row, and with a limit no two shown in a row below it */
            if (cases[c].cap && cases[c].cap < cases[c].game) {
                CHECK_EQ(max_run <= (cases[c].game + cases[c].cap - 1) / cases[c].cap, 1);
                if (cases[c].cap * 2 <= cases[c].game) CHECK_EQ(min_gap >= 2, 1);
            } else {
                CHECK_EQ(max_run, 0u);
            }
        }
    }
    {
        uint32_t k, slip;
        CHECK_EQ(ps2_live_cadence(0, 59940, &k, &slip), PS2_CADENCE_UNKNOWN);
        CHECK_EQ(ps2_live_cadence(60000, 59940, &k, &slip), PS2_CADENCE_EVEN);
        CHECK_EQ(k, 1u); CHECK_EQ(slip, 16u);                    /* 1 / 0.06 Hz */
        CHECK_EQ(ps2_live_cadence(59940, 59940, &k, &slip), PS2_CADENCE_EVEN);
        CHECK_EQ(slip, 0u);
        CHECK_EQ(ps2_live_cadence(120000, 59940, &k, &slip), PS2_CADENCE_EVEN);
        CHECK_EQ(k, 2u);
        CHECK_EQ(ps2_live_cadence(240000, 59940, &k, &slip), PS2_CADENCE_EVEN);
        CHECK_EQ(k, 4u);
        CHECK_EQ(ps2_live_cadence(144000, 59940, &k, &slip), PS2_CADENCE_UNEVEN);
        CHECK_EQ(k, 2u);
        CHECK_EQ(ps2_live_cadence(165000, 59940, &k, &slip), PS2_CADENCE_UNEVEN);
        CHECK_EQ(ps2_live_cadence(75000, 59940, &k, &slip), PS2_CADENCE_UNEVEN);
        CHECK_EQ(k, 1u);
        CHECK_EQ(ps2_live_cadence(50000, 59940, &k, &slip), PS2_CADENCE_SLOWER);
        CHECK_EQ(ps2_live_cadence(50000, 50000, &k, &slip), PS2_CADENCE_EVEN);
        CHECK_EQ(ps2_live_cadence(100000, 50000, &k, &slip), PS2_CADENCE_EVEN);
        CHECK_EQ(k, 2u);
    }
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
    /* settings: auto scale for tests (DEC-069), fullscreen saved without a menu (DEC-075) */
    l = ps2_live_create("test", 0, err, sizeof err);
    CHECK(l != NULL);
    if (l) {
        g_live = l;
        const char* ini = "test_live_display.ini";
        remove(ini);
        Ps2LiveMenu m = {NULL, fake_set_scale, PS2_SCALE_AUTO, ini, NULL};
        ps2_live_menu(l, &m);
        CHECK_EQ(ps2_live_stats(l).scale, 1); /* auto: decided at the first frame */
        static uint8_t pic[640 * 448 * 4];
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(ps2_live_stats(l).scale, 1);  /* DEC-099: 960x720 window: 2 x 448 > 720 */
        CHECK_EQ(ps2_live_stats(l).scale_changes, 0);
        {   /* a larger window: 1280x960, 2 x 448 <= 960 */
            Ps2DisplayOptions big;
            ps2_live_options(l, &big);
            big.width = 1280;
            big.height = 960;
            ps2_live_display(l, &big);
        }
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(ps2_live_stats(l).scale, 2);
        CHECK_EQ(ps2_live_stats(l).scale_changes, 1);
        /* the next picture is drawn at 2x (as the renderer does after set_scale) */
        uint8_t* pic2 = calloc((size_t)1280 * 896, 4);
        CHECK_EQ(ps2_live_present(l, pic2, 1280, 896, 0), 1);
        CHECK_EQ(ps2_live_stats(l).scale_changes, 1); /* stays 2: no back and forth */
        /* DEC-105: a picture still drawn at the old scale (640x448 after
         * the change to 2) does not make AUTO jump to 4 */
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(ps2_live_stats(l).scale, 2);
        CHECK_EQ(ps2_live_stats(l).scale_changes, 1);
        /* Escape no longer opens a menu (DEC-075): the next present is not held */
        key(SDLK_ESCAPE);
        uint64_t before = ps2_live_stats(l).frames;
        CHECK_EQ(ps2_live_present(l, pic2, 1280, 896, 0), 1);
        CHECK_EQ(ps2_live_stats(l).frames, before + 1);
        /* F11: fullscreen, written to display.ini within 30 frames */
        key(SDLK_F11);
        for (int i = 0; i < 31; ++i) CHECK_EQ(ps2_live_present(l, pic2, 1280, 896, 0), 1);
        free(pic2);
        FILE* f = fopen(ini, "rb");
        CHECK(f != NULL);
        char text[512] = {0};
        if (f) { CHECK(fread(text, 1, sizeof text - 1, f) > 0); fclose(f); }
        Ps2DisplayOptions o;
        ps2_display_defaults(&o);
        o.internal_scale = 3;
        CHECK_EQ(ps2_display_parse(&o, text, err, sizeof err), 1);
        CHECK_EQ(o.internal_scale, PS2_SCALE_AUTO);
        CHECK_EQ(o.width, 1280);
        CHECK_EQ(o.height, 960);
        CHECK_EQ(o.fullscreen, 1);
        /* DEC-077: a scale chosen while running is applied at once and kept */
        ps2_live_options(l, &o);
        o.internal_scale = 4;
        o.fullscreen = 0;
        int calls = g_set_calls;
        ps2_live_display(l, &o);
        CHECK_EQ(g_set_calls, calls + 1);
        CHECK_EQ(g_last_set, 4);
        CHECK_EQ(ps2_live_stats(l).scale, 4);
        ps2_live_display(l, &o);              /* unchanged: not applied again */
        CHECK_EQ(g_set_calls, calls + 1);
        ps2_live_options(l, &o);
        CHECK_EQ(o.internal_scale, 4);
        CHECK_EQ(o.fullscreen, 0);
        /* DEC-105: OFF: the console's resolution, kept as OFF (not AUTO,
         * not 1) and never changed by the window's size */
        o.internal_scale = PS2_SCALE_OFF;
        ps2_live_display(l, &o);
        CHECK_EQ(g_last_set, 1);
        CHECK_EQ(ps2_live_stats(l).scale, 1);
        o.width = 1920;
        o.height = 1440;
        ps2_live_display(l, &o);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(ps2_live_stats(l).scale, 1);
        ps2_live_options(l, &o);
        CHECK_EQ(o.internal_scale, PS2_SCALE_OFF);
        {   /* DEC-180: settings that cannot be written: counted, tried again,
             * written once the folder exists; nothing left aside */
            const char *dir = "test_live_dir", *in_dir = "test_live_dir/display.ini";
            remove(in_dir);
            SDL_RemovePath(dir);
            Ps2LiveMenu bad = {NULL, fake_set_scale, PS2_SCALE_OFF, in_dir, NULL};
            ps2_live_menu(l, &bad);
            const uint64_t failed = ps2_live_stats(l).save_failures;
            ps2_live_options(l, &o);
            o.vsync = !o.vsync;
            ps2_live_display(l, &o);
            for (int i = 0; i < 61; ++i) CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
            CHECK(ps2_live_stats(l).save_failures >= failed + 2);
            CHECK(SDL_CreateDirectory(dir));
            for (int i = 0; i < 31; ++i) CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
            CHECK(SDL_GetPathInfo(in_dir, NULL));
            CHECK(!SDL_GetPathInfo("test_live_dir/display.ini.part", NULL));
            CHECK(SDL_RemovePath(in_dir));
            CHECK(SDL_RemovePath(dir));
        }
        {
            Ps2LiveMenu m2 = {NULL, fake_set_scale, PS2_SCALE_OFF, ini, NULL};
            ps2_live_menu(l, &m2);
            CHECK_EQ(g_last_set, 1);
            ps2_live_options(l, &o);
            CHECK_EQ(o.internal_scale, PS2_SCALE_OFF);
        }
        remove(ini);
        ps2_live_destroy(l);
    }
    /* DEC-108: native resolution: AUTO hands the renderer the size of the
     * picture's rectangle on the screen (4:3 in the 960 x 720 window, then
     * 1066 x 800 in a 1280 x 800 one, as on the Steam Deck), once per change */
    l = ps2_live_create("test", 0, err, sizeof err);
    CHECK(l != NULL);
    if (l) {
        Ps2LiveMenu m = {NULL, fake_set_scale, PS2_SCALE_AUTO, NULL, fake_set_native};
        ps2_live_menu(l, &m);
        static uint8_t pic[640 * 448 * 4];
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_calls, 1);
        CHECK_EQ(g_native_w, 960);
        CHECK_EQ(g_native_h, 720);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_calls, 1); /* unchanged: not sent again */
        Ps2DisplayOptions o;
        ps2_live_options(l, &o);
        o.width = 1280;
        o.height = 800;
        ps2_live_display(l, &o);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_calls, 2);
        CHECK_EQ(g_native_w, 1066);
        CHECK_EQ(g_native_h, 800);
        o.widescreen = PS2_ASPECT_16_10; /* the whole screen */
        ps2_live_display(l, &o);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_w, 1280);
        CHECK_EQ(g_native_h, 800);
        /* DEC-149: the hardware profile's limit holds on each axis: 16:9 in
         * a 1600 x 900 window is 1600 x 900; the low profile draws it at the
         * console's 640 x 448 (not 796 x 448), the medium one at most 1280
         * wide (1280 x 896, not 1592 x 896) */
        o.width = 1600;
        o.height = 900;
        o.widescreen = PS2_ASPECT_16_9;
        ps2_live_display(l, &o);
        ps2_live_set_max_scale(l, 1);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_w, 640);
        CHECK_EQ(g_native_h, 448);
        ps2_live_set_max_scale(l, 2);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_w, 1280);
        CHECK_EQ(g_native_h, 896);
        ps2_live_set_max_scale(l, 0);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_w, 1600);
        CHECK_EQ(g_native_h, 900);
        /* DEC-158: a percentage chosen by the player is drawn as such, even
         * on the low profile (AUTO keeps its limit); taken 20 frames after
         * its last change (one renderer size for a held key), sent once */
        ps2_live_set_max_scale(l, 1);
        int sw, sh;
        ps2_live_render_size(l, 50, 0, &sw, &sh);
        CHECK_EQ(sw, 800); CHECK_EQ(sh, 450);
        ps2_live_render_size(l, PS2_RENDER_SCALE_AUTO, 0, &sw, &sh);
        CHECK_EQ(sw, 640); CHECK_EQ(sh, 448);
        /* DEC-173: smaller than the console on one side: its size on both */
        ps2_live_render_size(l, 45, 0, &sw, &sh);
        CHECK_EQ(sw, 640); CHECK_EQ(sh, 448);
        ps2_live_render_size(l, 25, 0, &sw, &sh);
        CHECK_EQ(sw, 640); CHECK_EQ(sh, 448);
        ps2_live_render_size(l, 50, 1, &sw, &sh); /* 450 < 512 lines */
        CHECK_EQ(sw, 640); CHECK_EQ(sh, 512);
        ps2_live_render_size(l, 400, 0, &sw, &sh);
        CHECK_EQ(sw, 6400); CHECK_EQ(sh, 3600);
        /* DEC-178: warned above the profile's limit, never for AUTO, never without a limit */
        CHECK_EQ(ps2_live_over_profile(l, 50, 0), 1); /* 800 x 450 > 640 x 448 */
        CHECK_EQ(ps2_live_over_profile(l, 45, 0), 0);
        CHECK_EQ(ps2_live_over_profile(l, PS2_RENDER_SCALE_AUTO, 0), 0);
        ps2_live_set_max_scale(l, 2);
        CHECK_EQ(ps2_live_over_profile(l, 50, 0), 0);
        CHECK_EQ(ps2_live_over_profile(l, 100, 0), 1); /* 1600 x 900 > 1280 x 896 */
        ps2_live_set_max_scale(l, 0);
        CHECK_EQ(ps2_live_over_profile(l, 400, 0), 0);
        ps2_live_set_max_scale(l, 1);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_w, 640); /* AUTO, low profile */
        const int calls = g_native_calls;
        o.render_scale = 55;
        ps2_live_display(l, &o);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        o.render_scale = 50;
        ps2_live_display(l, &o);
        for (int i = 0; i < 19; ++i) CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_calls, calls); /* still changing: not yet */
        for (int i = 0; i < 2; ++i) CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_calls, calls + 1); /* 50 %, once; 55 % never sent */
        CHECK_EQ(g_native_w, 800);
        CHECK_EQ(g_native_h, 450);
        for (int i = 0; i < 30; ++i) CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_calls, calls + 1);
        o.render_scale = 400;
        ps2_live_display(l, &o);
        for (int i = 0; i < 25; ++i) CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_w, 6400);
        CHECK_EQ(g_native_h, 3600);
        o.widescreen = PS2_ASPECT_4_3; /* 1200 x 900 on the screen: 4800 x 3600 */
        ps2_live_display(l, &o);
        CHECK_EQ(ps2_live_present(l, pic, 640, 448, 0), 1);
        CHECK_EQ(g_native_w, 4800);
        CHECK_EQ(g_native_h, 3600);
        ps2_live_destroy(l);
    }
    free(vram);
    /* DEC-070: pictures handed over without a copy; no new picture keeps the
     * last one on screen, a new VBLANK without a picture is black */
    l = ps2_live_create("test", 0, err, sizeof err);
    CHECK(l != NULL);
    if (l) {
        size_t cap = 4;
        uint8_t* mine = malloc(cap * 4);
        uint8_t* first = mine;
        CHECK_EQ(ps2_live_present_swap(l, &mine, &cap, 2, 2, 0), 1);
        CHECK(mine != first);                      /* the window's previous buffer (none yet: NULL) */
        CHECK_EQ(ps2_live_present_swap(l, NULL, &cap, 0, 0, 0), 1);
        CHECK_EQ(ps2_live_stats(l).black, 0);      /* the last picture stays */
        uint8_t* none = NULL;
        size_t zero = 0;
        CHECK_EQ(ps2_live_present_swap(l, &none, &zero, 0, 0, 0), 1);
        CHECK_EQ(ps2_live_stats(l).black, 1);      /* no picture this VBLANK: black */
        free(mine);
        ps2_live_destroy(l);                       /* frees `first` */
    }
    printf("live: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
