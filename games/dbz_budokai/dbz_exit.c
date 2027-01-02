/* FR : EXIT dans les ecrans titre et les menus principaux des trois Budokai (DEC-201). */
/* See dbz_exit.h. */
#include "dbz_exit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbz_graft_page.h"

enum { TITLE, START, MAIN, SCREENS };
typedef struct Func {
    uint32_t at, size;
    uint64_t fnv;
} Func;
/* the functions that read the pad on each screen; the buttons pressed since
 * the last picture, per player; confirm and back of this version */
typedef struct BuildX {
    const char* name;
    Func f[SCREENS];
    uint32_t pad[2], ok, back;
} BuildX;
static const BuildX builds[] = {
    {"Budokai 1, JAP", {{0x0021f900u, 332u, 0x53c9cac9a8809b76ull},
      {0x00220480u, 1972u, 0x7dbd6a0a5354892full},
      {0x001f6d30u, 2496u, 0x6d585ede4b90c04bull}}, {0x004ea56eu, 0x004ea626u}, 0x2000u, 0x4000u},
    {"Budokai 1, US", {{0x0021f850u, 332u, 0xe6b8b7f83821e1e3ull},
      {0x002203d0u, 1972u, 0x7d058fe7fc47db42ull},
      {0x001f6d10u, 2496u, 0x78dc811a0010ea36ull}}, {0x004e896eu, 0x004e8a26u}, 0x4000u, 0x1000u},
    {"Budokai 1, PAL", {{0x00221930u, 332u, 0xeca37659925a68b2ull},
      {0x002224b0u, 1972u, 0x61f4011256b1d908ull},
      {0x001f7ad0u, 2424u, 0x927de0eacb8fa8a1ull}}, {0x004ec5eeu, 0x004ec6a6u}, 0x4000u, 0x1000u},
    {"Budokai 2, PAL", {{0x0027e220u, 332u, 0x4e2d955bbfe690f3ull},
      {0x0027db60u, 1716u, 0x3c373deab8779048ull},
      {0x0023edc0u, 1220u, 0x94901b0a7ce3a339ull}}, {0x003b43aeu, 0x003b4466u}, 0x4000u, 0x1000u},
    {"Budokai 2, JAP", {{0x00281670u, 356u, 0xa78d9aace31c0d89ull},
      {0x00280f40u, 1828u, 0x39aa1e2bc4c02705ull},
      {0x0023f550u, 1316u, 0x6a53b85966998854ull}}, {0x006b784eu, 0x006b7906u}, 0x2000u, 0x4000u},
    {"Budokai 3, PAL", {{0x00266a60u, 596u, 0xc36ef98cecba41cfull},
      {0x00267f50u, 1140u, 0xd08f21be38dbc089ull},
      {0x002697a0u, 1228u, 0xecaddaf67201733aull}}, {0x004967ceu, 0x00496886u}, 0x4000u, 0x1000u},
    {"Budokai 3 Collector's Edition, PAL", {{0x0026c300u, 596u, 0x6607515360804ed8ull},
      {0x0026dca0u, 972u, 0x28861b83407f5268ull},
      {0x0026f460u, 1236u, 0x0f4655632e7ff5caull}}, {0x0058b64eu, 0x0058b706u}, 0x4000u, 0x1000u},
    {"Budokai 3, JAP", {{0x0026d9c0u, 596u, 0x13a5078421c3a58cull},
      {0x0026f310u, 972u, 0x2725b2152fc17da1ull},
      {0x00270ad0u, 1236u, 0x7b08097e86c77deaull}}, {0x0044c50eu, 0x0044c5c6u}, 0x2000u, 0x4000u},
};

#define BTN_L1 0x0400u
static const BuildX* B;
static Ps2FuncEntry* table;
static Ps2Fn orig[SCREENS];
static DbzExitHost host;
static int since = 1000; /* VBLANKs since one of the screens ran */
static int asking, swapped;

static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}
static uint32_t pressed(const Ps2Ctx* c) {
    uint32_t v = 0;
    for (int i = 0; i < 2; ++i) v |= (uint32_t)c->ram[B->pad[i]] | (uint32_t)c->ram[B->pad[i] + 1u] << 8;
    return v;
}

/* the screen as usual (it draws its menu too), no button pressed: per
 * player, the buttons pressed since the last picture and the two words of
 * repeated directions */
static void without_buttons(Ps2Ctx* c, int i) {
    static const uint32_t at[3] = {0, 4, 0x64};
    uint8_t was[2][3][2];
    for (int p = 0; p < 2; ++p)
        for (int k = 0; k < 3; ++k) {
            memcpy(was[p][k], c->ram + B->pad[p] + at[k], 2);
            memset(c->ram + B->pad[p] + at[k], 0, 2);
        }
    orig[i](c);
    for (int p = 0; p < 2; ++p)
        for (int k = 0; k < 3; ++k) memcpy(c->ram + B->pad[p] + at[k], was[p][k], 2);
}

static void screen(Ps2Ctx* c, int i) {
    /* the start menu has its own entry (DEC-209): nothing on the other two */
    if (i == START && dbz23_has_title()) {
        const int r = dbz23_title(c, orig[i]);
        if (r == 2) {
            fprintf(stderr, "dbz exit: chosen (DEC-209)\n");
            host.quit(host.user); /* does not return */
        }
        if (r) return;
    }
    if (i == START ? dbz_graft_title_exit() : dbz_graft_has_exit() || dbz23_has_title()) {
        asking = 0;
        orig[i](c);
        return;
    }
    since = 0;
    const uint32_t edge = pressed(c);
    if (asking) {
        if ((edge & B->ok) && !(edge & B->back)) {
            fprintf(stderr, "dbz exit: chosen (DEC-201)\n");
            host.quit(host.user); /* does not return */
            return;
        }
        if (edge & B->back) asking = 0;
        without_buttons(c, i);
        return;
    }
    if (edge & BTN_L1) {
        asking = 1;
        without_buttons(c, i);
        return;
    }
    orig[i](c);
}
static void title(Ps2Ctx* c) { screen(c, TITLE); }
static void start(Ps2Ctx* c) { screen(c, START); }
static void main_menu(Ps2Ctx* c) { screen(c, MAIN); }

void dbz_exit_swapped(int on) { swapped = on; }
const char* dbz_exit_version(void) { return B ? B->name : NULL; }

static const char* button(uint32_t b) {
    if (swapped && (b == 0x4000u || b == 0x2000u)) b ^= 0x6000u;
    return b == 0x4000u ? "Croix" : b == 0x2000u ? "Rond" : "Triangle";
}

void dbz_exit_vblank(void) {
    if (!B) return;
    if (since > 6) { /* these screens run once or twice per VBLANK, or every other one */
        asking = 0;
        host.panel(NULL, 0, 0);
        return;
    }
    ++since;
    if (asking) {
        char answer[64];
        snprintf(answer, sizeof answer, "%s : oui      %s : non", button(B->ok), button(B->back));
        const char* const l[2] = {"Quitter le jeu ?", answer};
        host.panel(l, 2, 1);
    } else {
        static const char* const l[1] = {"L1 : EXIT"};
        host.panel(l, 1, 0);
    }
}

int dbz_exit_install(Ps2Ctx* c, const DbzExitHost* h) {
    const BuildX* b = NULL;
    for (size_t i = 0; i < sizeof builds / sizeof builds[0] && !b; ++i) {
        b = &builds[i];
        for (int k = 0; k < SCREENS && b; ++k)
            if (fnv(c->ram + b->f[k].at, b->f[k].size) != b->f[k].fnv) b = NULL;
    }
    if (!b) return 0;
    const Ps2Override ov[SCREENS] = {{b->f[TITLE].at, title}, {b->f[START].at, start}, {b->f[MAIN].at, main_menu}};
    Ps2Fn got[SCREENS] = {0};
    Ps2FuncEntry* t = ps2_override_table(c->funcs, c->func_count, ov, SCREENS, got);
    if (!t || !got[TITLE] || !got[START] || !got[MAIN]) { free(t); return 0; }
    memcpy(orig, got, sizeof orig);
    free(table);
    table = t;
    c->funcs = t;
    host = *h;
    B = b;
    fprintf(stderr, "dbz exit: %s: EXIT on the title, start and main menus (DEC-201)\n", b->name);
    return 1;
}
