/* FR : Dessin des boutons de la manette branchée (Xbox, PlayStation, Switch, clavier, générique) dans les images du jeu (DEC-211). */
/* See dbz_padicons.h. */
#include "dbz_budokai/dbz_padicons.h"

#include <math.h>
#include <string.h>

/* letters as strokes on a 5 x 7 grid: "xy" points, ' ' lifts the pen */
static const char* const letter_strokes[36] = {
    "0602204246 0444", "00304142330300 3344453606 0300 0306", "4130100105163645", "00204244260600", "40000646 0333", "400006 0333",
    "413010010516364543 4323", "0006 4046 0343", "2026", "4045361605", "0006 400346", "000646",
    "0600234046", "06004640", "103041453616050110", "06003041423303", "103041453616050110 2446", "06003041423303 2346",
    "413010010213334445361605", "0040 2026", "000516364540", "002640", "0016233640", "0046 4006",
    "002340 2326", "00400646", "103041453616050110", "112026", "011030414206 0646", "004023334445361605",
    "300444 3036", "4000033344453606", "301001051636454433 3303", "004016", "13020110304142331304051636454433", "431302011030414536 3616",
};

typedef struct Canvas { int w, h; float* px; } Canvas; /* colour multiplied by alpha, alpha */
typedef struct Rgb { float r, g, b; } Rgb;

#define MAXW 64
#define MAXH 40

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
/* a layer: coverage `a` of colour c over what is there */
static void over(Canvas* cv, int x, int y, Rgb c, float a) {
    float* p = cv->px + 4 * (y * cv->w + x);
    a = clamp01(a);
    p[0] = c.r * a + p[0] * (1 - a); p[1] = c.g * a + p[1] * (1 - a); p[2] = c.b * a + p[2] * (1 - a); p[3] = a + p[3] * (1 - a);
}
/* rounded box centred on (cx, cy), half sizes hx hy, radius r (a disc: hx = hy = r), shaded from top to bottom */
static void box(Canvas* cv, float cx, float cy, float hx, float hy, float r, Rgb top, Rgb low, float alpha) {
    for (int y = 0; y < cv->h; ++y)
        for (int x = 0; x < cv->w; ++x) {
            const float dx = fabsf((float)x + 0.5f - cx) - (hx - r), dy = fabsf((float)y + 0.5f - cy) - (hy - r);
            const float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0, in = dx > dy ? dx : dy;
            const float d = sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
            const float t = clamp01(((float)y + 0.5f - cy + hy) / (2 * hy));
            const Rgb c = {top.r + (low.r - top.r) * t, top.g + (low.g - top.g) * t, top.b + (low.b - top.b) * t};
            over(cv, x, y, c, alpha * clamp01(0.5f - d));
        }
}
static void line(Canvas* cv, float ax, float ay, float bx, float by, float half, Rgb c) {
    const float vx = bx - ax, vy = by - ay, n = vx * vx + vy * vy;
    for (int y = 0; y < cv->h; ++y)
        for (int x = 0; x < cv->w; ++x) {
            const float px = (float)x + 0.5f - ax, py = (float)y + 0.5f - ay, t = n > 0 ? clamp01((px * vx + py * vy) / n) : 0;
            const float ex = px - t * vx, ey = py - t * vy, d = sqrtf(ex * ex + ey * ey);
            over(cv, x, y, c, half + 0.5f - d);
        }
}
static void strokes(Canvas* cv, const char* s, float x, float y, float sx, float sy, float half, Rgb c) {
    for (int have = 0, lx = 0, ly = 0; *s;) {
        if (*s == ' ' || !s[1] || s[1] == ' ') { have = 0; ++s; continue; }
        const int px = s[0] - '0', py = s[1] - '0';
        if (have) line(cv, x + (float)lx * sx, y + (float)ly * sy, x + (float)px * sx, y + (float)py * sy, half, c);
        have = 1; lx = px; ly = py; s += 2;
    }
}
static int index_of(char ch) { return ch >= 'A' && ch <= 'Z' ? ch - 'A' : ch >= '0' && ch <= '9' ? 26 + ch - '0' : -1; }
/* word centred on (cx, cy): letters w wide, h high, gap between them */
static void word(Canvas* cv, const char* s, float cx, float cy, float w, float h, float gap, float half, Rgb c) {
    const float n = (float)strlen(s), full = n * w + (n - 1) * gap;
    for (float x = cx - full / 2; *s; ++s, x += w + gap) {
        const int i = index_of(*s);
        if (i >= 0) strokes(cv, letter_strokes[i], x, cy - h / 2, w / 4, h / 6, half, c);
    }
}

static const Rgb WHITE = {1, 1, 1}, INK = {0.13f, 0.13f, 0.15f}, BLACK = {0, 0, 0}, DISC_TOP = {0.36f, 0.36f, 0.38f}, DISC_LOW = {0.13f, 0.13f, 0.14f},
                 KEY_TOP = {0.97f, 0.97f, 0.98f}, KEY_LOW = {0.72f, 0.73f, 0.77f}, KEY_SIDE = {0.36f, 0.37f, 0.42f};

static void disc(Canvas* cv, float cx, float cy, float r) {
    box(cv, cx, cy, r, r, r, BLACK, BLACK, 1);
    box(cv, cx, cy, r - 1, r - 1, r - 1, DISC_TOP, DISC_LOW, 1);
}
static void key(Canvas* cv, float cx, float cy, float hx, float hy) {
    box(cv, cx, cy, hx, hy, 3, KEY_SIDE, KEY_SIDE, 1);
    box(cv, cx, cy - 1, hx - 1.3f, hy - 1.8f, 2.2f, KEY_TOP, KEY_LOW, 1);
}
static void plate(Canvas* cv, const char* s, float cx, float cy, float hx, float hy) { /* shoulder buttons */
    box(cv, cx, cy, hx, hy, 4, BLACK, BLACK, 1);
    box(cv, cx, cy, hx - 1, hy - 1, 3.2f, DISC_TOP, DISC_LOW, 1);
    word(cv, s, cx, cy, 6.4f, hy * 1.0f, 3.2f, 0.85f, WHITE);
}

/* place of a face button: cross S, circle E, square W, triangle N */
static int place_of(const DbzPad* p, int b) {
    return !p->swapped ? b : b == DBZ_BTN_CROSS ? DBZ_BTN_CIRCLE : b == DBZ_BTN_CIRCLE ? DBZ_BTN_CROSS : b;
}

int dbz_padicon_changes(const DbzPad* p, int b) {
    if (b <= DBZ_BTN_TRIANGLE) return !(p->kind == DBZ_PAD_ORIGINAL || p->kind == DBZ_PAD_PS4 || p->kind == DBZ_PAD_PS5) || place_of(p, b) != b;
    switch (p->kind) {
        case DBZ_PAD_KEYBOARD: case DBZ_PAD_SWITCH: case DBZ_PAD_XBOX: return 1;
        case DBZ_PAD_XBOX360: return b != DBZ_BTN_START;
        case DBZ_PAD_PS4: case DBZ_PAD_PS5: return b == DBZ_BTN_START || b == DBZ_BTN_SELECT;
        default: return 0;
    }
}

static void face(Canvas* cv, const DbzPad* p, int b, float cx, float cy, float r) {
    static const Rgb xbox[4] = {{0.45f, 0.80f, 0.25f}, {0.95f, 0.30f, 0.25f}, {0.30f, 0.58f, 1.0f}, {1.0f, 0.80f, 0.20f}};
    static const Rgb ps[4] = {{0.50f, 0.52f, 0.95f}, {0.95f, 0.35f, 0.28f}, {0.90f, 0.50f, 0.75f}, {0.25f, 0.75f, 0.55f}};
    const int at = place_of(p, b);
    disc(cv, cx, cy, r);
    const float k = r / 10;
    if (p->kind == DBZ_PAD_GENERIC) {
        static const int8_t dx[4] = {0, 1, -1, 0}, dy[4] = {1, 0, 0, -1};
        const Rgb off = {0.50f, 0.50f, 0.54f}, on = {1.0f, 0.62f, 0.15f};
        for (int i = 0; i < 4; ++i) {
            const float q = (i == at ? 2.6f : 1.5f) * k;
            box(cv, cx + dx[i] * 5.0f * k, cy + dy[i] * 5.0f * k, q, q, q, i == at ? on : off, i == at ? on : off, 1);
        }
    } else if (p->kind == DBZ_PAD_ORIGINAL || p->kind == DBZ_PAD_PS4 || p->kind == DBZ_PAD_PS5) {
        const float a = 4.2f * k, h = 0.85f * k;
        const Rgb c = ps[at];
        if (at == DBZ_BTN_CROSS) { line(cv, cx - a, cy - a, cx + a, cy + a, h, c); line(cv, cx - a, cy + a, cx + a, cy - a, h, c); }
        else if (at == DBZ_BTN_CIRCLE) for (int i = 0; i < 24; ++i) {
            const float u = (float)i * 0.2617994f, v = u + 0.2617994f, q = 5.0f * k;
            line(cv, cx + q * cosf(u), cy + q * sinf(u), cx + q * cosf(v), cy + q * sinf(v), h, c);
        }
    } else {
        static const char abxy[] = "ABXY", nintendo[] = "BAYX";
        const int sw = p->kind == DBZ_PAD_SWITCH;
        const char s[2] = {sw ? nintendo[at] : abxy[at], 0};
        word(cv, s, cx, cy, 7.4f * k, 9.6f * k, 0, 1.05f * k, sw ? WHITE : xbox[at]);
    }
}

/* the sign and the word of START / SELECT, as the game draws its own */
static void system_button(Canvas* cv, const char* s, int sign, float w, float h) {
    const float cx = w / 2, cy = h * 0.27f;
    if (sign == 1) { /* three lines */
        for (int i = -1; i <= 1; ++i) line(cv, cx - 5, cy + (float)i * 3.6f, cx + 5, cy + (float)i * 3.6f, 1.8f, BLACK);
        for (int i = -1; i <= 1; ++i) line(cv, cx - 5, cy + (float)i * 3.6f, cx + 5, cy + (float)i * 3.6f, 0.8f, WHITE);
    } else if (sign == 2) { /* two windows */
        box(cv, cx - 2, cy - 1.5f, 5.5f, 4.5f, 1, WHITE, WHITE, 1); box(cv, cx - 2, cy - 1.5f, 4, 3, 1, DISC_LOW, DISC_LOW, 1);
        box(cv, cx + 2, cy + 1.5f, 5.5f, 4.5f, 1, WHITE, WHITE, 1); box(cv, cx + 2, cy + 1.5f, 4, 3, 1, DISC_LOW, DISC_LOW, 1);
    } else if (sign == 3) { /* small button standing up */
        box(cv, cx, cy, 4.5f, 6.5f, 4, BLACK, BLACK, 1);
        box(cv, cx, cy, 3.3f, 5.3f, 3, DISC_TOP, DISC_LOW, 1);
    } else { /* triangle to the left */
        for (float i = 0; i < 9; i += 0.5f) line(cv, cx + 5 - i, cy - (9 - i) * 0.5f, cx + 5 - i, cy + (9 - i) * 0.5f, 0.5f, WHITE);
    }
    const float n = (float)strlen(s), lw = (w - 3) / n - 1.9f < 5.2f ? (w - 3) / n - 1.9f : 5.2f, y = h - 6;
    word(cv, s, cx, y, lw, 7, 1.9f, 1.5f, BLACK);
    word(cv, s, cx, y, lw, 7, 1.9f, 0.62f, WHITE);
}

void dbz_padicon_draw(const DbzPad* p, int b, int w, int h, uint8_t* out) {
    static float px[MAXW * MAXH * 4];
    memset(out, 0, (size_t)w * (size_t)h * 4);
    if (w > MAXW || h > MAXH || w < 8 || h < 8 || b < 0 || b >= DBZ_BTN_COUNT) return;
    memset(px, 0, (size_t)(w * h * 4) * sizeof *px);
    Canvas cv = {w, h, px};
    const float cx = (float)w / 2, cy = (float)h / 2, r = (cx < cy ? cx : cy) - 0.2f;
    if (p->kind == DBZ_PAD_KEYBOARD) {
        const int face_b = b <= DBZ_BTN_TRIANGLE, k = p->key[face_b ? place_of(p, b) : b];
        const float hy = h > 24 ? 10 : cy - 0.2f, hx = k < 32 ? hy * 1.45f : hy;
        key(&cv, cx, cy, hx < cx ? hx : cx, hy);
        if (k == DBZ_KEY_ENTER || k == DBZ_KEY_BACK) {
            const float a = hy * 0.72f, y = cy + (k == DBZ_KEY_ENTER ? 1.0f : -1.0f);
            line(&cv, cx - a, y, cx + a, y, 0.9f, INK);
            line(&cv, cx - a, y, cx - a + 3.2f, y - 3.2f, 0.9f, INK); line(&cv, cx - a, y, cx - a + 3.2f, y + 3.2f, 0.9f, INK);
            if (k == DBZ_KEY_ENTER) line(&cv, cx + a, y, cx + a, y - 5, 0.9f, INK);
        } else {
            const char s[2] = {(char)k, 0};
            word(&cv, s, cx, cy - 1, hy * 0.72f, hy * 0.95f, 0, 0.95f, INK);
        }
    } else if (b <= DBZ_BTN_TRIANGLE) face(&cv, p, b, cx, cy, r);
    else if (b <= DBZ_BTN_R2) {
        static const char* const xb[4] = {"LB", "RB", "LT", "RT"}; static const char* const sw[4] = {"L", "R", "ZL", "ZR"};
        plate(&cv, (p->kind == DBZ_PAD_SWITCH ? sw : xb)[b - DBZ_BTN_L1], cx, cy, cx - 0.5f, cy - 0.5f);
    } else {
        const int start = b == DBZ_BTN_START;
        if (p->kind == DBZ_PAD_SWITCH) {
            const float q = r < 10.5f ? r : 10.5f;
            disc(&cv, cx, cy, q);
            line(&cv, cx - 4.5f, cy, cx + 4.5f, cy, 1.2f, WHITE);
            if (start) line(&cv, cx, cy - 4.5f, cx, cy + 4.5f, 1.2f, WHITE);
        } else if (p->kind == DBZ_PAD_PS4 || p->kind == DBZ_PAD_PS5)
            system_button(&cv, start ? "OPTIONS" : p->kind == DBZ_PAD_PS4 ? "SHARE" : "CREATE", 3, (float)w, (float)h);
        else if (p->kind == DBZ_PAD_XBOX360) system_button(&cv, "BACK", 4, (float)w, (float)h);
        else system_button(&cv, start ? "MENU" : "VIEW", start ? 1 : 2, (float)w, (float)h);
    }
    for (int i = 0; i < w * h; ++i) {
        const float a = px[4 * i + 3];
        for (int c = 0; c < 3 && a > 0; ++c) out[4 * i + c] = (uint8_t)(clamp01(px[4 * i + c] / a) * 255 + 0.5f);
        out[4 * i + 3] = (uint8_t)(clamp01(a) * 255 + 0.5f);
    }
}
