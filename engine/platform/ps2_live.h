/* Live presentation (DEC-028): the picture read out from the PCRTC is shown
 * at every guest VBLANK while the program runs, in the window of
 * ps2_window.h (4:3, nearest neighbour), and the window's events are
 * processed so that the keyboard reaches SDL (host input, DEC-027).
 *
 * Pacing: the guest clock is not real time (1 cycle per instruction). With
 * pacing on, frame n is not shown before start + n / rate (59.94 Hz NTSC,
 * 50 Hz PAL): the program never runs faster than the console's display
 * rate. When the host is behind by more than PS2_LIVE_RESYNC frames (slow
 * host, long load), the schedule restarts from now instead of running fast
 * to catch up (CLAUDE.md section 13: the simulation is never sped up).
 * The window's own VSync is turned off while pacing, so that the two do not
 * add up. */
#ifndef PS2_LIVE_H
#define PS2_LIVE_H

#include <stddef.h>
#include <stdint.h>

#include "graphics/ps2_gs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_LIVE_RESYNC 3 /* frames behind before the schedule restarts */

typedef struct Ps2Live Ps2Live;

typedef struct Ps2LiveStats {
    uint64_t frames;   /* frames shown */
    uint64_t black;    /* of which: no displayable picture (black) */
    uint64_t resyncs;  /* schedule restarted (host behind) */
    uint64_t waited_ns;/* time spent waiting for the schedule */
} Ps2LiveStats;

/* Opens the window. Returns NULL (message in err) without a video device. */
Ps2Live* ps2_live_create(const char* title, int pace, char* err, size_t err_size);
void ps2_live_destroy(Ps2Live* l);
/* One guest VBLANK: events, picture of gs (black if none), pacing.
 * Returns 0 once the user asked to close the window. */
int ps2_live_frame(Ps2Live* l, Ps2Gs* gs, int pal);
/* The same in two halves, when the GS runs on another thread (ps2_pipe.h):
 * capture reads the picture of gs into *rgba (grown as needed, *cap in
 * pixels; no SDL call, any thread), returns 0 and w = h = 0 if none;
 * present shows a captured picture (NULL: black) with the pacing above. */
int ps2_live_capture(Ps2Gs* gs, uint8_t** rgba, size_t* cap, uint32_t* w, uint32_t* h);
int ps2_live_present(Ps2Live* l, const uint8_t* rgba, uint32_t w, uint32_t h, int pal);
/* Keeps showing the last picture until the window is closed. */
void ps2_live_hold(Ps2Live* l);
Ps2LiveStats ps2_live_stats(const Ps2Live* l);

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
