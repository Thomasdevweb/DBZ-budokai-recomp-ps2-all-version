/* FR : Page « Manette PC » dans les reglages de manette des trois Budokai (DEC-214) ; choix des sons pour le haut-parleur (DEC-215, DEC-216). */
/* See dbz_padpage.h. */
#include "dbz_padpage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbz_language.h"
#include "dbz_padicons.h"
#include "input/ps2_input.h"

/* the controller settings page: the function that runs while it is open;
 * Budokai 3 has two, one for the choice of the player, one for the settings */
typedef struct BuildP {
    const char* name;
    struct { uint32_t at, size; uint64_t fnv; } f[2];
} BuildP;
static const BuildP builds[] = {
    {"Budokai 1, PAL", {{0x001ffe70u, 196u, 0xe17f5d147572c561ull}}},
    {"Budokai 1, JAP", {{0x001fef40u, 196u, 0xcba545c65983b2daull}}},
    {"Budokai 1, US", {{0x001fef20u, 196u, 0xfcfc7973c2821cf6ull}}},
    {"Budokai 2, PAL", {{0x0025b170u, 572u, 0x54922d084c66f116ull}}},
    {"Budokai 2, JAP", {{0x0025cb10u, 520u, 0xdb5dd3e2b51c87bcull}}},
    {"Budokai 3, PAL", {{0x002de520u, 1456u, 0x685b2d12053353c1ull}, {0x002df810u, 1304u, 0x197c855a241dcc35ull}}},
    {"Budokai 3, JAP", {{0x002e9d60u, 2440u, 0x19d954e7bc772c12ull}, {0x002eb3d0u, 1680u, 0xb02eba6ade4a7f07ull}}},
    {"Budokai 3 Collector's Edition, PAL", {{0x002e9c60u, 1560u, 0xa202d53482427780ull}, {0x002eaf60u, 1256u, 0x7ac7568351057447ull}}},
};

/* DEC-216: the timer of the radar's dial (from gp), counted down by the
 * function that draws it and set to 150 when the radar sounds. The same
 * sound is heard at the choice of a character: there the timer stays. */
static const struct { const char* name; int32_t gp; } dials[] = {
    {"Budokai 3, PAL", -0x7438}, {"Budokai 3, JAP", -0x7518}, {"Budokai 3 Collector's Edition, PAL", -0x7488},
};

static const int8_t types[] = {-1, DBZ_PAD_XBOX360, DBZ_PAD_XBOX, DBZ_PAD_PS4, DBZ_PAD_PS5, DBZ_PAD_SWITCH, DBZ_PAD_ABXY,
                               DBZ_PAD_GENERIC, DBZ_PAD_KEYBOARD, DBZ_PAD_ORIGINAL};
enum { TYPES = sizeof types / sizeof types[0], ROW_TYPE = 0, ROW_TECH, ROW_RADAR, ROWS };
static const char* const ids[TYPES] = {"auto", "xbox360", "xbox", "dualshock4", "dualsense", "switch", "steamdeck", "generic", "keyboard", "playstation"};

enum { T_HINT, T_TITLE, T_TYPE, T_TECH, T_RADAR, T_OFF, T_ON, T_GENERIC, T_KEYBOARD, T_SPEAKER, T_NONE, TEXTS };
static const char* const texts[DBZ_LANG_COUNT][TEXTS] = {
    [DBZ_LANG_EN] = {"PC controller", "PC controller", "Controller type", "Techniques in the controller", "Dragon Radar in the controller", "Off", "On",
                     "Generic controller", "Keyboard", "Controller speaker: ready", "Controller speaker: DualShock 4 or DualSense over USB"},
    [DBZ_LANG_FR] = {"Manette PC", "Manette PC", "Type de manette", "Techniques dans la manette", "Radar dans la manette", "Désactivé", "Activé",
                     "Manette générique", "Clavier", "Haut-parleur de la manette : prêt", "Haut-parleur : DualShock 4 ou DualSense en USB"},
    [DBZ_LANG_DE] = {"PC-Controller", "PC-Controller", "Controller-Typ", "Techniken im Controller", "Radar im Controller", "Aus", "An",
                     "Anderer Controller", "Tastatur", "Controller-Lautsprecher: bereit", "Lautsprecher: DualShock 4 oder DualSense per USB"},
    [DBZ_LANG_IT] = {"Controller PC", "Controller PC", "Tipo di controller", "Tecniche nel controller", "Radar nel controller", "Disattivato", "Attivato",
                     "Controller generico", "Tastiera", "Altoparlante del controller: pronto", "Altoparlante: DualShock 4 o DualSense via USB"},
    [DBZ_LANG_ES] = {"Mando de PC", "Mando de PC", "Tipo de mando", "Técnicas en el mando", "Radar en el mando", "Desactivado", "Activado",
                     "Mando genérico", "Teclado", "Altavoz del mando: listo", "Altavoz: DualShock 4 o DualSense por USB"},
};

static Ps2FuncEntry* table;
static Ps2Fn orig, orig2;
static DbzPadPageHost host;
static char path[1024];
static int since = 1000, open_, row, pc_lang = DBZ_LANG_EN, game, seen_kind, language;
static uint16_t held, hidden;
static char start_key;
static int has_touch, touch_was;
static int leaving; /* START goes to the game until released */
static int repeat;
/* settings */
static int type_, techniques = 60, radar = 1;
/* DEC-215: VBLANKs; the fighter whose technique is going on */
static uint64_t now, until, fight;
static int owner;
/* DEC-216 */
static int32_t dial_gp;
static const uint8_t* dial;
static uint32_t dial_was;
static uint64_t dial_until;

static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}
static void page(Ps2Ctx* c) {
    since = 0;
    orig(c);
}
static void page2(Ps2Ctx* c) {
    since = 0;
    orig2(c);
}

static void load(void) {
    FILE* f = path[0] ? fopen(path, "r") : NULL;
    if (!f) return;
    char l[128], v[64];
    int n;
    while (fgets(l, sizeof l, f)) {
        if (sscanf(l, "type = %63s", v) == 1)
            for (int i = 0; i < TYPES; ++i) if (!strcmp(v, ids[i])) type_ = i;
        if (sscanf(l, "techniques = %d", &n) == 1 && n >= 0 && n <= 100) techniques = n;
        if (sscanf(l, "radar = %d", &n) == 1) radar = n != 0;
    }
    fclose(f);
}
static void save(void) {
    if (!path[0]) return;
    char tmp[1040];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "type = %s\ntechniques = %d\nradar = %d\n", ids[type_], techniques, radar);
    const int ok = !ferror(f);
    if (fclose(f) || !ok) { remove(tmp); return; }
#ifdef _WIN32
    remove(path); /* rename does not replace here */
#endif
    if (rename(tmp, path)) remove(tmp);
}

int dbz_padpage_type(void) { return types[type_]; }
int dbz_padpage_techniques(void) { return techniques; }
int dbz_padpage_radar(void) { return radar; }
int dbz_padpage_speaker_wanted(void) { return techniques > 0 || (game == 3 && radar); }

static const char* kind_name(int k) {
    switch (k) {
        case DBZ_PAD_XBOX360: return "Xbox 360";
        case DBZ_PAD_XBOX: return "Xbox One / Series";
        case DBZ_PAD_PS4: return "DualShock 4";
        case DBZ_PAD_PS5: return "DualSense";
        case DBZ_PAD_SWITCH: return "Switch / Switch 2";
        case DBZ_PAD_ABXY: return "Steam Deck / ABXY";
        case DBZ_PAD_GENERIC: return texts[language][T_GENERIC];
        case DBZ_PAD_KEYBOARD: return texts[language][T_KEYBOARD];
        default: return "PlayStation 2 / 3";
    }
}
/* DEC-222: what opens the panel. The touchpad where there is one; START
 * elsewhere, by its name on the pad */
static const char* open_name(int k) {
    static const char* const touchpad[DBZ_LANG_COUNT] = {[DBZ_LANG_EN] = "Touchpad", [DBZ_LANG_FR] = "Pavé tactile", [DBZ_LANG_DE] = "Touchpad",
                                                         [DBZ_LANG_IT] = "Touchpad", [DBZ_LANG_ES] = "Panel táctil"};
    static const char* const enter[DBZ_LANG_COUNT] = {[DBZ_LANG_EN] = "Enter", [DBZ_LANG_FR] = "Entrée", [DBZ_LANG_DE] = "Enter",
                                                      [DBZ_LANG_IT] = "Invio", [DBZ_LANG_ES] = "Intro"};
    static char letter[2];
    if (has_touch) return touchpad[language];
    switch (k) {
        case DBZ_PAD_XBOX: return "Menu";
        case DBZ_PAD_SWITCH: return "+";
        case DBZ_PAD_KEYBOARD: letter[0] = start_key; return start_key ? letter : enter[language];
        default: return "START";
    }
}
/* in Budokai 1 and 2 START is the only way out of the page: the panel takes
 * the first press, the second one leaves (DEC-222) */
static int start_leaves(void) { return !has_touch && game < 3; }
static int rows(void) { return game == 3 ? ROWS : ROWS - 1; }

void dbz_padpage_vblank(const Ps2Ctx* c, int detected, int speaker, int touch, char start) {
    ++now;
    has_touch = touch;
    start_key = start;
    if (dial_gp) {
        dial = c->ram + (((uint32_t)c->gpr[28][0] + (uint32_t)dial_gp) & (PS2_RAM_SIZE - 4));
        uint32_t v;
        memcpy(&v, dial, 4);
        if (v != dial_was) dial_until = now + 10;
        dial_was = v;
    }
    if (!orig) return;
    seen_kind = type_ ? types[type_] : detected;
    if (since > 6) { /* the page runs once or twice per VBLANK, or every other one */
        if (open_) save();
        open_ = 0;
        host.menu(NULL, NULL, NULL, 0, 0, NULL);
        return;
    }
    ++since;
    const int l = dbz_language_shown(c);
    language = l >= 0 && l < DBZ_LANG_COUNT ? l : pc_lang;
    const char* const* t = texts[language];
    static const char* const twice[DBZ_LANG_COUNT] = {[DBZ_LANG_EN] = "   (twice: exit)", [DBZ_LANG_FR] = "   (2 fois : quitter)", [DBZ_LANG_DE] = "   (2x: beenden)",
                                                      [DBZ_LANG_IT] = "   (2 volte: esci)", [DBZ_LANG_ES] = "   (2 veces: salir)"};
    char title[96], kind[96], level[16];
    snprintf(title, sizeof title, language == DBZ_LANG_FR ? "%s : %s%s" : "%s: %s%s", open_name(detected), t[T_HINT], start_leaves() ? twice[language] : "");
    if (!open_) {
        host.menu(title, NULL, NULL, 0, 0, NULL);
        return;
    }
    if (type_) snprintf(kind, sizeof kind, "%s", kind_name(types[type_]));
    else snprintf(kind, sizeof kind, "Auto (%s)", kind_name(detected));
    snprintf(level, sizeof level, "%d %%", techniques);
    const char* const label[ROWS] = {t[T_TYPE], t[T_TECH], t[T_RADAR]};
    const char* const value[ROWS] = {kind, techniques ? level : t[T_OFF], radar ? t[T_ON] : t[T_OFF]};
    host.menu(t[T_TITLE], label, value, rows(), row, t[speaker ? T_SPEAKER : T_NONE]);
}

uint16_t dbz_padpage_pad(uint16_t b, int touch, int lx, int ly, int* ours) {
    *ours = 0;
    const int touched = touch && !touch_was;
    touch_was = touch != 0;
    uint16_t dir = b;
    if (ly < 0x40) dir |= PS2_DS2_UP;
    if (ly > 0xc0) dir |= PS2_DS2_DOWN;
    if (lx < 0x40) dir |= PS2_DS2_LEFT;
    if (lx > 0xc0) dir |= PS2_DS2_RIGHT;
    uint16_t edge = (uint16_t)(dir & ~held);
    repeat = dir && dir == held ? repeat + 1 : 0;
    if (repeat > 24 && repeat % 6 == 0) edge |= dir & (PS2_DS2_LEFT | PS2_DS2_RIGHT | PS2_DS2_UP | PS2_DS2_DOWN);
    held = dir;
    if (!(b & PS2_DS2_START)) leaving = 0;
    hidden &= b; /* what closed the panel stays hidden until released */
    if (!orig || since > 6) return b & (uint16_t)~hidden;
    if (!open_) {
        if (touched || (!has_touch && (edge & PS2_DS2_START))) { open_ = 1; row = 0; *ours = 1; return 0; }
        return b & (uint16_t)~(hidden | (has_touch || leaving ? 0 : PS2_DS2_START));
    }
    *ours = 1;
    if (touched || edge & (PS2_DS2_START | PS2_DS2_SELECT | PS2_DS2_TRIANGLE | PS2_DS2_CROSS | PS2_DS2_CIRCLE)) {
        open_ = 0;
        hidden = b;
        save();
        if ((edge & PS2_DS2_START) && start_leaves()) {
            leaving = 1;
            hidden &= (uint16_t)~PS2_DS2_START;
            *ours = 0;
            return PS2_DS2_START;
        }
        return 0;
    }
    if (edge & PS2_DS2_UP) row = (row + rows() - 1) % rows();
    if (edge & PS2_DS2_DOWN) row = (row + 1) % rows();
    const int d = edge & PS2_DS2_RIGHT ? 1 : edge & PS2_DS2_LEFT ? -1 : 0;
    if (d && row == ROW_TYPE) type_ = (type_ + TYPES + d) % TYPES;
    if (d && row == ROW_TECH) { techniques += 10 * d; if (techniques < 0) techniques = 0; if (techniques > 100) techniques = 100; }
    if (d && row == ROW_RADAR) radar = !radar;
    return 0;
}

/* DEC-215: in the three games port 12 is the voice of the first fighter and
 * port 13 of the second; notes 40 and up are the techniques (the capsule's
 * name is on the screen: Kamehameha 50 / 42 then 43, Kaioken 40 / 41...),
 * below are blows, cries and throws. Port 11: effects of both. */
int dbz_padpage_common(uint32_t d) {
    static const uint8_t no[] = {0, 1, 2, 5, 8, 9, 10, 11, 14, 17, 18, 24, 26, 30, 31, 32, 33, 45, 52, 53, 57, 58, 59, 63, 64, 65, 66, 67, 69, 73, 81, 87};
    for (size_t i = 0; i < sizeof no; ++i) if (no[i] == d) return 1;
    return 0;
}
int dbz_padpage_note(uint32_t port, uint32_t d1, int* mark, int* cut) {
    *mark = *cut = 0;
    if (port == 11) fight = now + 600;
    if ((port == 12 || port == 13) && d1 >= 40 && now < fight) { /* not the voices of the menus */
        owner = (int)port - 11;
        until = now + 120;
        if (port != 12 || !techniques) return 0;
        *mark = 1;
        return 1;
    }
    if (port == 11) return techniques && owner == 1 && now < until && !dbz_padpage_common(d1);
    if (game == 3 && radar) { /* DEC-216 */
        if (port == 1 && d1 == 10 && dial) { /* the radar, every 150 pictures */
            uint32_t v;
            memcpy(&v, dial, 4);
            return now < dial_until || v != dial_was ? 2 : 0;
        }
        if (port == 10 && d1 == 17) { *cut = 2; return 2; } /* R1: search of ki */
    }
    return 0;
}

int dbz_padpage_install(Ps2Ctx* c, const DbzPadPageHost* h, const char* version, const char* file, int lang) {
    game = version && !strncmp(version, "Budokai ", 8) ? version[8] - '0' : 0;
    if (lang >= 0 && lang < DBZ_LANG_COUNT) pc_lang = lang;
    snprintf(path, sizeof path, "%s", file ? file : "");
    load();
    dial_gp = 0;
    for (size_t i = 0; version && i < sizeof dials / sizeof dials[0]; ++i)
        if (!strcmp(dials[i].name, version)) dial_gp = dials[i].gp;
    const BuildP* b = NULL;
    for (size_t i = 0; version && i < sizeof builds / sizeof builds[0]; ++i)
        if (!strcmp(builds[i].name, version)) b = &builds[i];
    if (!b) return 0;
    const size_t n = b->f[1].at ? 2 : 1;
    for (size_t i = 0; i < n; ++i) if (fnv(c->ram + b->f[i].at, b->f[i].size) != b->f[i].fnv) return 0;
    const Ps2Override ov[2] = {{b->f[0].at, page}, {b->f[1].at, page2}};
    Ps2Fn got[2] = {NULL, NULL};
    Ps2FuncEntry* t = ps2_override_table(c->funcs, c->func_count, ov, n, got);
    if (!t || !got[0] || (n == 2 && !got[1])) { free(t); return 0; }
    orig = got[0];
    orig2 = got[1];
    free(table);
    table = t;
    c->funcs = t;
    host = *h;
    return 1;
}
