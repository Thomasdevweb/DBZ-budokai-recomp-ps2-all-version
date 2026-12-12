/* FR : Formats de texture GameCube (GX) : tailles et décodage en RGBA (I4, I8, IA4, IA8, RGB565, RGB5A3, RGBA8, C4, C8, C14X2, CMPR). */
/* GameCube texture formats (GX), decoded to 8-bit RGBA.
 *
 * Pixels are stored in tiles ("blocks"), tiles in rows, each tile's
 * pixels in rows; 16-bit values are big-endian. Tile sizes: I4 / C4 /
 * CMPR 8x8, I8 / IA4 / C8 8x4, IA8 / RGB565 / RGB5A3 / RGBA8 / C14X2 4x4.
 * A texture whose size is not a multiple of the tile is stored padded to
 * whole tiles. RGBA8 tiles hold 32 bytes of A,R pairs then 32 bytes of
 * G,B pairs. CMPR tiles are 2x2 sub-blocks of 4x4 (S3TC/DXT1-like, colours
 * RGB565 big-endian, 2-bit indices, most significant first); the in-between
 * colours use the 5/8 - 3/8 weights described for the console's hardware
 * (⚠ public documentation, not measured on a console) and 1/2 - 1/2 with
 * a transparent black fourth colour when colour 0 <= colour 1.
 * Palettes (TLUT): 16-bit entries, IA8 / RGB565 / RGB5A3. */
#ifndef GC_GX_H
#define GC_GX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GC_TEX_MAX_SIDE 1024u

enum {
    GC_TF_I4 = 0, GC_TF_I8 = 1, GC_TF_IA4 = 2, GC_TF_IA8 = 3, GC_TF_RGB565 = 4, GC_TF_RGB5A3 = 5, GC_TF_RGBA8 = 6,
    GC_TF_C4 = 8, GC_TF_C8 = 9, GC_TF_C14X2 = 10, GC_TF_CMPR = 14
};
enum { GC_TL_IA8 = 0, GC_TL_RGB565 = 1, GC_TL_RGB5A3 = 2 };

/* Name of a format ("C8", "CMPR"...); "?" if unknown. */
const char* gc_tex_format_name(uint32_t fmt);
const char* gc_tlut_format_name(uint32_t fmt);
/* 1 if a known texture format. */
int gc_tex_format_valid(uint32_t fmt);
/* 1 for C4, C8, C14X2 (they need a palette). */
int gc_tex_is_indexed(uint32_t fmt);
/* Palette entries a format can index (16, 256, 16384); 0 if not indexed. */
uint32_t gc_tex_palette_entries(uint32_t fmt);
/* Bytes of one level of w x h pixels (padded to whole tiles); 0 if the
 * format is unknown or a side is 0 or above GC_TEX_MAX_SIDE. */
uint32_t gc_tex_size(uint32_t fmt, uint32_t w, uint32_t h);

/* Decodes w x h pixels of src (at least gc_tex_size bytes) to rgba
 * (w * h * 4 bytes). Indexed formats need tlut (16-bit entries of
 * tlut_fmt, tlut_entries of them); an index beyond the palette gives
 * transparent black. Returns 1 if done, 0 on bad arguments. */
int gc_tex_decode(const uint8_t* src, size_t src_size, uint32_t fmt, uint32_t w, uint32_t h, const uint8_t* tlut,
                  uint32_t tlut_entries, uint32_t tlut_fmt, uint8_t* rgba);

#ifdef __cplusplus
}
#endif
#endif
