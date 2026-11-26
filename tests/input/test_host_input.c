/* Tests of the SDL3 host input backend (engine/platform/ps2_host_input.c,
 * DEC-027) with an SDL virtual gamepad: opening, buttons, axes, triggers,
 * rumble requests, unplug and plug again, and the whole chain to the
 * DualShock 2 input. The keyboard needs a focused window: not covered here
 * (the mapping of keys is tested by tests/input/test_input.c). Exit 77 if
 * SDL's gamepad subsystem is not available. */
#include "platform/ps2_host_input.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llx, expected %llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static int rumbles;
static Uint16 last_low, last_high;
static bool SDLCALL on_rumble(void* u, Uint16 low, Uint16 high) { (void)u; ++rumbles; last_low = low; last_high = high; return true; }

static SDL_JoystickID attach(void) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = PS2_HOST_BUTTONS;
    desc.button_mask = (1u << PS2_HOST_BUTTONS) - 1u; /* buttons 0..14: virtual index = SDL button */
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1u;
    desc.name = "virtual test pad";
    desc.Rumble = on_rumble;
    return SDL_AttachVirtualJoystick(&desc);
}

int main(void) {
    char err[256];
    Ps2HostInput* in = ps2_host_input_create(err, sizeof err);
    if (!in) { printf("host-input: skipped (%s)\n", err); return 77; }
    Ps2HostState h;

    /* no gamepad */
    ps2_host_input_sample(in, &h);
    CHECK_EQ(h.gamepad, 0);
    CHECK(ps2_host_input_gamepad(in) == NULL);
    ps2_host_input_rumble(in, 0x1234, 0); /* nothing to send to */
    CHECK_EQ(ps2_host_input_rumbles(in), 0);

    /* plugged in: opened at the next sample */
    SDL_JoystickID id = attach();
    CHECK(id != 0);
    SDL_Joystick* vj = SDL_OpenJoystick(id); /* to drive the virtual device */
    CHECK(vj != NULL);
    ps2_host_input_sample(in, &h);
    CHECK_EQ(h.gamepad, 1);
    CHECK(ps2_host_input_gamepad(in) && strcmp(ps2_host_input_gamepad(in), "virtual test pad") == 0);
    CHECK_EQ(h.buttons, 0);

    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, true);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, -32768);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, 0x4000);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    ps2_host_input_sample(in, &h);
    CHECK_EQ(h.buttons, 1u << PS2_HOST_SOUTH | 1u << PS2_HOST_DPAD_LEFT);
    CHECK_EQ(h.axis[PS2_HOST_LX], -32768);
    CHECK_EQ(h.axis[PS2_HOST_RY], 0x4000);
    CHECK_EQ(h.axis[PS2_HOST_RT], 32767);
    CHECK_EQ(h.axis[PS2_HOST_LT], 0);

    /* the whole chain: host -> DualShock 2 input */
    Ps2InputMap m;
    ps2_input_map_default(&m);
    Ps2Ds2Input o;
    ps2_input_apply(&m, &h, &o);
    CHECK_EQ(o.buttons, PS2_DS2_CROSS | PS2_DS2_LEFT | PS2_DS2_R2);
    CHECK_EQ(o.lx, 0x00); CHECK_EQ(o.ry, 0xc0);
    CHECK_EQ(o.pressure[PS2_DS2_P_R2], 0xff);

    /* rumble: sent on change only, then stopped */
    Ps2Ds2 d;
    ps2_ds2_reset(&d, 1);
    d.large_motor = 0x80; d.small_motor = 1;
    uint16_t lo, hi;
    ps2_input_rumble(&d, &lo, &hi);
    ps2_host_input_rumble(in, lo, hi);
    CHECK_EQ(rumbles, 1);
    CHECK_EQ(last_low, 0x8080); CHECK_EQ(last_high, 0xffff);
    ps2_host_input_rumble(in, lo, hi); /* unchanged, not yet due for renewal */
    CHECK_EQ(ps2_host_input_rumbles(in), 1);
    ps2_host_input_rumble(in, 0, 0);
    CHECK_EQ(ps2_host_input_rumbles(in), 2);
    CHECK_EQ(last_low, 0); CHECK_EQ(last_high, 0);
    ps2_host_input_rumble(in, 0, 0);   /* still off: nothing sent */
    CHECK_EQ(ps2_host_input_rumbles(in), 2);

    /* unplugged, then plugged in again */
    SDL_CloseJoystick(vj);
    SDL_DetachVirtualJoystick(id);
    ps2_host_input_sample(in, &h);
    CHECK_EQ(h.gamepad, 0);
    CHECK_EQ(h.buttons, 0);
    CHECK(ps2_host_input_gamepad(in) == NULL);
    id = attach();
    vj = SDL_OpenJoystick(id);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_START, true);
    ps2_host_input_sample(in, &h);
    CHECK_EQ(h.gamepad, 1);
    CHECK_EQ(h.buttons, 1u << PS2_HOST_START);

    /* no window: the keyboard state stays empty */
    int any = 0;
    for (int i = 0; i < PS2_HOST_KEYS; ++i) any |= h.key[i];
    CHECK_EQ(any, 0);

    SDL_CloseJoystick(vj);
    SDL_DetachVirtualJoystick(id);
    ps2_host_input_destroy(in);
    printf("host-input: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
