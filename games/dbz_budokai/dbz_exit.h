/* FR : EXIT dans les ecrans titre et les menus principaux des trois Budokai (DEC-201). */
/* DEC-201: a way out of the game on the title screen, on the New Game / Load
 * Game menu and on the main menu of Budokai 1, 2 and 3: a small panel
 * "L1 : EXIT", then a question. The functions of these three screens (found
 * by listing what each screen calls) are wrapped: nothing is shown anywhere
 * else, and the menu behind gets no button while the question is asked. Budokai 1
 * has an EXIT entry in its start menu instead (DEC-097, DEC-209). */
#ifndef DBZ_EXIT_H
#define DBZ_EXIT_H

#include "runtime/ps2_runtime.h"

typedef struct DbzExitHost {
    void* user;
    void (*quit)(void* user); /* never returns */
    /* ps2_toast_panel: lines (NULL: none), their number, 0 corner / 1 centre */
    void (*panel)(const char* const* lines, int n, int place);
} DbzExitHost;

/* After dbz_graft_install, before the game starts. 1 when this version is
 * known (its code checked), 0: c unchanged. */
int dbz_exit_install(Ps2Ctx* c, const DbzExitHost* h);
/* cross and circle exchanged in the menus (DEC-110): the question says so */
void dbz_exit_swapped(int on);
void dbz_exit_vblank(void);
/* name of the version recognised, NULL: none */
const char* dbz_exit_version(void);

#endif /* DBZ_EXIT_H */
