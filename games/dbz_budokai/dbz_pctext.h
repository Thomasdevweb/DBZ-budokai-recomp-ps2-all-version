/* FR : Textes « carte mémoire PS2 » des trois jeux réécrits pour le PC, avec les lettres du jeu (DEC-210). */
/* The games tell the player about the "memory card (PS2)", the console and
 * its slots in pictures of text (#AMT textures), in every language. Those
 * pictures are drawn again with sentences for the PC: the letters are cut
 * from the game's own pictures, read from the player's disc, when the game
 * reads the sectors of a picture. Nothing of the game is kept here (only
 * places and sizes: dbz_pctext.inc, generated) and the image is never
 * written. The same way, the pictures of the PlayStation 2's buttons become
 * those of the pad or keyboard in use (DEC-211, dbz_padicons.h). A disc whose pictures are not the known ones is left as it is. */
#ifndef DBZ_PCTEXT_H
#define DBZ_PCTEXT_H

#include <stdint.h>

#include "dbz_budokai/dbz_padicons.h"
#include "iso/ps2_disc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Recognises the edition by one of its pictures. 1 if its texts are known;
 * d stays open as long as dbz_pctext_apply is called. */
int dbz_pctext_open(Ps2Disc* d);
/* The sectors [lsn, lsn + count) just read into out: the pictures of text
 * they hold are replaced. Same thread as the reads. */
void dbz_pctext_apply(uint32_t lsn, uint32_t count, uint8_t* out);
/* Pictures drawn so far (tests, log). */
uint32_t dbz_pctext_drawn(void);
/* DEC-211: what the player holds now. The pictures of buttons read from now
 * on are this pad's; those already in the game's memory (ram, size bytes,
 * may be NULL) are changed there. Returns the pictures changed in ram. */
uint32_t dbz_pctext_pad(const DbzPad* pad, uint8_t* ram, uint32_t size);
void dbz_pctext_close(void);

#ifdef __cplusplus
}
#endif
#endif
