/* See dbz_graft.h. Addresses, arguments and constants come from the static
 * analysis of SLPS_251.74 (DEC-076); nothing here is copied from the game:
 * the label pictures are composed at run time from the game's own textures,
 * already in the console's memory.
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
 * EXIT. The game's code does the rest exactly as before. The "グラフィクス"
 * picture is written over the pixels of texture 15 (ゲームデータセーブ, only
 * shown by the セーブ・ロード screen) while the menu is open; the game sends
 * its textures from memory to the GS when it draws, so the new pixels show,
 * and the original ones are put back when the menu is left. */
#include "dbz_graft.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define F_SCREEN_SETUP 0x00201e90u
#define F_SCREEN_MENU 0x00201fd0u
#define F_OPTIONS_BACK 0x00202420u   /* task function: back to the options list */
#define F_BRIGHTNESS 0x002024b0u     /* task function: 明度調整 */
#define F_LAYOUT 0x00202fd0u         /* task function: レイアウト変更 */
#define F_SPRITE_ANIM 0x002077f0u    /* (slot, layout, entry, anim, texture, next anim, next layout) */
#define F_SPRITE_GLOW 0x001f8ba0u    /* (slot): see 0x20b900 */
#define F_SPRITE_SET_POS 0x001f8ed0u /* (slot, f12 x, f13 y): fixed position */
#define F_HELP_TEXT 0x00269ca0u      /* (box, text): bottom description, -1: none */
#define F_MENU_SOUND 0x00208300u     /* (4): circle / cross */
#define F_SE_PREPARE 0x001526b0u     /* (0, 0, f12 volume) */
#define F_SE_PLAY 0x001524e0u        /* (0, 0, sound, 0): 2 cursor, 3 open, 5 back */

#define STATE 0x005e3820u
#define S_ARCHIVE (STATE + 0x14u) /* options label archive */
#define S_HELP (STATE + 0x30u)    /* description box */
#define S_CURSOR (STATE + 0x40u)
#define SE_VOLUME 0x005e7f64u
#define PAD_EDGE_A 0x004ea56eu /* halfwords or'ed by the handler (see 0x201ff4) */
#define PAD_EDGE_B 0x004ea626u
#define PAD_REP_A 0x004ea572u
#define PAD_REP_B 0x004ea5d2u
#define PAD_REP_C 0x004ea62au
#define PAD_REP_D 0x004ea68au
#define BTN_UP 0x10u
#define BTN_DOWN 0x40u
#define BTN_CIRCLE 0x2000u
#define BTN_CROSS 0x4000u

#define LAYOUT 0x4d
#define TEX_DONOR 15 /* ゲームデータセーブ */
#define ROWS 4
#define ROW_GFX 2
#define ROW_EXIT 3

static const struct {
    uint32_t lo, hi;
    uint64_t fnv;
} expected[] = {
    {0x00201e90u, 0x00202420u, 0x39dd0ad0e9499229ull}, {0x0020b7e0u, 0x0020bbe0u, 0x27c334034f590d39ull},
    {0x002077f0u, 0x00207850u, 0xd5f9c0a7243981fdull}, {0x001f8ba0u, 0x001f8be0u, 0x3ec27e84f9f0fa3aull},
    {0x001f8dd0u, 0x001f8e10u, 0xee1088cdfb21c90dull}, {0x001f8ed0u, 0x001f8ef8u, 0x51b3eb76a38ac026ull},
    {0x00269ca0u, 0x00269d0cu, 0x01c3adb22000f5f9ull}, {0x00208300u, 0x00208340u, 0x3449b5ded5d980cdull},
    {0x001526b0u, 0x001526f0u, 0x178f25a4ecac7253ull}, {0x001524e0u, 0x00152520u, 0x3912a6706a828607ull},
};

enum { O_SETUP, O_MENU, O_COUNT };
static Ps2Fn orig[O_COUNT];
static Ps2FuncEntry* table;

/* ---- guest memory and calls */

static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}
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

/* ---- label archive: each texture is its GS transfer (two quadwords of
 * header, then the pixels), 4-bit coverage (0 transparent .. 15 full) with
 * one grey palette. The game's labels are centred on column 112, glyphs
 * 21 rows high from row LABEL_Y0 */

#define LABEL_Y0 5
#define GLYPH_H 21
#define LABEL_W 160

typedef struct Tex {
    uint32_t data; /* guest address of the pixels (after the transfer header) */
    uint32_t w, h;
} Tex;

static int archive_tex(Ps2Ctx* c, uint32_t base, unsigned i, Tex* t) {
    if (memcmp(mem(c, base), "#AMT", 4) != 0 || rd32(c, base + 0x10) != 70 || i >= 70) return 0;
    uint32_t e = base + rd32(c, base + 0x20 + 4 * i);
    if (rd32(c, e + 8) != 0x14) return 0; /* 4-bit indexed */
    t->w = rd16(c, e + 0x10);
    t->h = rd16(c, e + 0x12);
    t->data = base + rd32(c, e + 0x14) + 0x20u;
    return rd32(c, e + 0x18) == t->w * t->h / 2 && t->w <= 256 && t->h <= 64;
}
static unsigned px(Ps2Ctx* c, const Tex* t, uint32_t p) {
    uint8_t b = *mem(c, t->data + p / 2);
    return p & 1 ? b >> 4 : b & 15u;
}
static void put_px(Ps2Ctx* c, const Tex* t, uint32_t p, unsigned v) {
    uint8_t* b = mem(c, t->data + p / 2);
    *b = p & 1 ? (uint8_t)((*b & 15u) | (v << 4)) : (uint8_t)((*b & 0xf0u) | v);
}

typedef struct Glyph {
    uint8_t tex, x0, x1; /* columns, rows LABEL_Y0.. */
    uint8_t op;
} Glyph;
enum { G_PLAIN, G_DAKUTEN, G_NO_HANDAKUTEN, G_SMALL };

/* glyph sources (archive 1697, measured on the textures) */
#define GL_KU {22, 82, 99, G_PLAIN}       /* ク of 簡易セレクト */
#define GL_GU {22, 82, 99, G_DAKUTEN}     /* グ: ク + the dakuten of ゲ */
#define GL_RA {8, 130, 147, G_PLAIN}      /* ラ of コントローラ設定 */
#define GL_FU {6, 114, 132, G_NO_HANDAKUTEN} /* フ: プ of ゲームオプション without its circle */
#define GL_SMALL_I {18, 68, 84, G_SMALL}  /* ィ: イ of レイアウト変更, 70 % */
#define GL_SU {19, 4, 21, G_PLAIN}        /* ス of スピーカー */
#define GL_DAKUTEN_SRC {6, 40, 57, G_PLAIN} /* ゲ: its dakuten (top right) */

typedef struct Label {
    uint8_t v[GLYPH_H][LABEL_W];
    int w;
} Label;

static int glyph_at(Ps2Ctx* c, uint32_t base, const Glyph* g, unsigned x, unsigned y) {
    Tex t;
    if (!archive_tex(c, base, g->tex, &t) || g->x0 + x >= g->x1) return 0;
    return (int)px(c, &t, (LABEL_Y0 + y) * t.w + g->x0 + x);
}

static void blit(Label* l, int dx, int dy, int v) {
    if (dx >= 0 && dx < LABEL_W && dy >= 0 && dy < GLYPH_H && v > l->v[dy][dx]) l->v[dy][dx] = (uint8_t)v;
}

/* Appends one glyph; returns 0 if a source texture is not what was analysed */
static int add_glyph(Ps2Ctx* c, uint32_t base, Label* l, Glyph g) {
    Tex t;
    if (!archive_tex(c, base, g.tex, &t) || g.x1 > t.w) return 0;
    int gw = g.x1 - g.x0, x0 = l->w ? l->w + 1 : 0;
    if (g.op == G_SMALL) {
        /* area average to 70 %, bottom aligned (small kana) */
        int sw = (gw * 7 + 5) / 10, sh = (GLYPH_H * 7 + 5) / 10;
        for (int y = 0; y < sh; ++y)
            for (int x = 0; x < sw; ++x) {
                int acc = 0, n = 0;
                for (int yy = y * 10 / 7; yy <= ((y + 1) * 10 - 1) / 7 && yy < GLYPH_H; ++yy)
                    for (int xx = x * 10 / 7; xx <= ((x + 1) * 10 - 1) / 7 && xx < gw; ++xx) {
                        acc += glyph_at(c, base, &g, (unsigned)xx, (unsigned)yy);
                        ++n;
                    }
                blit(l, x0 + x, GLYPH_H - 1 - sh + y, n ? (acc + n / 2) / n : 0);
            }
        l->w = x0 + sw;
        return 1;
    }
    for (int y = 0; y < GLYPH_H; ++y)
        for (int x = 0; x < gw; ++x) {
            if (g.op == G_NO_HANDAKUTEN && y <= 4 && x >= 14) continue;
            blit(l, x0 + x, y, glyph_at(c, base, &g, (unsigned)x, (unsigned)y));
        }
    int w = gw;
    if (g.op == G_DAKUTEN) {
        const Glyph d = GL_DAKUTEN_SRC;
        for (int y = 0; y <= 4; ++y)
            for (int x = 12; x < d.x1 - d.x0; ++x) blit(l, x0 + x + 1, y, glyph_at(c, base, &d, (unsigned)x, (unsigned)y));
        w = gw + 2;
    }
    l->w = x0 + w;
    return 1;
}

static int compose(Ps2Ctx* c, uint32_t base, Label* l, const Glyph* g, int n) {
    memset(l, 0, sizeof *l);
    for (int i = 0; i < n; ++i)
        if (!add_glyph(c, base, l, g[i]) || l->w > LABEL_W) return 0;
    return 1;
}

/* Writes the label over a donor texture, centred on column cx */
static void write_label(Ps2Ctx* c, const Tex* t, const Label* l, int cx) {
    memset(mem(c, t->data), 0, t->w * t->h / 2);
    int x0 = cx - l->w / 2;
    for (int y = 0; y < GLYPH_H; ++y)
        for (int x = 0; x < l->w; ++x) {
            long p = (long)(LABEL_Y0 + y) * t->w + x0 + x;
            if (p >= 0 && p < (long)(t->w * t->h)) put_px(c, t, (uint32_t)p, l->v[y][x]);
        }
}

/* ---- donor texture: saved copy while borrowed */
static uint8_t donor_save[0x2000];
static Tex donor;
static int donor_borrowed;

static int borrow_donor(Ps2Ctx* c) {
    uint32_t base = rd32(c, S_ARCHIVE);
    Tex t;
    if (!archive_tex(c, base, TEX_DONOR, &t) || t.w != 224 || t.w * t.h / 2 > sizeof donor_save) return 0;
    static const Glyph gfx[] = {GL_GU, GL_RA, GL_FU, GL_SMALL_I, GL_KU, GL_SU};
    static Label l;
    if (!compose(c, base, &l, gfx, (int)(sizeof gfx / sizeof gfx[0]))) return 0;
    if (!donor_borrowed) {
        memcpy(donor_save, mem(c, t.data), t.w * t.h / 2);
        donor = t;
        donor_borrowed = 1;
    }
    write_label(c, &t, &l, 112);
    return 1;
}

static void return_donor(Ps2Ctx* c) {
    if (!donor_borrowed) return;
    memcpy(mem(c, donor.data), donor_save, donor.w * donor.h / 2);
    donor_borrowed = 0;
}

/* ---- rows: the game's item animations (0x20b7e0 .. 0x20bb40) for four rows */

enum { A_SHOW, A_ON, A_OFF, A_PICK, A_OTHER, A_LEAVE };
static int gfx_ok; /* the グラフィクス picture is in place */

static void row_anim(Ps2Ctx* c, int row, int kind) {
    static const int32_t anim[6][2][3] = {
        /* sprite 1: anim, next, next layout; sprite 2 (-2: glow) */
        [A_SHOW] = {{0x4c, 3, 0x4d}, {-2, 0, 0}},
        [A_ON] = {{0x51, 3, 0x4f}, {0x52, 3, 0x50}},
        [A_OFF] = {{0x53, 3, 0x4d}, {0x54, -1, 0}},
        [A_PICK] = {{0x55, -1, 0}, {0x56, -1, 0}},
        [A_OTHER] = {{0x4e, -1, 0}, {-2, 0, 0}},
        [A_LEAVE] = {{0x53, 4, 0x4e}, {0x54, -1, 0}},
    };
    int entry = 0x71 + (row < ROW_EXIT ? row : 2);
    int tex = row == 0 ? 0x11 : row == 1 ? 0x12 : row == ROW_GFX ? TEX_DONOR : 0xb;
    for (int s = 0; s < 2; ++s) {
        int slot = 2 * row + 5 + s;
        if (anim[kind][s][0] == -2) {
            const int32_t a[1] = {slot};
            call(c, F_SPRITE_GLOW, 1, a);
        } else {
            const int32_t a[7] = {slot, LAYOUT, entry, anim[kind][s][0], tex, anim[kind][s][1], anim[kind][s][2]};
            call(c, F_SPRITE_ANIM, 7, a);
        }
        if (row == ROW_EXIT) {
            /* one row below the third: the layout has no fourth row. Fixed
             * position measured on the screen (640 x 448) ⚠ */
            c->fpr[12] = u32f(207.0f);
            c->fpr[13] = u32f(248.0f);
            const int32_t a[1] = {slot};
            call(c, F_SPRITE_SET_POS, 1, a);
        }
    }
}

static void sound(Ps2Ctx* c, int se) {
    c->fpr[12] = rd32(c, SE_VOLUME);
    const int32_t a[2] = {0, 0};
    call(c, F_SE_PREPARE, 2, a);
    const int32_t b[4] = {0, 0, se, 0};
    call(c, F_SE_PLAY, 4, b);
}

static void help(Ps2Ctx* c, int row) {
    /* the game's texts 0x12, 0x13 (rows 0, 1) and 9 (back to the options);
     * none for グラフィクス yet */
    int text = row < 2 ? 0x12 + row : row == ROW_EXIT ? 9 : -1;
    const int32_t a[2] = {(int32_t)rd32(c, S_HELP), text};
    call(c, F_HELP_TEXT, 2, a);
}

/* ---- overridden task functions */

static void screen_setup(Ps2Ctx* c) {
    uint32_t task = (uint32_t)c->gpr[4][0];
    int cur = (int)rd32(c, S_CURSOR);
    if (cur >= 2) wr32(c, S_CURSOR, 2); /* the game's setup knows three rows */
    orig[O_SETUP](c);
    if (rd32(c, task + 0x1c) != F_SCREEN_MENU) {
        wr32(c, S_CURSOR, (uint32_t)cur);
        return; /* still loading */
    }
    wr32(c, S_CURSOR, (uint32_t)cur);
    gfx_ok = borrow_donor(c);
    if (!gfx_ok) return; /* not the analysed data: the game's three rows */
    row_anim(c, ROW_GFX, cur == ROW_GFX ? A_ON : A_SHOW);
    row_anim(c, ROW_EXIT, cur == ROW_EXIT ? A_ON : A_SHOW);
    if (cur >= 2) help(c, cur);
}

static void screen_menu(Ps2Ctx* c) {
    if (!gfx_ok) {
        orig[O_MENU](c);
        return;
    }
    uint32_t task = (uint32_t)c->gpr[4][0];
    unsigned edge = (rd16(c, PAD_EDGE_A) | rd16(c, PAD_EDGE_B)) & 0xffffu;
    unsigned rep = (rd16(c, PAD_REP_A) | rd16(c, PAD_REP_B) | rd16(c, PAD_REP_C) | rd16(c, PAD_REP_D)) & 0xffffu;
    int cur = (int)rd32(c, S_CURSOR);
    if (cur < 0 || cur >= ROWS) cur = 0;
    if ((edge & BTN_CROSS) || ((edge & BTN_CIRCLE) && cur == ROW_EXIT)) {
        const int32_t a[1] = {4};
        call(c, F_MENU_SOUND, 1, a);
        for (int r = 0; r < ROWS; ++r) row_anim(c, r, r == cur ? A_LEAVE : A_OTHER);
        sound(c, 5);
        const int32_t h[2] = {(int32_t)rd32(c, S_HELP), -1};
        call(c, F_HELP_TEXT, 2, h);
        return_donor(c);
        wr32(c, task + 0x1c, F_OPTIONS_BACK);
        return;
    }
    if (edge & BTN_CIRCLE) {
        if (cur == ROW_GFX) return; /* the グラフィクス screen comes next (DEC-076) */
        const int32_t a[1] = {4};
        call(c, F_MENU_SOUND, 1, a);
        for (int r = 0; r < ROWS; ++r) row_anim(c, r, r == cur ? A_PICK : A_OTHER);
        sound(c, 3);
        const int32_t h[2] = {(int32_t)rd32(c, S_HELP), -2};
        call(c, F_HELP_TEXT, 2, h);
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
    help(c, cur);
}

int dbz_graft_install(Ps2Ctx* c) {
    for (size_t i = 0; i < sizeof expected / sizeof expected[0]; ++i)
        if (fnv(c->ram + expected[i].lo, expected[i].hi - expected[i].lo) != expected[i].fnv) return 0;
    const Ps2Override ov[O_COUNT] = {{F_SCREEN_SETUP, screen_setup}, {F_SCREEN_MENU, screen_menu}};
    Ps2FuncEntry* t = ps2_override_table(c->funcs, c->func_count, ov, O_COUNT, orig);
    if (!t) return 0;
    for (int i = 0; i < O_COUNT; ++i)
        if (!orig[i]) {
            free(t);
            return 0;
        }
    free(table);
    table = t;
    c->funcs = t;
    fprintf(stderr, "dbz graft: screen settings menu (DEC-076)\n");
    return 1;
}
