/* FR : Greffes natives de DBZ Budokai : réglages partagés avec ps2_runner.c. */
/* Native grafts for Dragon Ball Z (SLPS-25174) — DEC-076.
 *
 * Replaces a few recompiled functions of this game with native ones
 * (ps2_override_table) to add a "グラフィクス" screen to the game's own
 * 画面設定 (screen settings) menu, and an EXIT entry to the title menu
 * (DEC-097). Nothing is installed unless the code in
 * RAM is byte for byte the one that was analysed. */
#ifndef DBZ_GRAFT_H
#define DBZ_GRAFT_H

#include "runtime/ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Window sizes / full-screen resolutions offered by 画面サイズ (DEC-095: the
 * same list as ps2_window.c, sorted by area; 1280 x 800: the Steam Deck's
 * screen); sizes larger than the desktop are skipped */
#define DBZ_SIZE_COUNT 24
extern const int dbz_window_sizes[DBZ_SIZE_COUNT][2];
/* レンダリング: AUTO (DEC-095: follows the resolution; the console's
 * resolution up to 895 lines, DEC-099), x2 .. x4 (NATIVE removed, DEC-099),
 * OFF (DEC-105: the console's resolution, kept) */
#define DBZ_SCALE_COUNT 5
/* DEC-105: OFF, the console's resolution (last value of レンダリング) */
#define DBZ_SCALE_OFF 4
/* フィルター: NEAREST, BILINEAR, SHARP (same order as PS2_FILTER_*) */
#define DBZ_FILTER_COUNT 3
/* 画面タイプ: 4:3, 16:9, 16:10 (same order as PS2_ASPECT_*) */
#define DBZ_ASPECT_COUNT 3
/* レンダラー: AUTO, VULKAN, OPENGL, D3D11 (Windows), CPU (same order as
 * PS2_RENDERER_*); used from the next start of the game */
#define DBZ_RENDERER_COUNT 5

typedef struct DbzSettings {
    int aspect;     /* 0: 4:3, 1: 16:9, 2: 16:10 */
    int fps30;      /* 0: 60 pictures per second, 1: 30 */
    int fullscreen; /* 0: window, 1: full screen */
    int size;       /* index in dbz_window_sizes */
    int scale;      /* 0: AUTO (DEC-095); 1..3: 3D drawn 2..4 times larger (DEC-077, DEC-099), textures unchanged (DEC-084); DBZ_SCALE_OFF (DEC-105) */
    int renderer;   /* graphics API, DEC-079 / DEC-084 */
    int filter;     /* DEC-095: picture scaling, PS2_FILTER_* */
    int vsync;      /* DEC-095: 0 / 1 */
    int hdr;        /* DEC-095: 0 / 1 (shown in HDR where the screen is) */
    int dynamic;    /* DEC-105: 0 / 1, the scale lowered while the pace is not kept */
    int max_w, max_h; /* desktop size (0: unknown): larger sizes not offered */
} DbzSettings;

/* The host's display settings, read when the screen opens and written at
 * each change (from the guest's thread). */
typedef struct DbzHost {
    void* user;
    void (*get)(void* user, DbzSettings* s);
    void (*set)(void* user, const DbzSettings* s);
    /* DEC-097: EXIT chosen on the title menu: closes the game as the
     * window's close button does, never returns (NULL: no EXIT entry) */
    void (*quit)(void* user);
} DbzHost;

/* Checks the program in c->ram and, when it is the analysed build, points
 * c->funcs at a copy of the table with the native functions. Returns 1 when
 * installed, 0 otherwise (c unchanged). Call once, after the program is
 * loaded and c->funcs set. host may be NULL (the screen then changes
 * nothing outside the game). */
int dbz_graft_install(Ps2Ctx* c, const DbzHost* host);

/* At each VBLANK: in 16:9 / 16:10, widens the game's camera (ISSUE-099). */
void dbz_graft_vblank(Ps2Ctx* c);

#ifdef __cplusplus
}
#endif
#endif /* DBZ_GRAFT_H */
