/* What every renderer of GS primitives shares (DEC-056): the counters of
 * cases it does not draw, and its statistics. A renderer installs itself as
 * the Ps2Gs hooks (prim / flush / writes) and writes its result into GS
 * local memory, which stays the only source of truth; the renderers
 * available are the GPU one (ps2_gpu.h: Vulkan, OpenGL, Direct3D 11) and the CPU one (ps2_gs_sw.h).
 * They follow the same GS rules and are checked by the same tests
 * (tests/gs/test_vk.c, built once per renderer). */
#ifndef PS2_RENDER_H
#define PS2_RENDER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_RU_TEXTURE = 0, /* TME = 1 with an undefined texture PSM or TW/TH > 10: primitive skipped */
    PS2_RU_POINT,       /* point primitive skipped */
    PS2_RU_LINE,        /* line primitive skipped (no longer counted: drawn since DEC-089) */
    PS2_RU_FOG,         /* FGE = 1: fog ignored (no longer counted: drawn since DEC-098) */
    PS2_RU_AA1,         /* antialiasing ignored */
    PS2_RU_DITHER,      /* DTHE = 1: dithering ignored */
    PS2_RU_FRAME,       /* frame PSM other than CT32/CT24, or FBW = 0: primitive skipped */
    PS2_RU_ZBUF,        /* Z PSM other than Z32/Z24 with ZTE = 1: primitive skipped */
    PS2_RU_MIPMAP,      /* MXL > 0 with a mipmap filter: level 0 used */
    PS2_RU_COUNT
};

/* DEC-172: a draw of the larger image: by the device alone (its depth test and
 * blending), or why not: a state it does not have, a texture read from a
 * larger image, replaced by a pack, not decoded, a program still compiling */
enum { PS2_DD_DEVICE, PS2_DD_STATE, PS2_DD_LARGER_TEXTURE, PS2_DD_PACK_TEXTURE, PS2_DD_TEXTURE, PS2_DD_PROGRAM, PS2_DD_APART, PS2_DD_COUNT }; /* APART: drawn between the others, which the device draws */
typedef struct Ps2RenderStats {
    uint64_t prims_drawn;  /* primitives that could cover at least one pixel (a line counts as its two triangles) */
    uint64_t lines;        /* line primitives drawn as two triangles (DEC-089) */
    uint64_t groups;       /* Vulkan: draw calls; CPU: 0 */
    uint64_t flushes;      /* Vulkan: submissions; CPU: 0 (drawn at once) */
    uint64_t resolves;     /* DEC-124: buffers read back from the GPU into local memory (each waits for the GPU) */
    uint64_t readback_kib; /* DEC-124: their size */
    uint64_t peeks;        /* DEC-166: small rectangles read by the game straight from the GPU */
    uint64_t direct_pictures; /* DEC-125: shown pictures read straight from the GPU (local memory not used) */
    uint64_t native_prims; /* DEC-146: primitives drawn by the native pass (device depth test, one draw) */
    uint64_t native_draws; /* DEC-146: its draws */
    uint64_t hw_why[8];    /* DEC-172: primitives by what the device's own depth and blending can do with them (ps2_gpu.cpp HW_*) */
    uint64_t dd_flushes[8], dd_prims[8]; /* DEC-172: draws of the larger image, their primitives, by PS2_DD_* */
    uint64_t hd_blend_prims; /* DEC-154: primitives of the larger image drawn by the device's blending */
    uint64_t hd_blend_draws; /* DEC-154: its renderings */
    uint64_t light_prims;   /* DEC-155: primitives of the larger image read from a decoded texture */
    uint64_t light_decodes; /* DEC-155: textures decoded (first use or local memory changed) */
    uint64_t api_errors;   /* graphics API calls that failed */
    uint64_t validation_messages; /* Vulkan validation layer messages */
    uint64_t unsupported[PS2_RU_COUNT];
} Ps2RenderStats;

#ifdef __cplusplus
}
#endif
#endif
