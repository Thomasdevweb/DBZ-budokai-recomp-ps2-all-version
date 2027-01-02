/* FR : Langue des versions europeennes choisie d'apres le PC, sans l'ecran du demarrage (DEC-202). */
/* See dbz_language.h. */
#include "dbz_language.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* cursor: the start screen's (32 bits, 0 .. 4); chosen: the language in use
 * (one byte), as Options > Language sets it, from `base` */
typedef struct BuildL {
    const char* name;
    uint32_t cursor, chosen;
    int base;
} BuildL;
static const BuildL builds[] = {
    {"Budokai 1, PAL", 0x004eceecu, 0x004cfb3cu, 0},
    {"Budokai 2, PAL", 0x003a4b98u, 0x00694068u, 0},
    {"Budokai 3, PAL", 0x008ad6bcu, 0x004e3e1cu, 2},
    {"Budokai 3 Collector's Edition, PAL", 0x008660bcu, 0x0042cef0u, 2},
};
static const char* const codes[DBZ_LANG_COUNT] = {"en", "fr", "de", "it", "es"};
static const char names1[DBZ_LANG_COUNT][5] = {"en.a", "fr.a", "ge.a", "it.a", "sp.a"};

enum { OFF, WAIT, MOVE, CONFIRM, FADE, PLAY };
#define PAD_DOWN 0x0040u /* PS2_DS2_DOWN */
#define PAD_CROSS 0x4000u
/* in VBLANKs: a press every STEP, held HELD; the screen must answer before
 * LIMIT; after the confirmation the screen takes FADED to go; a language is
 * the player's choice once it has stayed STEADY */
enum { STEP = 10, HELD = 4, LIMIT = 900, FADED = 100, STEADY = 120 };

static const BuildL *B, *version_of;
static int want, kept = -1, moves, seen, before;
static unsigned t, since;
static _Atomic int step;
static _Atomic uint16_t held;
static char path[1100];

static uint32_t rd32(const Ps2Ctx* c, uint32_t a) {
    uint32_t v;
    memcpy(&v, c->ram + a, 4);
    return v;
}
static int code_of(const char* s) { /* "fr", "fr-FR", "FR_fr" */
    for (int i = 0; i < DBZ_LANG_COUNT; ++i)
        if ((s[0] | 32) == codes[i][0] && (s[1] | 32) == codes[i][1] && !((s[2] | 32) >= 'a' && (s[2] | 32) <= 'z')) return i;
    return DBZ_LANG_COUNT;
}

int dbz_language_pick(const char* country, const char* locales) {
    /* countries where one of the five languages is the common one; those
     * with several of them (Belgium, Switzerland, Luxembourg, Canada) are
     * left to the system's language */
    static const struct { const char* in; int lang; } by[] = {
        {"FR MC SN CI ML BF NE TG BJ GA CG CD GN RE GP MQ GF NC PF YT PM WF BL MF ", DBZ_LANG_FR},
        {"DE AT LI ", DBZ_LANG_DE},
        {"IT SM VA ", DBZ_LANG_IT},
        {"ES MX AR CO CL PE VE EC GT CU BO DO HN PY SV NI CR PA UY PR AD ", DBZ_LANG_ES},
        {"US GB IE AU NZ ZA ", DBZ_LANG_EN},
    };
    if (country && country[0] && country[1] && !country[2]) {
        const char want_[4] = {country[0], country[1], ' ', 0};
        for (size_t i = 0; i < sizeof by / sizeof by[0]; ++i)
            for (const char* p = by[i].in; *p; p += 3)
                if (!memcmp(p, want_, 3)) return by[i].lang;
    }
    for (const char* p = locales; p && *p;) {
        const int l = code_of(p);
        if (l != DBZ_LANG_COUNT) return l;
        p = strchr(p, ',');
        if (p) ++p;
    }
    return DBZ_LANG_EN;
}

static void keep(int lang) {
    if (!path[0] || lang == kept) return;
    kept = lang;
    FILE* f = fopen(path, "w");
    if (!f || fprintf(f, "%s\n", codes[lang]) < 0) fprintf(stderr, "language: %s not written\n", path);
    if (f) (void)fclose(f);
    fprintf(stderr, "language: %s chosen in the game, kept for the next start (DEC-202)\n", codes[lang]);
}

int dbz_language_install(const char* version, const char* dir, const char* country, const char* locales) {
    B = NULL;
    step = OFF;
    held = 0;
    path[0] = 0;
    kept = -1;
    t = since = 0;
    moves = seen = 0;
    before = -1;
    for (size_t i = 0; version && i < sizeof builds / sizeof builds[0]; ++i)
        if (!strcmp(builds[i].name, version)) B = &builds[i];
    version_of = B;
    if (!B) return 0;
    const char* e = getenv("DBZ_LANGUAGE");
    if (e && !strcmp(e, "ask")) { B = NULL; return 0; }
    if (dir && dir[0] && (size_t)snprintf(path, sizeof path, "%s/language.txt", dir) >= sizeof path) path[0] = 0;
    const char* why = "the system";
    want = dbz_language_pick(country, locales);
    FILE* f = path[0] ? fopen(path, "r") : NULL;
    char line[16] = "";
    if (f) {
        if (fgets(line, sizeof line, f) && strlen(line) >= 2 && code_of(line) != DBZ_LANG_COUNT) {
            want = kept = code_of(line);
            why = "the last choice in the game";
        }
        (void)fclose(f);
    }
    if (e && strlen(e) >= 2 && code_of(e) != DBZ_LANG_COUNT) {
        want = code_of(e);
        why = "DBZ_LANGUAGE";
    }
    step = WAIT;
    fprintf(stderr, "language: %s, from %s (country %s, languages %s) (DEC-202)\n", codes[want], why,
            country && country[0] ? country : "unknown", locales && locales[0] ? locales : "unknown");
    return 1;
}

/* FR : langue du jeu ; dans Budokai 1 elle est lue dans les noms des fichiers de texte (ISSUE-168). */
/* The language of the game, -1 unknown. Budokai 1 writes it into the names
 * of its text files ("..._fr.a..."); while that place holds something else
 * (a screen's code is being loaded) the last one read is kept. */
static int language_of(const Ps2Ctx* c) {
    static int last = -1;
    if (!version_of) return -1;
    const uint8_t* p = c->ram + version_of->chosen;
    if (version_of == &builds[0]) {
        for (int i = 0; i < DBZ_LANG_COUNT; ++i) if (!memcmp(p, names1[i], 4)) last = i;
        return last;
    }
    const int l = (int)*p - version_of->base;
    return l >= 0 && l < DBZ_LANG_COUNT ? l : -1;
}
int dbz_language_shown(const Ps2Ctx* c) { return language_of(c); }
int dbz_language_busy(void) { const int s = step; return s != OFF && s != PLAY; }
uint16_t dbz_language_buttons(void) { return held; }

void dbz_language_vblank(const Ps2Ctx* c) {
    if (!B || step == OFF) return;
    ++t;
    ++since;
    if (step == PLAY) {
        const int now = language_of(c);
        if (now != before) {
            before = now;
            since = 0;
        }
        if (now == want) seen = 1; /* the answer is in place */
        else if (seen && since >= STEADY && now >= 0 && now < DBZ_LANG_COUNT) { /* Options > Language */
            want = now;
            keep(now);
        }
        return;
    }
    if (step == FADE) {
        if (since >= FADED) step = PLAY;
        return;
    }
    if (t > LIMIT) { /* not as expected: the player answers */
        fprintf(stderr, "language: the start screen did not answer, shown (DEC-202)\n");
        held = 0;
        step = OFF;
        return;
    }
    const uint32_t at = rd32(c, B->cursor);
    const unsigned phase = t % STEP;
    if (phase == HELD) held = 0;
    if (phase != 0) return;
    if (step == CONFIRM) { /* pressed and released */
        fprintf(stderr, "language: %s confirmed at VBLANK %u (DEC-202)\n", codes[want], t);
        since = 0;
        step = FADE;
        return;
    }
    if (step == WAIT) {
        /* the screen listens once the cursor has gone from 0 to 1 */
        if (at == 1 && moves) step = MOVE;
        else {
            moves = at == 0;
            held = PAD_DOWN;
            return;
        }
    }
    if (at >= DBZ_LANG_COUNT) return;
    if ((int)at == want) {
        held = PAD_CROSS;
        step = CONFIRM;
    } else {
        held = PAD_DOWN;
    }
}
