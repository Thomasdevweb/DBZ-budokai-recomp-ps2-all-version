/* FR : Graphics Synthesizer : flux GIF, registres, transferts mémoire, lecture de l'image affichée. */
/* GS data path: GIF stream, register state, vertex queue, local memory
 * transfers, PCRTC read-out. See ps2_gs.h and docs/technical/GS_PHASE5.md.
 * Register layouts follow the GS User's Manual; points not confirmed are
 * marked "to confirm" here and in the document. */
#include "graphics/ps2_gs.h"

#include <string.h>

static uint32_t bits(uint64_t v, unsigned lo, unsigned n) { return (uint32_t)((v >> lo) & ((UINT64_C(1) << n) - 1)); }

void ps2_gs_init(Ps2Gs* gs, uint32_t* vram) {
    memset(gs, 0, sizeof *gs);
    gs->vram = vram;
    gs->reg[PS2_GS_PRMODECONT] = 1; /* AC = 1 after reset: attributes from PRIM */
}

/* ---- local memory layout (PSMCT32 / PSMCT24) --------------------------
 * Page = 64x32 pixels = 32 blocks of 8x8 pixels (64 words); a block holds
 * 4 columns of 8x2 pixels. Tables: GS User's Manual, PSMCT32 layout. */
static const uint8_t block32[4][8] = {
    {0, 1, 4, 5, 16, 17, 20, 21},
    {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},
    {10, 11, 14, 15, 26, 27, 30, 31},
};
static const uint8_t column32[2][8] = {
    {0, 1, 4, 5, 8, 9, 12, 13},
    {2, 3, 6, 7, 10, 11, 14, 15},
};

uint32_t ps2_gs_addr32(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) {
    uint32_t page = (y >> 5) * bw + (x >> 6);
    uint32_t block = bp + page * 32u + block32[(y >> 3) & 3][(x >> 3) & 7];
    uint32_t word = block * 64u + ((y >> 1) & 3) * 16u + column32[y & 1][x & 7];
    return word & (PS2_GS_VRAM_WORDS - 1); /* local memory addresses wrap at 4 MiB (to confirm) */
}

/* ---- other storage formats ----------------------------------------------
 * Tables for the 16-, 8- and 4-bit formats and the Z formats. Source: a
 * public reverse-engineering description of GS swizzling (see
 * GS_PHASE5.md, milestone 5.3), not the GS User's Manual, which could not
 * be consulted: to confirm. Every format shares the 256-byte block and the
 * 32-block (8 KiB) page; only the arrangement inside a page differs.
 *   32-bit (CT32/24, Z32/24, T8H/4HL/4HH): page 64x32, block 8x8.
 *   16-bit (CT16/16S, Z16/16S): page 64x64, block 16x8, column 16x2.
 *   PSMT8: page 128x64, block 16x16 (32-bit block table), column 16x4.
 *   PSMT4: page 128x128, block 32x16 (16-bit block table), column 32x4. */
static const uint8_t blockz32[4][8] = {
    {24, 25, 28, 29, 8, 9, 12, 13},
    {26, 27, 30, 31, 10, 11, 14, 15},
    {16, 17, 20, 21, 0, 1, 4, 5},
    {18, 19, 22, 23, 2, 3, 6, 7},
};
static const uint8_t block16[8][4] = {
    {0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15},
    {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31},
};
static const uint8_t block16s[8][4] = {
    {0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26}, {9, 11, 25, 27},
    {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31},
};
static const uint8_t blockz16[8][4] = {
    {24, 26, 16, 18}, {25, 27, 17, 19}, {28, 30, 20, 22}, {29, 31, 21, 23},
    {8, 10, 0, 2}, {9, 11, 1, 3}, {12, 14, 4, 6}, {13, 15, 5, 7},
};
static const uint8_t blockz16s[8][4] = {
    {24, 26, 8, 10}, {25, 27, 9, 11}, {16, 18, 0, 2}, {17, 19, 1, 3},
    {28, 30, 12, 14}, {29, 31, 13, 15}, {20, 22, 4, 6}, {21, 23, 5, 7},
};
/* halfword index inside a 16x2 column (32 halfwords) */
static const uint8_t column16[2][16] = {
    {0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27},
    {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31},
};
/* byte index inside a 16x4 column (64 bytes); rows 0..3 for even columns,
 * rows 4..7 for odd columns, selected by y & 7 */
static const uint8_t column8[8][16] = {
    {0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54},
    {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
    {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23},
    {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31},
    {32, 36, 48, 52, 0, 4, 16, 20, 34, 38, 50, 54, 2, 6, 18, 22},
    {40, 44, 56, 60, 8, 12, 24, 28, 42, 46, 58, 62, 10, 14, 26, 30},
    {1, 5, 17, 21, 33, 37, 49, 53, 3, 7, 19, 23, 35, 39, 51, 55},
    {9, 13, 25, 29, 41, 45, 57, 61, 11, 15, 27, 31, 43, 47, 59, 63},
};
/* nibble index inside a 32x4 column (128 nibbles), same row selection */
static const uint8_t column4[8][32] = {
    {0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106, 4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46, 70, 78, 102, 110},
    {16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122, 20, 28, 52, 60, 84, 92, 116, 124, 22, 30, 54, 62, 86, 94, 118, 126},
    {65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43, 69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103, 111, 7, 15, 39, 47},
    {81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59, 85, 93, 117, 125, 21, 29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63},
    {64, 72, 96, 104, 0, 8, 32, 40, 66, 74, 98, 106, 2, 10, 34, 42, 68, 76, 100, 108, 4, 12, 36, 44, 70, 78, 102, 110, 6, 14, 38, 46},
    {80, 88, 112, 120, 16, 24, 48, 56, 82, 90, 114, 122, 18, 26, 50, 58, 84, 92, 116, 124, 20, 28, 52, 60, 86, 94, 118, 126, 22, 30, 54, 62},
    {1, 9, 33, 41, 65, 73, 97, 105, 3, 11, 35, 43, 67, 75, 99, 107, 5, 13, 37, 45, 69, 77, 101, 109, 7, 15, 39, 47, 71, 79, 103, 111},
    {17, 25, 49, 57, 81, 89, 113, 121, 19, 27, 51, 59, 83, 91, 115, 123, 21, 29, 53, 61, 85, 93, 117, 125, 23, 31, 55, 63, 87, 95, 119, 127},
};

/* Block index (256-byte units) of block b of page `page`, wrapped at 4 MiB. */
static uint32_t block_at(uint32_t bp, uint32_t page, uint32_t b) { return (bp + page * 32u + b) & 0x3fffu; }

/* Where a pixel lives: word index, bit shift and field mask. */
typedef struct { uint32_t word, shift, mask; } Loc;

static int locate(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, Loc* l) {
    x &= 2047u;
    y &= 2047u;
    switch (psm) {
    case PS2_PSMCT32: case PS2_PSMCT24: case PS2_PSMT8H: case PS2_PSMT4HL: case PS2_PSMT4HH:
    case PS2_PSMZ32: case PS2_PSMZ24: {
        const uint8_t(*bt)[8] = psm >= PS2_PSMZ32 ? blockz32 : block32;
        uint32_t page = (y >> 5) * bw + (x >> 6);
        l->word = block_at(bp, page, bt[(y >> 3) & 3][(x >> 3) & 7]) * 64u + ((y >> 1) & 3) * 16u + column32[y & 1][x & 7];
        l->shift = psm == PS2_PSMT8H || psm == PS2_PSMT4HL ? 24u : psm == PS2_PSMT4HH ? 28u : 0u;
        l->mask = psm == PS2_PSMT8H ? 0xffu : psm == PS2_PSMT4HL || psm == PS2_PSMT4HH ? 0xfu
                  : psm == PS2_PSMCT24 || psm == PS2_PSMZ24 ? 0xffffffu : 0xffffffffu;
        return 1;
    }
    case PS2_PSMCT16: case PS2_PSMCT16S: case PS2_PSMZ16: case PS2_PSMZ16S: {
        const uint8_t(*bt)[4] = psm == PS2_PSMCT16 ? block16 : psm == PS2_PSMCT16S ? block16s
                               : psm == PS2_PSMZ16 ? blockz16 : blockz16s;
        uint32_t page = (y >> 6) * bw + (x >> 6);
        uint32_t h = block_at(bp, page, bt[(y >> 3) & 7][(x >> 4) & 3]) * 128u + ((y >> 1) & 3) * 32u + column16[y & 1][x & 15];
        l->word = h >> 1;
        l->shift = (h & 1) * 16u; /* halfword 0 is the low half of a word (little-endian) */
        l->mask = 0xffffu;
        return 1;
    }
    case PS2_PSMT8: {
        uint32_t page = (y >> 6) * (bw >> 1) + (x >> 7); /* 128-pixel pages: bw / 2 per row (to confirm for odd bw) */
        uint32_t b = block_at(bp, page, block32[(y >> 4) & 3][(x >> 4) & 7]) * 256u + ((y >> 2) & 3) * 64u + column8[y & 7][x & 15];
        l->word = b >> 2;
        l->shift = (b & 3) * 8u;
        l->mask = 0xffu;
        return 1;
    }
    case PS2_PSMT4: {
        uint32_t page = (y >> 7) * (bw >> 1) + (x >> 7);
        uint32_t n = block_at(bp, page, block16[(y >> 4) & 7][(x >> 5) & 3]) * 512u + ((y >> 2) & 3) * 128u + column4[y & 7][x & 31];
        l->word = n >> 3;
        l->shift = (n & 7) * 4u; /* low nibble first (to confirm) */
        l->mask = 0xfu;
        return 1;
    }
    default:
        return 0;
    }
}

int ps2_gs_psm_valid(uint32_t psm) { Loc l; return locate(psm, 0, 1, 0, 0, &l); }

int ps2_gs_line_triangles(const Ps2GsPrim* line, Ps2GsPrim out[2]) {
    const Ps2GsVertex* a = &line->v[0];
    const Ps2GsVertex* b = &line->v[1];
    int32_t dx = (int32_t)b->x - (int32_t)a->x, dy = (int32_t)b->y - (int32_t)a->y;
    if (dx == 0 && dy == 0) return 0;
    int xmajor = (dx < 0 ? -dx : dx) >= (dy < 0 ? -dy : dy);
    /* half a pixel (8 in 12.4) on each side of the line, across the major axis */
    Ps2GsVertex am = *a, ap = *a, bm = *b, bp = *b;
    if (xmajor) { am.y -= 8u; ap.y += 8u; bm.y -= 8u; bp.y += 8u; }
    else { am.x -= 8u; ap.x += 8u; bm.x -= 8u; bp.x += 8u; }
    for (int i = 0; i < 2; ++i) {
        out[i] = *line;
        out[i].type = 3;
        out[i].nverts = 3;
    }
    /* the shared edge ap-bm belongs to one triangle only (top-left rule) */
    out[0].v[0] = am; out[0].v[1] = ap; out[0].v[2] = bm;
    out[1].v[0] = ap; out[1].v[1] = bp; out[1].v[2] = bm;
    return 1;
}

uint32_t ps2_gs_word(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) {
    Loc l;
    return locate(psm, bp, bw, x, y, &l) ? l.word : 0;
}

uint32_t ps2_gs_psm_bits(uint32_t psm) {
    switch (psm) {
    case PS2_PSMCT32: case PS2_PSMZ32: return 32;
    case PS2_PSMCT24: case PS2_PSMZ24: return 24;
    case PS2_PSMCT16: case PS2_PSMCT16S: case PS2_PSMZ16: case PS2_PSMZ16S: return 16;
    case PS2_PSMT8: case PS2_PSMT8H: return 8;
    case PS2_PSMT4: case PS2_PSMT4HL: case PS2_PSMT4HH: return 4;
    default: return 0;
    }
}

uint32_t ps2_gs_read_pixel(const uint32_t* vram, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) {
    Loc l;
    if (!locate(psm, bp, bw, x, y, &l)) return 0;
    return (vram[l.word] >> l.shift) & l.mask;
}

void ps2_gs_write_pixel(uint32_t* vram, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t v) {
    Loc l;
    if (!locate(psm, bp, bw, x, y, &l)) return;
    vram[l.word] = (vram[l.word] & ~(l.mask << l.shift)) | ((v & l.mask) << l.shift);
}

/* ---- host -> local / local -> local transfers ------------------------- */
static void trx_pixel(Ps2Gs* gs, uint32_t value) {
    uint64_t b = gs->reg[PS2_GS_BITBLTBUF], pos = gs->reg[PS2_GS_TRXPOS], rr = gs->reg[PS2_GS_TRXREG];
    uint32_t rrw = bits(rr, 0, 12), rrh = bits(rr, 32, 12);
    ps2_gs_write_pixel(gs->vram, bits(b, 56, 6), bits(b, 32, 14), bits(b, 48, 6), bits(pos, 32, 11) + gs->trx_x,
                       bits(pos, 48, 11) + gs->trx_y, value);
    if (++gs->trx_x >= rrw) {
        gs->trx_x = 0;
        if (++gs->trx_y >= rrh) gs->trx_active = 0;
    }
}

/* Fast host -> local path for PSMCT32, PSMT8 and PSMT4 (DEC-042): the same
 * addresses as locate, through a table of the 4-bit units ("nibbles") of
 * one page built from locate itself. Nibble of pixel (x, y) =
 * ((bp + page * 32) * 512 + offset in the page) modulo local memory, which
 * is block_at's wrap: the offset's block part is added before the modulo,
 * its part inside the block (< 512 nibbles) after. */
typedef struct {
    uint32_t xsh, ysh, half_bw; /* page = (y >> ysh) * (bw >> half_bw) + (x >> xsh) */
    uint32_t mask;              /* field mask */
    uint16_t off[128 * 128];    /* [(y & ph-1) << xsh | (x & pw-1)] */
} TrxTable;
static const TrxTable* trx_table(uint32_t psm) {
    static TrxTable t32, t8, t4;
    static int init;
    if (!init) {
        TrxTable* t[3] = {&t32, &t8, &t4};
        const uint32_t psms[3] = {PS2_PSMCT32, PS2_PSMT8, PS2_PSMT4}, xsh[3] = {6, 7, 7}, ysh[3] = {5, 6, 7};
        for (int k = 0; k < 3; ++k) {
            t[k]->xsh = xsh[k];
            t[k]->ysh = ysh[k];
            t[k]->half_bw = k > 0;
            for (uint32_t y = 0; y < 1u << ysh[k]; ++y)
                for (uint32_t x = 0; x < 1u << xsh[k]; ++x) {
                    Loc l;
                    locate(psms[k], 0, k > 0 ? 2 : 1, x, y, &l); /* page 0 */
                    t[k]->off[y << xsh[k] | x] = (uint16_t)(l.word * 8u + l.shift / 4u);
                    t[k]->mask = l.mask;
                }
        }
        init = 1;
    }
    return psm == PS2_PSMCT32 ? &t32 : psm == PS2_PSMT8 ? &t8 : psm == PS2_PSMT4 ? &t4 : NULL;
}
void ps2_gs_read_row(const uint32_t* vram, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x0, uint32_t y, uint32_t n, uint32_t* out) {
    const TrxTable* t = trx_table(psm);
    if (!t || bp >= 16384u) {
        for (uint32_t k = 0; k < n; ++k) out[k] = ps2_gs_read_pixel(vram, psm, bp, bw, x0 + k, y);
        return;
    }
    /* the addresses of trx_fast (FR : mêmes adresses que les transferts rapides) */
    const uint32_t bwp = bw >> t->half_bw, xm = (1u << t->xsh) - 1u, ym = (1u << t->ysh) - 1u, wrap = PS2_GS_VRAM_BYTES * 2u - 1u;
    y &= 2047u;
    const uint32_t row = (y >> t->ysh) * bwp;
    const uint16_t* off = t->off + ((y & ym) << t->xsh);
    for (uint32_t k = 0; k < n; ++k) {
        uint32_t x = (x0 + k) & 2047u;
        uint32_t nib = ((bp + (row + (x >> t->xsh)) * 32u) * 512u + off[x & xm]) & wrap;
        out[k] = (vram[nib >> 3] >> ((nib & 7u) * 4u)) & t->mask;
    }
}

/* DEC-183: whole columns at once. A column is 64 bytes in a row of local
 * memory: 16 x 4 pixels in PSMT8, 32 x 4 in PSMT4, 8 x 2 in PSMCT32. The
 * order of its bytes is the one of the table above (tests/gs/test_gs.c
 * compares both ways on every column); every second column of a block swaps
 * the other pair of rows.
 * FR : range 64 octets a la fois au lieu d'un seul : memes octets. */
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define TRX_COLUMNS 1
typedef __m128i V16;
static inline V16 v_load(const uint8_t* p) { return _mm_loadu_si128((const __m128i*)(const void*)p); }
static inline void v_store(uint32_t* p, V16 a) { _mm_storeu_si128((__m128i*)(void*)p, a); }
static inline V16 v_lo8(V16 a, V16 b) { return _mm_unpacklo_epi8(a, b); }
static inline V16 v_hi8(V16 a, V16 b) { return _mm_unpackhi_epi8(a, b); }
static inline V16 v_lo16(V16 a, V16 b) { return _mm_unpacklo_epi16(a, b); }
static inline V16 v_hi16(V16 a, V16 b) { return _mm_unpackhi_epi16(a, b); }
static inline V16 v_lo64(V16 a, V16 b) { return _mm_unpacklo_epi64(a, b); }
static inline V16 v_hi64(V16 a, V16 b) { return _mm_unpackhi_epi64(a, b); }
static inline V16 v_swap32(V16 a) { return _mm_shuffle_epi32(a, 0xb1); }
static inline V16 v_swap16(V16 a) { return _mm_or_si128(_mm_slli_epi32(a, 16), _mm_srli_epi32(a, 16)); }
/* low nibbles of a and b in one byte (a low), then the high ones */
static inline V16 v_nib_lo(V16 a, V16 b) {
    const V16 m = _mm_set1_epi8(15);
    return _mm_or_si128(_mm_and_si128(a, m), _mm_slli_epi16(_mm_and_si128(b, m), 4));
}
static inline V16 v_nib_hi(V16 a, V16 b) {
    const V16 m = _mm_set1_epi8(15);
    return _mm_or_si128(_mm_and_si128(_mm_srli_epi16(a, 4), m), _mm_andnot_si128(m, b));
}
#elif defined(__aarch64__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#include <arm_neon.h>
#define TRX_COLUMNS 1
typedef uint8x16_t V16;
static inline V16 v_load(const uint8_t* p) { return vld1q_u8(p); }
static inline void v_store(uint32_t* p, V16 a) { vst1q_u8((uint8_t*)p, a); }
static inline V16 v_lo8(V16 a, V16 b) { return vzip1q_u8(a, b); }
static inline V16 v_hi8(V16 a, V16 b) { return vzip2q_u8(a, b); }
static inline V16 v_lo16(V16 a, V16 b) { return vreinterpretq_u8_u16(vzip1q_u16(vreinterpretq_u16_u8(a), vreinterpretq_u16_u8(b))); }
static inline V16 v_hi16(V16 a, V16 b) { return vreinterpretq_u8_u16(vzip2q_u16(vreinterpretq_u16_u8(a), vreinterpretq_u16_u8(b))); }
static inline V16 v_lo64(V16 a, V16 b) { return vreinterpretq_u8_u64(vzip1q_u64(vreinterpretq_u64_u8(a), vreinterpretq_u64_u8(b))); }
static inline V16 v_hi64(V16 a, V16 b) { return vreinterpretq_u8_u64(vzip2q_u64(vreinterpretq_u64_u8(a), vreinterpretq_u64_u8(b))); }
static inline V16 v_swap32(V16 a) { return vreinterpretq_u8_u32(vrev64q_u32(vreinterpretq_u32_u8(a))); }
static inline V16 v_swap16(V16 a) { return vreinterpretq_u8_u16(vrev32q_u16(vreinterpretq_u16_u8(a))); }
static inline V16 v_nib_lo(V16 a, V16 b) { return vsliq_n_u8(vandq_u8(a, vdupq_n_u8(15)), b, 4); }
static inline V16 v_nib_hi(V16 a, V16 b) { return vsriq_n_u8(b, a, 4); }
#endif

#ifdef TRX_COLUMNS
/* dwords of rows 0 / 2 (a, b) and 1 / 3 (c, d), in order, to the column */
static inline void column_store(uint32_t* w, V16 a, V16 b, V16 c, V16 d) {
    v_store(w, v_lo64(a, c));
    v_store(w + 4, v_hi64(a, c));
    v_store(w + 8, v_lo64(b, d));
    v_store(w + 12, v_hi64(b, d));
}
static inline void trx_column8(uint32_t* w, const uint8_t* s, size_t pitch, int odd) {
    V16 r[4];
    for (int k = 0; k < 4; ++k) r[k] = v_load(s + pitch * (size_t)k);
    const int sw = odd ? 0 : 2;
    r[sw] = v_swap32(r[sw]);
    r[sw + 1] = v_swap32(r[sw + 1]);
    const V16 a = v_lo8(r[0], r[2]), b = v_hi8(r[0], r[2]), c = v_lo8(r[1], r[3]), d = v_hi8(r[1], r[3]);
    column_store(w, v_lo16(a, b), v_hi16(a, b), v_lo16(c, d), v_hi16(c, d));
}
static inline void trx_column4(uint32_t* w, const uint8_t* s, size_t pitch, int odd) {
    V16 r[4], out[4];
    for (int k = 0; k < 4; ++k) r[k] = v_load(s + pitch * (size_t)k);
    const int sw = odd ? 0 : 2;
    r[sw] = v_swap16(r[sw]);
    r[sw + 1] = v_swap16(r[sw + 1]);
    for (int k = 0; k < 2; ++k) {
        /* p[i] = pixel i of row k (low) and of row k + 2 (high), i = 0..31 */
        const V16 lo = v_nib_lo(r[k], r[k + 2]), hi = v_nib_hi(r[k], r[k + 2]);
        const V16 p0 = v_lo8(lo, hi), p1 = v_hi8(lo, hi);
        const V16 a = v_lo8(p0, v_hi64(p0, p0)), b = v_lo8(p1, v_hi64(p1, p1));
        out[2 * k] = v_lo16(a, b);
        out[2 * k + 1] = v_hi16(a, b);
    }
    column_store(w, out[0], out[1], out[2], out[3]);
}
static inline void trx_column32(uint32_t* w, const uint8_t* s, size_t pitch) {
    const V16 a = v_load(s), b = v_load(s + 16), c = v_load(s + pitch), d = v_load(s + pitch + 16);
    column_store(w, a, b, c, d);
}

/* Rows of the transfer done by whole columns, from the start of a row;
 * returns the bytes used (0: not aligned, or not enough data) */
static size_t trx_columns(Ps2Gs* gs, const TrxTable* t, uint32_t bpp, const uint8_t* d, size_t n, uint32_t bp, uint32_t bwp, uint32_t dx,
                          uint32_t dy, uint32_t rrw, uint32_t rrh) {
    const uint32_t cw = 256u / bpp / (bpp == 32 ? 1u : 2u), ch = bpp == 32 ? 2u : 4u; /* 8 x 2, 16 x 4, 32 x 4 */
    if (gs->trx_x || dx % cw || rrw < cw || (rrw & 1u) || dx + rrw > 2048u || dy + rrh > 2048u || (dy + gs->trx_y) % ch) return 0;
    const size_t pitch = (size_t)rrw * bpp / 8u;
    const uint32_t xm = (1u << t->xsh) - 1u, ym = (1u << t->ysh) - 1u, wrap = PS2_GS_VRAM_BYTES * 2u - 1u;
    uint32_t* vram = gs->vram;
    size_t used = 0;
    while (gs->trx_y + ch <= rrh && n - used >= pitch * ch) {
        const uint8_t* s = d + used;
        const uint32_t y = dy + gs->trx_y, row = (y >> t->ysh) * bwp;
        const uint16_t* off = t->off + ((y & ym) << t->xsh);
        const int odd = (int)((y / ch) & 1u);
        uint32_t k = 0;
        for (; k + cw <= rrw; k += cw) {
            const uint32_t x = dx + k;
            /* the first byte of the column, whatever its rows' order */
            uint32_t* w = &vram[(((bp + (row + (x >> t->xsh)) * 32u) * 512u + off[x & xm]) & wrap) >> 3 & ~15u];
            if (bpp == 8) trx_column8(w, s + k, pitch, odd);
            else if (bpp == 4) trx_column4(w, s + k / 2u, pitch, odd);
            else trx_column32(w, s + k * 4u, pitch);
        }
        for (uint32_t j = 0; j < ch && k < rrw; ++j) { /* the pixels past the last whole column */
            const uint16_t* offj = t->off + (((y + j) & ym) << t->xsh); /* same page: ch divides its height */
            const uint8_t* sj = s + pitch * j;
            for (uint32_t i = k; i < rrw; ++i) {
                const uint32_t x = dx + i, nib = ((bp + (row + (x >> t->xsh)) * 32u) * 512u + offj[x & xm]) & wrap, sh = (nib & 7u) * 4u;
                uint32_t v;
                if (bpp == 32) memcpy(&v, sj + 4u * i, 4);
                else if (bpp == 8) v = sj[i];
                else v = (uint32_t)(sj[i >> 1] >> (4u * (i & 1u))) & 15u;
                vram[nib >> 3] = (vram[nib >> 3] & ~(t->mask << sh)) | (v << sh);
            }
        }
        used += pitch * ch;
        gs->trx_y += ch;
    }
    if (gs->trx_y >= rrh) gs->trx_active = 0;
    return used;
}
#endif

/* Writes whole pixels from d while the transfer is active; returns the
 * bytes used (a multiple of the pixel size; PSMT4: both nibbles of a byte,
 * the second one dropped if the transfer ends after the first, as in the
 * bit-stream path whose leftover bits trx_start clears). */
static size_t trx_fast(Ps2Gs* gs, const TrxTable* t, uint32_t bpp, const uint8_t* d, size_t n) {
    uint64_t b = gs->reg[PS2_GS_BITBLTBUF], pos = gs->reg[PS2_GS_TRXPOS], rr = gs->reg[PS2_GS_TRXREG];
    uint32_t rrw = bits(rr, 0, 12), rrh = bits(rr, 32, 12);
    uint32_t bp = bits(b, 32, 14), bwp = bits(b, 48, 6) >> t->half_bw, dx = bits(pos, 32, 11), dy = bits(pos, 48, 11);
    uint32_t xm = (1u << t->xsh) - 1u, ym = (1u << t->ysh) - 1u;
    uint32_t* vram = gs->vram;
    size_t used = 0;
    if (bpp != 4) { /* 32 and 8 bits: one pixel per 4 or 1 bytes, by runs inside one page of one row */
        const uint32_t step = bpp == 32 ? 4u : 1u, wrap = PS2_GS_VRAM_BYTES * 2u - 1u, mask = t->mask;
        while (gs->trx_active && used + step <= n) {
#ifdef TRX_COLUMNS
            if (!gs->trx_x) {
                const size_t c = trx_columns(gs, t, bpp, d + used, n - used, bp, bwp, dx, dy, rrw, rrh);
                used += c;
                if (c) continue;
            }
#endif
            uint32_t y = (dy + gs->trx_y) & 2047u, row = (y >> t->ysh) * bwp, yo = (y & ym) << t->xsh;
            uint32_t x = (dx + gs->trx_x) & 2047u;
            uint32_t run = (xm + 1u) - (x & xm);                     /* to the end of the page */
            if (run > rrw - gs->trx_x) run = rrw - gs->trx_x;        /* to the end of the row */
            if (run > (n - used) / step) run = (uint32_t)((n - used) / step);
            const uint32_t base = (bp + (row + (x >> t->xsh)) * 32u) * 512u;
            const uint16_t* off = t->off + yo;
            uint32_t xi = x & xm;
            if (bpp == 32) {
                for (uint32_t k = 0; k < run; ++k, used += 4) {
                    uint32_t v = (uint32_t)d[used] | (uint32_t)d[used + 1] << 8 | (uint32_t)d[used + 2] << 16 | (uint32_t)d[used + 3] << 24;
                    uint32_t nib = (base + off[xi + k]) & wrap;
                    vram[nib >> 3] = v; /* CT32: whole word, nibble offset a multiple of 8 */
                }
            } else {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                /* PSMT8: the pixel is one whole byte of local memory (nibble
                 * offset even): stored as a byte, without reading the word.
                 * Same bytes as the read-modify-write below (byte k of a
                 * word = bits 8k..8k+7 on little-endian hosts).
                 * FR : un pixel 8 bits = un octet entier de la mémoire locale,
                 * écrit directement (même résultat, sans relire le mot). */
                uint8_t* vb = (uint8_t*)vram;
                (void)mask;
                for (uint32_t k = 0; k < run; ++k, ++used) vb[((base + off[xi + k]) & wrap) >> 1] = d[used];
#else
                for (uint32_t k = 0; k < run; ++k, ++used) {
                    uint32_t nib = (base + off[xi + k]) & wrap, w = nib >> 3, sh = (nib & 7u) * 4u;
                    vram[w] = (vram[w] & ~(mask << sh)) | ((uint32_t)d[used] << sh);
                }
#endif
            }
            gs->trx_x += run;
            if (gs->trx_x >= rrw) {
                gs->trx_x = 0;
                if (++gs->trx_y >= rrh) gs->trx_active = 0;
            }
        }
        return used;
    }
    uint32_t per_byte = bpp == 4 ? 2u : 1u, step = bpp == 32 ? 4u : 1u;
    while (used + step <= n && gs->trx_active) {
#ifdef TRX_COLUMNS
        if (!gs->trx_x) {
            const size_t c = trx_columns(gs, t, bpp, d + used, n - used, bp, bwp, dx, dy, rrw, rrh);
            used += c;
            if (c) continue;
        }
#endif
        uint32_t v = bpp == 32 ? (uint32_t)d[used] | (uint32_t)d[used + 1] << 8 | (uint32_t)d[used + 2] << 16 | (uint32_t)d[used + 3] << 24
                               : d[used];
        used += step;
        for (uint32_t k = 0; k < per_byte && gs->trx_active; ++k) {
            uint32_t pix = bpp == 4 ? (v >> (4u * k)) & 15u : v;
            uint32_t y = (dy + gs->trx_y) & 2047u, row = (y >> t->ysh) * bwp, yo = (y & ym) << t->xsh;
            uint32_t x = (dx + gs->trx_x) & 2047u;
            uint32_t nib = ((bp + (row + (x >> t->xsh)) * 32u) * 512u + t->off[yo | (x & xm)]) & (PS2_GS_VRAM_BYTES * 2u - 1u);
            uint32_t w = nib >> 3, sh = (nib & 7u) * 4u;
            vram[w] = (vram[w] & ~(t->mask << sh)) | ((pix & t->mask) << sh);
            if (++gs->trx_x >= rrw) {
                gs->trx_x = 0;
                if (++gs->trx_y >= rrh) gs->trx_active = 0;
            }
        }
    }
    return used;
}

/* Host data is a little-endian bit stream: pixels of n bits are taken from
 * the low end (PSMT4: low nibble of each byte first, to confirm). */
/* returns the bytes taken (the transfer may end before n) */
static size_t trx_host_data(Ps2Gs* gs, const uint8_t* d, size_t n) {
    if (!gs->trx_active) {
        ++gs->unsupported[PS2_GSU_IMAGE_IDLE];
        return 0;
    }
    size_t taken = 0;
    uint32_t bpp = ps2_gs_psm_bits(bits(gs->reg[PS2_GS_BITBLTBUF], 56, 6));
    const TrxTable* t = gs->trx_nbits == 0 ? trx_table(bits(gs->reg[PS2_GS_BITBLTBUF], 56, 6)) : NULL;
    if (t) {
        size_t used = trx_fast(gs, t, bpp, d, n);
        d += used;
        n -= used;
        taken = used;
    }
    for (size_t i = 0; i < n && gs->trx_active; ++i, ++taken) {
        gs->trx_bits |= (uint64_t)d[i] << gs->trx_nbits;
        gs->trx_nbits += 8;
        while (gs->trx_nbits >= bpp && gs->trx_active) {
            trx_pixel(gs, (uint32_t)(gs->trx_bits & ((UINT64_C(1) << bpp) - 1)));
            gs->trx_bits >>= bpp;
            gs->trx_nbits -= bpp;
        }
    }
    return taken;
}

/* Blocks a host -> local transfer may write (DEC-059): whole page rows of
 * the destination, with the page geometry of locate (PSMT8: 128 x 64,
 * PSMT4: 128 x 128 and buffer width counted in 128-pixel pages; 16-bit
 * formats 64 x 64; 32/24-bit formats, Z and the 8H/4HL/4HH formats 64 x 32).
 * Every block when the rectangle leaves the buffer width or wraps at 2048
 * (conservative: the caller then flushes). */
static void trx_dest_blocks(const Ps2Gs* gs, uint32_t* lo, uint32_t* hi) {
    uint64_t b = gs->reg[PS2_GS_BITBLTBUF], pos = gs->reg[PS2_GS_TRXPOS], rr = gs->reg[PS2_GS_TRXREG];
    uint32_t psm = bits(b, 56, 6), dbp = bits(b, 32, 14), dbw = bits(b, 48, 6);
    uint32_t dx = bits(pos, 32, 11), dy = bits(pos, 48, 11), rrw = bits(rr, 0, 12), rrh = bits(rr, 32, 12);
    int t8 = psm == PS2_PSMT8, t4 = psm == PS2_PSMT4;
    uint32_t pw = (t8 || t4) ? 128u : 64u, ph = t4 ? 128u : (t8 || ps2_gs_psm_bits(psm) == 16) ? 64u : 32u;
    uint32_t per_row = (t8 || t4) ? dbw >> 1 : dbw;
    *lo = 0;
    *hi = PS2_GS_VRAM_WORDS / 64u;
    if (per_row == 0 || dx + rrw > per_row * pw || dy + rrh > 2048u) return;
    *lo = dbp + dy / ph * per_row * 32u;
    *hi = dbp + ((dy + rrh - 1u) / ph + 1u) * per_row * 32u;
}

/* DEC-094: blocks a local -> host or local -> local transfer may read, as
 * trx_dest_blocks for the source (SBP, SBW, SSAX, SSAY, SPSM). */
static void trx_src_blocks(const Ps2Gs* gs, uint32_t* lo, uint32_t* hi) {
    uint64_t b = gs->reg[PS2_GS_BITBLTBUF], pos = gs->reg[PS2_GS_TRXPOS], rr = gs->reg[PS2_GS_TRXREG];
    uint32_t psm = bits(b, 24, 6), sbp = bits(b, 0, 14), sbw = bits(b, 16, 6);
    uint32_t sx = bits(pos, 0, 11), sy = bits(pos, 16, 11), rrw = bits(rr, 0, 12), rrh = bits(rr, 32, 12);
    int t8 = psm == PS2_PSMT8, t4 = psm == PS2_PSMT4;
    uint32_t pw = (t8 || t4) ? 128u : 64u, ph = t4 ? 128u : (t8 || ps2_gs_psm_bits(psm) == 16) ? 64u : 32u;
    uint32_t per_row = (t8 || t4) ? sbw >> 1 : sbw;
    *lo = 0;
    *hi = PS2_GS_VRAM_WORDS / 64u;
    if (per_row == 0 || rrw == 0 || rrh == 0 || sx + rrw > per_row * pw || sy + rrh > 2048u) return;
    *lo = sbp + sy / ph * per_row * 32u;
    *hi = sbp + ((sy + rrh - 1u) / ph + 1u) * per_row * 32u;
}

/* DEC-160: the blocks (64 words) a host -> local transfer replaces whole:
 * a rectangle on whole blocks of its format (32 / 16-bit formats and Z:
 * 8 x 8 and 16 x 8 pixels, PSMT8 16 x 16, PSMT4 32 x 16; not 24-bit, not
 * 8H / 4HL / 4HH, which keep part of each word), inside the buffer width.
 * Returns their number (each block once), 0 when not on whole blocks or
 * more than cap. */
static uint32_t trx_full_blocks(const Ps2Gs* gs, uint32_t* out, uint32_t cap) {
    uint64_t b = gs->reg[PS2_GS_BITBLTBUF], pos = gs->reg[PS2_GS_TRXPOS], rr = gs->reg[PS2_GS_TRXREG];
    uint32_t psm = bits(b, 56, 6), dbp = bits(b, 32, 14), dbw = bits(b, 48, 6);
    uint32_t dx = bits(pos, 32, 11), dy = bits(pos, 48, 11), rrw = bits(rr, 0, 12), rrh = bits(rr, 32, 12);
    uint32_t bw_, bh_, pw;
    switch (psm) {
    case PS2_PSMCT32: case PS2_PSMZ32: bw_ = 8; bh_ = 8; pw = 64; break;
    case PS2_PSMCT16: case PS2_PSMCT16S: case PS2_PSMZ16: case PS2_PSMZ16S: bw_ = 16; bh_ = 8; pw = 64; break;
    case PS2_PSMT8: bw_ = 16; bh_ = 16; pw = 128; break;
    case PS2_PSMT4: bw_ = 32; bh_ = 16; pw = 128; break;
    default: return 0;
    }
    uint32_t per_row = (psm == PS2_PSMT8 || psm == PS2_PSMT4) ? dbw >> 1 : dbw;
    if (per_row == 0 || rrw == 0 || rrh == 0 || dx % bw_ || dy % bh_ || rrw % bw_ || rrh % bh_ || dx + rrw > per_row * pw || dy + rrh > 2048u)
        return 0;
    uint32_t n = (rrw / bw_) * (rrh / bh_);
    if (n > cap) return 0;
    uint32_t k = 0;
    for (uint32_t y = dy; y < dy + rrh; y += bh_)
        for (uint32_t x = dx; x < dx + rrw; x += bw_) out[k++] = ps2_gs_word(psm, dbp, dbw, x, y) >> 6;
    return k;
}

static void trx_start(Ps2Gs* gs, uint32_t xdir) {
    uint64_t b = gs->reg[PS2_GS_BITBLTBUF], pos = gs->reg[PS2_GS_TRXPOS], rr = gs->reg[PS2_GS_TRXREG];
    uint32_t rrw = bits(rr, 0, 12), rrh = bits(rr, 32, 12);
    gs->trx_active = 0;
    gs->trx_read = 0;
    gs->trx_x = gs->trx_y = 0;
    gs->trx_bits = 0;
    gs->trx_nbits = 0;
    gs->trx_peeked = 0;
    if (xdir == 3) return; /* transmission deactivated */
    if (xdir == 2 && gs->local_copy && bits(pos, 59, 2) == 0 && bits(b, 24, 6) == PS2_PSMCT32 && bits(b, 56, 6) == PS2_PSMCT32 && rrw &&
        rrh && bits(pos, 0, 11) + rrw <= 2048u && bits(pos, 16, 11) + rrh <= 2048u && bits(pos, 32, 11) + rrw <= 2048u &&
        bits(pos, 48, 11) + rrh <= 2048u) {
        /* DEC-160: the renderer copies on the GPU (its copies of the buffers) */
        Ps2GsCopy c = {bits(b, 0, 14),  bits(b, 16, 6),  bits(pos, 0, 11), bits(pos, 16, 11), bits(b, 32, 14),
                       bits(b, 48, 6),  bits(pos, 32, 11), bits(pos, 48, 11), rrw,           rrh};
        if (gs->local_copy(gs->user, &c)) {
            ++gs->gpu_copies;
            return;
        }
    }
    if (xdir == 1 && gs->read_rect && rrw && rrh && rrw * rrh <= 64u && bits(pos, 0, 11) + rrw <= 2048u && bits(pos, 16, 11) + rrh <= 2048u &&
        (bits(b, 24, 6) == PS2_PSMCT32 || bits(b, 24, 6) == PS2_PSMZ32) &&
        gs->read_rect(gs->user, bits(b, 24, 6), bits(b, 0, 14), bits(b, 16, 6), bits(pos, 0, 11), bits(pos, 16, 11), rrw, rrh, gs->trx_peek)) {
        gs->trx_peeked = 1; /* DEC-166: read on the GPU, local memory not brought up to date */
        gs->trx_read = 1;
        return;
    }
    int host_done = 0;
    if (xdir == 0 && gs->host_pages) {
        uint32_t plo, phi, full[4096];
        trx_dest_blocks(gs, &plo, &phi);
        const uint32_t nfull = trx_full_blocks(gs, full, 4096u);
        host_done = gs->host_pages(gs->user, plo, phi, nfull ? full : NULL, nfull);
    }
    if (gs->flush && !host_done) { /* drawn pixels must be in local memory first */
        uint32_t lo, hi;
        if (xdir == 0) trx_dest_blocks(gs, &lo, &hi);
        if (xdir != 0 && gs->flush_blocks) {
            /* DEC-094: pending primitives drawn, local memory up to date where
             * the transfer reads; the destination of a local copy goes back
             * to local memory through changed below, before it is written.
             * FR : seule la zone source doit être à jour en mémoire locale. */
            trx_src_blocks(gs, &lo, &hi);
            gs->flush_blocks(gs->user, lo, hi);
        } else if (xdir == 0 && gs->flush_blocks) {
            /* DEC-124: from the host, only the destination matters: pending
             * primitives drawn (they may write it or read it as a texture),
             * the GPU buffers over it back in local memory (changed below
             * then forgets them). The other buffers stay on the GPU: reading
             * them all back cost 20 GiB in 4 minutes of SLPS-25174.
             * FR : envoi depuis l'hote : seuls les tampons sous la destination
             * sont relus. */
            if (!gs->touches || gs->touches(gs->user, lo, hi)) gs->flush_blocks(gs->user, lo, hi);
        } else if (xdir != 0 || !gs->touches || gs->touches(gs->user, lo, hi))
            gs->flush(gs->user);
    }
    if (xdir == 2 && gs->copy_dest) {
        uint32_t lo, hi;
        trx_dest_blocks(gs, &lo, &hi);
        gs->copy_dest(gs->user, lo, hi);
    } else if (gs->changed && xdir != 1 && !host_done) {
        uint32_t lo = 0, hi = PS2_GS_VRAM_WORDS / 64u;
        if (xdir == 0) trx_dest_blocks(gs, &lo, &hi);
        gs->changed(gs->user, lo, hi);
    }
    uint32_t dpsm = bits(b, 56, 6), spsm = bits(b, 24, 6);
    if (xdir == 1) { /* local -> host: read by ps2_gs_trx_read (DEC-050) */
        if (!ps2_gs_psm_valid(spsm)) { ++gs->unsupported[PS2_GSU_PSM]; return; }
        if (bits(pos, 0, 11) + rrw > 2048u || bits(pos, 16, 11) + rrh > 2048u) ++gs->unsupported[PS2_GSU_TRX_RANGE];
        if (rrw == 0 || rrh == 0) return;
        gs->trx_read = 1;
        return;
    }
    if (!ps2_gs_psm_valid(dpsm) || (xdir == 2 && spsm != dpsm)) { ++gs->unsupported[PS2_GSU_PSM]; return; }
    if (bits(pos, 32, 11) + rrw > 2048u || bits(pos, 48, 11) + rrh > 2048u ||
        (xdir == 2 && (bits(pos, 0, 11) + rrw > 2048u || bits(pos, 16, 11) + rrh > 2048u)))
        ++gs->unsupported[PS2_GSU_TRX_RANGE]; /* coordinates wrap at 2048 below (to confirm) */
    if (rrw == 0 || rrh == 0) return;
    if (xdir == 0) { gs->trx_active = 1; return; }
    /* local -> local, executed at once. Only DIR = 0 (upper left first) is
     * defined here; other orders matter only for overlapping rectangles. */
    if (bits(pos, 59, 2) != 0) { ++gs->unsupported[PS2_GSU_TRX_DIR]; return; }
    uint32_t sbp = bits(b, 0, 14), sbw = bits(b, 16, 6), dbp = bits(b, 32, 14), dbw = bits(b, 48, 6);
    for (uint32_t y = 0; y < rrh; ++y)
        for (uint32_t x = 0; x < rrw; ++x)
            ps2_gs_write_pixel(gs->vram, dpsm, dbp, dbw, bits(pos, 32, 11) + x, bits(pos, 48, 11) + y,
                               ps2_gs_read_pixel(gs->vram, spsm, sbp, sbw, bits(pos, 0, 11) + x, bits(pos, 16, 11) + y));
}

size_t ps2_gs_trx_read(Ps2Gs* gs, uint8_t* out, size_t qwords) {
    if (!gs->trx_read) return 0;
    uint64_t b = gs->reg[PS2_GS_BITBLTBUF], pos = gs->reg[PS2_GS_TRXPOS], rr = gs->reg[PS2_GS_TRXREG];
    uint32_t spsm = bits(b, 24, 6), sbp = bits(b, 0, 14), sbw = bits(b, 16, 6);
    uint32_t sx = bits(pos, 0, 11), sy = bits(pos, 16, 11), rrw = bits(rr, 0, 12), rrh = bits(rr, 32, 12);
    uint32_t bpp = ps2_gs_psm_bits(spsm);
    size_t done = 0;
    /* little-endian bit stream across quadwords (24-bit pixels straddle them);
     * trx_bits/trx_nbits hold the bits not yet written */
    /* trx_read stays set until the last pixel's bits are written */
    while (done < qwords && gs->trx_read) {
        uint8_t* q = out + 16 * done;
        for (int i = 0; i < 16; ++i) {
            while (gs->trx_nbits < 8u && gs->trx_y < rrh) {
                /* coordinates wrap at 2048 and the value fits in bpp bits (ps2_gs_read_pixel) */
                uint64_t v = gs->trx_peeked ? gs->trx_peek[(gs->trx_y * rrw + gs->trx_x) & 63u] /* TRXREG may be written meanwhile */
                                            : ps2_gs_read_pixel(gs->vram, spsm, sbp, sbw, sx + gs->trx_x, sy + gs->trx_y);
                gs->trx_bits |= v << gs->trx_nbits;
                gs->trx_nbits += bpp;
                ++gs->trx_read_pixels;
                if (++gs->trx_x >= rrw) {
                    gs->trx_x = 0;
                    ++gs->trx_y;
                }
            }
            q[i] = (uint8_t)gs->trx_bits; /* past the last pixel: zero padding */
            gs->trx_bits >>= 8;
            gs->trx_nbits = gs->trx_nbits >= 8u ? gs->trx_nbits - 8u : 0u;
            if (gs->trx_y >= rrh && gs->trx_nbits == 0) gs->trx_read = 0;
        }
        ++done;
    }
    return done;
}

/* ---- CLUT ------------------------------------------------------------------
 * GS User's Manual, "CLUT buffer": loaded from local memory when TEX0 (or
 * TEX2) is written with an indexed PSM, according to CLD. Only the CSM1
 * storage mode is modelled. CSM1 arrangement (to confirm):
 *   PSMT8: 16x16 pixels; the entry for index i is at position p = i with
 *          bits 3 and 4 exchanged, (p & 15, p >> 4);
 *   PSMT4: 8x2 pixels, entry i at (i & 7, i >> 3);
 * read from CBP with a buffer width of 64 pixels (to confirm), in the CPSM
 * layout, and stored from entry CSA * 16 (CSA applied to PSMT8 too, to
 * confirm; games use CSA = 0 with PSMT8). */
static int psm_indexed(uint32_t psm) {
    return psm == PS2_PSMT8 || psm == PS2_PSMT8H || psm == PS2_PSMT4 || psm == PS2_PSMT4HL || psm == PS2_PSMT4HH;
}

static void clut_load(Ps2Gs* gs, uint64_t tex0) {
    uint32_t psm = bits(tex0, 20, 6), cbp = bits(tex0, 37, 14), cpsm = bits(tex0, 51, 4), csm = bits(tex0, 55, 1);
    uint32_t csa = bits(tex0, 56, 5), cld = bits(tex0, 61, 3);
    if (!psm_indexed(psm) || cld == 0) return;
    if (cld >= 6) { ++gs->unsupported[PS2_GSU_CLD]; return; }
    if ((cld == 4 && cbp == gs->cbp0) || (cld == 5 && cbp == gs->cbp1)) return;
    if (cld == 2 || cld == 4) gs->cbp0 = cbp;
    if (cld == 3 || cld == 5) gs->cbp1 = cbp;
    if (csm) { ++gs->unsupported[PS2_GSU_CSM2]; return; }
    uint32_t cfmt = cpsm == 0 ? PS2_PSMCT32 : cpsm == 2 ? PS2_PSMCT16 : cpsm == 0xa ? PS2_PSMCT16S : 0xffu;
    if (cfmt == 0xffu) { ++gs->unsupported[PS2_GSU_PSM]; return; }
    uint32_t n = (psm == PS2_PSMT8 || psm == PS2_PSMT8H) ? 256u : 16u;
    uint32_t xs[256], ys[256], lo = UINT32_MAX, hi = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t p = n == 256u ? ((i & 0xe7u) | (i & 0x08u) << 1 | (i & 0x10u) >> 1) : i;
        xs[i] = n == 256u ? p & 15u : p & 7u;
        ys[i] = n == 256u ? p >> 4 : p >> 3;
        uint32_t b = ps2_gs_word(cfmt, cbp, 1, xs[i], ys[i]) >> 6;
        lo = b < lo ? b : lo;
        hi = b + 1 > hi ? b + 1 : hi;
    }
    /* pending drawing may have written the CLUT source */
    if (gs->flush && (!gs->writes || gs->writes(gs->user, lo, hi))) {
        /* DEC-160: only the CLUT's blocks have to be in local memory */
        if (gs->flush_blocks) gs->flush_blocks(gs->user, lo, hi);
        else gs->flush(gs->user);
    }
    ++gs->clut_loads;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t v = ps2_gs_read_pixel(gs->vram, cfmt, cbp, 1, xs[i], ys[i]);
        if (cfmt == PS2_PSMCT32) {
            uint32_t e = (csa * 16u + i) & 255u; /* PSMCT32: CSA 0..15 (to confirm) */
            gs->clut[e] = (uint16_t)v;
            gs->clut[256u + e] = (uint16_t)(v >> 16);
        } else {
            gs->clut[(csa * 16u + i) & 511u] = (uint16_t)v;
        }
    }
}

uint32_t ps2_gs_clut_entry(const Ps2Gs* gs, uint64_t tex0, uint32_t index) {
    uint32_t cpsm = bits(tex0, 51, 4), csa = bits(tex0, 56, 5);
    if (cpsm == 0) {
        uint32_t e = (csa * 16u + index) & 255u;
        return (uint32_t)gs->clut[e] | (uint32_t)gs->clut[256u + e] << 16;
    }
    return gs->clut[(csa * 16u + index) & 511u];
}

/* ---- vertex queue ------------------------------------------------------ */
static uint64_t prim_source(const Ps2Gs* gs) {
    /* PRMODECONT.AC = 1: attributes from PRIM, else from PRMODE; the
     * primitive type always comes from PRIM. */
    uint64_t a = (gs->reg[PS2_GS_PRMODECONT] & 1) ? gs->reg[PS2_GS_PRIM] : gs->reg[PS2_GS_PRMODE];
    return (gs->reg[PS2_GS_PRIM] & 7) | (a & 0x7f8);
}

/* everything but the vertices of the primitives of this type kicked now */
static void prim_state(Ps2Gs* gs, uint32_t type, Ps2GsPrim* out) {
    uint64_t pr = prim_source(gs);
    uint64_t xyoffset;
    {
        unsigned ctx = (pr >> 9) & 1;
        xyoffset = gs->reg[PS2_GS_XYOFFSET_1 + ctx];
        if (!gs->keep_field_offset && (gs->priv[PS2_GSP_SMODE2 >> 4] & 3u) == 3u) xyoffset &= ~((uint64_t)1 << 35); /* DEC-084 */
        uint32_t fbp = (uint32_t)(gs->reg[PS2_GS_FRAME_1 + ctx] & 0x1ffu);
        gs->fb_half[fbp] = (uint8_t)(2u | ((xyoffset >> 35) & 1u));
    }
    if (!gs->prim) return;
    Ps2GsPrim p;
    memset(&p, 0, sizeof p);
    p.type = type;
    p.attr = (uint32_t)(pr & 0x7f8);
    p.state = gs->state;
    unsigned c2 = (pr >> 9) & 1; /* CTXT */
    p.frame = gs->reg[PS2_GS_FRAME_1 + c2];
    p.zbuf = gs->reg[PS2_GS_ZBUF_1 + c2];
    p.test = gs->reg[PS2_GS_TEST_1 + c2];
    p.alpha = gs->reg[PS2_GS_ALPHA_1 + c2];
    p.tex0 = gs->reg[PS2_GS_TEX0_1 + c2];
    p.tex1 = gs->reg[PS2_GS_TEX1_1 + c2];
    p.clamp = gs->reg[PS2_GS_CLAMP_1 + c2];
    p.scissor = gs->reg[PS2_GS_SCISSOR_1 + c2];
    p.xyoffset = xyoffset;
    p.fba = gs->reg[PS2_GS_FBA_1 + c2];
    p.texa = gs->reg[PS2_GS_TEXA];
    p.fogcol = gs->reg[PS2_GS_FOGCOL];
    p.dthe = gs->reg[PS2_GS_DTHE];
    p.colclamp = gs->reg[PS2_GS_COLCLAMP];
    p.pabe = gs->reg[PS2_GS_PABE];
    p.texclut = gs->reg[PS2_GS_TEXCLUT];
    p.dimx = gs->reg[PS2_GS_DIMX];
    *out = p;
}

static void emit(Ps2Gs* gs, uint32_t type, const Ps2GsVertex* v, uint32_t n) {
    ++gs->prims;
    Ps2GsPrim p;
    prim_state(gs, type, &p);
    if (!gs->prim) return;
    p.nverts = n;
    for (uint32_t i = 0; i < n; ++i) p.v[i] = v[i];
    gs->prim(gs->user, &p);
}

/* Adds a vertex; kick != 0 for XYZ2/XYZF2 (drawing), 0 for XYZ3/XYZF3. */
static void vertex(Ps2Gs* gs, uint32_t x, uint32_t y, uint32_t z, int kick) {
    Ps2GsVertex v = gs->cur;
    v.x = x;
    v.y = y;
    v.z = z;
    Ps2GsVertex* q = gs->queue;
    uint32_t type = (uint32_t)(gs->reg[PS2_GS_PRIM] & 7);
    if (type == 7) { ++gs->unsupported[PS2_GSU_PRIM7]; return; }
    q[gs->queued++] = v;
    switch (type) {
    case 0: /* point */
        if (kick) emit(gs, 0, q, 1);
        gs->queued = 0;
        break;
    case 1: /* line */
    case 6: /* sprite */
        if (gs->queued == 2) {
            if (kick) emit(gs, type, q, 2);
            gs->queued = 0;
        }
        break;
    case 2: /* line strip */
        if (gs->queued == 2) {
            if (kick) emit(gs, 1, q, 2);
            q[0] = q[1];
            gs->queued = 1;
        }
        break;
    case 3: /* triangle */
        if (gs->queued == 3) {
            if (kick) emit(gs, 3, q, 3);
            gs->queued = 0;
        }
        break;
    case 4: /* triangle strip: each new vertex with the previous two */
        if (gs->queued == 3) {
            if (kick) emit(gs, 3, q, 3);
            q[0] = q[1];
            q[1] = q[2];
            gs->queued = 2;
        }
        break;
    case 5: /* triangle fan: first vertex kept */
        if (gs->queued == 3) {
            if (kick) emit(gs, 3, q, 3);
            q[1] = q[2];
            gs->queued = 2;
        }
        break;
    }
}

/* ---- general registers -------------------------------------------------- */
static int reg_defined(uint32_t a) {
    if (a <= 0x0d) return a != 0x0b;
    if (a >= 0x14 && a <= 0x1c) return 1;
    switch (a) {
    case 0x22: case 0x34: case 0x35: case 0x36: case 0x37: case 0x3b: case 0x3d: case 0x3f:
        return 1;
    default:
        return (a >= 0x40 && a <= 0x54) || (a >= 0x60 && a <= 0x62);
    }
}

void ps2_gs_write(Ps2Gs* gs, uint32_t addr, uint64_t v) {
    if (addr >= PS2_GS_REG_COUNT || !reg_defined(addr)) { ++gs->unsupported[PS2_GSU_REG]; return; }
    ++gs->reg_writes;
    if (addr > PS2_GS_XYZ2 && addr != PS2_GS_FOG && addr != PS2_GS_XYZF3 && addr != PS2_GS_XYZ3) ++gs->state; /* DEC-185 */
    else if (addr == PS2_GS_PRIM && gs->reg[addr] != v) ++gs->state;
    gs->reg[addr] = v;
    switch (addr) {
    case PS2_GS_PRIM:
        gs->queued = 0; /* a PRIM write starts a new vertex sequence */
        break;
    case PS2_GS_RGBAQ:
        gs->cur.rgbaq_lo = (uint32_t)v;
        gs->cur.q = (uint32_t)(v >> 32);
        break;
    case PS2_GS_ST:
        gs->cur.s = (uint32_t)v;
        gs->cur.t = (uint32_t)(v >> 32);
        break;
    case PS2_GS_UV:
        gs->cur.uv = (uint32_t)v & 0x3fff3fffu;
        break;
    case PS2_GS_FOG:
        gs->cur.f = bits(v, 56, 8);
        break;
    case PS2_GS_XYZF2:
    case PS2_GS_XYZF3:
        gs->cur.f = bits(v, 56, 8);
        vertex(gs, bits(v, 0, 16), bits(v, 16, 16), bits(v, 32, 24), addr == PS2_GS_XYZF2);
        break;
    case PS2_GS_XYZ2:
    case PS2_GS_XYZ3:
        vertex(gs, bits(v, 0, 16), bits(v, 16, 16), (uint32_t)(v >> 32), addr == PS2_GS_XYZ2);
        break;
    case PS2_GS_TEX0_1:
    case PS2_GS_TEX0_2:
        clut_load(gs, v);
        break;
    case PS2_GS_TEX2_1:
    case PS2_GS_TEX2_2: {
        /* TEX2 changes the PSM and CLUT fields of TEX0 of its context */
        const uint64_t m = (UINT64_C(0x3f) << 20) | ~((UINT64_C(1) << 37) - 1);
        uint32_t t0 = addr == PS2_GS_TEX2_1 ? PS2_GS_TEX0_1 : PS2_GS_TEX0_2;
        gs->reg[t0] = (gs->reg[t0] & ~m) | (v & m);
        clut_load(gs, gs->reg[t0]);
        break;
    }
    case PS2_GS_TRXDIR:
        trx_start(gs, bits(v, 0, 2));
        break;
    case PS2_GS_HWREG: {
        uint8_t d[8];
        for (int i = 0; i < 8; ++i) d[i] = (uint8_t)(v >> (8 * i));
        trx_host_data(gs, d, 8);
        break;
    }
    case PS2_GS_SIGNAL: {
        uint64_t* id = &gs->priv[PS2_GSP_SIGLBLID >> 4];
        uint32_t mask = (uint32_t)(v >> 32);
        *id = (*id & ~(uint64_t)mask) | ((uint64_t)(uint32_t)v & mask);
        gs->csr_events |= 1u;
        break;
    }
    case PS2_GS_FINISH:
        gs->csr_events |= 2u;
        break;
    case PS2_GS_LABEL: {
        uint64_t* id = &gs->priv[PS2_GSP_SIGLBLID >> 4];
        uint64_t mask = (v >> 32) << 32;
        *id = (*id & ~mask) | ((v << 32) & mask);
        break;
    }
    default:
        break;
    }
}

/* ---- GIF stream ---------------------------------------------------------- */
static uint64_t rd64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

/* PACKED register descriptor -> register write (GS User's Manual, PACKED). */
static void packed(Ps2Gs* gs, uint32_t desc, uint64_t lo, uint64_t hi) {
    switch (desc) {
    case 0x0: ps2_gs_write(gs, PS2_GS_PRIM, lo & 0x7ff); break;
    case 0x1: /* RGBAQ: Q comes from the last PACKED ST */
        ps2_gs_write(gs, PS2_GS_RGBAQ, (uint64_t)(bits(lo, 0, 8) | bits(lo, 32, 8) << 8 | bits(hi, 0, 8) << 16 |
                                                  bits(hi, 32, 8) << 24) | (uint64_t)gs->packed_q << 32);
        break;
    case 0x2:
        gs->packed_q = (uint32_t)hi;
        ps2_gs_write(gs, PS2_GS_ST, lo);
        break;
    case 0x3: ps2_gs_write(gs, PS2_GS_UV, (uint64_t)(bits(lo, 0, 14) | bits(lo, 32, 14) << 16)); break;
    case 0x4:
    case 0xc: { /* XYZF2 / XYZF3; ADC (bit 111) selects the no-kick form */
        uint32_t a = (desc == 0xc || bits(hi, 47, 1)) ? PS2_GS_XYZF3 : PS2_GS_XYZF2;
        ps2_gs_write(gs, a, (uint64_t)bits(lo, 0, 16) | (uint64_t)bits(lo, 32, 16) << 16 |
                                (uint64_t)bits(hi, 4, 24) << 32 | (uint64_t)bits(hi, 36, 8) << 56);
        break;
    }
    case 0x5:
    case 0xd: {
        uint32_t a = (desc == 0xd || bits(hi, 47, 1)) ? PS2_GS_XYZ3 : PS2_GS_XYZ2;
        ps2_gs_write(gs, a, (uint64_t)bits(lo, 0, 16) | (uint64_t)bits(lo, 32, 16) << 16 | (uint64_t)(uint32_t)hi << 32);
        break;
    }
    case 0x6: case 0x7: case 0x8: case 0x9:
        ps2_gs_write(gs, desc, lo);
        break;
    case 0xa: ps2_gs_write(gs, PS2_GS_FOG, (uint64_t)bits(hi, 36, 8) << 56); break;
    case 0xe: ps2_gs_write(gs, (uint32_t)(hi & 0xff), lo); break; /* A+D */
    case 0xf: break;                                             /* NOP */
    default: ++gs->unsupported[PS2_GSU_REG]; break;              /* 0xb reserved */
    }
}

#if defined(_MSC_VER) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define GS_MODELS 1
/* DEC-185: the vertices of a model (PACKED [ST] RGBAQ XYZF2 / XYZ2, triangles,
 * strips or fans), as the drawing programs send them: straight to the
 * renderer, without a register write for each quadword. Same primitives and
 * same registers afterwards as packed() on each. Returns the vertices taken
 * (0: another kind of packet).
 * FR : sommets d'un modele donnes directement au rendu, sans passer par
 * les registres un a un ; memes primitives, memes registres a la fin. */
static uint32_t model_vertices(Ps2Gs* gs, const uint8_t* q, size_t n) {
    const uint32_t nreg = gs->tag_nreg, type = (uint32_t)(gs->reg[PS2_GS_PRIM] & 7);
    const uint32_t regs = (uint32_t)gs->tag_regs & (nreg == 3 ? 0xfffu : 0xffu);
    if (type < 3 || type > 5) return 0;
    if (!(nreg == 3 && (regs == 0x412u || regs == 0x512u)) && !(nreg == 2 && (regs == 0x41u || regs == 0x51u))) return 0;
    const int st = nreg == 3, fog = (regs >> (4u * (nreg - 1u))) == 4u;
    size_t k = n / nreg;
    if (k > gs->loops_left) k = gs->loops_left;
    if (!k) return 0;
    Ps2GsPrim p;
    int ready = 0;
    Ps2GsVertex* const vq = gs->queue;
    Ps2GsVertex c = gs->cur;
    uint64_t last[2] = {0, 0};
    int kicked[2] = {0, 0};
    for (size_t i = 0; i < k; ++i) {
        uint32_t w[4];
        if (st) {
            memcpy(w, q, 16);
            q += 16;
            c.s = w[0];
            c.t = w[1];
            gs->packed_q = w[2];
        }
        memcpy(w, q, 16);
        q += 16;
        c.rgbaq_lo = (w[0] & 255u) | (w[1] & 255u) << 8 | (w[2] & 255u) << 16 | (w[3] & 255u) << 24;
        c.q = gs->packed_q;
        memcpy(w, q, 16);
        q += 16;
        const int adc = (int)(w[3] >> 15 & 1u);
        c.x = w[0] & 0xffffu;
        c.y = w[1] & 0xffffu;
        if (fog) {
            c.z = w[2] >> 4 & 0xffffffu;
            c.f = w[3] >> 4 & 0xffu;
        } else c.z = w[2];
        last[adc] = (uint64_t)(c.x | c.y << 16) | (uint64_t)c.z << 32 | (fog ? (uint64_t)c.f << 56 : 0u);
        kicked[adc] = 1;
        vq[gs->queued++] = c;
        if (gs->queued < 3) continue;
        if (!adc) {
            ++gs->prims;
            if (!ready) {
                prim_state(gs, 3, &p);
                p.nverts = 3;
                ready = 1;
            }
            if (gs->prim) {
                p.v[0] = vq[0];
                p.v[1] = vq[1];
                p.v[2] = vq[2];
                gs->prim(gs->user, &p);
            }
        }
        if (type == 3) gs->queued = 0;
        else {
            if (type == 4) vq[0] = vq[1];
            vq[1] = vq[2];
            gs->queued = 2;
        }
    }
    /* the registers as the last vertex leaves them (x, y, z of gs->cur are not kept) */
    gs->cur.s = c.s;
    gs->cur.t = c.t;
    gs->cur.rgbaq_lo = c.rgbaq_lo;
    gs->cur.q = c.q;
    gs->cur.f = c.f;
    if (st) gs->reg[PS2_GS_ST] = (uint64_t)c.s | (uint64_t)c.t << 32;
    gs->reg[PS2_GS_RGBAQ] = (uint64_t)c.rgbaq_lo | (uint64_t)c.q << 32;
    if (kicked[0]) gs->reg[fog ? PS2_GS_XYZF2 : PS2_GS_XYZ2] = last[0];
    if (kicked[1]) gs->reg[fog ? PS2_GS_XYZF3 : PS2_GS_XYZ3] = last[1];
    gs->reg_writes += (uint64_t)k * nreg;
    return (uint32_t)k;
}
#endif

int ps2_gs_gif_idle(const Ps2Gs* gs) { return !gs->tag_active; }

size_t ps2_gs_gif(Ps2Gs* gs, const uint8_t* qw, size_t n) {
    size_t i = 0;
    while (i < n) {
        const uint8_t* q = qw + 16 * i;
        uint64_t lo = rd64(q), hi = rd64(q + 8);
        ++i;
        if (!gs->tag_active) {
            uint32_t nloop = bits(lo, 0, 15);
            gs->tag_eop = (int)bits(lo, 15, 1);
            gs->tag_flg = bits(lo, 58, 2);
            gs->tag_nreg = bits(lo, 60, 4) ? bits(lo, 60, 4) : 16u;
            gs->tag_regs = hi;
            gs->reg_index = 0;
            /* PRE: the PRIM field is written to PRIM (PACKED mode, to confirm) */
            if (gs->tag_flg == 0 && bits(lo, 46, 1)) ps2_gs_write(gs, PS2_GS_PRIM, bits(lo, 47, 11));
            if (gs->tag_flg == 3) gs->tag_flg = 2; /* "disabled" behaves as IMAGE */
            gs->loops_left = nloop;
            gs->regs_left = nloop * gs->tag_nreg;
            gs->tag_active = nloop != 0;
            if (!gs->tag_active && gs->tag_eop) { ++gs->packets; return i; }
            continue;
        }
#ifdef GS_MODELS
        if (gs->tag_flg == 0 && gs->reg_index == 0) {
            const uint32_t k = model_vertices(gs, q, n - (i - 1));
            if (k) {
                i += (size_t)k * gs->tag_nreg - 1;
                gs->loops_left -= k;
                if (gs->loops_left) continue;
                gs->tag_active = 0;
                if (gs->tag_eop) { ++gs->packets; return i; }
                continue;
            }
        }
#endif
        if (gs->tag_flg == 0) { /* PACKED: one register per quadword */
            packed(gs, (uint32_t)(gs->tag_regs >> (4 * gs->reg_index)) & 15u, lo, hi);
            if (++gs->reg_index == gs->tag_nreg) {
                gs->reg_index = 0;
                --gs->loops_left;
            }
            if (gs->loops_left == 0) gs->tag_active = 0;
        } else if (gs->tag_flg == 1) { /* REGLIST: two 64-bit registers per quadword */
            uint64_t half[2] = {lo, hi};
            for (int h = 0; h < 2 && gs->regs_left; ++h) {
                uint32_t desc = (uint32_t)(gs->tag_regs >> (4 * gs->reg_index)) & 15u;
                if (desc <= 0xd && desc != 0xb) ps2_gs_write(gs, desc, half[h]);
                else if (desc != 0xf) ++gs->unsupported[PS2_GSU_REG]; /* A+D / reserved: no output */
                gs->reg_index = (gs->reg_index + 1) % gs->tag_nreg;
                --gs->regs_left;
            }
            if (gs->regs_left == 0) gs->tag_active = 0; /* odd count: the last half is padding */
        } else { /* IMAGE: every quadword of the packet held here at once
                  * (DEC-086: one call per quadword cost a quarter of the GS
                  * thread's time) */
            size_t k = n - (i - 1);
            if (k > gs->loops_left) k = gs->loops_left;
            gs->image_qwords += k;
            /* quadwords after the end of the transfer: one IMAGE_IDLE each,
             * as when they came one by one */
            size_t took = gs->trx_active ? trx_host_data(gs, q, 16 * k) : 0;
            gs->unsupported[PS2_GSU_IMAGE_IDLE] += k - (took + 15u) / 16u;
            i += k - 1;
            gs->loops_left -= (uint32_t)k;
            if (gs->loops_left == 0) gs->tag_active = 0;
        }
        if (!gs->tag_active && gs->tag_eop) { ++gs->packets; return i; }
    }
    return i;
}

size_t ps2_gif_scan(Ps2GifScan* s, const uint8_t* qw, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint64_t lo = rd64(qw + 16 * i), hi = rd64(qw + 16 * i + 8);
        ++i;
        if (!s->active) {
            uint32_t nloop = bits(lo, 0, 15);
            s->eop = (int)bits(lo, 15, 1);
            s->flg = bits(lo, 58, 2);
            s->nreg = bits(lo, 60, 4) ? bits(lo, 60, 4) : 16u;
            s->reg_index = 0;
            s->regs = hi;
            if (s->flg == 3) s->flg = 2;
            s->loops_left = nloop;
            s->regs_left = nloop * s->nreg;
            s->active = nloop != 0;
            if (!s->active && s->eop) return i;
            continue;
        }
        if (s->flg == 0) {
            if (((s->regs >> (4 * s->reg_index)) & 15u) == 0xe) { /* A+D (ps2_gs_write) */
                uint32_t a = (uint32_t)(hi & 0xff);
                if (a == PS2_GS_SIGNAL) s->events |= 1u;
                else if (a == PS2_GS_FINISH) s->events |= 2u;
            }
            if (++s->reg_index == s->nreg) {
                s->reg_index = 0;
                --s->loops_left;
            }
            if (s->loops_left == 0) s->active = 0;
        } else if (s->flg == 1) {
            s->regs_left = s->regs_left >= 2 ? s->regs_left - 2 : 0;
            if (s->regs_left == 0) s->active = 0;
        } else {
            if (--s->loops_left == 0) s->active = 0;
        }
        if (!s->active && s->eop) return i;
    }
    return i;
}

/* ---- privileged registers ------------------------------------------------ */
int ps2_gs_priv_valid(uint32_t off) {
    if (off & 15) return 0;
    if (off <= PS2_GSP_BGCOLOR) return 1;
    return off == PS2_GSP_CSR || off == PS2_GSP_IMR || off == PS2_GSP_BUSDIR || off == PS2_GSP_SIGLBLID;
}

void ps2_gs_csr_stream(Ps2Gs* gs, uint64_t v) {
    gs->csr_events &= ~((uint32_t)v & 0x1fu); /* writing 1 clears an event */
    if (v & 0x200u) {                          /* RESET: GIF stream and transfer state (to confirm) */
        gs->tag_active = 0;
        gs->trx_active = 0;
        gs->trx_read = 0;
        gs->trx_nbits = 0;
        gs->trx_bits = 0;
        gs->queued = 0;
    }
}

void ps2_gs_priv_write(Ps2Gs* gs, uint32_t off, uint64_t v) {
    if (!ps2_gs_priv_valid(off)) return;
    if (off == PS2_GSP_CSR) {
        gs->csr_sys &= ~((uint32_t)v & 0x1fu);
        ps2_gs_csr_stream(gs, v);
        return;
    }
    gs->priv[off >> 4] = v;
    ++gs->state; /* (SMODE2 changes the offset of the primitives) */
}

uint64_t ps2_gs_csr_value(uint32_t events, uint32_t sys, uint32_t field) {
    return events | sys | (field & 1u) << 13 | 0x4000u; /* FIFO empty; REV/ID 0 (to confirm) */
}

uint64_t ps2_gs_priv_read(const Ps2Gs* gs, uint32_t off) {
    if (!ps2_gs_priv_valid(off)) return 0;
    if (off == PS2_GSP_CSR) return ps2_gs_csr_value(gs->csr_events, gs->csr_sys, gs->csr_field);
    return gs->priv[off >> 4];
}

/* ---- PCRTC read-out -------------------------------------------------------- */
int ps2_gs_display(Ps2Gs* gs, uint8_t* rgba, size_t max_pixels, uint32_t* width, uint32_t* height) {
    return ps2_gs_display_field(gs, rgba, max_pixels, width, height, gs->csr_field);
}

static int display_field(Ps2Gs* gs, uint8_t* rgba, size_t max_pixels, uint32_t* width, uint32_t* height, uint32_t field, int* done) {
    uint64_t pmode = gs->priv[PS2_GSP_PMODE >> 4];
    int en1 = (int)(pmode & 1), en2 = (int)((pmode >> 1) & 1);
    *width = *height = 0;
    if (!en1 && !en2) {
        if (gs->flush) gs->flush(gs->user);
        return 0;
    }
    if (en1 && en2) ++gs->unsupported[PS2_GSU_MERGE];
    uint64_t fb = gs->priv[(en1 ? PS2_GSP_DISPFB1 : PS2_GSP_DISPFB2) >> 4];
    uint64_t dp = gs->priv[(en1 ? PS2_GSP_DISPLAY1 : PS2_GSP_DISPLAY2) >> 4];
    uint32_t psm = bits(fb, 15, 5);
    int is16 = psm == PS2_PSMCT16 || psm == PS2_PSMCT16S;
    uint32_t w = (bits(dp, 32, 12) + 1) / (bits(dp, 23, 4) + 1), h = (bits(dp, 44, 11) + 1) / (bits(dp, 27, 2) + 1);
    uint32_t bp = bits(fb, 0, 9) * 32u, bw = bits(fb, 9, 6), dbx = bits(fb, 32, 11), dby = bits(fb, 43, 11);
    uint64_t smode2 = gs->priv[PS2_GSP_SMODE2 >> 4];
    int halve = (smode2 & 3u) == 3u;
    /* even field: one line lower (DEC-057). DEC-070: the field the picture
     * was drawn for decides, not the field being shown: the game draws the
     * even field's picture half a line lower (OFY + 8, measured: 20 000
     * pictures out of 20 003), and a picture shown for two fields (the game
     * late) must not move by a line between them */
    uint32_t drawn = gs->fb_half[(bp / 32u) & 0x1ffu];
    /* DEC-084: by default both fields are drawn alike (OFY bit 3 dropped)
     * and shown at the same height, whether drawn or written by transfers */
    uint32_t low = !halve || !gs->keep_field_offset ? 0u : (drawn & 2u) ? (drawn & 1u) : (~field & 1u);
    /* DEC-125: the renderer gives the picture first, straight from its own
     * copy of the buffer when it has one (then local memory is not updated
     * for it, nor read back here); it draws what is pending itself.
     * FR : l'image vient d'abord du rendu, sans passer par la memoire locale. */
    if (gs->picture && (psm == PS2_PSMCT32 || psm == PS2_PSMCT24)) {
        Ps2GsPicture pic = {psm, bp / 32u, bw, dbx, dby, w, h, halve, low};
        if (gs->picture(gs->user, &pic, rgba, max_pixels, width, height)) { *done = 1; return 1; } /* with its panels */
        *width = *height = 0;
    }
    {
        /* DEC-094: only the blocks of the shown buffer have to be in local
         * memory (PSMCT32/24 pages of 64 x 32: whole page rows, all of
         * memory when the picture leaves the buffer width or wraps).
         * FR : seule la zone du tampon affiché doit être à jour en mémoire
         * locale (le tampon de profondeur reste sur la carte graphique). */
        uint64_t f = gs->priv[(en1 ? PS2_GSP_DISPFB1 : PS2_GSP_DISPFB2) >> 4];
        uint64_t q = gs->priv[(en1 ? PS2_GSP_DISPLAY1 : PS2_GSP_DISPLAY2) >> 4];
        uint32_t fpsm = bits(f, 15, 5), fbp = bits(f, 0, 9) * 32u, fbw = bits(f, 9, 6), fx = bits(f, 32, 11), fy = bits(f, 43, 11);
        uint32_t fw = (bits(q, 32, 12) + 1) / (bits(q, 23, 4) + 1), fh = (bits(q, 44, 11) + 1) / (bits(q, 27, 2) + 1);
        if ((gs->priv[PS2_GSP_SMODE2 >> 4] & 3u) == 3u) fh = (fh + 1u) / 2u; /* halve: buffer lines 0..(h - 1) / 2 */
        if (gs->flush_blocks && (fpsm == PS2_PSMCT32 || fpsm == PS2_PSMCT24) && fbw && fh && fx + fw <= fbw * 64u && fy + fh <= 2048u)
            gs->flush_blocks(gs->user, fbp + fy / 32u * fbw * 32u, fbp + ((fy + fh - 1u) / 32u + 1u) * fbw * 32u);
        else if (gs->flush)
            gs->flush(gs->user);
    }
    if (psm != PS2_PSMCT32 && psm != PS2_PSMCT24 && !is16) { ++gs->unsupported[PS2_GSU_PSM]; return 0; }
    *width = w;
    *height = h;
    if (!rgba) return 1;
    if ((size_t)w * h > max_pixels) return 0;
    /* Interlaced with FFMD = 1 (SMODE2 = 3): DH counts the lines of both
     * fields, but each field reads the same framebuffer lines, so the buffer
     * holds half of them and each line is shown twice (once per field). The
     * game's own setup shows it (SLPS-25174: DH 447, drawing scissor 0-223,
     * second buffer 0x46 pages = 640 x 224 x 4 bytes further). The even field
     * (CSR FIELD = 0) sits one picture line lower on the screen (DEC-057):
     * picture line y shows field line (y - 1) / 2 there, the top line
     * repeating field line 0; the odd field shows line y / 2.
     * With FFMD = 0 the fields read alternate lines of a full-height buffer:
     * read as is. */
    if (!is16) {
        /* DEC-094: PSMCT32 / PSMCT24 through the page table of the transfers
         * (same addresses as locate, see trx_table), and a buffer line shown
         * twice (halve) copied from the line above instead of read again.
         * FR : lecture rapide de l'image affichée (32 / 24 bits) par la table
         * d'adresses d'une page ; une ligne affichée deux fois est recopiée. */
        const TrxTable* t = trx_table(PS2_PSMCT32);
        const uint32_t wrap = PS2_GS_VRAM_BYTES * 2u - 1u, mask = psm == PS2_PSMCT24 ? 0xffffffu : 0xffffffffu;
        uint32_t prev = UINT32_MAX;
        for (uint32_t y = 0; y < h; ++y) {
            uint32_t row = halve ? (y < low ? 0 : (y - low) / 2) : y;
            uint8_t* o = rgba + 4 * (size_t)y * w;
            if (row == prev) { memcpy(o, o - 4 * (size_t)w, 4 * (size_t)w); continue; }
            prev = row;
            uint32_t yy = (dby + row) & 2047u;
            const uint16_t* off = t->off + ((yy & 31u) << 6);
            uint32_t page_row = (yy >> 5) * bw;
            for (uint32_t x = 0; x < w; ++x, o += 4) {
                uint32_t xx = (dbx + x) & 2047u;
                uint32_t nib = ((bp + (page_row + (xx >> 6)) * 32u) * 512u + off[xx & 63u]) & wrap;
                uint32_t p = gs->vram[nib >> 3] & mask;
                o[0] = (uint8_t)p;
                o[1] = (uint8_t)(p >> 8);
                o[2] = (uint8_t)(p >> 16);
                o[3] = 255;
            }
        }
        return 1;
    }
    for (uint32_t y = 0; y < h; ++y) {
        uint32_t row = halve ? (y < low ? 0 : (y - low) / 2) : y;
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t p = ps2_gs_read_pixel(gs->vram, psm, bp, bw, dbx + x, dby + row);
            /* 16-bit: 5 bits per channel shifted left by 3 (low bits zero, to confirm) */
            if (is16) p = (p & 0x1fu) << 3 | (p >> 5 & 0x1fu) << 11 | (p >> 10 & 0x1fu) << 19;
            uint8_t* o = rgba + 4 * ((size_t)y * w + x);
            o[0] = (uint8_t)p;
            o[1] = (uint8_t)(p >> 8);
            o[2] = (uint8_t)(p >> 16);
            o[3] = 255;
        }
    }
    return 1;
}

int ps2_gs_display_field(Ps2Gs* gs, uint8_t* rgba, size_t max_pixels, uint32_t* width, uint32_t* height, uint32_t field) {
    int done = 0;
    if (!display_field(gs, rgba, max_pixels, width, height, field, &done)) return 0;
    /* DEC-199: the panels over a picture read from local memory */
    for (int i = 0; rgba && gs->overlay && !done && i < PS2_GS_OVERLAYS; ++i) {
        const uint32_t* px;
        uint32_t stride, r[4];
        if (!gs->overlay(gs->overlay_user, i, *width, *height, &px, &stride, r)) continue;
        for (uint32_t y = 0; y < r[3]; ++y)
            for (uint32_t x = 0; x < r[2]; ++x) {
                const uint32_t p = px[(size_t)y * stride + x];
                uint8_t* o = rgba + 4 * ((size_t)(r[1] + y) * *width + r[0] + x);
                o[0] = (uint8_t)p;
                o[1] = (uint8_t)(p >> 8);
                o[2] = (uint8_t)(p >> 16);
            }
    }
    return 1;
}
