/* PNG images (ISO/IEC 15948), DEC-073: read the pictures of community
 * texture packs, write the game's textures when they are exported.
 *
 * Reading: bit depth 8 (and 1/2/4 for palette and grey), colour types grey,
 * RGB, palette (with tRNS), grey + alpha, RGBA; no interlacing (Adam7 is
 * refused). The result is always 8-bit RGBA. Bounded: at most 8192 x 8192,
 * every chunk length and CRC checked, a malformed file is refused.
 * Writing: 8-bit RGBA, zlib stream of stored (uncompressed) blocks: valid
 * PNG that any program reads, larger than a compressed one. */
#ifndef PS2_PNG_H
#define PS2_PNG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_PNG_MAX_DIM 8192u

/* 1 on success: *rgba (malloc'd, w * h * 4 bytes, free() it), *w, *h. */
int ps2_png_read(const uint8_t* data, size_t size, uint8_t** rgba, uint32_t* w, uint32_t* h);
/* PNG file in memory (malloc'd, free() it); NULL on failure. */
uint8_t* ps2_png_write(const uint8_t* rgba, uint32_t w, uint32_t h, size_t* size);

#ifdef __cplusplus
}
#endif
#endif
