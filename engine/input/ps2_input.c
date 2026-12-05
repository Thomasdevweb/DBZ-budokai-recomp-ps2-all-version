/* FR : Correspondance touches clavier / boutons manette -> DualShock 2 (table par défaut). */
/* See ps2_input.h. */
#include "input/ps2_input.h"

#include <stdio.h>
#include <string.h>

/* USB HID usage IDs (keyboard page) used by the default mapping */
enum {
    K_C = 6, K_E = 8, K_F = 9, K_G = 10, K_I = 12, K_J = 13, K_K = 14, K_L = 15, K_Q = 20, K_S = 22, K_X = 27, K_Z = 29,
    K_1 = 30, K_3 = 32, K_RETURN = 40, K_BACKSPACE = 42,
    K_RIGHT = 79, K_LEFT = 80, K_DOWN = 81, K_UP = 82, K_KP_2 = 90, K_KP_4 = 92, K_KP_6 = 94, K_KP_8 = 96,
};

/* pressure byte of each button bit (-1: no pressure) */
static const int8_t pressure_of[16] = {
    -1, -1, -1, -1,                                          /* SELECT L3 R3 START */
    PS2_DS2_P_UP, PS2_DS2_P_RIGHT, PS2_DS2_P_DOWN, PS2_DS2_P_LEFT,
    PS2_DS2_P_L2, PS2_DS2_P_R2, PS2_DS2_P_L1, PS2_DS2_P_R1,
    PS2_DS2_P_TRIANGLE, PS2_DS2_P_CIRCLE, PS2_DS2_P_CROSS, PS2_DS2_P_SQUARE,
};

static int bit(uint16_t b) { int i = 0; while (!(b & 1u)) { b >>= 1; ++i; } return i; }

void ps2_input_map_default(Ps2InputMap* m) {
    memset(m, 0, sizeof *m);
    memset(m->button, -1, sizeof m->button);
    memset(m->trigger, -1, sizeof m->trigger);
    static const struct { uint16_t ds2, key; int8_t button, trigger; } def[] = {
        {PS2_DS2_SELECT, K_BACKSPACE, PS2_HOST_BACK, -1},
        {PS2_DS2_L3, K_F, PS2_HOST_LSTICK, -1},
        {PS2_DS2_R3, K_G, PS2_HOST_RSTICK, -1},
        {PS2_DS2_START, K_RETURN, PS2_HOST_START, -1},
        {PS2_DS2_UP, K_UP, PS2_HOST_DPAD_UP, -1},
        {PS2_DS2_RIGHT, K_RIGHT, PS2_HOST_DPAD_RIGHT, -1},
        {PS2_DS2_DOWN, K_DOWN, PS2_HOST_DPAD_DOWN, -1},
        {PS2_DS2_LEFT, K_LEFT, PS2_HOST_DPAD_LEFT, -1},
        {PS2_DS2_L2, K_1, -1, PS2_HOST_LT},
        {PS2_DS2_R2, K_3, -1, PS2_HOST_RT},
        {PS2_DS2_L1, K_Q, PS2_HOST_LSHOULDER, -1},
        {PS2_DS2_R1, K_E, PS2_HOST_RSHOULDER, -1},
        {PS2_DS2_TRIANGLE, K_S, PS2_HOST_NORTH, -1},
        {PS2_DS2_CIRCLE, K_C, PS2_HOST_EAST, -1},
        {PS2_DS2_CROSS, K_X, PS2_HOST_SOUTH, -1},
        {PS2_DS2_SQUARE, K_Z, PS2_HOST_WEST, -1},
    };
    for (size_t i = 0; i < sizeof def / sizeof def[0]; ++i) {
        int b = bit(def[i].ds2);
        m->key[b] = def[i].key;
        m->button[b] = def[i].button;
        m->trigger[b] = def[i].trigger;
    }
    m->lstick_key[PS2_STICK_UP] = K_I; m->lstick_key[PS2_STICK_DOWN] = K_K;
    m->lstick_key[PS2_STICK_LEFT] = K_J; m->lstick_key[PS2_STICK_RIGHT] = K_L;
    m->rstick_key[PS2_STICK_UP] = K_KP_8; m->rstick_key[PS2_STICK_DOWN] = K_KP_2;
    m->rstick_key[PS2_STICK_LEFT] = K_KP_4; m->rstick_key[PS2_STICK_RIGHT] = K_KP_6;
    m->trigger_threshold = 0x2000; /* a quarter of the travel ⚠ (choice) */
}

uint8_t ps2_input_axis(int16_t v) { return (uint8_t)(((int32_t)v + 32768) >> 8); }

static int held(const Ps2HostState* h, uint16_t key) { return key && key < PS2_HOST_KEYS && h->key[key]; }

/* keys override the axis: one direction gives full deflection, both the centre */
static uint8_t stick(const Ps2HostState* h, uint16_t neg, uint16_t pos, int axis) {
    int n = held(h, neg), p = held(h, pos);
    if (n || p) return n && p ? PS2_DS2_STICK_CENTRE : n ? 0x00 : 0xff;
    return h->gamepad ? ps2_input_axis(h->axis[axis]) : PS2_DS2_STICK_CENTRE;
}

void ps2_input_apply(const Ps2InputMap* m, const Ps2HostState* h, Ps2Ds2Input* out) {
    memset(out, 0, sizeof *out);
    for (int i = 0; i < 16; ++i) {
        uint8_t p = 0;
        if (held(h, m->key[i])) p = 0xff;
        if (h->gamepad && m->button[i] >= 0 && m->button[i] < PS2_HOST_BUTTONS && (h->buttons >> m->button[i] & 1u)) p = 0xff;
        if (h->gamepad && (m->trigger[i] == PS2_HOST_LT || m->trigger[i] == PS2_HOST_RT)) {
            int16_t v = h->axis[m->trigger[i]];
            if (v >= m->trigger_threshold && v > 0) {
                uint8_t t = (uint8_t)(v >> 7); /* 0..32767 -> 0..255 */
                if (t > p) p = t;
            }
        }
        if (!p) continue;
        out->buttons |= (uint16_t)(1u << i);
        if (pressure_of[i] >= 0) out->pressure[pressure_of[i]] = p;
    }
    out->lx = stick(h, m->lstick_key[PS2_STICK_LEFT], m->lstick_key[PS2_STICK_RIGHT], PS2_HOST_LX);
    out->ly = stick(h, m->lstick_key[PS2_STICK_UP], m->lstick_key[PS2_STICK_DOWN], PS2_HOST_LY);
    out->rx = stick(h, m->rstick_key[PS2_STICK_LEFT], m->rstick_key[PS2_STICK_RIGHT], PS2_HOST_RX);
    out->ry = stick(h, m->rstick_key[PS2_STICK_UP], m->rstick_key[PS2_STICK_DOWN], PS2_HOST_RY);
}

void ps2_input_rumble(const Ps2Ds2* d, uint16_t* low, uint16_t* high) {
    *low = (uint16_t)(d->large_motor * 257u);
    *high = d->small_motor ? 0xffffu : 0;
}

size_t ps2_input_guess_mapping(const char* guid, const char* name, int buttons, int axes, int hats, char* out, size_t out_size) {
    static const char* const btn[] = {"y", "b", "a", "x", "lefttrigger", "righttrigger", "leftshoulder", "rightshoulder",
                                      "back", "start", "leftstick", "rightstick"};
    if (!out || !out_size || !guid || buttons < 4 || (axes < 2 && hats < 1)) return 0;
    size_t n = 0;
    int w = snprintf(out, out_size, "%s,", guid);
    if (w < 0 || (size_t)w >= out_size) return 0;
    n = (size_t)w;
    for (const char* p = name && *name ? name : "Unknown controller"; *p && n + 1 < out_size; ++p) out[n++] = *p == ',' ? ' ' : *p;
    out[n] = 0;
    for (int i = 0; i < 12 && i < buttons; ++i) {
        w = snprintf(out + n, out_size - n, ",%s:b%d", btn[i], i);
        if (w < 0 || (size_t)w >= out_size - n) return 0;
        n += (size_t)w;
    }
    if (hats > 0) {
        w = snprintf(out + n, out_size - n, ",dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8");
        if (w < 0 || (size_t)w >= out_size - n) return 0;
        n += (size_t)w;
    }
    static const char* const ax[] = {"leftx", "lefty", "rightx", "righty"};
    for (int i = 0; i < 4 && (i / 2 + 1) * 2 <= axes; ++i) { /* whole pairs only */
        w = snprintf(out + n, out_size - n, ",%s:a%d", ax[i], i);
        if (w < 0 || (size_t)w >= out_size - n) return 0;
        n += (size_t)w;
    }
    if (n + 1 >= out_size) return 0;
    out[n++] = ',';
    out[n] = 0;
    return n;
}

void ps2_input_swap_confirm(Ps2Ds2Input* in) {
    uint16_t b = in->buttons, o = b & PS2_DS2_CIRCLE, x = b & PS2_DS2_CROSS;
    in->buttons = (uint16_t)((b & ~(PS2_DS2_CIRCLE | PS2_DS2_CROSS)) | (o ? PS2_DS2_CROSS : 0) | (x ? PS2_DS2_CIRCLE : 0));
    uint8_t p = in->pressure[PS2_DS2_P_CIRCLE];
    in->pressure[PS2_DS2_P_CIRCLE] = in->pressure[PS2_DS2_P_CROSS];
    in->pressure[PS2_DS2_P_CROSS] = p;
}
