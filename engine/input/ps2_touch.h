/* FR : Commandes tactiles à l'écran (DEC-110) : disposition, doigts, état manette. Sans SDL. */
/* On-screen touch controls (DEC-110), for Android when no gamepad is
 * connected. This file knows nothing of SDL: the window gives finger
 * positions in pixels of its output, this file says which control each
 * finger holds and turns that into the gamepad snapshot of ps2_input.h
 * (positional layout, like a DualShock):
 *
 *   top:          L1 L2      SELECT START      R1 R2
 *   bottom left:  analog stick (left stick)
 *   bottom right: K (top), P (left), E (right), G (bottom)
 *
 * At the places of the DualShock's buttons, as the game's own letters: G
 * (guard) is cross, E (energy) is circle, P (punch) square, K (kick)
 * triangle. dbz_graft.c makes cross confirm and circle cancel in the
 * menus (DEC-110), so G confirms and E cancels. L2 and R2 are full triggers. The letters are drawn
 * by the window with its own font; no art of the game is used.
 *
 * Several fingers at once (up to PS2_TOUCH_FINGERS). A finger that lands on
 * the stick keeps the stick until it is lifted, wherever it moves; a finger
 * on a button slides from button to button. */
#ifndef PS2_TOUCH_H
#define PS2_TOUCH_H

#include <stdint.h>

#include "input/ps2_input.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_TOUCH_L1, PS2_TOUCH_L2, PS2_TOUCH_SELECT, PS2_TOUCH_START, PS2_TOUCH_R1, PS2_TOUCH_R2,
    PS2_TOUCH_K, PS2_TOUCH_P, PS2_TOUCH_G, PS2_TOUCH_E,
    PS2_TOUCH_STICK, PS2_TOUCH_CONTROLS
};
enum { PS2_TOUCH_FINGERS = 10 };

typedef struct Ps2TouchControl {
    float x, y;        /* round: centre; rectangle: top-left corner */
    float w, h;        /* rectangle size (0 for round controls) */
    float r;           /* round: radius (stick: radius of its base) */
    const char* label;
} Ps2TouchControl;

typedef struct Ps2Touch {
    int width, height;                  /* output in pixels (0: no layout yet) */
    Ps2TouchControl c[PS2_TOUCH_CONTROLS];
    struct { int64_t id; int used; int control; } finger[PS2_TOUCH_FINGERS]; /* control -1: on nothing */
    float stick_x, stick_y;             /* -1..1, right / down positive */
} Ps2Touch;

/* Places the controls for an output of width x height pixels (sizes follow
 * the shorter side). Fingers held are released. */
void ps2_touch_layout(Ps2Touch* t, int width, int height);
void ps2_touch_down(Ps2Touch* t, int64_t id, float x, float y);
void ps2_touch_move(Ps2Touch* t, int64_t id, float x, float y);
void ps2_touch_up(Ps2Touch* t, int64_t id);
void ps2_touch_clear(Ps2Touch* t);                 /* every finger lifted */
int ps2_touch_held(const Ps2Touch* t, int control); /* 1 if a finger holds it */
/* Control under (x, y): -1 if none. */
int ps2_touch_hit(const Ps2Touch* t, float x, float y);

/* The state in 64 bits, to hand from the window's thread to the input's:
 * bits 0-15 buttons (1 << PS2_HOST_*), 16-31 LX, 32-47 LY, 48 LT, 49 RT,
 * 63 something held. 0: nothing held. */
uint64_t ps2_touch_pack(const Ps2Touch* t);
/* Adds packed touch state to a host snapshot, unless a gamepad already
 * drives it (h->gamepad): then the gamepad alone counts. */
void ps2_touch_merge(uint64_t packed, Ps2HostState* h);

#ifdef __cplusplus
}
#endif
#endif
