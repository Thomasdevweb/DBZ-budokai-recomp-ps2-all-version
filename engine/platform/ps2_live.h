/* Live presentation (DEC-028): the picture read out from the PCRTC is shown
 * at every guest VBLANK while the program runs, in the window of
 * ps2_window.h (4:3; size, fullscreen and filter set by ps2_live_display),
 * and the window's events are
 * processed so that the keyboard reaches SDL (host input, DEC-027).
 *
 * Pacing: the guest clock is not real time (1 cycle per instruction). With
 * pacing on, frame n is not shown before start + n / rate (59.94 Hz NTSC,
 * 50 Hz PAL): the program never runs faster than the console's display
 * rate. A frame that comes late is shown at once, and the next ones too
 * until the schedule is met again: a delay of less than PS2_LIVE_RESYNC
 * frames is caught up, which keeps the game's average speed (and the sound)
 * on real time. When the host is behind by more (slow host, long load), the
 * schedule restarts from now instead of running fast for long (CLAUDE.md
 * section 13: the simulation is never sped up beyond the console's rate).
 * The window's own VSync is turned off while pacing, so that the two do not
 * add up. */
#ifndef PS2_LIVE_H
#define PS2_LIVE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "graphics/ps2_gs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Frames behind before the schedule restarts: about the sound's lead
 * (PS2_AUDIO_LEAD_MS), so that a short heavy passage is caught up (the
 * frames due are shown at once, the game's average speed stays the
 * console's) and the queued sound keeps its lead; a restart drops that
 * delay for good, and the sound's lead with it (DEC-059). */
#define PS2_LIVE_RESYNC 5

typedef struct Ps2Live Ps2Live;

typedef struct Ps2LiveStats {
    uint64_t frames;   /* frames shown */
    uint64_t black;    /* of which: no displayable picture (black) */
    uint64_t resyncs;  /* schedule restarted (host behind) */
    uint64_t waited_ns;/* time spent waiting for the schedule */
    uint64_t show_ns;  /* time spent presenting, swapchain included (DEC-163) */
    uint64_t late;     /* frames ready after their due time (paced) */
    uint64_t late_max_ns; /* worst lateness */
    uint64_t late_max_frame; /* frame of the worst lateness */
    uint64_t late_big; /* frames more than 50 ms late (stalls) */
    uint64_t scale_downs; /* scale lowered because frames were late (DEC-070; also a chosen scale, DEC-072) */
    uint64_t scale_changes; /* internal scale changed by the auto setting (DEC-069) */
    uint64_t save_failures; /* DEC-180: display.ini could not be written (tried again) */
    int scale;         /* internal scale in use */
    uint64_t shown;    /* DEC-120: pictures actually presented (frames minus
                        * those left out by the fps limit) */
    uint32_t refresh_mhz; /* DEC-120: screen refresh (mHz, 0 unknown) */
    uint32_t cap_mhz;  /* DEC-120: pictures per second limit in use (mHz, 0: none) */
} Ps2LiveStats;

/* Opens the window. Returns NULL (message in err) without a video device. */
Ps2Live* ps2_live_create(const char* title, int pace, char* err, size_t err_size);
/* SDL's presentation driver (DEC-079: ps2_window_set_driver before create) */
const char* ps2_live_driver(const Ps2Live* l);
void ps2_live_destroy(Ps2Live* l);
/* One guest VBLANK: events, picture of gs (black if none), pacing.
 * Returns 0 once the user asked to close the window. */
int ps2_live_frame(Ps2Live* l, Ps2Gs* gs, int pal);
/* The same in two halves, when the GS runs on another thread (ps2_pipe.h):
 * capture reads the picture of gs into *rgba (grown as needed, *cap in
 * pixels; no SDL call, any thread), returns 0 and w = h = 0 if none;
 * present shows a captured picture (NULL: black) with the pacing above.
 * field: CSR FIELD of the VBLANK captured (ps2_gs_display_field). */
int ps2_live_capture(Ps2Gs* gs, uint8_t** rgba, size_t* cap, uint32_t* w, uint32_t* h, uint32_t field);
int ps2_live_present(Ps2Live* l, const uint8_t* rgba, uint32_t w, uint32_t h, int pal);
/* Same without copying (DEC-070): the picture in *rgba (capacity *cap
 * pixels, malloc'd) becomes the window's, and *rgba / *cap receive the
 * window's previous buffer for the next capture. rgba == NULL or *rgba ==
 * NULL with w = 0: no new picture, the last one stays on screen. */
int ps2_live_present_swap(Ps2Live* l, uint8_t** rgba, size_t* cap, uint32_t w, uint32_t h, int pal);
/* The pacing wait of the next present, done now (DEC-070): the caller then
 * takes the newest picture, which may have been finished meanwhile (one
 * frame less of latency when the GS thread keeps up). */
void ps2_live_wait_due(Ps2Live* l, int pal);
/* Display settings of the window (ps2_window.h): size, fullscreen, filter. */
struct Ps2DisplayOptions;
/* Current display settings (window size, fullscreen, aspect, fps...) */
void ps2_live_options(const Ps2Live* l, struct Ps2DisplayOptions* out);
/* DEC-095: size of the desktop of the window's screen (0 x 0 if unknown),
 * and 1 when the pictures are shown in HDR now */
void ps2_live_desktop_size(Ps2Live* l, int* w, int* h);
int ps2_live_hdr_active(const Ps2Live* l);
void ps2_live_display(Ps2Live* l, const struct Ps2DisplayOptions* o);
/* Settings of the live window (DEC-075: no menu over the picture).
 * set_scale applies an internal resolution and returns the one used (NULL:
 * none, the players' case since DEC-074; tests use it). Fullscreen (F11,
 * Alt+Enter) and the window size changed by the player are written to
 * save_path (display.ini, ps2_display_format). */
typedef struct Ps2LiveMenu {
    void* user;
    int (*set_scale)(void* user, int scale);
    int scale;              /* internal scale to apply now (1..4), PS2_SCALE_AUTO
                             * (0): follows the window's size (DEC-069), or
                             * PS2_SCALE_OFF: the console's resolution, kept
                             * as that setting (DEC-105) */
    const char* save_path;
    /* native resolution: with PS2_SCALE_AUTO, the picture is drawn at its
     * size on the screen (w x h pixels; called when it changes); NULL: the
     * integer scale AUTO of DEC-095 */
    void (*set_native)(void* user, int w, int h);
} Ps2LiveMenu;
void ps2_live_menu(Ps2Live* l, const Ps2LiveMenu* m);

/* DEC-122: highest internal resolution the "auto" setting may use, in
 * times the console's lines (from the hardware profile; 0: no limit). A
 * scale chosen by the player (x1..x4, OFF) is not limited.
 * FR : plafond de la resolution interne en mode auto (profil materiel). */
void ps2_live_set_max_scale(Ps2Live* l, int max_scale);
/* DEC-208: lines drawn by render_scale AUTO (0: none, the profile decides):
 * the size measured for this machine by the launcher, in the picture's
 * shape, never above 400 % of its size on the screen nor 7680 x 4320 */
void ps2_live_set_auto_lines(Ps2Live* l, int lines);
/* DEC-158: the size the native resolution draws at render_scale pct
 * (PS2_RENDER_SCALE_AUTO or 25..400) for the window as it is now; 0 x 0
 * when minimised; at least 640 x 448 (PAL 512 lines). Shown by the game's menu next to the percentage. */
void ps2_live_render_size(Ps2Live* l, int pct, int pal, int* w, int* h);
/* DEC-178: 1 when percentage pct (not AUTO) draws more than the hardware
 * profile's limit (ps2_live_set_max_scale) would let AUTO draw */
int ps2_live_over_profile(Ps2Live* l, int pct, int pal);

/* DEC-130: the PAL game runs its 60 Hz code variant: a PAL picture (512
 * lines) is paced at 59.94 Hz instead of 50. FR : PAL cadence a 59,94 Hz. */
void ps2_live_set_pal60(Ps2Live* l, int on);

/* Keeps showing the last picture until the window is closed. */
void ps2_live_hold(Ps2Live* l);
Ps2LiveStats ps2_live_stats(const Ps2Live* l);
/* Monotonic clock in ns (SDL_GetTicksNS), for the periodic report (DEC-114).
 * FR : horloge monotone en ns, pour le bilan periodique (DEC-114). */
uint64_t ps2_live_now_ns(void);
/* DEC-117 (PS2_RUNNER_BENCH set): summary of the time between pictures shown
 * (average, 1 % and 0.1 % low, worst, frames over 25 / 50 ms) in out; each
 * time in us, one per line, to times if not NULL. 0 without measures.
 * FR : bilan des ecarts entre images (moyenne, 1 % low, 0,1 % low, pire). */
int ps2_live_bench(const Ps2Live* l, FILE* times, char* out, size_t out_size);

/* DEC-120: pictures per second limit (mHz, 0: none) for the fps setting
 * (PS2_FPS_AUTO, PS2_FPS_MAX or 10..300), the screen's refresh (mHz, 0
 * unknown) and the VSync in effect: AUTO limits to the refresh only with
 * VSync on (a present then waits for the refresh: on a screen slower than
 * the game, showing every picture would slow the game itself down).
 * FR : limite d'images par seconde selon le reglage, l'ecran et la V-sync. */
uint32_t ps2_live_cap_mhz(int fps, uint32_t refresh_mhz, int vsync);
/* DEC-120: whether the picture of this VBLANK is shown, the game running at
 * game_mhz and pictures limited to cap_mhz (0: all shown). The pictures
 * shown are spread evenly: every k-th when the game's rate is k times the
 * limit (within 1 %), else by a running remainder kept in *acc (start at 0).
 * The game's own pace is never changed. Exposed for tests. */
int ps2_live_pick(uint64_t* acc, uint32_t game_mhz, uint32_t cap_mhz);
/* DEC-120: how the game's pictures fall on a screen with VSync:
 * PS2_CADENCE_UNKNOWN (refresh unknown), _EVEN (refresh about k times the
 * game's rate, within 0.5 %: each picture held k refreshes; *slip_s: about
 * every how many seconds one is held a refresh longer or shorter because
 * the two clocks differ, 0 never), _UNEVEN (no whole multiple: pictures
 * held alternately *k and *k + 1 refreshes, even only with variable refresh
 * (VRR: FreeSync, G-Sync) or a screen at a multiple), _SLOWER (screen below
 * the game's rate: pictures left out). Exposed for tests.
 * FR : regularite des images sur un ecran donne. */
enum { PS2_CADENCE_UNKNOWN = 0, PS2_CADENCE_EVEN, PS2_CADENCE_UNEVEN, PS2_CADENCE_SLOWER };
int ps2_live_cadence(uint32_t refresh_mhz, uint32_t game_mhz, uint32_t* k, uint32_t* slip_s);
/* Game rate in mHz: 59940 (NTSC, nominal ⚠) or 50000 (PAL) */
uint32_t ps2_live_game_mhz(int pal);

/* Schedule (exposed for tests): time of frame n after start, in ns. */
uint64_t ps2_live_frame_ns(uint64_t n, int pal);
/* Pacing decision at time now for frame n of a schedule started at *start:
 * returns the time to wait (ns, 0 if due), and moves *start to now - n
 * frames (returning 0) when the host is PS2_LIVE_RESYNC frames late or more.
 * *resynced is set to 1 in that case. */
uint64_t ps2_live_wait_ns(uint64_t* start, uint64_t now, uint64_t n, int pal, int* resynced);

#ifdef __cplusplus
}
#endif
#endif
