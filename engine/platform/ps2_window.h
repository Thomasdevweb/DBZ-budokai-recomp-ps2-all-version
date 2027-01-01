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
    int internal_scale;  /* PS2_SCALE_AUTO, PS2_SCALE_OFF (DEC-105: drawn at
                          * the console's resolution, never changed), or
                          * 1 .. 4 */
    int widescreen;      /* picture shape: PS2_ASPECT_* (DEC-076: the game's
                          * camera is widened, ISSUE-099; 16:10 for the
                          * Steam Deck's screen, DEC-084) */
    int fps;             /* DEC-120: most pictures shown per second, the
                          * game itself always runs at the console's rate
                          * (59.94 NTSC, 50 PAL): PS2_FPS_AUTO (default) the
                          * screen's refresh when VSync is on (all the
                          * game's pictures on a screen of 59.94 Hz or
                          * more), 10..300, or PS2_FPS_MAX (no limit). No
                          * picture is ever made up: above the game's rate
                          * the limit changes nothing.
                          * FR : limite d'images montrees par seconde ; le
                          * jeu tourne toujours a la cadence de la console */
    int renderer;        /* DEC-079: PS2_RENDERER_*, the graphics API the
                          * game is drawn and shown with; read at start */
    int vsync;           /* DEC-084: 1 (default) each picture is shown at the
                          * screen's refresh (no tearing); 0 off;
                          * PS2_VSYNC_ADAPTIVE (DEC-120): a picture in time
                          * waits for the refresh, a late one is shown at
                          * once (may tear) where the driver offers it */
    int hdr;             /* DEC-095: 0 (default) or 1: shown on an HDR screen
                          * in HDR (scRGB), the brightest parts of the
                          * (SDR) picture spread into the screen's headroom;
                          * only where SDL reports an HDR display */
    int dynamic_scale;   /* DEC-105: 0 (default) the internal scale is never
                          * lowered by itself; 1: lowered while this machine
                          * cannot keep the pace (DEC-070 / DEC-072) */
    int render_scale;    /* DEC-158: native resolution, percent of the
                          * picture's size on the screen (25..400 by 5;
                          * see ps2_render_scaled_size), or
                          * PS2_RENDER_SCALE_AUTO (default): 100 % within
                          * the hardware profile's limit (DEC-122) */
} Ps2DisplayOptions;
enum { PS2_ASPECT_4_3 = 0, PS2_ASPECT_16_9 = 1, PS2_ASPECT_16_10 = 2, PS2_ASPECT_COUNT };
/* "4:3", "16:9", "16:10"; *w : *h the shape */
const char* ps2_aspect_name(int aspect);
void ps2_aspect_ratio(int aspect, int* w, int* h);
enum { PS2_RENDERER_AUTO = 0, PS2_RENDERER_VULKAN, PS2_RENDERER_OPENGL, PS2_RENDERER_D3D11, PS2_RENDERER_CPU, PS2_RENDERER_COUNT };
/* "auto", "vulkan", "opengl", "direct3d11", "cpu" (display.ini values) */
const char* ps2_renderer_name(int renderer);
/* DEC-120: fps values (display.ini "auto", "max") and adaptive VSync
 * (display.ini "vsync = adaptive") */
#define PS2_FPS_AUTO 0
#define PS2_FPS_MAX (-1)
#define PS2_FPS_MIN_CAP 10
#define PS2_FPS_MAX_CAP 300
#define PS2_VSYNC_ADAPTIVE 2
/* internal_scale chosen from the window: ps2_window_auto_scale */
#define PS2_SCALE_AUTO 0
/* DEC-105: the console's resolution, chosen (display.ini "off") */
#define PS2_SCALE_OFF (-1)
/* DEC-158: "Scale de résolution" (render_scale of display.ini) */
#define PS2_RENDER_SCALE_AUTO 0
#define PS2_RENDER_SCALE_MIN 25
#define PS2_RENDER_SCALE_MAX 400
#define PS2_RENDER_SCALE_STEP 5
#define PS2_RENDER_MAX_W 7680 /* 8K: the largest size drawn */
#define PS2_RENDER_MAX_H 4320
/* The size drawn for a picture of pw x ph on the screen at pct percent:
 * rounded, the shape kept, at most 7680 x 4320 (both sides reduced by the
 * same ratio), at least 320 x 240. The renderer may still lower it to fit
 * the device (native_scale) and never draws below the console's size. */
void ps2_render_scaled_size(int pw, int ph, int pct, int* w, int* h);
/* 960x720 windowed, nearest, no integer scaling, internal scale auto, 4:3,
 * pictures per second auto (DEC-120) */
void ps2_display_defaults(Ps2DisplayOptions* o);
/* Reads "key = value" lines (display.ini; '#' or ';' start a comment):
 * window = WIDTHxHEIGHT, fullscreen = 0|1, filter = nearest|linear|sharp,
 * integer_scale = 0|1, internal_scale = auto|off|1..4, aspect = 4:3|16:9|16:10,
 * fps = auto|max|10..300, renderer = auto|vulkan|opengl|direct3d11|cpu,
 * vsync = 0|1|adaptive,
 * hdr = 0|1, dynamic_scale = 0|1, render_scale = auto|25..400 (by 5). Keys left out keep their
 * value. Returns 1, or 0 with the first bad line in err (the lines before it
 * are applied). */
int ps2_display_parse(Ps2DisplayOptions* o, const char* text, char* err, size_t err_size);
/* Writes o in the format ps2_display_parse reads (every key). */
void ps2_display_format(const Ps2DisplayOptions* o, char* out, size_t out_size);

/* DEC-079: the presentation uses the same graphics API as the renderer
 * ("vulkan", "opengl", "direct3d11"; NULL or other: SDL's choice). Call
 * before ps2_window_create; SDL's own choice if that API cannot present. */
void ps2_window_set_driver(const char* api);
/* DEC-151 / DEC-152: direct presentation. The renderer presents on the
 * window itself (the picture stays on the GPU); SDL's renderer is
 * used instead with HDR, the touch controls, or when this fails. The view
 * handed to present: see Ps2GpuPresent (graphics/ps2_gpu.h), same fields.
 * Call before ps2_window_create; NULL: none. */
typedef struct Ps2WindowView {
    int slot;
    const uint8_t* pixels;
    uint32_t pw, ph, ow, oh;
    int dx, dy;
    uint32_t dw, dh, mw, mh;
    int linear, vsync;
    uint8_t* shot;
} Ps2WindowView;
typedef struct Ps2WindowDirect {
    void* user;
    int (*kind)(void* user);                    /* ps2_gpu_present_kind: 0 none, 1 Vulkan, 2 OpenGL, 3 HWND */
    void* (*instance)(void* user);              /* kind 1: the VkInstance */
    int (*start)(void* user, uint64_t surface); /* 1: presents on it (VkSurfaceKHR, SDL_Window*, HWND) */
    void (*stop)(void* user);
    int (*present)(void* user, const Ps2WindowView* v); /* 1, 0 (nothing shown), -1 failure */
    int (*vsync)(void* user);                   /* VSync in effect */
    int (*slot_of)(const uint8_t* rgba, uint32_t w, uint32_t h); /* a picture kept on the GPU, else -1 */
} Ps2WindowDirect;
void ps2_window_set_direct(const Ps2WindowDirect* d);
/* SDL's name of the presentation driver in use */
const char* ps2_window_driver(const Ps2Window* w);

/* DEC-202: the country set in the system (ISO 3166, two letters, "" when
 * unknown) and its languages in order of preference ("fr-FR,en-US"). No
 * window needed. FR : pays et langues du systeme. */
void ps2_window_locale(char country[3], char* languages, size_t size);
/* Returns NULL (message in err) if no video device is available. */
Ps2Window* ps2_window_create(const char* title, int width, int height, char* err, size_t err_size);
void ps2_window_destroy(Ps2Window* w);
/* Shows an RGBA picture (R, G, B, A bytes per pixel). Returns 0 on error. */
int ps2_window_present(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height);
/* Turns the presentation's VSync on (default) or off. */
void ps2_window_set_vsync(Ps2Window* w, int on);
/* DEC-120: refresh rate of the window's screen in mHz (59940 = 59.94 Hz),
 * 0 if SDL does not know it. FR : frequence de l'ecran de la fenetre. */
uint32_t ps2_window_refresh_mhz(Ps2Window* w);
/* DEC-120: VSync in effect: 0, 1 or PS2_VSYNC_ADAPTIVE (1 when adaptive
 * was asked and the driver refused it). */
int ps2_window_vsync_active(const Ps2Window* w);
/* DEC-095: 1 when the pictures are shown in HDR now (hdr asked for, and the
 * renderer and the screen take it), else 0. */
int ps2_window_hdr_active(const Ps2Window* w);
/* DEC-095: the SDR -> HDR curve, per colour channel: byte v (sRGB) to a
 * linear value as a half float, 1.0 = SDR white. Identical to the plain sRGB
 * decoding up to 0.5 (shadows and mid-tones unchanged), then rising
 * smoothly (same slope at 0.5) to `peak` (>= 1) for 255. Exposed for tests. */
void ps2_window_hdr_curve(float peak, uint16_t lut[256]);
/* Processes window events; returns 0 once the user asked to close. */
int ps2_window_poll(Ps2Window* w);
/* DEC-110: on-screen touch controls (input/ps2_touch.h), on by default on
 * Android, PS2_RUNNER_TOUCH=1 / 0 turns them on / off. Drawn over the
 * picture by ps2_window_present, fed by the finger events of
 * ps2_window_poll, hidden while ps2_window_touch_gamepad says a gamepad is
 * connected. ps2_window_touch_state: the state packed by ps2_touch_pack (to
 * merge with ps2_touch_merge), readable from any thread. One game window
 * per process. */
uint64_t ps2_window_touch_state(void);
void ps2_window_touch_gamepad(int connected);
/* Current settings (F11 or Alt+Enter toggle fullscreen; the window may be
 * resized with the mouse). There is no menu over the picture (DEC-075). */
Ps2DisplayOptions ps2_window_options(const Ps2Window* w);
/* Applies display settings (window size, fullscreen, filter, scaling,
 * VSync, HDR). Full screen uses the screen mode of the window's size when
 * the screen has exactly that one (DEC-095: the game is then shown at that
 * resolution), else the desktop's. */
void ps2_window_apply(Ps2Window* w, const Ps2DisplayOptions* o);
/* Destination rectangle of a picture in a window of size (ww, wh): the
 * largest 4:3 rectangle, centred. Exposed for tests. */
void ps2_window_fit(int ww, int wh, int* x, int* y, int* w, int* h);
/* Same with the shape rw:rh (4:3 or 16:9) */
void ps2_window_fit_ratio(int ww, int wh, int rw, int rh, int* x, int* y, int* w, int* h);
/* The same with integer scaling for a source src_h lines high: the height is
 * the largest multiple of src_h that fits (when at least 1), the width 4/3 of
 * it. Exposed for tests. */
void ps2_window_fit_integer(int ww, int wh, uint32_t src_h, int* x, int* y, int* w, int* h);
/* Automatic internal scale (DEC-069, DEC-099): the largest N (1..4) for
 * which a picture of N * src_h lines is not higher than the 4:3 rectangle
 * of a window of size (ww, wh): never more lines drawn than shown (448
 * lines: N = 1 up to 895 lines, 2 for 1080, 3 for 1440, 4 for 2160). */
int ps2_window_auto_scale(int ww, int wh, uint32_t src_h);
/* Size in pixels the pictures are presented at (window or screen). */
void ps2_window_output_size(Ps2Window* w, int* ww, int* wh);
/* Native resolution: size of the rectangle the picture is shown in (format
 * and integer_scale of the options, src_h picture lines), as
 * ps2_window_present places it; 0 x 0 if unknown. */
void ps2_window_picture_size(Ps2Window* w, uint32_t src_h, int* pw, int* ph);
/* Window sizes offered (DEC-069, list of DEC-095: the usual screen
 * resolutions), smallest first; the picture keeps its shape, bars on the
 * sides or above and below. ps2_window_size_count / ps2_window_size give
 * the list.
 * ps2_window_next_size gives the size `step` (+1 / -1) after (w, h) in that
 * list, skipping sizes larger than (max_w, max_h) when those are > 0; a size
 * not in the list moves to the nearest one in that direction. Wraps around. */
void ps2_window_next_size(int w, int h, int step, int max_w, int max_h, int* out_w, int* out_h);
int ps2_window_size_count(void);
void ps2_window_size(int i, int* w, int* h);
/* Size of the desktop of the window's screen (0 x 0 if unknown). */
void ps2_window_desktop_size(Ps2Window* w, int* dw, int* dh);

#ifdef __cplusplus
}
#endif
#endif
