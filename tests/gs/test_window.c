/* Phase 5.2: presentation window. The 4:3 fitting is checked exactly; a
 * picture is then presented through SDL3's offscreen video driver (no
 * display needed), which exercises window, renderer and texture upload. */
#include "platform/ps2_window.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>

static int failures, checks;
#define CHECK_EQ(a, b) do { ++checks; long long a_ = (long long)(a), b_ = (long long)(b); \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static void fit(int ww, int wh, int ex, int ey, int ew, int eh) {
    int x, y, w, h;
    ps2_window_fit(ww, wh, &x, &y, &w, &h);
    CHECK_EQ(x, ex);
    CHECK_EQ(y, ey);
    CHECK_EQ(w, ew);
    CHECK_EQ(h, eh);
}

int main(void) {
    fit(640, 480, 0, 0, 640, 480);     /* exactly 4:3 */
    fit(1920, 1080, 240, 0, 1440, 1080); /* 16:9: pillarbox */
    fit(800, 800, 0, 100, 800, 600);   /* square: letterbox */
    fit(961, 720, 0, 0, 960, 720);     /* odd width: centred, x = (961 - 960) / 2 = 0 */
    fit(1, 1, 0, 0, 1, 0);             /* degenerate */

    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen"); /* no display needed */
    char err[256];
    Ps2Window* w = ps2_window_create("test", 320, 240, err, sizeof err);
    if (!w) {
        printf("window: %d checks, %d failures; presentation skipped (%s)\n", checks, failures, err);
        return failures ? 1 : 77;
    }
    static unsigned char rgba[256 * 224 * 4];
    for (int i = 0; i < 256 * 224 * 4; ++i) rgba[i] = (unsigned char)i;
    CHECK_EQ(ps2_window_present(w, rgba, 256, 224), 1);
    CHECK_EQ(ps2_window_present(w, rgba, 128, 112), 1); /* size change: new texture */
    CHECK_EQ(ps2_window_present(w, rgba, 0, 0), 0);
    CHECK_EQ(ps2_window_poll(w), 1);
    ps2_window_destroy(w);
    printf("window: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
