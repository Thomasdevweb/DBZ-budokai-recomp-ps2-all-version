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
        for (char* p = val; *p; ++p) *p = (char)tolower((unsigned char)*p);
        if (!strcmp(key, "window")) {
            int w, h;
            char x;
            if (sscanf(val, "%d%c%d", &w, &x, &h) != 3 || x != 'x' || w < 64 || h < 48 || w > 16384 || h > 16384) goto bad;
            o->width = w;
            o->height = h;
        } else if (!strcmp(key, "fullscreen")) {
            if (!parse_bool(val, &o->fullscreen)) goto bad;
        } else if (!strcmp(key, "integer_scale")) {
            if (!parse_bool(val, &o->integer_scale)) goto bad;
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

void ps2_window_fit(int ww, int wh, int* x, int* y, int* w, int* h) {
    /* largest 4:3 rectangle: compare ww * 3 with wh * 4 in integers */
    if ((long long)ww * 3 > (long long)wh * 4) {
        *h = wh;
        *w = (int)((long long)wh * 4 / 3);
    } else {
        *w = ww;
        *h = (int)((long long)ww * 3 / 4);
    }
    *x = (ww - *w) / 2;
    *y = (wh - *h) / 2;
}

void ps2_window_fit_integer(int ww, int wh, uint32_t src_h, int* x, int* y, int* w, int* h) {
    ps2_window_fit(ww, wh, x, y, w, h);
    if (!src_h || (uint32_t)*h < src_h) return;
    *h = (int)((uint32_t)*h / src_h * src_h);
    *w = (int)((long long)*h * 4 / 3);
    *x = (ww - *w) / 2;
    *y = (wh - *h) / 2;
}

Ps2Window* ps2_window_create(const char* title, int width, int height, char* err, size_t err_size) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (err && err_size) snprintf(err, err_size, "SDL_Init: %s", SDL_GetError());
        return NULL;
    }
    Ps2Window* w = calloc(1, sizeof *w);
    if (!w) return NULL;
    if (!SDL_CreateWindowAndRenderer(title, width, height, SDL_WINDOW_RESIZABLE, &w->win, &w->ren)) {
        if (err && err_size) snprintf(err, err_size, "SDL_CreateWindowAndRenderer: %s", SDL_GetError());
        free(w);
        SDL_Quit();
        return NULL;
    }
    SDL_SetRenderVSync(w->ren, 1);
    ps2_display_defaults(&w->opt);
    w->opt.width = width;
    w->opt.height = height;
    return w;
}

void ps2_window_apply(Ps2Window* w, const Ps2DisplayOptions* o) {
    w->opt = *o;
    SDL_SetWindowFullscreen(w->win, o->fullscreen ? true : false);
    if (!o->fullscreen) SDL_SetWindowSize(w->win, o->width, o->height);
    if (w->tex) SDL_SetTextureScaleMode(w->tex, o->filter == PS2_FILTER_LINEAR ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
}

void ps2_window_destroy(Ps2Window* w) {
    if (!w) return;
    if (w->tex) SDL_DestroyTexture(w->tex);
    if (w->mid) SDL_DestroyTexture(w->mid);
    if (w->ren) SDL_DestroyRenderer(w->ren);
    if (w->win) SDL_DestroyWindow(w->win);
    free(w);
    SDL_Quit();
}

int ps2_window_present(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height) {
    if (!width || !height) return 0;
    if (!w->tex || w->tw != width || w->th != height) {
        if (w->tex) SDL_DestroyTexture(w->tex);
        /* SDL_PIXELFORMAT_RGBA32: bytes R, G, B, A in memory on any host */
        w->tex = SDL_CreateTexture(w->ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, (int)width, (int)height);
        if (!w->tex) return 0;
        SDL_SetTextureScaleMode(w->tex, w->opt.filter == PS2_FILTER_LINEAR ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
        w->tw = width;
        w->th = height;
    }
    if (!SDL_UpdateTexture(w->tex, NULL, rgba, (int)(width * 4))) return 0;
    int ww, wh, x, y, dw, dh;
    SDL_GetRenderOutputSize(w->ren, &ww, &wh);
    if (w->opt.integer_scale) ps2_window_fit_integer(ww, wh, height, &x, &y, &dw, &dh);
    else ps2_window_fit(ww, wh, &x, &y, &dw, &dh);
    SDL_FRect dst = {(float)x, (float)y, (float)dw, (float)dh};
    SDL_Texture* src = w->tex;
    if (w->opt.filter == PS2_FILTER_SHARP && dw > 0 && dh > 0) {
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
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) return 0;
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
            (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
            w->opt.fullscreen = !w->opt.fullscreen;              /* F11 or Alt+Enter */
            SDL_SetWindowFullscreen(w->win, w->opt.fullscreen ? true : false);
        }
    }
    return 1;
}
