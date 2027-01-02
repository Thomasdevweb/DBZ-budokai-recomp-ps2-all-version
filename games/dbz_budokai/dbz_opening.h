/* FR : Opening japonais dans les versions européennes, lu sur l'ISO japonaise du joueur (DEC-212). */
/* The Japanese opening in the European editions (DEC-212). Nothing of the
 * games is shipped: the pictures and the song are read from the player's own
 * Japanese image, next to the European one; neither is written.
 *  - Budokai 2 and 3: the opening is a movie file; the Japanese file answers
 *    in its place.
 *  - Budokai 1: the opening is played by the game's engine. The European
 *    program still knows it, but its archives keep only a one-byte
 *    placeholder for each of its files and its list of demos never names it.
 *    The archives DATA_xx.AFS are served with the Japanese files in those
 *    places (the archive library adds up sizes, so what follows is moved),
 *    and the opening takes its turn in the list, as in the American edition.
 *    The lyrics written over it are not shown.
 * The files served this way sit after the last sector of the European image. */
#ifndef DBZ_OPENING_H
#define DBZ_OPENING_H

#include <stddef.h>
#include <stdint.h>

#include "iso/ps2_disc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* jp_iso: the Japanese image of the same game. 1 if the opening is served;
 * else 0, the reason in why, and everything answers as the disc. */
int dbz_opening_open(Ps2Disc* eur, const char* jp_iso, char* why, size_t why_size);
/* Budokai 1: puts the opening in the program's list of demos. ram: the
 * program just loaded, size bytes. 1 if done or not needed. */
int dbz_opening_program(uint8_t* ram, uint32_t size);
/* As ps2_disc_find / ps2_disc_read / ps2_disc_sectors on eur. */
int dbz_opening_find(Ps2Disc* eur, const char* path, uint32_t* lsn, uint32_t* size);
int dbz_opening_read(Ps2Disc* eur, uint32_t lsn, uint32_t count, uint8_t* out);
uint32_t dbz_opening_sectors(Ps2Disc* eur);
void dbz_opening_close(void);

#ifdef __cplusplus
}
#endif
#endif
