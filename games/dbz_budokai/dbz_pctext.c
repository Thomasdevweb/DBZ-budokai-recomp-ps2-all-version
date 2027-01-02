/* FR : Textes « carte mémoire PS2 » des trois jeux réécrits pour le PC, avec les lettres du jeu (DEC-210). */
/* See dbz_pctext.h. */
#include "dbz_budokai/dbz_pctext.h"

#include <stdlib.h>
#include <string.h>

/* a texture of the disc: offsets / 16 of its pixels and palette, FNV-1a of its pixels */
typedef struct PcTex { uint32_t px, pal; uint16_t w, h; uint8_t bits; uint32_t hash; } PcTex;
/* a letter (or a few): columns [x0, x1) and rows [y0, y1) of a texture, its
 * baseline, and the columns of outline free on its left and right */
typedef struct PcGlyph { uint16_t tex, x0, x1; uint8_t y0, y1, base, l, r; } PcGlyph;
/* a picture drawn again: its texture and its text in pc_text */
typedef struct PcTarget { uint16_t tex; uint32_t text; } PcTarget;
/* where the picture is on the disc (the same one may be there several times), sorted */
typedef struct PcPlace { uint32_t px; uint16_t target; } PcPlace;
/* a picture with buttons: its texture and its buttons [icon, icon + icons) */
typedef struct PcButtons { uint16_t tex, icon; uint8_t icons; } PcButtons;
typedef struct PcIcon { uint8_t button, w, h, y; uint16_t x; } PcIcon;
/* where its pixels (pal 0) and its palette (pal 1) are, sorted */
typedef struct PcButtonsPlace { uint32_t at; uint16_t target; uint8_t pal; } PcButtonsPlace;
typedef struct PcEdition {
    const char* name;
    const PcTex* tex; const PcGlyph* glyph; const PcTarget* target; const PcPlace* place;
    uint32_t texs, glyphs, targets, places;
    const PcButtons* buttons; const PcIcon* icon; const PcButtonsPlace* bplace;
    uint32_t nbuttons, bplaces;
} PcEdition;

#include "dbz_budokai/dbz_pctext.inc"

/* a picture with buttons as last given to the game: pixels and palette as stored */
typedef struct Made { uint8_t *px, *pal; uint8_t given, failed; } Made;
typedef struct Loaded { uint8_t* ix; uint8_t pal[1024]; int bad; } Loaded; /* ix: w x h palette indices */

static struct {
    Ps2Disc* disc;
    const PcEdition* e;
    Loaded* tex;
    uint8_t** made; /* by target: the new pixels, as stored on the disc */
    uint8_t* failed;
    uint32_t drawn;
    Made* btn;  /* by picture with buttons, for the pad below */
    DbzPad pad;
} st;

static uint32_t tex_bytes(const PcTex* t) { return (uint32_t)t->w * t->h * t->bits / 8u; }

static uint8_t* read_at(Ps2Disc* d, uint64_t off, uint32_t n) {
    const uint32_t lsn = (uint32_t)(off / 2048u), in = (uint32_t)(off % 2048u), sect = (in + n + 2047u) / 2048u;
    uint8_t* b = malloc((size_t)sect * 2048u);
    if (b && ps2_disc_read(d, lsn, sect, b)) { memmove(b, b + in, n); return b; }
    free(b);
    return NULL;
}

static uint32_t fnv(const uint8_t* p, size_t n) {
    uint32_t h = 2166136261u;
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

/* colour i of a palette as stored (256 colours: CSM1 order) */
static uint32_t at(const PcTex* t, uint32_t i) { return t->bits == 4 ? i : (i & ~0x18u) | (i & 8u) << 1 | (i & 16u) >> 1; }

static const Loaded* load(uint32_t i) {
    Loaded* l = &st.tex[i];
    const PcTex* t = &st.e->tex[i];
    if (l->ix || l->bad) return l->ix ? l : NULL;
    l->bad = 1;
    uint8_t* px = read_at(st.disc, (uint64_t)t->px * 16u, tex_bytes(t));
    uint8_t* pal = read_at(st.disc, (uint64_t)t->pal * 16u, t->bits == 4 ? 64 : 1024);
    if (px && pal && fnv(px, tex_bytes(t)) == t->hash && (l->ix = malloc((size_t)t->w * t->h))) {
        const uint32_t n = t->bits == 4 ? 16 : 256;
        for (uint32_t k = 0; k < n; ++k) memcpy(l->pal + 4 * k, pal + 4 * at(t, k), 4);
        for (uint32_t k = 0; k < (uint32_t)t->w * t->h; ++k) l->ix[k] = t->bits == 4 ? (px[k / 2] >> (k % 2 * 4)) & 15 : px[k];
        l->bad = 0;
    }
    free(px);
    free(pal);
    return l->bad ? NULL : l;
}

/* what stays where two letters' outlines meet: the letter, then the outline, then nothing */
static int weight(const uint8_t* c) {
    const int a = c[3] * 2 > 255 ? 255 : c[3] * 2;
    return c[3] ? a + (c[0] + c[1] + c[2]) / 3 : 0;
}

static uint8_t nearest(const uint8_t* c, const uint8_t* pal, uint32_t n) {
    uint32_t best = 0;
    int bd = -1;
    for (uint32_t k = 0; k < n; ++k) {
        const uint8_t* q = pal + 4 * k;
        const int r = c[0] - q[0], g = c[1] - q[1], b = c[2] - q[2], a = c[3] - q[3];
        const int d = (r * r + g * g + b * b) * c[3] / 128 + 4 * a * a;
        if (bd < 0 || d < bd) { bd = d; best = k; }
    }
    return (uint8_t)best;
}

static uint8_t* draw(const PcTarget* g) {
    const PcTex* t = &st.e->tex[g->tex];
    const Loaded* own = load(g->tex);
    if (!own) return NULL;
    const uint32_t w = t->w, h = t->h, n = t->bits == 4 ? 16 : 256;
    uint8_t *d = malloc((size_t)w * h), *out = malloc(tex_bytes(t)), map[256];
    if (!d || !out) { free(d); free(out); return NULL; }
    /* the background: the most used colour */
    uint32_t count[256] = {0}, bg = 0;
    for (uint32_t k = 0; k < w * h; ++k) count[own->ix[k]]++;
    for (uint32_t k = 1; k < n; ++k) if (count[k] > count[bg]) bg = k;
    memset(d, (int)bg, (size_t)w * h);
    int ow[256], mapped = -1, ok = 1;
    for (uint32_t k = 0; k < n; ++k) ow[k] = weight(own->pal + 4 * k);
    const uint8_t* p = pc_text + g->text; /* lines: letters, x (2), baseline, then letter, distance */
    for (uint32_t line = *p++; line && ok; --line) {
        uint32_t m = *p++;
        int x = p[0] | p[1] << 8;
        const int base = p[2];
        for (p += 3; m; --m, p += 2) {
            const PcGlyph* c = &st.e->glyph[p[0]];
            const PcTex* ct = &st.e->tex[c->tex];
            const Loaded* l = load(c->tex);
            if (!l) { ok = 0; break; }
            if (mapped != c->tex) {
                const uint32_t cn = ct->bits == 4 ? 16 : 256;
                const int same = ct->bits == t->bits && !memcmp(l->pal, own->pal, 4 * n);
                for (uint32_t k = 0; k < cn; ++k) map[k] = same ? (uint8_t)k : nearest(l->pal + 4 * k, own->pal, n);
                mapped = c->tex;
            }
            x += p[1];
            for (int sy = c->y0 ? c->y0 - 1 : 0; sy < c->y1 + 1 && sy < ct->h; ++sy) {
                const int ty = base + sy - c->base;
                if (ty < 0 || ty >= (int)h) continue;
                for (int sx = c->x0 > c->l ? c->x0 - c->l : 0; sx < c->x1 + c->r && sx < ct->w; ++sx) {
                    const int tx = x + sx - c->x0;
                    if (tx < 0 || tx >= (int)w) continue;
                    const uint8_t v = map[l->ix[(uint32_t)sy * ct->w + (uint32_t)sx]];
                    if (ow[v] > ow[d[(uint32_t)ty * w + (uint32_t)tx]]) d[(uint32_t)ty * w + (uint32_t)tx] = v;
                }
            }
        }
    }
    if (t->bits == 4) for (uint32_t k = 0; k < w * h / 2; ++k) out[k] = (uint8_t)(d[2 * k] | d[2 * k + 1] << 4);
    else memcpy(out, d, (size_t)w * h);
    free(d);
    if (ok) return out;
    free(out);
    return NULL;
}

/* distance of two colours, as seen (colour times alpha) */
static int far_from(const uint8_t* a, const uint8_t* b) {
    int s = 0;
    for (int c = 0; c < 3; ++c) { const int d = (a[c] * a[3] - b[c] * b[3]) / 128; s += d * d; }
    const int d = a[3] - b[3];
    return s + 4 * d * d;
}

#define SLOTS 64  /* new colours at most */
#define ROOM 6
#define ALIKE 1600 /* about 20 levels of each colour */
/* The picture with the pad's buttons: the game's own pixels but for the
 * buttons' boxes, drawn in the palette's colours nothing else uses. */
static int draw_buttons(const PcButtons* g, Made* m) {
    const PcTex* t = &st.e->tex[g->tex];
    const Loaded* own = load(g->tex);
    if (!own) return 0;
    const uint32_t w = t->w, h = t->h, n = t->bits == 4 ? 16 : 256;
    enum { ICONPX = 8 * 64 * 32 };
    uint8_t *d = malloc((size_t)w * h), *want = malloc(ICONPX * 4);
    uint32_t* where = malloc(ICONPX * sizeof *where);
    uint8_t pal[1024];
    uint32_t np = 0;
    int ok = d && want && where;
    if (ok) memcpy(d, own->ix, (size_t)w * h);
    memcpy(pal, own->pal, sizeof pal);
    for (uint32_t i = 0; ok && i < g->icons; ++i) {
        const PcIcon* c = &st.e->icon[g->icon + i];
        uint8_t px[64 * 40 * 4];
        if (!dbz_padicon_changes(&st.pad, c->button)) continue;
        if (c->x + c->w > w || (uint32_t)c->y + c->h > h || c->w > 64 || c->h > 32 || np + (uint32_t)c->w * c->h > ICONPX) { ok = 0; break; }
        /* what is behind: the most used colour around the button */
        uint32_t count[256] = {0}, bg = 0;
        for (uint32_t y = c->y ? c->y - 1u : 0; y <= (uint32_t)c->y + c->h && y < h; ++y)
            for (uint32_t x = c->x ? c->x - 1u : 0; x <= (uint32_t)c->x + c->w && x < w; ++x)
                if (x < c->x || x == (uint32_t)c->x + c->w || y < c->y || y == (uint32_t)c->y + c->h) count[own->ix[y * w + x]]++;
        for (uint32_t k = 1; k < n; ++k) if (count[k] > count[bg]) bg = k;
        const uint8_t* b = own->pal + 4 * bg;
        /* the shadow of the game's button passes its box a little */
        const uint32_t side = c->button >= DBZ_BTN_L1 && c->button <= DBZ_BTN_R2 ? 2 : 0;
        for (uint32_t y = c->y > 2 ? c->y - 2u : 0; y < (uint32_t)c->y + c->h + 2 && y < h; ++y)
            for (uint32_t x = c->x > side ? c->x - side : 0; x < c->x + c->w + side && x < w; ++x)
                if (x < c->x || x >= (uint32_t)c->x + c->w || y < c->y || y >= (uint32_t)c->y + c->h) d[y * w + x] = (uint8_t)bg;
        dbz_padicon_draw(&st.pad, c->button, c->w, c->h, px);
        for (uint32_t y = 0; y < c->h; ++y)
            for (uint32_t x = 0; x < c->w; ++x) {
                const uint8_t* s = px + 4 * (y * c->w + x);
                const uint32_t at = (c->y + y) * w + c->x + x;
                d[at] = (uint8_t)bg;
                if (s[3] < 6) continue;
                const int a = s[3], left = b[3] * (255 - a) / 255, al = a * 128 / 255 + left; /* alpha: 128 = solid */
                uint8_t* q = want + 4 * np;
                for (int k = 0; k < 3; ++k) q[k] = (uint8_t)((s[k] * (a * 128 / 255) + b[k] * left) / (al ? al : 1));
                q[3] = (uint8_t)(al > 128 ? 128 : al);
                where[np++] = at;
            }
    }
    if (ok && np) {
        uint8_t used[256] = {0}, fresh[256] = {0};
        for (uint32_t k = 0; k < w * h; ++k) used[d[k]] = 1;
        /* room for at least ROOM colours: the closest two of the text become one, if nobody can tell */
        uint32_t room = 0;
        for (uint32_t k = 0; k < n; ++k) room += !used[k];
        uint32_t many[256] = {0}, back = 0; /* the background stays itself: its outline is nearly as clear */
        for (uint32_t k = 0; k < w * h; ++k) many[d[k]]++;
        for (uint32_t k = 1; k < n; ++k) if (many[k] > many[back]) back = k;
        while (room < ROOM) {
            uint32_t a = 0, b = 0;
            int best = ALIKE;
            for (uint32_t i = 0; i < n; ++i)
                for (uint32_t k = i + 1; used[i] && i != back && k < n; ++k)
                    if (used[k] && k != back) { const int v = far_from(pal + 4 * i, pal + 4 * k); if (v < best) { best = v; a = i; b = k; } }
            if (a == b) break;
            for (uint32_t k = 0; k < w * h; ++k) if (d[k] == b) d[k] = (uint8_t)a;
            used[b] = 0;
            ++room;
        }
        /* a colour for each free place: first the worst served pixel, then the mean of those it serves */
        uint32_t slots = 0;
        int* err = malloc(np * sizeof *err);
        uint8_t slot[SLOTS];
        if (err) for (uint32_t i = 0; i < np; ++i) { /* from the kept colours only */
            int best = -1;
            for (uint32_t k = 0; k < n; ++k) if (used[k]) { const int f = far_from(want + 4 * i, pal + 4 * k); if (best < 0 || f < best) best = f; }
            err[i] = best;
        }
        for (uint32_t k = 0; err && k < n && slots < SLOTS; ++k) {
            if (used[k]) continue;
            uint32_t worst = 0;
            for (uint32_t i = 1; i < np; ++i) if (err[i] > err[worst]) worst = i;
            if (err[worst] < 12) break;
            memcpy(pal + 4 * k, want + 4 * worst, 4);
            fresh[k] = 1;
            slot[slots++] = (uint8_t)k;
            for (uint32_t i = 0; i < np; ++i) { const int f = far_from(want + 4 * i, pal + 4 * k); if (f < err[i]) err[i] = f; }
        }
        free(err);
        for (int turn = 0; turn < 7; ++turn) {
            uint32_t sum[256][5];
            memset(sum, 0, sizeof sum);
            for (uint32_t i = 0; i < np; ++i) {
                int best = -1;
                uint32_t bk = 0;
                for (uint32_t k = 0; k < n; ++k) if (used[k] || fresh[k]) { const int f = far_from(want + 4 * i, pal + 4 * k); if (best < 0 || f < best) { best = f; bk = k; } }
                d[where[i]] = (uint8_t)bk;
                for (int c = 0; c < 4; ++c) sum[bk][c] += want[4 * i + (uint32_t)c];
                sum[bk][4]++;
            }
            if (turn == 6) break;
            for (uint32_t s = 0; s < slots; ++s) if (sum[slot[s]][4]) for (int c = 0; c < 4; ++c) pal[4 * slot[s] + c] = (uint8_t)((sum[slot[s]][c] + sum[slot[s]][4] / 2) / sum[slot[s]][4]);
        }
    }
    if (ok && (ok = (m->px || (m->px = malloc(tex_bytes(t)))) && (m->pal || (m->pal = malloc(4 * n))))) {
        if (t->bits == 4) for (uint32_t k = 0; k < w * h / 2; ++k) m->px[k] = (uint8_t)(d[2 * k] | d[2 * k + 1] << 4);
        else memcpy(m->px, d, (size_t)w * h);
        for (uint32_t k = 0; k < n; ++k) memcpy(m->pal + 4 * at(t, k), pal + 4 * k, 4);
    }
    free(d); free(want); free(where);
    return ok;
}

static const Made* buttons(uint32_t i) {
    Made* m = &st.btn[i];
    if (!m->px && !m->failed && !draw_buttons(&st.e->buttons[i], m)) m->failed = 1;
    return m->failed ? NULL : m;
}

int dbz_pctext_open(Ps2Disc* d) {
    dbz_pctext_close();
    const uint64_t size = (uint64_t)ps2_disc_sectors(d) * 2048u;
    for (size_t i = 0; i < sizeof pc_edition / sizeof *pc_edition; ++i) {
        const PcEdition* e = &pc_edition[i];
        const PcTex* t = &e->tex[e->target[0].tex];
        if ((uint64_t)t->px * 16u + tex_bytes(t) > size) continue;
        uint8_t* px = read_at(d, (uint64_t)t->px * 16u, tex_bytes(t));
        const int ok = px && fnv(px, tex_bytes(t)) == t->hash;
        free(px);
        if (!ok) continue;
        st.tex = calloc(e->texs, sizeof *st.tex);
        st.made = calloc(e->targets, sizeof *st.made);
        st.failed = calloc(e->targets, 1);
        st.e = e;
        st.disc = d;
        st.btn = calloc(e->nbuttons, sizeof *st.btn);
        if (st.tex && st.made && st.failed && st.btn) return 1;
        dbz_pctext_close();
        return 0;
    }
    return 0;
}

void dbz_pctext_apply(uint32_t lsn, uint32_t count, uint8_t* out) {
    if (!st.e) return;
    const uint64_t a = (uint64_t)lsn * 2048u, b = a + (uint64_t)count * 2048u;
    /* first place that ends after a: no picture is larger than 64 KiB */
    uint32_t lo = 0, hi = st.e->places;
    const uint64_t from = a > 65536u ? a - 65536u : 0;
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2;
        if ((uint64_t)st.e->place[m].px * 16u < from) lo = m + 1; else hi = m;
    }
    for (; lo < st.e->places; ++lo) {
        const PcPlace* p = &st.e->place[lo];
        const uint64_t x = (uint64_t)p->px * 16u, y = x + tex_bytes(&st.e->tex[st.e->target[p->target].tex]);
        if (x >= b) break;
        if (y <= a) continue;
        uint8_t** px = &st.made[p->target];
        if (!*px && !st.failed[p->target]) {
            *px = draw(&st.e->target[p->target]);
            if (*px) st.drawn++; else st.failed[p->target] = 1;
        }
        if (!*px) continue;
        const uint64_t f = x > a ? x : a, t = y < b ? y : b;
        memcpy(out + (f - a), *px + (f - x), (size_t)(t - f));
    }
    lo = 0; hi = st.e->bplaces;
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2;
        if ((uint64_t)st.e->bplace[m].at * 16u < from) lo = m + 1; else hi = m;
    }
    for (; lo < st.e->bplaces; ++lo) {
        const PcButtonsPlace* p = &st.e->bplace[lo];
        const PcTex* q = &st.e->tex[st.e->buttons[p->target].tex];
        const uint64_t x = (uint64_t)p->at * 16u, y = x + (p->pal ? (q->bits == 4 ? 64u : 1024u) : tex_bytes(q));
        if (x >= b) break;
        if (y <= a) continue;
        const Made* m = buttons(p->target);
        if (!m) continue;
        st.btn[p->target].given = 1;
        const uint64_t f = x > a ? x : a, t = y < b ? y : b;
        memcpy(out + (f - a), (p->pal ? m->pal : m->px) + (f - x), (size_t)(t - f));
    }
}

uint32_t dbz_pctext_drawn(void) { return st.drawn; }

static uint64_t word_at(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t sieve(uint64_t v) { return (uint32_t)((v * 0x9e3779b97f4a7c15u) >> 48); }

uint32_t dbz_pctext_pad(const DbzPad* pad, uint8_t* ram, uint32_t size) {
    if (!memcmp(pad, &st.pad, sizeof *pad)) return 0;
    st.pad = *pad;
    if (!st.e) return 0;
    uint32_t changed = 0;
    Made* old = calloc(st.e->nbuttons, sizeof *old);
    uint32_t* key = malloc(st.e->nbuttons * sizeof *key); /* 8 bytes of the first button's middle row */
    uint8_t* seen = calloc(65536, 1);
    if (!old || !key || !seen) { free(old); free(key); free(seen); return 0; }
    for (uint32_t i = 0; i < st.e->nbuttons; ++i) {
        old[i] = st.btn[i];
        st.btn[i].px = st.btn[i].pal = NULL;
        st.btn[i].failed = 0;
        if (!old[i].given) continue;
        const PcButtons* g = &st.e->buttons[i];
        const PcTex* t = &st.e->tex[g->tex];
        const PcIcon* c = &st.e->icon[g->icon];
        key[i] = (((uint32_t)c->y + c->h / 2u) * t->w + c->x + 4u) * t->bits / 8u & ~7u;
        if (key[i] + 8 > tex_bytes(t) || !buttons(i)) { old[i].given = 0; continue; }
        seen[sieve(word_at(old[i].px + key[i]))] = 1;
    }
    for (uint32_t a = 0; ram && a + 16 <= size; a += 8) {
        const uint64_t v = word_at(ram + a);
        if (!seen[sieve(v)]) continue;
        for (uint32_t i = 0; i < st.e->nbuttons; ++i) {
            if (!old[i].given || word_at(old[i].px + key[i]) != v || a < key[i]) continue;
            const PcTex* t = &st.e->tex[st.e->buttons[i].tex];
            const uint32_t px = a - key[i], n = tex_bytes(t), pn = t->bits == 4 ? 64 : 1024;
            const int64_t pal = (int64_t)px + ((int64_t)t->pal - (int64_t)t->px) * 16;
            if (px % 16 || (uint64_t)px + n > size || pal < 0 || pal + pn > size) continue;
            if (memcmp(ram + px, old[i].px, n) || memcmp(ram + pal, old[i].pal, pn)) continue;
            memcpy(ram + px, st.btn[i].px, n);
            memcpy(ram + pal, st.btn[i].pal, pn);
            ++changed;
            break;
        }
    }
    for (uint32_t i = 0; i < st.e->nbuttons; ++i) { free(old[i].px); free(old[i].pal); }
    free(old); free(key); free(seen);
    return changed;
}

void dbz_pctext_close(void) {
    if (st.e) {
        for (uint32_t i = 0; st.tex && i < st.e->texs; ++i) free(st.tex[i].ix);
        for (uint32_t i = 0; st.made && i < st.e->targets; ++i) free(st.made[i]);
        for (uint32_t i = 0; st.btn && i < st.e->nbuttons; ++i) { free(st.btn[i].px); free(st.btn[i].pal); }
    }
    free(st.tex);
    free(st.made);
    free(st.failed);
    free(st.btn);
    memset(&st, 0, sizeof st);
}
