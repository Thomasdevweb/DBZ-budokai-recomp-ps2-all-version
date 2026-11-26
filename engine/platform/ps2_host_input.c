/* See ps2_host_input.h. */
#include "platform/ps2_host_input.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ps2_input.h follows SDL's numbering */
#define S(a, b) ((int)(a) == (int)(b))
_Static_assert(S(PS2_HOST_SOUTH, SDL_GAMEPAD_BUTTON_SOUTH) && S(PS2_HOST_EAST, SDL_GAMEPAD_BUTTON_EAST) &&
               S(PS2_HOST_WEST, SDL_GAMEPAD_BUTTON_WEST) && S(PS2_HOST_NORTH, SDL_GAMEPAD_BUTTON_NORTH) &&
               S(PS2_HOST_BACK, SDL_GAMEPAD_BUTTON_BACK) && S(PS2_HOST_GUIDE, SDL_GAMEPAD_BUTTON_GUIDE) &&
               S(PS2_HOST_START, SDL_GAMEPAD_BUTTON_START) && S(PS2_HOST_LSTICK, SDL_GAMEPAD_BUTTON_LEFT_STICK) &&
               S(PS2_HOST_RSTICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK) && S(PS2_HOST_LSHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) &&
               S(PS2_HOST_RSHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) && S(PS2_HOST_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_UP) &&
               S(PS2_HOST_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN) && S(PS2_HOST_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT) &&
               S(PS2_HOST_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT),
               "gamepad button numbering");
_Static_assert(S(PS2_HOST_LX, SDL_GAMEPAD_AXIS_LEFTX) && S(PS2_HOST_LY, SDL_GAMEPAD_AXIS_LEFTY) &&
               S(PS2_HOST_RX, SDL_GAMEPAD_AXIS_RIGHTX) && S(PS2_HOST_RY, SDL_GAMEPAD_AXIS_RIGHTY) &&
               S(PS2_HOST_LT, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) && S(PS2_HOST_RT, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER),
               "gamepad axis numbering");
_Static_assert((int)SDL_SCANCODE_COUNT <= PS2_HOST_KEYS, "key array size");
#undef S

#define RUMBLE_MS 1000u    /* length of one rumble request */
#define RUMBLE_RENEW 500u  /* renewed this often while the motors run */

struct Ps2HostInput {
    SDL_Gamepad* gp;
    uint16_t low, high;     /* last rumble sent */
    uint64_t sent_at, rumbles;
};

Ps2HostInput* ps2_host_input_create(char* err, size_t err_size) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        if (err && err_size) snprintf(err, err_size, "SDL_InitSubSystem(GAMEPAD): %s", SDL_GetError());
        return NULL;
    }
    Ps2HostInput* in = calloc(1, sizeof *in);
    if (!in) { SDL_QuitSubSystem(SDL_INIT_GAMEPAD); return NULL; }
    return in;
}

void ps2_host_input_destroy(Ps2HostInput* in) {
    if (!in) return;
    if (in->gp) { SDL_RumbleGamepad(in->gp, 0, 0, 0); SDL_CloseGamepad(in->gp); }
    free(in);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

static void open_gamepad(Ps2HostInput* in) {
    if (in->gp && !SDL_GamepadConnected(in->gp)) { SDL_CloseGamepad(in->gp); in->gp = NULL; in->low = in->high = 0; }
    if (in->gp || !SDL_HasGamepad()) return;
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n && !in->gp; ++i) in->gp = SDL_OpenGamepad(ids[i]);
    SDL_free(ids);
}

void ps2_host_input_sample(Ps2HostInput* in, Ps2HostState* out) {
    memset(out, 0, sizeof *out);
    SDL_PumpEvents();
    SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_FINGER_DOWN - 1); /* joystick and gamepad events */
    open_gamepad(in);
    int nkeys = 0;
    const bool* keys = SDL_GetKeyboardState(&nkeys);
    for (int i = 0; keys && i < nkeys && i < PS2_HOST_KEYS; ++i) out->key[i] = keys[i] ? 1 : 0;
    if (!in->gp) return;
    out->gamepad = 1;
    for (int b = 0; b < PS2_HOST_BUTTONS; ++b)
        if (SDL_GetGamepadButton(in->gp, (SDL_GamepadButton)b)) out->buttons |= 1u << b;
    for (int a = 0; a < PS2_HOST_AXES; ++a) out->axis[a] = SDL_GetGamepadAxis(in->gp, (SDL_GamepadAxis)a);
}

void ps2_host_input_rumble(Ps2HostInput* in, uint16_t low, uint16_t high) {
    if (!in->gp) return;
    uint64_t now = SDL_GetTicks();
    int changed = low != in->low || high != in->high;
    int renew = (low || high) && now - in->sent_at >= RUMBLE_RENEW;
    if (!changed && !renew) return;
    SDL_RumbleGamepad(in->gp, low, high, RUMBLE_MS); /* strengths 0: motors stopped */
    in->low = low; in->high = high; in->sent_at = now;
    ++in->rumbles;
}

const char* ps2_host_input_gamepad(const Ps2HostInput* in) { return in->gp ? SDL_GetGamepadName(in->gp) : NULL; }
uint64_t ps2_host_input_rumbles(const Ps2HostInput* in) { return in->rumbles; }
