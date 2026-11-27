/* Native grafts for Dragon Ball Z (SLPS-25174) — DEC-076.
 *
 * Replaces a few recompiled functions of this game with native ones
 * (ps2_override_table) to add the "グラフィクス" entry to the game's own
 * 画面設定 (screen settings) menu. Nothing is installed unless the code in
 * RAM is byte for byte the one that was analysed. */
#ifndef DBZ_GRAFT_H
#define DBZ_GRAFT_H

#include "runtime/ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Checks the program in c->ram and, when it is the analysed build, points
 * c->funcs at a copy of the table with the native functions. Returns 1 when
 * installed, 0 otherwise (c unchanged). Call once, after the program is
 * loaded and c->funcs set. */
int dbz_graft_install(Ps2Ctx* c);

#ifdef __cplusplus
}
#endif
#endif /* DBZ_GRAFT_H */
