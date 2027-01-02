/* FR : Dessin des boutons de la manette branchée (Xbox, PlayStation, Switch, clavier, générique) dans les images du jeu (DEC-211). */
/* Pictures of buttons, drawn by this code (strokes and discs: no font, no
 * picture) at the places and sizes of the game's own. No SDL here. */
#ifndef DBZ_PADICONS_H
#define DBZ_PADICONS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* what the player holds */
enum {
    DBZ_PAD_ORIGINAL, /* the game's own pictures (PlayStation 2 / 3 pads, adapters with crosses and circles) */
    DBZ_PAD_XBOX360, DBZ_PAD_XBOX, DBZ_PAD_PS4, DBZ_PAD_PS5, DBZ_PAD_SWITCH,
    DBZ_PAD_ABXY,     /* other pads with A at the bottom (Steam Deck...) */
    DBZ_PAD_GENERIC,  /* letters not known: the place of the button among the four */
    DBZ_PAD_KEYBOARD, DBZ_PAD_KINDS
};
/* the game's buttons */
enum {
    DBZ_BTN_CROSS, DBZ_BTN_CIRCLE, DBZ_BTN_SQUARE, DBZ_BTN_TRIANGLE,
    DBZ_BTN_L1, DBZ_BTN_R1, DBZ_BTN_L2, DBZ_BTN_R2, DBZ_BTN_START, DBZ_BTN_SELECT, DBZ_BTN_COUNT
};
/* keyboard: key[button] = 'A'..'Z', '0'..'9', or one of these */
enum { DBZ_KEY_ENTER = 1, DBZ_KEY_BACK = 2 };

typedef struct DbzPad {
    uint8_t kind;
    uint8_t swapped;            /* cross and circle exchanged in the menus (DEC-110) */
    uint8_t key[DBZ_BTN_COUNT];
} DbzPad;

/* 1 if this button has another picture than the game's own with this pad. */
int dbz_padicon_changes(const DbzPad* p, int button);
/* w x h RGBA (alpha 0..255, colours not multiplied), cleared first. */
void dbz_padicon_draw(const DbzPad* p, int button, int w, int h, uint8_t* rgba);

#ifdef __cplusplus
}
#endif
#endif
