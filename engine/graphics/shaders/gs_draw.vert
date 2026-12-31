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
#ifdef PS2_SPEC // DEC-171: what the pixels need of the primitive's record (gs_draw.frag, same locations)
layout(std430, set = 0, binding = 2) readonly buffer Prims { uint w[]; }; // 31 words each: struct Prim
layout(location = 5) flat out uvec4 f_a;
layout(location = 6) flat out uvec4 f_b;
layout(location = 7) flat out uvec4 f_c;
layout(location = 8) flat out ivec4 f_x;
layout(location = 9) flat out ivec4 f_y;
#endif
void main() {
    // A GS pixel x samples at x (its top-left corner): the image pixel i of
    // the N-times pass samples at i / N, so a vertex at GS x lands at x * N
    // + 0.5 image pixels. Scale 1: (in_pos - 0.5 + 0.5), exact, as before.
    // Native resolution: N = scale / den (not an integer).
    gl_Position = vec4((in_pos - 0.5 + 0.5 * vec2(pc.den) / vec2(pc.scale)) * pc.ndc - 1.0, 0.0, 1.0);
#ifdef PS2_NATIVE
    // DEC-146: 24-bit GS Z in the hardware depth buffer, as Z / 2^24 (exact
    // in float for whole values); OpenGL's clip range is -1..1
#ifdef PS2_HW // DEC-172: the Z of the record where it does not change over the primitive
    float d = ((w[in_pid * 31u] & 2u) != 0u ? clamp(in_z, 0.0, 16777215.0) : float(w[in_pid * 31u + 2u] & 0xffffffu)) / 16777216.0;
#else
    float d = clamp(in_z, 0.0, 16777215.0) / 16777216.0;
#endif
#ifdef VULKAN
    gl_Position.z = d;
#else
    gl_Position.z = 2.0 * d - 1.0;
#endif
#endif
    v_col = in_col;
    v_z = in_z;
    v_pid = in_pid;
    v_stq = in_stqf.xyz;
    v_f = in_stqf.w;
#ifdef PS2_SPEC
    uint b = in_pid * 31u;
    f_a = uvec4(w[b + 1u], w[b + 2u], w[b + 6u] | (w[b + 4u] >> 4 & 255u) << 8 | (w[b + 9u] >> 26 & 15u) << 16 | (w[b + 10u] & 15u) << 20, w[b + 3u]);
    f_b = uvec4(w[b + 7u], w[b + 8u], w[b + 12u], w[b + 13u]);
    f_c = uvec4(w[b + 29u], (w[b + 24u] >> 31) != 0u ? w[b + 9u] : w[b + 30u], w[b + 11u], w[b + 24u]);
    f_x = ivec4(w[b + 15u], w[b + 16u], w[b + 17u], w[b + 18u]);
    f_y = ivec4(w[b + 19u], w[b + 20u], w[b + 21u], w[b + 22u]);
#endif
}
