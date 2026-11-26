/* Vulkan renderer for GS primitives (phase 5, milestone 5.2), DEC-004 level A.
 *
 * GS local memory (Ps2Gs.vram) stays the only source of truth. At a flush,
 * the rectangle touched by the pending primitives is copied (in linear
 * order) from local memory into r32ui storage images, the primitives are
 * drawn by a fragment shader that applies the GS per-pixel rules with exact
 * integer arithmetic, and the rectangle is written back into local memory
 * with the GS pixel layout. Overlapping primitives must read-modify-write
 * in submission order: with VK_EXT_fragment_shader_interlock (ordered pixel
 * interlock) the device orders them and a flush is one draw; otherwise they
 * are separated by barriers (DEC-042).
 *
 * Supported: sprites and triangles (flat, Gouraud), XYOFFSET, scissor,
 * alpha test, destination alpha test, Z test (Z32/Z24), alpha blending,
 * PABE, FBA, COLCLAMP, FBMSK, PSMCT32/24 frame buffers, contexts 1 and 2.
 * Textures (milestone 5.3): every PSM, CLUT (CSM1), TEXA, TCC, TFX, the
 * four CLAMP modes, nearest and bilinear filtering, UV and STQ coordinates;
 * the shader reads a copy of the local memory pages the pending textures
 * can read, taken at the flush, and the CLUT each primitive saw (a CLUT
 * load flushes only if pending drawing may write its source, DEC-042).
 * Not yet: mipmap levels > 0 (level 0 used), points and lines (skipped),
 * fog, antialiasing and dithering (ignored); every case is counted.
 * Flush is synchronous (the CPU waits for the GPU): local memory is the
 * source of truth and receives the result before anything reads it. Not
 * waiting at the flushes internal to the renderer was measured on SLPS-25174
 * and saved nothing (ISSUE-068, DEC-039). Read-back buffers are host-cached. */
#ifndef PS2_VK_H
#define PS2_VK_H

#include "graphics/ps2_gs.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_VKU_TEXTURE = 0, /* TME = 1 with an undefined texture PSM or TW/TH > 10: primitive skipped */
    PS2_VKU_POINT,       /* point primitive skipped */
    PS2_VKU_LINE,        /* line primitive skipped */
    PS2_VKU_FOG,         /* FGE = 1: fog ignored */
    PS2_VKU_AA1,         /* antialiasing ignored */
    PS2_VKU_DITHER,      /* DTHE = 1: dithering ignored */
    PS2_VKU_FRAME,       /* frame PSM other than CT32/CT24, or FBW = 0: primitive skipped */
    PS2_VKU_ZBUF,        /* Z PSM other than Z32/Z24 with ZTE = 1: primitive skipped */
    PS2_VKU_MIPMAP,      /* MXL > 0 with a mipmap filter: level 0 used */
    PS2_VKU_COUNT
};

typedef struct Ps2VkOptions {
    int prefer_software; /* 1: choose a CPU implementation (lavapipe) for reproducible tests */
    int validation;      /* 1: enable VK_LAYER_KHRONOS_validation if installed */
    int no_interlock;    /* 1: separate overlapping primitives with barriers even if the
                          * device has the ordered pixel interlock (tests of both paths) */
} Ps2VkOptions;

typedef struct Ps2VkStats {
    uint64_t prims_drawn, groups, flushes, vulkan_errors, validation_messages;
    uint64_t unsupported[PS2_VKU_COUNT];
} Ps2VkStats;

typedef struct Ps2Vk Ps2Vk;

/* Returns NULL (and a message in err) if no suitable Vulkan device exists. */
Ps2Vk* ps2_vk_create(const Ps2VkOptions* opt, char* err, size_t err_size);
void ps2_vk_destroy(Ps2Vk* vk);
/* Installs the renderer as gs->prim / gs->flush (gs->user = vk). */
void ps2_vk_attach(Ps2Vk* vk, Ps2Gs* gs);
/* Draws all pending primitives and writes the result into local memory. */
void ps2_vk_flush(Ps2Vk* vk);
const char* ps2_vk_device_name(const Ps2Vk* vk);
/* 1: overlapping primitives are ordered by the ordered pixel interlock (one draw per flush) */
int ps2_vk_interlock(const Ps2Vk* vk);
Ps2VkStats ps2_vk_stats(const Ps2Vk* vk);

#ifdef __cplusplus
}
#endif
#endif
