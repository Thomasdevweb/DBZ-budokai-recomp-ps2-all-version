/* Tests of the host input to DualShock 2 mapping (engine/input/ps2_input.c,
 * DEC-027): default table, gamepad and keyboard sources, triggers and
 * pressures, sticks, custom tables, rumble. docs/technical/INPUT_PHASE5.md. */
#include "input/ps2_input.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llx, expected %llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static Ps2InputMap m;
static Ps2HostState h;
static Ps2Ds2Input o;

static void clear(void) { memset(&h, 0, sizeof h); }
static void apply(void) { ps2_input_apply(&m, &h, &o); }
/* nothing but `bits` pressed, pressure byte `pi` (or none) = `p`, sticks centred */
static void only(uint16_t bits, int pi, uint8_t p) {
    CHECK_EQ(o.buttons, bits);
    for (int i = 0; i < PS2_DS2_PRESSURES; ++i) CHECK_EQ(o.pressure[i], i == pi ? p : 0);
    CHECK_EQ(o.lx, 0x80); CHECK_EQ(o.ly, 0x80); CHECK_EQ(o.rx, 0x80); CHECK_EQ(o.ry, 0x80);
}

int main(void) {
    ps2_input_map_default(&m);

    /* nothing held */
    clear(); apply(); only(0, -1, 0);

    {   /* DEC-110: circle and cross exchanged, with their pressures; twice = unchanged */
        Ps2Ds2Input in;
        memset(&in, 0, sizeof in);
        in.buttons = PS2_DS2_CIRCLE | PS2_DS2_START;
        in.pressure[PS2_DS2_P_CIRCLE] = 0xff;
        in.pressure[PS2_DS2_P_SQUARE] = 0x40;
        ps2_input_swap_confirm(&in);
        CHECK_EQ(in.buttons, PS2_DS2_CROSS | PS2_DS2_START);
        CHECK_EQ(in.pressure[PS2_DS2_P_CROSS], 0xff);
        CHECK_EQ(in.pressure[PS2_DS2_P_CIRCLE], 0);
        CHECK_EQ(in.pressure[PS2_DS2_P_SQUARE], 0x40);
        in.buttons |= PS2_DS2_CIRCLE; /* both held */
        ps2_input_swap_confirm(&in);
        CHECK_EQ(in.buttons, PS2_DS2_CROSS | PS2_DS2_CIRCLE | PS2_DS2_START);
        in.buttons = PS2_DS2_CROSS;
        ps2_input_swap_confirm(&in);
        ps2_input_swap_confirm(&in);
        CHECK_EQ(in.buttons, PS2_DS2_CROSS);
    }
    clear(); h.gamepad = 1; apply(); only(0, -1, 0);

    /* default keyboard (USB HID usage IDs) and gamepad buttons, one at a time */
    static const struct { uint16_t bit; uint16_t key; int button; int pi; } t[] = {
        {PS2_DS2_SELECT, 42, PS2_HOST_BACK, -1},           /* Backspace */
        {PS2_DS2_L3, 9, PS2_HOST_LSTICK, -1},              /* F */
        {PS2_DS2_R3, 10, PS2_HOST_RSTICK, -1},             /* G */
        {PS2_DS2_START, 40, PS2_HOST_START, -1},           /* Return */
        {PS2_DS2_UP, 82, PS2_HOST_DPAD_UP, PS2_DS2_P_UP},
        {PS2_DS2_RIGHT, 79, PS2_HOST_DPAD_RIGHT, PS2_DS2_P_RIGHT},
        {PS2_DS2_DOWN, 81, PS2_HOST_DPAD_DOWN, PS2_DS2_P_DOWN},
        {PS2_DS2_LEFT, 80, PS2_HOST_DPAD_LEFT, PS2_DS2_P_LEFT},
        {PS2_DS2_L2, 30, -1, PS2_DS2_P_L2},                /* 1 */
        {PS2_DS2_R2, 32, -1, PS2_DS2_P_R2},                /* 3 */
        {PS2_DS2_L1, 20, PS2_HOST_LSHOULDER, PS2_DS2_P_L1},/* Q */
        {PS2_DS2_R1, 8, PS2_HOST_RSHOULDER, PS2_DS2_P_R1}, /* E */
        {PS2_DS2_TRIANGLE, 22, PS2_HOST_NORTH, PS2_DS2_P_TRIANGLE}, /* S */
        {PS2_DS2_CIRCLE, 6, PS2_HOST_EAST, PS2_DS2_P_CIRCLE},       /* C */
        {PS2_DS2_CROSS, 27, PS2_HOST_SOUTH, PS2_DS2_P_CROSS},       /* X */
        {PS2_DS2_SQUARE, 29, PS2_HOST_WEST, PS2_DS2_P_SQUARE},      /* Z */
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; ++i) {
        clear(); h.key[t[i].key] = 1; apply(); only(t[i].bit, t[i].pi, 0xff);
        if (t[i].button < 0) continue;
        clear(); h.gamepad = 1; h.buttons = 1u << t[i].button; apply(); only(t[i].bit, t[i].pi, 0xff);
        clear(); h.buttons = 1u << t[i].button; apply(); only(0, -1, 0); /* no gamepad open: ignored */
    }
    clear(); h.gamepad = 1; h.buttons = 1u << PS2_HOST_GUIDE; apply(); only(0, -1, 0); /* not mapped */

    /* triggers: L2 / R2 from the threshold (0x2000), pressure = value >> 7 */
    clear(); h.gamepad = 1; h.axis[PS2_HOST_LT] = 0x1fff; apply(); only(0, -1, 0);
    h.axis[PS2_HOST_LT] = 0x2000; apply(); only(PS2_DS2_L2, PS2_DS2_P_L2, 0x40);
    h.axis[PS2_HOST_LT] = 32767; apply(); only(PS2_DS2_L2, PS2_DS2_P_L2, 0xff);
    clear(); h.gamepad = 1; h.axis[PS2_HOST_RT] = 0x5000; apply(); only(PS2_DS2_R2, PS2_DS2_P_R2, 0xa0);
    h.key[32] = 1; apply(); only(PS2_DS2_R2, PS2_DS2_P_R2, 0xff); /* key and trigger: the largest */
    clear(); h.axis[PS2_HOST_RT] = 32767; apply(); only(0, -1, 0);    /* no gamepad */

    /* several sources at once */
    clear(); h.gamepad = 1; h.buttons = 1u << PS2_HOST_SOUTH | 1u << PS2_HOST_START; h.key[29] = 1; apply();
    CHECK_EQ(o.buttons, PS2_DS2_CROSS | PS2_DS2_START | PS2_DS2_SQUARE);
    CHECK_EQ(o.pressure[PS2_DS2_P_CROSS], 0xff); CHECK_EQ(o.pressure[PS2_DS2_P_SQUARE], 0xff);
    CHECK_EQ(o.pressure[PS2_DS2_P_CIRCLE], 0);

    /* axes */
    CHECK_EQ(ps2_input_axis(-32768), 0x00);
    CHECK_EQ(ps2_input_axis(-1), 0x7f);
    CHECK_EQ(ps2_input_axis(0), 0x80);
    CHECK_EQ(ps2_input_axis(255), 0x80);
    CHECK_EQ(ps2_input_axis(256), 0x81);
    CHECK_EQ(ps2_input_axis(32767), 0xff);
    clear(); h.gamepad = 1;
    h.axis[PS2_HOST_LX] = -32768; h.axis[PS2_HOST_LY] = 32767; h.axis[PS2_HOST_RX] = 0x4000; h.axis[PS2_HOST_RY] = -0x4000;
    apply();
    CHECK_EQ(o.lx, 0x00); CHECK_EQ(o.ly, 0xff); CHECK_EQ(o.rx, 0xc0); CHECK_EQ(o.ry, 0x40);
    CHECK_EQ(o.buttons, 0);
    h.gamepad = 0; apply();                        /* gamepad gone: centred */
    CHECK_EQ(o.lx, 0x80); CHECK_EQ(o.ly, 0x80); CHECK_EQ(o.rx, 0x80); CHECK_EQ(o.ry, 0x80);
    /* stick keys: I J K L (left), keypad 8 4 2 6 (right); they win over the axes */
    clear(); h.gamepad = 1; h.axis[PS2_HOST_LX] = 0x4000; h.axis[PS2_HOST_LY] = 0x4000;
    h.key[13] = 1; apply();                        /* J: left */
    CHECK_EQ(o.lx, 0x00); CHECK_EQ(o.ly, 0xc0);
    h.key[15] = 1; apply();                        /* J + L: centre */
    CHECK_EQ(o.lx, 0x80);
    h.key[13] = h.key[15] = 0; h.key[12] = 1; apply(); /* I: up */
    CHECK_EQ(o.lx, 0xc0); CHECK_EQ(o.ly, 0x00);
    h.key[12] = 0; h.key[14] = 1; apply();         /* K: down */
    CHECK_EQ(o.ly, 0xff);
    clear(); h.key[96] = 1; h.key[94] = 1; apply(); /* keypad 8, 6 */
    CHECK_EQ(o.ry, 0x00); CHECK_EQ(o.rx, 0xff);
    clear(); h.key[90] = 1; h.key[92] = 1; apply(); /* keypad 2, 4 */
    CHECK_EQ(o.ry, 0xff); CHECK_EQ(o.rx, 0x00);
    CHECK_EQ(o.lx, 0x80); CHECK_EQ(o.buttons, 0);

    /* custom table: Cross on A (4) and on the east button; out-of-range entries ignored */
    m.key[14] = 4; m.button[14] = PS2_HOST_EAST; m.button[13] = -1;
    m.key[0] = PS2_HOST_KEYS + 1; m.button[3] = PS2_HOST_BUTTONS; /* key 513: not read as 513 & 511 */
    clear(); h.key[27] = 1; apply(); only(0, -1, 0);   /* X: nothing any more */
    clear(); h.key[4] = 1; apply(); only(PS2_DS2_CROSS, PS2_DS2_P_CROSS, 0xff);
    clear(); h.gamepad = 1; h.buttons = 1u << PS2_HOST_EAST; apply(); only(PS2_DS2_CROSS, PS2_DS2_P_CROSS, 0xff);
    clear(); h.gamepad = 1; h.buttons = 0xffffffffu; h.key[1] = 1; h.key[PS2_HOST_KEYS - 1] = 1; apply();
    CHECK_EQ(o.buttons & (PS2_DS2_SELECT | PS2_DS2_START | PS2_DS2_CIRCLE), PS2_DS2_SELECT); /* SELECT from BACK only */
    clear(); h.key[1] = 1; apply(); only(0, -1, 0);
    m.trigger[8] = PS2_HOST_LX;                         /* not a trigger: ignored */
    clear(); h.gamepad = 1; h.axis[PS2_HOST_LX] = 32767; apply();
    CHECK_EQ(o.buttons, 0);

    /* rumble */
    Ps2Ds2 d;
    ps2_ds2_reset(&d, 1);
    uint16_t lo, hi;
    ps2_input_rumble(&d, &lo, &hi); CHECK_EQ(lo, 0); CHECK_EQ(hi, 0);
    d.large_motor = 0x40; d.small_motor = 1;
    ps2_input_rumble(&d, &lo, &hi); CHECK_EQ(lo, 0x4040); CHECK_EQ(hi, 0xffff);
    d.large_motor = 0xff; d.small_motor = 0;
    ps2_input_rumble(&d, &lo, &hi); CHECK_EQ(lo, 0xffff); CHECK_EQ(hi, 0);

    /* mapping guessed for an unknown controller (DEC-069) */
    {
        char mt[512];
        const char* g = "03000000100800000100000000000000";
        size_t n = ps2_input_guess_mapping(g, "Twin USB, Joystick", 12, 4, 1, mt, sizeof mt);
        CHECK_EQ(n, strlen(mt));
        CHECK_EQ(strcmp(mt, "03000000100800000100000000000000,Twin USB  Joystick,y:b0,b:b1,a:b2,x:b3,lefttrigger:b4,"
                           "righttrigger:b5,leftshoulder:b6,rightshoulder:b7,back:b8,start:b9,leftstick:b10,rightstick:b11,"
                           "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,leftx:a0,lefty:a1,rightx:a2,righty:a3,"), 0);
        /* fewer controls: only what exists; an odd axis left out */
        n = ps2_input_guess_mapping(g, "", 6, 3, 0, mt, sizeof mt);
        CHECK_EQ(strcmp(mt, "03000000100800000100000000000000,Unknown controller,y:b0,b:b1,a:b2,x:b3,lefttrigger:b4,"
                           "righttrigger:b5,leftx:a0,lefty:a1,"), 0);
        n = ps2_input_guess_mapping(g, "X", 16, 0, 1, mt, sizeof mt);    /* hat only, buttons past 11 ignored */
        CHECK_EQ(strstr(mt, "b12") == NULL, 1);
        CHECK_EQ(strstr(mt, "dpup:h0.1") != NULL, 1);
        CHECK_EQ(strstr(mt, ":a") == NULL, 1);
        CHECK_EQ(ps2_input_guess_mapping(g, "X", 3, 4, 1, mt, sizeof mt), 0);   /* too few buttons */
        CHECK_EQ(ps2_input_guess_mapping(g, "X", 8, 1, 0, mt, sizeof mt), 0);   /* no direction */
        CHECK_EQ(ps2_input_guess_mapping(g, "X", 12, 4, 1, mt, 60), 0);        /* does not fit */
        CHECK_EQ(ps2_input_guess_mapping(NULL, "X", 12, 4, 1, mt, sizeof mt), 0);
    }
    printf("input: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
