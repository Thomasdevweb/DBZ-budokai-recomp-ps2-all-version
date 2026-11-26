/* CPU renderer of GS primitives (DEC-056): no graphics API, plain C.
 *
 * Each primitive is rasterised as soon as the GS completes it, straight into
 * GS local memory, with the same rules as the Vulkan renderer's shader
 * (engine/graphics/shaders/gs_draw.frag): samples at integer window
 * coordinates, top-left fill rule with exact integer edge functions on 12.4
 * coordinates, then the GS per-pixel pipeline with exact integer arithmetic
 * (texture sampling and function, alpha test, destination alpha test, Z test,
 * blending, colour clamp, FBA, frame mask). Same cases supported and counted
 * as the Vulkan renderer (ps2_render.h). Colour, Z and texture coordinates
 * are interpolated in double precision (the GPU uses float): results can
 * differ from Vulkan by one step on some pixels of Gouraud or textured
 * triangles, and on large interpolated Z values (to confirm against the GS).
 *
 * Primitives are drawn in submission order on the calling thread, so there
 * is nothing pending: flush does nothing and textures read local memory as
 * it is when the primitive is drawn. Works on every platform (fallback when
 * no Vulkan device exists, reference for the tests). */
#ifndef PS2_GS_SW_H
#define PS2_GS_SW_H

#include "graphics/ps2_gs.h"
#include "graphics/ps2_render.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2Sw Ps2Sw;

Ps2Sw* ps2_sw_create(void); /* NULL only when out of memory */
void ps2_sw_destroy(Ps2Sw* sw);
/* Installs the renderer as gs->prim / gs->flush / gs->writes (gs->user = sw). */
void ps2_sw_attach(Ps2Sw* sw, Ps2Gs* gs);
/* Nothing is pending (primitives are drawn at once): kept for symmetry. */
void ps2_sw_flush(Ps2Sw* sw);
Ps2RenderStats ps2_sw_stats(const Ps2Sw* sw);

#ifdef __cplusplus
}
#endif
#endif
