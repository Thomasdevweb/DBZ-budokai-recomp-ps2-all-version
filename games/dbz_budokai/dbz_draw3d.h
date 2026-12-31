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

/* DEC-181: 1 when this VU1 program is the model program done natively here,
 * from its code (size and FNV-1a 64), not its address: the Japanese,
 * European and US versions hold the same 4808 bytes at different places */
int dbz_draw3d_is_program(const uint8_t* code, uint32_t size);

/* The whole program natively for one batch (DEC-153): vertices, guard-band
 * rejection and cutting, and the GIF packets the program would send, given
 * to emit in its order (the cut fans first, the batch packet last, written
 * in out: at least 1 + 3 * DBZ3D_BATCH_MAX + 4 quadwords). pc: the run's
 * start (0x40 MSCAL 8, 0x298 / 0x510 MSCNT); vf: the VU1 registers after the
 * program's setup (vf1..16: screen, normal, light and guard-band matrices).
 * Returns 0, having changed nothing, for anything it does not reproduce
 * (other start, empty or too long batch, other GIF tags): the program then
 * runs. On success the data memory stores of the program are done, and st
 * holds what the next MSCNT starts from. */
enum { DBZ3D_BATCH_MAX = 0x150 };
typedef struct Dbz3dRunState {
    uint32_t tpc;  /* address after the run (MSCNT continues there) */
    uint16_t vi13; /* triangle list: vertices left before the next triangle test */
} Dbz3dRunState;
typedef void (*Dbz3dEmit)(void* user, const uint8_t* qw, size_t n);
int dbz_draw3d_run(uint8_t* vu_mem, uint32_t top, uint32_t pc, const uint32_t vf[32][4], Dbz3dRunState* st, Dbz3dEmit emit,
                   void* user, uint8_t* out, size_t out_qw);

/* Diagnostics (PS2_NATIVE_VU=check): the packets of a run of the program
 * and of dbz_draw3d_run on the same input, compared value by value. */
void dbz_draw3d_compare(const uint8_t* prog, size_t prog_qw, const uint8_t* native, size_t native_qw);
void dbz_draw3d_compare_report(void);

/* Diagnostics (PS2_DRAW3D_CHECK=1): after each run of the microprogram,
 * the native result is compared with the GIF packet it wrote. */
void dbz_draw3d_check(const uint8_t* vu_mem, uint32_t top, uint32_t pc);

#ifdef __cplusplus
}
#endif
#endif
