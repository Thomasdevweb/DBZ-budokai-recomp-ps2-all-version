/* FR : Commandes tactiles : disposition et suivi des doigts (DEC-110). */
#include "input/ps2_touch.h"

#include <math.h>
#include <string.h>

/* host button of each control (-1: trigger or stick) */
static const int kButton[PS2_TOUCH_CONTROLS] = {
    PS2_HOST_LSHOULDER, -1, PS2_HOST_BACK, PS2_HOST_START, PS2_HOST_RSHOULDER, -1,
    PS2_HOST_NORTH, PS2_HOST_WEST, PS2_HOST_SOUTH, PS2_HOST_EAST, -1};
static const char* const kLabel[PS2_TOUCH_CONTROLS] = {
    "L1", "L2", "SELECT", "START", "R1", "R2", "K", "P", "G", "E", ""};

/* sizes, as parts of the shorter side (choice of this project ⚠, to be
 * tried on phones) */
#define MARGIN 0.04f
#define TOP_W 0.17f
#define TOP_H 0.085f
#define TOP_GAP 0.02f
#define STICK_R 0.16f
#define STICK_GRAB 1.5f   /* a finger this many radii from the stick takes it */
#define FACE_D 0.12f      /* centre of the diamond to a face button */
#define FACE_R 0.068f
#define FACE_GRAB 1.4f

static void rect(Ps2TouchControl* c, float x, float y, float w, float h) {
    c->x = x; c->y = y; c->w = w; c->h = h; c->r = 0;
}
static void disc(Ps2TouchControl* c, float x, float y, float r) {
    c->x = x; c->y = y; c->w = c->h = 0; c->r = r;
}

void ps2_touch_layout(Ps2Touch* t, int width, int height) {
    memset(t, 0, sizeof *t);
    for (int i = 0; i < PS2_TOUCH_FINGERS; ++i) t->finger[i].control = -1;
    t->width = width;
    t->height = height;
    float w = (float)width, h = (float)height, u = w < h ? w : h;
    float m = MARGIN * u, bw = TOP_W * u, bh = TOP_H * u, g = TOP_GAP * u;
    rect(&t->c[PS2_TOUCH_L1], m, m, bw, bh);
    rect(&t->c[PS2_TOUCH_L2], m + bw + g, m, bw, bh);
    rect(&t->c[PS2_TOUCH_SELECT], w / 2 - g / 2 - bw, m, bw, bh);
    rect(&t->c[PS2_TOUCH_START], w / 2 + g / 2, m, bw, bh);
    rect(&t->c[PS2_TOUCH_R1], w - m - 2 * bw - g, m, bw, bh);
    rect(&t->c[PS2_TOUCH_R2], w - m - bw, m, bw, bh);
    float sr = STICK_R * u;
    disc(&t->c[PS2_TOUCH_STICK], m + sr * 1.2f, h - m - sr * 1.2f, sr);
    float d = FACE_D * u, fr = FACE_R * u;
    float fx = w - m - d - fr * 1.2f, fy = h - m - d - fr * 1.2f;
    disc(&t->c[PS2_TOUCH_K], fx, fy - d, fr);
    disc(&t->c[PS2_TOUCH_P], fx - d, fy, fr);
    disc(&t->c[PS2_TOUCH_G], fx, fy + d, fr);
    disc(&t->c[PS2_TOUCH_E], fx + d, fy, fr);
    for (int i = 0; i < PS2_TOUCH_CONTROLS; ++i) t->c[i].label = kLabel[i];
}

int ps2_touch_hit(const Ps2Touch* t, float x, float y) {
    if (!t->width) return -1;
    for (int i = 0; i <= PS2_TOUCH_R2; ++i) {
        const Ps2TouchControl* c = &t->c[i];
        if (x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h) return i;
    }
    const Ps2TouchControl* s = &t->c[PS2_TOUCH_STICK];
    if (hypotf(x - s->x, y - s->y) < s->r * STICK_GRAB) return PS2_TOUCH_STICK;
    int best = -1;
    float best_d = 0;
    for (int i = PS2_TOUCH_K; i <= PS2_TOUCH_E; ++i) { /* nearest face button */
        float dd = hypotf(x - t->c[i].x, y - t->c[i].y);
        if (dd < t->c[i].r * FACE_GRAB && (best < 0 || dd < best_d)) { best = i; best_d = dd; }
    }
    return best;
}

static void aim_stick(Ps2Touch* t, float x, float y) {
    const Ps2TouchControl* s = &t->c[PS2_TOUCH_STICK];
    float dx = (x - s->x) / s->r, dy = (y - s->y) / s->r, n = hypotf(dx, dy);
    if (n > 1.0f) { dx /= n; dy /= n; } /* past the rim: full deflection, same direction */
    t->stick_x = dx;
    t->stick_y = dy;
}

static int find(const Ps2Touch* t, int64_t id) {
    for (int i = 0; i < PS2_TOUCH_FINGERS; ++i)
        if (t->finger[i].used && t->finger[i].id == id) return i;
    return -1;
}

void ps2_touch_down(Ps2Touch* t, int64_t id, float x, float y) {
    int f = find(t, id);
    for (int i = 0; f < 0 && i < PS2_TOUCH_FINGERS; ++i)
        if (!t->finger[i].used) f = i;
    if (f < 0) return; /* more fingers than tracked: ignored */
    int c = ps2_touch_hit(t, x, y);
    if (c == PS2_TOUCH_STICK && ps2_touch_held(t, PS2_TOUCH_STICK)) c = -1; /* one finger on the stick */
    t->finger[f].used = 1;
    t->finger[f].id = id;
    t->finger[f].control = c;
    if (c == PS2_TOUCH_STICK) aim_stick(t, x, y);
}

void ps2_touch_move(Ps2Touch* t, int64_t id, float x, float y) {
    int f = find(t, id);
    if (f < 0) return;
    if (t->finger[f].control == PS2_TOUCH_STICK) { aim_stick(t, x, y); return; }
    int c = ps2_touch_hit(t, x, y);
    t->finger[f].control = c == PS2_TOUCH_STICK ? -1 : c; /* slides between buttons, never onto the stick */
}

void ps2_touch_up(Ps2Touch* t, int64_t id) {
    int f = find(t, id);
    if (f < 0) return;
    if (t->finger[f].control == PS2_TOUCH_STICK) t->stick_x = t->stick_y = 0;
    t->finger[f].used = 0;
    t->finger[f].control = -1;
}

void ps2_touch_clear(Ps2Touch* t) {
    for (int i = 0; i < PS2_TOUCH_FINGERS; ++i) { t->finger[i].used = 0; t->finger[i].control = -1; }
    t->stick_x = t->stick_y = 0;
}

int ps2_touch_held(const Ps2Touch* t, int control) {
    for (int i = 0; i < PS2_TOUCH_FINGERS; ++i)
        if (t->finger[i].used && t->finger[i].control == control) return 1;
    return 0;
}

static uint16_t axis(float v) {
    long a = lroundf(v * 32767.0f);
    if (a > 32767) a = 32767;
    if (a < -32768) a = -32768;
    return (uint16_t)(int16_t)a;
}

uint64_t ps2_touch_pack(const Ps2Touch* t) {
    uint64_t p = 0;
    int any = 0;
    for (int i = 0; i < PS2_TOUCH_STICK; ++i) {
        if (!ps2_touch_held(t, i)) continue;
        any = 1;
        if (kButton[i] >= 0) p |= 1ull << kButton[i];
        else p |= 1ull << (i == PS2_TOUCH_L2 ? 48 : 49);
    }
    if (ps2_touch_held(t, PS2_TOUCH_STICK)) {
        any = 1;
        p |= (uint64_t)axis(t->stick_x) << 16 | (uint64_t)axis(t->stick_y) << 32;
    }
    return any ? p | 1ull << 63 : 0;
}

void ps2_touch_merge(uint64_t p, Ps2HostState* h) {
    if (h->gamepad || !(p >> 63)) return;
    h->gamepad = 1; /* the touch controls act as the gamepad */
    h->buttons = (uint32_t)(p & 0xffffu);
    for (int a = 0; a < PS2_HOST_AXES; ++a) h->axis[a] = 0;
    h->axis[PS2_HOST_LX] = (int16_t)(uint16_t)(p >> 16);
    h->axis[PS2_HOST_LY] = (int16_t)(uint16_t)(p >> 32);
    h->axis[PS2_HOST_LT] = p >> 48 & 1u ? 32767 : 0;
    h->axis[PS2_HOST_RT] = p >> 49 & 1u ? 32767 : 0;
}
