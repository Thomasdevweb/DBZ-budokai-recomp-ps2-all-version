/* FR : Boucle d'affichage en direct, cadence 60/30 i/s jamais plus rapide que la console. */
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
    Ps2DisplayOptions saved;  /* settings as display.ini holds them */
    int have_saved;
    int scale;        /* internal scale in use */
    int setting;      /* PS2_SCALE_AUTO, PS2_SCALE_OFF or 1..4 (display.ini, menu) */
    int auto_cap;     /* DEC-070: highest scale the auto setting may use */
    int native_w, native_h; /* native resolution: size last sent to the renderer (0: none) */
    int native_frac;  /* native resolution, DYNAMIC: eighths of that size drawn (8: all) */
    int max_scale;    /* DEC-122: limit of the auto setting (0: none) */
    int auto_lines;   /* DEC-208: lines drawn by the auto setting (0: the profile decides) */
    int save_ok_said; /* DEC-180 */
    int pct, pct_want, pct_set; /* DEC-158: render_scale in use / last read */
    uint64_t pct_at;  /* frame pct_want was first read: applied 20 frames later */
    uint32_t win_frames, win_late; /* frames / late frames of the current window */
    int bad_windows;  /* windows in a row with too many late frames */
    int waited;       /* ps2_live_wait_due done for the next picture (DEC-070) */
    /* DEC-091: one game.log line per minute of play (the final statistics
     * are lost when the player's system kills the process, as on SteamOS) */
    uint32_t min_frames, min_late, min_big;
    uint64_t min_worst_ns, min_wait_ns, minutes;
    /* DEC-117: benchmark, time between two pictures shown (us), kept when
     * PS2_RUNNER_BENCH is set / FR : mesure, ecart entre deux images (us) */
    uint32_t* bench_us;
    size_t bench_n, bench_cap;
    uint64_t bench_last;
    int bench;
    uint64_t pick_acc;     /* DEC-120: remainder of ps2_live_pick */
    uint32_t refresh_mhz;  /* DEC-120: screen refresh, read again every 2 s */
    uint64_t refresh_at;   /* frame of the next reading */
    uint32_t told_refresh, told_cap, told_game; /* last presentation line written */
    int pal60;             /* DEC-130: a PAL picture paced at 59.94 Hz */
    int told_vsync, told;
};

/* NTSC field rate 60000/1001 Hz ⚠ (nominal; the console's exact rate comes
 * from the GS clock), PAL 50 Hz */
uint64_t ps2_live_frame_ns(uint64_t n, int pal) {
    return pal ? n * 20000000u : n * 1001u * 1000000u / 60u;
}

uint32_t ps2_live_game_mhz(int pal) { return pal ? 50000u : 59940u; }

uint32_t ps2_live_cap_mhz(int fps, uint32_t refresh_mhz, int vsync) {
    if (fps >= PS2_FPS_MIN_CAP && fps <= PS2_FPS_MAX_CAP) return (uint32_t)fps * 1000u;
    if (fps == PS2_FPS_AUTO && vsync && refresh_mhz) return refresh_mhz;
    return 0;
}

int ps2_live_pick(uint64_t* acc, uint32_t game_mhz, uint32_t cap_mhz) {
    /* at or above the game's rate (1 % margin: a 59.94 Hz screen and 60 Hz
     * ones show all): every picture, nothing is added */
    if (!cap_mhz || !game_mhz || (uint64_t)cap_mhz * 100u >= (uint64_t)game_mhz * 99u) { *acc = 0; return 1; }
    const uint32_t k = (game_mhz + cap_mhz / 2u) / cap_mhz;
    const uint64_t err = (uint64_t)k * cap_mhz > game_mhz ? (uint64_t)k * cap_mhz - game_mhz : game_mhz - (uint64_t)k * cap_mhz;
    if (k >= 2 && err * 100u <= game_mhz) {
        /* whole divisor (30 of 59.94, 25 of 50, 20...): every k-th, evenly */
        if (*acc >= k) *acc = 0;
        return (*acc)++ == 0;
    }
    if (*acc > game_mhz) *acc = game_mhz;
    *acc += cap_mhz;
    if (*acc < game_mhz) return 0;
    *acc -= game_mhz;
    return 1;
}

int ps2_live_cadence(uint32_t refresh_mhz, uint32_t game_mhz, uint32_t* k, uint32_t* slip_s) {
    *k = 0;
    *slip_s = 0;
    if (!refresh_mhz || !game_mhz) return PS2_CADENCE_UNKNOWN;
    if ((uint64_t)refresh_mhz * 100u < (uint64_t)game_mhz * 99u) return PS2_CADENCE_SLOWER;
    const uint32_t r = (refresh_mhz + game_mhz / 2u) / game_mhz;
    const uint64_t near = (uint64_t)r * game_mhz;
    const uint64_t diff = near > refresh_mhz ? near - refresh_mhz : refresh_mhz - near;
    if (r >= 1 && diff * 200u <= near) {
        *k = r;
        /* pictures slots per second refresh / r against game pictures per
         * second: they part by one picture every r / diff seconds */
        *slip_s = diff ? (uint32_t)((uint64_t)r * 1000u / diff) : 0;
        return PS2_CADENCE_EVEN;
    }
    *k = refresh_mhz / game_mhz;
    return PS2_CADENCE_UNEVEN;
}

/* DEC-120: one line when the screen's refresh, the VSync, the limit or the
 * game's rate change (start, window moved to another screen, PAL game) */
static void tell_cadence(Ps2Live* l, uint32_t game_mhz) {
    const int vs = ps2_window_vsync_active(l->win);
    if (l->told && l->told_refresh == l->refresh_mhz && l->told_cap == l->st.cap_mhz && l->told_game == game_mhz && l->told_vsync == vs) return;
    l->told = 1;
    l->told_refresh = l->refresh_mhz;
    l->told_cap = l->st.cap_mhz;
    l->told_game = game_mhz;
    l->told_vsync = vs;
    char limit[32], how[256];
    if (l->st.cap_mhz) snprintf(limit, sizeof limit, "%.2f", l->st.cap_mhz / 1000.0);
    else snprintf(limit, sizeof limit, "none");
    uint32_t k, slip;
    const int c = ps2_live_cadence(l->refresh_mhz, game_mhz, &k, &slip);
    if (!vs) snprintf(how, sizeof how, "VSync off: each picture shown when due, tearing possible");
    else if (c == PS2_CADENCE_UNKNOWN) snprintf(how, sizeof how, "refresh unknown");
    else if (c == PS2_CADENCE_SLOWER) snprintf(how, sizeof how, "screen slower than the game: some pictures left out, the game keeps its pace");
    else if (c == PS2_CADENCE_UNEVEN)
        snprintf(how, sizeof how, "uneven without VRR: pictures held %u or %u refreshes; even with FreeSync/G-Sync (VRR) or a screen at %.2f, %.2f Hz...",
                 k, k + 1, 2 * game_mhz / 1000.0, 4 * game_mhz / 1000.0);
    else if (slip) snprintf(how, sizeof how, "even, %u refresh(es) per picture, one held a refresh more or less about every %u s (clocks differ)", k, slip);
    else snprintf(how, sizeof how, "even, %u refresh(es) per picture", k);
    fprintf(stderr, "live: screen %.2f Hz, game %.2f pictures/s, vsync %s, limit %s: %s\n", l->refresh_mhz / 1000.0, game_mhz / 1000.0,
            vs == PS2_VSYNC_ADAPTIVE ? "adaptive" : vs ? "on" : "off", limit, how);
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
    l->bench = getenv("PS2_RUNNER_BENCH") != NULL; /* DEC-117 */
    l->auto_cap = 4;
    l->native_frac = 8;
    /* DEC-084: VSync stays on while paced (display.ini vsync = 0 turns it
     * off): a picture is shown at the screen's refresh, without tearing */
    l->start = SDL_GetTicksNS();
    return l;
}

const char* ps2_live_driver(const Ps2Live* l) { return ps2_window_driver(l->win); }

void ps2_live_desktop_size(Ps2Live* l, int* w, int* h) { ps2_window_desktop_size(l->win, w, h); }

int ps2_live_hdr_active(const Ps2Live* l) { return ps2_window_hdr_active(l->win); }

void ps2_live_options(const Ps2Live* l, Ps2DisplayOptions* out) {
    *out = ps2_window_options(l->win);
    out->internal_scale = l->setting;
}

void ps2_live_display(Ps2Live* l, const Ps2DisplayOptions* o) {
    const Ps2DisplayOptions was = ps2_window_options(l->win);
    ps2_window_apply(l->win, o);
    /* DEC-099: a new resolution (size or full screen) lets AUTO try again
     * from 4x: the step-down of DEC-070 was for the old one */
    if (o->width != was.width || o->height != was.height || o->fullscreen != was.fullscreen) {
        l->auto_cap = 4;
        l->native_frac = 8;
        l->bad_windows = 0;
        l->win_frames = l->win_late = 0;
    }
    /* a new scale chosen while running (DEC-077): applied now, and the
     * step-down of DEC-072 starts again from it */
    if (o->internal_scale != l->setting && l->menu.set_scale &&
        ((o->internal_scale >= 1 && o->internal_scale <= 4) || o->internal_scale == PS2_SCALE_OFF)) {
        /* DEC-105: OFF is the console's resolution */
        l->scale = l->menu.set_scale(l->menu.user, o->internal_scale == PS2_SCALE_OFF ? 1 : o->internal_scale);
        l->native_w = l->native_h = 0; /* set_scale ends the native resolution */
        l->auto_cap = 4;
        l->bad_windows = 0;
        l->win_frames = l->win_late = 0;
    } else if (o->internal_scale == PS2_SCALE_AUTO && l->setting != PS2_SCALE_AUTO) {
        /* DEC-095: AUTO chosen in the game's menu: the scale follows the
         * resolution from the next picture (auto_scale), from 4x down */
        l->auto_cap = 4;
        l->native_frac = 8;
        l->native_w = l->native_h = 0;
        l->bad_windows = 0;
        l->win_frames = l->win_late = 0;
    }
    l->setting = o->internal_scale;
}

void ps2_live_menu(Ps2Live* l, const Ps2LiveMenu* m) {
    l->menu = *m;
    snprintf(l->save_path, sizeof l->save_path, "%s", m->save_path ? m->save_path : "");
    l->menu.save_path = l->save_path;
    l->native_w = l->native_h = 0;
    l->native_frac = 8;
    l->setting = (m->scale >= 1 && m->scale <= 4) || m->scale == PS2_SCALE_OFF ? m->scale : PS2_SCALE_AUTO;
    l->scale = m->set_scale ? m->set_scale(m->user, l->setting >= 1 ? l->setting : 1) : 1;
}

/* DEC-158: the size drawn at render_scale pct: the picture's size on the
 * screen (DYNAMIC: eighths of it), times pct; AUTO is 100 % within the
 * hardware profile's limit (DEC-122, DEC-149), a percentage chosen by the
 * player is drawn as such, never below the console's size */
static int render_size(Ps2Live* l, int pct, int pal, int* w, int* h) {
    int pw, ph;
    ps2_window_picture_size(l->win, pal ? 512u : 448u, &pw, &ph);
    *w = *h = 0;
    if (pw <= 0 || ph <= 0) return 0;
    pw = pw * l->native_frac / 8;
    ph = ph * l->native_frac / 8;
    if (pct == PS2_RENDER_SCALE_AUTO && l->auto_lines > 0) { /* DEC-208 */
        int p = (int)((int64_t)l->auto_lines * 100 * l->native_frac / 8 / ph);
        /* rounded up: a percentage that misses the size by a line draws it */
        if ((int64_t)ph * p / 100 * 8 < (int64_t)l->auto_lines * l->native_frac) ++p;
        ps2_render_scaled_size(pw, ph, p < PS2_RENDER_SCALE_MIN ? PS2_RENDER_SCALE_MIN : p > PS2_RENDER_SCALE_MAX ? PS2_RENDER_SCALE_MAX : p, &pw, &ph);
    } else {
        ps2_render_scaled_size(pw, ph, pct, &pw, &ph);
    }
    const int measured = pct == PS2_RENDER_SCALE_AUTO && l->auto_lines > 0;
    const int capped = pct == PS2_RENDER_SCALE_AUTO && !measured ? l->max_scale : 0;
    const int lines = pal ? 512 : 448;
    if (capped >= 1 && ph > capped * lines) {
        /* DEC-122: the hardware profile's limit, same shape */
        pw = (int)((int64_t)pw * capped * lines / ph);
        ph = capped * lines;
    }
    /* DEC-149: the limit holds on each axis. A 16:9 picture 448 lines
     * high is 796 wide: wider than the console's 640, so every flush
     * was drawn twice (the larger image) on a profile meant to draw at
     * the console's resolution. The window stretches it to 16:9. */
    if (capped >= 1 && pw > capped * 640) pw = capped * 640;
    /* never below the console's 640 x 448 (512 lines in PAL): the renderer
     * draws at least the picture's own size (native_scale), the window
     * then reduces it; the size shown is the one drawn. DEC-173: smaller
     * than it on one side is the console's size on both: the larger image
     * (every draw into other images, taken back when read) cost 1.6 times
     * the GPU for a few columns or lines (4:3 at 50 % of 1200 x 900: 640 x
     * 450) */
    if (pw < 640 || ph < lines) {
        pw = 640;
        ph = lines;
    }
    *w = pw;
    *h = ph;
    /* DEC-178: the size drawn is above what AUTO would allow here */
    if (l->auto_lines > 0) return ph > l->auto_lines + l->auto_lines / 50;
    return l->max_scale >= 1 && (ph > l->max_scale * lines || pw > l->max_scale * 640);
}
void ps2_live_render_size(Ps2Live* l, int pct, int pal, int* w, int* h) { (void)render_size(l, pct, pal, w, h); }
int ps2_live_over_profile(Ps2Live* l, int pct, int pal) {
    int w, h;
    return render_size(l, pct, pal, &w, &h);
}

/* Auto internal scale (DEC-069): follows the window's size. DEC-105: from
 * the console's nominal picture height (448 lines, 512 in PAL), not from
 * the picture shown: right after a change that picture may still be one
 * drawn at the old scale, and its height divided by the new one gave a
 * wrong scale for a few pictures (jumps in the cinematics). ⚠ A game
 * showing 480 lines gets the scale of 448. */
static void auto_scale(Ps2Live* l, int pal) {
    if (l->setting != PS2_SCALE_AUTO || !l->menu.set_scale) return;
    if (l->menu.set_native) {
        /* native resolution: the picture drawn at its size on the screen
         * (DYNAMIC lowers it by eighths); the renderer takes the scale from
         * each picture's own size */
        /* DEC-158: the player's "Scale de résolution" (render_scale), taken
         * once it has not changed for 20 frames (a held key or a slider
         * passes many values: the renderer's images are made again only for
         * the last one) */
        const int want = ps2_window_options(l->win).render_scale;
        if (want != l->pct_want) {
            l->pct_want = want;
            l->pct_at = l->n;
        }
        if (!l->pct_set || (l->pct != l->pct_want && l->n - l->pct_at >= 20)) {
            l->pct = l->pct_want;
            l->pct_set = 1;
        }
        int pw, ph;
        ps2_live_render_size(l, l->pct, pal, &pw, &ph);
        if (pw > 0 && ph > 0 && (pw != l->native_w || ph != l->native_h)) {
            l->menu.set_native(l->menu.user, pw, ph);
            if (l->native_w) ++l->st.scale_changes;
            l->native_w = pw;
            l->native_h = ph;
            if (ps2_live_over_profile(l, l->pct, pal))
                fprintf(stderr, "ps2_live: render_scale %d %% (%dx%d) is above this machine's hardware profile (x%d): the game may slow down, AUTO stays within it\n",
                        l->pct, pw, ph, l->max_scale);
            int s = (ph + (int)(pal ? 256u : 224u)) / (int)(pal ? 512u : 448u); /* shown in the stats: rounded */
            l->scale = s < 1 ? 1 : s;
        }
        return;
    }
    int ww, wh;
    ps2_window_output_size(l->win, &ww, &wh);
    int want = ps2_window_auto_scale(ww, wh, pal ? 512u : 448u);
    if (l->auto_cap >= 1 && want > l->auto_cap) want = l->auto_cap;
    if (l->max_scale >= 1 && want > l->max_scale) want = l->max_scale; /* DEC-122 */
    if (want != l->scale) {
        l->scale = l->menu.set_scale(l->menu.user, want);
        ++l->st.scale_changes;
    }
}

void ps2_live_set_auto_lines(Ps2Live* l, int lines) { l->auto_lines = lines > 0 ? lines : 0; }
void ps2_live_set_pal60(Ps2Live* l, int on) { l->pal60 = on != 0; }
/* the game's pace: 50 Hz only for a PAL picture without pal60 (DEC-130) */
static int rate_pal(const Ps2Live* l, int pal) { return pal && !l->pal60; }

void ps2_live_set_max_scale(Ps2Live* l, int max_scale) {
    l->max_scale = max_scale > 0 ? max_scale : 0;
    l->native_w = l->native_h = 0; /* applied from the next picture */
}

void ps2_live_destroy(Ps2Live* l) {
    if (l) free(l->bench_us);
    if (!l) return;
    ps2_window_destroy(l->win);
    free(l->rgba);
    free(l);
}

/* DEC-075: no menu over the picture. Fullscreen (F11, Alt+Enter) and the
 * window size (mouse) are written to display.ini when they change, checked
 * every 30 frames (a resize with the mouse is not written at every step). */
static void save_settings(Ps2Live* l) {
    if (!l->save_path[0] || l->n % 30u) return;
    Ps2DisplayOptions o = ps2_window_options(l->win);
    o.internal_scale = l->setting;
    if (!l->have_saved) { l->saved = o; l->have_saved = 1; return; }
    if (memcmp(&o, &l->saved, sizeof o) == 0) return;
    char text[512], part[sizeof l->save_path + 8];
    ps2_display_format(&o, text, sizeof text);
    /* DEC-180: written aside then renamed (a full disk leaves the previous
     * settings), tried again every 30 frames until it is done
     * FR : reglages ecrits a cote puis renommes, reessayes en cas d'echec */
    snprintf(part, sizeof part, "%s.part", l->save_path);
    FILE* f = fopen(part, "wb");
    int ok = f != NULL;
    if (f) {
        ok = fputs(text, f) >= 0;
        ok = fclose(f) == 0 && ok;
        ok = ok && SDL_RenamePath(part, l->save_path);
        if (!ok) remove(part);
    }
    if (!ok) {
        if (l->st.save_failures++ == 0) fprintf(stderr, "ps2_live: settings not saved to %s: tried again until it can be written\n", l->save_path);
        return;
    }
    if (l->st.save_failures && !l->save_ok_said) {
        l->save_ok_said = 1;
        fprintf(stderr, "ps2_live: settings saved after %llu failed tries\n", (unsigned long long)l->st.save_failures);
    }
    l->saved = o;
}

static void pace(Ps2Live* l, int pal) {
    if (l->pace) {
        int resynced;
        uint64_t now = SDL_GetTicksNS(), due = l->start + ps2_live_frame_ns(l->n, rate_pal(l, pal));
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
         * window size starts again from 4x. DEC-105: only when display.ini
         * dynamic_scale = 1 (the game's DYNAMIC); by default the scale chosen
         * is kept (a lowered scale looked pixelated, the player had chosen it) */
        l->win_late += now > due + 2000000u && now < due + 50000000u;
        l->min_late += now > due + 2000000u && now < due + 50000000u;
        l->min_big += now > due + 50000000u;
        if (now > due && now - due > l->min_worst_ns) l->min_worst_ns = now - due;
        if (++l->min_frames >= 3600u) {
            fprintf(stderr, "live: minute %llu: frames=%u late_2_50ms=%u stalls=%u worst_ms=%.1f waited_ms=%llu scale=%d native=%dx%d\n",
                    (unsigned long long)++l->minutes, l->min_frames, l->min_late, l->min_big, (double)l->min_worst_ns / 1e6,
                    (unsigned long long)(l->min_wait_ns / 1000000u), l->scale, l->native_w, l->native_h);
            fflush(stderr);
            l->min_frames = l->min_late = l->min_big = 0;
            l->min_worst_ns = l->min_wait_ns = 0;
        }
        if (++l->win_frames >= 120) {
            int bad = l->win_late * 10u > l->win_frames;
            if (bad && l->bad_windows >= 1 && l->setting == PS2_SCALE_AUTO && l->menu.set_native && l->native_frac > 4 &&
                ps2_window_options(l->win).dynamic_scale) {
                --l->native_frac; /* native resolution, DYNAMIC: an eighth less, down to half */
                ++l->st.scale_downs;
                bad = 0;
            } else if (bad && l->bad_windows >= 1 && l->scale > 1 && l->menu.set_scale && ps2_window_options(l->win).dynamic_scale &&
                       !(l->setting == PS2_SCALE_AUTO && l->menu.set_native)) {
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
        uint64_t wait = ps2_live_wait_ns(&l->start, now, l->n, rate_pal(l, pal), &resynced);
        l->st.resyncs += (uint64_t)resynced;
        if (wait) { SDL_DelayPrecise(wait); l->st.waited_ns += wait; l->min_wait_ns += wait; }
    }
}

void ps2_live_wait_due(Ps2Live* l, int pal) {
    if (l->waited) return;
    pace(l, pal);
    l->waited = 1;
}

static void show(Ps2Live* l);

static int pace_and_show(Ps2Live* l, int pal) {
    auto_scale(l, pal);
    save_settings(l);
    if (!l->waited) pace(l, pal);
    l->waited = 0;
    /* DEC-120 (DEC-076's 30 generalised): the pictures shown are limited
     * by the fps setting, or by the screen's refresh with VSync; the pace
     * stays the game's (59.94 / 50) whatever the limit */
    if (l->n >= l->refresh_at) {
        l->refresh_mhz = ps2_window_refresh_mhz(l->win);
        l->refresh_at = l->n + 120;
    }
    l->st.refresh_mhz = l->refresh_mhz;
    l->st.cap_mhz = ps2_live_cap_mhz(ps2_window_options(l->win).fps, l->refresh_mhz, ps2_window_vsync_active(l->win));
    tell_cadence(l, ps2_live_game_mhz(rate_pal(l, pal)));
    if (ps2_live_pick(&l->pick_acc, ps2_live_game_mhz(rate_pal(l, pal)), l->st.cap_mhz)) {
        const uint64_t t0 = SDL_GetTicksNS();
        show(l);
        l->st.show_ns += SDL_GetTicksNS() - t0;
        ++l->st.shown;
    }
    ++l->n;
    ++l->st.frames;
    if (!l->w) ++l->st.black;
    return 1;
}

static void show(Ps2Live* l) {
    static const uint8_t black[4] = {0, 0, 0, 255};
    if (l->w) ps2_window_present(l->win, l->rgba, l->w, l->h);
    else ps2_window_present(l->win, black, 1, 1);
    if (l->bench) { /* DEC-117 */
        const uint64_t now = SDL_GetTicksNS();
        if (l->bench_last) {
            if (l->bench_n == l->bench_cap) {
                size_t c = l->bench_cap ? 2 * l->bench_cap : 65536;
                uint32_t* p = realloc(l->bench_us, c * sizeof *p);
                if (p) { l->bench_us = p; l->bench_cap = c; }
            }
            const uint64_t us = (now - l->bench_last) / 1000u;
            if (l->bench_n < l->bench_cap) l->bench_us[l->bench_n++] = us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
        }
        l->bench_last = now;
    }
}

static int cmp_u32_desc(const void* a, const void* b) {
    const uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? 1 : x > y ? -1 : 0;
}

/* worst share of frame times, averaged, as pictures per second ("1 % low") */
static double low_fps(const uint32_t* desc, size_t n, double share) {
    size_t k = (size_t)((double)n * share);
    if (k < 1) k = 1;
    double sum = 0;
    for (size_t i = 0; i < k; ++i) sum += desc[i];
    return sum > 0 ? 1e6 * (double)k / sum : 0;
}

int ps2_live_bench(const Ps2Live* l, FILE* times, char* out, size_t out_size) {
    if (!l->bench || l->bench_n < 2) return 0;
    const size_t n = l->bench_n;
    if (times)
        for (size_t i = 0; i < n; ++i) fprintf(times, "%u\n", l->bench_us[i]);
    uint32_t* d = malloc(n * sizeof *d);
    if (!d) return 0;
    memcpy(d, l->bench_us, n * sizeof *d);
    qsort(d, n, sizeof *d, cmp_u32_desc);
    double sum = 0;
    size_t over25 = 0, over50 = 0;
    for (size_t i = 0; i < n; ++i) {
        sum += d[i];
        over25 += d[i] > 25000u;
        over50 += d[i] > 50000u;
    }
    snprintf(out, out_size, "pictures=%zu seconds=%.1f avg_fps=%.2f low1_fps=%.2f low01_fps=%.2f min_fps=%.2f "
             "frame_ms_avg=%.2f p99_ms=%.2f max_ms=%.2f over25ms=%zu over50ms=%zu",
             n, sum / 1e6, 1e6 * (double)n / sum, low_fps(d, n, 0.01), low_fps(d, n, 0.001), d[0] ? 1e6 / d[0] : 0.0,
             sum / (double)n / 1000.0, d[n / 100] / 1000.0, d[0] / 1000.0, over25, over50);
    free(d);
    return 1;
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
    } else if (rgba) {
        l->w = l->h = 0; /* a new VBLANK without a picture: black */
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

uint64_t ps2_live_now_ns(void) { return SDL_GetTicksNS(); }

Ps2LiveStats ps2_live_stats(const Ps2Live* l) {
    Ps2LiveStats s = l->st;
    s.scale = l->scale;
    return s;
}
