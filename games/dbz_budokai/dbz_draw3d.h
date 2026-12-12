/* FR : Dessin natif des modèles 3D de DBZ Budokai (DEC-145) : calcul des sommets du programme de dessin 0x2c8050. */
/* The game's lit, textured model program (VU1 microprogram vu1_002c8064,
 * uploaded by the DMA call to 0x2c8050), computed natively from its inputs:
 * the object constants and one batch of the mesh. Specification and
 * measurements: docs/technical/NATIVE_DRAW_3D.md. */
#ifndef DBZ_DRAW3D_H
#define DBZ_DRAW3D_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One vertex as the GS receives it: perspective texture coordinates (S, T,
 * Q = 1 / w), colour, screen position (12.4 fixed point) and depth. */
typedef struct Dbz3dVertex {
    float s, t, q;
    uint8_t r, g, b, a;
    int32_t x, y, z;
    float w; /* before the division: <= 0 behind the eye (the GPU clips it) */
} Dbz3dVertex;

/* Object constants, in the VU1 data memory layout the game fills
 * (quadwords: 0..3 object -> world, 4..7 light directions, 16..19 light
 * colours and ambient, 44..47 object -> screen, 66 colour limit, 73
 * material colour). */
typedef struct Dbz3dObject {
    float screen[4][4];  /* columns: object -> screen (before / w) */
    float normal[4][4];  /* columns: normal -> one dot product per light (w: 1) */
    float light[4][4];   /* columns: colour of lights 0..2 (w 0) and ambient (w 1) */
    float material[4];
    float limit[4];
} Dbz3dObject;

enum { DBZ3D_LIST = 0, DBZ3D_STRIP = 1 };

/* The object constants from VU1 data memory (16-byte quadwords, 1024). */
void dbz_draw3d_object(const uint8_t* vu_mem, Dbz3dObject* o);
/* The batch at quadword `top`: topology (DBZ3D_*) and vertex count;
 * returns the count (0: not a batch of this program), at most `max`
 * vertices written. */
int dbz_draw3d_batch(const uint8_t* vu_mem, uint32_t top, const Dbz3dObject* o, Dbz3dVertex* out, int max, int* topology);

/* Diagnostics (PS2_DRAW3D_CHECK=1): after each run of the microprogram,
 * the native result is compared with the GIF packet it wrote. */
void dbz_draw3d_check(const uint8_t* vu_mem, uint32_t top, uint32_t pc);

#ifdef __cplusplus
}
#endif
#endif
