/* Host keyboard and gamepads through SDL3 (DEC-027): fills the SDL-free
 * snapshot of engine/input/ps2_input.h and drives the gamepad's rumble.
 *
 * - The first gamepad found is used; it is reopened if unplugged and
 *   another (or the same) one appears (hot-plug, checked at each sample).
 * - Gamepad state is read directly (SDL_GetGamepadButton / Axis) after
 *   SDL_PumpEvents; joystick and gamepad events are then dropped from the
 *   queue, so that a program without a window does not fill it. Window and
 *   keyboard events are left to the window (ps2_window_poll).
 * - Gamepads are read even when no window has the focus
 *   (SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS).
 * - The keyboard is SDL's keyboard state: it only changes while a window of
 *   this program has the keyboard focus (SDL rule). */
#ifndef PS2_HOST_INPUT_H
#define PS2_HOST_INPUT_H

#include <stddef.h>
#include <stdint.h>

#include "input/ps2_input.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2HostInput Ps2HostInput;

/* Returns NULL (message in err) if SDL's gamepad subsystem cannot start. */
Ps2HostInput* ps2_host_input_create(char* err, size_t err_size);
void ps2_host_input_destroy(Ps2HostInput* in);
/* Current keyboard and gamepad state. */
void ps2_host_input_sample(Ps2HostInput* in, Ps2HostState* out);
/* Rumble strengths (0..0xffff), see ps2_input_rumble. Sent when they
 * change, and renewed while they are not zero. */
void ps2_host_input_rumble(Ps2HostInput* in, uint16_t low, uint16_t high);
/* Name of the open gamepad, or NULL. */
const char* ps2_host_input_gamepad(const Ps2HostInput* in);
/* diagnostics */
uint64_t ps2_host_input_rumbles(const Ps2HostInput* in); /* rumble requests sent */

#ifdef __cplusplus
}
#endif
#endif
