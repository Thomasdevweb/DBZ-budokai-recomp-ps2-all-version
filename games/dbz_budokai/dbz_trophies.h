/* FR : Trophées : suit la progression du jeu en mémoire et note ceux obtenus pour le lanceur (DEC-194). */
/* Trophies (DEC-194). The games know nothing about them: their own progress
 * (episodes, tournament wins, unlocked characters and modes) is read from
 * RAM and the trophies obtained are written to a small text file next to
 * the memory card of the version, "trophies.txt", that the launcher reads:
 *     <id> <YYYY-MM-DDTHH:MM:SS>
 * Nothing of the game is changed. Only the builds whose code is the
 * analysed one are followed. The names, texts and pictures are the
 * launcher's (launcher-qt/resources/trophies.json, same ids). */
#ifndef DBZ_TROPHIES_H
#define DBZ_TROPHIES_H

#include "runtime/ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/* After dbz_graft_install, before the game starts. dir: folder of the
 * memory card (NULL or "": nothing is written). Returns the game followed
 * (1, 2, 3), 0 when the program is not an analysed build. */
int dbz_trophies_install(Ps2Ctx* c, const char* dir);
/* At each VBLANK, from the game's thread. */
void dbz_trophies_vblank(Ps2Ctx* c);

/* Called at each trophy obtained while playing, from the game's thread: its
 * name (UTF-8, as in the launcher) and grade (0 bronze, 1 silver, 2 gold, 3
 * platinum). The platinum, deduced when all the others are there, too.
 * FR : appele a chaque trophee gagne en partie. */
void dbz_trophies_tell(void (*fn)(const char* name, int grade));

/* The ids a game can give (tests); NULL past the end. */
const char* dbz_trophies_id(int game, int i);

#ifdef __cplusplus
}
#endif
#endif /* DBZ_TROPHIES_H */
