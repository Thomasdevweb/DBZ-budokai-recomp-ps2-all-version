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
/* レンダリング (DEC-108): NATIVE (the picture drawn at its size on the
 * screen: 1280 x 800 on the Steam Deck), OFF (DEC-105: the console's
 * resolution, kept); x2 .. x4 are no longer offered. DEC-158: the row is
 * SCALE: AUTO, 25 % .. 400 % by 5 (NATIVE at that percentage of the
 * picture's size on the screen, res_pct), then OFF */
#define DBZ_SCALE_COUNT 78
/* DEC-105: OFF, the console's resolution (last value of レンダリング) */
#define DBZ_SCALE_OFF 1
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
    int scale;      /* 0: NATIVE (DEC-108); DBZ_SCALE_OFF (DEC-105) */
    int renderer;   /* graphics API, DEC-079 / DEC-084 */
    int filter;     /* DEC-095: picture scaling, PS2_FILTER_* */
    int vsync;      /* DEC-095: 0 / 1 */
    int hdr;        /* DEC-095: 0 / 1 (shown in HDR where the screen is) */
    int dynamic;    /* DEC-105: 0 / 1, the scale lowered while the pace is not kept */
    int res_pct;    /* DEC-158: NATIVE at 25..400 % (0: AUTO, the hardware profile's limit) */
    int pal50;      /* DEC-193: the game runs at 50 Hz (read only): FPS shows 50 / 25 */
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
    /* DEC-158: the size NATIVE draws at res_pct (0: AUTO) for the window
     * as it is now (NULL, or 0 x 0: only the percentage is shown) */
    void (*render_size)(void* user, int res_pct, int* w, int* h);
    /* DEC-174: the renderer in use (index of the renderers offered, 1..), shown
     * next to AUTO (NULL, or 0: unknown) */
    int (*renderer_used)(void* user);
    /* DEC-178: 1 when res_pct draws more than this machine's hardware
     * profile allows AUTO: shown with a "!" (NULL: never) */
    int (*over_profile)(void* user, int res_pct);
} DbzHost;

/* Checks the program in c->ram and, when it is one of the analysed builds
 * (JAP, US, PAL: DEC-129), points
 * c->funcs at a copy of the table with the native functions. Returns 1 when
 * installed, 0 otherwise (c unchanged). Call once, after the program is
 * loaded and c->funcs set. host may be NULL (the screen then changes
 * nothing outside the game). */
int dbz_graft_install(Ps2Ctx* c, const DbzHost* host);

/* DEC-165: address for Ps2Hw.read_late (the lens flare's depth test), 0 when
 * the code is not the analysed one. After dbz_graft_install, before the game
 * starts; c->hw must be the Ps2Hw while it runs. */
uint32_t dbz_graft_late_read(Ps2Ctx* c);

/* DEC-129: the build the grafts were installed for (-1: none) */
#define DBZ_REGION_JAP 0 /* SLPS-25174 */
#define DBZ_REGION_US 1  /* SLUS-20591 */
#define DBZ_REGION_PAL 2 /* SLES-51233 */
int dbz_graft_region(void);
/* DEC-193: 1, 2 or 3 (Budokai 2: SLES-51839, SLPS-25330; Budokai 3:
 * SLES-52730, SLES-53346, SLPS-25460), 0: no graft installed. The region
 * above is that of Budokai 1 only.
 * FR : jeu reconnu par les greffes. */
int dbz_graft_game(void);
/* DEC-130: the PAL version runs at 60 Hz (code variant): the frame-rate row
 * shows 60 / 30 like the other versions. FR : PAL en 60 Hz. */
void dbz_graft_set_pal60(int on);

/* At each VBLANK: in 16:9 / 16:10, widens the game's camera (ISSUE-099). */
void dbz_graft_vblank(Ps2Ctx* c);

/* DEC-201: 1 while Budokai 1 Japan's title menu has its own EXIT entry
 * (DEC-097) */
int dbz_graft_title_exit(void);
/* DEC-209: 1 when the menu of this game gets its own EXIT entry (Budokai 1) */
int dbz_graft_has_exit(void);

/* DEC-110: 1 while a fight runs (its input function ran in the last 2
 * VBLANKs), 0 in the menus, the title and the story scenes, or when the
 * grafts are not installed. */
int dbz_graft_in_fight(void);
/* VBLANKs in which the fight's input ran (diagnostics). */
uint64_t dbz_graft_fight_vblanks(void);

#ifdef __cplusplus
}
#endif
#endif /* DBZ_GRAFT_H */
