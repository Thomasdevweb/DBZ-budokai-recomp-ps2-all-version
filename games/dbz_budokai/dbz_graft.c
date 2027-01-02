/* FR : Greffes natives de DBZ Budokai : page « グラフィクス » du menu (format, images/s, plein écran, résolution, rendu, résolution dynamique, filtre, VSync, HDR, API), caméra 16:9 / 16:10. */
/* See dbz_graft.h. Addresses, arguments and constants come from the static
 * analysis of SLPS_251.74 (DEC-076). Nothing of the game is stored here: the
 * pictures are composed at run time from the game's own glyphs, already in
 * the console's memory, plus a few digits drawn by this file.
 *
 * 画面設定 submenu of the game (task "OPTION MAIN"):
 *   0x201e90  setup: shows the 3 items, then sets the task function to
 *   0x201fd0  the per-frame handler: cursor (state 0x5e3820 + 0x40, 0..2),
 *             circle (0x2000) opens 明度調整 / レイアウト変更 or leaves on EXIT,
 *             cross (0x4000) leaves, up (0x10) / down (0x40) move.
 * Item i uses sprites 2i+5 and 2i+6 of the 2D layer, layout 0x4d entry 0x71+i
 * and texture 0x11+i (EXIT: 0xb) of the options label archive (#AMT, 70
 * textures, AFS entry 1697 of DATA_JP.AFS), pointed to by state + 0x14.
 *
 * The native handler has four rows: 明度調整, レイアウト変更, グラフィクス and
 * EXIT; the game's code does the rest exactly as before. グラフィクス opens a
 * screen drawn the same way: 画面タイプ (4:3 / 16:9), フレームレート (60 / 30),
 * 画面サイズ (window size) and EXIT, each with its value on the right.
 *
 * A texture reaches the GS only when a sprite using it is created (from
 * memory, two quadwords of transfer header then the pixels), so new pictures
 * are written into textures this menu never shows (borrowed), before their
 * sprites are created; their pixels and palette are put back when the menu
 * is left. */
#include "dbz_graft.h"
#include "dbz_graft_page.h"
#include "runtime/ps2_hw.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* DEC-129: the same menu code in the three builds (US and PAL addresses
 * found by comparing their code with the analysed JAP code: the same
 * instructions, only the addresses and the menu's buttons differ). The
 * build is chosen in dbz_graft_install by checking its code. */
typedef struct Range {
    uint32_t lo, hi;
    uint64_t fnv;
} Range;
typedef struct Build {
    const char* name;
    int region; /* DBZ_REGION_* */
    uint32_t screen_setup, screen_menu, options_back, brightness, layout, sprite_anim, sprite_glow, sprite_set_pos, help_text,
        title_out, se_prepare, se_play;
    uint32_t state, se_volume, pad_edge_a, pad_edge_b, pad_rep_a, pad_rep_b, pad_rep_c, pad_rep_d;
    uint32_t ok, back; /* the menus' confirm and leave buttons */
    uint32_t camera, camera_copy, fighter_1, fighter_2, fight_input;
    const Range* ranges;
    size_t nranges;
} Build;
static const Build* B; /* the build in memory (set by dbz_graft_install) */

#define F_SCREEN_SETUP (B->screen_setup)
#define F_SCREEN_MENU (B->screen_menu)
#define F_OPTIONS_BACK (B->options_back)     /* task function: back to the options list */
#define F_BRIGHTNESS (B->brightness)         /* task function: 明度調整 */
#define F_LAYOUT (B->layout)                 /* task function: レイアウト変更 */
#define F_SPRITE_ANIM (B->sprite_anim)       /* (slot, layout, entry, anim, texture, next anim, next layout) */
#define F_SPRITE_GLOW (B->sprite_glow)       /* (slot): see 0x20b900 */
#define F_SPRITE_SET_POS (B->sprite_set_pos) /* (slot, f12 x, f13 y): fixed position */
#define F_HELP_TEXT (B->help_text)           /* (box, text): bottom description, -1: none */
#define F_TITLE_OUT (B->title_out)           /* (4): the title 画面設定 leaves (0x2082c0: shows it) */
#define F_SE_PREPARE (B->se_prepare)         /* (0, 0, f12 volume) */
#define F_SE_PLAY (B->se_play)               /* (0, 0, sound, 0): 2 cursor, 3 open, 5 back */

#define STATE (B->state)
#define S_ARCHIVE (STATE + 0x14u) /* options label archive */
#define S_HELP (STATE + 0x30u)    /* description box */
#define S_CURSOR (STATE + 0x40u)
#define SE_VOLUME (B->se_volume)
#define PAD_EDGE_A (B->pad_edge_a) /* halfwords or'ed by the handler (see 0x201ff4) */
#define PAD_EDGE_B (B->pad_edge_b)
#define PAD_REP_A (B->pad_rep_a)
#define PAD_REP_B (B->pad_rep_b)
#define PAD_REP_C (B->pad_rep_c)
#define PAD_REP_D (B->pad_rep_d)
#define BTN_UP 0x10u
#define BTN_RIGHT 0x20u
#define BTN_DOWN 0x40u
#define BTN_LEFT 0x80u
#define BTN_CIRCLE 0x2000u
#define BTN_CROSS 0x4000u
#define BTN_OK (B->ok)     /* JAP: circle; US, PAL: cross */
#define BTN_BACK (B->back) /* JAP: cross; US, PAL: triangle (0x1000) */
/* camera of the 3D scenes (menus and fights): first field = horizontal
 * scale of the screen matrix (ISSUE-099) */
#define CAMERA (B->camera)
#define CAMERA_COPY (B->camera_copy)
#define CAM_16_9 0x3f400000u  /* 0.75 = (4/3) / (16/9) */
#define CAM_16_10 0x3f555555u /* 0.8333 = (4/3) / (16/10) */

#define LAYOUT 0x4d
#define TEX_EXIT 0xb
#define ROWS 4
#define ROW_GFX 2
#define ROW_EXIT 3

/* the list of ps2_window.c (kSizes), DEC-095 */
const int dbz_window_sizes[DBZ_SIZE_COUNT][2] = {
    {640, 480},   {800, 600},   {960, 720},   {1176, 664},  {1024, 768},  {1280, 720},  {1280, 768},  {1152, 864},
    {1280, 800},  {1360, 768},  {1366, 768},  {1280, 960},  {1440, 900},  {1280, 1024}, {1600, 900},  {1440, 1080},
    {1600, 1024}, {1680, 1050}, {1600, 1200}, {1920, 1080}, {1920, 1200}, {1920, 1440}, {2560, 1440}, {3840, 2160}};

static const Range jap_ranges[] = {
    {0x00201e90u, 0x00202420u, 0x39dd0ad0e9499229ull}, {0x0020b7e0u, 0x0020bbe0u, 0x27c334034f590d39ull},
    {0x002077f0u, 0x00207850u, 0xd5f9c0a7243981fdull}, {0x001f8ba0u, 0x001f8be0u, 0x3ec27e84f9f0fa3aull},
    {0x001f8dd0u, 0x001f8e10u, 0xee1088cdfb21c90dull}, {0x001f8ed0u, 0x001f8ef8u, 0x51b3eb76a38ac026ull},
    {0x00269ca0u, 0x00269d0cu, 0x01c3adb22000f5f9ull}, {0x00208300u, 0x00208340u, 0x3449b5ded5d980cdull},
    {0x001526b0u, 0x001526f0u, 0x178f25a4ecac7253ull}, {0x001524e0u, 0x00152520u, 0x3912a6706a828607ull},
    /* the title menu (DEC-097) */
    {0x0021fd50u, 0x0021fdc8u, 0x8d2d5cf5eec36a64ull}, {0x0021fe90u, 0x00220480u, 0x8489ad7a4b8974c7ull},
    {0x00220480u, 0x00220900u, 0x4e6dce3176987b42ull}, {0x00220ab0u, 0x00220c40u, 0x67862328e4a59ee0ull},
    {0x00221470u, 0x00221650u, 0x226a3f6c0399f5a9ull}, {0x001535d0u, 0x00153720u, 0x13b9c91157de84beull},
    /* the fight's update (DEC-110) */
    {0x0019c3e0u, 0x0019c820u, 0x699ac0eafb8caa80ull},
};
/* DEC-129: the menu's functions and the fight's update in the US and PAL
 * builds (same instructions as the JAP ranges above, addresses moved) */
static const Range usa_ranges[] = {
    {0x00201e70u, 0x00202400u, 0x9dadecd3d3d924e2ull}, {0x0020b7c0u, 0x0020bbc0u, 0xddbe0aa287e4e9c9ull},
    {0x002077d0u, 0x00207830u, 0x4ac70831e8729745ull}, {0x001f8b80u, 0x001f8bc0u, 0x5c0b66066e0727a0ull},
    {0x001f8db0u, 0x001f8df0u, 0x3c4e83c0ea2d7935ull}, {0x001f8eb0u, 0x001f8ed8u, 0xfd9440cd0c29b98eull},
    {0x00268200u, 0x0026826cu, 0x8d129f1383dad861ull}, {0x002082e0u, 0x00208320u, 0x22eba71dac918695ull},
    {0x001525c0u, 0x00152600u, 0x444a9fc952bbf877ull}, {0x001523f0u, 0x00152430u, 0xfcce09fec2409d0bull},
    {0x0019c300u, 0x0019c740u, 0x1f51515ac603dffbull},
    /* the title menu (DEC-209) */
    {0x0021fca0u, 0x0021fd18u, 0xc6a751b7c9a26cbcull},
    {0x0021fde0u, 0x002203d0u, 0x01e0dd378c66c608ull},
    {0x002203d0u, 0x00220850u, 0x8d4f3b789855ce8eull},
    {0x00220a00u, 0x00220b90u, 0x07f0531f63e2aab8ull},
    {0x002213c0u, 0x002215a0u, 0x70d600ada22e06d9ull},
    {0x001534e0u, 0x00153630u, 0x05c63c3e774c9a22ull},
};
static const Range eur_ranges[] = {
    {0x00202dc0u, 0x00203350u, 0x380d05109ff31d8full}, {0x0020d800u, 0x0020dc00u, 0x376a5aded1e42f14ull},
    {0x00209810u, 0x00209870u, 0x2244138920e16d3dull}, {0x001f9910u, 0x001f9950u, 0xcaa82e480ffa61d7ull},
    {0x001f9b40u, 0x001f9b80u, 0x2702cff4e2db129eull}, {0x001f9c40u, 0x001f9c68u, 0x08910f883f0af76dull},
    {0x0026bcd0u, 0x0026bd3cu, 0xe8f82017683eaaf9ull}, {0x0020a320u, 0x0020a360u, 0x2c6e6e88cbeb1028ull},
    {0x00152860u, 0x001528a0u, 0x7e3e03c5954c4ab3ull}, {0x00152690u, 0x001526d0u, 0x96220b4f856e9c27ull},
    {0x0019c630u, 0x0019ca70u, 0x56253a45388720a6ull},
    /* the title menu (DEC-209) */
    {0x00221d80u, 0x00221df8u, 0x6839a846c9510a23ull},
    {0x00221ec0u, 0x002224b0u, 0xebb68302c9be5c26ull},
    {0x002224b0u, 0x00222930u, 0x6a8fab81c0a5bcafull},
    {0x00222ae0u, 0x00222c70u, 0xd456b34e69041938ull},
    {0x002234a0u, 0x00223680u, 0x47dfea7d4d8ee032ull},
    {0x00153780u, 0x001538d0u, 0xf038ee2317e8060cull},
};
#define N_RANGES(r) (sizeof r / sizeof r[0])
/* fighter blocks: JAP found by comparing memory during a fight; US and PAL
 * by the same distance from nearby data ⚠ (DBZ_TEST_FIGHT_AID, tests only) */
static const Build builds[3] = {
    {"SLPS-25174", DBZ_REGION_JAP, 0x00201e90u, 0x00201fd0u, 0x00202420u, 0x002024b0u, 0x00202fd0u, 0x002077f0u, 0x001f8ba0u,
     0x001f8ed0u, 0x00269ca0u, 0x00208300u, 0x001526b0u, 0x001524e0u, 0x005e3820u, 0x005e7f64u, 0x004ea56eu, 0x004ea626u,
     0x004ea572u, 0x004ea5d2u, 0x004ea62au, 0x004ea68au, BTN_CIRCLE, BTN_CROSS, 0x004d9ac0u, 0x005730a0u, 0x00578210u,
     0x0057e810u, 0x0019c3e0u, jap_ranges, N_RANGES(jap_ranges)},
    {"SLUS-20591", DBZ_REGION_US, 0x00201e70u, 0x00201fb0u, 0x00202400u, 0x00202490u, 0x00202fb0u, 0x002077d0u, 0x001f8b80u,
     0x001f8eb0u, 0x00268200u, 0x002082e0u, 0x001525c0u, 0x001523f0u, 0x005e1c20u, 0x005e6364u, 0x004e896eu, 0x004e8a26u,
     0x004e8972u, 0x004e89d2u, 0x004e8a2au, 0x004e8a8au, BTN_CROSS, 0x1000u, 0x004d7ec0u, 0x005714a0u, 0x00576610u,
     0x0057cc10u, 0x0019c300u, usa_ranges, N_RANGES(usa_ranges)},
    {"SLES-51233", DBZ_REGION_PAL, 0x00202dc0u, 0x00202f00u, 0x00203350u, 0x002033e0u, 0x00203f00u, 0x00209810u, 0x001f9910u,
     0x001f9c40u, 0x0026bcd0u, 0x0020a320u, 0x00152860u, 0x00152690u, 0x005e58a0u, 0x005ea004u, 0x004ec5eeu, 0x004ec6a6u,
     0x004ec5f2u, 0x004ec652u, 0x004ec6aau, 0x004ec70au, BTN_CROSS, 0x1000u, 0x004dbb40u, 0x00575120u, 0x0057a290u,
     0x00580890u, 0x0019c630u, eur_ranges, N_RANGES(eur_ranges)},
};

enum { O_SETUP, O_MENU, O_TITLE_SETUP, O_TITLE_MENU, O_TITLE_MOVED, O_FIGHT_INPUT, O_COUNT };
static Ps2Fn orig[O_COUNT];
static Ps2FuncEntry* table;
static DbzHost host;
static int have_host, aspect, camera_set;

/* ---- guest memory and calls */

static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}
static int pal60; /* DEC-130: the PAL game runs its 60 Hz code variant */
void dbz_graft_set_pal60(int on) { pal60 = on != 0; }

static uint8_t* mem(Ps2Ctx* c, uint32_t a) { return c->ram + (a & (PS2_RAM_SIZE - 1u)); }
static uint32_t rd32(Ps2Ctx* c, uint32_t a) {
    uint32_t v;
    memcpy(&v, mem(c, a & ~3u), 4);
    return v;
}
static uint16_t rd16(Ps2Ctx* c, uint32_t a) {
    uint16_t v;
    memcpy(&v, mem(c, a & ~1u), 2);
    return v;
}
static void wr32(Ps2Ctx* c, uint32_t a, uint32_t v) { memcpy(mem(c, a & ~3u), &v, 4); }
static void call(Ps2Ctx* c, uint32_t addr, unsigned n, const int32_t* a) { (void)ps2_guest_call(c, addr, addr, n, a); }
static uint32_t u32f(float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    return v;
}

/* ---- the label archive: texture i is its GS transfer, pixels 4-bit
 * coverage (0 transparent .. 15 full) after two quadwords of header, palette
 * likewise (16 colours after its header): grey for the labels, green for the
 * values */

typedef struct Tex {
    uint32_t data, clut; /* guest addresses of the pixels and of the palette */
    uint32_t w, h;
} Tex;

static uint32_t archive(Ps2Ctx* c) {
    uint32_t base = rd32(c, S_ARCHIVE);
    if (base >= PS2_RAM_SIZE - 0x100u || memcmp(mem(c, base), "#AMT", 4) != 0 || rd32(c, base + 0x10) != 70) return 0;
    return base;
}

static int archive_tex(Ps2Ctx* c, uint32_t base, unsigned i, Tex* t) {
    if (!base || i >= 70) return 0;
    uint32_t e = base + rd32(c, base + 0x20 + 4 * i);
    if (rd32(c, e + 8) != 0x14 || rd32(c, e + 0x28) != 0x40) return 0; /* 4-bit indexed, 16 colours */
    t->w = rd16(c, e + 0x10);
    t->h = rd16(c, e + 0x12);
    t->data = base + rd32(c, e + 0x14) + 0x20u;
    t->clut = base + rd32(c, e + 0x24) + 0x20u;
    return rd32(c, e + 0x18) == t->w * t->h / 2 && t->w >= 64 && t->w <= 512 && t->h >= 16 && t->h <= 64;
}
static unsigned px(Ps2Ctx* c, const Tex* t, uint32_t p) {
    uint8_t b = *mem(c, t->data + p / 2);
    return p & 1 ? b >> 4 : b & 15u;
}
static void put_px(Ps2Ctx* c, const Tex* t, uint32_t p, unsigned v) {
    uint8_t* b = mem(c, t->data + p / 2);
    *b = p & 1 ? (uint8_t)((*b & 15u) | (v << 4)) : (uint8_t)((*b & 0xf0u) | v);
}

/* ---- pictures: a run of glyphs, GLYPH_H rows */

#define GLYPH_H 28 /* 21 (katakana); 28 (Latin letters with accents and descenders, DEC-129) */
#define PIC_W 264     /* room of a picture (DEC-158: "400% 7680x4320", narrowed after) */
#define LABEL_MAX_W 200 /* widest label or value kept as drawn */
#define VALUE_MAX_W 156 /* DEC-158: a wider value is narrowed to this (value textures: 160 or more) */

typedef struct Pic {
    uint8_t v[GLYPH_H][PIC_W];
    int w, h;
    int y0; /* first row of a label in its texture */
} Pic;

/* glyph sources, measured on the textures (columns x0..x1, rows y0..y0+h) */
typedef struct Glyph {
    uint8_t tex, x0, x1, y0, h, op;
} Glyph;
enum { G_PLAIN, G_DAKUTEN, G_NO_HANDAKUTEN, G_SMALL, G_DRAWN, G_RU, G_DRAWN_L };

/* label font (grey), rows 5..25 */
#define L(tex, a, b, op) {tex, a, b, 5, 21, op}
#define GL_KU L(22, 82, 99, G_PLAIN)          /* ク of 簡易セレクト */
#define GL_GU L(22, 82, 99, G_DAKUTEN)        /* グ: ク + the dakuten of ゲ */
#define GL_RA L(8, 130, 147, G_PLAIN)         /* ラ of コントローラ設定 */
#define GL_FU L(6, 114, 132, G_NO_HANDAKUTEN) /* フ: プ of ゲームオプション without its circle */
#define GL_PU L(6, 113, 132, G_PLAIN)         /* プ of ゲームオプション */
#define GL_SMALL_I L(18, 68, 84, G_SMALL)     /* ィ: イ of レイアウト変更, 70 % */
#define GL_I L(18, 67, 84, G_PLAIN)           /* イ of レイアウト変更 */
#define GL_RE L(18, 49, 66, G_PLAIN)          /* レ of レイアウト変更 */
#define GL_TO L(18, 123, 138, G_PLAIN)        /* ト of レイアウト変更 */
#define GL_SU L(19, 4, 21, G_PLAIN)           /* ス of スピーカー */
#define GL_ZU L(19, 3, 22, G_DAKUTEN)         /* ズ: ス + the dakuten of ゲ */
#define GL_BAR L(6, 58, 75, G_PLAIN)          /* ー of ゲームオプション */
#define GL_MU L(6, 76, 94, G_PLAIN)           /* ム of ゲームオプション */
#define GL_GA L(9, 74, 92, G_PLAIN)           /* 画 of 画面設定 */
#define GL_MEN L(9, 94, 112, G_PLAIN)         /* 面 of 画面設定 */
#define GL_TA L(16, 124, 142, G_PLAIN)        /* タ of ゲームデータロード */
#define GL_SA L(10, 56, 74, G_PLAIN)          /* サ of サウンド設定 */
#define GL_DAKUTEN_SRC L(6, 40, 57, G_PLAIN)  /* ゲ: its dakuten (top right) */
#define GL_N L(6, 167, 185, G_PLAIN)          /* ン of ゲームオプション */
#define GL_O L(6, 95, 112, G_PLAIN)           /* オ of ゲームオプション */
#define GL_RI L(20, 70, 84, G_PLAIN)          /* リ of BGMボリューム */
#define GL_DA L(16, 124, 142, G_DAKUTEN)      /* ダ: タ + the dakuten of ゲ */
#define GL_RU L(53, 0, 20, G_RU)              /* ル: no font of the game has it, see glyph_at */
/* value font (green), rows 3..20 of the 80 x 24 textures 30, 45, 60, 99 */
#define V(tex, a, b) {tex, a, b, 3, 18, G_PLAIN}
#define D(ch, w) {(uint8_t)(ch), 0, w, 0, 18, G_DRAWN} /* drawn here, see drawn() */
/* capitals drawn at the label font's size (21 rows, DEC-095: VSYNC, HDR) */
#define DL(ch, w) {(uint8_t)(ch), 0, w, 5, 21, G_DRAWN_L}

static const Glyph* value_glyph(char ch) {
    static const Glyph d0 = V(34, 40, 55), d3 = V(34, 25, 39), d4 = V(35, 25, 40), d5 = V(35, 41, 55), d6 = V(36, 25, 39),
                       d9 = V(37, 26, 40), d1 = D('1', 10), d2 = D('2', 14), d7 = D('7', 14), d8 = D('8', 14),
                       dx = D('x', 12), dc = D(':', 6), dpc = D('%', 13), dsp = D(' ', 6), dex = D('!', 6);
    /* capital letters, drawn (widths: I 5, F and L 12, the others 13) */
    static const Glyph letters[] = {D('A', 13), D('B', 13), D('C', 13), D('D', 13), D('E', 13), D('F', 12), D('G', 13), D('H', 13),
                                    D('I', 5),  D('K', 13), D('L', 12), D('N', 13), D('O', 13), D('P', 13), D('R', 13),
                                    D('S', 13), D('T', 13), D('U', 13), D('V', 13), D('Y', 13)};
    for (size_t i = 0; i < sizeof letters / sizeof letters[0]; ++i)
        if (letters[i].tex == (uint8_t)ch) return &letters[i];
    switch (ch) {
    case '0': return &d0;
    case '1': return &d1;
    case '2': return &d2;
    case '3': return &d3;
    case '4': return &d4;
    case '5': return &d5;
    case '6': return &d6;
    case '7': return &d7;
    case '8': return &d8;
    case '9': return &d9;
    case 'x': return &dx;
    case ':': return &dc;
    case '%': return &dpc; /* DEC-158 */
    case ' ': return &dsp;
    case '!': return &dex; /* DEC-178 */
    default: return NULL;
    }
}

/* Digits the game's value font lacks (1, 2, 7, 8, ×, :) and the capital
 * letters of NATIVE, VULKAN, OPENGL, AUTO, CPU, D3D11 (DEC-084), NEAREST,
 * BILINEAR, SHARP, VSYNC, HDR (DEC-095), OFF, DYNAMIC (DEC-105), drawn as
 * round-ended strokes of radius 1.8 in a 18-row box (capitals from row 1.6
 * to 16.4), 4 x 4 samples per pixel, matching the stroke of its 0, 3, 4,
 * 5, 6, 9. Original drawing (DEC-076). */
typedef struct Pt {
    float x, y;
} Pt;

static float seg_dist(float px_, float py, Pt a, Pt b) {
    float dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
    float t = l > 0 ? ((px_ - a.x) * dx + (py - a.y) * dy) / l : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypotf(px_ - a.x - t * dx, py - a.y - t * dy);
}

/* elliptic arc around (cx, cy), from angle a0 to a1 (degrees, y down) */
static int arc_hit(float x, float y, float cx, float cy, float rx, float ry, float a0, float a1, float r) {
    Pt prev = {cx + rx * cosf(a0 * 0.0174533f), cy + ry * sinf(a0 * 0.0174533f)};
    for (int i = 1; i <= 40; ++i) {
        float a = (a0 + (a1 - a0) * (float)i / 40.0f) * 0.0174533f;
        Pt p = {cx + rx * cosf(a), cy + ry * sinf(a)};
        if (seg_dist(x, y, prev, p) <= r) return 1;
        prev = p;
    }
    return 0;
}

static int poly_hit(float x, float y, const Pt* p, int n, float r) {
    for (int i = 0; i + 1 < n; ++i)
        if (seg_dist(x, y, p[i], p[i + 1]) <= r) return 1;
    return 0;
}

static int letter_hit(char ch, float x, float y, float r) {
    static const Pt n_[] = {{2.4f, 16.4f}, {2.4f, 1.6f}, {10.6f, 16.4f}, {10.6f, 1.6f}};
    static const Pt a_[] = {{1.9f, 16.4f}, {6.5f, 1.6f}, {11.1f, 16.4f}}, a_bar[] = {{3.8f, 11.4f}, {9.2f, 11.4f}};
    static const Pt t_[] = {{1.8f, 1.6f}, {11.2f, 1.6f}}, t_stem[] = {{6.5f, 1.6f}, {6.5f, 16.4f}};
    static const Pt i_[] = {{2.4f, 1.6f}, {2.4f, 16.4f}};
    static const Pt v_[] = {{1.9f, 1.6f}, {6.5f, 16.4f}, {11.1f, 1.6f}};
    static const Pt e_[] = {{10.6f, 1.6f}, {2.4f, 1.6f}, {2.4f, 16.4f}, {10.6f, 16.4f}}, e_bar[] = {{2.4f, 9.0f}, {9.4f, 9.0f}};
    static const Pt u_[] = {{2.4f, 1.6f}, {2.4f, 11.6f}, {3.1f, 14.6f}, {4.8f, 16.1f}, {6.5f, 16.4f},
                            {8.2f, 16.1f}, {9.9f, 14.6f}, {10.6f, 11.6f}, {10.6f, 1.6f}};
    static const Pt l_[] = {{2.4f, 1.6f}, {2.4f, 16.4f}, {10.2f, 16.4f}};
    static const Pt k_[] = {{2.4f, 1.6f}, {2.4f, 16.4f}}, k_arm[] = {{10.6f, 1.6f}, {2.6f, 10.4f}}, k_leg[] = {{5.4f, 7.8f}, {10.8f, 16.4f}};
    static const Pt p_[] = {{2.4f, 16.4f}, {2.4f, 1.6f}, {7.2f, 1.6f}, {9.5f, 2.4f}, {10.6f, 4.4f},
                            {10.6f, 6.0f}, {9.5f, 8.0f}, {7.2f, 8.8f}, {2.4f, 8.8f}};
    static const Pt d_[] = {{2.4f, 1.6f}, {2.4f, 16.4f}, {6.0f, 16.4f}, {8.8f, 15.4f}, {10.4f, 13.0f},
                            {10.8f, 9.0f}, {10.4f, 5.0f}, {8.8f, 2.6f}, {6.0f, 1.6f}, {2.4f, 1.6f}};
    static const Pt g_bar[] = {{7.4f, 10.0f}, {11.0f, 10.0f}, {11.0f, 14.2f}};
    static const Pt h_l[] = {{2.4f, 1.6f}, {2.4f, 16.4f}}, h_r[] = {{10.6f, 1.6f}, {10.6f, 16.4f}}, h_bar[] = {{2.4f, 9.0f}, {10.6f, 9.0f}};
    static const Pt r_leg[] = {{6.4f, 8.8f}, {10.8f, 16.4f}};
    static const Pt b_top[] = {{2.4f, 16.4f}, {2.4f, 1.6f}, {7.0f, 1.6f}, {9.2f, 2.3f}, {10.2f, 4.0f},
                               {10.2f, 5.8f}, {9.2f, 7.6f}, {7.0f, 8.6f}, {2.4f, 8.6f}};
    static const Pt b_low[] = {{7.0f, 8.6f}, {9.6f, 9.4f}, {10.8f, 11.4f}, {10.8f, 13.6f}, {9.6f, 15.6f}, {7.2f, 16.4f}, {2.4f, 16.4f}};
    static const Pt s_[] = {{10.4f, 3.6f}, {9.0f, 2.0f}, {6.5f, 1.6f}, {4.0f, 2.0f}, {2.6f, 3.6f},
                            {2.6f, 5.8f}, {4.0f, 7.6f}, {6.5f, 8.8f}, {9.0f, 10.0f}, {10.6f, 11.8f},
                            {10.6f, 14.2f}, {9.0f, 15.9f}, {6.5f, 16.4f}, {4.0f, 16.0f}, {2.4f, 14.4f}};
    static const Pt y_[] = {{1.9f, 1.6f}, {6.5f, 9.4f}, {11.1f, 1.6f}}, y_stem[] = {{6.5f, 9.4f}, {6.5f, 16.4f}};
    static const Pt x_a[] = {{2.0f, 1.6f}, {11.0f, 16.4f}}, x_b[] = {{11.0f, 1.6f}, {2.0f, 16.4f}};
    static const Pt m_[] = {{2.4f, 16.4f}, {2.4f, 1.6f}, {7.0f, 12.4f}, {11.6f, 1.6f}, {11.6f, 16.4f}};
    switch (ch) {
    case 'N': return poly_hit(x, y, n_, 4, r);
    case 'A': return poly_hit(x, y, a_, 3, r) || poly_hit(x, y, a_bar, 2, r);
    case 'T': return poly_hit(x, y, t_, 2, r) || poly_hit(x, y, t_stem, 2, r);
    case 'I': return poly_hit(x, y, i_, 2, r);
    case 'V': return poly_hit(x, y, v_, 3, r);
    case 'E': return poly_hit(x, y, e_, 4, r) || poly_hit(x, y, e_bar, 2, r);
    case 'F': return poly_hit(x, y, e_, 3, r) || poly_hit(x, y, e_bar, 2, r); /* DEC-105: OFF */
    case 'U': return poly_hit(x, y, u_, 9, r);
    case 'L': return poly_hit(x, y, l_, 3, r);
    case 'K': return poly_hit(x, y, k_, 2, r) || poly_hit(x, y, k_arm, 2, r) || poly_hit(x, y, k_leg, 2, r);
    case 'O': return arc_hit(x, y, 6.5f, 9.0f, 4.3f, 7.4f, 0.0f, 360.0f, r);
    case 'P': return poly_hit(x, y, p_, 9, r);
    case 'D': return poly_hit(x, y, d_, 10, r);
    case 'C': return arc_hit(x, y, 6.8f, 9.0f, 4.4f, 7.4f, -45.0f, -315.0f, r);
    case 'G': return arc_hit(x, y, 6.6f, 9.0f, 4.4f, 7.4f, -50.0f, -340.0f, r) || poly_hit(x, y, g_bar, 3, r);
    case 'H': return poly_hit(x, y, h_l, 2, r) || poly_hit(x, y, h_r, 2, r) || poly_hit(x, y, h_bar, 2, r);
    case 'R': return poly_hit(x, y, p_, 9, r) || poly_hit(x, y, r_leg, 2, r);
    case 'B': return poly_hit(x, y, b_top, 9, r) || poly_hit(x, y, b_low, 7, r);
    case 'S': return poly_hit(x, y, s_, 15, r);
    case 'Y': return poly_hit(x, y, y_, 3, r) || poly_hit(x, y, y_stem, 2, r);
    case 'X': return poly_hit(x, y, x_a, 2, r) || poly_hit(x, y, x_b, 2, r);
    case 'M': return poly_hit(x, y, m_, 5, r);
    default: return 0;
    }
}

static int drawn_hit(char ch, float x, float y, int label, float r) {
    if (label) { /* label size: 21 / 18 larger, the label font's thinner stroke */
        const float k = 18.0f / 21.0f;
        return letter_hit(ch, x * k, y * k, 1.25f);
    }
    if (ch >= 'A' && ch <= 'Z') return letter_hit(ch, x, y, r);
    static const Pt one[] = {{6.5f, 1.6f}, {6.5f, 16.4f}}, one_flag[] = {{6.5f, 1.6f}, {2.6f, 4.6f}};
    static const Pt two[] = {{2.2f, 5.0f}, {3.4f, 2.6f}, {6.4f, 1.4f}, {9.4f, 1.8f}, {11.3f, 3.6f},
                             {11.4f, 6.2f}, {9.6f, 8.8f}, {2.3f, 16.3f}, {12.0f, 16.3f}};
    static const Pt seven[] = {{2.0f, 1.7f}, {11.8f, 1.7f}, {10.8f, 4.5f}, {6.4f, 16.4f}};
    static const Pt cross_a[] = {{2.4f, 6.4f}, {9.6f, 13.6f}}, cross_b[] = {{9.6f, 6.4f}, {2.4f, 13.6f}};
    const Pt* lines[2] = {NULL, NULL};
    int n[2] = {0, 0};
    switch (ch) {
    /* DEC-193: 0, 3, 4, 5, 6, 9 for the games that lack one of them */
    case '0': return arc_hit(x, y, 7.0f, 9.0f, 4.7f, 7.4f, 0.0f, 360.0f, r);
    case '6': return arc_hit(x, y, 7.0f, 11.8f, 4.6f, 4.6f, 0.0f, 360.0f, r) || arc_hit(x, y, 9.4f, 11.0f, 7.0f, 9.6f, 180.0f, 262.0f, r);
    case '9': return arc_hit(x, y, 7.0f, 6.2f, 4.6f, 4.6f, 0.0f, 360.0f, r) || arc_hit(x, y, 4.6f, 7.0f, 7.0f, 9.6f, 0.0f, 82.0f, r);
    case '3': return arc_hit(x, y, 6.2f, 5.2f, 4.2f, 3.6f, -160.0f, 90.0f, r) || arc_hit(x, y, 6.2f, 12.6f, 4.8f, 3.9f, -90.0f, 160.0f, r);
    case '4': {
        static const Pt four[] = {{9.4f, 16.4f}, {9.4f, 1.6f}, {1.9f, 12.0f}, {12.2f, 12.0f}};
        return poly_hit(x, y, four, 4, r);
    }
    case '5': {
        static const Pt five[] = {{11.0f, 1.6f}, {4.0f, 1.6f}, {3.0f, 8.2f}};
        return poly_hit(x, y, five, 3, r) || arc_hit(x, y, 6.4f, 11.6f, 4.8f, 4.8f, -130.0f, 145.0f, r);
    }
    case '1': lines[0] = one; n[0] = 2; lines[1] = one_flag; n[1] = 2; break;
    case '2': lines[0] = two; n[0] = 9; break;
    case '7': lines[0] = seven; n[0] = 4; break;
    case 'x': lines[0] = cross_a; n[0] = 2; lines[1] = cross_b; n[1] = 2; break;
    case '8': {
        /* two rings: 3.9 x 3.4 around (6.9, 5), 4.9 x 3.9 around (6.9, 12.6) */
        static const float ring[2][4] = {{6.9f, 5.0f, 3.9f, 3.4f}, {6.9f, 12.6f, 4.9f, 3.9f}};
        for (int k = 0; k < 2; ++k) {
            Pt prev = {ring[k][0] + ring[k][2], ring[k][1]};
            for (int i = 1; i <= 40; ++i) {
                float a = 6.2831853f * (float)i / 40.0f;
                Pt p = {ring[k][0] + ring[k][2] * cosf(a), ring[k][1] + ring[k][3] * sinf(a)};
                if (seg_dist(x, y, prev, p) <= r) return 1;
                prev = p;
            }
        }
        return 0;
    }
    case ':': return hypotf(x - 3.0f, y - 6.5f) <= 2.2f || hypotf(x - 3.0f, y - 14.5f) <= 2.2f;
    case '%': { /* DEC-158: two small rings and a slash, thinner stroke */
        const Pt slash[] = {{11.0f, 1.6f}, {2.0f, 16.4f}};
        return fabsf(hypotf((x - 3.6f) / 2.2f, (y - 4.6f) / 3.0f) - 1.0f) * 2.4f <= 1.2f ||
               fabsf(hypotf((x - 9.4f) / 2.2f, (y - 13.4f) / 3.0f) - 1.0f) * 2.4f <= 1.2f || seg_dist(x, y, slash[0], slash[1]) <= 1.3f;
    }
    case '!': { /* DEC-178 */
        const Pt bar[] = {{3.0f, 2.0f}, {3.0f, 10.6f}};
        return seg_dist(x, y, bar[0], bar[1]) <= r || hypotf(x - 3.0f, y - 15.4f) <= 2.0f;
    }
    case ' ': return 0;
    default: return 0;
    }
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i + 1 < n[k]; ++i)
            if (seg_dist(x, y, lines[k][i], lines[k][i + 1]) <= r) return 1;
    return 0;
}

static int drawn(char ch, int x, int y, int label) {
    int hits = 0;
    for (int sy = 0; sy < 4; ++sy)
        for (int sx = 0; sx < 4; ++sx)
            hits += drawn_hit(ch, (float)x + ((float)sx + 0.5f) / 4.0f, (float)y + ((float)sy + 0.5f) / 4.0f, label, 1.8f);
    return (hits * 15 + 8) / 16;
}

static int glyph_at(Ps2Ctx* c, uint32_t base, const Glyph* g, int x, int y) {
    if (x < 0 || x >= g->x1 - g->x0 || y < 0 || y >= g->h) return 0;
    if (g->op == G_DRAWN || g->op == G_DRAWN_L) return drawn((char)g->tex, x, y, g->op == G_DRAWN_L);
    if (g->op == G_RU) {
        /* ル = the left stroke of バ (バイブレーション, columns 5..11), a
         * blank column, then レ (レイアウト変更, columns 49..66) narrowed
         * from 18 to 12 columns (area average) */
        const Glyph ha = L(53, 5, 12, G_PLAIN), re = L(18, 49, 67, G_PLAIN);
        if (x < 7) return glyph_at(c, base, &ha, x, y);
        if (x < 8) return 0;
        float a = (float)(x - 8) * 1.5f, b = a + 1.5f, acc = 0;
        for (int k = (int)a; (float)k < b && k < 18; ++k) {
            float lo = a > (float)k ? a : (float)k, hi = b < (float)(k + 1) ? b : (float)(k + 1);
            acc += (float)glyph_at(c, base, &re, k, y) * (hi - lo);
        }
        return (int)(acc / 1.5f + 0.5f);
    }
    Tex t;
    if (!archive_tex(c, base, g->tex, &t)) return 0;
    return (int)px(c, &t, (uint32_t)(g->y0 + y) * t.w + g->x0 + (uint32_t)x);
}

static void blit(Pic* p, int dx, int dy, int v) {
    if (dx >= 0 && dx < PIC_W && dy >= 0 && dy < GLYPH_H && v > p->v[dy][dx]) p->v[dy][dx] = (uint8_t)v;
}

/* Appends one glyph; returns 0 if a source texture is not what was analysed */
static int add_glyph(Ps2Ctx* c, uint32_t base, Pic* p, const Glyph* g) {
    Tex t;
    if (g->op != G_DRAWN && g->op != G_DRAWN_L && g->op != G_RU && (!archive_tex(c, base, g->tex, &t) || g->x1 > t.w || g->y0 + g->h > t.h))
        return 0;
    int gw = g->x1 - g->x0, x0 = p->w ? p->w + 1 : 0;
    p->h = g->h;
    if (g->op == G_SMALL) {
        /* area average to 70 %, bottom aligned (small kana) */
        int sw = (gw * 7 + 5) / 10, sh = (g->h * 7 + 5) / 10;
        for (int y = 0; y < sh; ++y)
            for (int x = 0; x < sw; ++x) {
                int acc = 0, n = 0;
                for (int yy = y * 10 / 7; yy <= ((y + 1) * 10 - 1) / 7 && yy < g->h; ++yy)
                    for (int xx = x * 10 / 7; xx <= ((x + 1) * 10 - 1) / 7 && xx < gw; ++xx) {
                        acc += glyph_at(c, base, g, xx, yy);
                        ++n;
                    }
                blit(p, x0 + x, g->h - 1 - sh + y, n ? (acc + n / 2) / n : 0);
            }
        p->w = x0 + sw;
        return 1;
    }
    for (int y = 0; y < g->h; ++y)
        for (int x = 0; x < gw; ++x) {
            if (g->op == G_NO_HANDAKUTEN && y <= 4 && x >= 14) continue;
            blit(p, x0 + x, y, glyph_at(c, base, g, x, y));
        }
    int w = gw;
    if (g->op == G_DAKUTEN) {
        /* columns 12..16 of ゲ, rows 0..4, after the glyph's top right */
        const Glyph d = GL_DAKUTEN_SRC;
        for (int y = 0; y <= 4; ++y)
            for (int x = 12; x < d.x1 - d.x0; ++x) blit(p, x0 + x + gw - 16, y, glyph_at(c, base, &d, x, y));
        w = gw + 2;
    }
    p->w = x0 + w;
    return 1;
}

static int compose(Ps2Ctx* c, uint32_t base, Pic* p, const Glyph* g, int n) {
    memset(p, 0, sizeof *p);
    p->y0 = 5;
    for (int i = 0; i < n; ++i)
        if (!add_glyph(c, base, p, &g[i]) || p->w > LABEL_MAX_W) return 0;
    return 1;
}

static int compose_value(Ps2Ctx* c, uint32_t base, Pic* p, const char* s) {
    memset(p, 0, sizeof *p);
    for (; *s; ++s) {
        const Glyph* g = value_glyph(*s);
        if (!g || !add_glyph(c, base, p, g) || p->w > PIC_W) return 0;
    }
    if (p->w > VALUE_MAX_W) {
        /* DEC-158: narrowed to VALUE_MAX_W columns (area average) */
        Pic q = *p;
        const float k = (float)q.w / (float)VALUE_MAX_W;
        memset(p->v, 0, sizeof p->v);
        for (int y = 0; y < GLYPH_H; ++y)
            for (int x = 0; x < VALUE_MAX_W; ++x) {
                float a = (float)x * k, b = a + k, acc = 0;
                for (int i = (int)a; (float)i < b && i < q.w; ++i) {
                    float lo = a > (float)i ? a : (float)i, hi = b < (float)(i + 1) ? b : (float)(i + 1);
                    acc += (float)q.v[y][i] * (hi - lo);
                }
                p->v[y][x] = (uint8_t)(acc / k + 0.5f);
            }
        p->w = VALUE_MAX_W;
    }
    return 1;
}

/* rows of the グラフィクス page (DEC-095: フィルター, VSYNC, HDR added;
 * DEC-105: DYNAMIC, the scale lowered while the pace is not kept) */
enum { G_ASPECT, G_FPS, G_FULL, G_SIZE, G_RENDER, G_DYNAMIC, G_FILTER, G_VSYNC, G_HDR, G_API, G_EXIT, G_ROWS };

/* ---- borrowed textures: never shown by this menu; saved, overwritten,
 * put back when the menu is left */

enum {
    /* labels (grey; 224 / 216 wide, レンダラー in a 168-wide value texture) */
    P_GFX,    /* グラフィクス   -> 15 ゲームデータセーブ */
    P_ASPECT, /* 画面タイプ     -> 12 ゲーム難易度 */
    P_FPS,    /* フレームレート -> 13 VS時COM難易度 */
    P_FULL,   /* フルスクリーン -> 21 ボイス・SEボリューム */
    P_SIZE,   /* 画面サイズ     -> 14 VS時対戦時間 */
    P_RENDER, /* レンダリング   -> 23 EXIT of サウンド設定 */
    P_API,    /* レンダラー     -> 28 (168 wide) */
    P_FILTER, /* フィルター     -> 7 セーブ・ロード (options list), DEC-095 */
    P_VSYNC,  /* VSYNC          -> 1 title ゲームオプション (272 wide) */
    P_HDR,    /* HDR            -> 2 title セーブ・ロード (272 wide) */
    P_DYNAMIC, /* DYNAMIC       -> 0 title オプション (272 wide), DEC-105 */
    P_LABELS,
    /* values (168 wide, the bright green palette of 24): two textures per
     * value row of the グラフィクス page, drawn again in turn at each change
     * (a texture reaches the GS when its sprite is made); the オン / オフ
     * rows share one pair, drawn once (オフ, オン) */
    P_VALUE = P_LABELS,
    P_COUNT = P_VALUE + 2 * 7
};
/* value rows with their own pair of textures (index of the pair) */
enum { V_ASPECT, V_FPS, V_SIZE, V_RENDER, V_API, V_FILTER, V_ONOFF, V_COUNT };
/* ---- DEC-129: labels of the US and PAL builds, in their own letters
 *
 * Each letter is cut out of a label of the same archive (the game's font of
 * that language, baseline on row 24), measured by tools/dbz_latin_glyphs.py:
 * texture, columns x0..x1, first row (LATIN_H rows from it), columns left
 * before it. The language is told by the pixels of texture 17 (明度調整 in
 * each language). NULL label: drawn capitals (no such letters). */
typedef struct LatinLetter {
    uint8_t tex, x0, x1, y0, gap;
} LatinLetter;
typedef struct LatinLabel {
    const LatinLetter* l;
    int n;
} LatinLabel;
typedef struct LatinBox {
    uint8_t tex, x0, x1, y0; /* オン / オフ: the whole word of texture 39 / 40 */
} LatinBox;
typedef struct LatinFont {
    const char* lang;
    uint64_t id; /* FNV-1a of the pixels of texture 17 */
    LatinLabel labels[11];
    LatinBox on, off;
} LatinFont;
#define LATIN_H 28
#define LATIN_ROW 2 /* written from row 2: baseline on row 24, as the game's labels */
#define LATIN_ID_TEX 17
#include "dbz_latin_labels.inc"
static const LatinFont* latin; /* US / PAL: the language of the archive; JAP: NULL */

static uint64_t tex_fnv(Ps2Ctx* c, const Tex* t) { return fnv(mem(c, t->data), t->w * t->h / 2); }

static int latin_letter(Ps2Ctx* c, uint32_t base, Pic* p, uint8_t tex, int x0, int x1, int y0, int gap) {
    Tex t;
    if (!archive_tex(c, base, tex, &t) || x1 <= x0 || (uint32_t)x1 > t.w) return 0;
    int at = p->w ? p->w + gap : 0;
    if (at + x1 - x0 > LABEL_MAX_W) return 0;
    for (int y = 0; y < LATIN_H; ++y)
        for (int x = x0; x < x1; ++x)
            if ((uint32_t)(y0 + y) < t.h) blit(p, at + x - x0, y, (int)px(c, &t, (uint32_t)(y0 + y) * t.w + (uint32_t)x));
    p->w = at + x1 - x0;
    return 1;
}

static int compose_latin(Ps2Ctx* c, uint32_t base, Pic* p, const LatinLabel* l) {
    memset(p, 0, sizeof *p);
    p->h = LATIN_H;
    p->y0 = LATIN_ROW;
    for (int i = 0; i < l->n; ++i)
        if (!latin_letter(c, base, p, l->l[i].tex, l->l[i].x0, l->l[i].x1, l->l[i].y0, l->l[i].gap)) return 0;
    return l->n > 0;
}

static int compose_box(Ps2Ctx* c, uint32_t base, Pic* p, const LatinBox* b) {
    memset(p, 0, sizeof *p);
    p->h = LATIN_H;
    p->y0 = LATIN_ROW;
    return latin_letter(c, base, p, b->tex, b->x0, b->x1, b->y0, 0);
}

static const uint8_t donor_tex[P_COUNT] = {15, 12, 13, 21, 14, 23, 28, 7, 1, 2, 0,
                                           /* values: V_ASPECT .. V_ONOFF */
                                           24, 29, 25, 30, 27, 39, 32, 40, 33, 52, 3, 5, 26, 31};
#define VALUE_CLUT_TEX 24
#define LABEL_CLUT_TEX 12
#define VALUE_CX 84 /* values centred on column 84 (the middle of a 168-wide texture) */

static struct {
    Tex t;
    uint8_t pixels[0x1400], clut[0x40]; /* 0x1400: 312 x 32 (US / PAL texture 2) */
    int saved;
} donor[P_COUNT];
static int pics_ok;            /* every picture is in place */
static uint8_t green[0x40];    /* the bright green of 24 (25 .. 31: some darker) */
static int value_buf[V_COUNT]; /* texture of each value pair in use: 0 or 1 */

static void write_pic(Ps2Ctx* c, const Tex* t, const Pic* p, int cx, int y0) {
    memset(mem(c, t->data), 0, t->w * t->h / 2);
    int x0 = cx - p->w / 2;
    for (int y = 0; y < p->h; ++y)
        for (int x = 0; x < p->w; ++x) {
            long q = (long)(y0 + y) * t->w + x0 + x;
            if (x0 + x >= 0 && x0 + x < (int)t->w && y0 + y < (int)t->h) put_px(c, t, (uint32_t)q, p->v[y][x]);
        }
}

static void return_donors(Ps2Ctx* c) {
    for (int i = 0; i < P_COUNT; ++i)
        if (donor[i].saved) {
            memcpy(mem(c, donor[i].t.data), donor[i].pixels, donor[i].t.w * donor[i].t.h / 2);
            memcpy(mem(c, donor[i].t.clut), donor[i].clut, 0x40);
            donor[i].saved = 0;
        }
}

/* text of a value: "4:3", "NATIVE", "1280x800", ... (オン / オフ: NULL) */
static const char* value_text(int row, int v, char* s, size_t n);
static const Glyph on_glyphs[] = {GL_O, GL_N}, off_glyphs[] = {GL_O, GL_FU};

static int value_pic(Ps2Ctx* c, uint32_t base, Pic* p, int row, int v) {
    char s[24];
    const char* text = value_text(row, v, s, sizeof s);
    if (text) return compose_value(c, base, p, text);
    if (latin) return compose_box(c, base, p, v ? &latin->on : &latin->off);
    return v ? compose(c, base, p, on_glyphs, 2) : compose(c, base, p, off_glyphs, 2);
}

static int value_count(int row);

static int borrow_donors(Ps2Ctx* c) {
    uint32_t base = archive(c);
    if (!base) return 0;
    for (int i = 0; i < P_COUNT; ++i) {
        Tex t;
        unsigned need = i < P_LABELS && i != P_API ? 216u : 160u;
        if (!archive_tex(c, base, donor_tex[i], &t) || t.w * t.h / 2 > sizeof donor[i].pixels || t.w < need) return 0;
        if (donor[i].saved && memcmp(&t, &donor[i].t, sizeof t) != 0) return 0;
        /* pixels and palette of their own (palettes made grey or green) */
        for (int j = 0; j < i; ++j) {
            Tex u = {0, 0, 0, 0};
            (void)archive_tex(c, base, donor_tex[j], &u);
            if (u.data == t.data || u.clut == t.clut) return 0;
        }
    }
    if (donor[0].saved) return 1; /* back from 明度調整 / レイアウト変更 */
    latin = NULL;
    if (B->region != DBZ_REGION_JAP) {
        Tex id;
        if (!archive_tex(c, base, LATIN_ID_TEX, &id)) return 0;
        uint64_t h = tex_fnv(c, &id);
        for (size_t i = 0; i < sizeof latin_fonts / sizeof latin_fonts[0] && !latin; ++i)
            if (latin_fonts[i].id == h) latin = &latin_fonts[i];
        if (!latin) return 0; /* a language not measured: the game's menu */
    }
    /* every picture first: the glyph sources (6, 8, 9, 10, 16, 18, 19, 20,
     * 22, 34 .. 37, 53) are not borrowed */
    static Pic pic[P_LABELS];
    static const Glyph full[] = {GL_FU, GL_RU, GL_SU, GL_KU, GL_RI, GL_BAR, GL_N};
    static const Glyph render[] = {GL_RE, GL_N, GL_DA, GL_RI, GL_N, GL_GU};
    static const Glyph api[] = {GL_RE, GL_N, GL_DA, GL_RA, GL_BAR};
    static const Glyph gfx[] = {GL_GU, GL_RA, GL_FU, GL_SMALL_I, GL_KU, GL_SU};
    static const Glyph aspect_[] = {GL_GA, GL_MEN, GL_TA, GL_I, GL_PU};
    static const Glyph fps[] = {GL_FU, GL_RE, GL_BAR, GL_MU, GL_RE, GL_BAR, GL_TO};
    static const Glyph size[] = {GL_GA, GL_MEN, GL_SA, GL_I, GL_ZU};
    static const Glyph filter[] = {GL_FU, GL_SMALL_I, GL_RU, GL_TA, GL_BAR};
    static const Glyph vsync[] = {DL('V', 15), DL('S', 15), DL('Y', 15), DL('N', 15), DL('C', 15)};
    static const Glyph hdr[] = {DL('H', 15), DL('D', 15), DL('R', 15)};
    static const Glyph dynamic[] = {DL('D', 15), DL('Y', 15), DL('N', 15), DL('A', 15), DL('M', 16), DL('I', 7), DL('C', 15)};
    /* DEC-158: レンダリング becomes SCALE ("Scale de résolution"), drawn in every language */
    static const Glyph scale[] = {DL('S', 15), DL('C', 15), DL('A', 15), DL('L', 14), DL('E', 14)};
    (void)render;
    int ok = latin ? 1 : compose(c, base, &pic[P_FULL], full, 7) && compose(c, base, &pic[P_RENDER], scale, 5) &&
             compose(c, base, &pic[P_API], api, 5) && compose(c, base, &pic[P_GFX], gfx, 6) &&
             compose(c, base, &pic[P_ASPECT], aspect_, 5) && compose(c, base, &pic[P_FPS], fps, 7) &&
             compose(c, base, &pic[P_SIZE], size, 5) && compose(c, base, &pic[P_FILTER], filter, 5) &&
             compose(c, base, &pic[P_VSYNC], vsync, 5) && compose(c, base, &pic[P_HDR], hdr, 3) &&
             compose(c, base, &pic[P_DYNAMIC], dynamic, 7);
    /* US / PAL: the labels in the archive's language; drawn capitals where
     * it has no such letters (HDR; VSYNC in German and Italian) */
    for (int i = 0; ok && latin && i < P_LABELS; ++i) {
        if (i == P_RENDER) ok = compose(c, base, &pic[i], scale, 5); /* DEC-158 */
        else if (latin->labels[i].l) ok = compose_latin(c, base, &pic[i], &latin->labels[i]);
        else if (i == P_VSYNC) ok = compose(c, base, &pic[i], vsync, 5);
        else if (i == P_HDR) ok = compose(c, base, &pic[i], hdr, 3);
        else if (i == P_DYNAMIC) ok = compose(c, base, &pic[i], dynamic, 7);
        else ok = 0;
    }
    /* オン / オフ, made before their textures can be borrowed (39 and 40
     * are value textures here) */
    static Pic onoff[2];
    for (int b = 0; ok && b < 2; ++b) ok = value_pic(c, base, &onoff[b], G_FULL, b);
    /* every value can be drawn */
    for (int row = 0; ok && row < G_EXIT; ++row)
        for (int v = 0; ok && v < value_count(row); ++v) {
            Pic p;
            /* DEC-158: SCALE's 78 values (sizes that follow the window):
             * AUTO, OFF and every glyph they use, not each value */
            if (row == G_RENDER && v == 1) ok = compose_value(c, base, &p, "0123456789% x!");
            else if (row != G_RENDER || v == 0 || v == value_count(row) - 1) ok = value_pic(c, base, &p, row, v);
        }
    Tex vclut, lclut;
    if (!ok || !archive_tex(c, base, VALUE_CLUT_TEX, &vclut) || !archive_tex(c, base, LABEL_CLUT_TEX, &lclut)) return 0;
    memcpy(green, mem(c, vclut.clut), 0x40);
    uint8_t grey[0x40];
    memcpy(grey, mem(c, lclut.clut), 0x40);
    for (int i = 0; i < P_COUNT; ++i) {
        Tex t;
        (void)archive_tex(c, base, donor_tex[i], &t);
        donor[i].t = t;
        memcpy(donor[i].pixels, mem(c, t.data), t.w * t.h / 2);
        memcpy(donor[i].clut, mem(c, t.clut), 0x40);
        donor[i].saved = 1;
        if (i < P_LABELS) {
            /* labels: rows 5.. like the game's, centred on column 112 of a
             * 224-wide label (so レンダラー, VSYNC, HDR line up with the
             * others); the label palette for those not from that list */
            /* DEC-197: on the same column as the Japanese page's, the middle of
             * a 224-wide label (a narrower texture: as near as it fits) */
            const int mid = (int)t.w - 1 - pic[i].w / 2 < 112 ? (int)t.w - 1 - pic[i].w / 2 : 112;
            if (latin) write_pic(c, &t, &pic[i], mid, pic[i].y0);
            else write_pic(c, &t, &pic[i], t.w > 216 ? 112 : (int)t.w / 2, 5);
            if (i == P_API || i >= P_FILTER) memcpy(mem(c, t.clut), grey, 0x40);
        } else {
            memset(mem(c, t.data), 0, t.w * t.h / 2);
            memcpy(mem(c, t.clut), green, 0x40);
        }
    }
    /* the shared オフ / オン pair, drawn once */
    for (int b = 0; b < 2; ++b) {
        const Tex* t = &donor[P_VALUE + 2 * V_ONOFF + b].t;
        write_pic(c, t, &onoff[b], VALUE_CX, ((int)t->h - onoff[b].h) / 2);
    }
    return 1;
}

static int value_pair(int row);

/* draws value v of row into the row's other texture and uses it; 0: the
 * texture in use is kept. オン / オフ rows: the drawn texture of v. */
static int draw_value(Ps2Ctx* c, int row, int v) {
    int k = value_pair(row);
    if (k == V_ONOFF) {
        value_buf[k] = v != 0;
        return 1;
    }
    uint32_t base = archive(c);
    Pic p;
    if (k < 0 || !base || !value_pic(c, base, &p, row, v)) return 0;
    int b = value_buf[k] ^ 1;
    const Tex* t = &donor[P_VALUE + 2 * k + b].t;
    write_pic(c, t, &p, VALUE_CX, ((int)t->h - p.h) / 2);
    value_buf[k] = b;
    return 1;
}

/* ---- sprites: the game's item animations (0x20b7e0 .. 0x20bb40) */

enum { A_SHOW, A_ON, A_OFF, A_PICK, A_OTHER, A_LEAVE };

/* position of a sprite: x of the texture's left edge, y of the row (the
 * game's rows are 32 apart from 152; measured on the 640 x 448 picture ⚠) */
static void place(Ps2Ctx* c, int slot, float x, float y) {
    c->fpr[12] = u32f(x);
    c->fpr[13] = u32f(y);
    const int32_t a[1] = {slot};
    call(c, F_SPRITE_SET_POS, 1, a);
}

static void sprite(Ps2Ctx* c, int slot, int entry, int tex, int kind, int second, int fixed, float x, float y) {
    static const int32_t anim[6][2][3] = {
        /* sprite 1: anim, next, next layout; sprite 2 (-2: glow) */
        [A_SHOW] = {{0x4c, 3, 0x4d}, {-2, 0, 0}},  [A_ON] = {{0x51, 3, 0x4f}, {0x52, 3, 0x50}},
        [A_OFF] = {{0x53, 3, 0x4d}, {0x54, -1, 0}}, [A_PICK] = {{0x55, -1, 0}, {0x56, -1, 0}},
        [A_OTHER] = {{0x4e, -1, 0}, {-2, 0, 0}},    [A_LEAVE] = {{0x53, 4, 0x4e}, {0x54, -1, 0}},
    };
    if (anim[kind][second][0] == -2) {
        const int32_t a[1] = {slot};
        call(c, F_SPRITE_GLOW, 1, a);
    } else {
        const int32_t a[7] = {slot, LAYOUT, entry, anim[kind][second][0], tex, anim[kind][second][1], anim[kind][second][2]};
        call(c, F_SPRITE_ANIM, 7, a);
    }
    if (fixed) place(c, slot, x, y);
}

/* list rows 32 apart from 152 (the game's); the グラフィクス page has
 * eleven, 22 apart from 106 (DEC-095, DEC-105; the description box starts
 * at about 355, measured on the 640 x 448 picture ⚠) */
#define ROW_Y(r) (page ? 106.0f + 22.0f * (float)(r) : 152.0f + 32.0f * (float)(r))
#define LIST_X 207.0f /* 224-wide label centred on 320 */
#define LABEL_X 120.0f
#define VALUE_X 330.0f
#define VALUE_SLOT 27 /* sprites of the values: 27 + row (after the rows' 5 .. 26; the layer has 67) */


static int page; /* 0: the 画面設定 list, 1: グラフィクス */
static int fade; /* frames left before the other page appears */
static int gcur; /* cursor of the グラフィクス page */
static DbzSettings set;

static int page_rows(void) { return page ? G_ROWS : ROWS; }
static int exit_row(void) { return page ? G_EXIT : ROW_EXIT; }

static int row_tex(int row) {
    static const uint8_t label[G_EXIT] = {P_ASPECT, P_FPS, P_FULL, P_SIZE, P_RENDER, P_DYNAMIC, P_FILTER, P_VSYNC, P_HDR, P_API};
    if (row == exit_row()) return TEX_EXIT;
    if (page == 0) return row == 0 ? 0x11 : row == 1 ? 0x12 : donor_tex[P_GFX];
    return donor_tex[label[row]];
}

/* renderers offered: Direct3D 11 on Windows only */
static int renderer_offered(int r) {
#ifdef _WIN32
    return r >= 0 && r < DBZ_RENDERER_COUNT;
#else
    return r >= 0 && r < DBZ_RENDERER_COUNT && r != 3;
#endif
}

static int value_count(int row) {
    static const int n[G_EXIT] = {DBZ_ASPECT_COUNT, 2, 2, DBZ_SIZE_COUNT, DBZ_SCALE_COUNT, 2, DBZ_FILTER_COUNT, 2, 2, DBZ_RENDERER_COUNT};
    return row >= 0 && row < G_EXIT ? n[row] : 0;
}

/* the pair of value textures of a row (V_*), -1 for EXIT */
static int value_pair(int row) {
    static const int8_t k[G_EXIT] = {V_ASPECT, V_FPS, V_ONOFF, V_SIZE, V_RENDER, V_ONOFF, V_FILTER, V_ONOFF, V_ONOFF, V_API};
    return row >= 0 && row < G_EXIT ? k[row] : -1;
}

static const char* value_text(int row, int v, char* s, size_t n) {
    static const char* const aspects[DBZ_ASPECT_COUNT] = {"4:3", "16:9", "16:10"};
    static const char* const renderers[DBZ_RENDERER_COUNT] = {"AUTO", "VULKAN", "OPENGL", "D3D11", "CPU"};
    static const char* const filters[DBZ_FILTER_COUNT] = {"NEAREST", "BILINEAR", "SHARP"};
    switch (row) {
    case G_ASPECT: return aspects[v];
    case G_FPS: /* PAL at 50 Hz: 50 pictures per second, 25 (DEC-129); PAL 60 Hz as the others (DEC-130) */
        if (have_host ? set.pal50 : B && B->region == DBZ_REGION_PAL && !pal60) return v ? "25" : "50";
        return v ? "30" : "60";
    case G_FULL:
    case G_DYNAMIC:
    case G_VSYNC:
    case G_HDR: return NULL;
    case G_SIZE: snprintf(s, n, "%dx%d", dbz_window_sizes[v][0], dbz_window_sizes[v][1]); return s;
    case G_RENDER: { /* DEC-158: AUTO, 25 % .. 400 %, OFF; with the size drawn */
        if (v == DBZ_SCALE_COUNT - 1) return "OFF";
        const int pct = v ? 25 + 5 * (v - 1) : 0;
        int w = 0, h = 0;
        if (have_host && host.render_size) host.render_size(host.user, pct, &w, &h);
        int k = pct ? snprintf(s, n, "%d%%", pct) : snprintf(s, n, "AUTO");
        if (w > 0 && h > 0 && k > 0 && (size_t)k < n) k += snprintf(s + k, n - (size_t)k, " %dx%d", w, h);
        /* DEC-178: more than this machine's profile: the player is warned, the choice kept */
        if (pct && have_host && host.over_profile && host.over_profile(host.user, pct) && k > 0 && (size_t)k < n)
            snprintf(s + k, n - (size_t)k, " !");
        return s;
    }
    case G_FILTER: return filters[v];
    default: { /* DEC-174: AUTO with the one it found */
        const int used = v == 0 && have_host && host.renderer_used ? host.renderer_used(host.user) : 0;
        if (used <= 0 || used >= DBZ_RENDERER_COUNT) return renderers[v];
        snprintf(s, n, "AUTO %s", renderers[used]);
        return s;
    }
    }
}

/* 画面サイズ: sizes larger than the desktop are not offered (unknown
 * desktop: all of them) */
static int size_offered(int v) {
    return v >= 0 && v < DBZ_SIZE_COUNT && (set.max_w <= 0 || dbz_window_sizes[v][0] <= set.max_w) &&
           (set.max_h <= 0 || dbz_window_sizes[v][1] <= set.max_h);
}

/* the setting a row shows, as an index of its values */
static int value_of(int row) {
    switch (row) {
    case G_ASPECT: return set.aspect >= 0 && set.aspect < DBZ_ASPECT_COUNT ? set.aspect : 0;
    case G_FPS: return set.fps30 != 0;
    case G_FULL: return set.fullscreen != 0;
    case G_SIZE: return set.size >= 0 && set.size < DBZ_SIZE_COUNT ? set.size : 2;
    case G_RENDER: /* DEC-158 */
        if (set.scale == DBZ_SCALE_OFF) return DBZ_SCALE_COUNT - 1;
        return set.res_pct >= 25 && set.res_pct <= 400 && set.res_pct % 5 == 0 ? (set.res_pct - 25) / 5 + 1 : 0;
    case G_DYNAMIC: return set.dynamic != 0;
    case G_FILTER: return set.filter >= 0 && set.filter < DBZ_FILTER_COUNT ? set.filter : 0;
    case G_VSYNC: return set.vsync != 0;
    case G_HDR: return set.hdr != 0;
    default: return renderer_offered(set.renderer) ? set.renderer : 0;
    }
}

static int value_tex(int row) {
    int k = value_pair(row);
    return donor_tex[P_VALUE + 2 * k + (k == V_ONOFF ? value_of(row) : value_buf[k])];
}

/* the two sprites of a row, and on the グラフィクス page its value */
static void row_anim(Ps2Ctx* c, int row, int kind) {
    int ex = exit_row();
    int entry = 0x71 + (row < 2 ? row : 2);
    int fixed = page == 1 || row == ex;
    float x = page == 1 && row != ex ? LABEL_X : LIST_X;
    for (int s = 0; s < 2; ++s) sprite(c, 2 * row + 5 + s, entry, row_tex(row), kind, s, fixed, x, ROW_Y(row));
    if (page == 1 && row != ex) sprite(c, VALUE_SLOT + row, entry, value_tex(row), kind == A_PICK ? A_OTHER : kind, 0, 1, VALUE_X, ROW_Y(row));
}

static void sound(Ps2Ctx* c, int se) {
    c->fpr[12] = rd32(c, SE_VOLUME);
    const int32_t a[2] = {0, 0};
    call(c, F_SE_PREPARE, 2, a);
    const int32_t b[4] = {0, 0, se, 0};
    call(c, F_SE_PLAY, 4, b);
}

static void help(Ps2Ctx* c, int text) {
    const int32_t a[2] = {(int32_t)rd32(c, S_HELP), text};
    call(c, F_HELP_TEXT, 2, a);
}

/* the game's texts 0x12, 0x13 (rows 0, 1) and 9 (back to the options); none
 * for グラフィクス and its page (no picture of such a text) */
static void list_help(Ps2Ctx* c, int row) { help(c, row < 2 ? 0x12 + row : row == ROW_EXIT ? 9 : -1); }

static void show_page(Ps2Ctx* c, int p) {
    page = p;
    int cur = p == 0 ? ROW_GFX : gcur;
    for (int r = 0; r < page_rows(); ++r) row_anim(c, r, r == cur ? A_ON : A_SHOW);
    if (p == 0) list_help(c, cur);
}

static void hide_page(Ps2Ctx* c, int cur) {
    for (int r = 0; r < page_rows(); ++r) row_anim(c, r, r == cur ? A_PICK : A_OTHER);
}

/* ---- overridden task functions */

static void screen_setup(Ps2Ctx* c) {
    uint32_t task = (uint32_t)c->gpr[4][0];
    int cur = (int)rd32(c, S_CURSOR);
    if (cur >= 2) wr32(c, S_CURSOR, 2); /* the game's setup knows three rows */
    orig[O_SETUP](c);
    wr32(c, S_CURSOR, (uint32_t)cur);
    if (rd32(c, task + 0x1c) != F_SCREEN_MENU) return; /* still loading */
    page = 0;
    fade = 0;
    pics_ok = borrow_donors(c);
    if (!pics_ok) {
        return_donors(c);
        fprintf(stderr, "dbz graft: label archive not as analysed, menu left as the game's\n");
        return;
    }
    row_anim(c, ROW_GFX, cur == ROW_GFX ? A_ON : A_SHOW);
    row_anim(c, ROW_EXIT, cur == ROW_EXIT ? A_ON : A_SHOW);
    if (cur >= 2) list_help(c, cur);
}

static void apply(void) {
    if (have_host) host.set(host.user, &set);
    else aspect = set.aspect;
}

/* next (dir 1) or previous (-1) value of a row, in the settings; returns it */
static int step_value(int row, int dir) {
    int n = value_count(row), v = value_of(row), tries = 0;
    do v = (v + dir + n) % n;
    while (++tries < n && ((row == G_API && !renderer_offered(v)) || (row == G_SIZE && !size_offered(v))));
    switch (row) {
    case G_ASPECT: set.aspect = v; break;
    case G_FPS: set.fps30 = v; break;
    case G_FULL: set.fullscreen = v; break;
    case G_SIZE: set.size = v; break;
    case G_RENDER: /* DEC-158: AUTO, 25 % .. 400 %, OFF (DEC-105) */
        set.scale = v == DBZ_SCALE_COUNT - 1 ? DBZ_SCALE_OFF : 0;
        if (v < DBZ_SCALE_COUNT - 1) set.res_pct = v ? 25 + 5 * (v - 1) : 0;
        break;
    case G_DYNAMIC: set.dynamic = v; break;
    case G_FILTER: set.filter = v; break;
    case G_VSYNC: set.vsync = v; break;
    case G_HDR: set.hdr = v; break;
    default: set.renderer = v; break; /* used from the next start */
    }
    return v;
}

static void graphics_page(Ps2Ctx* c, unsigned edge, unsigned rep) {
    if ((edge & BTN_BACK) || ((edge & BTN_OK) && gcur == G_EXIT)) {
        hide_page(c, gcur);
        sound(c, 5);
        fade = 20;
        return;
    }
    int step = (rep & BTN_DOWN) ? 1 : (rep & BTN_UP) ? G_ROWS - 1 : 0;
    if (step) {
        row_anim(c, gcur, A_OFF);
        gcur = (gcur + step) % G_ROWS;
        row_anim(c, gcur, A_ON);
        sound(c, 2);
        return;
    }
    int dir = (rep & BTN_RIGHT) ? 1 : (rep & BTN_LEFT) ? -1 : 0;
    if (!dir || gcur == G_EXIT) return;
    const int v = step_value(gcur, dir);
    (void)draw_value(c, gcur, v);
    sprite(c, VALUE_SLOT + gcur, 0x71 + (gcur < 2 ? gcur : 2), value_tex(gcur), A_ON, 0, 1, VALUE_X, ROW_Y(gcur));
    sound(c, 2);
    apply();
    if (gcur == G_ASPECT || gcur == G_FULL || gcur == G_SIZE || gcur == G_DYNAMIC) {
        /* DEC-158: the size shown by SCALE follows the new picture size */
        (void)draw_value(c, G_RENDER, value_of(G_RENDER));
        sprite(c, VALUE_SLOT + G_RENDER, 0x71 + 2, value_tex(G_RENDER), A_SHOW, 0, 1, VALUE_X, ROW_Y(G_RENDER));
    }
}

static void screen_menu(Ps2Ctx* c) {
    if (!pics_ok) {
        orig[O_MENU](c);
        return;
    }
    if (fade) {
        /* the previous page fades out (the game's own animation), then the
         * other one appears */
        if (--fade == 0) show_page(c, page ^ 1);
        return;
    }
    uint32_t task = (uint32_t)c->gpr[4][0];
    unsigned edge = (rd16(c, PAD_EDGE_A) | rd16(c, PAD_EDGE_B)) & 0xffffu;
    unsigned rep = (rd16(c, PAD_REP_A) | rd16(c, PAD_REP_B) | rd16(c, PAD_REP_C) | rd16(c, PAD_REP_D)) & 0xffffu;
    if (page == 1) {
        graphics_page(c, edge, rep);
        return;
    }
    int cur = (int)rd32(c, S_CURSOR);
    if (cur < 0 || cur >= ROWS) cur = 0;
    if ((edge & BTN_BACK) || ((edge & BTN_OK) && cur == ROW_EXIT)) {
        const int32_t a[1] = {4};
        call(c, F_TITLE_OUT, 1, a);
        for (int r = 0; r < ROWS; ++r) row_anim(c, r, r == cur ? A_LEAVE : A_OTHER);
        sound(c, 5);
        help(c, -1);
        return_donors(c);
        wr32(c, task + 0x1c, F_OPTIONS_BACK);
        return;
    }
    if (edge & BTN_OK) {
        if (cur == ROW_GFX) {
            /* the グラフィクス page, on the same screen (title 画面設定 kept) */
            if (have_host) host.get(host.user, &set);
            for (int r = 0; r < G_EXIT; ++r) (void)draw_value(c, r, value_of(r));
            gcur = 0;
            hide_page(c, cur);
            sound(c, 3);
            help(c, -1);
            fade = 20;
            return;
        }
        const int32_t a[1] = {4};
        call(c, F_TITLE_OUT, 1, a);
        for (int r = 0; r < ROWS; ++r) row_anim(c, r, r == cur ? A_PICK : A_OTHER);
        sound(c, 3);
        help(c, -2);
        wr32(c, S_HELP, 0);
        wr32(c, task + 0x1c, cur == 1 ? F_LAYOUT : F_BRIGHTNESS);
        return;
    }
    int step = (rep & BTN_DOWN) ? 1 : (rep & BTN_UP) ? ROWS - 1 : 0;
    if (!step) return;
    row_anim(c, cur, A_OFF);
    cur = (cur + step) % ROWS;
    wr32(c, S_CURSOR, (uint32_t)cur);
    row_anim(c, cur, A_ON);
    sound(c, 2);
    list_help(c, cur);
}

/* ---- the title menu's EXIT entry (DEC-097)
 *
 * The title task (# TITLE #) lists ニューゲーム and ロードゲーム; the game
 * has a third entry, コンティニュー, shown only when it comes back to the
 * title from a game (item count 3, set at 0x21fd58). When the count is 2,
 * the setup task (0x21fe90) is given 3 before it creates the entries' sprites,
 * and the textures of that entry and of its description (the archives of
 * 0x5ea464 and 0x5ea46c, texture 2: コンティニュー, メインメニューに戻ります。)
 * are redrawn as EXIT / EXIT THE GAME; their original pixels come back as
 * soon as the game shows its own third entry. Circle on EXIT closes the
 * game like the window's close button (the card is written as the game
 * saves, nothing is pending). */
/* DEC-209: the title's code has the same instructions in the three editions,
 * its data and file the same layout. Addresses in the comments: JAP. */
typedef struct TitleAt {
    uint32_t setup, menu, moved, item_disp, item_ctrl; /* task functions */
    uint32_t obj_create, obj_offset;
    uint32_t data;  /* the title's pointers, from that of its file */
    uint32_t names; /* "# DISP #", then "# CTRL #" */
} TitleAt;
static const TitleAt title_at[3] = { /* as builds[] */
    {0x0021fe90u, 0x00220480u, 0x00221470u, 0x00222040u, 0x00221e20u, 0x001535d0u, 0x00155200u, 0x005ea454u, 0x0035d700u},
    {0x0021fde0u, 0x002203d0u, 0x002213c0u, 0x00221f90u, 0x00221d70u, 0x001534e0u, 0x00155110u, 0x005e8854u, 0x0035bc00u},
    {0x00221ec0u, 0x002224b0u, 0x002234a0u, 0x00224080u, 0x00223e60u, 0x00153780u, 0x001553b0u, 0x005ec4d4u, 0x0035f760u},
};
#define TITLE_AT (title_at[B - builds])
#define F_TITLE_SETUP (TITLE_AT.setup) /* creates the title's sprites, then the menu */
#define F_TITLE_MENU (TITLE_AT.menu)   /* the title menu */
#define T_TIMER 0x38u             /* task + 0x38: frames before the setup */
#define T_CURSOR 0x3cu
#define T_COUNT 0x40u
#define TITLE_ITEMS (TITLE_AT.data + 0x10u)   /* #AMT of the entries (11 textures) */
#define TITLE_HELP (TITLE_AT.data + 0x18u)    /* #AMT of the descriptions (5 textures) */
#define EXIT_ITEM 2

#define PATCH_MAX 0x2800u /* 8 bits, 24 lines of up to 424 pixels */
typedef struct Patch {
    unsigned count, tex, w; /* w 0: any width, it follows the language */
    float cap, r; /* capital height, stroke radius (pixels) */
    uint8_t orig[PATCH_MAX];
    int saved;
} Patch;
static Patch patches[2] = {
    {11, EXIT_ITEM, 144, 15.0f, 1.2f, {0}, 0}, /* the entry */
    {5, EXIT_ITEM, 0, 13.0f, 1.05f, {0}, 0},   /* its description */
};
/* DEC-209: {entry, description} in the game's language: the five of the
 * PAL edition in its order, then Japanese (1 and 2: the signs of "end",
 * 3 to 5: "game"). The Latin entries have no letter below the line: the
 * fourth entry's picture is only 20 lines high. */
static const char* const exit_words[6][2] = {
    {"Exit", "Exit the game"},   {"Quitter", "Quitter le jeu"},    {"Beenden", "Spiel beenden"},
    {"Esci", "Esci dal gioco"},  {"Salir", "Salir del juego"},     {"\001\002", "\003\004\005\001\002"},
};
static const char* exit_word(Ps2Ctx* c, int i) {
    if (B->region == DBZ_REGION_JAP) return exit_words[5][i];
    /* the language shown: the width of the first description is its own */
    static const uint16_t width[5] = {360, 400, 440, 456, 472};
    const uint32_t at = rd32(c, TITLE_HELP), e = at < PS2_RAM_SIZE - 0x100u ? at + rd32(c, at + 0x20) : 0;
    for (int l = 1; l < 5 && e && e < PS2_RAM_SIZE - 0x40u; ++l)
        if (rd16(c, e + 0x10) == width[l]) return exit_words[l][i];
    return exit_words[0][i];
}
static int title_exit; /* the title shows EXIT */
static void (*host_quit)(void* user);
static void* host_quit_user;

/* the archive whose address is at list; its texture of 4 or 8 bits (one
 * description of the PAL edition in German) */
static uint32_t patch_list(int i) { return i ? TITLE_HELP : TITLE_ITEMS; }
typedef struct TitleTex {
    Tex t;
    int bits;
    uint32_t size;
} TitleTex;
static int patch_tex(Ps2Ctx* c, int i, TitleTex* o) {
    const Patch* p = &patches[i];
    Tex* t = &o->t;
    uint32_t base = rd32(c, patch_list(i));
    if (base >= PS2_RAM_SIZE - 0x100u || memcmp(mem(c, base), "#AMT", 4) != 0 || rd32(c, base + 0x10) != p->count) return 0;
    uint32_t e = base + rd32(c, base + 0x20 + 4 * p->tex);
    if (e >= PS2_RAM_SIZE - 0x40u) return 0;
    const uint32_t psm = rd32(c, e + 8), pal = rd32(c, e + 0x28);
    if (!(psm == 0x14 && pal == 0x40) && !(psm == 0x13 && pal == 0x400 && !p->w)) return 0;
    o->bits = psm == 0x14 ? 4 : 8;
    t->w = rd16(c, e + 0x10);
    t->h = rd16(c, e + 0x12);
    t->data = base + rd32(c, e + 0x14) + 0x20u;
    t->clut = base + rd32(c, e + 0x24) + 0x20u;
    o->size = t->w * t->h * (uint32_t)o->bits / 8u;
    return (!p->w || t->w == p->w) && t->w >= 64 && t->h == 24 && rd32(c, e + 0x18) == o->size && o->size <= PATCH_MAX &&
           t->data < PS2_RAM_SIZE - o->size && t->clut < PS2_RAM_SIZE - pal;
}

/* DEC-209: the small letters and the few Japanese signs of the title menu,
 * in the same 18-row box as letter_hit (capitals from 1.6 to 16.4, small
 * letters from 6.6), round-ended strokes as the menu's own font. Original
 * drawing. */
static float letter_w(char ch) {
    switch (ch) {
    case 1: case 2: case 3: case 4: case 5: return 17.0f;
    case ' ': return 6.0f;
    case 'I': case 'i': case 'l': return 4.8f;
    case 'j': return 6.0f;
    case 'r': case 't': return 9.0f;
    case 's': case 'c': case 'x': return 11.4f;
    case 'a': return 12.0f;
    case 'm': return 18.0f;
    case 'Q': return 13.8f;
    default: return 12.8f;
    }
}
static int title_letter(char ch, float x, float y, float r) {
#define P_(a) poly_hit(x, y, a, (int)(sizeof a / sizeof a[0]), r)
#define BOWL(cx) arc_hit(x, y, cx, 11.5f, 4.2f, 4.9f, 0.0f, 360.0f, r)
#define ARCH(cx) arc_hit(x, y, cx, 10.6f, 4.0f, 4.0f, 180.0f, 360.0f, r)
    static const Pt stem[] = {{2.4f, 6.6f}, {2.4f, 16.4f}}, tall[] = {{2.4f, 1.6f}, {2.4f, 16.4f}};
    static const Pt dot[] = {{2.4f, 2.2f}, {2.4f, 2.4f}}, leg[] = {{10.4f, 10.6f}, {10.4f, 16.4f}};
    static const Pt right[] = {{10.4f, 6.6f}, {10.4f, 16.4f}}, right_tall[] = {{10.4f, 1.6f}, {10.4f, 16.4f}};
    static const Pt a_[] = {{2.8f, 7.6f}, {4.4f, 6.8f}, {6.4f, 6.6f}, {8.4f, 7.2f}, {9.5f, 9.0f}, {9.6f, 16.4f}};
    static const Pt e_bar[] = {{2.0f, 11.5f}, {10.4f, 11.5f}};
    static const Pt g_[] = {{10.4f, 6.6f}, {10.4f, 17.6f}, {9.4f, 19.8f}, {7.0f, 20.6f}, {3.6f, 20.2f}};
    static const Pt j_[] = {{3.6f, 6.6f}, {3.6f, 18.4f}, {2.6f, 20.2f}, {0.8f, 20.6f}}, j_dot[] = {{3.6f, 2.2f}, {3.6f, 2.4f}};
    static const Pt p_[] = {{2.4f, 6.6f}, {2.4f, 21.0f}};
    static const Pt s_[] = {{9.2f, 8.2f}, {7.8f, 6.9f}, {5.8f, 6.6f}, {3.6f, 7.0f}, {2.6f, 8.6f}, {3.4f, 10.4f},
                            {5.8f, 11.4f}, {8.4f, 12.4f}, {9.4f, 14.2f}, {8.4f, 15.9f}, {5.8f, 16.4f}, {3.6f, 16.0f}, {2.2f, 14.6f}};
    static const Pt t_[] = {{4.2f, 2.8f}, {4.2f, 14.4f}, {5.0f, 16.0f}, {7.6f, 16.4f}}, t_bar[] = {{1.4f, 6.6f}, {7.6f, 6.6f}};
    static const Pt x_a[] = {{2.0f, 6.6f}, {9.6f, 16.4f}}, x_b[] = {{9.6f, 6.6f}, {2.0f, 16.4f}};
    static const Pt q_[] = {{7.8f, 12.6f}, {11.6f, 17.2f}};
    /* owari: thread and winter */
    static const Pt k1[] = {{5.4f, 1.4f}, {2.4f, 5.2f}, {5.4f, 7.2f}}, k2[] = {{8.0f, 4.2f}, {2.2f, 10.2f}, {8.2f, 9.6f}};
    static const Pt k3[] = {{5.4f, 10.2f}, {5.4f, 17.0f}}, k4[] = {{2.8f, 12.4f}, {1.8f, 15.4f}}, k5[] = {{7.6f, 12.2f}, {8.2f, 14.6f}};
    static const Pt k6[] = {{11.8f, 1.2f}, {9.4f, 6.0f}}, k7[] = {{11.4f, 3.6f}, {16.2f, 3.6f}, {13.6f, 8.2f}, {9.8f, 11.0f}};
    static const Pt k8[] = {{11.2f, 5.6f}, {16.6f, 10.6f}}, k9[] = {{12.4f, 11.4f}, {14.6f, 12.9f}}, k10[] = {{11.2f, 14.4f}, {14.6f, 16.8f}};
    static const Pt l1[] = {{3.0f, 2.6f}, {14.0f, 2.6f}, {9.0f, 7.4f}, {9.0f, 15.0f}, {7.8f, 16.6f}, {5.4f, 16.0f}};
    /* game */
    static const Pt ge1[] = {{5.2f, 2.4f}, {2.2f, 8.4f}}, ge2[] = {{4.2f, 5.4f}, {13.4f, 5.4f}}, ge3[] = {{9.4f, 5.4f}, {8.6f, 11.4f}, {5.2f, 16.6f}};
    static const Pt ge4[] = {{12.8f, 1.2f}, {13.8f, 3.0f}}, ge5[] = {{15.4f, 0.8f}, {16.4f, 2.6f}}, bar[] = {{2.2f, 9.4f}, {14.8f, 9.4f}};
    static const Pt mu1[] = {{8.0f, 2.2f}, {3.2f, 15.0f}, {12.8f, 14.2f}}, mu2[] = {{10.4f, 10.0f}, {14.4f, 16.6f}};
    switch (ch) {
    case 'a': return P_(a_) || arc_hit(x, y, 5.9f, 13.3f, 3.8f, 3.1f, 0.0f, 360.0f, r);
    case 'b': return P_(tall) || BOWL(6.6f);
    case 'c': return arc_hit(x, y, 6.6f, 11.5f, 4.2f, 4.9f, -45.0f, -315.0f, r);
    case 'd': return P_(right_tall) || BOWL(6.2f);
    case 'e': return arc_hit(x, y, 6.2f, 11.5f, 4.2f, 4.9f, 0.0f, -318.0f, r) || P_(e_bar);
    case 'g': return P_(g_) || BOWL(6.2f);
    case 'h': return P_(tall) || ARCH(6.4f) || P_(leg);
    case 'i': return P_(stem) || P_(dot);
    case 'j': return P_(j_) || P_(j_dot);
    case 'l': return P_(tall);
    case 'm': return P_(stem) || arc_hit(x, y, 5.8f, 10.0f, 3.4f, 3.4f, 180.0f, 360.0f, r) || arc_hit(x, y, 12.6f, 10.0f, 3.4f, 3.4f, 180.0f, 360.0f, r) ||
                     (y > 10.0f && (fabsf(x - 9.2f) <= r || fabsf(x - 16.0f) <= r) && y <= 16.4f + r);
    case 'n': return P_(stem) || ARCH(6.4f) || P_(leg);
    case 'o': return BOWL(6.4f);
    case 'p': return P_(p_) || BOWL(6.6f);
    case 'r': return P_(stem) || arc_hit(x, y, 6.6f, 10.8f, 4.2f, 4.2f, 180.0f, 290.0f, r);
    case 's': return P_(s_);
    case 't': return P_(t_) || P_(t_bar);
    case 'u': return P_(right) || arc_hit(x, y, 6.4f, 12.4f, 4.0f, 4.0f, 0.0f, 180.0f, r) || (x >= 2.4f - r && x <= 2.4f + r && y >= 6.6f - r && y <= 12.4f);
    case 'x': return P_(x_a) || P_(x_b);
    case 'Q': return letter_hit('O', x, y, r) || P_(q_);
    case 1: r *= 0.62f; return P_(k1) || P_(k2) || P_(k3) || P_(k4) || P_(k5) || P_(k6) || P_(k7) || P_(k8) || P_(k9) || P_(k10);
    case 2: r *= 0.8f; return P_(l1);
    case 3: r *= 0.8f; return P_(ge1) || P_(ge2) || P_(ge3) || P_(ge4) || P_(ge5);
    case 4: r *= 0.8f; return P_(bar);
    case 5: r *= 0.8f; return P_(mu1) || P_(mu2);
    default: return letter_hit(ch, x, y, r);
    }
#undef P_
#undef BOWL
#undef ARCH
}

/* palette index of each coverage 0 .. 15: itself in 4 bits; in 8 bits the
 * colour of the nearest opacity, dark as the text for the full one */
static void levels(Ps2Ctx* c, const TitleTex* x, uint8_t to[16]) {
    for (int v = 0; v < 16; ++v) to[v] = (uint8_t)v;
    if (x->bits == 4) return;
    for (int v = 0; v < 16; ++v) {
        int best = 1 << 30;
        for (int i = 0; i < 256; ++i) {
            const uint8_t* q = mem(c, x->t.clut + 4u * (uint32_t)((i & ~0x18) | (i & 8) << 1 | (i & 16) >> 1));
            const int a = q[3] - v * 128 / 15, d = a * a * 16 + (v ? q[0] + q[1] + q[2] : 0);
            if (d < best) { best = d; to[v] = (uint8_t)i; }
        }
    }
}

/* text written in a texture: at left pixels from its left, or centred
 * (left < 0), narrowed when it is too wide */
static void write_text(Ps2Ctx* c, const Patch* p, const TitleTex* o, const char* text, float left0) {
    const Tex* t = &o->t;
    uint8_t to[16];
    levels(c, o, to);
    const float k = 14.8f / p->cap; /* box units per pixel */
    const float gap = p->cap * 0.05f, top = ((float)t->h - p->cap) / 2.0f;
    float tw = 0.0f;
    for (const char* ch = text; *ch; ++ch) tw += letter_w(*ch) / k + gap;
    const float room = (float)t->w - 8.0f, sx = tw > room ? room / tw : 1.0f;
    const float x0 = left0 >= 0.0f ? left0 : ((float)t->w - tw * sx) / 2.0f;
    for (uint32_t y = 0; y < t->h; ++y)
        for (uint32_t x = 0; x < t->w; ++x) {
            int hits = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int s = 0; s < 4; ++s) {
                    const float fx = ((float)x + ((float)s + 0.5f) / 4.0f - x0) / sx, fy = (float)y + ((float)sy + 0.5f) / 4.0f;
                    float left = 0.0f;
                    for (const char* ch = text; *ch; ++ch) {
                        const float w = letter_w(*ch) / k;
                        if (*ch != ' ' && fx >= left - 2.0f && fx < left + w + 2.0f &&
                            title_letter(*ch, (fx - left) * k, (fy - top) * k + 1.6f, p->r * k)) {
                            ++hits;
                            break;
                        }
                        left += w + gap;
                    }
                }
            const uint8_t v = to[(hits * 15 + 8) / 16];
            if (o->bits == 4) put_px(c, t, y * t->w + x, v);
            else *mem(c, t->data + y * t->w + x) = v;
        }
}
/* the entries of the Latin editions start on the left, as the game's own */
static float entry_left(void) { return B->region == DBZ_REGION_JAP ? -1.0f : 2.6f; }

/* texture i of patches: EXIT written (on) or its original pixels back; 0
 * when the archive is not the analysed one */
static int exit_texture(Ps2Ctx* c, int i, int on) {
    static uint8_t mine[2][PATCH_MAX];
    static int have_mine[2];
    Patch* p = &patches[i];
    TitleTex o;
    if (!patch_tex(c, i, &o)) return 0;
    const Tex t = o.t;
    const size_t n = o.size;
    if (on) {
        /* the archives are loaded again with the title: save each time the
         * pixels are not the ones written here */
        if (!have_mine[i] || memcmp(mem(c, t.data), mine[i], n) != 0) {
            memcpy(p->orig, mem(c, t.data), n);
            p->saved = 1;
        }
        write_text(c, p, &o, exit_word(c, i), i ? -1.0f : entry_left());
        memcpy(mine[i], mem(c, t.data), n);
        have_mine[i] = 1;
    } else if (p->saved && have_mine[i] && memcmp(mem(c, t.data), mine[i], n) == 0) {
        memcpy(mem(c, t.data), p->orig, n);
    }
    return 1;
}

/* 1: the two textures now say EXIT (0: left as they are) */
static int exit_textures(Ps2Ctx* c, int on) {
    TitleTex t;
    for (int i = 0; i < 2; ++i)
        if (!patch_tex(c, i, &t)) return 0;
    for (int i = 0; i < 2; ++i) (void)exit_texture(c, i, on);
    return 1;
}

/* ---- EXIT as a fourth entry, after the game's own コンティニュー (DEC-097)
 *
 * The title's file (!AMA sprites at its start, #AMT textures at + 0x2840)
 * is read into a buffer 0x7f800 bytes long; its last texture ends at
 * + 0x7f060: the 1952 bytes between are the file's padding, zero, used by
 * nothing. The game reads the file at 0x795000 after the boot, but
 * elsewhere when it comes back from the main menu (0x962940 seen): every
 * address below is taken from the file's place at the time (title_ama, the
 * game's pointer 0x5ea454). They receive a fourth entry: the EXIT texture (144 x 20 after
 * its 0x20-byte VIF / GIF header, palette of コンティニュー), its #AMT header (index 11: the slot after the 11
 * offsets of the table is free), an !AMA entry copied from コンティニュー's
 * with its own two frame records (texture 11, 38 lines lower: 303). The two
 * tasks of the entry are made as the game's setup makes them (0x220104 ..
 * 0x220334: # DISP # task 0x222040, # CTRL # task 0x221e20) and the item
 * count becomes 4: the game's code then moves the cursor over 4 entries.
 * After a move onto EXIT (0x221470) the bar is put at the new entry
 * (0x155200, as the game does with the entries' frames) and the
 * description shows texture 2 redrawn as EXIT THE GAME. The two tasks are
 * ended (task + 0x1c = -1, as 0x153720 does; no destructor) when the game
 * ends コンティニュー's. */
static uint32_t title_ama; /* the title's file in memory (its !AMA) */
#define TITLE_AMA_PTR (TITLE_AT.data)
#define AMA_TITLE title_ama
#define AMT_OFF 0x2840u
#define PAD_LO_OFF 0x7f060u /* end of the last texture */
#define PAD_HI_OFF 0x7f800u /* end of the file's buffer */
#define AMT_TITLE (title_ama + AMT_OFF)
#define PAD_LO (title_ama + PAD_LO_OFF)
#define PAD_HI (title_ama + PAD_HI_OFF)
#define X_H 20u               /* 144 x 20: the text's 15 lines, and it fits */
#define X_SIZE (144u * X_H / 2u)
#define X_DMA PAD_LO          /* VIF DIRECT + GIFtag IMAGE before the pixels, as each texture */
#define X_TEX (X_DMA + 0x20u)
#define X_AMT (X_TEX + X_SIZE) /* #AMT header, 0x30 */
#define X_AMA (X_AMT + 0x30u)  /* !AMA entry, 0x40 */
#define X_FRA (X_AMA + 0x40u)  /* frame record: position, 0x20 */
#define X_FRB (X_FRA + 0x20u)  /* frame record: texture, 0x30 */
/* Puar, the cursor's character (task 0x221d40), goes to the frame of
 * entry 13 + its index (+0x3c, the cursor): for EXIT, an index whose
 * "entry" lies here, only its word +0x34 read (entries are 0x40 apart from
 * 0x795010) */
#define X_PUAR_OFF 0x7f710u
#define X_PUAR_E (title_ama + X_PUAR_OFF)
#define X_PUAR_K ((X_PUAR_OFF - 0x10u) / 0x40u - 13u)
#define X_PUAR_FR (X_PUAR_E + 0x50u) /* its frame record, 0x20 */
#define X_END (X_PUAR_FR + 0x20u)
#define X_FRB_END_OFF (PAD_LO_OFF + 0x20u + X_SIZE + 0x30u + 0x40u + 0x20u + 0x30u)
#define X_IMAGE_SIZE (X_PUAR_OFF + 0x50u + 0x20u - PAD_LO_OFF)
_Static_assert(X_FRB_END_OFF <= X_PUAR_OFF && (X_PUAR_OFF - 0x10u) % 0x40u == 0, "Puar's entry after the others, aligned");
_Static_assert(PAD_LO_OFF + X_IMAGE_SIZE <= PAD_HI_OFF, "the fourth entry fits in the padding");
#define X_INDEX 11u
#define F_OBJ_CREATE (TITLE_AT.obj_create) /* (task fn, destructor, id, 2, 0x20000, name) */
#define F_OBJ_OFFSET (TITLE_AT.obj_offset) /* (dst, position, origin): the bar's place */
#define F_TITLE_MOVED (TITLE_AT.moved) /* task function: end of a cursor move */
#define F_ITEM_DISP (TITLE_AT.item_disp)
#define F_ITEM_CTRL (TITLE_AT.item_ctrl)
#define SLOT(i) (TITLE_AT.data + 0x2cu + 4u * (i))
#define HELP_OBJ (TITLE_AT.data + 0x64u)

static struct {
    uint32_t a, b, follow, follow_fn; /* our two tasks; コンティニュー's # CTRL # and its function */
    uint32_t ama;                     /* the entry's !AMA record (X_AMA when made) */
    int alive;
} item4;
static uint8_t x_image[X_IMAGE_SIZE];
static int x_image_ok;

static int x_free(Ps2Ctx* c) {
    if (x_image_ok && memcmp(mem(c, PAD_LO), x_image, sizeof x_image) == 0) return 1;
    for (uint32_t a = PAD_LO; a < PAD_HI; ++a)
        if (*mem(c, a)) return 0;
    return 1;
}

/* the title's file as analysed, and its padding free: the fourth entry's
 * data written there */
static int item4_data(Ps2Ctx* c) {
    uint32_t at = rd32(c, TITLE_AMA_PTR);
    if (at < 0x00100000u || at > PS2_RAM_SIZE - PAD_HI_OFF || (at & 0xfu)) return 0;
    title_ama = at;
    if (memcmp(mem(c, AMA_TITLE), "!AMA", 4) != 0 || rd32(c, AMA_TITLE + 8) != 0x18 || rd32(c, TITLE_ITEMS) != AMT_TITLE ||
        rd32(c, TITLE_AMA_PTR) != AMA_TITLE || memcmp(mem(c, AMT_TITLE), "#AMT", 4) != 0 || rd32(c, AMT_TITLE + 0x10) != 11 ||
        (rd32(c, AMT_TITLE + 0x20 + 4 * X_INDEX) != 0 && rd32(c, AMT_TITLE + 0x20 + 4 * X_INDEX) != X_AMT - AMT_TITLE))
        return 0; /* slot 11: free, or ours (the file still loaded) */
    uint32_t last = AMT_TITLE + rd32(c, AMT_TITLE + 0x20 + 4 * 10);
    if (AMT_TITLE + rd32(c, last + 0x24) + 0x20u + rd32(c, last + 0x28) != PAD_LO || !x_free(c)) return 0;
    uint32_t e2 = AMT_TITLE + rd32(c, AMT_TITLE + 0x20 + 4 * EXIT_ITEM); /* コンティニュー */
    uint32_t a2 = AMA_TITLE + 0x10u + EXIT_ITEM * 0x40u;
    if (rd32(c, e2) != EXIT_ITEM || rd32(c, e2 + 0x10) != (24u << 16 | 144u) || rd32(c, a2 + 0x30) != 1 || rd32(c, a2 + 0x38) != 1)
        return 0;
    uint32_t fa = rd32(c, a2 + 0x34), fb = rd32(c, a2 + 0x3c);
    if (rd32(c, fb + 4) != EXIT_ITEM || rd32(c, fa + 0x14) != 0x43848000u) return 0; /* texture 2, line 265 */
    /* VIF DIRECT and GIFtag (IMAGE, EOP) of コンティニュー, for X_SIZE bytes */
    uint32_t hdr = AMT_TITLE + rd32(c, e2 + 0x14);
    if (rd32(c, hdr + 0xc) != 0x5000006du || (rd32(c, hdr + 0x10) & 0xffffu) != 0x806cu) return 0;
    memcpy(mem(c, X_DMA), mem(c, hdr), 0x20);
    wr32(c, X_DMA + 0xc, 0x50000000u | (X_SIZE / 16u + 1u));
    wr32(c, X_DMA + 0x10, (rd32(c, hdr + 0x10) & ~0x7fffu) | (X_SIZE / 16u));
    /* pixels */
    const TitleTex t = {{X_TEX, 0, 144, X_H}, 4, X_SIZE};
    write_text(c, &patches[0], &t, exit_word(c, 0), entry_left());
    /* #AMT header: コンティニュー's, index 11, own pixels, same palette */
    memcpy(mem(c, X_AMT), mem(c, e2), 0x30);
    wr32(c, X_AMT, X_INDEX);
    wr32(c, X_AMT + 0x10, X_H << 16 | 144u);
    wr32(c, X_AMT + 0x14, X_DMA - AMT_TITLE);
    wr32(c, X_AMT + 0x18, X_SIZE);
    /* the palette's offset is from the archive's start: コンティニュー's, unchanged */
    /* frames and entry */
    memcpy(mem(c, X_FRA), mem(c, fa), 0x20);
    wr32(c, X_FRA + 0x14, 0x43978000u); /* 303.0: 189, 227, 265, 303 */
    memcpy(mem(c, X_FRB), mem(c, fb), 0x30);
    wr32(c, X_FRB + 4, X_INDEX);
    wr32(c, X_FRB + 0x2c, u32f((float)(X_H - 1u))); /* last texel line */
    memcpy(mem(c, X_AMA), mem(c, a2), 0x40);
    wr32(c, X_AMA + 0x04, u32f(-(float)X_H / 2.0f)); /* the quad: 20 lines, not 24 */
    wr32(c, X_AMA + 0x14, u32f((float)X_H / 2.0f - 1.0f));
    wr32(c, X_AMA + 0x34, X_FRA);
    wr32(c, X_AMA + 0x3c, X_FRB);
    /* Puar beside EXIT: entry 15's position (line 260), 38 lower */
    uint32_t entries = rd32(c, AMA_TITLE + 0xc);
    uint32_t pf = entries == AMA_TITLE + 0x10u ? rd32(c, entries + 15u * 0x40u + 0x34u) : 0;
    if (!pf || pf >= PS2_RAM_SIZE - 0x20u || rd32(c, pf + 0x14) != 0x43820000u) return 0;
    memcpy(mem(c, X_PUAR_FR), mem(c, pf), 0x20);
    wr32(c, X_PUAR_FR + 0x14, 0x43950000u); /* 298.0 */
    wr32(c, X_PUAR_E + 0x34, X_PUAR_FR);
    memcpy(x_image, mem(c, PAD_LO), sizeof x_image);
    x_image_ok = 1;
    wr32(c, AMT_TITLE + 0x20 + 4 * X_INDEX, X_AMT - AMT_TITLE);
    return 1;
}

static uint32_t f2u(int32_t i) { return u32f((float)i); }

/* the two tasks of the fourth entry, as 0x220104 .. 0x220334 make an entry */
static int item4_create(Ps2Ctx* c) {
    const int32_t sd[6] = {(int32_t)F_ITEM_DISP, 0, 0x8600 + 9, 2, 0x20000, (int32_t)TITLE_AT.names};
    uint32_t a = ps2_guest_call(c, F_OBJ_CREATE, F_OBJ_CREATE, 6, sd);
    if (!a || a >= PS2_RAM_SIZE - 0x100u) return 0;
    wr32(c, a + 0x30, rd32(c, TITLE_ITEMS));
    wr32(c, a + 0x34, 0x20000u);
    wr32(c, a + 0x60, 0);
    wr32(c, a + 0x64, 0);
    wr32(c, a + 0x68, 0);
    wr32(c, a + 0x6c, 0x3f800000u);
    wr32(c, a + 0x38, X_AMA);
    wr32(c, a + 0x3c, X_FRA);
    wr32(c, a + 0x40, 0);
    wr32(c, a + 0x44, f2u((int32_t)rd32(c, X_AMA + 0x20)));
    wr32(c, a + 0x48, X_FRB);
    wr32(c, a + 0x4c, 0);
    wr32(c, a + 0x50, f2u((int32_t)rd32(c, X_AMA + 0x24)));
    const int32_t sc[6] = {(int32_t)F_ITEM_CTRL, 0, 0x8500 + 9, 2, 0x20000, (int32_t)(TITLE_AT.names + 0x10u)};
    uint32_t b = ps2_guest_call(c, F_OBJ_CREATE, F_OBJ_CREATE, 6, sc);
    if (!b || b >= PS2_RAM_SIZE - 0x100u) {
        wr32(c, a + 0x1c, 0xffffffffu);
        return 0;
    }
    for (uint32_t o = 0x30; o < 0x44; o += 4) wr32(c, b + o, 0);
    wr32(c, b + 0x44, X_AMA);
    wr32(c, b + 0x48, f2u((int32_t)rd32(c, X_AMA + 0x20)));
    wr32(c, b + 0x4c, 0);
    wr32(c, b + 0x50, 0x3f800000u);
    wr32(c, b + 0x54, f2u((int32_t)rd32(c, X_AMA + 0x24)));
    wr32(c, b + 0x58, 0);
    wr32(c, b + 0x5c, 0x3f800000u);
    wr32(c, b + 0x60, a);
    item4.a = a;
    item4.b = b;
    item4.ama = X_AMA;
    item4.follow = rd32(c, SLOT(3));
    item4.follow_fn = item4.follow ? rd32(c, item4.follow + 0x1c) : 0;
    item4.alive = 1;
    return 1;
}

static int item4_ours(Ps2Ctx* c) {
    return item4.alive && rd32(c, item4.b + 0x1c) == F_ITEM_CTRL && rd32(c, item4.b + 0x60) == item4.a &&
           rd32(c, item4.b + 0x44) == item4.ama && rd32(c, item4.a + 0x1c) == F_ITEM_DISP && rd32(c, item4.a + 0x38) == item4.ama;
}

/* at each VBLANK: the entry ends with コンティニュー */
static void item4_watch(Ps2Ctx* c) {
    if (!item4.alive) return;
    if (!item4_ours(c)) { /* ended with the others */
        item4.alive = 0;
        return;
    }
    if (rd32(c, SLOT(3)) != item4.follow || !item4.follow || rd32(c, item4.follow + 0x1c) != item4.follow_fn) {
        wr32(c, item4.a + 0x1c, 0xffffffffu);
        wr32(c, item4.b + 0x1c, 0xffffffffu);
        item4.alive = 0;
    }
}

static void title_setup(Ps2Ctx* c) {
    uint32_t task = (uint32_t)c->gpr[4][0];
    if (rd32(c, task + T_TIMER) == 0) { /* this call creates the sprites */
        uint32_t n = rd32(c, task + T_COUNT);
        title_exit = 0;
        if (n == 2 && host_quit && exit_textures(c, 1)) {
            wr32(c, task + T_COUNT, 3);
            title_exit = 1;
        } else if (n == 3) {
            (void)exit_textures(c, 0); /* the game's own コンティニュー */
            if (host_quit && item4_data(c)) {
                orig[O_TITLE_SETUP](c);
                if (rd32(c, task + T_COUNT) == 3 && rd32(c, SLOT(3)) && item4_create(c)) {
                    wr32(c, task + T_COUNT, 4);
                    title_exit = 2;
                }
                return;
            }
        }
    }
    orig[O_TITLE_SETUP](c);
}

int dbz_graft_title_exit(void) { return title_exit != 0; }
int dbz_graft_has_exit(void) { return table && host_quit; }

/* the end of a cursor move: on the fourth entry, the bar and the
 * description of EXIT */
static void title_moved(Ps2Ctx* c) {
    uint32_t task = (uint32_t)c->gpr[4][0];
    orig[O_TITLE_MOVED](c);
    if (title_exit != 2 || rd32(c, task + 0x1c) != F_TITLE_MENU || !item4_ours(c)) return;
    uint32_t bar = rd32(c, SLOT(4)), help = rd32(c, HELP_OBJ);
    if (rd32(c, task + T_CURSOR) == 3) {
        uint32_t entries = rd32(c, rd32(c, TITLE_AMA_PTR) + 0xc);
        const int32_t a[3] = {(int32_t)(rd32(c, bar + 0x60) + 0x60), (int32_t)(X_FRA + 0x10), (int32_t)(rd32(c, entries + 0x34) + 0x10)};
        if (bar && entries) call(c, F_OBJ_OFFSET, 3, a);
        if (help && exit_texture(c, 1, 1)) wr32(c, help + 0x38, EXIT_ITEM);
        uint32_t puar = rd32(c, SLOT(10));
        if (puar && rd32(c, puar + 0x3c) == 3) wr32(c, puar + 0x3c, X_PUAR_K);
    } else {
        (void)exit_texture(c, 1, 0);
    }
}

static void title_menu(Ps2Ctx* c) {
    uint32_t task = (uint32_t)c->gpr[4][0];
    uint32_t at = title_exit == 2 ? 3u : EXIT_ITEM;
    if (title_exit && rd32(c, task + T_CURSOR) == at && rd32(c, task + T_COUNT) == at + 1) {
        unsigned edge = (rd16(c, PAD_EDGE_A) | rd16(c, PAD_EDGE_B)) & 0xffffu;
        if ((edge & BTN_OK) && !(edge & BTN_BACK)) {
            fprintf(stderr, "dbz graft: EXIT chosen on the title menu (DEC-097)\n");
            host_quit(host_quit_user); /* does not return */
            return;
        }
    }
    orig[O_TITLE_MENU](c);
}

/* DBZ_TEST_FIGHT_AID=1 (tests only, never set for players): in a fight,
 * the first fighter keeps full health and the second is set to 0, so a
 * scripted run reaches the scenes after the fights (ISSUE-101). Fighter
 * blocks found by comparing memory during a fight: health, maximum health,
 * ki, maximum ki (floats), 0x6600 apart ⚠ (seen in the first fight only). */
#define FIGHTER_1 (B->fighter_1)
#define FIGHTER_2 (B->fighter_2)

static int fighter_ok(Ps2Ctx* c, uint32_t a, float* hp, float* max) {
    float kimax;
    uint32_t w = rd32(c, a), m = rd32(c, a + 4), k = rd32(c, a + 12);
    memcpy(hp, &w, 4);
    memcpy(max, &m, 4);
    memcpy(&kimax, &k, 4);
    return *max >= 100.0f && *max <= 100000.0f && *hp >= 0.0f && *hp <= *max && kimax >= 100.0f && kimax <= 10000.0f;
}

static void fight_aid(Ps2Ctx* c) {
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("DBZ_TEST_FIGHT_AID");
        on = e && e[0] == '1';
        if (on) fprintf(stderr, "dbz graft: DBZ_TEST_FIGHT_AID: tests only, fights are not played fairly\n");
    }
    if (!on) return;
    float hp1, max1, hp2, max2;
    if (!fighter_ok(c, FIGHTER_1, &hp1, &max1) || !fighter_ok(c, FIGHTER_2, &hp2, &max2)) return;
    if (hp1 > 0.0f && hp1 < max1) wr32(c, FIGHTER_1, u32f(max1));
    if (hp2 > 0.0f) wr32(c, FIGHTER_2, 0); /* 0 at once: a knock-out without a hit */
}

/* DEC-110: the fight reads the player's buttons each frame through
 * 0x194a00 (with 0x1945b0, called by 0x193850; found by tracing every read
 * of the pad blocks 0x4ea560 + port * 0xb8 during a scripted run: never
 * read in the menus, the title or the story scenes). Those are direct calls
 * (no table entry to override); their caller 0x19c3e0 is the fight's update
 * task (both fighter blocks, 0x6600 apart), called through a pointer each
 * fight frame: its VBLANK is kept, so the host can tell a fight from a
 * menu. */
#define F_FIGHT_INPUT (B->fight_input)
static volatile uint64_t graft_vblanks, fight_vblank = UINT64_MAX;
static uint64_t fight_calls;
uint64_t dbz_graft_fight_vblanks(void) { return table ? fight_calls : dbz23_fight_vblanks(); }
static void fight_input(Ps2Ctx* c) {
    if (fight_vblank != graft_vblanks) ++fight_calls;
    fight_vblank = graft_vblanks;
    orig[O_FIGHT_INPUT](c);
}

int dbz_graft_in_fight(void) {
    if (!table) return dbz23_in_fight();
    uint64_t f = fight_vblank;
    return table && f != UINT64_MAX && graft_vblanks - f <= 2;
}

void dbz_graft_vblank(Ps2Ctx* c) {
    if (!table) { dbz23_vblank(c); return; }
    ++graft_vblanks;
    fight_aid(c);
    item4_watch(c);
    if (have_host) { /* display.ini is read after the install */
        DbzSettings now;
        host.get(host.user, &now);
        aspect = now.aspect;
    }
    /* both camera blocks (ax, ay, 2048.0, 2048.0; checked before any
     * write): the fights take theirs from the copy */
    const uint32_t cams[2] = {CAMERA, CAMERA_COPY};
    uint32_t wide = aspect == 2 ? CAM_16_10 : CAM_16_9;
    int any = 0;
    for (int i = 0; i < 2; ++i) {
        uint32_t a = cams[i];
        if (rd32(c, a + 8) != 0x45000000u || rd32(c, a + 12) != 0x45000000u) continue;
        uint32_t ax = rd32(c, a);
        /* 1.0 -> 0.75 (16:9) or 0.8333 (16:10): the 4:3 view widened */
        if (aspect && ax == 0x3f800000u) {
            wr32(c, a, wide);
            any = 1;
        } else if (camera_set && (ax == CAM_16_9 || ax == CAM_16_10)) {
            uint32_t want = aspect ? wide : 0x3f800000u; /* the aspect changed */
            if (ax != want) wr32(c, a, want);
        }
    }
    if (aspect) camera_set |= any;
    else camera_set = 0;
}

static int build_matches(Ps2Ctx* c, const Build* b) {
    for (size_t i = 0; i < b->nranges; ++i)
        if (fnv(c->ram + b->ranges[i].lo, b->ranges[i].hi - b->ranges[i].lo) != b->ranges[i].fnv) return 0;
    return 1;
}

/* DEC-165: the lens flare (task "LensFlare", 0x168d30). Its first function
 * (0x16df00) reads the depth where the sun is on the screen (4 x 8 pixels to
 * FLARE_DEPTH); only its second one (0x16e0d0) looks at them, to know
 * whether something hides the sun. The console drew at the same time as it
 * computed; here the first function would wait until everything queued is
 * drawn, once per picture. The read is left to the drawing thread, at the
 * same point of the drawing, and waited for where the game uses it. */
#define FLARE_DEPTH 0x0056cb20u
#define F_FLARE_DRAW 0x0016e0d0u
static const Range flare_code[] = {{0x0013cad0u, 0x0013ce10u, 0x781f533aab808a8dull}, {0x0016df00u, 0x0016e9bcu, 0x4bca29fc9c639624ull}};
static Ps2Fn flare_draw_orig;
static void flare_draw(Ps2Ctx* c) {
    ps2_hw_read_finish((Ps2Hw*)c->hw);
    flare_draw_orig(c);
}
uint32_t dbz_graft_late_read(Ps2Ctx* c) {
    if (!table || B->region != DBZ_REGION_JAP || flare_draw_orig) return 0;
    for (size_t i = 0; i < sizeof flare_code / sizeof flare_code[0]; ++i)
        if (fnv(c->ram + flare_code[i].lo, flare_code[i].hi - flare_code[i].lo) != flare_code[i].fnv) return 0;
    const Ps2Override ov = {F_FLARE_DRAW, flare_draw};
    Ps2FuncEntry* t = ps2_override_table(c->funcs, c->func_count, &ov, 1, &flare_draw_orig);
    if (!t || !flare_draw_orig) { free(t); return 0; }
    free(table);
    table = t;
    c->funcs = t;
    return FLARE_DEPTH;
}

int dbz_graft_region(void) { return table && B ? B->region : -1; }
int dbz_graft_game(void) { return table && B ? 1 : dbz23_game(); }

/* ---- DEC-193: the page's settings, for dbz23_graft.c */
void dbz_page_host(const DbzHost* h) {
    have_host = h && h->get && h->set;
    if (have_host) host = *h;
}
void dbz_page_open(void) {
    if (have_host) host.get(host.user, &set);
}
const char* dbz_page_value(int row, char* s, size_t n, int* on) {
    const int v = value_of(row);
    *on = v != 0;
    return value_text(row, v, s, n);
}
int dbz_page_change(int row, int dir) {
    (void)step_value(row, dir);
    apply();
    dbz_page_open(); /* what the host made of it */
    return row == G_ASPECT || row == G_FULL || row == G_SIZE || row == G_DYNAMIC;
}
int dbz_page_aspect(void) {
    if (have_host) {
        DbzSettings now;
        host.get(host.user, &now);
        return now.aspect;
    }
    return 0;
}
int dbz_page_stroke(char ch, float x, float y, float r) { return drawn_hit(ch, x, y, 0, r); }
int dbz_page_title_letter(char ch, float x, float y, float r) { return title_letter(ch, x, y, r); }
float dbz_page_title_width(char ch) { return letter_w(ch); }
const char* dbz_page_exit_word(int lang, int i) { return exit_words[lang < 0 || lang > 5 ? 0 : lang][i != 0]; }
int dbz_page_stroke_width(char ch) {
    if (ch == 'M') return 14;
    if (ch == 'X') return 13;
    const Glyph* g = value_glyph(ch);
    if (!g) return 0;
    return g->op == G_DRAWN ? g->x1 : ch == '0' || ch == '6' || ch == '9' ? 14 : 13;
}

int dbz_graft_install(Ps2Ctx* c, const DbzHost* h) {
    const Build* b = NULL;
    for (size_t i = 0; i < sizeof builds / sizeof builds[0] && !b; ++i)
        if (build_matches(c, &builds[i])) b = &builds[i];
    if (!b) return dbz23_install(c, h); /* DEC-193: Budokai 2 and 3 */
    const Build* was = B;
    B = b;
    const Ps2Override ov[O_COUNT] = {{F_SCREEN_SETUP, screen_setup}, {F_SCREEN_MENU, screen_menu},
                                     {F_TITLE_SETUP, title_setup}, {F_TITLE_MENU, title_menu},
                                     {F_TITLE_MOVED, title_moved}, {F_FIGHT_INPUT, fight_input}};
    Ps2Fn got[O_COUNT] = {0};
    Ps2FuncEntry* t = ps2_override_table(c->funcs, c->func_count, ov, O_COUNT, got);
    int ok = t != NULL;
    for (int k = 0; ok && k < O_COUNT; ++k) ok = got[k] != NULL;
    if (!ok) {
        free(t);
        B = was;
        return 0;
    }
    memcpy(orig, got, sizeof orig);
    free(table);
    table = t;
    c->funcs = t;
    have_host = h && h->get && h->set;
    host_quit = h ? h->quit : NULL;
    host_quit_user = h ? h->user : NULL;
    if (have_host) {
        host = *h;
        host.get(host.user, &set);
        aspect = set.aspect;
    } else {
        set.size = 1;
        set.scale = 0;
    }
    fprintf(stderr, "dbz graft: %s: screen settings menu with グラフィクス (DEC-076, DEC-129)%s\n", b->name,
            host_quit ? ", EXIT on the title menu (DEC-097)" : "");
    return 1;
}
