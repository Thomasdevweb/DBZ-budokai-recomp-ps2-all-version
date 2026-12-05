// GS primitive vertex stage: positions arrive in GS pixels + 0.5 (exact
// from 12.4 fixed point, see ps2_gpu.cpp) and are mapped to the target image:
// pc.ndc = 2 * scale / image size. GS-resolution pass: 2 / 2048, a power of
// two, so the product is exact. Internal-resolution pass (DEC-064): scale N
// times the GS pixels. Colour, Z and texture coordinates are passed through
// for interpolation (linear in screen space: the GS divides S/Q, T/Q per pixel).
#version 450
#ifdef VULKAN
layout(push_constant) uniform PC { vec2 ndc; uvec2 scale; uvec2 src; uvec2 den; } pc; // same block as gs_draw.frag
#else
layout(std140, binding = 0) uniform PC { vec2 ndc; uvec2 scale; uvec2 src; uvec2 den; } pc;
#endif
layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec4 in_col;
layout(location = 2) in float in_z;
layout(location = 3) in uint in_pid;
layout(location = 4) in vec4 in_stqf; // S, T, Q and the fog coefficient F (DEC-098)
layout(location = 0) out vec4 v_col;
layout(location = 1) out float v_z;
layout(location = 2) flat out uint v_pid;
layout(location = 3) out vec3 v_stq;
layout(location = 4) out float v_f;
void main() {
    // A GS pixel x samples at x (its top-left corner): the image pixel i of
    // the N-times pass samples at i / N, so a vertex at GS x lands at x * N
    // + 0.5 image pixels. Scale 1: (in_pos - 0.5 + 0.5), exact, as before.
    // Native resolution: N = scale / den (not an integer).
    gl_Position = vec4((in_pos - 0.5 + 0.5 * vec2(pc.den) / vec2(pc.scale)) * pc.ndc - 1.0, 0.0, 1.0);
    v_col = in_col;
    v_z = in_z;
    v_pid = in_pid;
    v_stq = in_stqf.xyz;
    v_f = in_stqf.w;
}
