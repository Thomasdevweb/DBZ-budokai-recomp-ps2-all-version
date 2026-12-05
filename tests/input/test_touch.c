/* FR : Test des commandes tactiles : disposition, doigts, correspondance vers la manette DS2. */
/* On-screen touch controls (DEC-110): every control is found at its place,
 * gives the right DualShock 2 button through the default mapping (G cross,
 * E circle, P square, K triangle, L2 / R2 full pressure), the stick follows
 * its finger, several fingers at once, sliding, release, and a real gamepad
 * wins over the touch controls. */
#include "input/ps2_touch.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } \
    } while (0)

static Ps2InputMap map;

static Ps2Ds2Input apply(uint64_t packed) {
    Ps2HostState h;
    memset(&h, 0, sizeof h);
    ps2_touch_merge(packed, &h);
    Ps2Ds2Input o;
    ps2_input_apply(&map, &h, &o);
    return o;
}

static void centre(const Ps2TouchControl* c, float* x, float* y) {
    *x = c->r > 0 ? c->x : c->x + c->w / 2;
    *y = c->r > 0 ? c->y : c->y + c->h / 2;
}

/* each control alone, on a 2400 x 1080 phone and a 1280 x 720 window */
static void test_each(int w, int h) {
    static const struct { int control; uint16_t ds2; } want[] = {
        {PS2_TOUCH_L1, PS2_DS2_L1}, {PS2_TOUCH_L2, PS2_DS2_L2}, {PS2_TOUCH_SELECT, PS2_DS2_SELECT},
        {PS2_TOUCH_START, PS2_DS2_START}, {PS2_TOUCH_R1, PS2_DS2_R1}, {PS2_TOUCH_R2, PS2_DS2_R2},
        {PS2_TOUCH_K, PS2_DS2_TRIANGLE}, {PS2_TOUCH_P, PS2_DS2_SQUARE},
        {PS2_TOUCH_G, PS2_DS2_CROSS}, {PS2_TOUCH_E, PS2_DS2_CIRCLE},
    };
    Ps2Touch t;
    ps2_touch_layout(&t, w, h);
    for (size_t i = 0; i < sizeof want / sizeof want[0]; ++i) {
        float x, y;
        centre(&t.c[want[i].control], &x, &y);
        CHECK(x >= 0 && x < w && y >= 0 && y < h);
        CHECK(ps2_touch_hit(&t, x, y) == want[i].control);
        ps2_touch_down(&t, 7, x, y);
        Ps2Ds2Input o = apply(ps2_touch_pack(&t));
        CHECK(o.buttons == want[i].ds2);
        CHECK(o.lx == 0x80 && o.ly == 0x80);
        int full = 0;
        for (int p = 0; p < PS2_DS2_PRESSURES; ++p) full += o.pressure[p] == 0xff;
        CHECK(want[i].ds2 == PS2_DS2_SELECT || want[i].ds2 == PS2_DS2_START ? full == 0 : full == 1);
        ps2_touch_up(&t, 7);
        CHECK(ps2_touch_pack(&t) == 0);
        CHECK(apply(0).buttons == 0);
    }
    /* letters of the face buttons */
    CHECK(!strcmp(t.c[PS2_TOUCH_G].label, "G") && !strcmp(t.c[PS2_TOUCH_E].label, "E"));
    /* diamond: K above, G below, P left, E right */
    CHECK(t.c[PS2_TOUCH_K].y < t.c[PS2_TOUCH_E].y && t.c[PS2_TOUCH_G].y > t.c[PS2_TOUCH_E].y);
    CHECK(t.c[PS2_TOUCH_P].x < t.c[PS2_TOUCH_K].x && t.c[PS2_TOUCH_E].x > t.c[PS2_TOUCH_K].x);
    CHECK(t.c[PS2_TOUCH_G].x == t.c[PS2_TOUCH_K].x && t.c[PS2_TOUCH_E].y == t.c[PS2_TOUCH_P].y);
    /* stick on the left half, face buttons on the right, top row on top */
    CHECK(t.c[PS2_TOUCH_STICK].x < w / 2 && t.c[PS2_TOUCH_K].x > w / 2);
    CHECK(t.c[PS2_TOUCH_L1].y + t.c[PS2_TOUCH_L1].h < t.c[PS2_TOUCH_K].y - t.c[PS2_TOUCH_K].r);
    /* middle of the screen: nothing */
    CHECK(ps2_touch_hit(&t, (float)w / 2, (float)h / 2) == -1);
}

static void test_stick_and_fingers(void) {
    Ps2Touch t;
    ps2_touch_layout(&t, 2400, 1080);
    const Ps2TouchControl* s = &t.c[PS2_TOUCH_STICK];
    /* pressed at the centre: held, centred */
    ps2_touch_down(&t, 1, s->x, s->y);
    Ps2Ds2Input o = apply(ps2_touch_pack(&t));
    CHECK(o.buttons == 0 && o.lx == 0x80 && o.ly == 0x80);
    /* full right, then far up-left past the rim (clamped, same direction) */
    ps2_touch_move(&t, 1, s->x + s->r, s->y);
    o = apply(ps2_touch_pack(&t));
    CHECK(o.lx == 0xff && o.ly == 0x80);
    ps2_touch_move(&t, 1, s->x - 5 * s->r, s->y - 5 * s->r);
    o = apply(ps2_touch_pack(&t));
    CHECK(o.lx < 0x80 - 0x50 && o.lx == o.ly);
    /* a second finger on G while the stick is held, a third on L2 */
    ps2_touch_down(&t, 2, t.c[PS2_TOUCH_G].x, t.c[PS2_TOUCH_G].y);
    ps2_touch_down(&t, 3, t.c[PS2_TOUCH_L2].x + 1, t.c[PS2_TOUCH_L2].y + 1);
    o = apply(ps2_touch_pack(&t));
    CHECK(o.buttons == (PS2_DS2_CROSS | PS2_DS2_L2) && o.lx < 0x80);
    /* finger 2 slides from G to E: cross released, circle pressed */
    ps2_touch_move(&t, 2, t.c[PS2_TOUCH_E].x, t.c[PS2_TOUCH_E].y);
    o = apply(ps2_touch_pack(&t));
    CHECK(o.buttons == (PS2_DS2_CIRCLE | PS2_DS2_L2));
    /* the stick finger moving over the buttons keeps the stick */
    ps2_touch_move(&t, 1, t.c[PS2_TOUCH_START].x + 2, t.c[PS2_TOUCH_START].y + 2);
    o = apply(ps2_touch_pack(&t));
    CHECK(!(o.buttons & PS2_DS2_START) && o.ly < 0x40 && o.lx > 0x80); /* up and right, towards START */
    /* stick released: centred */
    ps2_touch_up(&t, 1);
    o = apply(ps2_touch_pack(&t));
    CHECK(o.lx == 0x80 && o.ly == 0x80 && o.buttons == (PS2_DS2_CIRCLE | PS2_DS2_L2));
    /* a finger landing on the stick zone while another holds it does nothing */
    ps2_touch_down(&t, 4, s->x, s->y);
    ps2_touch_down(&t, 5, s->x + s->r, s->y);
    CHECK(ps2_touch_held(&t, PS2_TOUCH_STICK));
    o = apply(ps2_touch_pack(&t));
    CHECK(o.lx == 0x80);
    /* a real gamepad in use wins */
    Ps2HostState h;
    memset(&h, 0, sizeof h);
    h.gamepad = 1;
    h.buttons = 1u << PS2_HOST_NORTH;
    ps2_touch_merge(ps2_touch_pack(&t), &h);
    CHECK(h.buttons == 1u << PS2_HOST_NORTH);
    /* everything lifted */
    ps2_touch_clear(&t);
    CHECK(ps2_touch_pack(&t) == 0);
    /* more fingers than tracked: ignored, no crash */
    for (int i = 0; i < PS2_TOUCH_FINGERS + 3; ++i) ps2_touch_down(&t, 100 + i, t.c[PS2_TOUCH_P].x, t.c[PS2_TOUCH_P].y);
    CHECK(apply(ps2_touch_pack(&t)).buttons == PS2_DS2_SQUARE);
    /* lifting an unknown finger, no layout: harmless */
    ps2_touch_up(&t, 9999);
    Ps2Touch z;
    memset(&z, 0, sizeof z);
    CHECK(ps2_touch_hit(&z, 1, 1) == -1);
}

int main(void) {
    ps2_input_map_default(&map);
    test_each(2400, 1080);
    test_each(1280, 720);
    test_each(1080, 2400); /* portrait: still inside the screen */
    test_stick_and_fingers();
    if (failures) { fprintf(stderr, "touch: %d failure(s)\n", failures); return 1; }
    printf("touch: OK\n");
    return 0;
}
