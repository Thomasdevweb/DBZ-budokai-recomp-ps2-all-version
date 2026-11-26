/* See ps2_window.h. */
#include "platform/ps2_window.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

struct Ps2Window {
    SDL_Window* win;
    SDL_Renderer* ren;
    SDL_Texture* tex;
    uint32_t tw, th;
};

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
    return w;
}

void ps2_window_destroy(Ps2Window* w) {
    if (!w) return;
    if (w->tex) SDL_DestroyTexture(w->tex);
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
        SDL_SetTextureScaleMode(w->tex, SDL_SCALEMODE_NEAREST);
        w->tw = width;
        w->th = height;
    }
    if (!SDL_UpdateTexture(w->tex, NULL, rgba, (int)(width * 4))) return 0;
    int ww, wh, x, y, dw, dh;
    SDL_GetRenderOutputSize(w->ren, &ww, &wh);
    ps2_window_fit(ww, wh, &x, &y, &dw, &dh);
    SDL_FRect dst = {(float)x, (float)y, (float)dw, (float)dh};
    SDL_SetRenderDrawColor(w->ren, 0, 0, 0, 255);
    SDL_RenderClear(w->ren);
    SDL_RenderTexture(w->ren, w->tex, NULL, &dst);
    return SDL_RenderPresent(w->ren) ? 1 : 0;
}

void ps2_window_set_vsync(Ps2Window* w, int on) { SDL_SetRenderVSync(w->ren, on ? 1 : 0); }

int ps2_window_poll(Ps2Window* w) {
    (void)w;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return 0;
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) return 0;
    }
    return 1;
}
