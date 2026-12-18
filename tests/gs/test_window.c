/* Phase 5.2: presentation window. The 4:3 fitting is checked exactly; a
 * picture is then presented through SDL3's offscreen video driver (no
 * display needed), which exercises window, renderer and texture upload. */
#include "platform/ps2_window.h"
#include "input/ps2_touch.h"

#include <SDL3/SDL.h>

#include <math.h>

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
    /* DEC-105: OFF (the console's resolution, kept) and dynamic_scale
     * (off by default), written back */
    CHECK_EQ(ps2_display_parse(&o, "internal_scale = off", err, sizeof err), 1);
    CHECK_EQ(o.internal_scale, PS2_SCALE_OFF);
    CHECK_EQ(o.dynamic_scale, 0);
    CHECK_EQ(ps2_display_parse(&o, "dynamic_scale = 1", err, sizeof err), 1);
    CHECK_EQ(o.dynamic_scale, 1);
    CHECK_EQ(ps2_display_parse(&o, "dynamic_scale = 2", err, sizeof err), 0);
    {
        char t[512];
        ps2_display_format(&o, t, sizeof t);
        CHECK_EQ(strstr(t, "internal_scale = off\n") != NULL, 1);
        CHECK_EQ(strstr(t, "dynamic_scale = 1\n") != NULL, 1);
        Ps2DisplayOptions r;
        ps2_display_defaults(&r);
        CHECK_EQ(ps2_display_parse(&r, t, err, sizeof err), 1);
        CHECK_EQ(r.internal_scale, PS2_SCALE_OFF);
        CHECK_EQ(r.dynamic_scale, 1);
    }
    o.internal_scale = PS2_SCALE_AUTO;
    o.dynamic_scale = 0;
    /* DEC-158: render_scale, AUTO by default, 25..400 by 5, written back */
    {
        Ps2DisplayOptions d;
        ps2_display_defaults(&d);
        CHECK_EQ(d.render_scale, PS2_RENDER_SCALE_AUTO);
        CHECK_EQ(ps2_display_parse(&d, "render_scale = 50", err, sizeof err), 1);
        CHECK_EQ(d.render_scale, 50);
        CHECK_EQ(ps2_display_parse(&d, "render_scale = 400%", err, sizeof err), 1);
        CHECK_EQ(d.render_scale, 400);
        CHECK_EQ(ps2_display_parse(&d, "render_scale = 405", err, sizeof err), 0);
        CHECK_EQ(ps2_display_parse(&d, "render_scale = 20", err, sizeof err), 0);
        CHECK_EQ(ps2_display_parse(&d, "render_scale = 52", err, sizeof err), 0);
        CHECK_EQ(ps2_display_parse(&d, "render_scale = x", err, sizeof err), 0);
        CHECK_EQ(d.render_scale, 400); /* bad lines change nothing */
        char t[512];
        ps2_display_format(&d, t, sizeof t);
        CHECK_EQ(strstr(t, "render_scale = 400\n") != NULL, 1);
        Ps2DisplayOptions r;
        ps2_display_defaults(&r);
        CHECK_EQ(ps2_display_parse(&r, t, err, sizeof err), 1);
        CHECK_EQ(r.render_scale, 400);
        CHECK_EQ(ps2_display_parse(&r, "render_scale = auto", err, sizeof err), 1);
        CHECK_EQ(r.render_scale, PS2_RENDER_SCALE_AUTO);
        ps2_display_format(&r, t, sizeof t);
        CHECK_EQ(strstr(t, "render_scale = auto\n") != NULL, 1);
        /* sizes: rounded, shape kept, at most 7680 x 4320, at least 320 x 240 */
        int w, h;
        ps2_render_scaled_size(1600, 900, 100, &w, &h);
        CHECK_EQ(w, 1600); CHECK_EQ(h, 900);
        ps2_render_scaled_size(1600, 900, 50, &w, &h);
        CHECK_EQ(w, 800); CHECK_EQ(h, 450);
        ps2_render_scaled_size(1600, 900, 25, &w, &h);
        CHECK_EQ(w, 400); CHECK_EQ(h, 240); /* 225 lines: 240 at least */
        ps2_render_scaled_size(1600, 900, 135, &w, &h);
        CHECK_EQ(w, 2160); CHECK_EQ(h, 1215);
        ps2_render_scaled_size(1920, 1080, 400, &w, &h);
        CHECK_EQ(w, 7680); CHECK_EQ(h, 4320);
        ps2_render_scaled_size(1600, 900, 400, &w, &h);
        CHECK_EQ(w, 6400); CHECK_EQ(h, 3600);
        ps2_render_scaled_size(3840, 2160, 400, &w, &h);
        CHECK_EQ(w, 7680); CHECK_EQ(h, 4320);
        ps2_render_scaled_size(1600, 1200, 400, &w, &h); /* 4:3: the height is the limit */
        CHECK_EQ(w, 5760); CHECK_EQ(h, 4320);
        ps2_render_scaled_size(1600, 900, PS2_RENDER_SCALE_AUTO, &w, &h);
        CHECK_EQ(w, 1600); CHECK_EQ(h, 900);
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
    /* DEC-099: the largest scale not higher than the screen */
    CHECK_EQ(ps2_window_auto_scale(1920, 1080, 448), 2); /* 896 <= 1080 < 1344 */
    CHECK_EQ(ps2_window_auto_scale(1280, 720, 448), 1);  /* 448 <= 720 < 896 */
    CHECK_EQ(ps2_window_auto_scale(1280, 800, 448), 1);  /* Steam Deck */
    CHECK_EQ(ps2_window_auto_scale(640, 480, 448), 1);   /* the console's resolution */
    CHECK_EQ(ps2_window_auto_scale(640, 448, 448), 1);
    CHECK_EQ(ps2_window_auto_scale(640, 447, 448), 1);   /* smaller: still 1 */
    CHECK_EQ(ps2_window_auto_scale(1200, 896, 448), 2);  /* exactly 2 x 448 lines */
    CHECK_EQ(ps2_window_auto_scale(1200, 895, 448), 1);
    CHECK_EQ(ps2_window_auto_scale(2560, 1440, 448), 3); /* 1344 <= 1440 */
    CHECK_EQ(ps2_window_auto_scale(3840, 2160, 448), 4); /* beyond 4: 4 */
    CHECK_EQ(ps2_window_auto_scale(1080, 1920, 448), 1); /* portrait: 1080 wide -> 810 high */
    CHECK_EQ(ps2_window_auto_scale(1920, 1080, 224), 4); /* a 224-line picture */
    CHECK_EQ(ps2_window_auto_scale(1920, 1080, 0), 1);
    CHECK_EQ(ps2_window_auto_scale(0, 0, 448), 1);
    /* window sizes of the menu */
    {
        int w, h;
        /* DEC-095: the usual screen resolutions, sorted by area */
        CHECK_EQ(ps2_window_size_count(), 24);
        long long prev = 0;
        for (int i = 0; i < ps2_window_size_count(); ++i) {
            ps2_window_size(i, &w, &h);
            CHECK_EQ((long long)w * h > prev, 1);
            prev = (long long)w * h;
        }
        ps2_window_size(0, &w, &h);
        CHECK_EQ(w, 640); CHECK_EQ(h, 480);
        ps2_window_size(23, &w, &h);
        CHECK_EQ(w, 3840); CHECK_EQ(h, 2160);
        ps2_window_next_size(960, 720, 1, 0, 0, &w, &h);
        CHECK_EQ(w, 1176); CHECK_EQ(h, 664);
        ps2_window_next_size(1280, 720, 1, 0, 0, &w, &h);
        CHECK_EQ(w, 1280); CHECK_EQ(h, 768);
        ps2_window_next_size(1440, 1080, 1, 0, 0, &w, &h);
        CHECK_EQ(w, 1600); CHECK_EQ(h, 1024);
        ps2_window_next_size(2560, 1440, -1, 0, 0, &w, &h);
        CHECK_EQ(w, 1920); CHECK_EQ(h, 1440);
        ps2_window_next_size(1280, 800, 1, 1280, 800, &w, &h); /* Steam Deck: 1280 x 800 the largest */
        CHECK_EQ(w, 640); CHECK_EQ(h, 480);
        ps2_window_next_size(960, 720, -1, 0, 0, &w, &h);
        CHECK_EQ(w, 800); CHECK_EQ(h, 600);
        ps2_window_next_size(640, 480, -1, 0, 0, &w, &h);      /* wraps to the largest */
        CHECK_EQ(w, 3840); CHECK_EQ(h, 2160);
        ps2_window_next_size(3840, 2160, 1, 0, 0, &w, &h);     /* and back */
        CHECK_EQ(w, 640); CHECK_EQ(h, 480);
        ps2_window_next_size(1920, 1080, 1, 1920, 1080, &w, &h); /* desktop 1080p: nothing larger */
        CHECK_EQ(w, 640); CHECK_EQ(h, 480);
        ps2_window_next_size(640, 480, -1, 1920, 1080, &w, &h);
        CHECK_EQ(w, 1920); CHECK_EQ(h, 1080);
        ps2_window_next_size(1000, 750, 1, 0, 0, &w, &h);      /* size resized by hand */
        CHECK_EQ(w, 1176); CHECK_EQ(h, 664);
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
    CHECK_EQ(o.widescreen, 0); CHECK_EQ(o.fps, PS2_FPS_AUTO); /* DEC-120 */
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
    /* DEC-120: adaptive VSync; limit auto, max or 10..300 */
    CHECK_EQ(ps2_display_parse(&o, "vsync = adaptive", err, sizeof err), 1);
    CHECK_EQ(o.vsync, PS2_VSYNC_ADAPTIVE);
    CHECK_EQ(ps2_display_parse(&o, "fps = 45", err, sizeof err), 1);
    CHECK_EQ(o.fps, 45);
    CHECK_EQ(ps2_display_parse(&o, "fps = max", err, sizeof err), 1);
    CHECK_EQ(o.fps, PS2_FPS_MAX);
    CHECK_EQ(ps2_display_parse(&o, "fps = 300", err, sizeof err), 1);
    CHECK_EQ(o.fps, 300);
    CHECK_EQ(ps2_display_parse(&o, "fps = auto", err, sizeof err), 1);
    CHECK_EQ(o.fps, PS2_FPS_AUTO);
    CHECK_EQ(ps2_display_parse(&o, "fps = 60", err, sizeof err), 1); /* older display.ini */
    CHECK_EQ(o.fps, 60);
    CHECK_EQ(ps2_display_parse(&o, "fps = 9", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "fps = 301", err, sizeof err), 0);
    CHECK_EQ(ps2_display_parse(&o, "fps = 45x", err, sizeof err), 0);
    CHECK_EQ(o.fps, 60);
    {   /* written back the same */
        static const int vals[] = {PS2_FPS_AUTO, PS2_FPS_MAX, 10, 144};
        for (int i = 0; i < 4; ++i) {
            Ps2DisplayOptions a, b;
            ps2_display_defaults(&a);
            a.fps = vals[i];
            a.vsync = PS2_VSYNC_ADAPTIVE;
            char t[512];
            ps2_display_format(&a, t, sizeof t);
            ps2_display_defaults(&b);
            CHECK_EQ(ps2_display_parse(&b, t, err, sizeof err), 1);
            CHECK_EQ(b.fps, vals[i]);
            CHECK_EQ(b.vsync, PS2_VSYNC_ADAPTIVE);
        }
    }
    ps2_display_parse(&o, "vsync = 0", err, sizeof err);
    o.width = 1280; o.height = 960; o.fullscreen = 1; o.filter = PS2_FILTER_LINEAR; o.integer_scale = 1; o.internal_scale = 4;
    o.widescreen = PS2_ASPECT_16_10; o.fps = 30; o.vsync = 0; o.hdr = 1;
    char text[512];
    ps2_display_format(&o, text, sizeof text);
    Ps2DisplayOptions back;
    ps2_display_defaults(&back);
    CHECK_EQ(ps2_display_parse(&back, text, err, sizeof err), 1);
    CHECK_EQ(back.width, 1280); CHECK_EQ(back.height, 960); CHECK_EQ(back.fullscreen, 1);
    CHECK_EQ(back.filter, PS2_FILTER_LINEAR); CHECK_EQ(back.integer_scale, 1); CHECK_EQ(back.internal_scale, 4);
    CHECK_EQ(back.widescreen, PS2_ASPECT_16_10); CHECK_EQ(back.fps, 30); CHECK_EQ(back.vsync, 0);
    CHECK_EQ(back.hdr, 1);
    /* DEC-095: HDR off unless display.ini says otherwise */
    ps2_display_defaults(&back);
    CHECK_EQ(back.hdr, 0);
    CHECK_EQ(ps2_display_parse(&back, "hdr = on", err, sizeof err), 1);
    CHECK_EQ(back.hdr, 1);
    CHECK_EQ(ps2_display_parse(&back, "hdr = 2", err, sizeof err), 0);
    /* 16:9 rectangle */
    int x, y, w, h;
    ps2_window_fit_ratio(1920, 1080, 16, 9, &x, &y, &w, &h);
    CHECK_EQ(x, 0); CHECK_EQ(y, 0); CHECK_EQ(w, 1920); CHECK_EQ(h, 1080);
    ps2_window_fit_ratio(960, 720, 16, 9, &x, &y, &w, &h); /* bands above and below */
    CHECK_EQ(x, 0); CHECK_EQ(w, 960); CHECK_EQ(h, 540); CHECK_EQ(y, 90);
    ps2_window_fit_ratio(1920, 1080, 4, 3, &x, &y, &w, &h);
    CHECK_EQ(x, 240); CHECK_EQ(w, 1440); CHECK_EQ(h, 1080);
}

/* half float -> float (positive normal values and 0) */
static double half(uint16_t h) {
    if (!h) return 0.0;
    return (1.0 + (double)(h & 0x3ffu) / 1024.0) * ldexp(1.0, (int)((h >> 10) & 0x1fu) - 15);
}

/* DEC-095: SDR -> HDR curve */
static void hdr_curve(void) {
    uint16_t lut[256], flat[256];
    ps2_window_hdr_curve(3.0f, lut);
    ps2_window_hdr_curve(1.0f, flat);
    CHECK_EQ(lut[0], 0);
    CHECK_EQ(lut[255], 0x4200); /* 3.0 */
    CHECK_EQ(flat[255], 0x3c00); /* 1.0: plain sRGB decoding */
    int mono = 1, same_low = 1, sane = 1;
    for (int v = 1; v < 256; ++v) {
        mono &= lut[v] >= lut[v - 1];
        double c = v / 255.0, l = c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
        sane &= fabs(half(flat[v]) - l) <= l / 1000.0 + 1e-7; /* half precision */
        if (l <= 0.5) same_low &= lut[v] == flat[v];         /* shadows and mid-tones unchanged */
        else sane &= half(lut[v]) >= half(flat[v]);
    }
    CHECK_EQ(mono, 1);
    CHECK_EQ(same_low, 1);
    CHECK_EQ(sane, 1);
    ps2_window_hdr_curve(0.0f, lut); /* below 1: as 1 */
    CHECK_EQ(lut[255], 0x3c00);
}

int main(void) {
    parse();
    hdr_curve();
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
    SDL_setenv_unsafe("PS2_RUNNER_TOUCH", "1", 1);   /* DEC-110: touch controls on, as on Android */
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
    {   /* DEC-110: a finger on G (cross) through SDL's events, then hidden by a gamepad */
        int ow = 0, oh = 0;
        ps2_window_output_size(w, &ow, &oh);
        Ps2Touch t;
        ps2_touch_layout(&t, ow, oh);
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_FINGER_DOWN;
        e.tfinger.fingerID = 5;
        e.tfinger.x = t.c[PS2_TOUCH_G].x / (float)ow;
        e.tfinger.y = t.c[PS2_TOUCH_G].y / (float)oh;
        CHECK_EQ(SDL_PushEvent(&e), 1);
        CHECK_EQ(ps2_window_poll(w), 1);
        uint64_t st = ps2_window_touch_state();
        CHECK_EQ((int)(st >> 63), 1);
        CHECK_EQ((uint32_t)(st & 0xffffu), 1u << PS2_HOST_SOUTH);
        CHECK_EQ(ps2_window_present(w, rgba, 256, 224), 1); /* drawn with G held */
        ps2_window_touch_gamepad(1);                        /* gamepad connected: hidden, released */
        CHECK_EQ(ps2_window_poll(w), 1);
        CHECK_EQ(ps2_window_touch_state() == 0, 1);
        CHECK_EQ(ps2_window_present(w, rgba, 256, 224), 1);
        ps2_window_touch_gamepad(0);
        e.type = SDL_EVENT_FINGER_UP;
        CHECK_EQ(SDL_PushEvent(&e), 1);
        CHECK_EQ(ps2_window_poll(w), 1);
        CHECK_EQ(ps2_window_touch_state() == 0, 1);
    }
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
    /* DEC-095: HDR asked for on the offscreen driver (no HDR output): the
     * renderer is made again in SDR and still presents */
    o.hdr = 1;
    ps2_window_apply(w, &o);
    CHECK_EQ(ps2_window_hdr_active(w), 0);
    CHECK_EQ(ps2_window_present(w, rgba, 256, 224), 1);
    CHECK_EQ(ps2_window_options(w).hdr, 1);
    o.hdr = 0;
    ps2_window_apply(w, &o);
    CHECK_EQ(ps2_window_present(w, rgba, 256, 224), 1);
    /* full screen at a size the offscreen display does not have: the
     * desktop's, still presenting */
    o.fullscreen = 1; o.width = 1176; o.height = 664;
    ps2_window_apply(w, &o);
    CHECK_EQ(ps2_window_present(w, rgba, 256, 224), 1);
    CHECK_EQ(ps2_window_poll(w), 1);
    ps2_window_destroy(w);
    printf("window: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
