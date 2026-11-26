/* See ps2_live.h. */
#include "platform/ps2_live.h"

#include "platform/ps2_window.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

struct Ps2Live {
    Ps2Window* win;
    int pace;
    uint64_t start;   /* schedule origin (SDL_GetTicksNS) */
    uint64_t n;       /* frames since the origin */
    uint8_t* rgba;
    size_t cap;       /* pixels in rgba */
    uint32_t w, h;    /* last picture (0: black) */
    Ps2LiveStats st;
};

/* NTSC field rate 60000/1001 Hz ⚠ (nominal; the console's exact rate comes
 * from the GS clock), PAL 50 Hz */
uint64_t ps2_live_frame_ns(uint64_t n, int pal) {
    return pal ? n * 20000000u : n * 1001u * 1000000u / 60u;
}

uint64_t ps2_live_wait_ns(uint64_t* start, uint64_t now, uint64_t n, int pal, int* resynced) {
    *resynced = 0;
    uint64_t due = *start + ps2_live_frame_ns(n, pal);
    if (due > now) return due - now;
    if (now - due >= ps2_live_frame_ns(PS2_LIVE_RESYNC, pal)) {
        *start = now - ps2_live_frame_ns(n, pal);
        *resynced = 1;
    }
    return 0;
}

Ps2Live* ps2_live_create(const char* title, int pace, char* err, size_t err_size) {
    Ps2Live* l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->win = ps2_window_create(title, 960, 720, err, err_size);
    if (!l->win) { free(l); return NULL; }
    l->pace = pace;
    if (pace) ps2_window_set_vsync(l->win, 0);
    l->start = SDL_GetTicksNS();
    return l;
}

void ps2_live_display(Ps2Live* l, const Ps2DisplayOptions* o) { ps2_window_apply(l->win, o); }

void ps2_live_destroy(Ps2Live* l) {
    if (!l) return;
    ps2_window_destroy(l->win);
    free(l->rgba);
    free(l);
}

static void show(Ps2Live* l);
static int pace_and_show(Ps2Live* l, int pal) {
    if (l->pace) {
        int resynced;
        uint64_t wait = ps2_live_wait_ns(&l->start, SDL_GetTicksNS(), l->n, pal, &resynced);
        l->st.resyncs += (uint64_t)resynced;
        if (wait) { SDL_DelayPrecise(wait); l->st.waited_ns += wait; }
    }
    show(l);
    ++l->n;
    ++l->st.frames;
    if (!l->w) ++l->st.black;
    return 1;
}

static void show(Ps2Live* l) {
    static const uint8_t black[4] = {0, 0, 0, 255};
    if (l->w) ps2_window_present(l->win, l->rgba, l->w, l->h);
    else ps2_window_present(l->win, black, 1, 1);
}

int ps2_live_capture(Ps2Gs* gs, uint8_t** rgba, size_t* cap, uint32_t* w, uint32_t* h, uint32_t field) {
    uint32_t pw = 0, ph = 0;
    *w = *h = 0;
    if (!ps2_gs_display_field(gs, NULL, 0, &pw, &ph, field) || !pw || !ph) return 0;
    size_t px = (size_t)pw * ph;
    if (px > *cap) {
        uint8_t* p = realloc(*rgba, px * 4);
        if (p) { *rgba = p; *cap = px; }
    }
    if (px <= *cap && ps2_gs_display_field(gs, *rgba, *cap, &pw, &ph, field)) { *w = pw; *h = ph; return 1; }
    return 0;
}

int ps2_live_present(Ps2Live* l, const uint8_t* rgba, uint32_t w, uint32_t h, int pal) {
    if (!ps2_window_poll(l->win)) return 0;
    l->w = l->h = 0;
    if (rgba && w && h) {
        size_t px = (size_t)w * h;
        if (px > l->cap) {
            uint8_t* p = realloc(l->rgba, px * 4);
            if (p) { l->rgba = p; l->cap = px; }
        }
        if (px <= l->cap) { memcpy(l->rgba, rgba, px * 4); l->w = w; l->h = h; }
    }
    return pace_and_show(l, pal);
}

int ps2_live_frame(Ps2Live* l, Ps2Gs* gs, int pal) {
    if (!ps2_window_poll(l->win)) return 0;
    ps2_live_capture(gs, &l->rgba, &l->cap, &l->w, &l->h, gs->csr_field);
    return pace_and_show(l, pal);
}

void ps2_live_hold(Ps2Live* l) {
    while (ps2_window_poll(l->win)) {
        show(l);
        SDL_Delay(16);
    }
}

Ps2LiveStats ps2_live_stats(const Ps2Live* l) { return l->st; }
