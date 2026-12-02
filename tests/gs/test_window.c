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
    CHECK_EQ(o.internal_scale, PS2_SCALE_AUTO); /* DEC-069: default auto */
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 1", err, sizeof err), 1);
    CHECK_EQ(o.internal_scale, 1);
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = AUTO", err, sizeof err), 1);
    CHECK_EQ(o.internal_scale, PS2_SCALE_AUTO);
    {
        char t[512];
        ps2_display_format(&o, t, sizeof t);
        CHECK_EQ(strstr(t, "internal_scale = auto\n") != NULL, 1);
        Ps2DisplayOptions r;
        ps2_display_defaults(&r);
        r.internal_scale = 2;
        CHECK_EQ(ps2_display_parse(&r, t, err, sizeof err), 1);
        CHECK_EQ(r.internal_scale, PS2_SCALE_AUTO);
    }
    /* DEC-079: graphics API of the renderer, auto by default, written back */
    ps2_display_defaults(&o);
    CHECK_EQ(o.renderer, PS2_RENDERER_AUTO);
    CHECK_EQ(ps2_display_parse(&o, "renderer = OpenGL", err, sizeof err), 1);
    CHECK_EQ(o.renderer, PS2_RENDERER_OPENGL);
    CHECK_EQ(ps2_display_parse(&o, "renderer = direct3d11", err, sizeof err), 1);
    CHECK_EQ(o.renderer, PS2_RENDERER_D3D11);
    CHECK_EQ(ps2_display_parse(&o, "renderer = d3d12", err, sizeof err), 0);
    CHECK_EQ(o.renderer, PS2_RENDERER_D3D11);
    {
        char t[512];
        o.renderer = PS2_RENDERER_VULKAN;
        ps2_display_format(&o, t, sizeof t);
        CHECK_EQ(strstr(t, "renderer = vulkan\n") != NULL, 1);
        Ps2DisplayOptions r;
        ps2_display_defaults(&r);
        CHECK_EQ(ps2_display_parse(&r, t, err, sizeof err), 1);
        CHECK_EQ(r.renderer, PS2_RENDERER_VULKAN);
        CHECK_EQ(strcmp(ps2_renderer_name(PS2_RENDERER_CPU), "cpu"), 0);
        CHECK_EQ(strcmp(ps2_renderer_name(99), "auto"), 0);
    }
    /* auto scale: smallest N with N * 448 >= height of the 4:3 rectangle */
    CHECK_EQ(ps2_window_auto_scale(1920, 1080, 448), 3); /* 1344 >= 1080 > 896 */
    CHECK_EQ(ps2_window_auto_scale(1280, 720, 448), 2);  /* 896 >= 720 */
    CHECK_EQ(ps2_window_auto_scale(1280, 800, 448), 2);  /* Steam Deck */
    CHECK_EQ(ps2_window_auto_scale(960, 720, 448), 2);
    CHECK_EQ(ps2_window_auto_scale(640, 448, 448), 1);   /* exactly the console's size */
    CHECK_EQ(ps2_window_auto_scale(640, 449, 448), 2);   /* one line more: 2 */
    CHECK_EQ(ps2_window_auto_scale(800, 600, 448), 2);
    CHECK_EQ(ps2_window_auto_scale(2560, 1440, 448), 4); /* 1792 >= 1440 > 1344 */
    CHECK_EQ(ps2_window_auto_scale(3840, 2160, 448), 4); /* beyond 4: 4 */
    CHECK_EQ(ps2_window_auto_scale(1080, 1920, 448), 2); /* portrait: 1080 wide -> 810 high */
    CHECK_EQ(ps2_window_auto_scale(1920, 1080, 224), 4); /* a 224-line picture */
    CHECK_EQ(ps2_window_auto_scale(1920, 1080, 0), 1);
    CHECK_EQ(ps2_window_auto_scale(0, 0, 448), 1);
    /* window sizes of the menu */
    {
        int w, h;
        ps2_window_next_size(960, 720, 1, 0, 0, &w, &h);
        CHECK_EQ(w, 1280); CHECK_EQ(h, 720);
        ps2_window_next_size(1280, 720, 1, 0, 0, &w, &h);
        CHECK_EQ(w, 1280); CHECK_EQ(h, 960);
        ps2_window_next_size(1440, 1080, 1, 0, 0, &w, &h);
        CHECK_EQ(w, 1920); CHECK_EQ(h, 1080);
        ps2_window_next_size(960, 720, -1, 0, 0, &w, &h);
        CHECK_EQ(w, 640); CHECK_EQ(h, 480);
        ps2_window_next_size(640, 480, -1, 0, 0, &w, &h);      /* wraps to the largest */
        CHECK_EQ(w, 3840); CHECK_EQ(h, 2160);
        ps2_window_next_size(3840, 2160, 1, 0, 0, &w, &h);     /* and back */
        CHECK_EQ(w, 640); CHECK_EQ(h, 480);
        ps2_window_next_size(1920, 1080, 1, 1920, 1080, &w, &h); /* desktop 1080p: nothing larger */
        CHECK_EQ(w, 640); CHECK_EQ(h, 480);
        ps2_window_next_size(640, 480, -1, 1920, 1080, &w, &h);
        CHECK_EQ(w, 1920); CHECK_EQ(h, 1080);
        ps2_window_next_size(1000, 750, 1, 0, 0, &w, &h);      /* size resized by hand */
        CHECK_EQ(w, 1280); CHECK_EQ(h, 720);
        ps2_window_next_size(1000, 750, -1, 0, 0, &w, &h);
        CHECK_EQ(w, 960); CHECK_EQ(h, 720);
        ps2_window_next_size(960, 720, 1, 100, 100, &w, &h);   /* tiny desktop: the smallest */
        CHECK_EQ(w, 640); CHECK_EQ(h, 480);
    }
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 3", err, sizeof err), 1);
    CHECK_EQ(o.internal_scale, 3);
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 0", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 5", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = 22", err, sizeof err), 0);
    CHECK_EQ(o.internal_scale, 3);
    /* DEC-076: ratio and pictures per second (the game's グラフィクス screen) */
    ps2_display_defaults(&o);
    CHECK_EQ(o.widescreen, 0); CHECK_EQ(o.fps, 60);
    CHECK_EQ(ps2_display_parse(&o, "aspect = 16:9\nfps = 30", err, sizeof err), 1);
    CHECK_EQ(o.widescreen, 1); CHECK_EQ(o.fps, 30);
    CHECK_EQ(ps2_display_parse(&o, "aspect = 4:3", err, sizeof err), 1);
    CHECK_EQ(o.widescreen, 0);
    CHECK_EQ(ps2_display_parse(&o, "aspect = 16:10", err, sizeof err), 1); /* DEC-084: Steam Deck */
    CHECK_EQ(o.widescreen, PS2_ASPECT_16_10);
    { int rw, rh; ps2_aspect_ratio(PS2_ASPECT_16_10, &rw, &rh); CHECK_EQ(rw, 16); CHECK_EQ(rh, 10);
      ps2_aspect_ratio(PS2_ASPECT_4_3, &rw, &rh); CHECK_EQ(rw, 4); CHECK_EQ(rh, 3); }
    CHECK_EQ(strcmp(ps2_aspect_name(PS2_ASPECT_16_9), "16:9"), 0);
    CHECK_EQ(ps2_display_parse(&o, "aspect = 4:3", err, sizeof err), 1);
    CHECK_EQ(ps2_display_parse(&o, "aspect = 21:9", err, sizeof err), 0);
    /* DEC-084: VSync on unless display.ini says otherwise */
    CHECK_EQ(o.vsync, 1);
    CHECK_EQ(ps2_display_parse(&o, "vsync = 0", err, sizeof err), 1);
    CHECK_EQ(o.vsync, 0);
    CHECK_EQ(ps2_display_parse(&o, "vsync = 2", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "fps = 45", err, sizeof err), 0);
    CHECK_EQ(o.fps, 30);
    o.width = 1280; o.height = 960; o.fullscreen = 1; o.filter = PS2_FILTER_LINEAR; o.integer_scale = 1; o.internal_scale = 4;
    o.widescreen = PS2_ASPECT_16_10; o.fps = 30; o.vsync = 0;
    char text[512];
    ps2_display_format(&o, text, sizeof text);
    Ps2DisplayOptions back;
    ps2_display_defaults(&back);
    CHECK_EQ(ps2_display_parse(&back, text, err, sizeof err), 1);
    CHECK_EQ(back.width, 1280); CHECK_EQ(back.height, 960); CHECK_EQ(back.fullscreen, 1);
    CHECK_EQ(back.filter, PS2_FILTER_LINEAR); CHECK_EQ(back.integer_scale, 1); CHECK_EQ(back.internal_scale, 4);
    CHECK_EQ(back.widescreen, PS2_ASPECT_16_10); CHECK_EQ(back.fps, 30); CHECK_EQ(back.vsync, 0);
    /* 16:9 rectangle */
    int x, y, w, h;
    ps2_window_fit_ratio(1920, 1080, 16, 9, &x, &y, &w, &h);
    CHECK_EQ(x, 0); CHECK_EQ(y, 0); CHECK_EQ(w, 1920); CHECK_EQ(h, 1080);
    ps2_window_fit_ratio(960, 720, 16, 9, &x, &y, &w, &h); /* bands above and below */
    CHECK_EQ(x, 0); CHECK_EQ(w, 960); CHECK_EQ(h, 540); CHECK_EQ(y, 90);
    ps2_window_fit_ratio(1920, 1080, 4, 3, &x, &y, &w, &h);
    CHECK_EQ(x, 240); CHECK_EQ(w, 1440); CHECK_EQ(h, 1080);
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
