/* FR : Page graphique et image large de Budokai 2 et 3, dans leur menu « Ecran » et avec leurs lettres (DEC-193). */
/* DEC-193: the graphics page of Budokai 1 (dbz_graft.c) in Budokai 2 and 3.
 *
 * Options > Screen gets a third line; it opens a page with the same ten
 * settings, on the game's own screen: its background, its frame, its
 * sounds, its colours for the chosen and the other lines. The words are
 * composed at run time with the letters of the game's own label textures
 * (coordinates measured by tools/dbz23_glyphs.py; the fonts lack a few
 * capitals and digits, drawn as strokes), then coloured like the texture
 * they come from: its palette, its gradient, its outline. Nothing of the
 * game is stored here.
 *
 * As for Budokai 1: functions reached through a pointer are replaced, only
 * when the code in memory is the code analysed. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbz_graft_page.h"
#include "dbz_language.h"
#include "runtime/ps2_runtime.h"

typedef struct Letter23 {
    uint16_t ch; /* Unicode; 1 and 2: the words ON and OFF */
    uint8_t tex;
    uint16_t x0, x1, base;
    uint8_t cap; /* capital height; 0x80: without its mark, 0x40: small */
} Letter23;
typedef struct Font23 {
    uint8_t game;
    const char* lang;
    uint64_t fnv; /* pixels of texture ID_TEX of the label archive */
    const Letter23* l;
    size_t nl;
    const Letter23* v;
    size_t nv;
    uint8_t lcap, vcap;
    const char* text[DBZ_PAGE_ROWS + 1]; /* the rows, then the page's name */
} Font23;
#include "dbz23_letters.inc"

/* ---- the versions */
typedef struct Range23 {
    uint32_t lo, hi;
    uint64_t fnv;
} Range23;
typedef struct Build23 {
    int game, region;
    const char* name;
    Range23 code[4];
    uint32_t f_ctl, f_draw, f_bar, f_back; /* page controller, drawing, B3: the bar, the background */
    uint32_t pad_edge[2], pad_rep[4];
    uint32_t ok, back; /* the buttons of this region */
    uint32_t se_volume, f_se_volume, f_se;
    uint32_t cams[3]; /* camera blocks; 0: none */
    float cam;        /* their horizontal scale at 4:3 */
    /* Budokai 2 */
    uint32_t b2_items, f_state, f_help, f_bind, f_node;
    int32_t b2_cursor, b2_msg, b2_labels, b2_z, b2_bubble, b2_roshi;
    /* its picture shown at each VBLANK (DEC-200): the handler, the packet
       that halves the picture, its flag and the lines drawn and shown */
    Range23 flip;
    uint32_t f_flip, flip_packet;
    int32_t flip_on, flip_lines, flip_shown;
    /* Budokai 3 */
    int32_t b3_state, b3_cur_arc, b3_mode, b3_list, b3_count;
    /* inside its state: the label archive; the objects of the bubble, the
       tab's title and the bar; the controller; the tab, the line and the
       time it has been on; the colours of the lines */
    struct { uint32_t arc, bubble, title, bar, ctl, tab, line, time, colour; } st;
    uint32_t f_arc, f_push, f_pop, f_move, f_anim, f_shape, f_say;
    /* the start menu (DEC-209): its code; Budokai 2: the function that draws
       a line, its three lines, cursor, message and label archive; Budokai 3:
       the functions that leave the menu, and inside its state the cursor,
       the number of lines, the flags, the time, the fade, the bubble and the
       step of the voice */
    Range23 t_code;
    uint32_t t_fn[3], t_items;
    int32_t t_cursor, t_msg, t_labels;
    struct { uint32_t cursor, count, flags, time, fade, bubble, voice; } t3;
} Build23;

static const Build23 builds23[] = {
#include "dbz23_builds.inc"
};

static const Build23* B;
static Ps2FuncEntry* table;
enum { O_CTL, O_DRAW, O_BAR, O_BACK, O_FLIP = O_BAR /* Budokai 2 */, O_COUNT = 4 };
static Ps2Fn orig[O_COUNT];
static const Font23* font;
static int wide_set;

/* ---- memory */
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
static void wr16(Ps2Ctx* c, uint32_t a, uint16_t v) { memcpy(mem(c, a & ~1u), &v, 2); }
static uint32_t u32f(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}
static float f32(uint32_t u) {
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static void wrf(Ps2Ctx* c, uint32_t a, float f) { wr32(c, a, u32f(f)); }
static uint32_t gp(Ps2Ctx* c, int32_t off) { return (uint32_t)c->gpr[28][0] + (uint32_t)off; }
static uint32_t call(Ps2Ctx* c, uint32_t f, unsigned n, int32_t a0, int32_t a1, int32_t a2, int32_t a3) {
    const int32_t a[4] = {a0, a1, a2, a3};
    return ps2_guest_call(c, f, f, n, a);
}
static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

/* ---- the game's textures (!AMT / #AMT archives, 4 bits) */
typedef struct Tex23 {
    int w, h;
    const uint8_t *px, *pal;
} Tex23;
static int tex_of(Ps2Ctx* c, uint32_t arc, unsigned i, Tex23* t) {
    if (arc < 0x100000u || arc >= PS2_RAM_SIZE - 0x40u || (rd32(c, arc) & 0xffffff00u) != 0x544d4100u) return 0;
    const uint32_t n = rd32(c, arc + 0x10), list = rd32(c, arc + 0x14);
    if (i >= n || n > 2000 || list > 0x1000u) return 0;
    const uint64_t e = (uint64_t)arc + rd32(c, arc + list + 4 * i);
    if (e > PS2_RAM_SIZE - 0x30u || rd32(c, (uint32_t)e + 8) != 0x14u) return 0;
    t->w = rd16(c, (uint32_t)e + 0x10);
    t->h = rd16(c, (uint32_t)e + 0x12);
    const uint64_t d = (uint64_t)arc + rd32(c, (uint32_t)e + 0x14) + 0x20u, q = (uint64_t)arc + rd32(c, (uint32_t)e + 0x24) + 0x20u;
    if (t->w < 8 || t->h < 8 || t->w > 1024 || t->h > 1024 || d + (uint64_t)(t->w * t->h / 2) > PS2_RAM_SIZE || q + 64 > PS2_RAM_SIZE) return 0;
    t->px = c->ram + d;
    t->pal = c->ram + q;
    return 1;
}
static const uint8_t* rgba(const Tex23* t, int x, int y) {
    const unsigned p = (unsigned)(y * t->w + x);
    return t->pal + 4 * ((t->px[p >> 1] >> (4 * (p & 1))) & 15);
}

enum { GREY, GREEN, CYAN };
static int kind_of(int tex) { return B->game == 2 ? GREY : tex == 24 || tex == 37 ? GREEN : CYAN; }
/* how much a colour is the letter's own (as tools/dbz23_glyphs.py) */
static int own(const uint8_t* p, int kind) {
    if (p[3] < 0x40) return 0;
    const int v = kind == GREY ? p[1] - 0x28 : kind == GREEN ? p[1] - p[2] : p[1] - p[0];
    return v > 0 ? v : 0;
}
static int light(const uint8_t* p) { return p[3] < 0x60 || (p[0] > 0xa8 && p[1] > 0xa8 && p[2] > 0xa8); }
static int ink(const Tex23* t, int x, int y, int kind) {
    if (x < 0 || y < 0 || x >= t->w || y >= t->h) return 0;
    const int v = own(rgba(t, x, y), kind);
    if (!v || kind == GREY) return v;
    /* stray pixels of the light outline */
    if ((x > 0 && light(rgba(t, x - 1, y))) || (x + 1 < t->w && light(rgba(t, x + 1, y))) ||
        (y > 0 && light(rgba(t, x, y - 1))) || (y + 1 < t->h && light(rgba(t, x, y + 1)))) return 0;
    return v;
}

/* ---- composing a line of text: its coverage, then its colours */
enum { PIC_W = 256, LINE_H = 32, UP = 24 /* rows above the baseline */ };
typedef struct Line {
    float cov[LINE_H][2 * PIC_W];
    float w; /* width used */
} Line;

static const Letter23* letter(const Letter23* t, size_t n, unsigned ch) {
    for (size_t i = 0; i < n; ++i)
        if (t[i].ch == ch) return &t[i];
    return NULL;
}
static unsigned utf8(const char** s) {
    const uint8_t* p = (const uint8_t*)*s;
    unsigned v = p[0], n = v < 0x80 ? 1 : v < 0xe0 ? 2 : 3;
    if (n == 2) v = (v & 31u) << 6 | (p[1] & 63u);
    if (n == 3) v = (v & 15u) << 12 | (p[1] & 63u) << 6 | (p[2] & 63u);
    *s += n;
    return v;
}

/* one letter of the game at x, its capitals `cap` rows high */
static float put_letter(Ps2Ctx* c, uint32_t arc, Line* o, float x, const Letter23* g, float cap, float sx) {
    Tex23 t;
    if (!tex_of(c, arc, g->tex, &t) || g->x1 > t.w || g->x0 >= g->x1) return 0.0f;
    const int kind = kind_of(g->tex), gcap = g->cap & 63;
    float k = cap / (float)gcap;
    if (g->cap & 0x40) k *= 0.72f;
    const int w = g->x1 - g->x0, up = gcap + gcap / 2, top = g->base - up, rows = up + gcap / 2;
    /* full ink of each row (the letters have a vertical gradient) */
    float full[96];
    int most = 0;
    for (int y = 0; y < rows; ++y) {
        int m = 0;
        for (int i = 0; i < w; ++i) {
            const int v = ink(&t, g->x0 + i, top + y, kind);
            if (v > m) m = v;
        }
        full[y] = (float)m;
        if (m > most) most = m;
    }
    for (int y = 0; y < rows; ++y)
        if (full[y] < 0.45f * (float)most) full[y] = 0.45f * (float)most;
    const float kx = k * sx;
    const int dw = (int)ceilf((float)w * kx) + 1;
    for (int y = 0; y < LINE_H; ++y)
        for (int i = 0; i < dw; ++i) {
            float sum = 0.0f;
            for (int a = 0; a < 16; ++a) { /* 4 x 4 samples, bilinear */
                const float fx = ((float)i + ((float)(a & 3) + 0.5f) / 4.0f) / kx - 0.5f;
                const float fy = ((float)(y - UP) + ((float)(a >> 2) + 0.5f) / 4.0f) / k + (float)up - 0.5f;
                const int ix = (int)floorf(fx), iy = (int)floorf(fy);
                const float ax = fx - (float)ix, ay = fy - (float)iy;
                for (int q = 0; q < 4; ++q) {
                    const int xx = ix + (q & 1), yy = iy + (q >> 1);
                    if (xx < 0 || xx >= w || yy < 0 || yy >= rows) continue;
                    /* a ring or two dots at the top right, not wanted */
                    if ((g->cap & 0x80) && xx >= w - (w * 2 + 2) / 5 && yy < up - gcap + (gcap * 2 + 2) / 5) continue;
                    float v = (float)ink(&t, g->x0 + xx, top + yy, kind) / full[yy];
                    sum += (v > 1.0f ? 1.0f : v) * ((q & 1) ? ax : 1.0f - ax) * ((q >> 1) ? ay : 1.0f - ay);
                }
            }
            const int dx = (int)(x + 0.5f) + i;
            if (dx < 0 || dx >= 2 * PIC_W) continue;
            o->cov[y][dx] = fminf(1.0f, o->cov[y][dx] + sum / 16.0f);
        }
    return (float)w * kx;
}

/* a character the game's letters lack (18-row box, capitals 1.6 .. 16.4 and
 * the stroke's radius) */
static float put_stroke(Line* o, float x, char ch, float cap, float sx) {
    const int bw = dbz_page_stroke_width(ch);
    if (!bw) return 0.0f;
    const float r = B->game == 2 ? 1.75f : 1.6f, k = cap / (14.8f + 2.0f * r), kx = k * sx;
    const int dw = (int)ceilf((float)bw * kx) + 1;
    for (int y = 0; y < LINE_H; ++y)
        for (int i = 0; i < dw; ++i) {
            int hits = 0;
            for (int a = 0; a < 16; ++a)
                hits += dbz_page_stroke(ch, ((float)i + ((float)(a & 3) + 0.5f) / 4.0f) / kx,
                                        ((float)(y - UP) + ((float)(a >> 2) + 0.5f) / 4.0f) / k + 16.4f + r, r);
            const int dx = (int)(x + 0.5f) + i;
            if (dx >= 0 && dx < 2 * PIC_W) o->cov[y][dx] = fminf(1.0f, o->cov[y][dx] + (float)hits / 16.0f);
        }
    return (float)bw * kx;
}

static float write_line(Ps2Ctx* c, uint32_t arc, Line* o, const char* s, int value, float cap, float sx) {
    const Letter23* t = value ? font->v : font->l;
    const size_t n = value ? font->nv : font->nl;
    memset(o, 0, sizeof *o);
    float x = 4.0f;
    while (*s) {
        const unsigned ch = utf8(&s);
        if (ch == ' ') { x += 0.45f * cap * sx; continue; }
        const Letter23* g = letter(t, n, ch);
        const float w = g ? put_letter(c, arc, o, x, g, cap, sx) : ch < 128 ? put_stroke(o, x, (char)ch, cap, sx) : 0.0f;
        /* the strokes have their own margin (half a stroke) */
        x += w + (g ? 0.19f : 0.10f) * cap * sx;
        if (x >= 2 * PIC_W - 8) break;
    }
    return o->w = x;
}

/* what the texture `like` looks like: the colour of its letters from the top
 * of the capitals to the baseline, and its palette */
typedef struct Look {
    float fill[16][3];
    uint8_t pal[64];
} Look;
static int look_of(Ps2Ctx* c, uint32_t arc, const Letter23* g, Look* k) {
    Tex23 t;
    if (!tex_of(c, arc, g->tex, &t)) return 0;
    memcpy(k->pal, t.pal, 64);
    const int kind = kind_of(g->tex), cap = g->cap & 63, top = g->base - cap;
    for (int i = 0; i < 16; ++i) {
        const int y = top + (int)(((float)i + 0.5f) * (float)cap / 16.0f);
        int m = 0, n = 0, sum[3] = {0, 0, 0};
        if (y < 0 || y >= t.h) return 0;
        k->fill[i][0] = -1.0f;
        for (int x = 0; x < t.w; ++x) {
            const int v = ink(&t, x, y, kind);
            if (v > m) m = v;
        }
        if (!m) continue;
        for (int x = 0; x < t.w; ++x)
            if (ink(&t, x, y, kind) * 8 >= m * 7) {
                const uint8_t* p = rgba(&t, x, y);
                for (int q = 0; q < 3; ++q) sum[q] += p[q];
                ++n;
            }
        for (int q = 0; q < 3; ++q) k->fill[i][q] = (float)sum[q] / (float)n;
    }
    /* a row without a full pixel takes the colour of the nearest one */
    for (int i = 0; i < 16; ++i)
        for (int d = 1; d < 16 && k->fill[i][0] < 0.0f; ++d) {
            const int j = i - d >= 0 && k->fill[i - d][0] >= 0.0f ? i - d : i + d < 16 && k->fill[i + d][0] >= 0.0f ? i + d : -1;
            if (j >= 0) memcpy(k->fill[i], k->fill[j], sizeof k->fill[i]);
        }
    return k->fill[0][0] >= 0.0f;
}

static float near_ink(const Line* o, int x, int y, float r, float soft) {
    float best = 0.0f;
    const int n = (int)ceilf(r + soft);
    for (int dy = -n; dy <= n; ++dy)
        for (int dx = -n; dx <= n; ++dx) {
            const int xx = x + dx, yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= 2 * PIC_W || yy >= LINE_H) continue;
            float a = (r + soft - sqrtf((float)(dx * dx + dy * dy))) / soft;
            a = (a > 1.0f ? 1.0f : a) * o->cov[yy][xx];
            if (a > best) best = a;
        }
    return best;
}

/* the coloured line into a 4-bit picture PIC_W wide, its baseline at `base` */
static float outline_more; /* DEC-209: the start menu's labels have a thicker outline */
static void colour_line(const Line* o, const Look* k, uint8_t* px, int h, int x0, int base, float cap) {
    const int b2 = B->game == 2;
    for (int y = 0; y < LINE_H; ++y) {
        const int dy = base - UP + y;
        if (dy < 0 || dy >= h) continue;
        int g = (int)(((float)(y - UP) + cap + 0.5f) * 16.0f / cap);
        g = g < 0 ? 0 : g > 15 ? 15 : g;
        for (int x = 0; x < (int)o->w + 4 && x0 + x < PIC_W; ++x) {
            const float f = o->cov[y][x];
            const float d = b2 ? near_ink(o, x, y, 1.6f, 2.0f) : near_ink(o, x, y, 1.0f + outline_more, 1.2f);
            const float l = b2 ? 0.0f : near_ink(o, x, y, 2.3f + 1.4f * outline_more, 1.4f);
            if (d <= 0.02f && l <= 0.02f) continue;
            /* light, then dark, then the letter */
            float a = l, col[3] = {255.0f * l, 254.0f * l, 232.0f * l};
            const float dark = b2 ? 33.0f : 20.0f;
            for (int q = 0; q < 3; ++q) col[q] = col[q] * (1.0f - d) + dark * d;
            a = a * (1.0f - d) + d;
            for (int q = 0; q < 3; ++q) col[q] = col[q] * (1.0f - f) + k->fill[g][q] * f;
            a = a * (1.0f - f) + f;
            int best = 0;
            float bd = 1e30f;
            for (int i = 0; i < 16; ++i) {
                const uint8_t* p = k->pal + 4 * i;
                const float pa = fminf(1.0f, (float)p[3] / 125.0f), da = (pa - a) * 255.0f;
                float e = da * da;
                for (int q = 0; q < 3; ++q) {
                    const float v = (float)p[q] * pa - col[q];
                    e += v * v;
                }
                if (e < bd) { bd = e; best = i; }
            }
            uint8_t* p = px + (dy * PIC_W + x0 + x) / 2;
            if ((x0 + x) & 1) *p = (uint8_t)((*p & 0x0f) | best << 4);
            else *p = (uint8_t)((*p & 0xf0) | best);
        }
    }
}

/* ---- our archive, in memory no version uses (checked before the first
 * write): the rows, their values, the line of the list. Two copies: the one
 * being drawn is never written. */
#define OUR_MEM 0x01f00000u
#define OUR_COPY 0x00018000u
#define OUR_SCRATCH 0x01f40000u
#define OUR_END 0x01f41000u
enum { T_ROWS, T_VALUES, T_LINE, T_COUNT };
enum { PITCH = 25, ROW_BASE = 19, ROW_CAP = 14, ROWS_W = 168, VALUES_W = 196 };
static const int tex_h[T_COUNT] = {256, 256, 32};
static int copy_used, mem_ok; /* 0 not checked, 1 ours, -1 in use */
/* the small area shared with the EXIT entry of the start menu: looked at once,
 * before our first write (DEC-221: looked at again, our own writes hid the page) */
static int scratch_ok;
static int scratch_free(const Ps2Ctx* c) {
    if (!scratch_ok) {
        scratch_ok = 1;
        for (uint32_t a = OUR_SCRATCH; a < OUR_END; ++a)
            if (c->ram[a]) { scratch_ok = -1; break; }
    }
    return scratch_ok > 0;
}
static uint32_t picture_id = 0x7a000000u;
static uint8_t pixels[T_COUNT][PIC_W * 256 / 2];
static Look looks[2]; /* rows, values */
static uint32_t ready_arc;
static float line_w;

static void block(Ps2Ctx* c, uint32_t at, uint32_t size) {
    memset(mem(c, at), 0, 0x20);
    wr32(c, at + 12, 0x50000000u | (size / 16 + 1));
    wr32(c, at + 16, 0x8000u | (size / 16));
    wr32(c, at + 20, 0x08000000u);
}
static uint32_t our_arc(void) { return OUR_MEM + (uint32_t)copy_used * OUR_COPY; }
typedef struct Pic23 {
    int h;
    const uint8_t *px, *pal;
} Pic23;
/* an archive of n pictures PIC_W wide at a */
static void put_archive(Ps2Ctx* c, uint32_t a, const Pic23* p, int n) {
    uint32_t at = 0x100;
    wr32(c, a, B->game == 2 ? 0x544d4121u : 0x544d4123u);
    wr32(c, a + 4, 0x20);
    wr32(c, a + 8, 0);
    wr32(c, a + 12, 1);
    wr32(c, a + 16, (uint32_t)n);
    wr32(c, a + 20, 0x20);
    wr32(c, a + 24, 0);
    wr32(c, a + 28, 0);
    for (int i = 0; i < n; ++i) {
        const uint32_t e = a + 0x30 + 0x30 * (uint32_t)i, size = (uint32_t)(PIC_W * p[i].h / 2);
        wr32(c, a + 0x20 + 4 * (uint32_t)i, e - a);
        wr32(c, e, ++picture_id); /* the game keeps uploaded pictures by this number */
        wr32(c, e + 4, 0x21);
        wr32(c, e + 8, 0x14);
        wr16(c, e + 12, 8);
        wr16(c, e + 14, p[i].h > 64 ? 8 : p[i].h > 32 ? 6 : 5);
        wr16(c, e + 16, PIC_W);
        wr16(c, e + 18, (uint16_t)p[i].h);
        wr32(c, e + 20, at);
        wr32(c, e + 24, size);
        wr32(c, e + 28, 1);
        wr32(c, e + 32, 0);
        block(c, a + at, size);
        memcpy(mem(c, a + at + 0x20), p[i].px, size);
        at += 0x20 + size;
        wr32(c, e + 36, at);
        wr32(c, e + 40, 0x40);
        wr32(c, e + 44, 0xffb8);
        block(c, a + at, 0x40);
        memcpy(mem(c, a + at + 0x20), p[i].pal, 0x40);
        at += 0x60;
    }
}
static void write_archive(Ps2Ctx* c) {
    Pic23 p[T_COUNT];
    for (int i = 0; i < T_COUNT; ++i) p[i] = (Pic23){tex_h[i], pixels[i], looks[i == T_VALUES].pal};
    copy_used ^= 1;
    put_archive(c, our_arc(), p, T_COUNT);
}

static Line scratch_line;
/* a picture is empty with the palette's transparent colour, not always 0 */
static void clear(uint8_t* px, size_t n, const Look* k) {
    int t = 0;
    for (int i = 0; i < 16; ++i)
        if (k->pal[4 * i + 3] < k->pal[4 * t + 3]) t = i;
    memset(px, t * 0x11, n);
}
static void row_text(Ps2Ctx* c, uint32_t arc, int value, int row, const char* s) {
    const float cap = value ? (float)font->vcap * (float)ROW_CAP / (float)font->lcap : (float)ROW_CAP;
    const float room = value ? (float)VALUES_W : (float)ROWS_W;
    const float cv = cap < 11.0f ? 11.0f : cap > 14.0f ? 14.0f : cap;
    float w = write_line(c, arc, &scratch_line, s, value, value ? cv : cap, 1.0f);
    if (w > room) w = write_line(c, arc, &scratch_line, s, value, value ? cv : cap, (room - 6.0f) / w);
    uint8_t* px = pixels[value ? T_VALUES : T_ROWS];
    /* a line of its own: the outline never reaches the next one */
    static uint8_t one[PIC_W * PITCH / 2];
    clear(one, sizeof one, &looks[value]);
    colour_line(&scratch_line, &looks[value], one, PITCH, 0, ROW_BASE, value ? cv : cap);
    memcpy(px + row * PITCH * PIC_W / 2, one, sizeof one);
}
static void value_row(Ps2Ctx* c, uint32_t arc, int row) {
    char s[48];
    int on = 0;
    const char* t = dbz_page_value(row, s, sizeof s, &on);
    row_text(c, arc, 1, row, t ? t : on ? "\1" : "\2");
}

static uint32_t labels(Ps2Ctx* c) {
    if (B->game == 2) return rd32(c, gp(c, B->b2_labels));
    const uint32_t s = rd32(c, gp(c, B->b3_state));
    return s >= 0x100000u && s < PS2_RAM_SIZE - 0x500u ? rd32(c, s + B->st.arc) : 0;
}

/* the letters of the language shown, and the three pictures; 0: this
 * archive is not one measured, nothing is added to the menu */
static int ready(Ps2Ctx* c) {
    const uint32_t arc = labels(c);
    static uint32_t refused;
    Tex23 t;
    if (!tex_of(c, arc, B->game == 2 ? 50 : 24, &t)) return 0;
    if (!mem_ok) {
        mem_ok = scratch_free(c) ? 1 : -1;
        for (uint32_t a = OUR_MEM; a < OUR_SCRATCH; a += 4)
            if (rd32(c, a)) { mem_ok = -1; break; }
        if (mem_ok < 0) fprintf(stderr, "dbz graft: memory for the graphics page in use, menu left as the game's\n");
    }
    if (mem_ok < 0) return 0;
    const uint64_t h = fnv(t.px, (size_t)(t.w * t.h / 2));
    if (font && ready_arc == arc && font->fnv == h) return 1;
    const Font23* f = NULL;
    for (size_t i = 0; i < sizeof fonts23 / sizeof fonts23[0] && !f; ++i)
        if (fonts23[i].game == B->game && fonts23[i].fnv == h) f = &fonts23[i];
    if (!f || !look_of(c, arc, letter(f->l, f->nl, B->game == 2 ? 'S' : 'E') ? letter(f->l, f->nl, B->game == 2 ? 'S' : 'E') : &f->l[0], &looks[0]) ||
        !look_of(c, arc, &f->v[0], &looks[1])) {
        if (refused != arc) fprintf(stderr, "dbz graft: letters of this language not measured, menu left as the game's\n");
        refused = arc;
        font = NULL;
        return 0;
    }
    font = f;
    ready_arc = arc;
    for (int i = 0; i < T_COUNT; ++i) clear(pixels[i], sizeof pixels[i], &looks[i == T_VALUES]);
    dbz_page_open();
    for (int i = 0; i < DBZ_PAGE_ROWS; ++i) {
        row_text(c, arc, 0, i, f->text[i]);
        value_row(c, arc, i);
    }
    line_w = write_line(c, arc, &scratch_line, f->text[DBZ_PAGE_ROWS], 0, f->lcap > 18 ? 18.0f : f->lcap, 1.0f);
    colour_line(&scratch_line, &looks[0], pixels[T_LINE], 32, 0, 24, f->lcap > 18 ? 18.0f : f->lcap);
    write_archive(c);
    fprintf(stderr, "dbz graft: graphics page of Budokai %d in %s (DEC-193)\n", f->game, f->lang);
    return 1;
}
static void values_again(Ps2Ctx* c, int row) {
    const uint32_t arc = labels(c);
    if (row >= 0) value_row(c, arc, row);
    else for (int i = 0; i < DBZ_PAGE_ROWS; ++i) value_row(c, arc, i);
    write_archive(c);
}

/* ---- the page */
enum { LIST, PAGE, BACK };
static int where;     /* LIST: the game's own lines */
static int third;     /* the added line is the chosen one */
static int cur;       /* row of the page */
static unsigned tick; /* pictures since it opened */

#define B_UP 0x10u
#define B_RIGHT 0x20u
#define B_DOWN 0x40u
#define B_LEFT 0x80u

static unsigned edges(Ps2Ctx* c) { return rd16(c, B->pad_edge[0]) | rd16(c, B->pad_edge[1]); }
static unsigned repeats(Ps2Ctx* c) {
    unsigned v = 0;
    for (int i = 0; i < 4; ++i) v |= rd16(c, B->pad_rep[i]);
    return v;
}
static void sound(Ps2Ctx* c, int se) {
    c->fpr[12] = rd32(c, B->se_volume);
    call(c, B->f_se_volume, 2, 0, 0, 0, 0);
    if (f32(rd32(c, B->se_volume)) > 0.0f) call(c, B->f_se, 4, 0, 0, se, 0);
}
static void open_page(Ps2Ctx* c) {
    dbz_page_open(); /* the window may have changed (F11, resized) */
    values_again(c, -1);
    where = PAGE;
    cur = 0;
    tick = 0;
}
/* 1: the player leaves the page */
static int page_input(Ps2Ctx* c) {
    const unsigned e = edges(c), r = repeats(c);
    if (e & B->back) return 1;
    if (r & (B_UP | B_DOWN)) {
        cur = (cur + ((r & B_DOWN) ? 1 : DBZ_PAGE_ROWS - 1)) % DBZ_PAGE_ROWS;
        sound(c, 2);
    } else if (r & (B_LEFT | B_RIGHT)) {
        const int also = dbz_page_change(cur, (r & B_RIGHT) ? 1 : -1);
        if (also) value_row(c, labels(c), DBZ_PAGE_SCALE);
        values_again(c, cur);
        sound(c, 2);
    }
    return 0;
}

/* ---- Budokai 2 */
#define ITEMS 2
static uint32_t item(Ps2Ctx* c, int i) { return rd32(c, B->b2_items + 4 * (uint32_t)i); }
static void state(Ps2Ctx* c, int i, int st, int anim) { call(c, B->f_state, 3, (int32_t)item(c, i), st, anim, 0); }
static void help2(Ps2Ctx* c, int id) { call(c, B->f_help, 2, (int32_t)rd32(c, gp(c, B->b2_msg)), id, 0, 0); }
/* The game has no message for our line: the bubble closes, with its own
   animation, rather than staying empty. */
static void bubble2(Ps2Ctx* c, int open) {
    call(c, B->f_state, 3, (int32_t)rd32(c, gp(c, B->b2_bubble)), open ? 1 : 3, open ? 0x12 : 0x14, 0);
}

static void ctl2(Ps2Ctx* c) {
    const uint32_t task = (uint32_t)c->gpr[4][0];
    const uint32_t cursor = gp(c, B->b2_cursor);
    if (where == PAGE) {
        if (!page_input(c)) return;
        sound(c, 5);
        for (int i = 0; i < ITEMS; ++i) state(c, i, 1, 0x87);
        call(c, B->f_state, 3, (int32_t)rd32(c, gp(c, B->b2_roshi)), 1, 0x15, 0);
        where = BACK;
        tick = 0;
        return;
    }
    if (where == BACK) {
        if (rd32(c, item(c, 0) + 0x30) == 1) return; /* still appearing */
        where = LIST;
        third = 1;
        tick = 0;
        return;
    }
    if (!ready(c)) { third = 0; orig[O_CTL](c); return; }
    const unsigned e = edges(c), r = repeats(c);
    const int now = third ? 2 : (int8_t)*mem(c, cursor);
    if (!(e & (B->ok | B->back)) && (r & (B_UP | B_DOWN))) {
        const int next = (now + ((r & B_UP) ? 2 : 1)) % 3;
        if (now < 2) state(c, now, 6, 0x8c);
        if (next < 2) { *mem(c, cursor) = (uint8_t)next; state(c, next, 7, 0x8d); }
        third = next == 2;
        tick = 0;
        sound(c, 2);
        help2(c, next < 2 ? 0x12 + next : -1);
        if ((now == 2) != (next == 2)) bubble2(c, next < 2);
        return;
    }
    if (third && (e & B->ok)) {
        for (int i = 0; i < ITEMS; ++i) state(c, i, 5, 0x8b);
        /* Roshi leaves, as at the end of the options */
        call(c, B->f_state, 3, (int32_t)rd32(c, gp(c, B->b2_roshi)), 3, 0x17, 0);
        sound(c, 3);
        open_page(c);
        return;
    }
    if (e & (B->ok | B->back)) {
        if (third) bubble2(c, 1);
        third = 0;
    }
    c->gpr[4][0] = (uint64_t)(int64_t)(int32_t)task;
    orig[O_CTL](c);
}

/* a part of one of our pictures, centred at (x, y) or from its left */
static void part2(Ps2Ctx* c, int tex, float v, float h, float x, float y, float w, float light_, float alpha) {
    const uint32_t s = OUR_SCRATCH;
    wrf(c, s, 0.0f); wrf(c, s + 4, -floorf(h / 2)); wrf(c, s + 8, w - 1); wrf(c, s + 12, h - floorf(h / 2) - 1);
    wr32(c, s + 0x40, 0); wrf(c, s + 0x44, 1.0f); wrf(c, s + 0x48, 1.0f); wr32(c, s + 0x4c, 0);
    wrf(c, s + 0x50, x); wrf(c, s + 0x54, y); wrf(c, s + 0x58, 1000.0f); wrf(c, s + 0x5c, 1.0f);
    wr32(c, s + 0x80, 0); wr32(c, s + 0x84, (uint32_t)tex); wr32(c, s + 0x88, 0x44); wr32(c, s + 0x8c, 0xffffff);
    for (uint32_t i = 0; i < 3; ++i) wrf(c, s + 0x90 + 4 * i, light_);
    wrf(c, s + 0x9c, alpha);
    wrf(c, s + 0xa0, 0.0f); wrf(c, s + 0xa4, v); wrf(c, s + 0xa8, w - 1); wrf(c, s + 0xac, v + h - 1);
    wr32(c, gp(c, B->b2_z), 0);
    const uint32_t node = call(c, B->f_node, 4, (int32_t)s, 0, (int32_t)(s + 0x40), (int32_t)(s + 0x80));
    if (node >= 0x100000u && node < PS2_RAM_SIZE - 0x60u) wr16(c, node + 0x18, (uint16_t)tex);
}
static void sprite2(Ps2Ctx* c, int tex, int row, float x, float y, float w, float light_, float alpha) {
    part2(c, tex, row < 0 ? 0.0f : (float)(row * PITCH), row < 0 ? 32.0f : (float)PITCH, x, y, w, light_, alpha);
}

/* the chosen line hops like the game's (its animation 0x88) */
static float hop(void) {
    const float p = (float)(tick % 20u);
    return p < 10.0f ? -0.2f * p : -0.2f * (20.0f - p);
}

static void draw2(Ps2Ctx* c) {
    orig[O_DRAW](c);
    if (!font || !ready_arc || labels(c) != ready_arc) { where = LIST; return; }
    ++tick;
    const uint32_t a = item(c, 0), b = item(c, 1);
    if (!a || !b) { where = LIST; return; }
    /* the Screen list is on: its two lines and nothing else */
    const uint32_t sb = rd32(c, b + 0x30), an = rd32(c, b + 0x3c);
    const int list = rd32(c, a + 0x40) == 0x37 && rd32(c, b + 0x40) == 0x38 && sb != 0;
    float alpha = where == PAGE ? 0.0f : 1.0f;
    if (an == 0x87) alpha = fminf(1.0f, f32(rd32(c, b + 0x34)) / 10.0f);
    if (an == 0x8b || an == 0x8a || an == 0x8e) alpha = fmaxf(0.0f, 1.0f - f32(rd32(c, b + 0x34)) / 10.0f);
    if (!list && where != PAGE) {
        where = LIST;
        if (!sb) third = 0;
        return;
    }
    call(c, B->f_bind, 2, (int32_t)our_arc(), 0x2000, 0, 0);
    if (list && alpha > 0.0f) {
        const int on = third && where == LIST;
        sprite2(c, T_LINE, -1, 320.0f - line_w / 2, 216.0f + (on ? hop() : 0.0f), fminf(line_w + 4, PIC_W), on ? 1.0f : 0.5f, alpha);
    }
    if (where == PAGE && tick > 8) {
        const float al = fminf(1.0f, (float)(tick - 8) / 10.0f);
        for (int i = 0; i < DBZ_PAGE_ROWS; ++i) {
            const float y = 98.0f + 27.0f * (float)i + (i == cur ? hop() : 0.0f), on = i == cur ? 1.0f : 0.5f;
            sprite2(c, T_ROWS, i, 132.0f, y, ROWS_W, on, al);
            sprite2(c, T_VALUES, i, 322.0f, y, VALUES_W + 4, on, al);
        }
    }
}

/* ---- Budokai 3 */
static uint32_t state3(Ps2Ctx* c) { return rd32(c, gp(c, B->b3_state)); }
static void ctl3(Ps2Ctx* c) {
    const uint32_t s = state3(c);
    if (where == PAGE) {
        if (!page_input(c)) return;
        sound(c, 5);
        where = LIST;
        wr32(c, s + B->st.line, 2);
        wr32(c, s + B->st.time, 0);
        return;
    }
    if (!ready(c)) { orig[O_CTL](c); return; }
    const unsigned e = edges(c), r = repeats(c);
    const uint32_t now = rd32(c, s + B->st.line);
    if (!(e & (B->ok | B->back)) && (r & (B_UP | B_DOWN))) {
        wr32(c, s + B->st.line, (now + ((r & B_UP) ? 2 : 1)) % 3);
        sound(c, 2);
        return;
    }
    if (now == 2 && (e & B->ok)) {
        sound(c, 3);
        call(c, B->f_say, 1, -1, 0, 0, 0);
        open_page(c);
        return;
    }
    orig[O_CTL](c);
}

/* a shape of the game's menu, as it draws them; moved by dy */
static void shape3(Ps2Ctx* c, uint32_t s, uint32_t off, uint32_t colour, float dy) {
    const uint32_t obj = rd32(c, s + off), v = OUR_SCRATCH;
    if (obj < 0x100000u || obj >= PS2_RAM_SIZE - 0x80u) return;
    call(c, B->f_push, 1, 0, 0, 0, 0);
    call(c, B->f_push, 1, 0, 0, 0, 0);
    if (dy != 0.0f) {
        wr32(c, v, 0); wrf(c, v + 4, dy); wr32(c, v + 8, 0); wrf(c, v + 12, 1.0f);
        call(c, B->f_move, 1, (int32_t)v, 0, 0, 0);
    }
    const uint32_t arc = rd32(c, s + B->st.arc);
    wr32(c, gp(c, B->b3_cur_arc), arc);
    wr32(c, gp(c, B->b3_cur_arc + 4), 0);
    wr32(c, gp(c, B->b3_cur_arc + 8), 0);
    call(c, B->f_arc, 2, (int32_t)arc, 0, 0, 0);
    wr32(c, gp(c, B->b3_mode), 0);
    c->fpr[12] = u32f(1.0f);
    call(c, B->f_anim, 1, (int32_t)obj, 0, 0, 0);
    call(c, B->f_pop, 0, 0, 0, 0, 0);
    if (colour) memcpy(mem(c, rd32(c, obj + 0x30) + 0x50), mem(c, colour), 16);
    call(c, B->f_shape, 1, (int32_t)obj, 0, 0, 0);
    call(c, B->f_pop, 0, 0, 0, 0, 0);
}

enum { NODES3 = 2 * DBZ_PAGE_ROWS + 1 };
static int nodes3;
/* One picture of ours in the game's list, sorted and drawn with its own at the
   end of the frame (drawn at once, it would come before the background). */
static void part3(Ps2Ctx* c, uint32_t arc, int tex, float v, float h, float x, float y, float w, uint32_t colour, float depth) {
    const uint32_t count = gp(c, B->b3_count), list = rd32(c, gp(c, B->b3_list)), n = rd32(c, count);
    if (nodes3 >= NODES3 || n >= 1024 || list < 0x100000u || list >= PS2_RAM_SIZE - 0x2000u) return;
    const uint32_t node = OUR_SCRATCH + 0x200 + 0x60 * (uint32_t)nodes3++;
    memset(mem(c, node), 0, 0x60);
    wr32(c, node + 4, 1); wr32(c, node + 8, 1); wr32(c, node + 12, 3);
    wr32(c, node + 0x10, arc); wr32(c, node + 0x18, (uint32_t)tex);
    wrf(c, node + 0x20, x); wrf(c, node + 0x24, y); wrf(c, node + 0x2c, 1.0f);
    wrf(c, node + 0x34, -floorf(h / 2)); wrf(c, node + 0x38, w); wrf(c, node + 0x3c, h - floorf(h / 2));
    wrf(c, node + 0x44, v); wrf(c, node + 0x48, w); wrf(c, node + 0x4c, v + h);
    memcpy(mem(c, node + 0x50), mem(c, colour), 16);
    wr32(c, list + 8 * n, node); wrf(c, list + 8 * n + 4, depth);
    wr32(c, count, n + 1);
}
static void sprite3(Ps2Ctx* c, int tex, int row, float x, float y, float w, uint32_t colour) {
    /* 0: the depth of the game's texts */
    part3(c, our_arc(), tex, row < 0 ? 0.0f : (float)(row * PITCH), row < 0 ? 32.0f : (float)PITCH, x, y, w, colour, 0.0f);
}

static void draw3(Ps2Ctx* c) {
    const uint32_t s = state3(c);
    const int ours = font && rd32(c, s + B->st.tab) == 3 && ready_arc == rd32(c, s + B->st.arc);
    if (!ours) { where = LIST; orig[O_DRAW](c); return; }
    ++tick;
    const uint32_t bright = s + B->st.colour, dim = bright + 0x10;
    if (where != PAGE) orig[O_DRAW](c);
    else shape3(c, s, B->st.title, bright, 0.0f);
    nodes3 = 0;
    if (where != PAGE) {
        const int in = rd32(c, s + B->st.ctl) == B->f_ctl;
        sprite3(c, T_LINE, -1, 275.0f, 301.0f, fminf(line_w + 4, PIC_W), in && rd32(c, s + B->st.line) == 2 ? bright : dim);
    } else {
        for (int i = 0; i < DBZ_PAGE_ROWS; ++i) {
            const float y = 163.0f + 24.0f * (float)i;
            sprite3(c, T_ROWS, i, 283.0f, y, ROWS_W - 6, i == cur ? bright : dim);
            sprite3(c, T_VALUES, i, 436.0f, y, VALUES_W - 24, i == cur ? bright : dim);
        }
    }
}

/* the bar behind the chosen line follows the page's rows */
static void bar3(Ps2Ctx* c) {
    const uint32_t s = state3(c);
    if (where != PAGE || rd32(c, s + B->st.tab) != 3) { orig[O_BAR](c); return; }
    shape3(c, s, B->st.bar, 0, 163.0f - 218.0f + 24.0f * (float)cur);
}

/* the background's first picture is the speech bubble: gone during the page */
static void back3(Ps2Ctx* c) {
    const uint32_t s = state3(c), v = OUR_SCRATCH + 0x100;
    if (where != PAGE || rd32(c, s + B->st.tab) != 3) { orig[O_BACK](c); return; }
    for (uint32_t i = 0; i < 3; ++i) wrf(c, v + 4 * i, 1.0f);
    wrf(c, v + 12, fmaxf(0.0f, 0.78f * (1.0f - (float)tick / 10.0f)));
    shape3(c, s, B->st.bubble, v, 0.0f);
}

/* DEC-200: Budokai 2 draws its picture with all its lines, then, at each
 * VBLANK, halves it into the buffer shown: the average of two lines, from
 * line 0 for a field and from line 1 for the other, which a television
 * interleaves. Shown progressively, the whole picture went up and down by a
 * line 60 times a second. Both fields now start at line 0: the packet is
 * filled as the game does for that field, and the game told not to.
 * FR : l'image ne monte et ne descend plus d'une ligne a chaque trame. */
static void flip2(Ps2Ctx* c) {
    uint8_t* on = mem(c, gp(c, B->flip_on));
    const uint8_t was = *on;
    const uint32_t lines = rd32(c, gp(c, B->flip_lines)), p = B->flip_packet;
    if (was && lines != rd32(c, gp(c, B->flip_shown))) {
        wr16(c, p + 0xb2u, 0);
        wr16(c, p + 0xd2u, (uint16_t)(lines << 4));
        wr16(c, p + 0x102u, 0x10);
        wr16(c, p + 0x122u, (uint16_t)((lines << 4) + 0x10u));
    }
    *on = 0;
    orig[O_FLIP](c);
    *on = was;
}

/* ---- DEC-209: an EXIT entry in the start menu
 * The menu keeps its own lines and its own code; ours is one more line below
 * them, drawn in the colours of the label above it, with its sentence in the
 * bubble. While it is the chosen one, the game's function runs without
 * buttons. With "Continue" shown, the lines are brought closer together. */
#define TITLE_MEM 0x01f44000u
#define TITLE_END 0x01f48000u
enum { TT_ENTRY, TT_HELP, TT_COUNT, TT_H = 40, TT_HELP_H = 32 };
static int title_ok, title_on, title_n, title_mem; /* title_mem as mem_ok */
static uint32_t title_arc_, title_lang = 99;
static unsigned title_tick;
static float title_help;
static Ps2Fn orig_title[3];

static float title_line(Line* o, const char* s, float cap, float r, float sx) {
    const float k = cap / (14.8f + 2.0f * r), kx = k * sx;
    memset(o, 0, sizeof *o);
    float x = 4.0f;
    for (; *s; ++s) {
        const float bw = dbz_page_title_width(*s);
        if (*s != ' ')
            for (int y = 0; y < LINE_H; ++y)
                for (int i = -2; i < (int)(bw * kx) + 3; ++i) {
                    int hits = 0;
                    for (int a = 0; a < 16; ++a)
                        hits += dbz_page_title_letter(*s, ((float)((int)x + i) + ((float)(a & 3) + 0.5f) / 4.0f - x) / kx,
                                                      ((float)(y - UP) + ((float)(a >> 2) + 0.5f) / 4.0f) / k + 16.4f + r, r);
                    const int dx = (int)x + i;
                    if (dx >= 0 && dx < 2 * PIC_W) o->cov[y][dx] = fminf(1.0f, o->cov[y][dx] + (float)hits / 16.0f);
                }
        x += bw * kx + (r > 1.3f ? 0.11f : 0.07f) * cap * sx;
        if (x >= 2 * PIC_W - 32) break;
    }
    return o->w = x;
}

static int title_ready(Ps2Ctx* c, uint32_t arc) {
    const uint32_t lang = B->region == DBZ_REGION_JAP ? 5u : (uint32_t)(dbz_language_shown(c) < 0 ? 0 : dbz_language_shown(c));
    if (title_arc_ == arc && title_lang == lang) return title_mem > 0;
    if (!title_mem) {
        title_mem = scratch_free(c) ? 1 : -1;
        for (uint32_t a = TITLE_MEM; a < TITLE_END; a += 4)
            if (rd32(c, a)) title_mem = -1;
        if (title_mem < 0) fprintf(stderr, "dbz graft: memory for EXIT in use, start menu left as the game's\n");
    }
    const int b2 = B->game == 2;
    const Letter23 like = b2 ? (Letter23){'N', 1, 0, 1, 31, 20} : (Letter23){'N', 41, 0, 1, 32, 22};
    static Look look;
    if (title_mem < 0 || !look_of(c, arc, &like, &look)) return 0;
    static uint8_t px[TT_COUNT][PIC_W * TT_H / 2], ink_pal[64];
    const float cap = 20.0f, r = b2 ? 1.55f : 1.6f, sx = b2 ? 1.4f : 1.14f;
    const char* const word = dbz_page_exit_word((int)lang, 0);
    clear(px[TT_ENTRY], sizeof px[0], &look);
    float w = title_line(&scratch_line, word, cap, r, sx);
    if (w > 200.0f) w = title_line(&scratch_line, word, cap, r, sx * 196.0f / w);
    outline_more = 1.0f;
    colour_line(&scratch_line, &look, px[TT_ENTRY], TT_H, (int)((float)PIC_W - w) / 2, b2 ? 31 : 30, cap);
    outline_more = 0.0f;
    /* the sentence: dark on the bubble, 16 steps of opacity */
    for (int i = 0; i < 16; ++i) {
        ink_pal[4 * i] = ink_pal[4 * i + 1] = ink_pal[4 * i + 2] = 0x14;
        ink_pal[4 * i + 3] = (uint8_t)(i * 128 / 15);
    }
    memset(px[TT_HELP], 0, sizeof px[0]);
    w = title_line(&scratch_line, dbz_page_exit_word((int)lang, 1), b2 ? 13.0f : 15.0f, b2 ? 1.05f : 1.2f, b2 ? 0.86f : 0.95f);
    const int x0 = (int)((float)PIC_W - w) / 2;
    for (int y = 0; y < LINE_H; ++y)
        for (int x = 0; x < (int)w + 4; ++x)
            if (x0 + x >= 0 && x0 + x < PIC_W)
                px[TT_HELP][(y * PIC_W + x0 + x) / 2] |= (uint8_t)((int)(scratch_line.cov[y][x] * 15.0f + 0.5f) << (4 * ((x0 + x) & 1)));
    const Pic23 p[TT_COUNT] = {{TT_H, px[TT_ENTRY], look.pal}, {TT_HELP_H, px[TT_HELP], ink_pal}};
    put_archive(c, TITLE_MEM, p, TT_COUNT);
    title_arc_ = arc;
    title_lang = lang;
    fprintf(stderr, "dbz graft: EXIT in the start menu of Budokai %d, language %u (DEC-209)\n", B->game, lang);
    return 1;
}

/* the game's function with no button pressed */
static void title_mute(Ps2Ctx* c, Ps2Fn fn) {
    uint16_t was[6];
    for (int i = 0; i < 6; ++i) {
        const uint32_t a = i < 2 ? B->pad_edge[i] : B->pad_rep[i - 2];
        was[i] = rd16(c, a);
        wr16(c, a, 0);
    }
    fn(c);
    for (int i = 0; i < 6; ++i) wr16(c, i < 2 ? B->pad_edge[i] : B->pad_rep[i - 2], was[i]);
}
/* 1 when the move leaves the game's lines for ours */
static int title_enter(Ps2Ctx* c, int cursor) {
    const unsigned r = repeats(c);
    if (edges(c) & (B->ok | B->back)) return 0;
    return (r & B_UP) ? cursor == 0 : (r & B_DOWN) ? cursor == title_n - 1 : 0;
}

/* Budokai 2: the lines are objects that draw themselves, at the place their
 * label node gives (11 and 12: the second and the third) */
static uint32_t title_item(Ps2Ctx* c, int i) { return rd32(c, B->t_items + 4 * (uint32_t)i); }
static void title_state(Ps2Ctx* c, int i, int st, int anim) { call(c, B->f_state, 3, (int32_t)title_item(c, i), st, anim, 0); }
static void title_message(Ps2Ctx* c, int id) { call(c, B->f_help, 2, (int32_t)rd32(c, gp(c, B->t_msg)), id, 0, 0); }
static uint32_t node2(Ps2Ctx* c, uint32_t obj, uint32_t i) { /* the first place of node i */
    const uint32_t spr = rd32(c, obj + 0x4c);
    if (spr < 0x100000u || spr >= PS2_RAM_SIZE - 0x2000u) return 0;
    const uint32_t p = rd32(c, spr + 0x10 + 64 * i + 0x34);
    return p >= 0x100000u && p < PS2_RAM_SIZE - 0x40u ? p : 0;
}
static int title2(Ps2Ctx* c, Ps2Fn fn) {
    const uint32_t task = (uint32_t)c->gpr[4][0], st = rd32(c, task + 0x30);
    if (st == 0) {
        title_on = title_ok = 0;
        title_help = 0.0f;
        fn(c);
    }
    title_n = (int)rd32(c, task + 0x34);
    const uint32_t a = title_item(c, 0), labels2 = rd32(c, gp(c, B->t_labels));
    title_ok = a && (title_n == 2 || title_n == 3) && title_ready(c, labels2);
    if (title_ok) {
        const uint32_t second = node2(c, a, 11), last = node2(c, a, 12);
        const float pitch = title_n == 3 ? 38.0f : 48.0f;
        if (second && last) {
            wrf(c, second + 0x14, 108.0f + pitch);
            wrf(c, last + 0x14, 108.0f + 2.0f * pitch);
        }
    }
    if (st == 0) return 1;
    uint8_t* const cursor = mem(c, gp(c, B->t_cursor));
    if (title_ok && st == 2) {
        const unsigned e = edges(c), r = repeats(c);
        if (title_on) {
            if (e & B->ok) return 2;
            if (e & B->back) {
                c->gpr[4][0] = (uint64_t)(int64_t)(int32_t)task;
                fn(c);
                title_state(c, (int8_t)*cursor, 5, 7); /* leaves as the lines not chosen */
            } else if (r & (B_UP | B_DOWN)) {
                *cursor = (r & B_UP) ? (uint8_t)(title_n - 1) : 0;
                title_on = 0;
                title_state(c, *cursor, 7, 9);
                title_message(c, *cursor);
                sound(c, 2);
            }
            return 1;
        }
        if (title_enter(c, (int8_t)*cursor)) {
            title_state(c, (int8_t)*cursor, 6, 8);
            title_message(c, -1);
            title_on = 1;
            title_tick = 0;
            sound(c, 2);
            return 1;
        }
    }
    c->gpr[4][0] = (uint64_t)(int64_t)(int32_t)task;
    fn(c);
    return 1;
}
static void title_item2(Ps2Ctx* c) {
    const uint32_t obj = (uint32_t)c->gpr[4][0];
    orig_title[0](c);
    if (!title_ok || obj != title_item(c, 0) || !rd32(c, obj + 0x30) || rd32(c, obj + 0x48) != title_arc_) return;
    const uint32_t an = rd32(c, obj + 0x3c);
    const float t = f32(rd32(c, obj + 0x34));
    float alpha = an == 3 ? t / 20.0f : an == 6 || an == 7 ? 1.0f - t / 10.0f : 1.0f;
    alpha = fmaxf(0.0f, fminf(1.0f, alpha));
    ++title_tick;
    title_help = fmaxf(0.0f, fminf(1.0f, title_help + (title_on ? 0.1f : -0.2f)));
    call(c, B->f_bind, 2, (int32_t)TITLE_MEM, 0x2000, 0, 0);
    const float y = 108.0f + (title_n == 3 ? 3.0f * 38.0f : 2.0f * 48.0f);
    if (alpha > 0.0f) {
        const float p = (float)(title_tick % 20u);
        part2(c, TT_ENTRY, 0.0f, TT_H, 192.0f, y + (title_on ? -0.3f * (p < 10.0f ? p : 20.0f - p) : 0.0f), PIC_W, title_on ? 1.0f : 0.5f, alpha);
        if (title_help > 0.0f) part2(c, TT_HELP, 0.0f, TT_HELP_H, 400.0f - PIC_W / 2, 320.0f, PIC_W, 1.0f, title_help * alpha);
    }
}

/* Budokai 3: one function draws the whole menu; a line's place is in its
 * animation (0x3f .. 0x41 with "Continue", 0x6e and 0x6f without) */
static uint32_t title_place(Ps2Ctx* c, uint32_t anim) {
    if (anim < 0x100000u || anim >= PS2_RAM_SIZE - 0x200u) return 0;
    const uint32_t k = rd32(c, anim + 4);
    const uint32_t p = k >= 0x100000u && k < PS2_RAM_SIZE - 0x40u ? rd32(c, k + 0x1c) : 0;
    return p >= 0x100000u && p < PS2_RAM_SIZE - 0x40u && f32(rd32(c, p)) == 394.0f ? p : 0;
}
static void title_draw3(Ps2Ctx* c, uint32_t s, Ps2Fn fn, int mute) {
    const uint32_t a0 = (uint32_t)c->gpr[4][0], list = rd32(c, rd32(c, s) + 0x1c);
    const uint32_t first = title_n == 2 ? 0x6e : 0x3f, slot = list + 4 * (first + (uint32_t)title_n), was = rd32(c, slot);
    const float top = title_n == 2 ? 152.0f : 142.0f, pitch = title_n == 2 ? 51.0f : 44.0f, y = top + pitch * (float)title_n;
    for (uint32_t i = 0; i < (uint32_t)title_n; ++i) {
        const uint32_t p = title_place(c, rd32(c, list + 4 * (first + i)));
        if (p) wrf(c, p + 4, top + pitch * (float)i);
    }
    title_help = fmaxf(0.0f, fminf(1.0f, title_help + (title_on ? 0.1f : -0.2f)));
    const float fade = f32(rd32(c, s + B->t3.fade)), in = f32(rd32(c, s + B->t3.time)) / 20.0f;
    const float alpha = fmaxf(0.0f, fminf(1.0f, fade)) * fmaxf(0.0f, fminf(1.0f, in));
    nodes3 = 0;
    if ((rd16(c, s + B->t3.flags) & 0x100u) && alpha > 0.0f) {
        const uint32_t v = OUR_SCRATCH + 0x140;
        for (uint32_t i = 0; i < 3; ++i) { wrf(c, v + 4 * i, title_on ? 1.0f : 0.5f); wrf(c, v + 16 + 4 * i, 1.0f); }
        wrf(c, v + 12, alpha);
        wrf(c, v + 28, alpha * title_help);
        part3(c, TITLE_MEM, TT_ENTRY, 0.0f, TT_H, 394.0f - PIC_W / 2, y, PIC_W, v, 500.0f);
        if (title_help > 0.0f) part3(c, TITLE_MEM, TT_HELP, 0.0f, TT_HELP_H, 384.0f - PIC_W / 2, 379.0f, PIC_W, v + 16, 0.0f);
    }
    /* the bar and Giru follow the cursor: on our line, a copy of the third
       animation, moved, answers for it (that place of the list is read once,
       when the object at 0x28 is made) */
    const uint32_t from = rd32(c, list + 4 * 0x41), to = OUR_SCRATCH + 0xc00;
    const int moved = title_on && title_place(c, from) && (title_n == 2 || rd32(c, s + 0x28));
    uint8_t* const cursor = mem(c, s + B->t3.cursor);
    if (moved) {
        memcpy(mem(c, to), mem(c, from), 0xd0);
        for (uint32_t i = 0; i < 0xd0; i += 4) {
            const uint32_t x = rd32(c, to + i);
            if (x >= from && x < from + 0xd0) wr32(c, to + i, x - from + to);
        }
        wrf(c, title_place(c, to) + 4, y);
        wr32(c, slot, to);
        *cursor = (uint8_t)title_n;
    }
    c->gpr[4][0] = (uint64_t)(int64_t)(int32_t)a0;
    if (mute) title_mute(c, fn);
    else fn(c);
    if (moved) {
        wr32(c, slot, was);
        if (*cursor == title_n) *cursor = (uint8_t)(title_n - 1);
    }
}
static int title3(Ps2Ctx* c, Ps2Fn fn) {
    const uint32_t s = rd32(c, (uint32_t)c->gpr[4][0] + 0x34);
    if (s < 0x100000u || s >= PS2_RAM_SIZE - 0x100u) return 0;
    static uint32_t shown;
    uint8_t* const cursor = mem(c, s + B->t3.cursor);
    title_n = *mem(c, s + B->t3.count);
    if (shown != s || f32(rd32(c, s + B->t3.time)) < 1.0f) title_on = 0; /* the menu opens */
    shown = s;
    title_ok = (title_n == 2 || title_n == 3) && title_ready(c, rd32(c, s + 4));
    if (!title_ok) return 0;
    const unsigned e = edges(c), r = repeats(c);
    const uint32_t a0 = (uint32_t)c->gpr[4][0], bubble = rd32(c, s + B->t3.bubble);
    if (title_on && (e & B->ok)) return 2;
    if (title_on && (e & B->back)) {
        title_draw3(c, s, fn, 0);
        return 1;
    }
    if (title_on && (r & (B_UP | B_DOWN))) {
        title_on = 0;
        *cursor = (r & B_UP) ? 0 : (uint8_t)(title_n - 1); /* one move away */
        title_draw3(c, s, fn, 0);
        return 1;
    }
    if (!title_on && title_enter(c, *cursor)) {
        title_on = 1;
        if (bubble >= 0x100000u && bubble < PS2_RAM_SIZE - 0x80u) wr32(c, bubble + 0x3c, 0xffffffffu);
        *mem(c, s + B->t3.voice) = 3; /* nothing more to say */
        sound(c, 2);
        c->gpr[4][0] = (uint64_t)(int64_t)(int32_t)a0;
    }
    title_draw3(c, s, fn, title_on);
    return 1;
}
static void title_leave(Ps2Ctx* c, Ps2Fn fn) {
    const uint32_t s = rd32(c, (uint32_t)c->gpr[4][0] + 0x34);
    if (title_ok && s >= 0x100000u && s < PS2_RAM_SIZE - 0x100u && rd32(c, s + 4) == title_arc_) title_draw3(c, s, fn, 0);
    else fn(c);
}
static void title_wait3(Ps2Ctx* c) { title_leave(c, orig_title[0]); }
static void title_fade3(Ps2Ctx* c) { title_leave(c, orig_title[1]); }
static void title_ask3(Ps2Ctx* c) { title_leave(c, orig_title[2]); }

static int title_installed;
int dbz23_has_title(void) { return title_installed; }
int dbz23_title(Ps2Ctx* c, Ps2Fn fn) { return B->game == 2 ? title2(c, fn) : title3(c, fn); }

/* ---- install */
static void ctl(Ps2Ctx* c) { B->game == 2 ? ctl2(c) : ctl3(c); }
static void draw(Ps2Ctx* c) { B->game == 2 ? draw2(c) : draw3(c); }

int dbz23_game(void) { return B ? B->game : 0; }
/* no use of it yet: the European versions confirm with cross everywhere */
int dbz23_in_fight(void) { return 0; }
uint64_t dbz23_fight_vblanks(void) { return 0; }
int dbz23_region(void) { return B ? B->region : -1; }

/* the 3D scenes seen wider, as in Budokai 1: the camera blocks (ax, ay,
 * 2048.0, 2048.0; checked before any write) get a smaller horizontal scale */
void dbz23_vblank(Ps2Ctx* c) {
    if (!B) return;
    const int aspect = dbz_page_aspect();
    const float want = aspect == 1 ? B->cam * 0.75f : aspect == 2 ? B->cam * (4.0f / 3.0f) / 1.6f : B->cam;
    if (!aspect && !wide_set) return;
    for (int i = 0; i < 3; ++i) {
        const uint32_t a = B->cams[i];
        if (!a || rd32(c, a + 8) != 0x45000000u || rd32(c, a + 12) != 0x45000000u) continue;
        const float ax = f32(rd32(c, a));
        const int ours = fabsf(ax - B->cam * 0.75f) < 1e-3f || fabsf(ax - B->cam / 1.2f) < 1e-3f;
        if (fabsf(ax - want) < 1e-4f || !(ours || fabsf(ax - B->cam) < 1e-3f)) continue;
        wrf(c, a, want);
    }
    wide_set = aspect != 0;
}

int dbz23_install(Ps2Ctx* c, const DbzHost* h) {
    const Build23* b = NULL;
    for (size_t i = 0; i < sizeof builds23 / sizeof builds23[0] && !b; ++i) {
        b = &builds23[i];
        for (int k = 0; k < 4 && b && b->code[k].hi; ++k)
            if (fnv(c->ram + b->code[k].lo, b->code[k].hi - b->code[k].lo) != b->code[k].fnv) b = NULL;
    }
    if (!b) return 0;
    Ps2Override ov[O_COUNT] = {{b->f_ctl, ctl}, {b->f_draw, draw}, {b->f_bar, bar3}, {b->f_back, back3}};
    size_t n = b->game == 3 ? O_COUNT : 2;
    if (b->f_flip && fnv(c->ram + b->flip.lo, b->flip.hi - b->flip.lo) == b->flip.fnv) ov[n++] = (Ps2Override){b->f_flip, flip2};
    Ps2Fn got[O_COUNT] = {0};
    Ps2FuncEntry* t = ps2_override_table(c->funcs, c->func_count, ov, n, got);
    int ok = t != NULL;
    for (size_t i = 0; ok && i < n; ++i) ok = got[i] != NULL;
    if (!ok) { free(t); return 0; }
    memcpy(orig, got, sizeof orig);
    free(table);
    table = t;
    c->funcs = t;
    B = b;
    title_installed = 0;
    title_lang = 99;
    title_mem = 0;
    if (b->t_code.hi && fnv(c->ram + b->t_code.lo, b->t_code.hi - b->t_code.lo) == b->t_code.fnv) {
        const Ps2Override tv[3] = {{b->t_fn[0], b->game == 2 ? title_item2 : title_wait3}, {b->t_fn[1], title_fade3}, {b->t_fn[2], title_ask3}};
        const size_t m = b->game == 2 ? 1 : 3;
        Ps2Fn g2[3] = {0};
        t = ps2_override_table(c->funcs, c->func_count, tv, m, g2);
        if (t && g2[0] && (m == 1 || (g2[1] && g2[2]))) {
            memcpy(orig_title, g2, sizeof orig_title);
            free(table);
            table = t;
            c->funcs = t;
            title_installed = 1;
        } else {
            free(t);
        }
    }
    dbz_page_host(h);
    fprintf(stderr, "dbz graft: %s: graphics page in Options > Screen, wide 3D scenes (DEC-193)%s\n", b->name, b->game == 2 && n > 2 ? ", steady picture (DEC-200)" : "");
    return 1;
}
