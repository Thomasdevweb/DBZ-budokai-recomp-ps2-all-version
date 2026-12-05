/* FR : Packs de textures : nommer les PNG désignés par leur place sur le disque (ISSUE-119). */
/* Texture packs made by DBZ Studio (DEC-102) name the textures whose stored
 * size is not the size the GS is told (menus, portraits, title screen:
 * about half of DATA_JP.AFS) by their place on the disc,
 * "<ARCHIVE>/e<entry>_0x<offset>_t<texture>.png", since no hash of the GS
 * picture can be known without the game running. Here the game's side
 * reads each original from the disc (#AMT archive, read only), decodes its
 * stored w x h pixels and names them the way the renderer will (hash of
 * the top-left w x h texels of the texture, ps2_texpack_hash_rect). The
 * disc and the pack's names are untrusted: every offset and size is
 * checked; no code of the disc runs. */
#ifndef DBZ_TEXPLACES_H
#define DBZ_TEXPLACES_H

#include <stdio.h>
#include <stdint.h>

#include "graphics/ps2_texpack.h"
#include "iso/ps2_disc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Names the pack's places from the disc; returns the textures named
 * (unknown places reported to log, 8 at most). */
uint32_t dbz_texplaces_name(Ps2Disc* disc, Ps2TexPack* pack, FILE* log);

#ifdef __cplusplus
}
#endif
#endif
