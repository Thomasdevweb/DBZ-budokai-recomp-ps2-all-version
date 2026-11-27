/* See ps2_live.h. */
#include "platform/ps2_live.h"

#include "platform/ps2_window.h"

#include <SDL3/SDL.h>
#include <stdio.h>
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
    Ps2LiveMenu menu;
    char save_path[1024];
    int scale;        /* internal scale in use */
    int setting;      /* PS2_SCALE_AUTO or 1..4 (display.ini, menu) */
    int pic_scale;    /* internal scale the last picture was drawn at */
    int auto_cap;     /* DEC-070: highest scale the auto setting may use */
    uint32_t win_frames, win_late; /* frames / late frames of the current window */
    int bad_windows;  /* windows in a row with too many late frames */
    int waited;       /* ps2_live_wait_due done for the next picture (DEC-070) */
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
    l->auto_cap = 4;
    if (pace) ps2_window_set_vsync(l->win, 0);
    l->start = SDL_GetTicksNS();
    return l;
}

void ps2_live_display(Ps2Live* l, const Ps2DisplayOptions* o) {
    ps2_window_apply(l->win, o);
    l->setting = o->internal_scale;
}

void ps2_live_menu(Ps2Live* l, const Ps2LiveMenu* m) {
    l->menu = *m;
    snprintf(l->save_path, sizeof l->save_path, "%s", m->save_path ? m->save_path : "");
    l->menu.save_path = l->save_path;
    l->setting = m->scale >= 1 && m->scale <= 4 ? m->scale : PS2_SCALE_AUTO;
    l->scale = m->set_scale ? m->set_scale(m->user, l->setting ? l->setting : 1) : 1;
}

/* Auto internal scale (DEC-069): follows the window's size; the picture
 * shown now was drawn at l->pic_scale, so its console height is h / that. */
static void auto_scale(Ps2Live* l) {
    if (l->setting != PS2_SCALE_AUTO || !l->menu.set_scale) return;
    int ww, wh;
    ps2_window_output_size(l->win, &ww, &wh);
    uint32_t src = l->h && l->pic_scale > 0 ? l->h / (uint32_t)l->pic_scale : 448u;
    int want = ps2_window_auto_scale(ww, wh, src);
    if (l->auto_cap >= 1 && want > l->auto_cap) want = l->auto_cap;
    if (want != l->scale) {
        l->scale = l->menu.set_scale(l->menu.user, want);
        ++l->st.scale_changes;
    }
}

void ps2_live_destroy(Ps2Live* l) {
    if (!l) return;
    ps2_window_destroy(l->win);
    free(l->rgba);
    free(l);
}

static void show(Ps2Live* l);

/* The settings menu; returns 0 if the user chose to quit (or closed the window). */
enum { M_SCALE, M_WINDOW, M_FULL, M_FILTER, M_RESUME, M_QUIT, M_COUNT };
static int menu_loop(Ps2Live* l, int pal) {
    static const char* const filters[] = {"net (pixels carres)", "lisse (bilineaire)", "net sans pixels inegaux"};
    Ps2DisplayOptions o = ps2_window_options(l->win), before;
    o.internal_scale = l->setting;
    before = o;
    int sel = 0, quit = 0, done = 0;
    for (int turn = 0; !done; ++turn) {
        if (l->menu.script) l->menu.script(l->menu.user, turn);
        if (!ps2_window_poll(l->win)) { quit = 1; break; }
        unsigned nav = ps2_window_nav(l->win);
        if (nav & PS2_NAV_UP) sel = (sel + M_COUNT - 1) % M_COUNT;
        if (nav & PS2_NAV_DOWN) sel = (sel + 1) % M_COUNT;
        int step = (nav & PS2_NAV_RIGHT) ? 1 : (nav & PS2_NAV_LEFT) ? -1 : 0;
        if ((nav & PS2_NAV_OK) && (sel == M_SCALE || sel == M_WINDOW || sel == M_FILTER || sel == M_FULL)) step = 1;
        if (step) l->auto_cap = 4; /* a new choice: auto may try higher again (DEC-070) */
        if (step && sel == M_SCALE && l->menu.set_scale) {
            /* auto, 1x .. 4x */
            int want = (o.internal_scale + 5 + step) % 5;
            if (want == PS2_SCALE_AUTO) {
                l->setting = PS2_SCALE_AUTO;
                auto_scale(l);
            } else {
                int got = l->menu.set_scale(l->menu.user, want);
                if (got != want && step > 0) { want = PS2_SCALE_AUTO; l->setting = want; auto_scale(l); } /* above what the device takes */
                else { l->setting = want = got; l->scale = got; }
            }
            o.internal_scale = want;
        } else if (step && sel == M_WINDOW) {
            /* window size (kept for windowed mode while in fullscreen) */
            int dw, dh;
            ps2_window_desktop_size(l->win, &dw, &dh);
            ps2_window_next_size(o.width, o.height, step, dw, dh, &o.width, &o.height);
            ps2_window_apply(l->win, &o);
        } else if (step && sel == M_FILTER) {
            o.filter = (o.filter + 3 + step) % 3;
            ps2_window_apply(l->win, &o);
        } else if (step && sel == M_FULL) {
            o.fullscreen = !o.fullscreen;
            ps2_window_apply(l->win, &o);
        }
        if ((nav & PS2_NAV_BACK) || ((nav & PS2_NAV_OK) && sel == M_RESUME)) done = 1;
        if ((nav & PS2_NAV_OK) && sel == M_QUIT) { quit = 1; done = 1; }
        auto_scale(l); /* the window changed: auto follows at once */
        char text[1024], res[96], win[64];
        int ow, oh;
        ps2_window_output_size(l->win, &ow, &oh);
        if (o.fullscreen) snprintf(win, sizeof win, "%dx%d (fenetre : %dx%d)", ow, oh, o.width, o.height);
        else snprintf(win, sizeof win, "%dx%d", o.width, o.height);
        if (!l->menu.set_scale) snprintf(res, sizeof res, "indisponible (rendu CPU)");
        else if (o.internal_scale == PS2_SCALE_AUTO)
            snprintf(res, sizeof res, "auto : %dx (%dx%d)%s", l->scale, 640 * l->scale, 448 * l->scale,
                     l->auto_cap < 4 && l->scale >= l->auto_cap ? ", limite pour garder 60 images/s" : "");
        else if (o.internal_scale == 1) snprintf(res, sizeof res, "1x (console)");
        else if (l->scale < o.internal_scale)
            snprintf(res, sizeof res, "%dx, ramene a %dx pour garder 60 images/s", o.internal_scale, l->scale);
        else snprintf(res, sizeof res, "%dx (%dx%d)", o.internal_scale, 640 * o.internal_scale, 448 * o.internal_scale);
        snprintf(text, sizeof text,
                 "Resolution du jeu : < %s >\nTaille de la fenetre : < %s >\nPlein ecran : < %s >\nFiltre : < %s >\n"
                 "Reprendre\nQuitter le jeu\n\n"
                 "Haut/Bas : choisir   Gauche/Droite : changer\nA / Entree : valider   B / Echap : reprendre",
                 res, win, o.fullscreen ? "oui" : "non", filters[o.filter >= 0 && o.filter <= 2 ? o.filter : 0]);
        ps2_window_set_menu(l->win, text, sel);
        show(l);
        SDL_Delay(16);
    }
    ps2_window_set_menu(l->win, NULL, 0);
    o = ps2_window_options(l->win);
    o.internal_scale = l->setting;
    if (l->save_path[0] && memcmp(&o, &before, sizeof o) != 0) {
        char text[512];
        ps2_display_format(&o, text, sizeof text);
        FILE* f = fopen(l->save_path, "wb");
        if (f) {
            fputs(text, f);
            fclose(f);
        }
    }
    /* the buttons that closed the menu must not reach the game: wait for
     * their release (at most a second) */
    for (int i = 0; !quit && i < 60 && ps2_window_pad_held(l->win); ++i) {
        if (!ps2_window_poll(l->win)) { quit = 1; break; }
        show(l);
        SDL_Delay(16);
    }
    /* pacing: the pause is not caught up */
    l->start = SDL_GetTicksNS() - ps2_live_frame_ns(l->n, pal);
    return !quit;
}

static void pace(Ps2Live* l, int pal) {
    if (l->pace) {
        int resynced;
        uint64_t now = SDL_GetTicksNS(), due = l->start + ps2_live_frame_ns(l->n, pal);
        if (now > due) {
            ++l->st.late;
            if (now - due > l->st.late_max_ns) { l->st.late_max_ns = now - due; l->st.late_max_frame = l->n; }
            l->st.late_big += now - due > 50000000u;
        }
        /* DEC-070: the auto setting steps down while this machine cannot keep
         * the pace at the current scale: two windows of 120 frames in a row
         * with more than 10 % of them 2 to 50 ms late. Longer stalls (loading,
         * a save) are not the scale's fault and do not count. It never steps
         * back up by itself (no oscillation); changing the setting or the
         * window size starts again from 4x */
        l->win_late += now > due + 2000000u && now < due + 50000000u;
        if (++l->win_frames >= 120) {
            int bad = l->win_late * 10u > l->win_frames;
            if (bad && l->bad_windows >= 1 && l->scale > 1 && l->menu.set_scale) {
                /* DEC-072: a scale chosen by hand steps down the same way
                 * (4x made the sound skip); the choice itself is kept, so
                 * the menu shows both and the next start tries it again */
                if (l->setting == PS2_SCALE_AUTO) l->auto_cap = l->scale - 1;
                else l->scale = l->menu.set_scale(l->menu.user, l->scale - 1);
                ++l->st.scale_downs;
                bad = 0;
            }
            l->bad_windows = bad ? l->bad_windows + 1 : 0;
            l->win_frames = l->win_late = 0;
        }
        uint64_t wait = ps2_live_wait_ns(&l->start, now, l->n, pal, &resynced);
        l->st.resyncs += (uint64_t)resynced;
        if (wait) { SDL_DelayPrecise(wait); l->st.waited_ns += wait; }
    }
}

void ps2_live_wait_due(Ps2Live* l, int pal) {
    if (l->waited) return;
    pace(l, pal);
    l->waited = 1;
}

static int pace_and_show(Ps2Live* l, int pal) {
    auto_scale(l);
    if (!l->waited) pace(l, pal);
    l->waited = 0;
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
        if (px <= l->cap) { memcpy(l->rgba, rgba, px * 4); l->w = w; l->h = h; l->pic_scale = l->scale; }
    }
    if (ps2_window_menu_requested(l->win) && !menu_loop(l, pal)) return 0;
    return pace_and_show(l, pal);
}

int ps2_live_present_swap(Ps2Live* l, uint8_t** rgba, size_t* cap, uint32_t w, uint32_t h, int pal) {
    if (!ps2_window_poll(l->win)) return 0;
    if (rgba && *rgba && w && h && (size_t)w * h <= *cap) {
        uint8_t* p = l->rgba;
        size_t c = l->cap;
        l->rgba = *rgba;
        l->cap = *cap;
        *rgba = p;
        *cap = c;
        l->w = w;
        l->h = h;
        l->pic_scale = l->scale;
    } else if (rgba) {
        l->w = l->h = 0; /* a new VBLANK without a picture: black */
    }
    if (ps2_window_menu_requested(l->win) && !menu_loop(l, pal)) return 0;
    return pace_and_show(l, pal);
}

int ps2_live_frame(Ps2Live* l, Ps2Gs* gs, int pal) {
    if (!ps2_window_poll(l->win)) return 0;
    ps2_live_capture(gs, &l->rgba, &l->cap, &l->w, &l->h, gs->csr_field);
    l->pic_scale = l->scale;
    if (ps2_window_menu_requested(l->win) && !menu_loop(l, pal)) return 0;
    return pace_and_show(l, pal);
}

void ps2_live_hold(Ps2Live* l) {
    while (ps2_window_poll(l->win)) {
        show(l);
        SDL_Delay(16);
    }
}

Ps2LiveStats ps2_live_stats(const Ps2Live* l) {
    Ps2LiveStats s = l->st;
    s.scale = l->scale;
    return s;
}
