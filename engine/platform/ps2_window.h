/* Presentation window (SDL3), phase 5.2.
 *
 * Shows the picture read out from the PCRTC (ps2_gs_display) in a resizable
 * window, keeping the console's 4:3 display aspect whatever the frame
 * buffer width (CLAUDE.md section 11: never distort the proportions), with
 * nearest-neighbour scaling by default (original look) or the filters of
 * Ps2DisplayOptions.
 * The picture is uploaded from the CPU: frames are already in GS local
 * memory after the renderer's flush, so a Vulkan swapchain would not avoid
 * that copy at this stage (phase 11 may keep frames on the GPU). */
#ifndef PS2_WINDOW_H
#define PS2_WINDOW_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2Window Ps2Window;

/* Display settings (CLAUDE.md section 11: each one separate, the picture
 * always 4:3). They change how the console's picture is scaled to the
 * window, not the picture itself: the game still renders at its own
 * resolution (GS local memory). */
enum { PS2_FILTER_NEAREST = 0, PS2_FILTER_LINEAR = 1, PS2_FILTER_SHARP = 2 };
typedef struct Ps2DisplayOptions {
    int width, height;   /* window size in pixels (windowed mode) */
    int fullscreen;      /* borderless, at the desktop's resolution (F11 toggles) */
    int filter;          /* NEAREST: square pixels; LINEAR: bilinear (soft);
                          * SHARP: whole-multiple enlargement by pixel
                          * repetition, then bilinear for the rest (sharp,
                          * without uneven pixel sizes) */
    int integer_scale;   /* picture height a whole multiple of the source's
                          * (black border around it) */
} Ps2DisplayOptions;
/* 960x720 windowed, nearest, no integer scaling */
void ps2_display_defaults(Ps2DisplayOptions* o);
/* Reads "key = value" lines (display.ini; '#' or ';' start a comment):
 * window = WIDTHxHEIGHT, fullscreen = 0|1, filter = nearest|linear|sharp,
 * integer_scale = 0|1. Keys left out keep their value. Returns 1, or 0 with
 * the first bad line in err (the lines before it are applied). */
int ps2_display_parse(Ps2DisplayOptions* o, const char* text, char* err, size_t err_size);

/* Returns NULL (message in err) if no video device is available. */
Ps2Window* ps2_window_create(const char* title, int width, int height, char* err, size_t err_size);
void ps2_window_destroy(Ps2Window* w);
/* Shows an RGBA picture (R, G, B, A bytes per pixel). Returns 0 on error. */
int ps2_window_present(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height);
/* Turns the presentation's VSync on (default) or off. */
void ps2_window_set_vsync(Ps2Window* w, int on);
/* Processes window events; returns 0 once the user asked to close. */
int ps2_window_poll(Ps2Window* w);
/* Applies display settings (window size, fullscreen, filter, scaling). */
void ps2_window_apply(Ps2Window* w, const Ps2DisplayOptions* o);
/* Destination rectangle of a picture in a window of size (ww, wh): the
 * largest 4:3 rectangle, centred. Exposed for tests. */
void ps2_window_fit(int ww, int wh, int* x, int* y, int* w, int* h);
/* The same with integer scaling for a source src_h lines high: the height is
 * the largest multiple of src_h that fits (when at least 1), the width 4/3 of
 * it. Exposed for tests. */
void ps2_window_fit_integer(int ww, int wh, uint32_t src_h, int* x, int* y, int* w, int* h);

#ifdef __cplusplus
}
#endif
#endif
