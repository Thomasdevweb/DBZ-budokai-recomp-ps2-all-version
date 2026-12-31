/* Sound made a little longer or shorter without changing its pitch (DEC-175).
 *
 * When the PC does not keep the pace, the game makes less sound than the
 * device plays: the queue empties and the sound is cut. Longer: a short
 * piece of what was just played (4 to 16 ms, the one whose waveform goes on
 * best) is played again, joined by a crossfade. Shorter, once the game has
 * caught up: a short piece is left out the same way. Otherwise the sound
 * goes through untouched, bit for bit. No SDL here (tests).
 * FR : son legerement etire ou raccourci, sans changer la hauteur, pour ne
 * pas etre coupe quand le PC ne suit pas. La vitesse du jeu ne change pas. */
#ifndef PS2_STRETCH_H
#define PS2_STRETCH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_STRETCH_FADE 192      /* crossfade, frames (4 ms at 48 kHz) */
#define PS2_STRETCH_LAG_MIN 192   /* shortest piece repeated or left out */
#define PS2_STRETCH_LAG_MAX 768   /* longest (16 ms) */
#define PS2_STRETCH_CHOICE 576    /* room waited for before a piece is repeated: a real choice of lengths (12 ms: one period at 83 Hz) */
#define PS2_STRETCH_IN_MAX 1024   /* frames a call takes at most */
#define PS2_STRETCH_OUT_MAX (PS2_STRETCH_IN_MAX + PS2_STRETCH_LAG_MAX)
/* at most this part of the sound added (45 instead of 60 pictures/s: 33 %),
 * or left out (small: only to get back to the usual delay) */
#define PS2_STRETCH_ADD_PCT 40
#define PS2_STRETCH_CUT_PCT 8

typedef struct Ps2Stretch {
    int16_t hist[2 * PS2_STRETCH_LAG_MAX]; /* the last frames given, oldest first */
    uint32_t have;                         /* of which valid */
    int32_t add_credit, cut_credit;        /* frames that may be added / left out now, x 100 */
    uint64_t added, cut;                   /* frames, since ps2_stretch_init */
} Ps2Stretch;

void ps2_stretch_init(Ps2Stretch* s);
/* n frames (1..PS2_STRETCH_IN_MAX) of 16-bit stereo to out (room for
 * PS2_STRETCH_OUT_MAX frames); want: 1 longer, -1 shorter, 0 as it is. The
 * frames written: n when nothing was changed. */
uint32_t ps2_stretch_run(Ps2Stretch* s, const int16_t* in, uint32_t n, int want, int16_t* out);

#ifdef __cplusplus
}
#endif
#endif
