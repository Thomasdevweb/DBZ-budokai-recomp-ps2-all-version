/* FR : Ce que la page graphique de Budokai 1 partage avec celle de Budokai 2 et 3 (DEC-193). */
/* DEC-193: the settings of the graphics page, shared by the three games:
 * the rows, their values and what changing one does are those of
 * dbz_graft.c; each game draws them with its own letters. Internal to
 * games/dbz_budokai. */
#ifndef DBZ_GRAFT_PAGE_H
#define DBZ_GRAFT_PAGE_H

#include "dbz_graft.h"

/* ASPECT, FPS, FULL SCREEN, SIZE, SCALE, DYNAMIC, FILTER, VSYNC, HDR, API */
#define DBZ_PAGE_ROWS 10
#define DBZ_PAGE_SCALE 4

/* the host whose settings the page changes (NULL: none) */
void dbz_page_host(const DbzHost* h);
/* reads the settings again */
void dbz_page_open(void);
/* the value of a row: its text, or NULL for a row shown as on / off (*on) */
const char* dbz_page_value(int row, char* s, size_t n, int* on);
/* next (dir 1) or previous (-1) value of a row, given to the host; 1 when
 * the size SCALE shows may have changed too, 0 otherwise */
int dbz_page_change(int row, int dir);
/* the aspect chosen: 0 4:3, 1 16:9, 2 16:10 */
int dbz_page_aspect(void);
/* 1 when the point (x, y) is inside the character drawn by this program
 * (capitals, digits, x : % !), 18 rows high, strokes of radius r; width of
 * the character (0: not one of them) */
int dbz_page_stroke(char ch, float x, float y, float r);
int dbz_page_stroke_width(char ch);
/* DEC-209: the same for the letters of the EXIT entries (small letters, two
 * Japanese words; letters below the line down to 21 + r), and the words:
 * lang as DBZ_LANG_*, 5: Japanese; i 0: the entry, 1: its description */
int dbz_page_title_letter(char ch, float x, float y, float r);
float dbz_page_title_width(char ch);
const char* dbz_page_exit_word(int lang, int i);

/* ---- dbz23_graft.c: Budokai 2 and 3 */
int dbz23_install(Ps2Ctx* c, const DbzHost* h);
int dbz23_game(void); /* 2, 3, or 0 when not installed */
int dbz23_region(void);
void dbz23_vblank(Ps2Ctx* c);
int dbz23_in_fight(void);
uint64_t dbz23_fight_vblanks(void);
/* DEC-209: the start menu (new game / load / continue), called in the place
 * of its function `orig`, draws and drives an EXIT entry below its own. 0:
 * nothing done, 1: done, 2: EXIT was chosen. */
int dbz23_title(Ps2Ctx* c, Ps2Fn title_fn);
int dbz23_has_title(void);

#endif /* DBZ_GRAFT_PAGE_H */
