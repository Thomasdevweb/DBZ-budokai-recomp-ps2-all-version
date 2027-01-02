/* FR : Lecture des manettes et du clavier de l'hôte (SDL3). */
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
               S(PS2_HOST_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) && S(PS2_HOST_TOUCHPAD, SDL_GAMEPAD_BUTTON_TOUCHPAD),
               "gamepad button numbering");
_Static_assert(S(PS2_HOST_LX, SDL_GAMEPAD_AXIS_LEFTX) && S(PS2_HOST_LY, SDL_GAMEPAD_AXIS_LEFTY) &&
               S(PS2_HOST_RX, SDL_GAMEPAD_AXIS_RIGHTX) && S(PS2_HOST_RY, SDL_GAMEPAD_AXIS_RIGHTY) &&
               S(PS2_HOST_LT, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) && S(PS2_HOST_RT, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER),
               "gamepad axis numbering");
_Static_assert((int)SDL_SCANCODE_COUNT <= PS2_HOST_KEYS, "key array size");
#undef S

#define RUMBLE_MS 1000u    /* length of one rumble request */
#define RUMBLE_RENEW 500u  /* renewed this often while the motors run */
#define PADS 8             /* gamepads held open at once */
#define GUESSED 32         /* joysticks given a guessed mapping */
#define MOVED 12000        /* stick or trigger change that makes a gamepad the active one */

struct Ps2HostInput {
    SDL_Gamepad* pad[PADS];
    uint32_t prev_buttons[PADS];
    int16_t prev_axis[PADS][PS2_HOST_AXES];
    int active;              /* index in pad[], -1: none */
    uint16_t low, high;      /* last rumble sent (to the active gamepad) */
    uint64_t sent_at, rumbles;
    SDL_JoystickID guessed[GUESSED];
    int nguessed;
    int db_mappings;
    char want[64];           /* PS2_RUNNER_PAD: GUID of the player's gamepad (launcher), "" = last used */
};

/* 1 if pad i is the gamepad the player chose in the launcher */
static int chosen(const Ps2HostInput* in, int i) {
    if (!in->want[0] || !in->pad[i]) return 0;
    char g[64];
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(SDL_GetGamepadID(in->pad[i])), g, (int)sizeof g);
    return strcmp(g, in->want) == 0;
}
static int chosen_slot(const Ps2HostInput* in) {
    for (int i = 0; i < PADS; ++i)
        if (chosen(in, i)) return i;
    return -1;
}

/* SDL_GameControllerDB files (DEC-069): PS2_RUNNER_PAD_DB (the package's
 * copy) then PS2_RUNNER_PAD_DB_USER (the player's own, later lines win) */
static int load_db(const char* var) {
    const char* p = getenv(var);
    if (!p || !*p) return 0;
    int n = SDL_AddGamepadMappingsFromFile(p);
    if (n < 0) { fprintf(stderr, "host input: %s: %s\n", p, SDL_GetError()); return 0; }
    return n;
}

Ps2HostInput* ps2_host_input_create(char* err, size_t err_size) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        if (err && err_size) snprintf(err, err_size, "SDL_InitSubSystem(GAMEPAD): %s", SDL_GetError());
        return NULL;
    }
    Ps2HostInput* in = calloc(1, sizeof *in);
    if (!in) { SDL_QuitSubSystem(SDL_INIT_GAMEPAD); return NULL; }
    in->active = -1;
    in->db_mappings = load_db("PS2_RUNNER_PAD_DB") + load_db("PS2_RUNNER_PAD_DB_USER");
    const char* w = getenv("PS2_RUNNER_PAD");
    if (w && *w) snprintf(in->want, sizeof in->want, "%s", w);
    return in;
}

void ps2_host_input_destroy(Ps2HostInput* in) {
    if (!in) return;
    for (int i = 0; i < PADS; ++i)
        if (in->pad[i]) {
            if (i == in->active) SDL_RumbleGamepad(in->pad[i], 0, 0, 0);
            SDL_CloseGamepad(in->pad[i]);
        }
    free(in);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

/* joysticks no mapping knows: given the guessed PlayStation-style layout */
static void guess_unknown(Ps2HostInput* in) {
    int n = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&n);
    for (int i = 0; ids && i < n; ++i) {
        if (SDL_IsGamepad(ids[i])) continue;
        SDL_JoystickType ty = SDL_GetJoystickTypeForID(ids[i]); /* wheels, flight sticks... keep their own use */
        if (ty != SDL_JOYSTICK_TYPE_UNKNOWN && ty != SDL_JOYSTICK_TYPE_GAMEPAD) continue;
        int seen = 0;
        for (int k = 0; k < in->nguessed; ++k) seen |= in->guessed[k] == ids[i];
        if (seen || in->nguessed >= GUESSED) continue;
        in->guessed[in->nguessed++] = ids[i];
        SDL_Joystick* j = SDL_OpenJoystick(ids[i]);
        if (!j) continue;
        char guid[64], map[1024];
        SDL_GUIDToString(SDL_GetJoystickGUID(j), guid, (int)sizeof guid);
        if (ps2_input_guess_mapping(guid, SDL_GetJoystickName(j), SDL_GetNumJoystickButtons(j), SDL_GetNumJoystickAxes(j),
                                    SDL_GetNumJoystickHats(j), map, sizeof map) &&
            SDL_AddGamepadMapping(map) >= 0)
            fprintf(stderr, "host input: unknown controller \"%s\": guessed PlayStation-style layout\n", SDL_GetJoystickName(j));
        SDL_CloseJoystick(j);
    }
    SDL_free(ids);
}

/* every gamepad open (hot-plug, checked at each sample) */
static void open_gamepads(Ps2HostInput* in) {
    for (int i = 0; i < PADS; ++i)
        if (in->pad[i] && !SDL_GamepadConnected(in->pad[i])) {
            SDL_CloseGamepad(in->pad[i]);
            in->pad[i] = NULL;
            if (i == in->active) { in->active = -1; in->low = in->high = 0; }
        }
    guess_unknown(in);
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int k = 0; ids && k < n; ++k) {
        int open = 0, slot = -1;
        for (int i = 0; i < PADS; ++i) {
            if (in->pad[i] && SDL_GetGamepadID(in->pad[i]) == ids[k]) open = 1;
            if (!in->pad[i] && slot < 0) slot = i;
        }
        if (open || slot < 0) continue;
        in->pad[slot] = SDL_OpenGamepad(ids[k]);
        if (!in->pad[slot]) continue;
        in->prev_buttons[slot] = 0;
        for (int a = 0; a < PS2_HOST_AXES; ++a) in->prev_axis[slot][a] = SDL_GetGamepadAxis(in->pad[slot], (SDL_GamepadAxis)a);
        if (in->active < 0) in->active = slot;
    }
    SDL_free(ids);
    int c = chosen_slot(in); /* the chosen gamepad drives the game as soon as it is there */
    if (c >= 0 && c != in->active) {
        if (in->active >= 0 && (in->low || in->high)) SDL_RumbleGamepad(in->pad[in->active], 0, 0, 0);
        in->active = c;
        in->low = in->high = 0;
        in->sent_at = 0;
    }
    if (in->active < 0)
        for (int i = 0; i < PADS && in->active < 0; ++i)
            if (in->pad[i]) in->active = i;
}

void ps2_host_input_sample(Ps2HostInput* in, Ps2HostState* out) {
    memset(out, 0, sizeof *out);
    SDL_PumpEvents();
    SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_FINGER_DOWN - 1); /* joystick and gamepad events */
    open_gamepads(in);
    int nkeys = 0;
    const bool* keys = SDL_GetKeyboardState(&nkeys);
    for (int i = 0; keys && i < nkeys && i < PS2_HOST_KEYS; ++i) out->key[i] = keys[i] ? 1 : 0;
    /* the active gamepad is the last one used: a button newly pressed or a
     * stick / trigger moved far enough; while the gamepad chosen in the
     * launcher is connected, only that one */
    const int locked = chosen_slot(in) >= 0;
    for (int i = 0; i < PADS; ++i) {
        if (!in->pad[i]) continue;
        uint32_t b = 0;
        for (int k = 0; k < PS2_HOST_BUTTONS; ++k)
            if (SDL_GetGamepadButton(in->pad[i], (SDL_GamepadButton)k)) b |= 1u << k;
        if (SDL_GetGamepadButton(in->pad[i], SDL_GAMEPAD_BUTTON_TOUCHPAD)) b |= 1u << PS2_HOST_TOUCHPAD;
        int used = (b & ~in->prev_buttons[i]) != 0;
        for (int a = 0; a < PS2_HOST_AXES; ++a) {
            int16_t v = SDL_GetGamepadAxis(in->pad[i], (SDL_GamepadAxis)a);
            if (abs((int)v - (int)in->prev_axis[i][a]) >= MOVED) { used = 1; in->prev_axis[i][a] = v; }
        }
        in->prev_buttons[i] = b;
        if (used && i != in->active && !locked) {
            if (in->active >= 0 && (in->low || in->high)) SDL_RumbleGamepad(in->pad[in->active], 0, 0, 0);
            in->active = i;
            in->low = in->high = 0;
            in->sent_at = 0;
        }
    }
    if (in->active < 0) return;
    SDL_Gamepad* gp = in->pad[in->active];
    out->gamepad = 1;
    out->touchpad = SDL_GamepadHasButton(gp, SDL_GAMEPAD_BUTTON_TOUCHPAD);
    out->buttons = in->prev_buttons[in->active];
    for (int a = 0; a < PS2_HOST_AXES; ++a) out->axis[a] = SDL_GetGamepadAxis(gp, (SDL_GamepadAxis)a);
}

void ps2_host_input_rumble(Ps2HostInput* in, uint16_t low, uint16_t high) {
    if (in->active < 0) return;
    SDL_Gamepad* gp = in->pad[in->active];
    uint64_t now = SDL_GetTicks();
    int changed = low != in->low || high != in->high;
    int renew = (low || high) && now - in->sent_at >= RUMBLE_RENEW;
    if (!changed && !renew) return;
    SDL_RumbleGamepad(gp, low, high, RUMBLE_MS); /* strengths 0: motors stopped */
    in->low = low; in->high = high; in->sent_at = now;
    ++in->rumbles;
}

const char* ps2_host_input_gamepad(const Ps2HostInput* in) { return in->active >= 0 ? SDL_GetGamepadName(in->pad[in->active]) : NULL; }
int ps2_host_input_family(const Ps2HostInput* in) {
    if (in->active < 0) return PS2_PAD_NONE;
    SDL_Gamepad* g = in->pad[in->active];
    for (int k = 0; k < in->nguessed; ++k) if (in->guessed[k] == SDL_GetGamepadID(g)) return PS2_PAD_GENERIC;
    switch (SDL_GetGamepadType(g)) {
        case SDL_GAMEPAD_TYPE_XBOX360: return PS2_PAD_XBOX360;
        case SDL_GAMEPAD_TYPE_XBOXONE: return PS2_PAD_XBOX;
        case SDL_GAMEPAD_TYPE_PS3: return PS2_PAD_CROSSES;
        case SDL_GAMEPAD_TYPE_PS4: return PS2_PAD_PS4;
        case SDL_GAMEPAD_TYPE_PS5: return PS2_PAD_PS5;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return PS2_PAD_SWITCH;
        default: break;
    }
    if (SDL_GetGamepadVendor(g) == 0x057e) return PS2_PAD_SWITCH; /* Nintendo: Switch 2 pads SDL has no type for */
    switch (SDL_GetGamepadButtonLabel(g, SDL_GAMEPAD_BUTTON_SOUTH)) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return PS2_PAD_ABXY;
        case SDL_GAMEPAD_BUTTON_LABEL_B: return PS2_PAD_SWITCH;
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return PS2_PAD_CROSSES;
        default: return PS2_PAD_GENERIC;
    }
}
char ps2_host_input_key_letter(int key) {
    if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_0) return (char)(key == SDL_SCANCODE_0 ? '0' : '1' + key - SDL_SCANCODE_1);
    const SDL_Keycode k = SDL_GetKeyFromScancode((SDL_Scancode)key, SDL_KMOD_NONE, false);
    if (k >= 'a' && k <= 'z') return (char)(k - 'a' + 'A');
    return key >= SDL_SCANCODE_A && key <= SDL_SCANCODE_Z ? (char)('A' + key - SDL_SCANCODE_A) : 0;
}
int ps2_host_input_count(const Ps2HostInput* in) {
    int n = 0;
    for (int i = 0; i < PADS; ++i) n += in->pad[i] != NULL;
    return n;
}
int ps2_host_input_db_mappings(const Ps2HostInput* in) { return in->db_mappings; }
uint64_t ps2_host_input_rumbles(const Ps2HostInput* in) { return in->rumbles; }
