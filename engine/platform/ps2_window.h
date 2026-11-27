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
 * always 4:3). All but internal_scale change how the console's picture is
 * scaled to the window, not the picture itself. internal_scale is the
 * resolution the game is drawn at (DEC-064, Vulkan renderer only): N times
 * the console's in each direction, the picture then has N times more
 * pixels (not enlarged). */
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
    int internal_scale;  /* PS2_SCALE_AUTO, or 1 (console resolution) .. 4 */
} Ps2DisplayOptions;
/* internal_scale chosen from the window: ps2_window_auto_scale */
#define PS2_SCALE_AUTO 0
/* 960x720 windowed, nearest, no integer scaling, internal scale auto */
void ps2_display_defaults(Ps2DisplayOptions* o);
/* Reads "key = value" lines (display.ini; '#' or ';' start a comment):
 * window = WIDTHxHEIGHT, fullscreen = 0|1, filter = nearest|linear|sharp,
 * integer_scale = 0|1, internal_scale = auto|1..4. Keys left out keep their
 * value. Returns 1, or 0 with the first bad line in err (the lines before it
 * are applied). */
int ps2_display_parse(Ps2DisplayOptions* o, const char* text, char* err, size_t err_size);
/* Writes o in the format ps2_display_parse reads (every key). */
void ps2_display_format(const Ps2DisplayOptions* o, char* out, size_t out_size);

/* Returns NULL (message in err) if no video device is available. */
Ps2Window* ps2_window_create(const char* title, int width, int height, char* err, size_t err_size);
void ps2_window_destroy(Ps2Window* w);
/* Shows an RGBA picture (R, G, B, A bytes per pixel). Returns 0 on error. */
int ps2_window_present(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height);
/* Turns the presentation's VSync on (default) or off. */
void ps2_window_set_vsync(Ps2Window* w, int on);
/* Processes window events; returns 0 once the user asked to close. */
int ps2_window_poll(Ps2Window* w);
/* Settings menu (DEC-064). Asked for with Escape, F1, or on a gamepad
 * Select + Start together or a back paddle: returns 1 once per request.
 * While a menu is shown (ps2_window_set_menu), those inputs and the menu's
 * own ones become navigation events instead, taken with ps2_window_nav. */
int ps2_window_menu_requested(Ps2Window* w);
enum { PS2_NAV_UP = 1, PS2_NAV_DOWN = 2, PS2_NAV_LEFT = 4, PS2_NAV_RIGHT = 8, PS2_NAV_OK = 16, PS2_NAV_BACK = 32 };
/* Navigation events since the last call (PS2_NAV_* bits): arrows / D-pad,
 * Enter or Space / A (south button), Escape or Backspace / B (east button). */
unsigned ps2_window_nav(Ps2Window* w);
/* Gamepad buttons held now (any gamepad; 0 if none), to wait for their release. */
unsigned ps2_window_pad_held(Ps2Window* w);
/* Shows a menu over the picture at the next presents: text of lines
 * separated by '\n' (ASCII), line `selected` highlighted. NULL hides it. */
void ps2_window_set_menu(Ps2Window* w, const char* text, int selected);
/* Current settings (F11 changes fullscreen). */
Ps2DisplayOptions ps2_window_options(const Ps2Window* w);
/* Applies display settings (window size, fullscreen, filter, scaling). */
void ps2_window_apply(Ps2Window* w, const Ps2DisplayOptions* o);
/* Destination rectangle of a picture in a window of size (ww, wh): the
 * largest 4:3 rectangle, centred. Exposed for tests. */
void ps2_window_fit(int ww, int wh, int* x, int* y, int* w, int* h);
/* The same with integer scaling for a source src_h lines high: the height is
 * the largest multiple of src_h that fits (when at least 1), the width 4/3 of
 * it. Exposed for tests. */
void ps2_window_fit_integer(int ww, int wh, uint32_t src_h, int* x, int* y, int* w, int* h);
/* Automatic internal scale (DEC-069): the smallest N (1..4) for which a
 * picture of N * src_h lines is at least as high as the 4:3 rectangle of a
 * window of size (ww, wh); 4 if none is. The picture is then never enlarged
 * by the presentation, only reduced (1080 lines: N = 3 for 448 lines). */
int ps2_window_auto_scale(int ww, int wh, uint32_t src_h);
/* Size in pixels the pictures are presented at (window or screen). */
void ps2_window_output_size(Ps2Window* w, int* ww, int* wh);
/* Window sizes offered by the settings menu (DEC-069), smallest first: 4:3
 * sizes and common 16:9 ones (the picture stays 4:3, bars on the sides).
 * ps2_window_next_size gives the size `step` (+1 / -1) after (w, h) in that
 * list, skipping sizes larger than (max_w, max_h) when those are > 0; a size
 * not in the list moves to the nearest one in that direction. Wraps around. */
void ps2_window_next_size(int w, int h, int step, int max_w, int max_h, int* out_w, int* out_h);
/* Size of the desktop of the window's screen (0 x 0 if unknown). */
void ps2_window_desktop_size(Ps2Window* w, int* dw, int* dh);

#ifdef __cplusplus
}
#endif
#endif
