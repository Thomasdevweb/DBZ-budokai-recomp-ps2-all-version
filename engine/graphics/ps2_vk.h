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
#include "graphics/ps2_render.h"
#include "graphics/ps2_texpack.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2VkOptions {
    int prefer_software; /* 1: choose a CPU implementation (lavapipe) for reproducible tests */
    int validation;      /* 1: enable VK_LAYER_KHRONOS_validation if installed */
    int no_interlock;    /* 1: separate overlapping primitives with barriers even if the
                          * device has the ordered pixel interlock (tests of both paths) */
} Ps2VkOptions;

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
Ps2RenderStats ps2_vk_stats(const Ps2Vk* vk);

/* Internal resolution (DEC-064). scale 1: GS resolution only (default).
 * scale 2..4: the frame buffers the PCRTC shows, and their Z buffers, are
 * drawn a second time scale times larger in each direction (twice that
 * vertically for interlaced field buffers), and the picture is read from
 * them (Ps2Gs.picture): more detail, not an enlarged picture. Local memory
 * stays the reference and keeps the GS-resolution result; textures are
 * read from it (render-to-texture effects keep the GS resolution). May be
 * called from any thread: applied at the next flush or picture. Returns the
 * scale that will be used (lowered to what the device supports). */
int ps2_vk_set_scale(Ps2Vk* vk, int scale);
typedef struct Ps2VkHdStats {
    int scale;                 /* scale in use */
    uint32_t targets;          /* larger images held */
    uint64_t hd_flushes;       /* flushes drawn twice */
    uint64_t hd_skipped;       /* flushes on a larger image drawn at GS resolution only (area outside it) */
    uint64_t pages_refreshed;  /* 8 KiB pages enlarged again from local memory */
    uint64_t pictures;         /* pictures read from a larger image */
    /* what stays at GS resolution (DEC-069 measures) */
    uint64_t lo_flushes;       /* flushes into a frame buffer that is not shown (render to texture) */
    uint64_t lo_prims;         /* their primitives */
    uint64_t hd_tex_shown;     /* flushes drawn twice whose textures read a shown buffer's pages */
    uint64_t pages_at_picture; /* of pages_refreshed: enlarged when the picture was read */
    uint64_t hd_tex_flushes;   /* flushes whose larger pass read a shown buffer's larger image as texture (DEC-069) */
} Ps2VkHdStats;
Ps2VkHdStats ps2_vk_hd_stats(const Ps2Vk* vk);

/* Texture packs (DEC-073). pack (NULL: none, kept by the caller until
 * ps2_vk_destroy or the next call): a texture whose name the pack holds is
 * drawn from the replacement (sampled with its own size, bilinear when it
 * is larger than the original or the game filters). export_dir (NULL or
 * "": none): every texture used in 3 pictures or more is written once as
 * <export_dir>/<name>.png. Textures read from pages drawn by the renderer
 * (render targets) are neither named nor replaced. Also drawn at GS
 * resolution, so local memory holds the replaced picture. The CPU renderer
 * (ps2_gs_sw) keeps the originals. */
void ps2_vk_set_texpack(Ps2Vk* vk, Ps2TexPack* pack, const char* export_dir);
typedef struct Ps2VkPackStats {
    uint64_t lookups;         /* textures whose pages changed: name looked up again */
    uint64_t named;           /* of those, decoded and named (contents not seen before) */
    uint64_t loaded;          /* replacements loaded from the pack */
    uint64_t replaced_prims;  /* primitives drawn with a replacement */
    uint64_t exported;        /* textures written */
    uint64_t render_targets;  /* textured primitives reading drawn pages (not named) */
} Ps2VkPackStats;
Ps2VkPackStats ps2_vk_pack_stats(const Ps2Vk* vk);

#ifdef __cplusplus
}
#endif
#endif
