// DEC-146: GS Z (24 bits, r32ui image) <-> device depth (Z / 2^24, exact in
// float for whole values). TO_DEPTH: the depth buffer takes the Z image's
// values (before native drawing). Otherwise: the Z image takes the depth
// buffer's (after), keeping bits 24..31 of each word (PSMZ24 leaves them).
#version 450
#ifdef VULKAN
#define BIND(n) set = 0, binding = n
#else
#define BIND(n) binding = n
#endif
// binding 1: Direct3D wants no unordered access view in slot 0 next to a
// depth output (the depth texture takes binding 0)
layout(BIND(1), r32ui) uniform coherent uimage2D zb;
#ifdef TO_DEPTH
void main() {
    uint z = imageLoad(zb, ivec2(gl_FragCoord.xy)).r & 0xffffffu;
    gl_FragDepth = float(z) / 16777216.0;
}
#else
layout(BIND(0)) uniform sampler2D depth;
void main() {
    ivec2 xy = ivec2(gl_FragCoord.xy);
    uint z = uint(clamp(texelFetch(depth, xy, 0).r * 16777216.0, 0.0, 16777215.0));
    uint old = imageLoad(zb, xy).r;
    imageStore(zb, xy, uvec4((old & 0xff000000u) | z));
}
#endif
