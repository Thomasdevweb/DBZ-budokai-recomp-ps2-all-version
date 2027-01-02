/* Tests of the SDL3 host input backend (engine/platform/ps2_host_input.c,
 * DEC-027, DEC-069) with SDL virtual gamepads: opening, buttons, axes,
 * triggers, rumble requests, unplug and plug again, the whole chain to the
 * DualShock 2 input, several gamepads (the last one used drives the game)
 * and an unknown joystick given the guessed layout. The keyboard needs a focused window: not covered here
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
    desc.vendor_id = 0x1209;
    desc.product_id = 0x0001;
    desc.Rumble = on_rumble;
    return SDL_AttachVirtualJoystick(&desc);
}

static int rumbles2;
static bool SDLCALL on_rumble2(void* u, Uint16 low, Uint16 high) { (void)u; (void)low; (void)high; ++rumbles2; return true; }

/* a second gamepad, and a joystick no mapping knows (12 buttons, 4 axes, a hat:
 * the layout of PlayStation-style USB adapters) */
static SDL_JoystickID attach2(void) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = PS2_HOST_BUTTONS;
    desc.button_mask = (1u << PS2_HOST_BUTTONS) - 1u;
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1u;
    desc.name = "second pad";
    desc.vendor_id = 0x1209;
    desc.product_id = 0x0002;
    desc.Rumble = on_rumble2;
    return SDL_AttachVirtualJoystick(&desc);
}
static SDL_JoystickID attach_touchpad(void) { /* DEC-222 */
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = PS2_HOST_BUTTONS + 1;
    desc.button_mask = ((1u << PS2_HOST_BUTTONS) - 1u) | 1u << SDL_GAMEPAD_BUTTON_TOUCHPAD;
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1u;
    desc.name = "pad with a touchpad";
    desc.vendor_id = 0x1209;
    desc.product_id = 0x0003;
    return SDL_AttachVirtualJoystick(&desc);
}
static SDL_JoystickID attach_unknown(void) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_UNKNOWN;
    desc.naxes = 4;
    desc.nbuttons = 12;
    desc.nhats = 1;
    desc.name = "USB adapter, unknown";
    desc.vendor_id = 0x1209;
    desc.product_id = 0x0003;
    return SDL_AttachVirtualJoystick(&desc);
}

int main(void) {
    char err[256];
    /* only the virtual devices of this test (a real gamepad plugged in would
     * otherwise be opened too) */
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1209/0x0001,0x1209/0x0002,0x1209/0x0003");
    /* DEC-069: a mapping file named by PS2_RUNNER_PAD_DB is loaded (one line
     * for this platform, one for another: SDL keeps only the first) */
    static const char db_name[] = "ps2_host_input_test_db.txt";
    SDL_IOStream* dbf = SDL_IOFromFile(db_name, "w");
    CHECK(dbf != NULL);
    if (dbf) {
        SDL_IOprintf(dbf, "# test\n"
                          "03000000fe0f00000100000000000000,Test Adapter,a:b2,b:b1,x:b3,y:b0,platform:%s,\n"
                          "03000000fe0f00000200000000000000,Other Platform,a:b0,platform:NoSuchOS,\n",
                     SDL_GetPlatform());
        SDL_CloseIO(dbf);
    }
    SDL_setenv_unsafe("PS2_RUNNER_PAD_DB", db_name, 1);
    Ps2HostInput* in = ps2_host_input_create(err, sizeof err);
    SDL_unsetenv_unsafe("PS2_RUNNER_PAD_DB");
    SDL_RemovePath(db_name);
    CHECK_EQ(in ? ps2_host_input_db_mappings(in) : -1, 1);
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
    CHECK_EQ(h.touchpad, 0);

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

    /* DEC-069: a second gamepad; the game follows the last one used */
    SDL_JoystickID id2 = attach2();
    SDL_Joystick* vj2 = SDL_OpenJoystick(id2);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_START, false);
    ps2_host_input_sample(in, &h);
    CHECK_EQ(ps2_host_input_count(in), 2);
    CHECK(ps2_host_input_gamepad(in) && strcmp(ps2_host_input_gamepad(in), "virtual test pad") == 0); /* nothing pressed yet */
    SDL_SetJoystickVirtualButton(vj2, SDL_GAMEPAD_BUTTON_EAST, true);
    ps2_host_input_sample(in, &h);
    CHECK(ps2_host_input_gamepad(in) && strcmp(ps2_host_input_gamepad(in), "second pad") == 0);
    CHECK_EQ(h.buttons, 1u << PS2_HOST_EAST);
    ps2_host_input_rumble(in, 0x1000, 0);
    CHECK_EQ(rumbles2, 1);                 /* the rumble goes to the active one */
    SDL_SetJoystickVirtualButton(vj2, SDL_GAMEPAD_BUTTON_EAST, false);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, 30000); /* first pad: a stick moved */
    ps2_host_input_sample(in, &h);
    CHECK(ps2_host_input_gamepad(in) && strcmp(ps2_host_input_gamepad(in), "virtual test pad") == 0);
    CHECK_EQ(h.axis[PS2_HOST_LY], 30000);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, 0);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, 3000); /* a small move does not switch */
    SDL_SetJoystickVirtualAxis(vj2, SDL_GAMEPAD_AXIS_LEFTX, 2000);
    ps2_host_input_sample(in, &h);
    CHECK(ps2_host_input_gamepad(in) && strcmp(ps2_host_input_gamepad(in), "virtual test pad") == 0);

    /* an unknown joystick gets the guessed layout and becomes a gamepad */
    SDL_JoystickID id3 = attach_unknown();
    SDL_Joystick* vj3 = SDL_OpenJoystick(id3);
    ps2_host_input_sample(in, &h);
    CHECK_EQ(ps2_host_input_count(in), 3);
    SDL_SetJoystickVirtualButton(vj3, 2, true);   /* cross on these adapters */
    SDL_SetJoystickVirtualButton(vj3, 7, true);   /* R1 */
    SDL_SetJoystickVirtualHat(vj3, 0, SDL_HAT_LEFT);
    ps2_host_input_sample(in, &h);
    CHECK(ps2_host_input_gamepad(in) && strstr(ps2_host_input_gamepad(in), "USB adapter") != NULL);
    CHECK_EQ(h.buttons, 1u << PS2_HOST_SOUTH | 1u << PS2_HOST_RSHOULDER | 1u << PS2_HOST_DPAD_LEFT);
    SDL_SetJoystickVirtualButton(vj3, 2, false);
    SDL_SetJoystickVirtualButton(vj3, 7, false);
    SDL_SetJoystickVirtualHat(vj3, 0, SDL_HAT_CENTERED);

    /* DEC-072: the gamepad chosen in the launcher (PS2_RUNNER_PAD = its GUID)
     * drives the game from the start, and only it while connected */
    {
        char guid[64];
        SDL_GUIDToString(SDL_GetJoystickGUIDForID(id2), guid, (int)sizeof guid);
        SDL_setenv_unsafe("PS2_RUNNER_PAD", guid, 1);
        Ps2HostInput* in2 = ps2_host_input_create(err, sizeof err);
        SDL_unsetenv_unsafe("PS2_RUNNER_PAD");
        CHECK(in2 != NULL);
        if (in2) {
            ps2_host_input_sample(in2, &h);
            CHECK(ps2_host_input_gamepad(in2) && strcmp(ps2_host_input_gamepad(in2), "second pad") == 0); /* nothing pressed */
            SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, true); /* another pad used: ignored */
            ps2_host_input_sample(in2, &h);
            CHECK(ps2_host_input_gamepad(in2) && strcmp(ps2_host_input_gamepad(in2), "second pad") == 0);
            CHECK_EQ(h.buttons, 0u);
            SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, false);
            SDL_SetJoystickVirtualButton(vj2, SDL_GAMEPAD_BUTTON_NORTH, true);
            ps2_host_input_sample(in2, &h);
            CHECK_EQ(h.buttons, 1u << PS2_HOST_NORTH);
            SDL_SetJoystickVirtualButton(vj2, SDL_GAMEPAD_BUTTON_NORTH, false);
            ps2_host_input_destroy(in2);
        }
        /* the chosen gamepad absent: the last one used, as before */
        SDL_setenv_unsafe("PS2_RUNNER_PAD", "03000000000000000000000000000000", 1);
        in2 = ps2_host_input_create(err, sizeof err);
        SDL_unsetenv_unsafe("PS2_RUNNER_PAD");
        CHECK(in2 != NULL);
        if (in2) {
            ps2_host_input_sample(in2, &h);
            SDL_SetJoystickVirtualButton(vj2, SDL_GAMEPAD_BUTTON_WEST, true);
            ps2_host_input_sample(in2, &h);
            CHECK(ps2_host_input_gamepad(in2) && strcmp(ps2_host_input_gamepad(in2), "second pad") == 0);
            SDL_SetJoystickVirtualButton(vj2, SDL_GAMEPAD_BUTTON_WEST, false);
            SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_WEST, true);
            ps2_host_input_sample(in2, &h);
            CHECK(ps2_host_input_gamepad(in2) && strcmp(ps2_host_input_gamepad(in2), "virtual test pad") == 0);
            SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_WEST, false);
            ps2_host_input_destroy(in2);
        }
    }

    SDL_CloseJoystick(vj3);
    SDL_DetachVirtualJoystick(id3);
    /* DEC-222: a pad with a touchpad says so, and its press is seen, never
     * as a button of the DualShock 2 */
    {
        ps2_host_input_sample(in, &h);
        SDL_JoystickID id4 = attach_touchpad();
        SDL_Joystick* vj4 = SDL_OpenJoystick(id4);
        CHECK(vj4 != NULL);
        ps2_host_input_sample(in, &h);
        SDL_SetJoystickVirtualButton(vj4, PS2_HOST_BUTTONS, true);
        ps2_host_input_sample(in, &h);
        CHECK_EQ(h.touchpad, 1);
        CHECK_EQ(h.buttons, 1u << PS2_HOST_TOUCHPAD);
        ps2_input_apply(&m, &h, &o);
        CHECK_EQ(o.buttons, 0);
        SDL_SetJoystickVirtualButton(vj4, PS2_HOST_BUTTONS, false);
        ps2_host_input_sample(in, &h);
        CHECK_EQ(h.buttons, 0);
        SDL_CloseJoystick(vj4);
        SDL_DetachVirtualJoystick(id4);
    }
    SDL_CloseJoystick(vj2);
    SDL_DetachVirtualJoystick(id2);
    SDL_CloseJoystick(vj);
    SDL_DetachVirtualJoystick(id);
    ps2_host_input_destroy(in);
    printf("host-input: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
