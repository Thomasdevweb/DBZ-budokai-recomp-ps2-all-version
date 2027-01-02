/* FR : Messages poses sur l'image du jeu (trophee obtenu) et leur petit son (DEC-199). */
/* Messages over the picture (DEC-199): a panel drawn at the size of the
 * picture shown, put into it only while it is captured (Ps2Gs.overlay): the
 * game's own buffers are as before right after. Every renderer shows it.
 * The letters are drawn from outlines (ps2_toast_font.inc), the chime is
 * computed: nothing here comes from the games. */
#ifndef PS2_TOAST_H
#define PS2_TOAST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A trophy obtained: grade 0 bronze, 1 silver, 2 gold, 3 platinum. UTF-8.
 * From the game's thread only; shown one after the other. */
void ps2_toast_trophy(const char* name, int grade);

/* A panel kept on the picture until replaced, e.g. a hint or a question
 * (lines: 1 to 3 texts, NULL for none; lines == NULL: removed). place 0: top
 * left, 1: centre. From the game's thread only. */
void ps2_toast_panel(const char* const* lines, int n, int place);

/* DEC-214: a menu in the middle: a title, rows (a label and a value, the
 * current one marked) and a line under them. rows 0: the title alone, top
 * left. title NULL: removed. A panel of its own, over the two others. */
void ps2_toast_menu(const char* title, const char* const* label, const char* const* value, int rows, int cur, const char* foot);

/* Shape of the picture on the screen: 0: 4:3, 1: 16:9, 2: 16:10 (the
 * picture is stretched to it: the messages are drawn narrower). */
void ps2_toast_aspect(int aspect);

/* Ps2Gs.overlay (see there), from the thread that captures the pictures. */
int ps2_toast_overlay(void* user, int i, uint32_t w, uint32_t h, const uint32_t** px, uint32_t* stride, uint32_t rect[4]);

/* Adds the chime to sound about to be played (48 kHz, left / right); 0:
 * nothing to add, lr as it was. From the thread that produces the sound. */
int ps2_toast_mix(int16_t* lr, uint32_t frames);
int ps2_toast_sounding(void); /* ps2_toast_mix would add something */

#ifdef __cplusplus
}
#endif
#endif /* PS2_TOAST_H */
