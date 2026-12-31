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

/* The model programs done natively (DEC-153, DEC-182): one drawing, with or
 * without lights and fog. Known by their code (size and FNV-1a 64), not
 * their address: the Japanese, European and US versions hold the same bytes
 * at different places (DEC-181). list_pc / strip_pc: where the next batch
 * (MSCNT) starts after a triangle list / a strip. */
typedef struct Dbz3dProgram {
    const char* what;
    uint32_t size;
    uint64_t fnv;
    uint16_t list_pc, strip_pc;
    uint8_t lit; /* 1: normals and lights, colour limited by quadword 54; 0: a colour per vertex */
    uint8_t fog; /* 1: fog from the depth (quadword 52: most, least, factor, end) */
} Dbz3dProgram;
enum { DBZ3D_PROGRAMS = 3, DBZ3D_LIT = 0, DBZ3D_LIT_FOG = 1, DBZ3D_COLOUR_FOG = 2 };
extern const Dbz3dProgram dbz_draw3d_programs[DBZ3D_PROGRAMS];
/* index of the program with this code, -1: none of them */
int dbz_draw3d_find(const uint8_t* code, uint32_t size);

/* The whole program natively for one batch (DEC-153): vertices, guard-band
 * rejection and cutting, and the GIF packets the program would send, given
 * to emit in its order (the cut fans first, the batch packet last, written
 * in out: at least 1 + 3 * DBZ3D_BATCH_MAX + 4 quadwords). pc: the run's
 * start (0x40 MSCAL 8, the program's list_pc / strip_pc MSCNT); vf: the VU1 registers after the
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
int dbz_draw3d_run(const Dbz3dProgram* prog, uint8_t* vu_mem, uint32_t top, uint32_t pc, const uint32_t vf[32][4], Dbz3dRunState* st, Dbz3dEmit emit,
                   void* user, uint8_t* out, size_t out_qw);

/* Diagnostics (PS2_NATIVE_VU=check): the packets of a run of the program
 * and of dbz_draw3d_run on the same input, compared value by value. */
void dbz_draw3d_compare(int program, const uint8_t* prog, size_t prog_qw, const uint8_t* native, size_t native_qw);
void dbz_draw3d_compare_report(void);

/* Diagnostics (PS2_DRAW3D_CHECK=1): after each run of the microprogram,
 * the native result is compared with the GIF packet it wrote. */
void dbz_draw3d_check(const uint8_t* vu_mem, uint32_t top, uint32_t pc);

#ifdef __cplusplus
}
#endif
#endif
