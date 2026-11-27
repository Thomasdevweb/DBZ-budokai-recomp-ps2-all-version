/* Phase 5.2: presentation window. The 4:3 fitting is checked exactly; a
 * picture is then presented through SDL3's offscreen video driver (no
 * display needed), which exercises window, renderer and texture upload. */
#include "platform/ps2_window.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK_EQ(a, b) do { ++checks; long long a_ = (long long)(a), b_ = (long long)(b); \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static void fit(int ww, int wh, int ex, int ey, int ew, int eh) {
    int x, y, w, h;
    ps2_window_fit(ww, wh, &x, &y, &w, &h);
    CHECK_EQ(x, ex);
    CHECK_EQ(y, ey);
    CHECK_EQ(w, ew);
    CHECK_EQ(h, eh);
}

static void fit_int(int ww, int wh, unsigned sh, int ex, int ey, int ew, int eh) {
    int x, y, w, h;
    ps2_window_fit_integer(ww, wh, sh, &x, &y, &w, &h);
    CHECK_EQ(x, ex);
    CHECK_EQ(y, ey);
    CHECK_EQ(w, ew);
    CHECK_EQ(h, eh);
}

static void parse(void) {
    Ps2DisplayOptions o;
    char err[300];
    ps2_display_defaults(&o);
    CHECK_EQ(o.width, 960); CHECK_EQ(o.height, 720); CHECK_EQ(o.fullscreen, 0);
    CHECK_EQ(o.filter, PS2_FILTER_NEAREST); CHECK_EQ(o.integer_scale, 0);
    CHECK_EQ(ps2_display_parse(&o, "# comment\n\nwindow = 1920x1080\r\nfullscreen=yes ; on\nfilter = SHARP\ninteger_scale = 1\n", err, sizeof err), 1);
    CHECK_EQ(o.width, 1920); CHECK_EQ(o.height, 1080); CHECK_EQ(o.fullscreen, 1);
    CHECK_EQ(o.filter, PS2_FILTER_SHARP); CHECK_EQ(o.integer_scale, 1);
    CHECK_EQ(ps2_display_parse(&o, "filter = linear", err, sizeof err), 1);
    CHECK_EQ(o.filter, PS2_FILTER_LINEAR); CHECK_EQ(o.width, 1920);  /* other keys kept */
    CHECK_EQ(ps2_display_parse(&o, "fullscreen = 0\nfilter = blur\nwindow = 800x600", err, sizeof err), 0);
    CHECK_EQ(o.fullscreen, 0);                                       /* the lines before the bad one applied */
    CHECK_EQ(o.width, 1920);                                         /* not those after */
    CHECK_EQ(strstr(err, "line 2") != NULL, 1);
    CHECK_EQ(ps2_display_parse(&o, "window = 10x10", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "window = 800*600", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "colour = 1", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "fullscreen", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "fullscreen = 2", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "", err, sizeof err), 1);
    CHECK_EQ(ps2_display_parse(&o, NULL, err, sizeof err), 1);
    /* internal resolution (DEC-064): 1..4, written back by the menu */
    ps2_display_defaults(&o);
    CHECK_EQ(o.internal_scale, 1);
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 3", err, sizeof err), 1);
    CHECK_EQ(o.internal_scale, 3);
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 0", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 5", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 22", err, sizeof err), 0);
    CHECK_EQ(o.internal_scale, 3);
    o.width = 1280; o.height = 960; o.fullscreen = 1; o.filter = PS2_FILTER_LINEAR; o.integer_scale = 1; o.internal_scale = 4;
    char text[512];
    ps2_display_format(&o, text, sizeof text);
    Ps2DisplayOptions back;
    ps2_display_defaults(&back);
    CHECK_EQ(ps2_display_parse(&back, text, err, sizeof err), 1);
    CHECK_EQ(back.width, 1280); CHECK_EQ(back.height, 960); CHECK_EQ(back.fullscreen, 1);
    CHECK_EQ(back.filter, PS2_FILTER_LINEAR); CHECK_EQ(back.integer_scale, 1); CHECK_EQ(back.internal_scale, 4);
}

int main(void) {
    parse();
    fit_int(1920, 1080, 448, 363, 92, 1194, 896);  /* 2 x 448 lines, 4:3, centred */
    fit_int(1920, 1080, 270, 240, 0, 1440, 1080);  /* 4 x 270 fills the height */
    fit_int(640, 480, 512, 0, 0, 640, 480);        /* smaller than the source: plain fit */
    fit_int(1440, 1080, 0, 0, 0, 1440, 1080);      /* no source height */
    fit(640, 480, 0, 0, 640, 480);     /* exactly 4:3 */
    fit(1920, 1080, 240, 0, 1440, 1080); /* 16:9: pillarbox */
    fit(800, 800, 0, 100, 800, 600);   /* square: letterbox */
    fit(961, 720, 0, 0, 960, 720);     /* odd width: centred, x = (961 - 960) / 2 = 0 */
    fit(1, 1, 0, 0, 1, 0);             /* degenerate */

    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen"); /* no display needed */
    char err[256];
    Ps2Window* w = ps2_window_create("test", 320, 240, err, sizeof err);
    if (!w) {
        printf("window: %d checks, %d failures; presentation skipped (%s)\n", checks, failures, err);
        return failures ? 1 : 77;
    }
    static unsigned char rgba[256 * 224 * 4];
    for (int i = 0; i < 256 * 224 * 4; ++i) rgba[i] = (unsigned char)i;
    CHECK_EQ(ps2_window_present(w, rgba, 256, 224), 1);
    CHECK_EQ(ps2_window_present(w, rgba, 128, 112), 1); /* size change: new texture */
    CHECK_EQ(ps2_window_present(w, rgba, 0, 0), 0);
    Ps2DisplayOptions o;                                  /* each filter, integer scaling, window size */
    ps2_display_defaults(&o);
    o.width = 1280; o.height = 960;
    for (int f = PS2_FILTER_NEAREST; f <= PS2_FILTER_SHARP; ++f) {
        o.filter = f;
        o.integer_scale = f == PS2_FILTER_SHARP;
        ps2_window_apply(w, &o);
        CHECK_EQ(ps2_window_present(w, rgba, 256, 224), 1);
        CHECK_EQ(ps2_window_present(w, rgba, 128, 112), 1);
    }
    CHECK_EQ(ps2_window_poll(w), 1);
    ps2_window_destroy(w);
    printf("window: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
