/* FR : Fenêtre SDL3 et display.ini (format, taille, plein écran à la résolution choisie, VSync, HDR, résolution, rendu, filtre). */
/* See ps2_window.h. */
#include "platform/ps2_window.h"
#include "input/ps2_touch.h" /* DEC-110: on-screen touch controls */

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <ctype.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Ps2Window {
    SDL_Window* win;
    SDL_Renderer* ren;
    char driver[32];       /* renderer name for the logs ("gpu/vulkan": SDL's GPU renderer) */
    SDL_Texture* tex;
    uint32_t tw, th;
    SDL_Texture* mid;      /* SHARP: the picture enlarged by whole multiples */
    int mw, mh;
    Ps2DisplayOptions opt;
    int hdr_on;            /* DEC-095: renderer made with scRGB output, HDR screen */
    int vsync_on;          /* DEC-120: VSync in effect (0, 1, PS2_VSYNC_ADAPTIVE) */
    int tex_hdr;           /* tex is RGBA64_FLOAT (HDR) */
    float peak;            /* HDR: brightest value, x SDR white */
    uint16_t lut[256];     /* HDR: ps2_window_hdr_curve(peak) */
    int touch_on;          /* DEC-110: on-screen touch controls (Android default, PS2_RUNNER_TOUCH) */
    Ps2Touch touch;
    uint64_t presented;    /* pictures presented (PS2_PRESENT_SHOT) */
    int direct;            /* DEC-151: the renderer presents (no SDL renderer): its kind, 1 Vulkan, 2 OpenGL, 3 HWND */
    VkSurfaceKHR surface;
    uint64_t skipped;      /* GPU pictures not shown (SDL's renderer in use) */
};

#ifdef _WIN32
#include <windows.h>
#endif
void ps2_window_locale(char country[3], char* languages, size_t size) {
    country[0] = 0;
    languages[0] = 0;
    int n = 0;
    SDL_Locale** l = SDL_GetPreferredLocales(&n);
    size_t at = 0;
    for (int i = 0; l && i < n; ++i) {
        const int w = snprintf(languages + at, size - at, "%s%s%s%s", at ? "," : "", l[i]->language, l[i]->country ? "-" : "",
                               l[i]->country ? l[i]->country : "");
        if (w < 0 || (size_t)w >= size - at) { languages[at] = 0; break; }
        at += (size_t)w;
        if (!country[0] && l[i]->country && strlen(l[i]->country) == 2) memcpy(country, l[i]->country, 3);
    }
    SDL_free(l);
#ifdef _WIN32
    /* Settings > Region, which can differ from the language's country
     * (GetUserDefaultGeoName: Windows 10 1709 and later) */
    typedef int(WINAPI * GeoName)(wchar_t*, int);
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    GeoName f = k ? (GeoName)(void*)GetProcAddress(k, "GetUserDefaultGeoName") : NULL;
    wchar_t g[8] = {0};
    if (f && f(g, 8) == 3 && g[0] < 128 && g[1] < 128) {
        country[0] = (char)g[0];
        country[1] = (char)g[1];
        country[2] = 0;
    }
#endif
}

static Ps2WindowDirect direct_api;
static int direct_set;

void ps2_window_set_direct(const Ps2WindowDirect* d) {
    direct_set = d != NULL;
    if (d) direct_api = *d;
}

static void out_size(Ps2Window* w, int* ww, int* wh) {
    int ok = w->direct ? SDL_GetWindowSizeInPixels(w->win, ww, wh) : SDL_GetRenderOutputSize(w->ren, ww, wh);
    if (!ok) *ww = *wh = 0;
}

static const char* shot_path(char* path, size_t n, uint64_t* at) {
    const char* spec = getenv("PS2_PRESENT_SHOT");
    if (!spec || !spec[0]) return NULL;
    snprintf(path, n, "%s", spec);
    *at = 3000;
    char* a = strrchr(path, '@');
    if (a) { *a = 0; *at = strtoull(a + 1, NULL, 10); }
    return path;
}

/* Diagnostics (DEC-150): PS2_PRESENT_SHOT=<file.ppm>[@n] saves the n-th
 * picture presented (default 3000) as the screen receives it, read back
 * from the renderer before presenting: compares presentation paths. */
static void present_shot(Ps2Window* w) {
    char path[512];
    uint64_t at;
    if (!shot_path(path, sizeof path, &at) || w->presented != at) return;
    SDL_Surface* got = SDL_RenderReadPixels(w->ren, NULL);
    SDL_Surface* rgb = got ? SDL_ConvertSurface(got, SDL_PIXELFORMAT_RGB24) : NULL;
    FILE* f = rgb ? fopen(path, "wb") : NULL;
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", rgb->w, rgb->h);
        for (int y = 0; y < rgb->h; ++y) fwrite((const uint8_t*)rgb->pixels + (size_t)y * (size_t)rgb->pitch, 3, (size_t)rgb->w, f);
        fclose(f);
    }
    int ow = 0, oh = 0;
    SDL_GetRenderOutputSize(w->ren, &ow, &oh);
    fprintf(stderr, "window: presented picture %llu (%dx%d, output %dx%d) %s %s\n", (unsigned long long)at, got ? got->w : 0, got ? got->h : 0, ow, oh,
            f ? "saved to" : "not saved:", f ? path : SDL_GetError());
    SDL_DestroySurface(rgb);
    SDL_DestroySurface(got);
}

/* DEC-110: the touch state handed to the input (pad driver thread), and
 * whether a gamepad is connected (then the controls are hidden). One game
 * window per process. */
static _Atomic uint64_t touch_state;
static _Atomic int touch_gamepad;

uint64_t ps2_window_touch_state(void) { return atomic_load(&touch_state); }
void ps2_window_touch_gamepad(int connected) { atomic_store(&touch_gamepad, connected ? 1 : 0); }

static int touch_shown(const Ps2Window* w) { return w->touch_on && !atomic_load(&touch_gamepad); }

/* layout for the current output size */
static void touch_fit(Ps2Window* w) {
    int ow = 0, oh = 0;
    SDL_GetRenderOutputSize(w->ren, &ow, &oh);
    if (ow > 0 && oh > 0 && (ow != w->touch.width || oh != w->touch.height)) ps2_touch_layout(&w->touch, ow, oh);
}

static void fill_disc(SDL_Renderer* r, float cx, float cy, float rad, float alpha) {
    enum { N = 40 };
    SDL_Vertex v[N + 1];
    int idx[N * 3];
    SDL_FColor c = {1.0f, 1.0f, 1.0f, alpha};
    v[0].position.x = cx;
    v[0].position.y = cy;
    v[0].color = c;
    v[0].tex_coord.x = v[0].tex_coord.y = 0;
    for (int i = 0; i < N; ++i) {
        float a = 6.2831853f * (float)i / N;
        v[i + 1].position.x = cx + rad * cosf(a);
        v[i + 1].position.y = cy + rad * sinf(a);
        v[i + 1].color = c;
        v[i + 1].tex_coord.x = v[i + 1].tex_coord.y = 0;
        idx[3 * i] = 0;
        idx[3 * i + 1] = i + 1;
        idx[3 * i + 2] = (i + 1) % N + 1;
    }
    SDL_RenderGeometry(r, NULL, v, N + 1, idx, N * 3);
}

static void ring(SDL_Renderer* r, float cx, float cy, float rad, float alpha) {
    enum { N = 48 };
    SDL_FPoint p[N + 1];
    for (int i = 0; i <= N; ++i) {
        float a = 6.2831853f * (float)i / N;
        p[i].x = cx + rad * cosf(a);
        p[i].y = cy + rad * sinf(a);
    }
    SDL_SetRenderDrawColorFloat(r, 1.0f, 1.0f, 1.0f, alpha);
    SDL_RenderLines(r, p, N + 1);
}

/* text centred on (cx, cy), letters `px` pixels high (SDL's 8x8 font) */
static void label(SDL_Renderer* r, float cx, float cy, const char* text, float px, float alpha) {
    float s = px / 8.0f;
    if (s < 1.0f) s = 1.0f;
    float len = (float)strlen(text) * 8.0f * s;
    SDL_SetRenderScale(r, s, s);
    SDL_SetRenderDrawColorFloat(r, 1.0f, 1.0f, 1.0f, alpha);
    SDL_RenderDebugText(r, (cx - len / 2) / s, (cy - 4.0f * s) / s, text);
    SDL_SetRenderScale(r, 1.0f, 1.0f);
}

/* translucent controls over the picture (white, see-through) */
static void touch_draw(Ps2Window* w) {
    touch_fit(w);
    const Ps2Touch* t = &w->touch;
    if (!t->width) return;
    SDL_SetRenderDrawBlendMode(w->ren, SDL_BLENDMODE_BLEND);
    for (int i = 0; i < PS2_TOUCH_CONTROLS; ++i) {
        const Ps2TouchControl* c = &t->c[i];
        int held = ps2_touch_held(t, i);
        if (i == PS2_TOUCH_STICK) {
            fill_disc(w->ren, c->x, c->y, c->r, 0.10f);
            ring(w->ren, c->x, c->y, c->r, 0.45f);
            float kx = c->x + t->stick_x * c->r, ky = c->y + t->stick_y * c->r;
            fill_disc(w->ren, kx, ky, c->r * 0.45f, held ? 0.50f : 0.30f);
            ring(w->ren, kx, ky, c->r * 0.45f, 0.60f);
        } else if (c->r > 0) {
            fill_disc(w->ren, c->x, c->y, c->r, held ? 0.45f : 0.16f);
            ring(w->ren, c->x, c->y, c->r, 0.55f);
            label(w->ren, c->x, c->y, c->label, c->r * 0.9f, 0.85f);
        } else {
            SDL_FRect f = {c->x, c->y, c->w, c->h};
            SDL_SetRenderDrawColorFloat(w->ren, 1.0f, 1.0f, 1.0f, held ? 0.45f : 0.16f);
            SDL_RenderFillRect(w->ren, &f);
            SDL_SetRenderDrawColorFloat(w->ren, 1.0f, 1.0f, 1.0f, 0.55f);
            SDL_RenderRect(w->ren, &f);
            float px = c->h * 0.4f, fit = c->w * 0.8f / (float)strlen(c->label); /* SELECT fits its box */
            label(w->ren, c->x + c->w / 2, c->y + c->h / 2, c->label, px < fit ? px : fit, 0.85f);
        }
    }
    SDL_SetRenderDrawBlendMode(w->ren, SDL_BLENDMODE_NONE);
}

/* finger events (x, y: 0..1 of the window) */
static void touch_event(Ps2Window* w, const SDL_Event* e) {
    touch_fit(w);
    float x = e->tfinger.x * (float)w->touch.width, y = e->tfinger.y * (float)w->touch.height;
    int64_t id = (int64_t)e->tfinger.fingerID;
    if (e->type == SDL_EVENT_FINGER_DOWN) ps2_touch_down(&w->touch, id, x, y);
    else if (e->type == SDL_EVENT_FINGER_MOTION) ps2_touch_move(&w->touch, id, x, y);
    else ps2_touch_up(&w->touch, id); /* up or cancelled */
}

void ps2_display_defaults(Ps2DisplayOptions* o) {
    o->width = 960;
    o->height = 720;
    o->fullscreen = 0;
    o->filter = PS2_FILTER_NEAREST;
    o->integer_scale = 0;
    o->internal_scale = PS2_SCALE_AUTO;
    o->widescreen = 0;
    o->fps = PS2_FPS_AUTO; /* DEC-120 */
    o->renderer = PS2_RENDERER_AUTO;
    o->vsync = 1;
    o->hdr = 0;
    o->dynamic_scale = 0;
    o->render_scale = PS2_RENDER_SCALE_AUTO; /* DEC-158 */
}

void ps2_render_scaled_size(int pw, int ph, int pct, int* w, int* h) {
    if (pct < PS2_RENDER_SCALE_MIN || pct > PS2_RENDER_SCALE_MAX) pct = 100;
    int64_t x = ((int64_t)pw * pct + 50) / 100, y = ((int64_t)ph * pct + 50) / 100;
    if (x > PS2_RENDER_MAX_W || y > PS2_RENDER_MAX_H) {
        /* the same ratio on both sides: the side furthest over its limit */
        if (x * PS2_RENDER_MAX_H > y * PS2_RENDER_MAX_W) {
            y = (y * PS2_RENDER_MAX_W + x / 2) / x;
            x = PS2_RENDER_MAX_W;
        } else {
            x = (x * PS2_RENDER_MAX_H + y / 2) / y;
            y = PS2_RENDER_MAX_H;
        }
    }
    *w = x < 320 ? 320 : (int)x;
    *h = y < 240 ? 240 : (int)y;
}

static const char* const aspect_names[PS2_ASPECT_COUNT] = {"4:3", "16:9", "16:10"};

const char* ps2_aspect_name(int aspect) {
    return aspect_names[aspect >= 0 && aspect < PS2_ASPECT_COUNT ? aspect : 0];
}

void ps2_aspect_ratio(int aspect, int* w, int* h) {
    static const int r[PS2_ASPECT_COUNT][2] = {{4, 3}, {16, 9}, {16, 10}};
    int a = aspect >= 0 && aspect < PS2_ASPECT_COUNT ? aspect : 0;
    *w = r[a][0];
    *h = r[a][1];
}

static const char* const renderer_names[PS2_RENDERER_COUNT] = {"auto", "vulkan", "opengl", "direct3d11", "cpu"};

const char* ps2_renderer_name(int renderer) {
    return renderer >= 0 && renderer < PS2_RENDERER_COUNT ? renderer_names[renderer] : renderer_names[0];
}

void ps2_display_format(const Ps2DisplayOptions* o, char* out, size_t out_size) {
    static const char* const filters[] = {"nearest", "linear", "sharp"};
    char sc[8];
    if (o->internal_scale >= 1 && o->internal_scale <= 4) snprintf(sc, sizeof sc, "%d", o->internal_scale);
    else snprintf(sc, sizeof sc, o->internal_scale == PS2_SCALE_OFF ? "off" : "auto");
    char fps[8]; /* DEC-120 */
    char rs[8];  /* DEC-158 */
    if (o->render_scale >= PS2_RENDER_SCALE_MIN && o->render_scale <= PS2_RENDER_SCALE_MAX) snprintf(rs, sizeof rs, "%d", o->render_scale);
    else snprintf(rs, sizeof rs, "auto");
    if (o->fps >= PS2_FPS_MIN_CAP && o->fps <= PS2_FPS_MAX_CAP) snprintf(fps, sizeof fps, "%d", o->fps);
    else snprintf(fps, sizeof fps, o->fps == PS2_FPS_MAX ? "max" : "auto");
    snprintf(out, out_size,
             "window = %dx%d\nfullscreen = %d\nfilter = %s\ninteger_scale = %d\ninternal_scale = %s\naspect = %s\nfps = %s\nrenderer = %s\nvsync = %s\nhdr = %d\n"
             "dynamic_scale = %d\nrender_scale = %s\n",
             o->width, o->height, o->fullscreen ? 1 : 0, filters[o->filter >= 0 && o->filter <= 2 ? o->filter : 0], o->integer_scale ? 1 : 0, sc,
             ps2_aspect_name(o->widescreen), fps, ps2_renderer_name(o->renderer),
             o->vsync == PS2_VSYNC_ADAPTIVE ? "adaptive" : o->vsync ? "1" : "0", o->hdr ? 1 : 0,
             o->dynamic_scale ? 1 : 0, rs);
}

static int parse_bool(const char* v, int* out) {
    if (!strcmp(v, "1") || !strcmp(v, "yes") || !strcmp(v, "true") || !strcmp(v, "on")) { *out = 1; return 1; }
    if (!strcmp(v, "0") || !strcmp(v, "no") || !strcmp(v, "false") || !strcmp(v, "off")) { *out = 0; return 1; }
    return 0;
}

int ps2_display_parse(Ps2DisplayOptions* o, const char* text, char* err, size_t err_size) {
    int lineno = 0;
    while (text && *text) {
        const char* end = strchr(text, '\n');
        size_t len = end ? (size_t)(end - text) : strlen(text);
        char line[256];
        ++lineno;
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, text, len);
        line[len] = 0;
        text = end ? end + 1 : text + strlen(text);
        char* c = strpbrk(line, "#;");
        if (c) *c = 0;
        char key[64], val[128];
        char* eq = strchr(line, '=');
        int n = 0;
        for (char* p = line; *p; ++p) if (!isspace((unsigned char)*p)) ++n;
        if (!n) continue;
        if (!eq || sscanf(line, " %63[A-Za-z_] ", key) != 1 || sscanf(eq + 1, " %127s", val) != 1) goto bad;
        if (!strcmp(key, "aspect")) {
            int a = -1;
            for (int i = 0; i < PS2_ASPECT_COUNT; ++i)
                if (!strcmp(val, aspect_names[i])) a = i;
            if (a < 0) goto bad;
            o->widescreen = a;
            continue;
        }
        if (!strcmp(key, "fps")) { /* DEC-120: auto, max or 10..300 */
            char* e = NULL;
            long v = strtol(val, &e, 10);
            if (!strcmp(val, "auto")) o->fps = PS2_FPS_AUTO;
            else if (!strcmp(val, "max") || !strcmp(val, "unlimited")) o->fps = PS2_FPS_MAX;
            else if (e != val && !*e && v >= PS2_FPS_MIN_CAP && v <= PS2_FPS_MAX_CAP) o->fps = (int)v;
            else goto bad;
            continue;
        }
        for (char* p = val; *p; ++p) *p = (char)tolower((unsigned char)*p);
        if (!strcmp(key, "window")) {
            int w, h;
            char x;
            if (sscanf(val, "%d%c%d", &w, &x, &h) != 3 || x != 'x' || w < 64 || h < 48 || w > 16384 || h > 16384) goto bad;
            o->width = w;
            o->height = h;
        } else if (!strcmp(key, "fullscreen")) {
            if (!parse_bool(val, &o->fullscreen)) goto bad;
        } else if (!strcmp(key, "vsync")) {
            if (!strcmp(val, "adaptive")) o->vsync = PS2_VSYNC_ADAPTIVE; /* DEC-120 */
            else if (!parse_bool(val, &o->vsync)) goto bad;
        } else if (!strcmp(key, "hdr")) {
            if (!parse_bool(val, &o->hdr)) goto bad;
        } else if (!strcmp(key, "dynamic_scale")) {
            if (!parse_bool(val, &o->dynamic_scale)) goto bad;
        } else if (!strcmp(key, "render_scale")) { /* DEC-158: auto or percent, 25..400 by 5 */
            char* e = NULL;
            long v = strtol(val, &e, 10);
            if (!strcmp(val, "auto")) o->render_scale = PS2_RENDER_SCALE_AUTO;
            else if (e == val || (*e && strcmp(e, "%")) || v < PS2_RENDER_SCALE_MIN || v > PS2_RENDER_SCALE_MAX || v % PS2_RENDER_SCALE_STEP) goto bad;
            else o->render_scale = (int)v;
        } else if (!strcmp(key, "integer_scale")) {
            if (!parse_bool(val, &o->integer_scale)) goto bad;
        } else if (!strcmp(key, "internal_scale")) {
            if (!strcmp(val, "auto")) o->internal_scale = PS2_SCALE_AUTO;
            else if (!strcmp(val, "off")) o->internal_scale = PS2_SCALE_OFF;
            else if (strlen(val) != 1 || val[0] < '1' || val[0] > '4') goto bad;
            else o->internal_scale = val[0] - '0';
        } else if (!strcmp(key, "renderer")) {
            int r = -1;
            for (int i = 0; i < PS2_RENDERER_COUNT; ++i)
                if (!strcmp(val, renderer_names[i])) r = i;
            if (r < 0) goto bad;
            o->renderer = r;
        } else if (!strcmp(key, "filter")) {
            if (!strcmp(val, "nearest")) o->filter = PS2_FILTER_NEAREST;
            else if (!strcmp(val, "linear")) o->filter = PS2_FILTER_LINEAR;
            else if (!strcmp(val, "sharp")) o->filter = PS2_FILTER_SHARP;
            else goto bad;
        } else {
            goto bad;
        }
        continue;
    bad:
        if (err && err_size) snprintf(err, err_size, "line %d: \"%s\"", lineno, line);
        return 0;
    }
    return 1;
}

void ps2_window_fit_ratio(int ww, int wh, int rw, int rh, int* x, int* y, int* w, int* h) {
    /* largest rw:rh rectangle: compare ww * rh with wh * rw in integers */
    if ((long long)ww * rh > (long long)wh * rw) {
        *h = wh;
        *w = (int)((long long)wh * rw / rh);
    } else {
        *w = ww;
        *h = (int)((long long)ww * rh / rw);
    }
    *x = (ww - *w) / 2;
    *y = (wh - *h) / 2;
}

void ps2_window_fit(int ww, int wh, int* x, int* y, int* w, int* h) { ps2_window_fit_ratio(ww, wh, 4, 3, x, y, w, h); }

static void fit_integer(int ww, int wh, uint32_t src_h, int rw, int rh, int* x, int* y, int* w, int* h) {
    ps2_window_fit_ratio(ww, wh, rw, rh, x, y, w, h);
    if (!src_h || (uint32_t)*h < src_h) return;
    *h = (int)((uint32_t)*h / src_h * src_h);
    *w = (int)((long long)*h * rw / rh);
    *x = (ww - *w) / 2;
    *y = (wh - *h) / 2;
}

void ps2_window_fit_integer(int ww, int wh, uint32_t src_h, int* x, int* y, int* w, int* h) {
    fit_integer(ww, wh, src_h, 4, 3, x, y, w, h);
}

int ps2_window_auto_scale(int ww, int wh, uint32_t src_h) {
    int x, y, w, h;
    if (!src_h || ww <= 0 || wh <= 0) return 1;
    ps2_window_fit(ww, wh, &x, &y, &w, &h);
    /* DEC-099: the largest N with N x src_h <= the picture's height (never
     * more lines drawn than shown; console resolution at 640 x 480, 1280 x 720
     * and on the Steam Deck's 1280 x 800), 1 to 4 */
    uint64_t n = (uint64_t)h / src_h;
    return n < 1 ? 1 : n > 4 ? 4 : (int)n;
}

void ps2_window_output_size(Ps2Window* w, int* ww, int* wh) {
    out_size(w, ww, wh);
}

void ps2_window_picture_size(Ps2Window* w, uint32_t src_h, int* pw, int* ph) {
    int ww, wh, x, y, rw, rh;
    *pw = *ph = 0;
    out_size(w, &ww, &wh);
    if (ww <= 0 || wh <= 0) return;
    ps2_aspect_ratio(w->opt.widescreen, &rw, &rh);
    if (w->opt.integer_scale) fit_integer(ww, wh, src_h, rw, rh, &x, &y, pw, ph);
    else ps2_window_fit_ratio(ww, wh, rw, rh, &x, &y, pw, ph);
}

/* DEC-095: the resolutions a PC's display settings usually list, plus
 * 640 x 480, 960 x 720 (the default window) and 3840 x 2160; sorted by area */
static const int kSizes[][2] = {{640, 480}, {800, 600}, {960, 720}, {1176, 664}, {1024, 768}, {1280, 720},
                                {1280, 768}, {1152, 864}, {1280, 800}, {1360, 768}, {1366, 768}, {1280, 960},
                                {1440, 900}, {1280, 1024}, {1600, 900}, {1440, 1080}, {1600, 1024}, {1680, 1050},
                                {1600, 1200}, {1920, 1080}, {1920, 1200}, {1920, 1440}, {2560, 1440}, {3840, 2160}};
enum { kSizeCount = (int)(sizeof kSizes / sizeof kSizes[0]) };

int ps2_window_size_count(void) { return kSizeCount; }

void ps2_window_size(int i, int* w, int* h) {
    if (i < 0 || i >= kSizeCount) i = 0;
    *w = kSizes[i][0];
    *h = kSizes[i][1];
}

void ps2_window_next_size(int w, int h, int step, int max_w, int max_h, int* out_w, int* out_h) {
    int ok[kSizeCount], n = 0;
    for (int i = 0; i < kSizeCount; ++i)
        if ((max_w <= 0 || kSizes[i][0] <= max_w) && (max_h <= 0 || kSizes[i][1] <= max_h)) ok[n++] = i;
    if (!n) { ok[0] = 0; n = 1; }
    long long area = (long long)w * h;
    int cur = -1;
    for (int k = 0; k < n; ++k)
        if (kSizes[ok[k]][0] == w && kSizes[ok[k]][1] == h) cur = k;
    int next;
    if (cur >= 0) next = (cur + (step < 0 ? n - 1 : 1)) % n;
    else if (step < 0) { /* largest below */
        next = n - 1;
        for (int k = n - 1; k >= 0; --k)
            if ((long long)kSizes[ok[k]][0] * kSizes[ok[k]][1] < area) { next = k; break; }
    } else { /* smallest above */
        next = 0;
        for (int k = 0; k < n; ++k)
            if ((long long)kSizes[ok[k]][0] * kSizes[ok[k]][1] > area) { next = k; break; }
    }
    *out_w = kSizes[ok[next]][0];
    *out_h = kSizes[ok[next]][1];
}

void ps2_window_desktop_size(Ps2Window* w, int* dw, int* dh) {
    const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(w->win));
    *dw = m ? m->w : 0;
    *dh = m ? m->h : 0;
}

static char render_driver[16];

void ps2_window_set_driver(const char* api) {
    render_driver[0] = 0;
    if (api && (!strcmp(api, "vulkan") || !strcmp(api, "opengl") || !strcmp(api, "direct3d11")))
        snprintf(render_driver, sizeof render_driver, "%s", api);
}

/* FR : rendu SDL de présentation ; en HDR, sortie scRGB (linéaire étendue) si l'écran est HDR.
 * The presentation renderer: with the renderer's API when SDL can (DEC-079,
 * else its choice); hdr: scRGB output (DEC-095), kept only when SDL says the
 * output is HDR (else made again in SDR). */
static SDL_Renderer* make_renderer(SDL_Window* win, int hdr, int vsync) {
    SDL_Renderer* r = NULL;
    /* DEC-150: with Vulkan, SDL's GPU renderer first, on Vulkan too: SDL's
     * Vulkan renderer allocates and frees device memory for each picture
     * sent (vkAllocateMemory in SDL_UpdateTexture), the GPU renderer takes
     * it from its pools. 7.6 % of the game's work on the reference laptop.
     * SDR only (SDL 3.2 / 3.4): with HDR the Vulkan renderer, as before.
     * PS2_PRESENT_GPU=0: the Vulkan renderer. */
    const char* pg = getenv("PS2_PRESENT_GPU");
    int gpu = !strcmp(render_driver, "vulkan") && !hdr && !(pg && pg[0] == '0');
    for (int named = render_driver[0] ? 1 + gpu : 0; !r && named >= 0; --named) {
        SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, win);
        if (named == 2) {
            SDL_SetStringProperty(p, SDL_PROP_RENDERER_CREATE_NAME_STRING, "gpu");
            SDL_SetStringProperty(p, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
        } else if (named) SDL_SetStringProperty(p, SDL_PROP_RENDERER_CREATE_NAME_STRING, render_driver);
        if (hdr) SDL_SetNumberProperty(p, SDL_PROP_RENDERER_CREATE_OUTPUT_COLORSPACE_NUMBER, SDL_COLORSPACE_SRGB_LINEAR);
        /* adaptive is asked for afterwards (set_vsync): a renderer is not
         * refused for it */
        SDL_SetNumberProperty(p, SDL_PROP_RENDERER_CREATE_PRESENT_VSYNC_NUMBER, vsync ? 1 : 0);
        r = SDL_CreateRendererWithProperties(p);
        SDL_DestroyProperties(p);
    }
    if (r && hdr && !SDL_GetBooleanProperty(SDL_GetRendererProperties(r), SDL_PROP_RENDERER_HDR_ENABLED_BOOLEAN, false)) {
        SDL_DestroyRenderer(r); /* the screen is not HDR now: SDR as before */
        r = NULL;
    }
    return r;
}

void ps2_window_hdr_curve(float peak, uint16_t lut[256]) {
    if (!(peak >= 1.0f)) peak = 1.0f;
    for (int v = 0; v < 256; ++v) {
        float c = (float)v / 255.0f;
        float l = c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
        /* above the knee: l + (peak - 1) t^2, t = (l - k) / (1 - k): same
         * value and slope at the knee, peak at l = 1 */
        const float k = 0.5f;
        if (l > k) {
            float t = (l - k) / (1.0f - k);
            l += (peak - 1.0f) * t * t;
        }
        /* float -> half (positive normal values and 0 only here) */
        uint32_t f;
        memcpy(&f, &l, 4);
        int e = (int)((f >> 23) & 0xff) - 127 + 15;
        uint32_t m = f & 0x7fffffu;
        if (l <= 0.0f || e <= 0) lut[v] = 0;
        else {
            uint32_t h = ((uint32_t)e << 10) | (m >> 13);
            h += (m >> 12) & 1u; /* round half up */
            lut[v] = (uint16_t)(h > 0x7bffu ? 0x7bffu : h);
        }
    }
}

static void renderer_changed(Ps2Window* w) {
    w->hdr_on = w->ren && w->opt.hdr &&
                SDL_GetBooleanProperty(SDL_GetRendererProperties(w->ren), SDL_PROP_RENDERER_HDR_ENABLED_BOOLEAN, false);
    float head = w->hdr_on ? SDL_GetFloatProperty(SDL_GetRendererProperties(w->ren), SDL_PROP_RENDERER_HDR_HEADROOM_FLOAT, 1.0f) : 1.0f;
    /* at most 4 times the SDR white (ISSUE-112: chosen without an HDR
     * screen to judge it) */
    w->peak = head > 4.0f ? 4.0f : head < 1.0f ? 1.0f : head;
    ps2_window_hdr_curve(w->peak, w->lut);
}

/* DEC-120: VSync 0, 1 or adaptive (SDL_RENDERER_VSYNC_ADAPTIVE: a late
 * picture is shown at once instead of waiting for the next refresh); 1 when
 * the driver has no adaptive VSync. FR : V-sync adaptative si le pilote
 * l'accepte, sinon V-sync normale. */
static void set_vsync(Ps2Window* w, int v) {
    if (w->direct) { /* asked at each present; the swapchain says what it got */
        w->vsync_on = v == PS2_VSYNC_ADAPTIVE ? v : v ? 1 : 0;
        return;
    }
    if (v == PS2_VSYNC_ADAPTIVE && SDL_SetRenderVSync(w->ren, SDL_RENDERER_VSYNC_ADAPTIVE)) { w->vsync_on = v; return; }
    v = v ? 1 : 0;
    w->vsync_on = SDL_SetRenderVSync(w->ren, v) ? v : -1;
    if (w->vsync_on < 0) {
        int cur = 0;
        w->vsync_on = SDL_GetRenderVSync(w->ren, &cur) ? (cur ? (cur == SDL_RENDERER_VSYNC_ADAPTIVE ? PS2_VSYNC_ADAPTIVE : 1) : 0) : v;
    }
}

int ps2_window_vsync_active(const Ps2Window* w) { return w ? w->vsync_on : 0; }

uint32_t ps2_window_refresh_mhz(Ps2Window* w) {
    const SDL_DisplayMode* m = w ? SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(w->win)) : NULL;
    if (!m) return 0;
    if (m->refresh_rate_numerator > 0 && m->refresh_rate_denominator > 0)
        return (uint32_t)((uint64_t)m->refresh_rate_numerator * 1000u / (uint64_t)m->refresh_rate_denominator);
    return m->refresh_rate > 0 ? (uint32_t)(m->refresh_rate * 1000.0f + 0.5f) : 0;
}

/* DEC-151: the renderer presents on the window's surface (no SDL renderer
 * then); 0: SDL's renderer is to be used */
static int direct_kind(void) { return direct_set ? direct_api.kind(direct_api.user) : 0; }

/* the window flag a kind needs */
static SDL_WindowFlags kind_flag(int kind) { return kind == 1 ? SDL_WINDOW_VULKAN : kind == 2 ? SDL_WINDOW_OPENGL : 0; }

static int direct_begin(Ps2Window* w) {
    const char* pd = getenv("PS2_PRESENT_DIRECT");
    int kind = w->touch_on || (pd && pd[0] == '0') ? 0 : direct_kind();
    if (kind == 2 && !(pd && pd[0] == '1')) kind = 0; /* see ps2_window_create */
    if (!kind || (SDL_GetWindowFlags(w->win) & kind_flag(kind)) != kind_flag(kind)) return 0;
    uint64_t handle = 0;
    VkSurfaceKHR s = 0;
    void* inst = NULL;
    if (kind == 1) {
        inst = direct_api.instance(direct_api.user);
        if (!inst || !SDL_Vulkan_CreateSurface(w->win, (VkInstance)inst, NULL, &s)) {
            fprintf(stderr, "window: no Vulkan surface for direct presentation: %s\n", SDL_GetError());
            return 0;
        }
        handle = (uint64_t)s;
    } else if (kind == 2) {
        handle = (uint64_t)(uintptr_t)w->win;
    } else if (kind == 3) {
        handle = (uint64_t)(uintptr_t)SDL_GetPointerProperty(SDL_GetWindowProperties(w->win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    }
    if (!handle) return 0;
    if (!direct_api.start(direct_api.user, handle)) {
        if (s) SDL_Vulkan_DestroySurface((VkInstance)inst, s, NULL);
        fprintf(stderr, "window: the renderer cannot present on this window: SDL's renderer\n");
        return 0;
    }
    w->surface = s;
    w->direct = kind;
    return 1;
}

static void direct_end(Ps2Window* w) {
    if (!w->direct) return;
    direct_api.stop(direct_api.user);
    if (w->direct == 1) SDL_Vulkan_DestroySurface((VkInstance)direct_api.instance(direct_api.user), w->surface, NULL);
    w->surface = 0;
    w->direct = 0;
}

Ps2Window* ps2_window_create(const char* title, int width, int height, char* err, size_t err_size) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (err && err_size) snprintf(err, err_size, "SDL_Init: %s", SDL_GetError());
        return NULL;
    }
    Ps2Window* w = calloc(1, sizeof *w);
    if (!w) return NULL;
#ifdef __ANDROID__
    w->touch_on = 1;
#endif
    const char* touch = SDL_getenv("PS2_RUNNER_TOUCH"); /* 1: on (tests, touch screens), 0: off */
    if (touch && *touch) w->touch_on = atoi(touch) != 0;
    /* 0: SDL's renderer (comparisons); 1: OpenGL too (DEC-152: off by
     * default there, ISSUE-148: one crash in AMD's OpenGL driver in 26 runs) */
    const char* pd = getenv("PS2_PRESENT_DIRECT");
    int want_direct = !w->touch_on && !(pd && pd[0] == '0') ? direct_kind() : 0;
    if (want_direct == 2 && !(pd && pd[0] == '1')) want_direct = 0;
    w->win = SDL_CreateWindow(title, width, height, SDL_WINDOW_RESIZABLE | kind_flag(want_direct));
    if (!w->win && want_direct) w->win = SDL_CreateWindow(title, width, height, SDL_WINDOW_RESIZABLE);
    if (w->win && !(want_direct && direct_begin(w))) w->ren = make_renderer(w->win, 0, 1);
    if (!w->ren && !w->direct) {
        if (err && err_size) snprintf(err, err_size, "SDL window or renderer: %s", SDL_GetError());
        if (w->win) SDL_DestroyWindow(w->win);
        free(w);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return NULL;
    }
    ps2_display_defaults(&w->opt);
    w->opt.width = width;
    w->opt.height = height;
    renderer_changed(w);
    w->vsync_on = 1;
    return w;
}

int ps2_window_hdr_active(const Ps2Window* w) { return w && w->hdr_on; }

/* DEC-095: full screen at the window's size when the screen has that mode
 * (exactly), else borderless at the desktop's */
static void set_fullscreen(Ps2Window* w, int on) {
    if (on) {
        SDL_DisplayMode m;
        SDL_DisplayID d = SDL_GetDisplayForWindow(w->win);
        const SDL_DisplayMode* desk = SDL_GetDesktopDisplayMode(d);
        int exact = SDL_GetClosestFullscreenDisplayMode(d, w->opt.width, w->opt.height, 0.0f, false, &m) && m.w == w->opt.width &&
                    m.h == w->opt.height;
        int is_desk = desk && desk->w == w->opt.width && desk->h == w->opt.height;
        SDL_SetWindowFullscreenMode(w->win, exact && !is_desk ? &m : NULL);
    }
    SDL_SetWindowFullscreen(w->win, on ? true : false);
}

const char* ps2_window_driver(const Ps2Window* w) {
    if (w && w->direct) return w->direct == 1 ? "vulkan/direct" : w->direct == 2 ? "opengl/direct" : "direct3d11/direct";
    const char* n = w && w->ren ? SDL_GetRendererName(w->ren) : NULL;
    if (!n) return "?";
    SDL_GPUDevice* g = !strcmp(n, "gpu") ? (SDL_GPUDevice*)SDL_GetPointerProperty(SDL_GetRendererProperties(w->ren), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, NULL) : NULL;
    const char* api = g ? SDL_GetGPUDeviceDriver(g) : NULL;
    if (!api) return n;
    snprintf(((Ps2Window*)w)->driver, sizeof w->driver, "%s/%s", n, api);
    return w->driver;
}

void ps2_window_apply(Ps2Window* w, const Ps2DisplayOptions* o) {
    int remake = (o->hdr != 0) != (w->opt.hdr != 0);
    if (o->vsync != w->opt.vsync) set_vsync(w, o->vsync);
    w->opt = *o;
    if (remake) {
        /* HDR turned on or off: the renderer is made again (its output
         * colour space is set at creation); SDR when HDR cannot be had */
        if (w->tex) SDL_DestroyTexture(w->tex);
        if (w->mid) SDL_DestroyTexture(w->mid);
        w->tex = w->mid = NULL;
        w->tw = w->th = 0;
        if (w->ren) SDL_DestroyRenderer(w->ren);
        w->ren = NULL;
        direct_end(w); /* DEC-151: HDR through SDL's renderer; SDR presented directly again */
        if (o->hdr) w->ren = make_renderer(w->win, 1, o->vsync);
        if (!w->ren && !direct_begin(w)) w->ren = make_renderer(w->win, 0, o->vsync);
        if (!w->ren && !w->direct) {
            fprintf(stderr, "window: no renderer after the HDR change: %s\n", SDL_GetError());
            abort();
        }
        renderer_changed(w);
        set_vsync(w, o->vsync); /* DEC-120: adaptive asked for again */
    }
    set_fullscreen(w, o->fullscreen);
    if (!o->fullscreen) {
        int cw = 0, ch = 0;
        SDL_GetWindowSize(w->win, &cw, &ch);
        if (cw != o->width || ch != o->height) {
            SDL_SetWindowSize(w->win, o->width, o->height);
            SDL_SetWindowPosition(w->win, (int)SDL_WINDOWPOS_CENTERED, (int)SDL_WINDOWPOS_CENTERED);
        }
    }
}

void ps2_window_destroy(Ps2Window* w) {
    if (!w) return;
    if (w->tex) SDL_DestroyTexture(w->tex);
    if (w->mid) SDL_DestroyTexture(w->mid);
    if (w->ren) SDL_DestroyRenderer(w->ren);
    direct_end(w);
    if (w->skipped) fprintf(stderr, "window: %llu GPU pictures not shown (SDL's renderer in use)\n", (unsigned long long)w->skipped);
    if (w->win) SDL_DestroyWindow(w->win);
    free(w);
    SDL_QuitSubSystem(SDL_INIT_VIDEO); /* DEC-079: the OpenGL renderer may still hold its own window */
}

/* HDR (DEC-095): the picture through the curve into a linear half-float
 * texture (1.0 = the screen's SDR white, up to w->peak) */
static int upload_hdr(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height) {
    void* px;
    int pitch;
    if (!SDL_LockTexture(w->tex, NULL, &px, &pitch)) return 0;
    const uint16_t one = 0x3c00u;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* s = rgba + (size_t)y * width * 4u;
        uint16_t* d = (uint16_t*)((uint8_t*)px + (size_t)y * (size_t)pitch);
        for (uint32_t x = 0; x < width; ++x, s += 4, d += 4) {
            d[0] = w->lut[s[0]];
            d[1] = w->lut[s[1]];
            d[2] = w->lut[s[2]];
            d[3] = one;
        }
    }
    SDL_UnlockTexture(w->tex);
    return 1;
}

/* the picture's rectangle in a ww x wh window (fit, aspect, integer scale) */
static void place(const Ps2Window* w, int ww, int wh, uint32_t height, int* x, int* y, int* dw, int* dh) {
    int rw, rh;
    ps2_aspect_ratio(w->opt.widescreen, &rw, &rh);
    if (w->opt.integer_scale) fit_integer(ww, wh, height, rw, rh, x, y, dw, dh);
    else ps2_window_fit_ratio(ww, wh, rw, rh, x, y, dw, dh);
}

/* DEC-151: shown by the renderer on the window's surface, with the same
 * rectangle and filters as SDL's path below */
static int present_direct(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height, int slot) {
    int ww = 0, wh = 0, x, y, dw, dh;
    out_size(w, &ww, &wh);
    if (ww <= 0 || wh <= 0) return 1; /* minimised */
    place(w, ww, wh, height, &x, &y, &dw, &dh);
    Ps2WindowView v = {0};
    v.slot = slot;
    v.pixels = slot >= 0 ? NULL : rgba;
    v.pw = width;
    v.ph = height;
    v.ow = (uint32_t)ww;
    v.oh = (uint32_t)wh;
    v.dx = x;
    v.dy = y;
    v.dw = dw > 0 ? (uint32_t)dw : 0;
    v.dh = dh > 0 ? (uint32_t)dh : 0;
    const int reduce = (int)width > dw || (int)height > dh;
    v.linear = reduce || w->opt.filter == PS2_FILTER_LINEAR;
    if (w->opt.filter == PS2_FILTER_SHARP && !reduce && dw > 0 && dh > 0) {
        const int kx = dw / (int)width, ky = dh / (int)height;
        v.mw = width * (uint32_t)(kx > 1 ? kx : 1);
        v.mh = height * (uint32_t)(ky > 1 ? ky : 1);
    }
    v.vsync = w->opt.vsync == PS2_VSYNC_ADAPTIVE ? 2 : w->opt.vsync ? 1 : 0;
    ++w->presented;
    char path[512];
    uint64_t at;
    const int shot = shot_path(path, sizeof path, &at) && w->presented == at;
    if (shot) v.shot = malloc((size_t)ww * (size_t)wh * 4u);
    const int r = direct_api.present(direct_api.user, &v);
    w->vsync_on = direct_api.vsync(direct_api.user);
    if (shot) {
        FILE* f = v.shot && r > 0 ? fopen(path, "wb") : NULL;
        if (f) {
            fprintf(f, "P6\n%d %d\n255\n", ww, wh);
            for (size_t i = 0; i < (size_t)ww * (size_t)wh; ++i) fwrite(v.shot + i * 4u, 1, 3, f);
            fclose(f);
        }
        fprintf(stderr, "window: presented picture %llu (%dx%d, output %dx%d, %s) %s %s\n", (unsigned long long)at, ww, wh, ww, wh,
                slot >= 0 ? "GPU slot" : "CPU picture", f ? "saved to" : "not saved", f ? path : "");
        free(v.shot);
    }
    return r >= 0;
}

int ps2_window_present(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height) {
    if (!width || !height) return 0;
    const int slot = direct_set && direct_api.slot_of ? direct_api.slot_of(rgba, width, height) : -1;
    if (w->direct) return present_direct(w, rgba, width, height, slot);
    if (slot >= 0) { /* a GPU picture while SDL's renderer is in use (HDR just turned on): the last one stays */
        ++w->skipped;
        return 1;
    }
    if (!w->tex || w->tw != width || w->th != height || w->tex_hdr != w->hdr_on) {
        if (w->tex) SDL_DestroyTexture(w->tex);
        w->tex = NULL;
        if (w->mid && w->tex_hdr != w->hdr_on) { /* SHARP's texture in the other format */
            SDL_DestroyTexture(w->mid);
            w->mid = NULL;
            w->mw = w->mh = 0;
        }
        if (w->hdr_on) {
            SDL_PropertiesID p = SDL_CreateProperties();
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_RGBA64_FLOAT);
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STREAMING);
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, (Sint64)width);
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, (Sint64)height);
            SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, SDL_COLORSPACE_SRGB_LINEAR);
            SDL_SetFloatProperty(p, SDL_PROP_TEXTURE_CREATE_SDR_WHITE_POINT_FLOAT, 1.0f);
            SDL_SetFloatProperty(p, SDL_PROP_TEXTURE_CREATE_HDR_HEADROOM_FLOAT, w->peak);
            w->tex = SDL_CreateTextureWithProperties(w->ren, p);
            SDL_DestroyProperties(p);
            if (!w->tex) w->hdr_on = 0; /* the renderer takes no float texture: SDR picture */
        }
        /* SDL_PIXELFORMAT_RGBA32: bytes R, G, B, A in memory on any host */
        if (!w->tex) w->tex = SDL_CreateTexture(w->ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, (int)width, (int)height);
        if (!w->tex) return 0;
        w->tw = width;
        w->th = height;
        w->tex_hdr = w->hdr_on;
    }
    if (w->tex_hdr ? !upload_hdr(w, rgba, width, height) : !SDL_UpdateTexture(w->tex, NULL, rgba, (int)(width * 4))) return 0;
    int ww, wh, x, y, dw, dh;
    SDL_GetRenderOutputSize(w->ren, &ww, &wh);
    place(w, ww, wh, height, &x, &y, &dw, &dh);
    /* a picture larger than its rectangle (internal resolution, DEC-069) is
     * reduced bilinearly whatever the filter: nearest would drop whole lines
     * and columns (shimmering edges) */
    int reduce = (int)width > dw || (int)height > dh;
    SDL_SetTextureScaleMode(w->tex, reduce || w->opt.filter == PS2_FILTER_LINEAR ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    SDL_FRect dst = {(float)x, (float)y, (float)dw, (float)dh};
    SDL_Texture* src = w->tex;
    if (w->opt.filter == PS2_FILTER_SHARP && !reduce && dw > 0 && dh > 0) {
        /* enlarge by whole multiples first (each source pixel the same size),
         * then bilinear for the fraction left: no blur inside pixels, no
         * uneven pixel widths */
        int kx = dw / (int)width, ky = dh / (int)height;
        int mw = (int)width * (kx > 1 ? kx : 1), mh = (int)height * (ky > 1 ? ky : 1);
        if (!w->mid || w->mw != mw || w->mh != mh) {
            if (w->mid) SDL_DestroyTexture(w->mid);
            w->mid = SDL_CreateTexture(w->ren, w->tex_hdr ? SDL_PIXELFORMAT_RGBA64_FLOAT : SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, mw, mh);
            if (w->mid) SDL_SetTextureScaleMode(w->mid, SDL_SCALEMODE_LINEAR);
            w->mw = mw;
            w->mh = mh;
        }
        if (w->mid && SDL_SetRenderTarget(w->ren, w->mid)) {
            SDL_RenderTexture(w->ren, w->tex, NULL, NULL);
            SDL_SetRenderTarget(w->ren, NULL);
            src = w->mid;
        }
    }
    SDL_SetRenderDrawColor(w->ren, 0, 0, 0, 255);
    SDL_RenderClear(w->ren);
    SDL_RenderTexture(w->ren, src, NULL, &dst);
    if (touch_shown(w)) touch_draw(w);
    ++w->presented;
    present_shot(w);
    return SDL_RenderPresent(w->ren) ? 1 : 0;
}

void ps2_window_set_vsync(Ps2Window* w, int on) { set_vsync(w, on); }

int ps2_window_poll(Ps2Window* w) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return 0;
        if (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION || e.type == SDL_EVENT_FINGER_UP ||
            e.type == SDL_EVENT_FINGER_CANCELED) {
            if (w->touch_on) touch_event(w, &e);
            continue;
        }
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
            (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
            w->opt.fullscreen = !w->opt.fullscreen;              /* F11 or Alt+Enter */
            set_fullscreen(w, w->opt.fullscreen);
            continue;
        }
        if (e.type == SDL_EVENT_WINDOW_RESIZED && !w->opt.fullscreen &&
            !(SDL_GetWindowFlags(w->win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
            w->opt.width = e.window.data1; /* resized with the mouse: kept in display.ini */
            w->opt.height = e.window.data2;
            continue;
        }
    }
    if (w->touch_on) { /* hidden (gamepad connected): nothing held */
        if (!touch_shown(w)) ps2_touch_clear(&w->touch);
        atomic_store(&touch_state, ps2_touch_pack(&w->touch));
    }
    return 1;
}

Ps2DisplayOptions ps2_window_options(const Ps2Window* w) { return w->opt; }
