/* FR : Fenêtre SDL3 et display.ini (format, taille, plein écran, VSync, résolution, rendu, filtre). */
/* See ps2_window.h. */
#include "platform/ps2_window.h"

#include <SDL3/SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Ps2Window {
    SDL_Window* win;
    SDL_Renderer* ren;
    SDL_Texture* tex;
    uint32_t tw, th;
    SDL_Texture* mid;      /* SHARP: the picture enlarged by whole multiples */
    int mw, mh;
    Ps2DisplayOptions opt;
};

void ps2_display_defaults(Ps2DisplayOptions* o) {
    o->width = 960;
    o->height = 720;
    o->fullscreen = 0;
    o->filter = PS2_FILTER_NEAREST;
    o->integer_scale = 0;
    o->internal_scale = PS2_SCALE_AUTO;
    o->widescreen = 0;
    o->fps = 60;
    o->renderer = PS2_RENDERER_AUTO;
    o->vsync = 1;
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
    else snprintf(sc, sizeof sc, "auto");
    snprintf(out, out_size,
             "window = %dx%d\nfullscreen = %d\nfilter = %s\ninteger_scale = %d\ninternal_scale = %s\naspect = %s\nfps = %d\nrenderer = %s\nvsync = %d\n",
             o->width, o->height, o->fullscreen ? 1 : 0, filters[o->filter >= 0 && o->filter <= 2 ? o->filter : 0], o->integer_scale ? 1 : 0, sc,
             ps2_aspect_name(o->widescreen), o->fps == 30 ? 30 : 60, ps2_renderer_name(o->renderer), o->vsync ? 1 : 0);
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
        if (!strcmp(key, "fps")) {
            if (!strcmp(val, "60")) o->fps = 60;
            else if (!strcmp(val, "30")) o->fps = 30;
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
            if (!parse_bool(val, &o->vsync)) goto bad;
        } else if (!strcmp(key, "integer_scale")) {
            if (!parse_bool(val, &o->integer_scale)) goto bad;
        } else if (!strcmp(key, "internal_scale")) {
            if (!strcmp(val, "auto")) o->internal_scale = PS2_SCALE_AUTO;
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
    for (int n = 1; n < 4; ++n)
        if ((uint64_t)n * src_h >= (uint64_t)h) return n;
    return 4;
}

void ps2_window_output_size(Ps2Window* w, int* ww, int* wh) {
    if (!SDL_GetRenderOutputSize(w->ren, ww, wh)) *ww = *wh = 0;
}

static const int kSizes[][2] = {{640, 480},   {960, 720},   {1280, 720},  {1280, 960},  {1600, 900},
                                {1440, 1080}, {1920, 1080}, {1920, 1440}, {2560, 1440}, {3840, 2160}};
enum { kSizeCount = (int)(sizeof kSizes / sizeof kSizes[0]) };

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

Ps2Window* ps2_window_create(const char* title, int width, int height, char* err, size_t err_size) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (err && err_size) snprintf(err, err_size, "SDL_Init: %s", SDL_GetError());
        return NULL;
    }
    Ps2Window* w = calloc(1, sizeof *w);
    if (!w) return NULL;
    /* DEC-079: shown with the renderer's API when SDL can (else its choice) */
    if (render_driver[0]) SDL_SetHint(SDL_HINT_RENDER_DRIVER, render_driver);
    int made = SDL_CreateWindowAndRenderer(title, width, height, SDL_WINDOW_RESIZABLE, &w->win, &w->ren);
    if (!made && render_driver[0]) {
        SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
        made = SDL_CreateWindowAndRenderer(title, width, height, SDL_WINDOW_RESIZABLE, &w->win, &w->ren);
    }
    if (!made) {
        if (err && err_size) snprintf(err, err_size, "SDL_CreateWindowAndRenderer: %s", SDL_GetError());
        free(w);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return NULL;
    }
    SDL_SetRenderVSync(w->ren, 1);
    ps2_display_defaults(&w->opt);
    w->opt.width = width;
    w->opt.height = height;
    return w;
}

const char* ps2_window_driver(const Ps2Window* w) {
    const char* n = w && w->ren ? SDL_GetRendererName(w->ren) : NULL;
    return n ? n : "?";
}

void ps2_window_apply(Ps2Window* w, const Ps2DisplayOptions* o) {
    if (o->vsync != w->opt.vsync) SDL_SetRenderVSync(w->ren, o->vsync ? 1 : 0);
    w->opt = *o;
    SDL_SetWindowFullscreen(w->win, o->fullscreen ? true : false);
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
    if (w->win) SDL_DestroyWindow(w->win);
    free(w);
    SDL_QuitSubSystem(SDL_INIT_VIDEO); /* DEC-079: the OpenGL renderer may still hold its own window */
}

int ps2_window_present(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height) {
    if (!width || !height) return 0;
    if (!w->tex || w->tw != width || w->th != height) {
        if (w->tex) SDL_DestroyTexture(w->tex);
        /* SDL_PIXELFORMAT_RGBA32: bytes R, G, B, A in memory on any host */
        w->tex = SDL_CreateTexture(w->ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, (int)width, (int)height);
        if (!w->tex) return 0;
        w->tw = width;
        w->th = height;
    }
    if (!SDL_UpdateTexture(w->tex, NULL, rgba, (int)(width * 4))) return 0;
    int ww, wh, x, y, dw, dh;
    SDL_GetRenderOutputSize(w->ren, &ww, &wh);
    int rw, rh;
    ps2_aspect_ratio(w->opt.widescreen, &rw, &rh);
    if (w->opt.integer_scale) fit_integer(ww, wh, height, rw, rh, &x, &y, &dw, &dh);
    else ps2_window_fit_ratio(ww, wh, rw, rh, &x, &y, &dw, &dh);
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
            w->mid = SDL_CreateTexture(w->ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, mw, mh);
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
    return SDL_RenderPresent(w->ren) ? 1 : 0;
}

void ps2_window_set_vsync(Ps2Window* w, int on) { SDL_SetRenderVSync(w->ren, on ? 1 : 0); }

int ps2_window_poll(Ps2Window* w) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return 0;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
            (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
            w->opt.fullscreen = !w->opt.fullscreen;              /* F11 or Alt+Enter */
            SDL_SetWindowFullscreen(w->win, w->opt.fullscreen ? true : false);
            continue;
        }
        if (e.type == SDL_EVENT_WINDOW_RESIZED && !w->opt.fullscreen &&
            !(SDL_GetWindowFlags(w->win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
            w->opt.width = e.window.data1; /* resized with the mouse: kept in display.ini */
            w->opt.height = e.window.data2;
            continue;
        }
    }
    return 1;
}

Ps2DisplayOptions ps2_window_options(const Ps2Window* w) { return w->opt; }
