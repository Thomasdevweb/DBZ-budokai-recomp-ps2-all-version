/* FR : Langue des versions europeennes choisie d'apres le PC, sans l'ecran du demarrage (DEC-202). */
/* DEC-202: the European versions ask for the language at each start. It is
 * now answered for the player, as a pad would: the cursor is moved to the
 * language wanted, checked in the game's memory, then confirmed; the screen
 * is not shown meanwhile. The language stays in Options > Language, and the
 * one chosen there is kept for the next start. When the cursor does not
 * move as expected, the game's screen is simply shown. */
#ifndef DBZ_LANGUAGE_H
#define DBZ_LANGUAGE_H

#include "runtime/ps2_runtime.h"

/* The game's order; DBZ_LANG_COUNT: none */
enum { DBZ_LANG_EN, DBZ_LANG_FR, DBZ_LANG_DE, DBZ_LANG_IT, DBZ_LANG_ES, DBZ_LANG_COUNT };

/* The language for a country (ISO 3166, "" when unknown) and a list of
 * system languages ("fr-FR,en-US", may be ""): the country's when it speaks
 * one of them only, else the first system language the game has, else English. */
int dbz_language_pick(const char* country, const char* locales);

/* version: dbz_exit_version(); dir: where the choice is kept (NULL: not
 * kept). DBZ_LANGUAGE=en|fr|de|it|es: that one; =ask: the game's screen. 1:
 * the screen will be answered; 0: nothing to do for this version. */
int dbz_language_install(const char* version, const char* dir, const char* country, const char* locales);
void dbz_language_vblank(const Ps2Ctx* c);
/* the language in use (DBZ_LANG_*), -1 when this version has only one */
int dbz_language_shown(const Ps2Ctx* c);
/* 1 while the screen is being answered: no picture, no sound, and the first
 * pad holds only dbz_language_buttons (PS2_DS2_*) */
int dbz_language_busy(void);
uint16_t dbz_language_buttons(void);

#endif /* DBZ_LANGUAGE_H */
