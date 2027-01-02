/* FR : Messages poses sur l'image du jeu (trophee obtenu) et leur petit son (DEC-199). */
/* See ps2_toast.h. */
#include "host/ps2_toast.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps2_toast_font.inc"

/* ---- drawing: a picture of its own, in units of 1/480 of the height */
typedef struct Pic {
    uint32_t* px;
    size_t cap;
    uint32_t w, h;
    float ux, uy; /* pixels per unit */
} Pic;
typedef struct Rgb { float r, g, b; } Rgb;

static int pic_size(Pic* p, uint32_t w, uint32_t h) {
    if ((size_t)w * h > p->cap) {
        uint32_t* q = realloc(p->px, (size_t)w * h * 4u);
        if (!q) return 0;
        p->px = q;
        p->cap = (size_t)w * h;
    }
    p->w = w;
    p->h = h;
    return 1;
}
static void blend(uint32_t* d, Rgb c, float a) {
    const float k = 1.0f - a;
    const uint32_t v = *d;
    const uint32_t r = (uint32_t)(c.r * a + (float)(v & 255u) * k + 0.5f), g = (uint32_t)(c.g * a + (float)(v >> 8 & 255u) * k + 0.5f);
    const uint32_t b = (uint32_t)(c.b * a + (float)(v >> 16 & 255u) * k + 0.5f);
    *d = r | g << 8 | b << 16 | 0x80000000u;
}

/* nonzero winding coverage of one row, 5 lines per row, exact along x */
enum { SUB = 5, CROSS_MAX = 64 };
typedef struct Edge { float x0, y0, x1, y1; } Edge;
typedef struct Cross { float x; int dir; } Cross;
static Edge edges[2048];
static int nedges;
static void edge(float x0, float y0, float x1, float y1) {
    if (y0 != y1 && nedges < (int)(sizeof edges / sizeof edges[0])) edges[nedges++] = (Edge){x0, y0, x1, y1};
}
static void fill(Pic* p, Rgb c) {
    float y0 = 1e9f, y1 = -1e9f, x0 = 1e9f, x1 = -1e9f;
    for (int i = 0; i < nedges; ++i) {
        y0 = fminf(y0, fminf(edges[i].y0, edges[i].y1));
        y1 = fmaxf(y1, fmaxf(edges[i].y0, edges[i].y1));
        x0 = fminf(x0, fminf(edges[i].x0, edges[i].x1));
        x1 = fmaxf(x1, fmaxf(edges[i].x0, edges[i].x1));
    }
    const int ya = (int)fmaxf(0.0f, floorf(y0)), yb = (int)fminf((float)p->h, ceilf(y1));
    const int xa = (int)fmaxf(0.0f, floorf(x0)), xb = (int)fminf((float)p->w, ceilf(x1));
    if (xb <= xa) return;
    float* cov = malloc((size_t)(xb - xa) * sizeof *cov);
    if (!cov) return;
    for (int y = ya; y < yb; ++y) {
        memset(cov, 0, (size_t)(xb - xa) * sizeof *cov);
        for (int s = 0; s < SUB; ++s) {
            const float yy = (float)y + ((float)s + 0.5f) / (float)SUB;
            Cross t[CROSS_MAX];
            int n = 0;
            for (int i = 0; i < nedges && n < CROSS_MAX; ++i) {
                const Edge* e = &edges[i];
                const int down = e->y1 > e->y0;
                if (!(down ? yy >= e->y0 && yy < e->y1 : yy >= e->y1 && yy < e->y0)) continue;
                const Cross v = {e->x0 + (yy - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0), down ? 1 : -1};
                int k = n++;
                for (; k > 0 && t[k - 1].x > v.x; --k) t[k] = t[k - 1];
                t[k] = v;
            }
            int wind = 0;
            for (int i = 0; i + 1 < n; ++i) {
                wind += t[i].dir;
                if (!wind) continue;
                const float a = fmaxf(t[i].x, (float)xa), b = fminf(t[i + 1].x, (float)xb);
                for (int x = (int)a; x < xb && (float)x < b; ++x) {
                    const float l = fminf(b, (float)x + 1.0f) - fmaxf(a, (float)x);
                    if (l > 0.0f) cov[x - xa] += l / (float)SUB;
                }
            }
        }
        for (int x = xa; x < xb; ++x)
            if (cov[x - xa] > 0.004f) blend(&p->px[(size_t)y * p->w + (size_t)x], c, fminf(1.0f, cov[x - xa]));
    }
    free(cov);
}

static unsigned utf8(const char** s) {
    const uint8_t* p = (const uint8_t*)*s;
    unsigned v = p[0], n = v < 0x80 ? 1 : v < 0xe0 ? 2 : 3;
    for (unsigned i = 1; i < n; ++i)
        if ((p[i] & 0xc0) != 0x80) { *s += 1; return ' '; } /* broken text */
    if (n == 2) v = (v & 31u) << 6 | (p[1] & 63u);
    if (n == 3) v = (v & 15u) << 12 | (p[1] & 63u) << 6 | (p[2] & 63u);
    *s += n;
    return v;
}
/* the text with its baseline at (x, y), letters `size` units per em; drawn
 * when p is not NULL. Returns its width (units). */
static float text(Pic* p, const char* s, float x, float y, float size, Rgb c) {
    const float k = size / 2048.0f;
    const float from = x;
    nedges = 0;
    while (*s) {
        const unsigned ch = utf8(&s);
        int g = -1;
        for (int i = 0; i < (int)(sizeof toast_glyphs / sizeof toast_glyphs[0]); ++i)
            if (toast_glyphs[i].code == ch) g = i;
        if (g < 0) { x += 0.35f * size; continue; }
        if (p) {
            const int16_t(*q)[3] = &toast_points[toast_glyphs[g].first];
            for (int a = 0, n = toast_glyphs[g].count; a < n;) {
                int b = a;
                while (!(q[b][2] & 2)) ++b;
                const int m = b - a + 1;
                /* a contour: quadratic curves, points off the curve in a row
                 * have an implied one halfway */
#define PX(i) ((x + (float)q[a + (i) % m][0] * k) * p->ux)
#define PY(i) ((y - (float)q[a + (i) % m][1] * k) * p->uy)
#define ON(i) (q[a + (i) % m][2] & 1)
                int st = 0;
                while (st < m && !ON(st)) ++st;
                if (st < m) {
                    float cx = PX(st), cy = PY(st);
                    for (int i = st + 1; i <= st + m; ++i) {
                        if (ON(i)) { edge(cx, cy, PX(i), PY(i)); cx = PX(i); cy = PY(i); continue; }
                        const int next = ON(i + 1);
                        const float ex = next ? PX(i + 1) : (PX(i) + PX(i + 1)) * 0.5f, ey = next ? PY(i + 1) : (PY(i) + PY(i + 1)) * 0.5f;
                        float lx = cx, ly = cy;
                        for (int t = 1; t <= 5; ++t) {
                            const float u = (float)t / 5.0f, v = 1.0f - u;
                            const float nx = v * v * cx + 2 * u * v * PX(i) + u * u * ex, ny = v * v * cy + 2 * u * v * PY(i) + u * u * ey;
                            edge(lx, ly, nx, ny);
                            lx = nx;
                            ly = ny;
                        }
                        cx = ex;
                        cy = ey;
                        if (next) ++i;
                    }
                }
#undef PX
#undef PY
#undef ON
                a = b + 1;
            }
            fill(p, c); /* a letter at a time */
            nedges = 0;
        }
        x += (float)toast_glyphs[g].advance * k;
    }
    return x - from;
}

/* dark blue, lighter at the top, a gold line around */
static void panel(Pic* p) {
    const float W = (float)p->w / p->ux, H = (float)p->h / p->uy;
    for (uint32_t y = 0; y < p->h; ++y)
        for (uint32_t x = 0; x < p->w; ++x) {
            const float ux = ((float)x + 0.5f) / p->ux, uy = ((float)y + 0.5f) / p->uy;
            const float d = fminf(fminf(ux, W - ux), fminf(uy, H - uy)), t = uy / H;
            uint32_t* o = &p->px[(size_t)y * p->w + x];
            *o = 0x80000000u;
            blend(o, (Rgb){30.0f - 16.0f * t, 44.0f - 26.0f * t, 92.0f - 46.0f * t}, 1.0f);
            if (d < 2.2f) blend(o, (Rgb){250.0f, 176.0f - 50.0f * t, 32.0f}, 1.0f);
            else if (d < 3.2f) blend(o, (Rgb){8.0f, 10.0f, 24.0f}, 1.0f);
        }
}

/* a cup in a 24 x 24 box */
static int in_cup(float x, float y) {
    x = fabsf(x - 12.0f);
    if (y >= 2.0f && y < 3.8f) return x < 8.0f;
    if (y >= 3.0f && y < 14.0f) {
        const float t = (y - 3.0f) / 11.0f;
        if (x < 7.0f * sqrtf(1.0f - t * t * 0.96f)) return 1;
        const float d = hypotf(x - 7.0f, y - 7.0f);
        return d > 2.3f && d < 4.0f;
    }
    if (y >= 14.0f && y < 18.5f) return x < 1.7f;
    return y >= 18.5f && y < 22.0f && x < (y < 20.0f ? 4.5f : 6.5f);
}
static void cup(Pic* p, float x0, float y0, float size, int grade) {
    static const Rgb colour[4] = {{205, 127, 62}, {196, 204, 214}, {255, 200, 40}, {150, 214, 245}};
    const Rgb c = colour[grade & 3];
    const float k = 24.0f / size;
    for (uint32_t y = (uint32_t)(y0 * p->uy); y < p->h && (float)y < (y0 + size) * p->uy + 1; ++y)
        for (uint32_t x = (uint32_t)(x0 * p->ux); x < p->w && (float)x < (x0 + size) * p->ux + 1; ++x) {
            int hits = 0;
            float gx = 0;
            for (int a = 0; a < 16; ++a) {
                gx = (((float)x + ((float)(a & 3) + 0.5f) / 4.0f) / p->ux - x0) * k;
                hits += in_cup(gx, (((float)y + ((float)(a >> 2) + 0.5f) / 4.0f) / p->uy - y0) * k);
            }
            if (!hits) continue;
            const float s = gx < 9.0f ? 1.15f : gx > 15.0f ? 0.72f : 0.95f; /* light from the left */
            blend(&p->px[(size_t)y * p->w + x], (Rgb){fminf(255, c.r * s), fminf(255, c.g * s), fminf(255, c.b * s)}, (float)hits / 16.0f);
        }
}

/* ---- the trophies waiting: written by the game's thread, read by the one
 * that captures the pictures */
enum { QUEUE = 64, SHOWN = 240 /* pictures: 4 s at 60 Hz */, SLIDE = 14 };
static struct { char name[96]; int grade; } queue[QUEUE];
static _Atomic unsigned posted, taken;
static _Atomic int shape;
static _Atomic unsigned chimes; /* chimes asked */

void ps2_toast_aspect(int aspect) { atomic_store(&shape, aspect); }
void ps2_toast_trophy(const char* name, int grade) {
    const unsigned n = atomic_load(&posted);
    if (n - atomic_load(&taken) >= QUEUE) return;
    snprintf(queue[n % QUEUE].name, sizeof queue[0].name, "%s", name);
    queue[n % QUEUE].grade = grade;
    atomic_store(&posted, n + 1);
}

/* the panel: two copies, the one being read is not written */
typedef struct Panel { char line[3][96]; int n, place; } Panel;
static Panel panels[2];
static _Atomic unsigned panel_no; /* copy (n & 1), raised at each change */
static _Atomic unsigned panel_seen;
void ps2_toast_panel(const char* const* lines, int n, int place) {
    const unsigned no = atomic_load(&panel_no);
    Panel* b = &panels[(no + 1) & 1];
    if (!lines) n = 0;
    if (n > 3) n = 3;
    Panel v;
    memset(&v, 0, sizeof v);
    v.n = n;
    v.place = place;
    for (int i = 0; i < n; ++i) snprintf(v.line[i], sizeof v.line[i], "%s", lines[i] ? lines[i] : "");
    if (memcmp(&v, &panels[no & 1], sizeof v) == 0) return;
    if (atomic_load(&panel_seen) != no && no) return; /* not shown yet: the caller asks again at the next VBLANK */
    *b = v;
    atomic_store(&panel_no, no + 1);
}

/* the menu (DEC-214): the same two copies */
enum { MENU_ROWS = 4 };
typedef struct Menu { char title[96], foot[96], label[MENU_ROWS][64], value[MENU_ROWS][64]; int rows, cur; } Menu;
static Menu menus[2];
static _Atomic unsigned menu_no, menu_seen;
void ps2_toast_menu(const char* title, const char* const* label, const char* const* value, int rows, int cur, const char* foot) {
    const unsigned no = atomic_load(&menu_no);
    Menu v;
    memset(&v, 0, sizeof v);
    if (title) {
        snprintf(v.title, sizeof v.title, "%s", title);
        if (foot) snprintf(v.foot, sizeof v.foot, "%s", foot);
        v.rows = rows > MENU_ROWS ? MENU_ROWS : rows;
        v.cur = cur;
        for (int i = 0; i < v.rows; ++i) {
            snprintf(v.label[i], sizeof v.label[i], "%s", label[i]);
            snprintf(v.value[i], sizeof v.value[i], "%s", value[i]);
        }
    }
    if (memcmp(&v, &menus[no & 1], sizeof v) == 0) return;
    if (no && atomic_load(&menu_seen) != no) return; /* asked again at the next VBLANK */
    menus[(no + 1) & 1] = v;
    atomic_store(&menu_no, no + 1);
}

static Pic toast_pic, panel_pic, menu_pic;
static int age = -1, toast_ok;
static unsigned toast_w, toast_h, panel_w, panel_h, panel_drawn;
static int toast_shape, panel_shape;

static void units(Pic* p, uint32_t w, uint32_t h, int s) {
    const float wide = s == 1 ? 480.0f * 16.0f / 9.0f : s == 2 ? 768.0f : 640.0f;
    p->ux = (float)w / wide;
    p->uy = (float)h / 480.0f;
}
static const Rgb white = {255, 255, 255}, gold = {255, 206, 70};

static int draw_toast(uint32_t w, uint32_t h, const char* name, int grade) {
    static const char got[] = "Trophée obtenu", all[] = "Trophée Platine obtenu";
    const char* head = grade == 3 ? all : got;
    units(&toast_pic, w, h, toast_shape);
    float size = 17.0f;
    const float room = 330.0f;
    float tw = text(NULL, name, 0, 0, size, white);
    if (tw > room) { size *= room / tw; tw = room; }
    tw = fmaxf(tw, text(NULL, head, 0, 0, 12.0f, white));
    const uint32_t pw = (uint32_t)((tw + 72.0f) * toast_pic.ux), ph = (uint32_t)(54.0f * toast_pic.uy);
    if (!pw || !ph || pw > w || ph > h || !pic_size(&toast_pic, pw, ph)) return 0;
    panel(&toast_pic);
    cup(&toast_pic, 11.0f, 9.0f, 36.0f, grade);
    (void)text(&toast_pic, head, 58.0f, 21.0f, 12.0f, gold);
    (void)text(&toast_pic, name, 58.0f, 41.0f, size, white);
    return 1;
}
static int draw_panel(uint32_t w, uint32_t h, const Panel* b) {
    units(&panel_pic, w, h, panel_shape);
    const float size = b->place ? 18.0f : 15.0f, step = size * 1.55f, pad = b->place ? 22.0f : 10.0f;
    float tw = 0;
    for (int i = 0; i < b->n; ++i) tw = fmaxf(tw, text(NULL, b->line[i], 0, 0, i && b->place ? size * 0.8f : size, white));
    const float W = tw + 2 * pad, H = step * (float)b->n + pad * (b->place ? 1.5f : 0.8f);
    const uint32_t pw = (uint32_t)(W * panel_pic.ux), ph = (uint32_t)(H * panel_pic.uy);
    if (!pw || !ph || pw > w || ph > h || !pic_size(&panel_pic, pw, ph)) return 0;
    panel(&panel_pic);
    const float top = (H - step * (float)b->n) / 2;
    for (int i = 0; i < b->n; ++i) {
        const float z = i && b->place ? size * 0.8f : size;
        const float x = b->place ? (W - text(NULL, b->line[i], 0, 0, z, white)) / 2 : pad;
        (void)text(&panel_pic, b->line[i], x, top + step * (float)i + step * 0.5f + z * 0.36f, z, i || !b->place ? white : gold);
    }
    return 1;
}

static int draw_menu(uint32_t w, uint32_t h, int s, const Menu* m) {
    Pic* p = &menu_pic;
    units(p, w, h, s);
    const float size = 16.0f, step = 27.0f, pad = 20.0f, gap = 26.0f;
    if (!m->rows) {
        const float W = text(NULL, m->title, 0, 0, 13.0f, white) + 20.0f, H = 26.0f;
        const uint32_t pw = (uint32_t)(W * p->ux), ph = (uint32_t)(H * p->uy);
        if (!pw || !ph || pw > w || ph > h || !pic_size(p, pw, ph)) return 0;
        panel(p);
        (void)text(p, m->title, 10.0f, 17.8f, 13.0f, white);
        return 1;
    }
    /* columns: labels, values between < and > */
    float lw = 0, vw = 0;
    for (int i = 0; i < m->rows; ++i) {
        lw = fmaxf(lw, text(NULL, m->label[i], 0, 0, size, white));
        vw = fmaxf(vw, text(NULL, m->value[i], 0, 0, size, white));
    }
    vw = fmaxf(vw + 36.0f, 210.0f);
    float k = 1.0f, W = lw + gap + vw + 2 * pad;
    const float room = (float)w / p->ux - 24.0f;
    if (W > room) { k = room / W; W = room; }
    const float H = (step * (float)m->rows + 34.0f + 30.0f) ;
    const uint32_t pw = (uint32_t)(W * p->ux), ph = (uint32_t)(H * p->uy);
    if (!pw || !ph || pw > w || ph > h || !pic_size(p, pw, ph)) return 0;
    panel(p);
    (void)text(p, m->title, (W - text(NULL, m->title, 0, 0, 17.0f, gold)) / 2, 25.0f, 17.0f, gold);
    for (int i = 0; i < m->rows; ++i) {
        const float y = 34.0f + step * (float)i + step * 0.5f + size * 0.36f, z = size * k, x = pad * k + (lw + gap) * k, r = vw * k;
        const Rgb c = i == m->cur ? gold : white;
        (void)text(p, m->label[i], pad * k, y, z, c);
        (void)text(p, m->value[i], x + (r - text(NULL, m->value[i], 0, 0, z, c)) / 2, y, z, c);
        if (i == m->cur) {
            (void)text(p, "<", x, y, z, c);
            (void)text(p, ">", x + r - text(NULL, ">", 0, 0, z, c), y, z, c);
        }
    }
    float z = 11.5f;
    const float fw = text(NULL, m->foot, 0, 0, z, white);
    if (fw > W - 20.0f) z *= (W - 20.0f) / fw;
    (void)text(p, m->foot, (W - text(NULL, m->foot, 0, 0, z, white)) / 2, H - 12.0f, z, white);
    return 1;
}

int ps2_toast_overlay(void* user, int i, uint32_t w, uint32_t h, const uint32_t** px, uint32_t* stride, uint32_t r[4]) {
    (void)user;
    const int s = atomic_load(&shape);
    if (i == 0) {
        const unsigned t = atomic_load(&taken);
        if (age < 0) {
            if (t == atomic_load(&posted)) return 0;
            age = 0;
            toast_w = 0;
            atomic_fetch_add(&chimes, 1);
        }
        if (toast_w != w || toast_h != h || toast_shape != s) {
            toast_w = w;
            toast_h = h;
            toast_shape = s;
            toast_ok = draw_toast(w, h, queue[t % QUEUE].name, queue[t % QUEUE].grade);
        }
        /* several waiting (a save with progress made before): a shorter stay */
        const int stay = atomic_load(&posted) - t > 2 ? SHOWN / 2 : SHOWN;
        const int a = age++;
        if (age >= stay) { age = -1; atomic_store(&taken, t + 1); }
        if (!toast_ok) return 0;
        /* slides in from the right edge, and out */
        float k = a < SLIDE ? (float)(a + 1) / (float)SLIDE : stay - a < SLIDE ? (float)(stay - a) / (float)SLIDE : 1.0f;
        k = 1.0f - (1.0f - k) * (1.0f - k);
        const uint32_t margin = (uint32_t)(26.0f * toast_pic.ux), out = (uint32_t)(k * (float)(toast_pic.w + margin));
        if (!out || toast_pic.w + margin > w) return 0;
        *px = toast_pic.px;
        *stride = toast_pic.w;
        r[0] = w - out;
        r[1] = (uint32_t)(24.0f * toast_pic.uy);
        r[2] = out < toast_pic.w ? out : toast_pic.w;
        r[3] = toast_pic.h;
        return r[1] + r[3] <= h;
    }
    if (i == 1) {
        const unsigned no = atomic_load(&panel_no);
        const Panel* b = &panels[no & 1];
        static int ok;
        if (panel_drawn != no || panel_w != w || panel_h != h || panel_shape != s) {
            panel_drawn = no;
            panel_w = w;
            panel_h = h;
            panel_shape = s;
            ok = b->n ? draw_panel(w, h, b) : 0;
        }
        const int place = b->place;
        atomic_store(&panel_seen, no);
        if (!ok) return 0;
        *px = panel_pic.px;
        *stride = panel_pic.w;
        r[2] = panel_pic.w;
        r[3] = panel_pic.h;
        r[0] = place ? (w - r[2]) / 2 : (uint32_t)(14.0f * panel_pic.ux);
        r[1] = place ? (h - r[3]) / 2 : (uint32_t)(12.0f * panel_pic.uy);
        return r[0] + r[2] <= w && r[1] + r[3] <= h;
    }
    if (i == 2) {
        static unsigned drawn, mw, mh;
        static int ms, ok;
        const unsigned no = atomic_load(&menu_no);
        const Menu* m = &menus[no & 1];
        if (drawn != no || mw != w || mh != h || ms != s) {
            drawn = no;
            mw = w;
            mh = h;
            ms = s;
            ok = m->title[0] ? draw_menu(w, h, s, m) : 0;
        }
        const int middle = m->rows > 0;
        atomic_store(&menu_seen, no);
        if (!ok) return 0;
        *px = menu_pic.px;
        *stride = menu_pic.w;
        r[2] = menu_pic.w;
        r[3] = menu_pic.h;
        r[0] = middle ? (w - r[2]) / 2 : (uint32_t)(14.0f * menu_pic.ux);
        r[1] = middle ? (h - r[3]) / 2 : (uint32_t)(12.0f * menu_pic.uy);
        return r[0] + r[2] <= w && r[1] + r[3] <= h;
    }
    return 0;
}

/* ---- the chime: three notes of a chord, one after the other, fading */
enum { RATE = 48000, CHIME = RATE * 5 / 4 };
static unsigned chimed;
static uint32_t chime_at = CHIME;
int ps2_toast_sounding(void) { return chime_at < CHIME || chimed != atomic_load(&chimes); }
int ps2_toast_mix(int16_t* lr, uint32_t frames) {
    const unsigned n = atomic_load(&chimes);
    if (chimed != n && chime_at >= CHIME) { chimed = n; chime_at = 0; }
    if (chime_at >= CHIME) return 0;
    static const struct { float hz; uint32_t from; } note[3] = {{1046.50f, 0}, {1318.51f, 4300}, {1567.98f, 8600}}; /* C6 E6 G6 */
    for (uint32_t i = 0; i < frames && chime_at < CHIME; ++i, ++chime_at) {
        float v = 0.0f;
        for (int k = 0; k < 3; ++k) {
            if (chime_at < note[k].from) break;
            const float t = (float)(chime_at - note[k].from) / (float)RATE, w = 6.2831853f * note[k].hz * t;
            v += fminf(1.0f, t * 400.0f) * expf(-5.0f * t) * (sinf(w) + 0.35f * sinf(2.0f * w) * expf(-6.0f * t) + 0.12f * sinf(3.0f * w) * expf(-10.0f * t));
        }
        v *= 3600.0f * fminf(1.0f, (float)(CHIME - chime_at) / 2400.0f);
        for (int ch = 0; ch < 2; ++ch) {
            const float o = (float)lr[2 * i + (uint32_t)ch] + v;
            lr[2 * i + (uint32_t)ch] = (int16_t)(o > 32767.0f ? 32767.0f : o < -32768.0f ? -32768.0f : o);
        }
    }
    return 1;
}
