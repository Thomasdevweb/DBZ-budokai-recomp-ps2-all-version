/* FR : Textures du jeu (#AMT) : lecture, décodage RGBA, nom de pack de textures, recherche dans les autres fichiers (DEC-102). */
/* Texture archives "#AMT" of Dragon Ball Z Budokai (SLPS-25174), DEC-102.
 *
 * Layout found by reading the disc's files (DATA_JP.AFS: 939 archives on
 * their own, others inside models #AMO and other containers) and checked
 * by decoding them (faces, menus' labels):
 *   +0x00 "#AMT", +0x10 u32 count, +0x20 count x u32: offset of each
 *   texture's 0x30-byte header (relative to the archive), 0 = none.
 *   Texture header: +0x08 u32 PSM (0x13 PSMT8, 0x14 PSMT4, 0 PSMCT32),
 *   +0x0c u16 TW, +0x0e u16 TH (log2 of the size the GS is told),
 *   +0x10 u16 width, +0x12 u16 height (pixels stored), +0x14 u32 offset of
 *   the pixels, +0x18 u32 their bytes, +0x24 u32 offset of the palette,
 *   +0x28 u32 its bytes (0x400: 256 colours, 0x40: 16). Pixels and palette
 *   are each preceded by 0x20 bytes (VIF DIRECT + GIFtag IMAGE) and stored
 *   in transfer order (rows, 1 / 2 / 4 bytes per pixel); palettes are
 *   32-bit RGBA with the GS alpha (0x80 = opaque) and the 256-colour ones
 *   in the GS "CSM1" order (entries 8-15 and 16-23 of each 32 swapped).
 * ⚠ +0x04 (0x21), +0x1c, +0x20 and +0x2c are not understood; a palette
 * start (CSA) other than 0 is not stored in the file (assumed 0). */
#ifndef DBZ_AMT_H
#define DBZ_AMT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DBZ_AMT_MAX_TEXTURES 4096
#define DBZ_AMT_MAX_SIDE 1024

enum { DBZ_PSMCT32 = 0x00, DBZ_PSMT8 = 0x13, DBZ_PSMT4 = 0x14 };

typedef struct DbzAmtTex {
    uint32_t psm;
    uint32_t w, h;        /* pixels stored */
    uint32_t tw, th;      /* log2 of the GS size (2^tw x 2^th) */
    uint32_t pix, pix_size, pal, pal_size; /* offsets of the data (after the 0x20-byte headers), bytes */
} DbzAmtTex;

/* 1 if data[0..size) starts with a valid #AMT (every texture checked);
 * *count = its textures (some may be empty slots). */
int dbz_amt_check(const uint8_t* data, size_t size, uint32_t* count);
/* Texture i: 1 if present and valid (t filled), 0 if an empty slot or bad. */
int dbz_amt_texture(const uint8_t* data, size_t size, uint32_t i, DbzAmtTex* t);
/* t->w x t->h pixels, RGBA; gs_alpha: 1 keeps the GS alpha (0x80 = opaque,
 * as texture pack names hash it), 0 gives the usual 0..255 (alpha x 2,
 * 0x80 and above -> 255, as exported PNGs). 1 if done. */
int dbz_amt_decode(const uint8_t* data, size_t size, const DbzAmtTex* t, uint8_t* rgba, int gs_alpha);
/* Name of the texture in texture packs (DEC-073 hash of the GS-decoded
 * picture) when the game shows it whole: only when the stored size is the
 * GS size (w = 2^tw, h = 2^th); 0 otherwise (the GS would also read
 * memory around the stored pixels: unknown here). */
uint64_t dbz_amt_pack_name(const uint8_t* data, size_t size, const DbzAmtTex* t);
/* Offsets of the #AMT archives inside a larger file (models, sets...):
 * every valid one at a 16-byte boundary, nested ones skipped. Returns the
 * number found (at most max written). */
uint32_t dbz_amt_find(const uint8_t* data, size_t size, uint32_t* offsets, uint32_t max);

#ifdef __cplusplus
}
#endif
#endif
