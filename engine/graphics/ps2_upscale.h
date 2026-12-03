/* FR : Agrandissement automatique des textures du jeu (2x à 8x), styles « standard » et « art numérique » (DEC-096). */
/* Texture upscaling for the "HD textures" mode chosen in the launcher
 * (DEC-096). The game's textures in memory are never changed: a larger copy
 * is made on the host and the GPU renderer samples it instead (the same
 * path as community texture packs, DEC-073).
 *
 * Two styles, written here (no neural network, no third-party code):
 * - STANDARD: Lanczos-3 resampling (separable, alpha-premultiplied so the
 *   colour of transparent texels never bleeds in), each value kept between
 *   the lowest and highest of the 2 x 2 source texels around it (no halo
 *   around edges). Smooth result, suited to painted textures.
 * - DIGITAL ("art numérique"): the STANDARD result, then, where the 2 x 2
 *   source texels around a pixel hold two clearly different tones (a
 *   drawn edge), the pixel takes one of those two tones, with an
 *   anti-aliased transition about one output pixel wide that follows the
 *   smooth interpolated contour. Flat colours and crisp, non-staircase
 *   edges, suited to drawn art (faces, logos, text).
 *
 * Texels are 8-bit R, G, B, A (any alpha scale; the GS's 0x80 = opaque is
 * kept as it is). */
#ifndef PS2_UPSCALE_H
#define PS2_UPSCALE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PS2_UPSCALE_STANDARD = 0, PS2_UPSCALE_DIGITAL = 1 };
#define PS2_UPSCALE_MIN 2
#define PS2_UPSCALE_MAX 8
/* largest side of an upscaled texture: a larger factor is lowered for it */
#define PS2_UPSCALE_MAX_SIDE 2048u

/* Factor used for a w x h texture when n is asked: n, lowered so that both
 * sides stay <= PS2_UPSCALE_MAX_SIDE; 0 when below 2 (not upscaled). */
int ps2_upscale_factor(uint32_t w, uint32_t h, int n);

/* (w * n) x (h * n) texels, malloc'd (free() it); NULL if n is outside
 * 2..8, the size is 0 or too large, or memory runs out. */
uint8_t* ps2_upscale(const uint8_t* rgba, uint32_t w, uint32_t h, int n, int style);

/* "standard" / "digital" (as in PS2_RUNNER_TEXTURE_UPSCALE), -1 if neither */
int ps2_upscale_style(const char* name);

#ifdef __cplusplus
}
#endif
#endif
