/* GPU renderer for GS primitives (phase 5, milestone 5.2), DEC-004 level A.
 * One core (ps2_gpu.cpp) and one backend per graphics API (DEC-079):
 * Vulkan 1.3, OpenGL 4.3, Direct3D 11 (Windows); all run the same shader.
 *
 * GS local memory (Ps2Gs.vram) stays the only source of truth. At a flush,
 * the rectangle touched by the pending primitives is copied (in linear
 * order) from local memory into r32ui storage images, the primitives are
 * drawn by a fragment shader that applies the GS per-pixel rules with exact
 * integer arithmetic, and the rectangle is written back into local memory
 * with the GS pixel layout. Overlapping primitives must read-modify-write
 * in submission order: with the ordered pixel interlock
 * (VK_EXT_fragment_shader_interlock, GL_ARB_fragment_shader_interlock,
 * Direct3D rasterizer ordered views) the device orders them and a flush is one draw; otherwise they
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
#ifndef PS2_GPU_H
#define PS2_GPU_H

#include "graphics/ps2_gs.h"
#include "graphics/ps2_render.h"
#include "graphics/ps2_texpack.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum Ps2GpuApi {
    PS2_GPU_VULKAN = 0,
    PS2_GPU_OPENGL = 1,
    PS2_GPU_D3D11 = 2, /* Windows only */
    PS2_GPU_API_COUNT
} Ps2GpuApi;

/* "vulkan", "opengl", "direct3d11" */
const char* ps2_gpu_api_name(Ps2GpuApi api);
/* 1 if this build has the backend (Direct3D 11: Windows builds) */
int ps2_gpu_api_built(Ps2GpuApi api);

typedef struct Ps2GpuOptions {
    int prefer_software; /* 1: choose a CPU implementation (lavapipe, llvmpipe, WARP) for reproducible tests */
    int validation;      /* 1: API validation (VK_LAYER_KHRONOS_validation, GL debug output, D3D11 debug layer) if installed */
    int no_interlock;    /* 1: separate overlapping primitives with barriers even if the
                          * device has the ordered pixel interlock (tests of both paths) */
    Ps2GpuApi api;
    int hd_textures;     /* DEC-069: at internal scale 2..4, primitives reading a shown
                          * buffer as a texture read its larger image. 0 (players,
                          * DEC-084): textures always come from local memory, at the
                          * console's resolution; only the 3D is drawn finer */
    int no_software;     /* DEC-174: 1: fails when the API's device is a software one
                          * (lavapipe, llvmpipe, WARP): the caller tries another API first */
} Ps2GpuOptions;

typedef struct Ps2Gpu Ps2Gpu;

/* Returns NULL (and a message in err) if the API or a suitable device is absent. */
Ps2Gpu* ps2_gpu_create(const Ps2GpuOptions* opt, char* err, size_t err_size);
void ps2_gpu_destroy(Ps2Gpu* g);
/* Installs the renderer as gs->prim / gs->flush (gs->user = g). */
void ps2_gpu_attach(Ps2Gpu* g, Ps2Gs* gs);
/* Draws all pending primitives and writes the result into local memory. */
void ps2_gpu_flush(Ps2Gpu* g);
/* DEC-086: frame and Z buffers stay on the GPU between flushes; local
 * memory gets them back when the GS reads it (display, textures, transfers,
 * CLUT) and at ps2_gpu_flush. Local memory changed without the GS (tests
 * writing it directly): the GPU copies are dropped here, after a flush.
 * FR : à appeler si la mémoire locale est modifiée sans passer par le GS. */
void ps2_gpu_forget(Ps2Gpu* g);
const char* ps2_gpu_device_name(const Ps2Gpu* g);
/* DEC-122: kind of device (0 unknown, 1 software, 2 integrated, 3 discrete:
 * the values of PS2_GPU_KIND_*) and its own memory in MiB (0: unknown) */
int ps2_gpu_kind(const Ps2Gpu* g);
uint64_t ps2_gpu_vram_mib(const Ps2Gpu* g);
Ps2GpuApi ps2_gpu_api(const Ps2Gpu* g);
/* 1: overlapping primitives are ordered by the ordered pixel interlock (one draw per flush) */
int ps2_gpu_interlock(const Ps2Gpu* g);
/* DEC-126: 1 if, without the interlock, pending triangles are drawn by the
 * compute pass over 16 x 16 tiles (PS2_GPU_TILES=1, test) instead of layers */
int ps2_gpu_tiles(const Ps2Gpu* g);
/* DEC-146: 1 if opaque primitives tested GEQUAL on Z24 are drawn by the
 * device's depth test in one draw (native drawing; PS2_NATIVE_DRAW=0: off) */
int ps2_gpu_native_draw(const Ps2Gpu* g);
/* DEC-154: blended primitives of the larger image drawn by the device's blending */
int ps2_gpu_hd_blend(const Ps2Gpu* g);
/* DEC-155: 1 when the native pass of the larger image reads textures decoded
 * once into textures of the device (light shader; Vulkan, PS2_LIGHT=0: off) */
int ps2_gpu_light(const Ps2Gpu* g);
int ps2_gpu_hw(const Ps2Gpu* g); /* DEC-172: 1 when the device's own depth and blending may draw the larger images */
Ps2RenderStats ps2_gpu_stats(const Ps2Gpu* g);
/* Total ns spent running work on the device and waiting for it (DEC-115);
 * safe to read from any thread. FR : temps total d'attente du GPU (DEC-115). */
uint64_t ps2_gpu_submit_ns(const Ps2Gpu* g);

/* Internal resolution (DEC-064). scale 1: GS resolution only (default).
 * scale 2..4: the frame buffers the PCRTC shows, and their Z buffers, are
 * drawn a second time scale times larger in each direction (twice that
 * vertically for interlaced field buffers), and the picture is read from
 * them (Ps2Gs.picture): more detail, not an enlarged picture. Local memory
 * stays the reference and keeps the GS-resolution result; textures are
 * read from it (render-to-texture effects keep the GS resolution). May be
 * called from any thread: applied at the next flush or picture. Returns the
 * scale that will be used (lowered to what the device supports). */
int ps2_gpu_set_scale(Ps2Gpu* g, int scale);
/* Native resolution: each picture the PCRTC shows is drawn at out_w x
 * out_h, its size on the screen (scale out_w / picture width horizontally,
 * out_h / picture lines vertically, not whole numbers; at least the
 * console's resolution, lowered to what the device supports). 0 x 0, or
 * ps2_gpu_set_scale: back to the integer scales.
 * FR : résolution native : l'image est dessinée à sa taille à l'écran. */
void ps2_gpu_set_native(Ps2Gpu* g, uint32_t out_w, uint32_t out_h);
/* DEC-159: on (default where the backend allows it: Vulkan), a flush into
 * a shown buffer's larger image is not drawn at the console's resolution
 * as well; local memory gets it from the larger image when something reads
 * it (each GS pixel from the first larger pixel at its position). Off: local
 * memory holds the exact console-resolution result (PS2_GPU_LAZY_LO=0).
 * Returns the state in effect. */
int ps2_gpu_set_lazy_lo(Ps2Gpu* g, int on);
/* DEC-173: on (default): that is done in one pass; off: by copies, line by
 * line then column by column (the same pixels; PS2_GPU_PICK=0). */
void ps2_gpu_set_pick_pass(Ps2Gpu* g, int on);
/* DEC-160: on (default where the backend allows it: Vulkan), a GS local ->
 * local copy of 32-bit pixels is done on the GPU (and on the larger images
 * of a shown buffer), and a host -> local transfer over buffers kept on the
 * GPU reads none of them back when local memory is right for what it does
 * not write. Off: both through local memory (PS2_GPU_COPY=0). Returns the
 * state in effect. */
int ps2_gpu_set_gpu_copies(Ps2Gpu* g, int on);
/* DEC-160: on (default where the backend allows it: Vulkan), a texture that
 * reads pixels a buffer kept on the GPU drew gets them in the GPU copy of
 * local memory, put there on the GPU in the GS layout, without reading the
 * buffer back (PS2_GPU_VRAM=0: read back). Returns the state in effect. */
int ps2_gpu_set_gpu_vram(Ps2Gpu* g, int on);

/* DEC-151 / DEC-152: the shown picture kept on the GPU and presented by this
 * renderer (Vulkan, OpenGL, Direct3D 11). ps2_gpu_present_start(surface):
 * what ps2_gpu_present_kind() says. While it
 * is on, a picture captured through the GS (ps2_gs_display_field) is copied
 * into a GPU picture slot and its buffer holds only a record: the first 4
 * bytes PS2_GPU_SLOT_MAGIC (its 4th byte 0: never a CPU picture, whose bytes
 * 3 are 255), the next 4 the slot (native order). Such a buffer is shown
 * with ps2_gpu_present only. ps2_gpu_set_slots(0): never (diagnostics that
 * read the pixels). FR : l'image reste sur la carte et ce rendu l'affiche. */
#define PS2_GPU_SLOT_MAGIC 0x00445032u
typedef struct Ps2GpuPresent {
    int slot;               /* the picture slot shown, else -1 */
    const uint8_t* pixels;  /* else this CPU picture (RGBA bytes), pw x ph; NULL: black */
    uint32_t pw, ph;        /* the picture's size */
    uint32_t ow, oh;        /* the window's size in pixels */
    int dx, dy;             /* the picture's rectangle in the window */
    uint32_t dw, dh;
    uint32_t mw, mh;        /* SHARP: enlarged first to mw x mh (nearest), then linear; 0: one step */
    int linear;             /* one step: bilinear, else nearest */
    int vsync;              /* 0 off, 1 on, 2 adaptive */
    uint8_t* shot;          /* not NULL: ow x oh RGBA of what is presented (diagnostics) */
} Ps2GpuPresent;
/* what ps2_gpu_present_start takes: 0 none, 1 a VkSurfaceKHR made on
 * ps2_gpu_present_instance() (Vulkan), 2 the SDL_Window* made with
 * SDL_WINDOW_OPENGL (OpenGL), 3 the window's HWND (Direct3D 11, Windows) */
int ps2_gpu_present_kind(Ps2Gpu* g);
void* ps2_gpu_present_instance(Ps2Gpu* g);
int ps2_gpu_present_start(Ps2Gpu* g, uint64_t surface);
void ps2_gpu_present_stop(Ps2Gpu* g);
/* 1 presented, 0 nothing (window minimised, swapchain made again), -1 failure */
int ps2_gpu_present(Ps2Gpu* g, const Ps2GpuPresent* v);
int ps2_gpu_present_vsync(Ps2Gpu* g);
void ps2_gpu_set_slots(Ps2Gpu* g, int allowed);
/* the slot a captured buffer refers to, else -1 */
int ps2_gpu_slot_of(const uint8_t* rgba, uint32_t w, uint32_t h);
typedef struct Ps2GpuHdStats {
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
    uint64_t hd_only;          /* DEC-159: flushes drawn at the larger size only */
    uint64_t gpu_copies;       /* DEC-160: local copies made on the GPU */
    uint64_t hd_copies;        /* DEC-160: of which also into a larger image */
    uint64_t host_pages;       /* DEC-160: host transfers of whole pages kept from read backs */
    uint64_t gone_regained;    /* DEC-160: blocks taken back from local memory into a GPU buffer */
    uint64_t partial_blocks;   /* DEC-160: blocks written in part by the host over GPU-only contents */
    uint64_t vram_blocks;      /* DEC-160: blocks read as textures put into local memory on the GPU (no read back) */
    uint64_t lo_catch_ups;     /* DEC-159: console-resolution images reduced from a larger one (someone read them) */
    /* DEC-179: pages of larger images checked against local memory */
    uint64_t pages_compared;   /* written since the last check: compared word by word */
    uint64_t pages_unwritten;  /* not written since: no comparison */
    uint64_t pages_missed;     /* PS2_GPU_PAGE_CHECK=1: changed without a count (must stay 0) */
    uint64_t vram_uploads;     /* DEC-184: texture pages sent to the GPU */
    uint64_t vram_kept;        /* DEC-184: not sent again, unchanged since */
} Ps2GpuHdStats;
Ps2GpuHdStats ps2_gpu_hd_stats(const Ps2Gpu* g);

/* Texture packs (DEC-073). pack (NULL: none, kept by the caller until
 * ps2_gpu_destroy or the next call): a texture whose name the pack holds is
 * drawn from the replacement (sampled with its own size, bilinear when it
 * is larger than the original or the game filters). export_dir (NULL or
 * "": none): every texture used in 3 pictures or more is written once as
 * <export_dir>/<name>.png. Textures read from pages drawn by the renderer
 * (render targets) are neither named nor replaced. Also drawn at GS
 * resolution, so local memory holds the replaced picture. The CPU renderer
 * (ps2_gs_sw) keeps the originals. */
void ps2_gpu_set_texpack(Ps2Gpu* g, Ps2TexPack* pack, const char* export_dir);
typedef struct Ps2GpuPackStats {
    uint64_t lookups;         /* textures whose pages changed: name looked up again */
    uint64_t named;           /* of those, decoded and named (contents not seen before) */
    uint64_t loaded;          /* replacements loaded from the pack */
    uint64_t replaced_prims;  /* primitives drawn with a replacement */
    uint64_t exported;        /* textures written */
    uint64_t render_targets;  /* textured primitives reading drawn pages (not named) */
    uint64_t upscale_asked;   /* DEC-096: textures sent to the upscaling worker */
    uint64_t upscaled;        /* of those, upscaled and in use */
    uint64_t upscale_dropped; /* upscaled while the replacements were full (asked again later) */
    uint64_t compactions;     /* replacements not drawn for 2 s dropped to make room */
    uint64_t compacted_out;   /* replacements dropped that way */
    /* ISSUE-120: the pack's texture cache */
    uint64_t preloaded;       /* PNG files decoded in the background from the start */
    uint64_t on_demand;       /* decoded because the game drew them before the preload did */
    uint64_t not_ready;       /* look-ups that found the replacement not decoded yet (original drawn) */
    uint64_t cache_evicted;   /* decoded textures dropped to stay within the memory budget */
    uint64_t cache_bytes;     /* decoded bytes held */
    uint64_t preload_left;    /* entries the preload has not reached */
    int preload_full;         /* preload stopped at the memory budget */
    /* DEC-133: new replacements loaded per picture */
    uint64_t rep_pic_max_bytes; /* most bytes of new replacements loaded in one picture */
    uint64_t rep_deferred;      /* replacements ready but left for a later picture (limit reached) */
    uint64_t moved_hits;        /* DEC-133: names found by their page words at another TBP0 (page-aligned textures) */
    /* DEC-133 */
    uint64_t zone_hits;         /* names found by the texel values their zone reads (pages changed around it) */
    uint64_t streamed_skips;    /* namings left out: a slot changing every picture, never in the pack */
    /* DEC-180: at most 128 MiB of textures waiting for the upscaling (and the one that passes it) */
    uint64_t upscale_waits;     /* pictures x textures that found it full (asked again later) */
    uint64_t upscale_max_bytes; /* most held at once */
    /* DEC-132 */
    uint64_t usage_listed;      /* names of the usage list read (in the pack), decoded first */
    uint64_t extra_started;     /* extra decoding threads started while the game waited */
    uint64_t extra_decoded;     /* textures they decoded */
    uint64_t demand_peak;       /* DEC-133: most asked and not ready at once (queued + decoding; extras start above the workers) */
} Ps2GpuPackStats;
Ps2GpuPackStats ps2_gpu_pack_stats(const Ps2Gpu* g);
/* ISSUE-120: the pack's PNG files are never decoded while drawing. Worker
 * threads (below the game's priority) decode the whole pack into memory
 * from ps2_gpu_set_texpack on, up to a budget; a texture drawn before it is
 * ready is drawn from the original meanwhile (it is decoded first in line).
 * When the budget is full, the decoded textures drawn least recently make
 * room. budget: bytes (0: a quarter of the RAM), workers (0: from the
 * number of host threads); applies to the next ps2_gpu_set_texpack. */
void ps2_gpu_set_texpack_cache(Ps2Gpu* g, size_t budget, int workers);
/* DEC-135: ceilings from the hardware scanner (ps2_hwconfig.h): ram_bytes
 * for the texture cache when ps2_gpu_set_texpack_cache gave no budget (the
 * cache then takes the smaller of this and its own choice), vram_bytes for
 * the GPU buffer of the replacements (also at most 256 MiB and the
 * device's largest storage buffer). 0: no ceiling. Call before
 * ps2_gpu_set_texpack / ps2_gpu_set_upscale (the buffer is not shrunk).
 * FR : plafonds RAM / memoire GPU des textures HD (ps2_hwconfig.h). */
void ps2_gpu_set_texture_budgets(Ps2Gpu* g, size_t ram_bytes, size_t vram_bytes);
/* DEC-135: what the renderer knows of the device, for the hardware scan
 * (Vulkan; zeros elsewhere). FR : informations du GPU pour l'analyse. */
typedef struct Ps2GpuInfo {
    uint32_t vendor_id, device_id; /* PCI ids (0: unknown) */
    char driver[64];               /* driver name ("" if unknown) */
    uint64_t vram_avail_mib;       /* free device-local memory for this process now */
    int has_budget;                /* 1: vram_avail_mib from VK_EXT_memory_budget */
} Ps2GpuInfo;
void ps2_gpu_info(const Ps2Gpu* g, Ps2GpuInfo* out);
/* DEC-132: usage list of the pack's textures (a file per game in the
 * player's data dir; NULL or "": none). At the next ps2_gpu_set_texpack,
 * the textures it names (drawn in earlier sessions, in that order) are
 * decoded first, and the memory budget, unless set, is sized from them
 * (room for the list and half more, 1 GiB to a quarter of the RAM). A
 * missing, oversized or malformed file is ignored. */
void ps2_gpu_set_texpack_usage(Ps2Gpu* g, const char* path);
/* The list written (in one step): the one read, then the textures first
 * drawn since, in that order. 1 if written, 0 if nothing new, no list or
 * failure. Any thread; not during ps2_gpu_set_texpack. */
int ps2_gpu_texpack_usage_save(Ps2Gpu* g);
/* DEC-133 (development): one line per texture named by hashing (picture,
 * TEX0 fields, zone, CLUT loads, names, whether the pack has it) written to
 * path (NULL: off); at most 2 million lines. 1 if the file is open. */
int ps2_gpu_set_naming_log(Ps2Gpu* g, const char* path);
/* DEC-133: bytes of new replacements loaded in one picture (0: the default,
 * 32 MiB); the first one of a picture always loads, the others beyond it
 * are drawn from the original and loaded in the next pictures. */
void ps2_gpu_set_texpack_limit(Ps2Gpu* g, size_t bytes_per_picture);
/* Blocks until the preload (within the budget) and every texture asked
 * for are decoded: tests, and runs that must not depend on timing. */
void ps2_gpu_texpack_wait(Ps2Gpu* g);

/* HD textures (DEC-096, the launcher's option): factor 2..8 (0: off), style
 * PS2_UPSCALE_STANDARD / _DIGITAL (graphics/ps2_upscale.h). A texture used in
 * 3 pictures or more (the export rule of DEC-073: films are left alone) is
 * upscaled on a worker thread from what the game put in local memory, then
 * drawn from that copy like a pack's replacement (the original until it is
 * ready; a pack's replacement wins). Larger sides are capped at 2048, all
 * replacements share 256 MiB: when full, those not drawn in the last 2 s are
 * dropped (made again if drawn again); render targets are never upscaled.
 * Copies are kept for the session only (made again at the next start). */
void ps2_gpu_set_upscale(Ps2Gpu* g, int factor, int style);

#ifdef __cplusplus
}
#endif
#endif
