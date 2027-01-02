/* Host input to DualShock 2 input (DEC-027).
 *
 * Turns a snapshot of the host's keyboard and gamepad (Ps2HostState, filled
 * by a platform backend such as engine/platform/ps2_host_input.c) into the
 * state of the DualShock 2 described by ps2_ds2.h, through a mapping table
 * (Ps2InputMap) that can be changed. This file knows nothing of SDL: key
 * numbers are USB HID usage IDs (the values SDL uses for its scancodes), and
 * gamepad buttons and axes follow the positional layout SDL uses (south,
 * east, west, north...), which is the DualShock's own layout.
 *
 * Rules (docs/technical/INPUT_PHASE5.md):
 * - a DualShock 2 button is pressed if its key, its gamepad button or its
 *   gamepad trigger (at or past the threshold) is;
 * - pressure: 0xff for a pressed key or digital button, the trigger value
 *   for a trigger (the largest source wins), 0 when released;
 * - sticks: the gamepad axes (-32768..32767 to 0x00..0xff, centre 0x80), or
 *   full deflection for the stick keys, which take precedence. */
#ifndef PS2_INPUT_H
#define PS2_INPUT_H

#include <stddef.h>
#include <stdint.h>

#include "input/ps2_ds2.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_HOST_KEYS 512 /* USB HID usage IDs (SDL scancodes are below 512) */

/* gamepad buttons and axes (values of SDL_GamepadButton / SDL_GamepadAxis) */
enum {
    PS2_HOST_SOUTH, PS2_HOST_EAST, PS2_HOST_WEST, PS2_HOST_NORTH, PS2_HOST_BACK, PS2_HOST_GUIDE,
    PS2_HOST_START, PS2_HOST_LSTICK, PS2_HOST_RSTICK, PS2_HOST_LSHOULDER, PS2_HOST_RSHOULDER,
    PS2_HOST_DPAD_UP, PS2_HOST_DPAD_DOWN, PS2_HOST_DPAD_LEFT, PS2_HOST_DPAD_RIGHT, PS2_HOST_BUTTONS,
    PS2_HOST_TOUCHPAD = 20 /* pressed; no button of the DualShock 2, for our own panels (DEC-222) */
};
enum { PS2_HOST_LX, PS2_HOST_LY, PS2_HOST_RX, PS2_HOST_RY, PS2_HOST_LT, PS2_HOST_RT, PS2_HOST_AXES };

typedef struct Ps2HostState {
    uint8_t key[PS2_HOST_KEYS]; /* 1 = held */
    uint8_t gamepad;            /* a gamepad is open */
    uint8_t touchpad;           /* it has a touchpad that can be pressed */
    uint32_t buttons;           /* 1 << PS2_HOST_* */
    int16_t axis[PS2_HOST_AXES];/* sticks -32768..32767 (up / left negative), triggers 0..32767 */
} Ps2HostState;

/* stick directions in Ps2InputMap.stick_key */
enum { PS2_STICK_UP, PS2_STICK_DOWN, PS2_STICK_LEFT, PS2_STICK_RIGHT };

typedef struct Ps2InputMap {
    uint16_t key[16];          /* key for DualShock 2 button bit i (0 = none) */
    int8_t button[16];         /* gamepad button for bit i (-1 = none) */
    int8_t trigger[16];        /* gamepad trigger axis for bit i (PS2_HOST_LT / RT, -1 = none) */
    uint16_t lstick_key[4], rstick_key[4]; /* PS2_STICK_* keys (0 = none) */
    int16_t trigger_threshold; /* trigger value from which the button counts as pressed */
} Ps2InputMap;

/* Default mapping (choice of this project, see INPUT_PHASE5.md). */
void ps2_input_map_default(Ps2InputMap* m);
/* Host snapshot to DualShock 2 input. */
void ps2_input_apply(const Ps2InputMap* m, const Ps2HostState* h, Ps2Ds2Input* out);
/* Circle and cross exchanged, buttons and pressures (DEC-110: cross
 * confirms in the menus of a Japanese game). */
void ps2_input_swap_confirm(Ps2Ds2Input* in);
/* One stick axis: -32768 -> 0x00, 0 -> 0x80, 32767 -> 0xff. */
uint8_t ps2_input_axis(int16_t v);
/* Motor state of the DualShock 2 as gamepad rumble strengths (0..0xffff):
 * large motor (low frequency) = its value x 257, small motor (high
 * frequency) = 0xffff when on. */
void ps2_input_rumble(const Ps2Ds2* d, uint16_t* low, uint16_t* high);
/* Gamepad mapping (SDL's mapping text, "GUID,name,a:b2,...") for a
 * controller no mapping knows (DEC-069), with the button order of common
 * PlayStation-style USB adapters ⚠ (a guess, not checked on every adapter):
 * buttons 0-3 triangle, circle, cross, square; 4-7 L2, R2, L1, R1; 8 select,
 * 9 start, 10-11 L3, R3; hat 0 = D-pad; axes 0-1 left stick, 2-3 right
 * stick. Only the buttons, axes and hat the device has are mapped; commas in
 * the name are replaced. Returns the length written, 0 if it does not fit or
 * the device has fewer than 4 buttons or no axis pair nor hat for
 * directions. */
size_t ps2_input_guess_mapping(const char* guid, const char* name, int buttons, int axes, int hats, char* out, size_t out_size);

#ifdef __cplusplus
}
#endif
#endif
