/* Host keyboard and gamepads through SDL3 (DEC-027): fills the SDL-free
 * snapshot of engine/input/ps2_input.h and drives the gamepad's rumble.
 *
 * - Every gamepad SDL knows is opened (up to 8, hot-plug checked at each
 *   sample): Xbox, PlayStation 3 / 4 / 5, Switch, GameCube adapters... The
 *   game follows the last one used (a button pressed, a stick or trigger
 *   moved), which also gets the rumble (DEC-069). PS2_RUNNER_PAD=GUID (the
 *   gamepad chosen in the launcher, DEC-072): while a gamepad with that
 *   SDL GUID is connected, it alone drives the game from the start.
 * - Mappings: SDL's own, then the SDL_GameControllerDB files named by
 *   PS2_RUNNER_PAD_DB and PS2_RUNNER_PAD_DB_USER; a joystick still unknown
 *   gets the guessed layout of ps2_input_guess_mapping (USB adapters).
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
/* Name of the active gamepad (the last one used), or NULL. */
const char* ps2_host_input_gamepad(const Ps2HostInput* in);
/* Family of the active gamepad, from SDL's type, its maker and the letters
 * SDL gives its buttons: which pictures of buttons to show (DEC-211). */
enum {
    PS2_PAD_NONE, PS2_PAD_XBOX360, PS2_PAD_XBOX, PS2_PAD_PS4, PS2_PAD_PS5, PS2_PAD_SWITCH, PS2_PAD_ABXY, PS2_PAD_GENERIC,
    PS2_PAD_CROSSES /* PlayStation 3, adapters of PlayStation 2 pads */
};
int ps2_host_input_family(const Ps2HostInput* in);
/* Letter or digit of a key of Ps2HostState on the player's keyboard (AZERTY,
 * QWERTZ...), 0 if it has none. */
char ps2_host_input_key_letter(int key);
/* Gamepads open; mappings read from the PS2_RUNNER_PAD_DB files. */
int ps2_host_input_count(const Ps2HostInput* in);
int ps2_host_input_db_mappings(const Ps2HostInput* in);
/* diagnostics */
uint64_t ps2_host_input_rumbles(const Ps2HostInput* in); /* rumble requests sent */

#ifdef __cplusplus
}
#endif
#endif
