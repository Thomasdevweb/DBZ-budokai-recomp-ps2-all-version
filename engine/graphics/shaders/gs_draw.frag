// GS per-pixel pipeline (GS User's Manual, drawing environment), applied
// with exact integer arithmetic on the frame and Z buffers held as r32ui
// storage images (linear x, y of the target buffer). Order:
//   scissor -> texture sampling and function (TFX) ->
//   alpha test -> destination alpha test -> Z test ->
//   alpha blending -> colour clamp -> FBA -> frame mask -> writes.
// The read-modify-write below is ordered in primitive order: either the
// renderer separates overlapping primitives with barriers (fragments of one
// draw never overlap), or, built with PS2_INTERLOCK, it runs inside an
// ordered pixel interlock (VK_EXT_fragment_shader_interlock, DEC-042).
// Points to confirm are marked "to confirm" (docs/technical/GS_PHASE5.md).
// Internal resolution (DEC-064): the same rules drawn into an image pc.scale
// times larger than the GS buffer; scissor and sprite texture mapping are
// taken at the position of the fragment in GS pixels. pc.scale = (1, 1) is
// the exact GS-resolution pass.
// DEC-126: compiled a second time as a compute shader (-S comp -DGS_TILE,
// Vulkan only): one invocation per GS pixel of a 16 x 16 tile walks the
// triangles of its tile in order and runs the same draw() below, so each
// pixel sees the primitives in order without interlock nor barriers.
#version 450
#ifdef PS2_DTEX // DEC-155: decoded textures, one per primitive (Vulkan, descriptor indexing)
#extension GL_EXT_nonuniform_qualifier : require
#endif
#ifdef PS2_INTERLOCK
#extension GL_ARB_fragment_shader_interlock : require
layout(pixel_interlock_ordered) in;
#endif

// Vulkan (glslang -V defines VULKAN): push constants and set 0. OpenGL 4.3
// (DEC-079, compiled at run time): a uniform block at binding 0, same layout.
// Keep the block identical in both stages (one OpenGL program).
#ifdef VULKAN
#define BIND(n) set = 0, binding = n
layout(push_constant) uniform PC { vec2 ndc; uvec2 scale; uvec2 src; uvec2 den; } pc; // src: DEC-069; den: native resolution (scale / den)
#else
#define BIND(n) binding = n
layout(std140, binding = 0) uniform PC { vec2 ndc; uvec2 scale; uvec2 src; uvec2 den; } pc;
#endif
#if defined(PS2_ONEPASS)
// DEC-170: the frame and Z words are attachments of the pass, read back where
// they are being drawn (a tile GPU: its own memory, no trip to RAM). The
// renderer puts a barrier between primitives that overlap, within the pass.
layout(input_attachment_index = 0, BIND(0)) uniform usubpassInput fb_in;
layout(location = 0) out uint o_fb;
#ifndef PS2_NOZ // PS2_NOZ: no primitive of the pass has a Z buffer
layout(input_attachment_index = 1, BIND(1)) uniform usubpassInput zb_in;
layout(location = 1) out uint o_zb;
#endif
#elif !defined(PS2_NATIVE) // DEC-146: the native pass writes the frame as a colour attachment (Direct3D: slot 0 is its render target)
layout(BIND(0), r32ui) uniform coherent uimage2D fb;
layout(BIND(1), r32ui) uniform coherent uimage2D zb;
#endif

// Decoded per-primitive state (packed by ps2_gpu.cpp; keep in sync).
struct Prim {
    uint flags;  // F_* below
    uint rgba;   // flat colour (R 0..7 ... A 24..31)
    uint z;      // flat Z
    uint fbmsk;  // FRAME.FBMSK (1 = bit not written)
    uint test;   // TEST register, low 32 bits
    uint alpha;  // ALPHA register, low 32 bits (A B C D selectors)
    uint fix;    // ALPHA.FIX
    uint sx;     // SCAX0 | SCAX1 << 16
    uint sy;     // SCAY0 | SCAY1 << 16
    // texture (milestone 5.3), decoded by ps2_gpu.cpp
    uint t0;     // TBP0 0..13 | TBW 14..19 | PSM 20..25 | TW 26..29
    uint t1;     // TH 0..3 | TCC 4 | TFX 5..6 | CPSM 7..10 | CSA 11..15 | MMAG 16 | MMIN 17..19 | LCM 20 | L 21..22
    int k;       // TEX1.K, signed 7.4
    uint c0;     // WMS 0..1 | WMT 2..3 | MINU 4..13 | MAXU 14..23
    uint c1;     // MINV 0..9 | MAXV 10..19
    uint texa;   // TA0 0..7 | AEM 15 | TA1 16..23
    int spx0, spx1, spu0, spu1; // sprite with UV: X (12.4, offset removed) and U (10.4) of both vertices
    int spy0, spy1, spv0, spv1;
    uint clut;   // CLUT version (index of a 512-halfword table in the Clut buffer)
    uint hd;     // DEC-069: texture read from hdtex at GS pixel (bits 0-11, 12-23) when bit 31 is set (larger pass only)
    uint rep_off; // DEC-073: texture pack replacement at word (rep_off & 0x7ffffff) of Rep,
                  // ISSUE-120: followed by (rep_off >> 27) smaller levels (mipmaps)
    uint rep_wh;  // rep_wh = width | height << 16 (0: none)
    uint rep_zo;  // DEC-078: texel area of the original it covers: u0 | v0 << 16,
    uint rep_zs;  // width | height << 16
    uint fog;     // DEC-098: FOGCOL 0..23 | F of the last vertex 24..31
    uint ltex;    // DEC-155: decoded texture of the primitive (PS2_DTEX), 0xffffffff: none
};
layout(std430, BIND(2)) readonly buffer Prims { Prim prims[]; };
layout(std430, BIND(3)) readonly buffer Vram { uint vram[]; }; // copy of GS local memory at the flush
layout(std430, BIND(4)) readonly buffer Clut { uint clut[]; }; // CLUT buffer versions, 512 halfwords each
// DEC-069: copy of the larger image of a shown frame buffer, read as a
// texture by the larger pass (same scale as this pass)
layout(BIND(5), r32ui) uniform readonly uimage2D hdtex;
// DEC-073: texels of the texture pack replacements, RGBA8 (A on the GS scale)
layout(std430, BIND(6)) readonly buffer Rep { uint rep[]; };

#ifdef PS2_SPEC
// DEC-171: one program per kind of primitive. What the primitives of a draw
// have in common is known when the program is compiled (the choices below
// disappear from it); the rest comes with the vertices (gs_draw.vert), not
// from the Prims buffer: 31 words read again for each pixel cost a phone GPU
// more than the pixel itself. The code is the same as for any primitive.
// FR : un programme par sorte de dessin, au lieu d'un seul qui sait tout faire.
layout(constant_id = 0) const uint SC_FLAGS = 0u;     // F_*
layout(constant_id = 1) const uint SC_TEST = 0u;      // TEST without AREF
layout(constant_id = 2) const uint SC_ALPHA = 0u;     // A B C D
layout(constant_id = 3) const uint SC_T1 = 0u;        // t1 without TH
layout(constant_id = 4) const uint SC_WRAP = 0u;      // WMS | WMT << 2
layout(constant_id = 5) const uint SC_FILTER = 2u;    // 0 nearest, 1 bilinear, 2 by the level of detail
layout(constant_id = 6) const uint SC_SCISSOR = 1u;   // 0: the primitive lies inside its scissor
layout(constant_id = 7) const uint SC_ONE = 0u;       // 1: GS resolution
layout(constant_id = 8) const uint SC_MASK = 1u;      // 0: FBMSK is 0
layout(constant_id = 9) const uint SC_HD = 0u;        // 1: texture read from a larger image (32 bits)
layout(location = 5) flat in uvec4 f_a; // rgba, z, FIX | AREF << 8 | TW << 16 | TH << 20, FBMSK
layout(location = 6) flat in uvec4 f_b; // sx, sy, c0, c1
layout(location = 7) flat in uvec4 f_c; // fog, ltex (SC_HD: t0), k, hd
layout(location = 8) flat in ivec4 f_x; // spx0, spx1, spu0, spu1
layout(location = 9) flat in ivec4 f_y; // spy0, spy1, spv0, spv1
#define P_TW(p) ((f_a.z >> 16) & 15u)
#define P_TH(p) ((f_a.z >> 20) & 15u)
#define P_WMS(p) (SC_WRAP & 3u)
#define P_WMT(p) (SC_WRAP >> 2)
#define P_AREF(p) ((f_a.z >> 8) & 255u)
#define P_LTEX(p) (SC_HD == 0u)
#define P_HD(p) (SC_HD != 0u)
#else
#define P_TW(p) (((p).t0 >> 26) & 15u)
#define P_TH(p) ((p).t1 & 15u)
#define P_WMS(p) ((p).c0 & 3u)
#define P_WMT(p) (((p).c0 >> 2) & 3u)
#define P_AREF(p) (((p).test >> 4) & 255u)
#define P_LTEX(p) ((p).ltex != 0xffffffffu)
#define P_HD(p) (((p).hd & 0x80000000u) != 0u)
#endif

const uint F_GOURAUD = 1u, F_ZINTERP = 2u, F_ABE = 4u, F_PABE = 8u, F_FBA = 16u, F_COLCLAMP = 32u,
           F_FB24 = 64u, F_Z24 = 128u, F_ZMSK = 256u, F_TEX = 512u, F_FST = 1024u, F_SPRITE_UV = 2048u,
           F_FOG = 4096u, F_FOG_INTERP = 8192u;

#ifdef GS_TILE
// DEC-126: set by the tile loop for each covered pixel (same meaning as the varyings)
vec4 v_col;
float v_z;
uint v_pid;
vec3 v_stq;
float v_f;
#else
layout(location = 0) in vec4 v_col;
layout(location = 1) in float v_z;
layout(location = 2) flat in uint v_pid;
layout(location = 3) in vec3 v_stq; // UV mode: texels (U/16, V/16, 1); STQ mode: S, T, Q
layout(location = 4) in float v_f;  // DEC-098: fog coefficient F
#endif
ivec2 g_xy; // image pixel drawn (gl_FragCoord, or the tile's pixel)

// ---- local memory layouts: same tables as ps2_gs.c (generated from it) ----
const uint block32[32] = uint[](
    0u, 1u, 4u, 5u, 16u, 17u, 20u, 21u, 2u, 3u, 6u, 7u, 18u, 19u, 22u, 23u,
    8u, 9u, 12u, 13u, 24u, 25u, 28u, 29u, 10u, 11u, 14u, 15u, 26u, 27u, 30u, 31u);
const uint blockz32[32] = uint[](
    24u, 25u, 28u, 29u, 8u, 9u, 12u, 13u, 26u, 27u, 30u, 31u, 10u, 11u, 14u, 15u,
    16u, 17u, 20u, 21u, 0u, 1u, 4u, 5u, 18u, 19u, 22u, 23u, 2u, 3u, 6u, 7u);
const uint block16[32] = uint[](
    0u, 2u, 8u, 10u, 1u, 3u, 9u, 11u, 4u, 6u, 12u, 14u, 5u, 7u, 13u, 15u,
    16u, 18u, 24u, 26u, 17u, 19u, 25u, 27u, 20u, 22u, 28u, 30u, 21u, 23u, 29u, 31u);
const uint block16s[32] = uint[](
    0u, 2u, 16u, 18u, 1u, 3u, 17u, 19u, 8u, 10u, 24u, 26u, 9u, 11u, 25u, 27u,
    4u, 6u, 20u, 22u, 5u, 7u, 21u, 23u, 12u, 14u, 28u, 30u, 13u, 15u, 29u, 31u);
const uint blockz16[32] = uint[](
    24u, 26u, 16u, 18u, 25u, 27u, 17u, 19u, 28u, 30u, 20u, 22u, 29u, 31u, 21u, 23u,
    8u, 10u, 0u, 2u, 9u, 11u, 1u, 3u, 12u, 14u, 4u, 6u, 13u, 15u, 5u, 7u);
const uint blockz16s[32] = uint[](
    24u, 26u, 8u, 10u, 25u, 27u, 9u, 11u, 16u, 18u, 0u, 2u, 17u, 19u, 1u, 3u,
    28u, 30u, 12u, 14u, 29u, 31u, 13u, 15u, 20u, 22u, 4u, 6u, 21u, 23u, 5u, 7u);
const uint column32[16] = uint[](
    0u, 1u, 4u, 5u, 8u, 9u, 12u, 13u, 2u, 3u, 6u, 7u, 10u, 11u, 14u, 15u);
const uint column16[32] = uint[](
    0u, 2u, 8u, 10u, 16u, 18u, 24u, 26u, 1u, 3u, 9u, 11u, 17u, 19u, 25u, 27u,
    4u, 6u, 12u, 14u, 20u, 22u, 28u, 30u, 5u, 7u, 13u, 15u, 21u, 23u, 29u, 31u);
const uint column8[128] = uint[](
    0u, 4u, 16u, 20u, 32u, 36u, 48u, 52u, 2u, 6u, 18u, 22u, 34u, 38u, 50u, 54u,
    8u, 12u, 24u, 28u, 40u, 44u, 56u, 60u, 10u, 14u, 26u, 30u, 42u, 46u, 58u, 62u,
    33u, 37u, 49u, 53u, 1u, 5u, 17u, 21u, 35u, 39u, 51u, 55u, 3u, 7u, 19u, 23u,
    41u, 45u, 57u, 61u, 9u, 13u, 25u, 29u, 43u, 47u, 59u, 63u, 11u, 15u, 27u, 31u,
    32u, 36u, 48u, 52u, 0u, 4u, 16u, 20u, 34u, 38u, 50u, 54u, 2u, 6u, 18u, 22u,
    40u, 44u, 56u, 60u, 8u, 12u, 24u, 28u, 42u, 46u, 58u, 62u, 10u, 14u, 26u, 30u,
    1u, 5u, 17u, 21u, 33u, 37u, 49u, 53u, 3u, 7u, 19u, 23u, 35u, 39u, 51u, 55u,
    9u, 13u, 25u, 29u, 41u, 45u, 57u, 61u, 11u, 15u, 27u, 31u, 43u, 47u, 59u, 63u);
const uint column4[256] = uint[](
    0u, 8u, 32u, 40u, 64u, 72u, 96u, 104u, 2u, 10u, 34u, 42u, 66u, 74u, 98u, 106u,
    4u, 12u, 36u, 44u, 68u, 76u, 100u, 108u, 6u, 14u, 38u, 46u, 70u, 78u, 102u, 110u,
    16u, 24u, 48u, 56u, 80u, 88u, 112u, 120u, 18u, 26u, 50u, 58u, 82u, 90u, 114u, 122u,
    20u, 28u, 52u, 60u, 84u, 92u, 116u, 124u, 22u, 30u, 54u, 62u, 86u, 94u, 118u, 126u,
    65u, 73u, 97u, 105u, 1u, 9u, 33u, 41u, 67u, 75u, 99u, 107u, 3u, 11u, 35u, 43u,
    69u, 77u, 101u, 109u, 5u, 13u, 37u, 45u, 71u, 79u, 103u, 111u, 7u, 15u, 39u, 47u,
    81u, 89u, 113u, 121u, 17u, 25u, 49u, 57u, 83u, 91u, 115u, 123u, 19u, 27u, 51u, 59u,
    85u, 93u, 117u, 125u, 21u, 29u, 53u, 61u, 87u, 95u, 119u, 127u, 23u, 31u, 55u, 63u,
    64u, 72u, 96u, 104u, 0u, 8u, 32u, 40u, 66u, 74u, 98u, 106u, 2u, 10u, 34u, 42u,
    68u, 76u, 100u, 108u, 4u, 12u, 36u, 44u, 70u, 78u, 102u, 110u, 6u, 14u, 38u, 46u,
    80u, 88u, 112u, 120u, 16u, 24u, 48u, 56u, 82u, 90u, 114u, 122u, 18u, 26u, 50u, 58u,
    84u, 92u, 116u, 124u, 20u, 28u, 52u, 60u, 86u, 94u, 118u, 126u, 22u, 30u, 54u, 62u,
    1u, 9u, 33u, 41u, 65u, 73u, 97u, 105u, 3u, 11u, 35u, 43u, 67u, 75u, 99u, 107u,
    5u, 13u, 37u, 45u, 69u, 77u, 101u, 109u, 7u, 15u, 39u, 47u, 71u, 79u, 103u, 111u,
    17u, 25u, 49u, 57u, 81u, 89u, 113u, 121u, 19u, 27u, 51u, 59u, 83u, 91u, 115u, 123u,
    21u, 29u, 53u, 61u, 85u, 93u, 117u, 125u, 23u, 31u, 55u, 63u, 87u, 95u, 119u, 127u);

uint block_at(uint bp, uint page, uint b) { return (bp + page * 32u + b) & 0x3fffu; }

// Stored field of pixel (x, y) of a buffer in format psm (see ps2_gs.c, locate()).
uint read_pixel(uint psm, uint bp, uint bw, uint x, uint y) {
    x &= 2047u;
    y &= 2047u;
    uint word, shift = 0u, mask = 0xffffffffu;
    if (psm == 0x02u || psm == 0x0au || psm == 0x32u || psm == 0x3au) {
        uint bi = ((y >> 3) & 7u) * 4u + ((x >> 4) & 3u);
        uint b = psm == 0x02u ? block16[bi] : psm == 0x0au ? block16s[bi] : psm == 0x32u ? blockz16[bi] : blockz16s[bi];
        uint h = block_at(bp, (y >> 6) * bw + (x >> 6), b) * 128u + ((y >> 1) & 3u) * 32u + column16[(y & 1u) * 16u + (x & 15u)];
        word = h >> 1; shift = (h & 1u) * 16u; mask = 0xffffu;
    } else if (psm == 0x13u) {
        uint byt = block_at(bp, (y >> 6) * (bw >> 1) + (x >> 7), block32[((y >> 4) & 3u) * 8u + ((x >> 4) & 7u)]) * 256u +
                   ((y >> 2) & 3u) * 64u + column8[(y & 7u) * 16u + (x & 15u)];
        word = byt >> 2; shift = (byt & 3u) * 8u; mask = 0xffu;
    } else if (psm == 0x14u) {
        uint nib = block_at(bp, (y >> 7) * (bw >> 1) + (x >> 7), block16[((y >> 4) & 7u) * 4u + ((x >> 5) & 3u)]) * 512u +
                   ((y >> 2) & 3u) * 128u + column4[(y & 7u) * 32u + (x & 31u)];
        word = nib >> 3; shift = (nib & 7u) * 4u; mask = 0xfu;
    } else { // 32-bit word formats: CT32/24, T8H, T4HL, T4HH, Z32/24
        uint bi = ((y >> 3) & 3u) * 8u + ((x >> 3) & 7u);
        word = block_at(bp, (y >> 5) * bw + (x >> 6), psm >= 0x30u ? blockz32[bi] : block32[bi]) * 64u +
               ((y >> 1) & 3u) * 16u + column32[(y & 1u) * 8u + (x & 7u)];
        if (psm == 0x1bu) { shift = 24u; mask = 0xffu; }
        else if (psm == 0x24u) { shift = 24u; mask = 0xfu; }
        else if (psm == 0x2cu) { shift = 28u; mask = 0xfu; }
        else if (psm == 0x01u || psm == 0x31u) mask = 0xffffffu;
    }
    return (vram[word] >> shift) & mask;
}

uint clut_half(uint ver, uint i) { uint j = ver * 512u + i; return (clut[j >> 1] >> ((j & 1u) * 16u)) & 0xffffu; }

// 16-bit colour to RGBA with TEXA (GS User's Manual, TEXA): alpha TA1 if
// bit 15 is set, else TA0, or 0 when AEM = 1 and R = G = B = 0.
uvec4 expand16(uint v, uint texa) {
    uint a = (v & 0x8000u) != 0u ? (texa >> 16) & 255u : (((texa >> 15) & 1u) != 0u && (v & 0x7fffu) == 0u ? 0u : texa & 255u);
    return uvec4((v & 31u) << 3, ((v >> 5) & 31u) << 3, ((v >> 10) & 31u) << 3, a); // low bits zero (to confirm)
}

uvec4 texel(Prim p, int u, int v) {
    uint psm = (p.t0 >> 20) & 63u;
    uint raw = read_pixel(psm, p.t0 & 0x3fffu, (p.t0 >> 14) & 63u, uint(u), uint(v));
    if (psm == 0x13u || psm == 0x14u || psm == 0x1bu || psm == 0x24u || psm == 0x2cu) {
        uint cpsm = (p.t1 >> 7) & 15u, csa = (p.t1 >> 11) & 31u;
        if (cpsm == 0u) {
            uint e = (csa * 16u + raw) & 255u;
            raw = clut_half(p.clut, e) | clut_half(p.clut, 256u + e) << 16;
            psm = 0u;
        } else {
            raw = clut_half(p.clut, (csa * 16u + raw) & 511u);
            psm = 2u;
        }
    }
    if (psm == 0x00u || psm == 0x30u) return uvec4(raw & 255u, (raw >> 8) & 255u, (raw >> 16) & 255u, raw >> 24);
    if (psm == 0x01u || psm == 0x31u) { // 24-bit: alpha TA0, or 0 when AEM = 1 and RGB = 0
        uint a = (((p.texa >> 15) & 1u) != 0u && raw == 0u) ? 0u : p.texa & 255u;
        return uvec4(raw & 255u, (raw >> 8) & 255u, (raw >> 16) & 255u, a);
    }
    return expand16(raw, p.texa);
}

// DEC-155: a texel of the primitive's texture: from its decoded copy (a
// texture of the device, filled once by texel() in a compute shader and kept
// while local memory keeps its contents), else decoded from local memory.
// The same value either way.
#ifdef PS2_DTEX
// texels packed as texel() gives them (R | G << 8 | B << 16 | A << 24)
layout(set = 1, binding = 0) uniform utexture2D dtexs[1024];
layout(set = 1, binding = 1) uniform sampler dsmp_rep; // REPEAT (gathers; texelFetch ignores it)
layout(set = 1, binding = 2) uniform sampler dsmp_clamp; // CLAMP_TO_EDGE
uvec4 unpack_texel(uint c) { return uvec4(c & 255u, (c >> 8) & 255u, (c >> 16) & 255u, c >> 24); }
#endif
uvec4 tex_read(Prim p, int u, int v) {
#ifdef PS2_DTEX
    if (P_LTEX(p)) return unpack_texel(texelFetch(usampler2D(dtexs[nonuniformEXT(p.ltex)], dsmp_rep), ivec2(u, v), 0).r);
#endif
    return texel(p, u, v);
}

// CLAMP register wrap modes on an integer texel coordinate.
int wrap(int c, uint mode, uint size_log2, uint mn, uint mx) {
    int size = 1 << size_log2;
    if (mode == 0u) return c & (size - 1);                // REPEAT
    if (mode == 1u) return clamp(c, 0, size - 1);         // CLAMP
    if (mode == 2u) return clamp(c, int(mn), int(mx));    // REGION_CLAMP
    return int((uint(c) & mn) | mx);                      // REGION_REPEAT
}

// floor(a / b), exact for quotients below 2^21: the float quotient is at most
// one off, put right with the remainder (DEC-171: an integer division costs
// phone GPUs several times that, and % is undefined for negative operands)
int floordiv(int a, int b) {
    int q = int(floor(float(a) / float(b)));
    int r = a - q * b;
    if (b < 0) { r = -r; b = -b; }
    return r < 0 ? q - 1 : r >= b ? q + 1 : q;
}

// Larger texture (DEC-069): texel (u, v) of the larger image, in its pixels
// counted from the texture's origin; 32 / 24-bit as texel() does. Outside
// the source buffer (pc.src, GS pixels), the GS texel under it is read from
// local memory.
// image pixel where GS pixel x starts on one axis: ceil(x * scale / den)
int hd_up(int x, uint n, uint d) { return (x * int(n) + int(d) - 1) / int(d); }
uvec4 hd_texel(Prim p, int u, int v) {
    ivec2 o = ivec2(hd_up(int(p.hd & 0xfffu), pc.scale.x, pc.den.x) + u, hd_up(int((p.hd >> 12) & 0xfffu), pc.scale.y, pc.den.y) + v);
    if (o.x >= hd_up(int(pc.src.x), pc.scale.x, pc.den.x) || o.y >= hd_up(int(pc.src.y), pc.scale.y, pc.den.y))
        return texel(p, u * int(pc.den.x) / int(pc.scale.x), v * int(pc.den.y) / int(pc.scale.y));
    uint raw = imageLoad(hdtex, o).r;
    if (((p.t0 >> 20) & 63u) == 0x00u) return uvec4(raw & 255u, (raw >> 8) & 255u, (raw >> 16) & 255u, raw >> 24);
    raw &= 0xffffffu;
    uint a = (((p.texa >> 15) & 1u) != 0u && raw == 0u) ? 0u : p.texa & 255u;
    return uvec4(raw & 255u, (raw >> 8) & 255u, (raw >> 16) & 255u, a);
}

// wrap of a larger texel coordinate: the GS rule with n / d larger texels per texel
int hd_wrap(int c, uint mode, uint size_log2, uint mn, uint mx, uint n, uint d) {
    int size = hd_up(1 << size_log2, n, d);
    if (mode == 0u) return ((c % size) + size) % size;                         // REPEAT
    if (mode == 1u) return clamp(c, 0, size - 1);                              // CLAMP
    return clamp(c, hd_up(int(mn), n, d), hd_up(int(mx) + 1, n, d) - 1);      // REGION_CLAMP (REGION_REPEAT not sent here)
}

// ---- texture pack replacement (DEC-073) ----
// derivatives of v_stq.xy / v_stq.z per image pixel, taken at the start of
// main (uniform control flow): level of detail of the replacements
vec2 g_tdx, g_tdy;
uvec4 rep_texel(uint off, int w, int x, int y) {
    uint c = rep[off + uint(y) * uint(w) + uint(x)];
    return uvec4(c & 255u, (c >> 8) & 255u, (c >> 16) & 255u, c >> 24);
}
// CLAMP modes on a replacement texel index: REPEAT over the whole picture,
// CLAMP to it, REGION_CLAMP to the region scaled (REGION_REPEAT is not sent)
int rep_wrap(int c, uint mode, int size, float s, uint mn, uint mx) {
    if (mode == 0u) return ((c % size) + size) % size;
    if (mode == 1u) return clamp(c, 0, size - 1);
    return clamp(c, int(floor(float(mn) * s)), min(int(ceil(float(mx + 1u) * s)) - 1, size - 1));
}
// bilinear sample of a level (rw x rh texels at off, s texels per original texel)
vec4 rep_bilinear(uint off, int rw, int rh, vec2 s, vec2 r, uvec2 wm, uvec4 reg) {
    r -= 0.5;
    ivec2 i = ivec2(floor(r));
    vec2 f = r - vec2(i);
    int x0 = rep_wrap(i.x, wm.x, rw, s.x, reg.x, reg.y), x1 = rep_wrap(i.x + 1, wm.x, rw, s.x, reg.x, reg.y);
    int y0 = rep_wrap(i.y, wm.y, rh, s.y, reg.z, reg.w), y1 = rep_wrap(i.y + 1, wm.y, rh, s.y, reg.z, reg.w);
    return mix(mix(vec4(rep_texel(off, rw, x0, y0)), vec4(rep_texel(off, rw, x1, y0)), f.x),
               mix(vec4(rep_texel(off, rw, x0, y1)), vec4(rep_texel(off, rw, x1, y1)), f.x), f.y);
}
// t: position in original texels (fractional), dx / dy its change per image
// pixel. The replacement covers the area rep_zo / rep_zs of the original
// (the whole 2^TW x 2^TH texture, or the part a sprite reads: DEC-078) with
// its own number of texels. ISSUE-120: when it is shown smaller than its
// size (more than one of its texels per pixel), its nearest smaller level is
// read: reading a 2048 x 2048 picture texel by texel for a small
// character took 9 times the GPU time of the original textures.
uvec4 rep_sample(Prim p, vec2 t, vec2 dx, vec2 dy, bool linear) {
    uint tw = (p.t0 >> 26) & 15u, th = p.t1 & 15u;
    int rw = int(p.rep_wh & 0xffffu), rh = int(p.rep_wh >> 16);
    uint zw = p.rep_zs & 0xffffu, zh = p.rep_zs >> 16;
    vec2 s = vec2(float(rw) / float(zw), float(rh) / float(zh));
    uint wms = p.c0 & 3u, wmt = (p.c0 >> 2) & 3u;
    uint minu = (p.c0 >> 4) & 1023u, maxu = (p.c0 >> 14) & 1023u, minv = p.c1 & 1023u, maxv = (p.c1 >> 10) & 1023u;
    if (zw != (1u << tw) || zh != (1u << th)) {
        // a part: clamped to it (the host only names parts read inside it)
        wms = 1u;
        wmt = 1u;
    }
    uint off = p.rep_off & 0x7ffffffu;
    int levels = int(p.rep_off >> 27);
    vec2 t0 = t - vec2(float(p.rep_zo & 0xffffu), float(p.rep_zo >> 16));
    vec2 r = t0 * s;
    float lod = 0.0;
    if (levels > 0) {
        float rho = max(length(dx * s), length(dy * s)); // texels of the replacement per pixel
        if (rho > 1.0 && rho < 65536.0) lod = min(log2(rho), float(levels));
    }
    if (lod <= 0.0) {
        if (!linear && s.x <= 1.0 && s.y <= 1.0) {
            ivec2 i = ivec2(floor(r));
            return rep_texel(off, rw, rep_wrap(i.x, wms, rw, s.x, minu, maxu), rep_wrap(i.y, wmt, rh, s.y, minv, maxv));
        }
        vec4 c = rep_bilinear(off, rw, rh, s, r, uvec2(wms, wmt), uvec4(minu, maxu, minv, maxv));
        return uvec4(clamp(floor(c + 0.5), 0.0, 255.0));
    }
    // nearest level, read bilinear (as GL_LINEAR_MIPMAP_NEAREST): blending
    // two levels cost 50 % more GPU time in fights for little difference
    int l0 = int(floor(lod + 0.5));
    int lw = rw, lh = rh;
    for (int l = 0; l < l0; ++l) { // level l0: after the larger ones
        off += uint(lw) * uint(lh);
        lw = max(lw >> 1, 1);
        lh = max(lh >> 1, 1);
    }
    vec2 ls = vec2(float(lw) / float(zw), float(lh) / float(zh));
    vec4 c = rep_bilinear(off, lw, lh, ls, t0 * ls, uvec2(wms, wmt), uvec4(minu, maxu, minv, maxv));
    return uvec4(clamp(floor(c + 0.5), 0.0, 255.0));
}

// Texture colour at this fragment (image pixel xy), in 1/16 texel coordinates.
uvec4 sample_texture(Prim p, ivec2 xy) {
    uint tw = P_TW(p), th = P_TH(p);
    int u16, v16;
    if ((p.flags & F_SPRITE_UV) != 0u) {
        // sprite in UV mode: exact linear mapping from the sample position, in
        // 1/16 GS pixel: image pixel / scale (the vertex stage's rule), i.e.
        // x * 16 at scale 1; native resolution: image pixel * den / scale
#ifdef PS2_SPEC
        int x16 = SC_ONE != 0u ? xy.x * 16 : floordiv(xy.x * 16 * int(pc.den.x), int(pc.scale.x));
        int y16 = SC_ONE != 0u ? xy.y * 16 : floordiv(xy.y * 16 * int(pc.den.y), int(pc.scale.y));
#else
        int x16 = floordiv(xy.x * 16 * int(pc.den.x), int(pc.scale.x)), y16 = floordiv(xy.y * 16 * int(pc.den.y), int(pc.scale.y));
#endif
        u16 = p.spx1 == p.spx0 ? p.spu0 : p.spu0 + floordiv((x16 - p.spx0) * (p.spu1 - p.spu0), p.spx1 - p.spx0);
        v16 = p.spy1 == p.spy0 ? p.spv0 : p.spv0 + floordiv((y16 - p.spy0) * (p.spv1 - p.spv0), p.spy1 - p.spy0);
    } else if ((p.flags & F_FST) != 0u) {
        u16 = int(floor(v_stq.x * 16.0));
        v16 = int(floor(v_stq.y * 16.0));
    } else {
        u16 = int(floor(v_stq.x / v_stq.z * float(1 << tw) * 16.0));
        v16 = int(floor(v_stq.y / v_stq.z * float(1 << th) * 16.0));
    }
    // level of detail: magnification filter if LOD <= 0 (mipmap levels not
    // modelled, level 0 used). UV mode: Q taken as 1 (to confirm).
    float lod = float(p.k) / 16.0;
    if (((p.t1 >> 20) & 1u) == 0u && (p.flags & F_FST) == 0u)
        lod += log2(1.0 / abs(v_stq.z)) * float(1u << ((p.t1 >> 21) & 3u));
    uint mmin = (p.t1 >> 17) & 7u;
    bool linear = lod <= 0.0 ? ((p.t1 >> 16) & 1u) != 0u : (mmin == 1u || mmin == 4u || mmin == 5u);
#ifdef PS2_SPEC
    if (SC_FILTER != 2u) linear = SC_FILTER == 1u;
#endif
    uint wms = P_WMS(p), wmt = P_WMT(p);
    uint minu = (p.c0 >> 4) & 1023u, maxu = (p.c0 >> 14) & 1023u, minv = p.c1 & 1023u, maxv = (p.c1 >> 10) & 1023u;
#ifndef PS2_SPEC // (not replaced)
    if (p.rep_wh != 0u) {
        // position in texels at the precision of this pass (DEC-073)
        vec2 t, dx, dy; // and its change per image pixel (ISSUE-120)
        if ((p.flags & F_SPRITE_UV) != 0u) {
            vec2 x16 = vec2(xy) * 16.0 * vec2(pc.den) / vec2(pc.scale);
            t.x = p.spx1 == p.spx0 ? float(p.spu0) : float(p.spu0) + (x16.x - float(p.spx0)) * float(p.spu1 - p.spu0) / float(p.spx1 - p.spx0);
            t.y = p.spy1 == p.spy0 ? float(p.spv0) : float(p.spv0) + (x16.y - float(p.spy0)) * float(p.spv1 - p.spv0) / float(p.spy1 - p.spy0);
            t /= 16.0;
            dx = vec2(p.spx1 == p.spx0 ? 0.0 : float(p.spu1 - p.spu0) * float(pc.den.x) / (float(p.spx1 - p.spx0) * float(pc.scale.x)), 0.0);
            dy = vec2(0.0, p.spy1 == p.spy0 ? 0.0 : float(p.spv1 - p.spv0) * float(pc.den.y) / (float(p.spy1 - p.spy0) * float(pc.scale.y)));
        } else if ((p.flags & F_FST) != 0u) {
            t = v_stq.xy;
            dx = g_tdx;
            dy = g_tdy;
        } else {
            vec2 size = vec2(float(1 << tw), float(1 << th));
            t = v_stq.xy / v_stq.z * size;
            dx = g_tdx * size;
            dy = g_tdy * size;
        }
        return rep_sample(p, t, dx, dy, linear);
    }
#endif
    if (P_HD(p) && (pc.scale.x != pc.den.x || pc.scale.y != pc.den.y)) {
        // the same position in 1/16 larger texels: more precise than u16 * s
        uint nx = pc.scale.x, ny = pc.scale.y, dxn = pc.den.x, dyn = pc.den.y;
        int hu, hv;
        if (dxn == 1u && dyn == 1u) { // integer scale: exact
            int sx = int(nx), sy = int(ny);
            if ((p.flags & F_SPRITE_UV) != 0u) {
                hu = p.spx1 == p.spx0 ? p.spu0 * sx : p.spu0 * sx + floordiv((xy.x * 16 - p.spx0 * sx) * (p.spu1 - p.spu0), p.spx1 - p.spx0);
                hv = p.spy1 == p.spy0 ? p.spv0 * sy : p.spv0 * sy + floordiv((xy.y * 16 - p.spy0 * sy) * (p.spv1 - p.spv0), p.spy1 - p.spy0);
            } else if ((p.flags & F_FST) != 0u) {
                hu = int(floor(v_stq.x * 16.0 * float(sx)));
                hv = int(floor(v_stq.y * 16.0 * float(sy)));
            } else {
                hu = int(floor(v_stq.x / v_stq.z * float(1 << tw) * 16.0 * float(sx)));
                hv = int(floor(v_stq.y / v_stq.z * float(1 << th) * 16.0 * float(sy)));
            }
        } else { // native resolution: n / d not an integer
            vec2 s = vec2(float(nx) / float(dxn), float(ny) / float(dyn));
            vec2 t16;
            if ((p.flags & F_SPRITE_UV) != 0u) {
                vec2 x16 = vec2(xy) * 16.0 / s;
                t16.x = p.spx1 == p.spx0 ? float(p.spu0) : float(p.spu0) + (x16.x - float(p.spx0)) * float(p.spu1 - p.spu0) / float(p.spx1 - p.spx0);
                t16.y = p.spy1 == p.spy0 ? float(p.spv0) : float(p.spv0) + (x16.y - float(p.spy0)) * float(p.spv1 - p.spv0) / float(p.spy1 - p.spy0);
            } else if ((p.flags & F_FST) != 0u) {
                t16 = v_stq.xy * 16.0;
            } else {
                t16 = v_stq.xy / v_stq.z * vec2(float(1 << tw), float(1 << th)) * 16.0;
            }
            hu = int(floor(t16.x * s.x));
            hv = int(floor(t16.y * s.y));
        }
        if (!linear) return hd_texel(p, hd_wrap(hu >> 4, wms, tw, minu, maxu, nx, dxn), hd_wrap(hv >> 4, wmt, th, minv, maxv, ny, dyn));
        int hub = hu - 8, hvb = hv - 8;
        int hfu = hub & 15, hfv = hvb & 15;
        int a0 = hd_wrap(hub >> 4, wms, tw, minu, maxu, nx, dxn), a1 = hd_wrap((hub >> 4) + 1, wms, tw, minu, maxu, nx, dxn);
        int b0 = hd_wrap(hvb >> 4, wmt, th, minv, maxv, ny, dyn), b1 = hd_wrap((hvb >> 4) + 1, wmt, th, minv, maxv, ny, dyn);
        ivec4 h00 = ivec4(hd_texel(p, a0, b0)), h10 = ivec4(hd_texel(p, a1, b0)), h01 = ivec4(hd_texel(p, a0, b1)), h11 = ivec4(hd_texel(p, a1, b1));
        ivec4 hr = h00 * ((16 - hfu) * (16 - hfv)) + h10 * (hfu * (16 - hfv)) + h01 * ((16 - hfu) * hfv) + h11 * (hfu * hfv);
        return uvec4(hr >> 8);
    }
    if (!linear) return tex_read(p, wrap(u16 >> 4, wms, tw, minu, maxu), wrap(v16 >> 4, wmt, th, minv, maxv));
    // bilinear: texel centres at +0.5, weights with 4 fractional bits (to confirm)
    int ub = u16 - 8, vb = v16 - 8;
    int fu = ub & 15, fv = vb & 15;
#ifdef PS2_DTEX
    // DEC-157: the 4 texels in one gather of the packed decoded texture; the
    // sampler wraps them as wrap() does for REPEAT and CLAMP (the footprint
    // of (i + 1) / size is texels i and i + 1)
    if (P_LTEX(p) && wms == wmt && wms <= 1u) {
        vec2 g = vec2(float((ub >> 4) + 1) / float(1 << tw), float((vb >> 4) + 1) / float(1 << th));
        uvec4 q = wms == 0u ? textureGather(usampler2D(dtexs[nonuniformEXT(p.ltex)], dsmp_rep), g, 0)
                            : textureGather(usampler2D(dtexs[nonuniformEXT(p.ltex)], dsmp_clamp), g, 0);
        // gather order: x (i, j + 1), y (i + 1, j + 1), z (i + 1, j), w (i, j)
        ivec4 r = ivec4(unpack_texel(q.w)) * ((16 - fu) * (16 - fv)) + ivec4(unpack_texel(q.z)) * (fu * (16 - fv)) +
                  ivec4(unpack_texel(q.x)) * ((16 - fu) * fv) + ivec4(unpack_texel(q.y)) * (fu * fv);
        return uvec4(r >> 8);
    }
#endif
    int ua = wrap(ub >> 4, wms, tw, minu, maxu), uc = wrap((ub >> 4) + 1, wms, tw, minu, maxu);
    int va = wrap(vb >> 4, wmt, th, minv, maxv), vc = wrap((vb >> 4) + 1, wmt, th, minv, maxv);
    ivec4 c00 = ivec4(tex_read(p, ua, va)), c10 = ivec4(tex_read(p, uc, va)), c01 = ivec4(tex_read(p, ua, vc)), c11 = ivec4(tex_read(p, uc, vc));
    ivec4 r = c00 * ((16 - fu) * (16 - fv)) + c10 * (fu * (16 - fv)) + c01 * ((16 - fu) * fv) + c11 * (fu * fv);
    return uvec4(r >> 8);
}

// Texture function (GS User's Manual, TFX / TCC); results clamped to 255 (to confirm).
uvec4 texture_function(Prim p, uvec4 cf, uvec4 ct) {
    uint tcc = (p.t1 >> 4) & 1u, tfx = (p.t1 >> 5) & 3u;
    uvec3 rgb;
    uint a;
    if (tfx == 1u) { // DECAL
        rgb = ct.rgb;
        a = tcc != 0u ? ct.a : cf.a;
    } else {
        rgb = min((ct.rgb * cf.rgb) >> 7, uvec3(255u));
        if (tfx == 0u) a = tcc != 0u ? min((ct.a * cf.a) >> 7, 255u) : cf.a;   // MODULATE
        else {
            rgb = min(rgb + uvec3(cf.a), uvec3(255u));                          // HIGHLIGHT, HIGHLIGHT2
            a = tcc != 0u ? (tfx == 2u ? min(ct.a + cf.a, 255u) : ct.a) : cf.a;
        }
    }
    return uvec4(rgb, a);
}

#ifdef PS2_SPEC
Prim spec_prim() { // DEC-171: the record, from the program's constants and the vertices
    Prim p;
    p.flags = SC_FLAGS;
    p.rgba = f_a.x;
    p.z = f_a.y;
    p.fbmsk = SC_MASK != 0u ? f_a.w : 0u;
    p.test = SC_TEST;
    p.alpha = SC_ALPHA;
    p.fix = f_a.z & 255u;
    p.sx = f_b.x;
    p.sy = f_b.y;
    p.t1 = SC_T1;
    p.k = int(f_c.z);
    p.c0 = f_b.z;
    p.c1 = f_b.w;
    p.fog = f_c.x;
    p.ltex = f_c.y;
    p.t0 = SC_HD != 0u ? f_c.y : 0u;
    p.hd = f_c.w;
    p.spx0 = f_x.x; p.spx1 = f_x.y; p.spu0 = f_x.z; p.spu1 = f_x.w;
    p.spy0 = f_y.x; p.spy1 = f_y.y; p.spv0 = f_y.z; p.spv1 = f_y.w;
    return p;
}
#endif

#ifndef PS2_NATIVE
#ifdef PS2_ONEPASS
#define NOTHING discard // the attachments keep their words
#else
#define NOTHING return
#endif
void draw() {
#ifdef PS2_SPEC
    Prim p = spec_prim();
#else
    Prim p = prims[v_pid];
#endif
    ivec2 xy = g_xy;
#ifdef PS2_SPEC
    if (SC_SCISSOR != 0u)
#endif
    {
        uint x = uint(xy.x) * pc.den.x / pc.scale.x, y = uint(xy.y) * pc.den.y / pc.scale.y; // GS pixel (scissor)
        if (x < (p.sx & 0xffffu) || x > (p.sx >> 16) || y < (p.sy & 0xffffu) || y > (p.sy >> 16)) NOTHING;
    }

    uvec4 c = (p.flags & F_GOURAUD) != 0u ? uvec4(clamp(floor(v_col + 0.5), 0.0, 255.0))
                                          : uvec4(p.rgba & 255u, (p.rgba >> 8) & 255u, (p.rgba >> 16) & 255u, p.rgba >> 24);
    if ((p.flags & F_TEX) != 0u) c = texture_function(p, c, sample_texture(p, xy));
    if ((p.flags & F_FOG) != 0u) { // DEC-098: C = (F * C + (255 - F) * FOGCOL) >> 8, alpha unchanged
        uint f = (p.flags & F_FOG_INTERP) != 0u ? uint(clamp(floor(v_f + 0.5), 0.0, 255.0)) : p.fog >> 24;
        uvec3 fc = uvec3(p.fog & 255u, (p.fog >> 8) & 255u, (p.fog >> 16) & 255u);
        c.rgb = (f * c.rgb + (255u - f) * fc) >> 8;
    }
    uint z = (p.flags & F_ZINTERP) != 0u ? uint(clamp(v_z, 0.0, 4294967040.0)) : p.z;
    if ((p.flags & F_Z24) != 0u) z &= 0xffffffu; // to confirm: low 24 bits used

#ifdef PS2_ONEPASS
    uint d = subpassLoad(fb_in).r;
#else
    uint d = imageLoad(fb, xy).r;
#endif
    uint t = p.test;
    // alpha test
    bool apass = true;
    if ((t & 1u) != 0u) {
        uint aref = P_AREF(p);
        switch ((t >> 1) & 7u) {
        case 0u: apass = false; break;
        case 1u: apass = true; break;
        case 2u: apass = c.a < aref; break;
        case 3u: apass = c.a <= aref; break;
        case 4u: apass = c.a == aref; break;
        case 5u: apass = c.a >= aref; break;
        case 6u: apass = c.a > aref; break;
        default: apass = c.a != aref; break;
        }
    }
    uint afail = (t >> 12) & 3u;
    if (!apass && afail == 0u) NOTHING; // KEEP
    // destination alpha test (DATE / DATM) on bit 7 of the destination alpha
    if ((t & (1u << 14)) != 0u && ((d >> 31) & 1u) != ((t >> 15) & 1u)) NOTHING;
    // Z test (ZTE = 0: no Z read or write, to confirm)
#ifdef PS2_NOZ
    const bool zte = false;
#else
    bool zte = (t & (1u << 16)) != 0u;
#endif
    uint zd = 0u;
#if defined(PS2_ONEPASS) && !defined(PS2_NOZ)
    zd = subpassLoad(zb_in).r;
#endif
    if (zte) {
#ifndef PS2_ONEPASS
        zd = imageLoad(zb, xy).r;
#endif
        uint zcmp = (p.flags & F_Z24) != 0u ? (zd & 0xffffffu) : zd;
        switch ((t >> 17) & 3u) {
        case 0u: NOTHING;                       // NEVER
        case 1u: break;                         // ALWAYS
        case 2u: if (z < zcmp) NOTHING; break;  // GEQUAL
        default: if (z <= zcmp) NOTHING; break; // GREATER
        }
    }
#ifdef PS2_ONEPASS // what is not written below keeps its word
    o_fb = d;
#ifndef PS2_NOZ
    o_zb = zd;
#endif
#endif
    bool write_fb = apass || afail == 1u || afail == 3u;
    bool write_z = zte && (p.flags & F_ZMSK) == 0u && (apass || afail == 2u);

    if (write_fb) {
        ivec3 cs = ivec3(c.rgb);
        ivec3 cd = ivec3(int(d & 255u), int((d >> 8) & 255u), int((d >> 16) & 255u));
        uint ad = (p.flags & F_FB24) != 0u ? 0x80u : (d >> 24); // CT24: destination alpha reads 0x80 (to confirm)
        ivec3 cv = cs;
        bool blend = (p.flags & F_ABE) != 0u && !((p.flags & F_PABE) != 0u && c.a < 0x80u);
        if (blend) {
            uint s = p.alpha;
            uint sa = s & 3u, sb = (s >> 2) & 3u, sc = (s >> 4) & 3u, sd = (s >> 6) & 3u;
            ivec3 A = sa == 0u ? cs : (sa == 1u ? cd : ivec3(0));
            ivec3 B = sb == 0u ? cs : (sb == 1u ? cd : ivec3(0));
            ivec3 D = sd == 0u ? cs : (sd == 1u ? cd : ivec3(0));
            int C = sc == 0u ? int(c.a) : (sc == 1u ? int(ad) : int(p.fix));
            cv = (((A - B) * C) >> 7) + D; // arithmetic shift of the signed product
        }
        cv = (p.flags & F_COLCLAMP) != 0u ? clamp(cv, 0, 255) : (cv & 255);
        uint a = c.a | ((p.flags & F_FBA) != 0u ? 0x80u : 0u);
        uint n = uint(cv.r) | uint(cv.g) << 8 | uint(cv.b) << 16 | a << 24;
        uint mask = p.fbmsk;
        if (afail == 3u && !apass) mask |= 0xff000000u;   // RGB_ONLY
        if ((p.flags & F_FB24) != 0u) mask |= 0xff000000u; // CT24 keeps bits 24..31 of local memory
#ifdef PS2_ONEPASS
        o_fb = (d & mask) | (n & ~mask);
#else
        imageStore(fb, xy, uvec4((d & mask) | (n & ~mask)));
#endif
    }
    if (write_z) {
        uint nz = (p.flags & F_Z24) != 0u ? ((zd & 0xff000000u) | z) : z;
#ifndef PS2_ONEPASS
        imageStore(zb, xy, uvec4(nz));
#elif !defined(PS2_NOZ)
        o_zb = nz;
#endif
    }
}
#endif

#if defined(PS2_BLEND) || defined(PS2_HW)
// DEC-154: what the device's blending gets: the source term and the factor of Cd
void blend_source(Prim p, uvec4 c, out vec3 src, out float fac) {
    src = vec3(c.rgb); // the source term (its size), in levels
    fac = 0.0;
    if ((p.flags & F_ABE) != 0u) {
        uint s = p.alpha;
        uint sa = s & 3u, sb = (s >> 2) & 3u, sc = (s >> 4) & 3u, sd = (s >> 6) & 3u;
        int C = sc == 0u ? int(c.a) : int(p.fix);
        fac = min(float(C) / 128.0, 1.0);
        if (sa == 1u && sb != 1u && sd == 1u) {
            src = vec3(255.0 * fac); // DEC-172 (kBrighten): times Cd by the device, added to Cd
        } else if (sa != 1u && sb != 1u) {
            // no Cd in the product: the GS's own integer term, exact; the
            // device only adds Cd (D = Cd) or nothing
            ivec3 cs = ivec3(c.rgb);
            ivec3 A = sa == 0u ? cs : ivec3(0), B = sb == 0u ? cs : ivec3(0), D = sd == 0u ? cs : ivec3(0);
            src = vec3(abs((((A - B) * C) >> 7) + D));
        } else {
            // Cs * |C * ([A = Cs] - [B = Cs]) / 128 + [D = Cs]|; the device
            // rounds to nearest where the GS floors: 127/256 of a level less in
            // the result (more of a subtracted source term), so that no 1/128th
            // falls halfway between two levels (ISSUE-150)
            float k = float(C) * (float(sa == 0u) - float(sb == 0u)) / 128.0 + float(sd == 0u);
            src = vec3(c.rgb) * abs(k) + (sa == 1u && sb == 0u && sd != 0u ? 127.0 : -127.0) / 256.0;
            src = max(src, vec3(0.0));
        }
    }
}
#endif

#if defined(TEX_DECODE)
// ---- DEC-155: a texture of local memory decoded once (texture cache) ----
// One invocation per texel: texel() as the draws read it, written RGBA8.
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 10, r32ui) uniform writeonly uimage2D dtex; // packed as tex_read() unpacks
void main() {
    ivec2 uv = ivec2(gl_GlobalInvocationID.xy);
    if (uv.x >= int(1u << ((pc.scale.x >> 26) & 15u)) || uv.y >= int(1u << (pc.scale.y & 15u))) return;
    Prim p;
    p.t0 = pc.scale.x; // TBP0 | TBW | PSM | TW
    p.t1 = pc.scale.y; // TH | TCC | TFX | CPSM | CSA
    p.texa = pc.src.x;
    p.clut = pc.src.y;
    uvec4 c = texel(p, uv.x, uv.y);
    imageStore(dtex, uv, uvec4(c.r | c.g << 8 | c.b << 16 | c.a << 24));
}
#elif defined(GS_TILE)
// ---- DEC-126: tiles in compute ----
layout(local_size_x = 16, local_size_y = 16) in;
struct Vert { float x, y, r, g, b, a, z; uint pid; float s, t, q, f; }; // ps2gpu::Vertex
layout(std430, BIND(7)) readonly buffer Verts { Vert verts[]; };
layout(std430, BIND(8)) readonly buffer Tiles { uvec4 tiles[]; };   // x0, y0 (GS pixels), first, count
layout(std430, BIND(9)) readonly buffer TriList { uint tri_list[]; }; // triangle k: vertices 3k .. 3k + 2

// signed 64-bit integer as (hi, lo): exact edge functions of 12.4 corners
struct I64 { int hi; uint lo; };
I64 mul64(int a, int b) { int hi, lo; imulExtended(a, b, hi, lo); return I64(hi, uint(lo)); }
I64 sub64(I64 a, I64 b) { return I64(a.hi - b.hi - (a.lo < b.lo ? 1 : 0), a.lo - b.lo); }
int sign64(I64 a) { return a.hi < 0 ? -1 : ((a.hi > 0 || a.lo != 0u) ? 1 : 0); }
float f64(I64 a) {
    if (a.hi >= 0) return float(a.hi) * 4294967296.0 + float(a.lo);
    uint lo = ~a.lo + 1u;
    int hi = ~a.hi + (lo == 0u ? 1 : 0);
    return -(float(hi) * 4294967296.0 + float(lo));
}
ivec2 corner(Vert v) { return ivec2(round((vec2(v.x, v.y) - 0.5) * 16.0)); } // 12.4, offset removed

void main() {
    uvec4 t = tiles[gl_WorkGroupID.x];
    g_xy = ivec2(t.xy + gl_LocalInvocationID.xy);
    const int px = g_xy.x * 16, py = g_xy.y * 16; // the GS samples pixel (x, y) at its top-left corner
    for (uint i = 0u; i < t.w; ++i) {
        const uint k = tri_list[t.z + i];
        Vert v[3] = Vert[](verts[3u * k], verts[3u * k + 1u], verts[3u * k + 2u]);
        ivec2 P[3] = ivec2[](corner(v[0]), corner(v[1]), corner(v[2]));
        // same rule as ps2_gs_sw.c draw_triangle (integer top-left rule,
        // equal to the device's rasteriser: test gs-vulkan "triangle coverage")
        I64 area = sub64(mul64(P[1].x - P[0].x, P[2].y - P[0].y), mul64(P[1].y - P[0].y, P[2].x - P[0].x));
        const int as = sign64(area);
        if (as == 0) continue;
        I64 ev[3];
        ivec2 ed[3];
        bool inside = true;
        for (int e = 0; e < 3 && inside; ++e) {
            const int c = (e + 1) % 3;
            ed[e] = P[c] - P[e];
            const int dx = as < 0 ? -ed[e].x : ed[e].x, dy = as < 0 ? -ed[e].y : ed[e].y;
            const bool tie = dy < 0 || (dy == 0 && dx > 0); // a sample on a left or top edge only
            ev[e] = sub64(mul64(ed[e].x, py - P[e].y), mul64(ed[e].y, px - P[e].x));
            const int s = sign64(ev[e]) * as;
            inside = s > 0 || (s == 0 && tie);
        }
        if (!inside) continue;
        const float inv = 1.0 / f64(area);
        const vec3 w = vec3(f64(ev[1]), f64(ev[2]), f64(ev[0])) * inv; // weights of v0, v1, v2
        // their change per GS pixel (edge function e changes by -16 dy_e in x, 16 dx_e in y)
        const vec3 wx = vec3(-float(ed[1].y), -float(ed[2].y), -float(ed[0].y)) * (16.0 * inv);
        const vec3 wy = vec3(float(ed[1].x), float(ed[2].x), float(ed[0].x)) * (16.0 * inv);
        v_col = w.x * vec4(v[0].r, v[0].g, v[0].b, v[0].a) + w.y * vec4(v[1].r, v[1].g, v[1].b, v[1].a) + w.z * vec4(v[2].r, v[2].g, v[2].b, v[2].a);
        v_z = w.x * v[0].z + w.y * v[1].z + w.z * v[2].z;
        const mat3 stq = mat3(vec3(v[0].s, v[0].t, v[0].q), vec3(v[1].s, v[1].t, v[1].q), vec3(v[2].s, v[2].t, v[2].q));
        v_stq = stq * w;
        v_f = w.x * v[0].f + w.y * v[1].f + w.z * v[2].f;
        v_pid = v[0].pid;
        // ISSUE-120: change of S/Q, T/Q per pixel (the fragment shader's dFdx / dFdy)
        const vec3 sx = v_stq + stq * wx, sy = v_stq + stq * wy;
        g_tdx = sx.xy / sx.z - v_stq.xy / v_stq.z;
        g_tdy = sy.xy / sy.z - v_stq.xy / v_stq.z;
        draw();
    }
}
#elif defined(PS2_HW)
// ---- DEC-172: any primitive of the larger image, by the device itself ----
// The device's depth test (Z24 as Z / 2^24) and blending (see PS2_BLEND) do
// what draw() does with the frame and Z words read back, in the order the
// game draws, without a barrier. One program per kind of primitive.
// PS2_HWZ: Z changes over the triangle; its whole value, as draw(), is the
// fragment's depth (otherwise the vertices give it).
layout(location = 0, index = 0) out vec4 o_col;
layout(location = 0, index = 1) out vec4 o_fac;
void main() {
    g_xy = ivec2(gl_FragCoord.xy);
    Prim p = spec_prim();
    if (SC_SCISSOR != 0u) {
        uint x = uint(g_xy.x) * pc.den.x / pc.scale.x, y = uint(g_xy.y) * pc.den.y / pc.scale.y;
        if (x < (p.sx & 0xffffu) || x > (p.sx >> 16) || y < (p.sy & 0xffffu) || y > (p.sy >> 16)) discard;
    }
    uvec4 c = (p.flags & F_GOURAUD) != 0u ? uvec4(clamp(floor(v_col + 0.5), 0.0, 255.0))
                                          : uvec4(p.rgba & 255u, (p.rgba >> 8) & 255u, (p.rgba >> 16) & 255u, p.rgba >> 24);
    if ((p.flags & F_TEX) != 0u) c = texture_function(p, c, sample_texture(p, g_xy));
    if ((p.flags & F_FOG) != 0u) {
        uint f = (p.flags & F_FOG_INTERP) != 0u ? uint(clamp(floor(v_f + 0.5), 0.0, 255.0)) : p.fog >> 24;
        uvec3 fc = uvec3(p.fog & 255u, (p.fog >> 8) & 255u, (p.fog >> 16) & 255u);
        c.rgb = (f * c.rgb + (255u - f) * fc) >> 8;
    }
    uint t = p.test;
    if ((t & 1u) != 0u && ((t >> 12) & 3u) != 1u) { // alpha test (FB_ONLY: the colour is written anyway, Z is not)
        uint aref = P_AREF(p);
        bool apass;
        switch ((t >> 1) & 7u) {
        case 0u: apass = false; break;
        case 1u: apass = true; break;
        case 2u: apass = c.a < aref; break;
        case 3u: apass = c.a <= aref; break;
        case 4u: apass = c.a == aref; break;
        case 5u: apass = c.a >= aref; break;
        case 6u: apass = c.a > aref; break;
        default: apass = c.a != aref; break;
        }
        if (!apass) discard;
    }
    vec3 src;
    float fac;
    blend_source(p, c, src, fac);
    uint a = c.a | ((p.flags & F_FBA) != 0u ? 0x80u : 0u);
    o_col = vec4(src / 255.0, float(a) / 255.0);
    o_fac = vec4(fac);
#ifdef PS2_HWZ
    gl_FragDepth = float(uint(clamp(v_z, 0.0, 4294967040.0)) & 0xffffffu) / 16777216.0;
#endif
}
#elif defined(PS2_NATIVE)
// ---- DEC-146: native drawing of opaque, Z-tested primitives ----
// The device's depth test (GEQUAL, Z24 as Z / 2^24) and its colour write in
// primitive order replace the read-modify-write above, so overlapping
// primitives go in one draw. Only primitives without blending, frame mask,
// destination alpha test or partial alpha-fail writes come here (ps2_gpu.cpp
// native_ok); texture, texture function, fog and alpha test as in draw(),
// and its Z (written as the fragment's depth).
layout(location = 0) out uint o_col;
void main() {
    g_xy = ivec2(gl_FragCoord.xy);
    vec2 tq = v_stq.xy / v_stq.z;
    g_tdx = dFdx(tq);
    g_tdy = dFdy(tq);
    Prim p = prims[v_pid];
    uint x = uint(g_xy.x) * pc.den.x / pc.scale.x, y = uint(g_xy.y) * pc.den.y / pc.scale.y;
    if (x < (p.sx & 0xffffu) || x > (p.sx >> 16) || y < (p.sy & 0xffffu) || y > (p.sy >> 16)) discard;
    uvec4 c = (p.flags & F_GOURAUD) != 0u ? uvec4(clamp(floor(v_col + 0.5), 0.0, 255.0))
                                          : uvec4(p.rgba & 255u, (p.rgba >> 8) & 255u, (p.rgba >> 16) & 255u, p.rgba >> 24);
    if ((p.flags & F_TEX) != 0u) c = texture_function(p, c, sample_texture(p, g_xy));
    if ((p.flags & F_FOG) != 0u) {
        uint f = (p.flags & F_FOG_INTERP) != 0u ? uint(clamp(floor(v_f + 0.5), 0.0, 255.0)) : p.fog >> 24;
        uvec3 fc = uvec3(p.fog & 255u, (p.fog >> 8) & 255u, (p.fog >> 16) & 255u);
        c.rgb = (f * c.rgb + (255u - f) * fc) >> 8;
    }
    uint t = p.test;
    if ((t & 1u) != 0u) { // alpha test, AFAIL = KEEP
        uint aref = (t >> 4) & 255u;
        bool apass;
        switch ((t >> 1) & 7u) {
        case 0u: apass = false; break;
        case 1u: apass = true; break;
        case 2u: apass = c.a < aref; break;
        case 3u: apass = c.a <= aref; break;
        case 4u: apass = c.a == aref; break;
        case 5u: apass = c.a >= aref; break;
        case 6u: apass = c.a > aref; break;
        default: apass = c.a != aref; break;
        }
        if (!apass) discard;
    }
    uint a = c.a | ((p.flags & F_FBA) != 0u ? 0x80u : 0u);
    o_col = c.r | c.g << 8 | c.b << 16 | a << 24;
    // the Z of draw(), whole, as the depth tested and written: the same
    // result as the layered draw (Z / 2^24 is exact in float)
    uint z = (p.flags & F_ZINTERP) != 0u ? uint(clamp(v_z, 0.0, 4294967040.0)) : p.z;
    gl_FragDepth = float(z & 0xffffffu) / 16777216.0;
}
#elif defined(PS2_BLEND)
// ---- DEC-154: blended primitives of the larger image, by the device's blending ----
// The larger image is only shown (the GS-resolution pass stays exact and is
// what local memory receives), so there the GS blend (A - B) * C >> 7 + D is
// done by the device's own blending on an RGBA8 view of the image, in
// primitive order within one draw: no layers. ps2_gpu.cpp (hd_blend_mode)
// sends only primitives whose formula maps to Cs-term (op) Cd * factor, with
// Z not written (tested here against the Z image), no destination alpha
// test, no PABE, colours clamped, frame mask 0 and a 32-bit frame. The
// factor C (As or FIX, / 128) goes as the second source's alpha; above 1
// (As or FIX > 0x80) it is taken as 1 for the destination term. Rounding:
// to nearest instead of the GS's floor (within one level of 255).
layout(location = 0, index = 0) out vec4 o_col;
layout(location = 0, index = 1) out vec4 o_fac;
void main() {
    g_xy = ivec2(gl_FragCoord.xy);
    vec2 tq = v_stq.xy / v_stq.z;
    g_tdx = dFdx(tq);
    g_tdy = dFdy(tq);
    Prim p = prims[v_pid];
    uint x = uint(g_xy.x) * pc.den.x / pc.scale.x, y = uint(g_xy.y) * pc.den.y / pc.scale.y;
    if (x < (p.sx & 0xffffu) || x > (p.sx >> 16) || y < (p.sy & 0xffffu) || y > (p.sy >> 16)) discard;
    uvec4 c = (p.flags & F_GOURAUD) != 0u ? uvec4(clamp(floor(v_col + 0.5), 0.0, 255.0))
                                          : uvec4(p.rgba & 255u, (p.rgba >> 8) & 255u, (p.rgba >> 16) & 255u, p.rgba >> 24);
    if ((p.flags & F_TEX) != 0u) c = texture_function(p, c, sample_texture(p, g_xy));
    if ((p.flags & F_FOG) != 0u) {
        uint f = (p.flags & F_FOG_INTERP) != 0u ? uint(clamp(floor(v_f + 0.5), 0.0, 255.0)) : p.fog >> 24;
        uvec3 fc = uvec3(p.fog & 255u, (p.fog >> 8) & 255u, (p.fog >> 16) & 255u);
        c.rgb = (f * c.rgb + (255u - f) * fc) >> 8;
    }
    uint t = p.test;
    // alpha test: a failure writes nothing (KEEP, or ZB_ONLY with Z not
    // written); FB_ONLY writes the colour anyway (Z is not written here)
    if ((t & 1u) != 0u && ((t >> 12) & 3u) != 1u) {
        uint aref = (t >> 4) & 255u;
        bool apass;
        switch ((t >> 1) & 7u) {
        case 0u: apass = false; break;
        case 1u: apass = true; break;
        case 2u: apass = c.a < aref; break;
        case 3u: apass = c.a <= aref; break;
        case 4u: apass = c.a == aref; break;
        case 5u: apass = c.a >= aref; break;
        case 6u: apass = c.a > aref; break;
        default: apass = c.a != aref; break;
        }
        if (!apass) discard;
    }
    if ((t & (1u << 16)) != 0u) { // Z test against the Z image, as draw()
        uint z = (p.flags & F_ZINTERP) != 0u ? uint(clamp(v_z, 0.0, 4294967040.0)) : p.z;
        if ((p.flags & F_Z24) != 0u) z &= 0xffffffu;
        uint zd = imageLoad(zb, g_xy).r;
        uint zcmp = (p.flags & F_Z24) != 0u ? (zd & 0xffffffu) : zd;
        switch ((t >> 17) & 3u) {
        case 0u: discard;
        case 1u: break;
        case 2u: if (z < zcmp) discard; break;
        default: if (z <= zcmp) discard; break;
        }
    }
    vec3 src;
    float fac;
    blend_source(p, c, src, fac);
    uint a = c.a | ((p.flags & F_FBA) != 0u ? 0x80u : 0u);
    o_col = vec4(src / 255.0, float(a) / 255.0);
    o_fac = vec4(fac);
}
#else
void main() {
    g_xy = ivec2(gl_FragCoord.xy);
#ifndef PS2_SPEC
    // ISSUE-120: here, before any branch (derivatives need uniform control flow)
    vec2 tq = v_stq.xy / v_stq.z;
    g_tdx = dFdx(tq);
    g_tdy = dFdy(tq);
#endif
#ifdef PS2_INTERLOCK
    beginInvocationInterlockARB();
    draw();
    endInvocationInterlockARB();
#else
    draw();
#endif
}
#endif
