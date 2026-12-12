/* FR : Recherche des mods dans le dossier mods (dossiers et .zip), état activé, pack de textures combiné (DEC-101). */
/* Finding the mods of the mods folder (DEC-101), shared by the launcher and
 * the game host. Each folder or .zip with a mod.json at its root is a mod;
 * a .zip without one is an older texture pack (DEC-073), listed as a
 * texture-only mod "pack-<file name>" switched on / off in the launcher.
 * Uses SDL3 to list folders (Windows and Linux paths). */
#ifndef PS2_MODS_SCAN_H
#define PS2_MODS_SCAN_H

#include <stdint.h>
#include <stdio.h>

#include "graphics/ps2_texpack.h"
#include "runtime/ps2_mods.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Mods of mods_dir into out (in priority order, highest first: the order of
 * the state_text lines, then by id, ps2_mods_sort; an id met twice: the mod
 * whose file name comes first, in byte order, is kept), enabled from
 * state_text (the mods.ini text, may be NULL) or the manifest's default. Bad manifests are reported on log (may be NULL) and
 * skipped. Returns the number found. Free each with ps2_mod_free. */
uint32_t ps2_mods_scan(const char* mods_dir, Ps2Mod* out, uint32_t max, const char* state_text, FILE* log);

/* Adds the textures of the enabled mods to p, in the order of mods.
 * Returns the textures named. */
uint32_t ps2_mods_add_textures(const Ps2Mod* mods, uint32_t n, Ps2TexPack* p, FILE* log);

/* Reads a whole text file (NULL if missing); free() it. */
char* ps2_mods_read_text(const char* path, size_t max);

#ifdef __cplusplus
}
#endif
#endif
