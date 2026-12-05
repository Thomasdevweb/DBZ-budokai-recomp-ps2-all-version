/* Community texture packs (DEC-073): the game's textures stay the originals
 * unless the player chooses a pack in the launcher's Mods tab.
 *
 * Name of a texture: 16 lowercase hex digits, a 64-bit FNV-1a hash of the
 * texture as the GS reads it, decoded to RGBA (CLUT and TEXA applied):
 * width and height (2^TW, 2^TH) as two little-endian 16-bit values, then
 * the texels row by row, R G B A each (A on the GS scale, 0x80 = opaque).
 * The same picture therefore gets the same name wherever the game puts it
 * in local memory; another palette makes another texture.
 *
 * Pack: a .zip whose entries "<name>.png" (in any folder) replace the
 * texture of that name. DEC-085: the file name may go on after the name
 * ("<name>_goku face.png": '_', '-', ' ' or '.' then any words), and a
 * "textures.txt" at the root may give any file to a texture, one
 * "<name> = <path in the pack>.png" per line ('#': comment); it wins over
 * file names. The PNG may have any size (more detail); it covers the
 * original's rectangle, so it should keep the original's proportions. Its
 * alpha is the usual 0..255 scale (exported textures are written that way:
 * GS alpha x 2, 0x80 and above -> 255).
 *
 * Export: every texture drawn is written once as <dir>/<name>.png, to make
 * packs from. Nothing here runs game code. */
#ifndef PS2_TEXPACK_H
#define PS2_TEXPACK_H

#include <stddef.h>
#include <stdint.h>

#include "graphics/ps2_gs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2TexPack Ps2TexPack;

/* Pack in a .zip; NULL (message in err) if it cannot be read or names no
 * texture. The file is read into memory once. */
Ps2TexPack* ps2_texpack_open(const char* zip_path, char* err, size_t err_size);
/* DEC-101: a pack made of several sources (one per mod), the first added
 * winning when two name the same texture. An empty pack, then: */
Ps2TexPack* ps2_texpack_new(void);
/* a .zip, only its entries under "<prefix>/" when prefix is not empty
 * (textures.txt then at "<prefix>/textures.txt", paths relative to it); */
uint32_t ps2_texpack_add_zip(Ps2TexPack* p, const char* zip_path, const char* prefix, char* err, size_t err_size);
/* a folder and its files (paths relative to dir, '/' separators, listed by
 * the caller; textures.txt among them is read). Both return the names added
 * (0: none, reason in err; the source is kept, it names nothing). */
uint32_t ps2_texpack_add_dir(Ps2TexPack* p, const char* dir, const char* const* files, uint32_t n, char* err, size_t err_size);
void ps2_texpack_close(Ps2TexPack* p);
/* Entries ("<name>.png") of the pack. */
uint32_t ps2_texpack_count(const Ps2TexPack* p);
/* ISSUE-120: name of entry i (0 <= i < count), in increasing order; the
 * texture cache preloads them all. */
uint64_t ps2_texpack_name(const Ps2TexPack* p, uint32_t i);
/* 1 if the pack replaces texture `hash`. */
int ps2_texpack_has(const Ps2TexPack* p, uint64_t hash);
/* The replacement as 8-bit RGBA (GS alpha scale, 0x80 = opaque), malloc'd;
 * NULL if missing or unreadable (counted, reported once). May be called
 * from several threads at once (ISSUE-120: the texture cache's workers). */
uint8_t* ps2_texpack_load(Ps2TexPack* p, uint64_t hash, uint32_t* w, uint32_t* h);

/* ISSUE-119: PNG files named by their place on the disc instead of a hash,
 * "<folder>/e<entry>_0x<offset>_t<texture>.png" (DBZ Studio, DEC-102: the
 * textures whose stored size is not the GS size). The game's own code
 * (it knows its disc) reads the original of each, names it and gives the
 * names back with ps2_texpack_name_places. */
typedef struct Ps2TexPlace {
    char archive[32];  /* folder: the archive's file name without ".AFS" */
    uint32_t entry;    /* entry of the archive */
    uint32_t offset;   /* offset of the texture archive in the entry */
    uint32_t texture;  /* texture in it */
} Ps2TexPlace;
/* Area of a texture that a named place covers: the stored w x h pixels at
 * the top left of a 2^tw x 2^th texture. */
typedef struct Ps2TexRect { uint32_t tw, th, w, h; } Ps2TexRect;
uint32_t ps2_texpack_places(const Ps2TexPack* p);
int ps2_texpack_place(const Ps2TexPack* p, uint32_t i, Ps2TexPlace* out);
/* names[i] (0: not found) = ps2_texpack_hash_rect of the w x h stored
 * pixels of place i, rects[i] its area: the places become entries (after
 * the names written in the pack). Call once, before the pack is used;
 * the places are then forgotten. Returns the entries added. */
uint32_t ps2_texpack_name_places(Ps2TexPack* p, const uint64_t* names, const Ps2TexRect* rects);
/* The distinct areas of the named places, sorted by tw, th, w, h. */
const Ps2TexRect* ps2_texpack_rects(const Ps2TexPack* p, uint32_t* n);
/* Texture decoded as the GS reads it: 2^tw x 2^th RGBA texels. clut: the
 * 512 halfwords of the CLUT for paletted formats (NULL: gs->clut). Returns
 * 0 if the format is not a texture format. */
int ps2_texpack_decode(const Ps2Gs* gs, uint64_t tex0, uint64_t texa, const uint16_t* clut, uint8_t* rgba);
/* Name of a decoded texture. */
uint64_t ps2_texpack_hash(const uint8_t* rgba, uint32_t w, uint32_t h);
/* ISSUE-119: name of the w x h texels at the top left of a picture whose
 * rows are `stride` texels apart (the same as ps2_texpack_hash of them). */
uint64_t ps2_texpack_hash_rect(const uint8_t* rgba, uint32_t stride, uint32_t w, uint32_t h);
/* Writes <dir>/<16 hex>.png (alpha doubled) unless it exists; 1 if written. */
int ps2_texpack_export(const char* dir, uint64_t hash, const uint8_t* rgba, uint32_t w, uint32_t h);

#ifdef __cplusplus
}
#endif
#endif
