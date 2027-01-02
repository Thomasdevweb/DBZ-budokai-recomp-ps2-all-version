/* FR : Page « Manette PC » dans les reglages de manette des trois Budokai, et sons envoyes au haut-parleur de la manette (DEC-214, DEC-215, DEC-216). */
/* DEC-214: on the game's own controller settings page, the touchpad (DualShock 4,
 * DualSense) or START on the other pads (DEC-222) opens a small
 * panel: type of controller (Auto, or one of the list: the pictures of
 * buttons follow), sound of the techniques in the controller's speaker, and
 * for Budokai 3 the sound of the Dragon Ball radar. The function of that
 * page (one per edition, its code checked) is wrapped: nothing is shown
 * anywhere else, and the game gets no button while the panel is open.
 * DEC-215 / 216: which notes of the sound effects go to the speaker. No SDL. */
#ifndef DBZ_PADPAGE_H
#define DBZ_PADPAGE_H

#include "runtime/ps2_runtime.h"

typedef struct DbzPadPageHost {
    /* ps2_toast_menu */
    void (*menu)(const char* title, const char* const* label, const char* const* value, int rows, int cur, const char* foot);
} DbzPadPageHost;

/* version: dbz_exit_version(); file: where the settings are kept (NULL: not
 * kept); lang: DBZ_LANG_* of the PC, for the editions with one language.
 * 1: the page of this version is known; 0: c unchanged (the settings of the
 * file are still read and used). */
int dbz_padpage_install(Ps2Ctx* c, const DbzPadPageHost* h, const char* version, const char* file, int lang);
/* each VBLANK. detected: DBZ_PAD_* of the pad in use; speaker: 1 when the
 * speaker of a DualShock 4 / DualSense is open; touch: 1 when the pad has a
 * touchpad; start: letter of the key for START, 0: Enter */
void dbz_padpage_vblank(const Ps2Ctx* c, int detected, int speaker, int touch, char start);
/* buttons held (PS2_DS2_*), touchpad pressed, left stick; what the game must get. *ours: 1
 * when the sticks must be centred too */
uint16_t dbz_padpage_pad(uint16_t buttons, int touch, int lx, int ly, int* ours);

int dbz_padpage_type(void);       /* DBZ_PAD_*, -1: automatic */
int dbz_padpage_techniques(void); /* 0..100 % */
int dbz_padpage_radar(void);
int dbz_padpage_speaker_wanted(void); /* one of the two is on */

/* A note of the sound effects starts: 0 not for the speaker, 1 technique,
 * 2 radar / search of ki. *mark: techniques, the effects of port 11 already
 * sounding belong to it too; *cut: 2, the radar stops in the speaker. */
int dbz_padpage_note(uint32_t port, uint32_t d1, int* mark, int* cut);
/* effect of port 11 heard in every exchange of blows (never a technique) */
int dbz_padpage_common(uint32_t d1);

#endif
