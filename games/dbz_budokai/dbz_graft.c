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

#include <math.h>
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
#define F_TITLE_OUT 0x00208300u      /* (4): the title 画面設定 leaves (0x2082c0: shows it) */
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
#define BTN_RIGHT 0x20u
#define BTN_DOWN 0x40u
#define BTN_LEFT 0x80u
#define BTN_CIRCLE 0x2000u
#define BTN_CROSS 0x4000u
/* camera of the 3D scenes (menus and fights): first field = horizontal
 * scale of the screen matrix (ISSUE-099) */
#define CAMERA 0x004d9ac0u
#define CAMERA_COPY 0x005730a0u

#define LAYOUT 0x4d
#define TEX_EXIT 0xb
#define ROWS 4
#define ROW_GFX 2
#define ROW_EXIT 3

const int dbz_window_sizes[DBZ_SIZE_COUNT][2] = {{640, 480}, {960, 720}, {1280, 720}, {1280, 800}, {1920, 1080}};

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
static DbzHost host;
static int have_host, widescreen, camera_set;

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
    return rd32(c, e + 0x18) == t->w * t->h / 2 && t->w >= 64 && t->w <= 256 && t->h >= 16 && t->h <= 64;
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

#define GLYPH_H 21
#define PIC_W 200

typedef struct Pic {
    uint8_t v[GLYPH_H][PIC_W];
    int w, h;
} Pic;

/* glyph sources, measured on the textures (columns x0..x1, rows y0..y0+h) */
typedef struct Glyph {
    uint8_t tex, x0, x1, y0, h, op;
} Glyph;
enum { G_PLAIN, G_DAKUTEN, G_NO_HANDAKUTEN, G_SMALL, G_DRAWN, G_RU };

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

static const Glyph* value_glyph(char ch) {
    static const Glyph d0 = V(34, 40, 55), d3 = V(34, 25, 39), d4 = V(35, 25, 40), d5 = V(35, 41, 55), d6 = V(36, 25, 39),
                       d9 = V(37, 26, 40), d1 = D('1', 10), d2 = D('2', 14), d7 = D('7', 14), d8 = D('8', 14),
                       dx = D('x', 12), dc = D(':', 6);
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
    default: return NULL;
    }
}

/* Digits the game's value font lacks (1, 2, 7, 8, ×, :), drawn as round-
 * ended strokes of radius 1.8 in a 18-row box, 4 x 4 samples per pixel,
 * matching the stroke of its 0, 3, 4, 5, 6, 9. Original drawing (DEC-076). */
typedef struct Pt {
    float x, y;
} Pt;

static float seg_dist(float px_, float py, Pt a, Pt b) {
    float dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
    float t = l > 0 ? ((px_ - a.x) * dx + (py - a.y) * dy) / l : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypotf(px_ - a.x - t * dx, py - a.y - t * dy);
}

static int drawn_hit(char ch, float x, float y) {
    const float r = 1.8f;
    static const Pt one[] = {{6.5f, 1.6f}, {6.5f, 16.4f}}, one_flag[] = {{6.5f, 1.6f}, {2.6f, 4.6f}};
    static const Pt two[] = {{2.2f, 5.0f}, {3.4f, 2.6f}, {6.4f, 1.4f}, {9.4f, 1.8f}, {11.3f, 3.6f},
                             {11.4f, 6.2f}, {9.6f, 8.8f}, {2.3f, 16.3f}, {12.0f, 16.3f}};
    static const Pt seven[] = {{2.0f, 1.7f}, {11.8f, 1.7f}, {10.8f, 4.5f}, {6.4f, 16.4f}};
    static const Pt cross_a[] = {{2.4f, 6.4f}, {9.6f, 13.6f}}, cross_b[] = {{9.6f, 6.4f}, {2.4f, 13.6f}};
    const Pt* lines[2] = {NULL, NULL};
    int n[2] = {0, 0};
    switch (ch) {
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
    default: return 0;
    }
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i + 1 < n[k]; ++i)
            if (seg_dist(x, y, lines[k][i], lines[k][i + 1]) <= r) return 1;
    return 0;
}

static int drawn(char ch, int x, int y) {
    int hits = 0;
    for (int sy = 0; sy < 4; ++sy)
        for (int sx = 0; sx < 4; ++sx) hits += drawn_hit(ch, (float)x + ((float)sx + 0.5f) / 4.0f, (float)y + ((float)sy + 0.5f) / 4.0f);
    return (hits * 15 + 8) / 16;
}

static int glyph_at(Ps2Ctx* c, uint32_t base, const Glyph* g, int x, int y) {
    if (x < 0 || x >= g->x1 - g->x0 || y < 0 || y >= g->h) return 0;
    if (g->op == G_DRAWN) return drawn((char)g->tex, x, y);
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
    if (g->op != G_DRAWN && g->op != G_RU && (!archive_tex(c, base, g->tex, &t) || g->x1 > t.w || g->y0 + g->h > t.h)) return 0;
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
    for (int i = 0; i < n; ++i)
        if (!add_glyph(c, base, p, &g[i]) || p->w > PIC_W) return 0;
    return 1;
}

static int compose_value(Ps2Ctx* c, uint32_t base, Pic* p, const char* s) {
    memset(p, 0, sizeof *p);
    for (; *s; ++s) {
        const Glyph* g = value_glyph(*s);
        if (!g || !add_glyph(c, base, p, g) || p->w > PIC_W) return 0;
    }
    return 1;
}

/* ---- borrowed textures: never shown by this menu; saved, overwritten,
 * put back when the menu is left */

enum {
    /* labels (grey, 224 / 216 wide) */
    P_GFX,    /* グラフィクス   -> 15 ゲームデータセーブ */
    P_ASPECT, /* 画面タイプ     -> 12 ゲーム難易度 */
    P_FPS,    /* フレームレート -> 13 VS時COM難易度 */
    P_FULL,   /* フルスクリーン -> 21 ボイス・SEボリューム */
    P_SIZE,   /* 画面サイズ     -> 14 VS時対戦時間 */
    P_RENDER, /* レンダリング   -> 23 EXIT of サウンド設定 */
    /* values (168 wide; all with the bright green palette of 24) */
    P_4_3, P_16_9, P_16_10, P_60, P_30, P_ON, P_OFF, P_SIZE0,
    P_SCALE1 = P_SIZE0 + DBZ_SIZE_COUNT,
    P_COUNT = P_SCALE1 + DBZ_SCALE_COUNT
};
static const uint8_t donor_tex[P_COUNT] = {15, 12, 13, 21, 14, 23, 24, 25, 26, 27, 32, 33, 28, 29, 30, 31, 39, 40, 52, 53};
#define VALUE_CLUT_TEX 24

static struct {
    Tex t;
    uint8_t pixels[0x1000], clut[0x40];
    int saved;
} donor[P_COUNT];
static int pics_ok; /* every picture is in place */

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

static int borrow_donors(Ps2Ctx* c) {
    uint32_t base = archive(c);
    if (!base) return 0;
    for (int i = 0; i < P_COUNT; ++i) {
        Tex t;
        int value = i >= P_4_3;
        if (!archive_tex(c, base, donor_tex[i], &t) || t.w * t.h / 2 > sizeof donor[i].pixels || t.w < (value ? 160u : 216u)) return 0;
        if (donor[i].saved && memcmp(&t, &donor[i].t, sizeof t) != 0) return 0;
    }
    /* every picture first (once): 53 is both a glyph source and borrowed;
     * the others (6, 8, 9, 10, 16, 18, 19, 20, 22, 34 .. 37) are not borrowed */
    static Pic pic[P_COUNT];
    static const Glyph full[] = {GL_FU, GL_RU, GL_SU, GL_KU, GL_RI, GL_BAR, GL_N};
    static const Glyph render[] = {GL_RE, GL_N, GL_DA, GL_RI, GL_N, GL_GU};
    static const Glyph on[] = {GL_O, GL_N}, off[] = {GL_O, GL_FU};
    static const Glyph gfx[] = {GL_GU, GL_RA, GL_FU, GL_SMALL_I, GL_KU, GL_SU};
    static const Glyph aspect[] = {GL_GA, GL_MEN, GL_TA, GL_I, GL_PU};
    static const Glyph fps[] = {GL_FU, GL_RE, GL_BAR, GL_MU, GL_RE, GL_BAR, GL_TO};
    static const Glyph size[] = {GL_GA, GL_MEN, GL_SA, GL_I, GL_ZU};
    int ok = donor[0].saved || (compose(c, base, &pic[P_FULL], full, 7) && compose(c, base, &pic[P_RENDER], render, 6) &&
             compose(c, base, &pic[P_ON], on, 2) && compose(c, base, &pic[P_OFF], off, 2) && compose(c, base, &pic[P_GFX], gfx, 6) && compose(c, base, &pic[P_ASPECT], aspect, 5) &&
             compose(c, base, &pic[P_FPS], fps, 7) && compose(c, base, &pic[P_SIZE], size, 5) &&
             compose_value(c, base, &pic[P_4_3], "4:3") && compose_value(c, base, &pic[P_16_9], "16:9") && compose_value(c, base, &pic[P_16_10], "16:10") &&
             compose_value(c, base, &pic[P_60], "60") && compose_value(c, base, &pic[P_30], "30"));
    for (int k = 0; ok && !donor[0].saved && k < DBZ_SCALE_COUNT; ++k) {
        char s[8];
        snprintf(s, sizeof s, "x%d", k + 1);
        ok = compose_value(c, base, &pic[P_SCALE1 + k], s);
    }
    for (int k = 0; ok && !donor[0].saved && k < DBZ_SIZE_COUNT; ++k) {
        char s[16];
        snprintf(s, sizeof s, "%dx%d", dbz_window_sizes[k][0], dbz_window_sizes[k][1]);
        ok = compose_value(c, base, &pic[P_SIZE0 + k], s);
    }
    Tex vclut;
    if (!ok || !archive_tex(c, base, VALUE_CLUT_TEX, &vclut)) return 0;
    uint8_t green[0x40]; /* the bright green of 24 (25 .. 31: some darker) */
    memcpy(green, mem(c, vclut.clut), 0x40);
    for (int i = 0; i < P_COUNT; ++i) {
        if (donor[i].saved) continue; /* back from 明度調整 / レイアウト変更 */
        Tex t;
        (void)archive_tex(c, base, donor_tex[i], &t);
        donor[i].t = t;
        memcpy(donor[i].pixels, mem(c, t.data), t.w * t.h / 2);
        memcpy(donor[i].clut, mem(c, t.clut), 0x40);
        donor[i].saved = 1;
        /* labels: rows 5.. like the game's; values: centred in the 32 rows */
        int value = i >= P_4_3;
        write_pic(c, &t, &pic[i], (int)t.w / 2, value ? ((int)t.h - pic[i].h) / 2 : 5);
        if (value) memcpy(mem(c, t.clut), green, 0x40);
    }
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

/* list rows 32 apart from 152 (the game's); the グラフィクス page has six,
 * 28 apart from 128 (measured on the 640 x 448 picture ⚠) */
#define ROW_Y(r) (page ? 128.0f + 28.0f * (float)(r) : 152.0f + 32.0f * (float)(r))
#define LIST_X 207.0f /* 224-wide label centred on 320 */
#define LABEL_X 120.0f
#define VALUE_X 330.0f
#define VALUE_SLOT 17 /* sprites of the values: 17 + row (after the rows' 5 .. 16) */

/* rows of the グラフィクス page */
enum { G_ASPECT, G_FPS, G_FULL, G_SIZE, G_RENDER, G_EXIT, G_ROWS };

static int page; /* 0: the 画面設定 list, 1: グラフィクス */
static int fade; /* frames left before the other page appears */
static int gcur; /* cursor of the グラフィクス page */
static DbzSettings set;

static int page_rows(void) { return page ? G_ROWS : ROWS; }
static int exit_row(void) { return page ? G_EXIT : ROW_EXIT; }

static int row_tex(int row) {
    static const uint8_t label[G_EXIT] = {P_ASPECT, P_FPS, P_FULL, P_SIZE, P_RENDER};
    if (row == exit_row()) return TEX_EXIT;
    if (page == 0) return row == 0 ? 0x11 : row == 1 ? 0x12 : donor_tex[P_GFX];
    return donor_tex[label[row]];
}

static int value_tex(int row) {
    switch (row) {
    case G_ASPECT: return donor_tex[set.widescreen ? P_16_9 : P_4_3];
    case G_FPS: return donor_tex[set.fps30 ? P_30 : P_60];
    case G_FULL: return donor_tex[set.fullscreen ? P_ON : P_OFF];
    case G_SIZE: return donor_tex[P_SIZE0 + (set.size >= 0 && set.size < DBZ_SIZE_COUNT ? set.size : 1)];
    default: return donor_tex[P_SCALE1 + (set.scale >= 1 && set.scale <= DBZ_SCALE_COUNT ? set.scale - 1 : 0)];
    }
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
    else widescreen = set.widescreen;
}

static void graphics_page(Ps2Ctx* c, unsigned edge, unsigned rep) {
    if ((edge & BTN_CROSS) || ((edge & BTN_CIRCLE) && gcur == G_EXIT)) {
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
    switch (gcur) {
    case G_ASPECT: set.widescreen ^= 1; break;
    case G_FPS: set.fps30 ^= 1; break;
    case G_FULL: set.fullscreen ^= 1; break;
    case G_SIZE: set.size = ((set.size >= 0 ? set.size : 1) + dir + DBZ_SIZE_COUNT) % DBZ_SIZE_COUNT; break;
    default: set.scale = ((set.scale >= 1 ? set.scale - 1 : 0) + dir + DBZ_SCALE_COUNT) % DBZ_SCALE_COUNT + 1; break;
    }
    sprite(c, VALUE_SLOT + gcur, 0x71 + (gcur < 2 ? gcur : 2), value_tex(gcur), A_ON, 0, 1, VALUE_X, ROW_Y(gcur));
    sound(c, 2);
    apply();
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
    if ((edge & BTN_CROSS) || ((edge & BTN_CIRCLE) && cur == ROW_EXIT)) {
        const int32_t a[1] = {4};
        call(c, F_TITLE_OUT, 1, a);
        for (int r = 0; r < ROWS; ++r) row_anim(c, r, r == cur ? A_LEAVE : A_OTHER);
        sound(c, 5);
        help(c, -1);
        return_donors(c);
        wr32(c, task + 0x1c, F_OPTIONS_BACK);
        return;
    }
    if (edge & BTN_CIRCLE) {
        if (cur == ROW_GFX) {
            /* the グラフィクス page, on the same screen (title 画面設定 kept) */
            if (have_host) host.get(host.user, &set);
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

/* DBZ_TEST_FIGHT_AID=1 (tests only, never set for players): in a fight,
 * the first fighter keeps full health and the second is set to 0, so a
 * scripted run reaches the scenes after the fights (ISSUE-101). Fighter
 * blocks found by comparing memory during a fight: health, maximum health,
 * ki, maximum ki (floats), 0x6600 apart ⚠ (seen in the first fight only). */
#define FIGHTER_1 0x00578210u
#define FIGHTER_2 0x0057e810u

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

void dbz_graft_vblank(Ps2Ctx* c) {
    if (!table) return;
    fight_aid(c);
    if (have_host) { /* display.ini is read after the install */
        DbzSettings now;
        host.get(host.user, &now);
        widescreen = now.widescreen;
    }
    /* both camera blocks (ax, ay, 2048.0, 2048.0; checked before any
     * write): the fights take theirs from the copy */
    static const uint32_t cams[2] = {CAMERA, CAMERA_COPY};
    int any = 0;
    for (int i = 0; i < 2; ++i) {
        uint32_t a = cams[i];
        if (rd32(c, a + 8) != 0x45000000u || rd32(c, a + 12) != 0x45000000u) continue;
        uint32_t ax = rd32(c, a);
        if (widescreen && ax == 0x3f800000u) { /* 1.0 -> 0.75: 4:3 view widened to 16:9 */
            wr32(c, a, 0x3f400000u);
            any = 1;
        } else if (!widescreen && camera_set && ax == 0x3f400000u) {
            wr32(c, a, 0x3f800000u);
        }
    }
    if (widescreen) camera_set |= any;
    else camera_set = 0;
}

int dbz_graft_install(Ps2Ctx* c, const DbzHost* h) {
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
    have_host = h && h->get && h->set;
    if (have_host) {
        host = *h;
        host.get(host.user, &set);
        widescreen = set.widescreen;
    } else {
        set.size = 1;
        set.scale = 1;
    }
    fprintf(stderr, "dbz graft: screen settings menu with グラフィクス (DEC-076)\n");
    return 1;
}
