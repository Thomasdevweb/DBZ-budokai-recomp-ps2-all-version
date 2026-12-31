/* FR : jeux connus du lanceur (tableau tire de games.json, DEC-176). */
#include "launcher_games.h"

#include <ctype.h>
#include <string.h>

static const LcGame games[] = {
#include "launcher_games.inc"
};

size_t lc_game_count(void) { return sizeof games / sizeof games[0]; }
const LcGame* lc_game_at(size_t i) { return i < lc_game_count() ? &games[i] : NULL; }

const LcGame* lc_game_by_boot(const char* b) {
    /* "SLPS_251.74" -> "SLPS-25174" */
    char s[11];
    if (strlen(b) != 11 || b[4] != '_' || b[8] != '.') return NULL;
    for (int i = 0; i < 4; ++i) s[i] = (char)toupper((unsigned char)b[i]);
    s[4] = '-';
    memcpy(s + 5, b + 5, 3);
    memcpy(s + 8, b + 9, 2);
    s[10] = 0;
    for (size_t i = 0; i < lc_game_count(); ++i)
        if (strcmp(games[i].serial, s) == 0) return &games[i];
    return NULL;
}

int lc_game_dump_known(const LcGame* g, const char* hex) {
    if (!g || strlen(hex) != 64) return 0;
    for (const char* p = g->sha256; strlen(p) >= 65; p += 65)
        if (strncmp(p, hex, 64) == 0 && p[64] == ' ') return 1;
    return 0;
}
