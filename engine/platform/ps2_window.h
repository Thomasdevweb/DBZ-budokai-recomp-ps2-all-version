/* Presentation window (SDL3), phase 5.2.
 *
 * Shows the picture read out from the PCRTC (ps2_gs_display) in a resizable
 * window, keeping the console's 4:3 display aspect whatever the frame
 * buffer width (CLAUDE.md section 11: never distort the proportions), with
 * nearest-neighbour scaling (original look; filtering is a later option).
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

/* Returns NULL (message in err) if no video device is available. */
Ps2Window* ps2_window_create(const char* title, int width, int height, char* err, size_t err_size);
void ps2_window_destroy(Ps2Window* w);
/* Shows an RGBA picture (R, G, B, A bytes per pixel). Returns 0 on error. */
int ps2_window_present(Ps2Window* w, const uint8_t* rgba, uint32_t width, uint32_t height);
/* Turns the presentation's VSync on (default) or off. */
void ps2_window_set_vsync(Ps2Window* w, int on);
/* Processes window events; returns 0 once the user asked to close. */
int ps2_window_poll(Ps2Window* w);
/* Destination rectangle of a picture in a window of size (ww, wh): the
 * largest 4:3 rectangle, centred. Exposed for tests. */
void ps2_window_fit(int ww, int wh, int* x, int* y, int* w, int* h);

#ifdef __cplusplus
}
#endif
#endif
