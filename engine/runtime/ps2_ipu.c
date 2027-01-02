/* FR : Décodeur vidéo (IPU) : commandes MPEG exécutées nativement en C. */
/* See ps2_ipu.h. */
#include "runtime/ps2_ipu.h"

#include "runtime/ps2_hw.h"

#include <string.h>

#define CTRL_ECD (1u << 14)
#define CTRL_SCD (1u << 15)
#define CTRL_CBP 0x3f00u
#define CTRL_MODE 0x07f30000u /* IDP, AS, IVF, QST, MP1, PCT */
#define CTRL_IVF (1u << 21)
#define CTRL_AS (1u << 20)
#define CTRL_QST (1u << 22)
#define CTRL_MP1 (1u << 23)
#define CTRL_RST (1u << 30)
#define BUSY 0x80000000u
#define CHCR_STR 0x100u
#define CHCR_TIE 0x80u
#define INTC_IPU 8

enum { MB_INTRA = 1, MB_PATTERN = 2, MB_BACKWARD = 4, MB_FORWARD = 8, MB_QUANT = 16 };

/* ---- code tables (ISO/IEC 11172-2 annex B, 13818-2 annex B) ------------- */
typedef struct Vlc { uint16_t bits; uint8_t len; int8_t val; } Vlc;
/* macroblock address increment (B.1); 34 = stuffing, 35 = escape, as the IPU returns them */
static const Vlc vlc_mbai[] = {
    {1, 1, 1}, {3, 3, 2}, {2, 3, 3}, {3, 4, 4}, {2, 4, 5}, {3, 5, 6}, {2, 5, 7}, {7, 7, 8}, {6, 7, 9},
    {11, 8, 10}, {10, 8, 11}, {9, 8, 12}, {8, 8, 13}, {7, 8, 14}, {6, 8, 15}, {23, 10, 16}, {22, 10, 17},
    {21, 10, 18}, {20, 10, 19}, {19, 10, 20}, {18, 10, 21}, {35, 11, 22}, {34, 11, 23}, {33, 11, 24},
    {32, 11, 25}, {31, 11, 26}, {30, 11, 27}, {29, 11, 28}, {28, 11, 29}, {27, 11, 30}, {26, 11, 31},
    {25, 11, 32}, {24, 11, 33}, {15, 11, 34}, {8, 11, 35}, {0, 0, 0}};
/* macroblock type (B.2 to B.4, D pictures) */
static const Vlc vlc_type_i[] = {{1, 1, 0x01}, {1, 2, 0x11}, {0, 0, 0}};
static const Vlc vlc_type_p[] = {{1, 1, 0x0a}, {1, 2, 0x02}, {1, 3, 0x08}, {3, 5, 0x01}, {2, 5, 0x1a}, {1, 5, 0x12}, {1, 6, 0x11}, {0, 0, 0}};
static const Vlc vlc_type_b[] = {{2, 2, 0x0c}, {3, 2, 0x0e}, {2, 3, 0x04}, {3, 3, 0x06}, {2, 4, 0x08}, {3, 4, 0x0a},
                                 {3, 5, 0x01}, {2, 5, 0x1e}, {3, 6, 0x1a}, {2, 6, 0x16}, {1, 6, 0x11}, {0, 0, 0}};
static const Vlc vlc_type_d[] = {{1, 1, 0x01}, {0, 0, 0}};
/* motion code (B.10), magnitude: a sign bit follows when it is not 0 */
static const Vlc vlc_motion[] = {
    {1, 1, 0}, {1, 2, 1}, {1, 3, 2}, {1, 4, 3}, {3, 6, 4}, {5, 7, 5}, {4, 7, 6}, {3, 7, 7}, {11, 9, 8}, {10, 9, 9},
    {9, 9, 10}, {17, 10, 11}, {16, 10, 12}, {15, 10, 13}, {14, 10, 14}, {13, 10, 15}, {12, 10, 16}, {0, 0, 0}};
static const Vlc vlc_dmv[] = {{0, 1, 0}, {2, 2, 1}, {3, 2, -1}, {0, 0, 0}};
/* coded block pattern (B.9) */
static const Vlc vlc_cbp[] = {
    {7, 3, 60}, {13, 4, 4}, {12, 4, 8}, {11, 4, 16}, {10, 4, 32}, {19, 5, 12}, {18, 5, 48}, {17, 5, 20}, {16, 5, 40},
    {15, 5, 28}, {14, 5, 44}, {13, 5, 52}, {12, 5, 56}, {11, 5, 1}, {10, 5, 61}, {9, 5, 2}, {8, 5, 62},
    {15, 6, 24}, {14, 6, 36}, {13, 6, 3}, {12, 6, 63}, {23, 7, 5}, {22, 7, 9}, {21, 7, 17}, {20, 7, 33}, {19, 7, 6},
    {18, 7, 10}, {17, 7, 18}, {16, 7, 34}, {31, 8, 7}, {30, 8, 11}, {29, 8, 19}, {28, 8, 35}, {27, 8, 13}, {26, 8, 49},
    {25, 8, 21}, {24, 8, 41}, {23, 8, 14}, {22, 8, 50}, {21, 8, 22}, {20, 8, 42}, {19, 8, 15}, {18, 8, 51}, {17, 8, 23},
    {16, 8, 43}, {15, 8, 25}, {14, 8, 37}, {13, 8, 26}, {12, 8, 38}, {11, 8, 29}, {10, 8, 45}, {9, 8, 53}, {8, 8, 57},
    {7, 8, 30}, {6, 8, 46}, {5, 8, 54}, {4, 8, 58}, {7, 9, 31}, {6, 9, 47}, {5, 9, 55}, {4, 9, 59}, {3, 9, 27}, {2, 9, 39},
    {1, 9, 0}, {0, 0, 0}};
/* size of the DC difference (B.12 luminance, B.13 chrominance) */
static const Vlc vlc_dc_y[] = {{4, 3, 0}, {0, 2, 1}, {1, 2, 2}, {5, 3, 3}, {6, 3, 4}, {14, 4, 5}, {30, 5, 6}, {62, 6, 7},
                               {126, 7, 8}, {254, 8, 9}, {510, 9, 10}, {511, 9, 11}, {0, 0, 0}};
static const Vlc vlc_dc_c[] = {{0, 2, 0}, {1, 2, 1}, {2, 2, 2}, {6, 3, 3}, {14, 4, 4}, {30, 5, 5}, {62, 6, 6}, {126, 7, 7},
                               {254, 8, 8}, {510, 9, 9}, {1022, 10, 10}, {1023, 10, 11}, {0, 0, 0}};
/* DCT coefficients (B.14), code without its sign bit: {bits, length, run, level} */
static const uint8_t vlc_ac[][4] = {
    {3, 2, 0, 1}, /* "1" for the first coefficient of a non-intra block */
    {3, 3, 1, 1}, {4, 4, 0, 2}, {5, 4, 2, 1}, {5, 5, 0, 3}, {7, 5, 3, 1}, {6, 5, 4, 1}, {6, 6, 1, 2}, {7, 6, 5, 1},
    {5, 6, 6, 1}, {4, 6, 7, 1}, {6, 7, 0, 4}, {4, 7, 2, 2}, {7, 7, 8, 1}, {5, 7, 9, 1}, {38, 8, 0, 5}, {33, 8, 0, 6},
    {37, 8, 1, 3}, {36, 8, 3, 2}, {39, 8, 10, 1}, {35, 8, 11, 1}, {34, 8, 12, 1}, {32, 8, 13, 1}, {10, 10, 0, 7},
    {12, 10, 1, 4}, {11, 10, 2, 3}, {15, 10, 4, 2}, {9, 10, 5, 2}, {14, 10, 14, 1}, {13, 10, 15, 1}, {8, 10, 16, 1},
    {29, 12, 0, 8}, {24, 12, 0, 9}, {19, 12, 0, 10}, {16, 12, 0, 11}, {27, 12, 1, 5}, {20, 12, 2, 4}, {28, 12, 3, 3},
    {18, 12, 4, 3}, {30, 12, 6, 2}, {21, 12, 7, 2}, {17, 12, 8, 2}, {31, 12, 17, 1}, {26, 12, 18, 1}, {25, 12, 19, 1},
    {23, 12, 20, 1}, {22, 12, 21, 1}, {26, 13, 0, 12}, {25, 13, 0, 13}, {24, 13, 0, 14}, {23, 13, 0, 15}, {22, 13, 1, 6},
    {21, 13, 1, 7}, {20, 13, 2, 5}, {19, 13, 3, 4}, {18, 13, 5, 3}, {17, 13, 9, 2}, {16, 13, 10, 2}, {31, 13, 22, 1},
    {30, 13, 23, 1}, {29, 13, 24, 1}, {28, 13, 25, 1}, {27, 13, 26, 1}, {31, 14, 0, 16}, {30, 14, 0, 17}, {29, 14, 0, 18},
    {28, 14, 0, 19}, {27, 14, 0, 20}, {26, 14, 0, 21}, {25, 14, 0, 22}, {24, 14, 0, 23}, {23, 14, 0, 24}, {22, 14, 0, 25},
    {21, 14, 0, 26}, {20, 14, 0, 27}, {19, 14, 0, 28}, {18, 14, 0, 29}, {17, 14, 0, 30}, {16, 14, 0, 31}, {24, 15, 0, 32},
    {23, 15, 0, 33}, {22, 15, 0, 34}, {21, 15, 0, 35}, {20, 15, 0, 36}, {19, 15, 0, 37}, {18, 15, 0, 38}, {17, 15, 0, 39},
    {16, 15, 0, 40}, {31, 15, 1, 8}, {30, 15, 1, 9}, {29, 15, 1, 10}, {28, 15, 1, 11}, {27, 15, 1, 12}, {26, 15, 1, 13},
    {25, 15, 1, 14}, {19, 16, 1, 15}, {18, 16, 1, 16}, {17, 16, 1, 17}, {16, 16, 1, 18}, {20, 16, 6, 3}, {26, 16, 11, 2},
    {25, 16, 12, 2}, {24, 16, 13, 2}, {23, 16, 14, 2}, {22, 16, 15, 2}, {21, 16, 16, 2}, {31, 16, 27, 1}, {30, 16, 28, 1},
    {29, 16, 29, 1}, {28, 16, 30, 1}, {27, 16, 31, 1}};
static const uint8_t zigzag[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48,
                                   41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                   30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static const uint8_t altscan[64] = {0, 8, 16, 24, 1, 9, 2, 10, 17, 25, 32, 40, 48, 56, 57, 49, 41, 33, 26, 18, 3, 11,
                                    4, 12, 19, 27, 34, 42, 50, 58, 35, 43, 51, 59, 20, 28, 5, 13, 6, 14, 21, 29, 36, 44,
                                    52, 60, 37, 45, 53, 61, 22, 30, 7, 15, 23, 31, 38, 46, 54, 62, 39, 47, 55, 63};
static const uint8_t quant_nl[32] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 18, 20, 22, 24, 28, 32, 36, 40, 44, 48, 52, 56, 64, 72, 80, 88, 96, 104, 112};

/* First 16 bits -> code; len 0: no such code. run 64: end of block, 65: escape. */
typedef struct Ac { uint8_t len, run, level; } Ac;
static Ac ac_table[65536];
static void build_tables(void) {
    static int done;
    if (done) return;
    for (size_t i = 0; i < sizeof vlc_ac / sizeof vlc_ac[0]; ++i) {
        const uint8_t* e = vlc_ac[i];
        uint32_t at = (uint32_t)e[0] << (16 - e[1]);
        for (uint32_t k = 0; k < 1u << (16 - e[1]); ++k) ac_table[at + k] = (Ac){e[1], e[2], e[3]};
    }
    for (uint32_t k = 0; k < 1u << 14; ++k) ac_table[0x8000u + k] = (Ac){2, 64, 0};
    for (uint32_t k = 0; k < 1u << 10; ++k) ac_table[0x0400u + k] = (Ac){6, 65, 0};
    done = 1;
}

static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* ---- DMA channels -------------------------------------------------------- */
static uint8_t* guest(Ps2Ctx* c, uint32_t a, uint32_t pc) {
    if (a & 0x80000000u) return c->spr + (a & (PS2_SPR_SIZE - 16u));
    uint32_t p = a & 0x7ffffff0u;
    if (p > PS2_RAM_SIZE - 16u) ps2_fault(c, PS2_FAULT_ADDRESS, pc, a);
    return c->ram + p;
}
static int dma_runs(const Ps2Hw* hw) { return (hw->d_ctrl & 1u) && !(hw->d_enable & 0x10000u); }
static void end4(Ps2Hw* hw) { hw->ipu.chcr4 &= ~CHCR_STR; hw->d_stat |= 1u << 4; }

/* Next quadword of channel 4 into the input buffer; 0 if none comes. */
static int pull(Ps2Ctx* c, Ps2Hw* hw, uint32_t pc) {
    Ps2Ipu* u = &hw->ipu;
    if (u->in_qw == PS2_IPU_IN_QW || !(u->chcr4 & CHCR_STR) || !dma_runs(hw)) return 0;
    uint32_t mod = (u->chcr4 >> 2) & 3u;
    if (mod > 1) ps2_fault(c, PS2_FAULT_ADDRESS, pc, PS2_IPU_D4); /* interleave: not implemented */
    for (int tags = 0; u->qwc4 == 0; ++tags) {
        if (mod == 0 || tags > 4096) { end4(hw); return 0; }
        const uint8_t* q = guest(c, u->tadr4, pc);
        uint32_t w = get32(q), addr = get32(q + 4), id = (w >> 28) & 7u;
        u->chcr4 = (u->chcr4 & 0xffffu) | (w & 0xffff0000u); /* CHCR.TAG */
        u->qwc4 = w & 0xffffu;
        switch (id) {
        case 0: case 3: case 4: u->madr4 = addr; u->tadr4 += 16; break;                       /* refe, ref, refs */
        case 1: u->madr4 = u->tadr4 + 16; u->tadr4 = u->madr4 + 16u * u->qwc4; break;          /* cnt */
        case 2: u->madr4 = u->tadr4 + 16; u->tadr4 = addr; break;                             /* next */
        case 7: u->madr4 = u->tadr4 + 16; break;                                              /* end */
        default: ps2_fault(c, PS2_FAULT_ADDRESS, pc, u->tadr4);                               /* call, ret: not implemented */
        }
        if (u->qwc4 == 0 && (id == 0 || id == 7 || ((w >> 31) && (u->chcr4 & CHCR_TIE)))) { end4(hw); return 0; }
    }
    memcpy(u->in + 16 * u->in_qw++, guest(c, u->madr4, pc), 16);
    ++u->qw_in;
    u->madr4 += 16;
    if (--u->qwc4 == 0) {
        uint32_t id = (u->chcr4 >> 28) & 7u;
        if (mod == 0 || id == 0 || id == 7 || ((u->chcr4 >> 31) && (u->chcr4 & CHCR_TIE))) end4(hw);
    }
    return 1;
}
static int drain(Ps2Ctx* c, Ps2Hw* hw, uint32_t pc) {
    Ps2Ipu* u = &hw->ipu;
    if (!(u->chcr3 & CHCR_STR) || !dma_runs(hw)) return 0;
    if ((u->chcr3 >> 2) & 3u) ps2_fault(c, PS2_FAULT_ADDRESS, pc, PS2_IPU_D3); /* channel 3 has no chain mode */
    int n = 0;
    for (; n < u->out_qw && u->qwc3; ++n, --u->qwc3, u->madr3 += 16) memcpy(guest(c, u->madr3, pc), u->out + 16 * n, 16);
    u->out_qw -= n;
    u->qw_out += (uint64_t)n;
    memmove(u->out, u->out + 16 * n, 16u * (size_t)u->out_qw);
    if (u->qwc3 == 0) { u->chcr3 &= ~CHCR_STR; hw->d_stat |= 1u << 3; }
    return n;
}

/* ---- bit stream ---------------------------------------------------------- */
static int avail(const Ps2Ipu* u) { return u->in_qw * 128 - u->bp; }
/* Next 32 bits, zeros after the last one held. */
static uint32_t peek(const Ps2Ipu* u) {
    const uint8_t* p = u->in + (u->bp >> 3);
    uint64_t v = 0;
    int have = 16 * u->in_qw - (u->bp >> 3);
    for (int i = 0; i < 5; ++i) v = v << 8 | (i < have ? p[i] : 0);
    return (uint32_t)(v >> (8 - (u->bp & 7)));
}
static void drop(Ps2Ipu* u, int n) {
    u->bp += n;
    while (u->bp >= 128 && u->in_qw) {
        u->bp -= 128;
        memmove(u->in, u->in + 16, 16u * (size_t)--u->in_qw);
    }
}
/* At least n bits (n <= 32) held, or 0. */
static int need(Ps2Ctx* c, Ps2Hw* hw, int n, uint32_t pc) {
    while (avail(&hw->ipu) < n)
        if (!pull(c, hw, pc)) return 0;
    return 1;
}
/* Code of a table: 1 found, 0 bits missing, -1 no such code. */
static int vlc(Ps2Ctx* c, Ps2Hw* hw, const Vlc* t, const Vlc** e, uint32_t pc) {
    int all = need(c, hw, 16, pc);
    uint32_t w = peek(&hw->ipu);
    for (; t->len; ++t)
        if (w >> (32 - t->len) == t->bits) {
            if (avail(&hw->ipu) < t->len) return 0;
            *e = t;
            return 1;
        }
    return all ? -1 : 0;
}

/* ---- inverse DCT (ISO/IEC 13818-4 reference decoder, fixed point) -------- */
#define W1 2841
#define W2 2676
#define W3 2408
#define W5 1609
#define W6 1108
#define W7 565
static void idct(int16_t* b) {
    int32_t t[64]; /* a damaged stream can exceed 16 bits between the two passes */
    for (int i = 0; i < 64; i += 8) {
        const int16_t* k = b + i;
        int32_t* o = t + i;
        int32_t x1 = k[4] * 2048, x2 = k[6], x3 = k[2], x4 = k[1], x5 = k[7], x6 = k[5], x7 = k[3], x0 = k[0] * 2048 + 128, x8;
        x8 = W7 * (x4 + x5); x4 = x8 + (W1 - W7) * x4; x5 = x8 - (W1 + W7) * x5;
        x8 = W3 * (x6 + x7); x6 = x8 - (W3 - W5) * x6; x7 = x8 - (W3 + W5) * x7;
        x8 = x0 + x1; x0 -= x1;
        x1 = W6 * (x3 + x2); x2 = x1 - (W2 + W6) * x2; x3 = x1 + (W2 - W6) * x3;
        x1 = x4 + x6; x4 -= x6; x6 = x5 + x7; x5 -= x7;
        x7 = x8 + x3; x8 -= x3; x3 = x0 + x2; x0 -= x2;
        x2 = (int32_t)(((int64_t)181 * (x4 + x5) + 128) >> 8); x4 = (int32_t)(((int64_t)181 * (x4 - x5) + 128) >> 8);
        o[0] = (x7 + x1) >> 8; o[1] = (x3 + x2) >> 8; o[2] = (x0 + x4) >> 8; o[3] = (x8 + x6) >> 8;
        o[4] = (x8 - x6) >> 8; o[5] = (x0 - x4) >> 8; o[6] = (x3 - x2) >> 8; o[7] = (x7 - x1) >> 8;
    }
    for (int i = 0; i < 8; ++i) {
        const int32_t* k = t + i;
        int32_t x1 = k[32] * 256, x2 = k[48], x3 = k[16], x4 = k[8], x5 = k[56], x6 = k[40], x7 = k[24], x0 = k[0] * 256 + 8192, x8;
        x8 = W7 * (x4 + x5) + 4; x4 = (x8 + (W1 - W7) * x4) >> 3; x5 = (x8 - (W1 + W7) * x5) >> 3;
        x8 = W3 * (x6 + x7) + 4; x6 = (x8 - (W3 - W5) * x6) >> 3; x7 = (x8 - (W3 + W5) * x7) >> 3;
        x8 = x0 + x1; x0 -= x1;
        x1 = W6 * (x3 + x2) + 4; x2 = (x1 - (W2 + W6) * x2) >> 3; x3 = (x1 + (W2 - W6) * x3) >> 3;
        x1 = x4 + x6; x4 -= x6; x6 = x5 + x7; x5 -= x7;
        x7 = x8 + x3; x8 -= x3; x3 = x0 + x2; x0 -= x2;
        x2 = (int32_t)(((int64_t)181 * (x4 + x5) + 128) >> 8); x4 = (int32_t)(((int64_t)181 * (x4 - x5) + 128) >> 8);
        int32_t r[8] = {x7 + x1, x3 + x2, x0 + x4, x8 + x6, x8 - x6, x0 - x4, x3 - x2, x7 - x1};
        for (int j = 0; j < 8; ++j) { int32_t v = r[j] >> 14; b[i + 8 * j] = (int16_t)(v < -256 ? -256 : v > 255 ? 255 : v); }
    }
}

/* ---- macroblocks --------------------------------------------------------- */
static void reset_dc(Ps2Ipu* u) { u->dc[0] = u->dc[1] = u->dc[2] = 128 << ((u->ctrl >> 16) & 3u); }
static void set_quant(Ps2Ipu* u, uint32_t q) { u->quant = u->ctrl & CTRL_QST ? quant_nl[q & 31u] : (int32_t)(q & 31u) * 2; }
/* Coefficient n (scan order) of quantised value v (not 0). */
static void coef(Ps2Ipu* u, int n, int32_t v) {
    int at = (u->ctrl & CTRL_AS ? altscan : zigzag)[n], a = v < 0 ? -v : v;
    int32_t f = u->intra ? (a * u->quant * u->iq[0][at]) >> 4 : ((2 * a + 1) * u->quant * u->iq[1][at]) >> 5;
    if (u->ctrl & CTRL_MP1) { if (f && !(f & 1)) --f; } /* made odd, towards 0 */
    if (v < 0) f = -f;
    u->co[at] = (int16_t)(f < -2048 ? -2048 : f > 2047 ? 2047 : f);
}
static void end_block(Ps2Ipu* u) {
    if (!(u->ctrl & CTRL_MP1)) { /* MPEG-2 mismatch control */
        int sum = 0;
        for (int i = 0; i < 64; ++i) sum += u->co[i];
        if (!(sum & 1)) u->co[63] ^= 1;
    }
    idct(u->co);
    int16_t* d = u->blk < 4 ? u->mb + (u->blk & 1) * 8 + (u->blk >> 1) * (u->dt ? 16 : 128) : u->mb + 256 + (u->blk - 4) * 64;
    int stride = u->blk >= 4 ? 8 : u->dt ? 32 : 16;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            int v = u->co[8 * y + x];
            d[y * stride + x] = (int16_t)(u->intra && v < 0 ? 0 : v);
        }
}
/* The coded blocks of a macroblock: 1 done, 0 bits missing, -1 error. */
static int blocks(Ps2Ctx* c, Ps2Hw* hw, uint32_t pc) {
    Ps2Ipu* u = &hw->ipu;
    for (; u->blk < 6; ++u->blk, u->n = -1) {
        if (!(u->cbp & (32 >> u->blk))) continue;
        if (u->n < 0) {
            if (u->intra) { /* DC difference: size, then value, in one go */
                const Vlc* e;
                int r = vlc(c, hw, u->blk < 4 ? vlc_dc_y : vlc_dc_c, &e, pc), cc = u->blk < 4 ? 0 : u->blk - 3;
                if (r <= 0) return r;
                if (!need(c, hw, e->len + e->val, pc)) return 0;
                int32_t v = 0;
                if (e->val) {
                    v = (int32_t)(peek(u) << e->len >> (32 - e->val));
                    if (!(v >> (e->val - 1))) v -= (1 << e->val) - 1;
                }
                drop(u, e->len + e->val);
                u->dc[cc] += v;
                memset(u->co, 0, sizeof u->co);
                u->co[0] = (int16_t)(u->dc[cc] * (8 >> ((u->ctrl >> 16) & 3u)));
                u->n = 1;
            } else {
                memset(u->co, 0, sizeof u->co);
                u->n = 0;
            }
        }
        for (;;) {
            int all = need(c, hw, 32, pc);
            uint32_t w = peek(u);
            Ac a = ac_table[w >> 16];
            if (u->n == 0 && !u->intra && (w >> 31)) a = (Ac){1, 0, 1};
            int len = a.len, run = a.run, level = a.level;
            if (!len) return all ? -1 : 0;
            if (run == 64) { /* end of block */
                if (avail(u) < len) return 0;
                drop(u, len);
                break;
            }
            if (run == 65) {
                run = (int)(w >> 20 & 63u);
                if (u->ctrl & CTRL_MP1) {
                    level = (int8_t)(w >> 12);
                    len = 20;
                    if ((level & 0x7f) == 0) { level = (int)(w >> 4 & 0xffu) - (level ? 256 : 0); len = 28; }
                } else {
                    level = (int32_t)(w << 12) >> 20;
                    len = 24;
                }
            } else {
                if (w << len >> 31) level = -level;
                ++len;
            }
            if (avail(u) < len) return 0;
            u->n += run;
            if (u->n > 63 || !level) return -1;
            drop(u, len);
            coef(u, u->n++, level);
        }
        end_block(u);
    }
    return 1;
}
static void start_mb(Ps2Ipu* u, int intra, int cbp) {
    u->intra = intra;
    u->cbp = cbp;
    u->blk = 0;
    u->n = -1;
    memset(u->mb, 0, sizeof u->mb);
    u->ctrl = (u->ctrl & ~CTRL_CBP) | (uint32_t)cbp << 8;
}

static int32_t clip8(int32_t v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
/* RAW8 macroblock -> RGB32 or RGB16 in the output buffer (EE manual, CSC). */
static void convert(Ps2Ipu* u, const uint8_t* m, int rgb16, int dither, int sgn) {
    static const int8_t dm[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
    uint8_t* o = u->out + 16 * u->out_qw;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            int32_t l = m[16 * y + x] - 16, cb = m[256 + 8 * (y >> 1) + (x >> 1)] - 128, cr = m[320 + 8 * (y >> 1) + (x >> 1)] - 128;
            l = 0x95 * (l < 0 ? 0 : l) >> 6;
            int32_t r = clip8((l + (0xcc * cr >> 6) + 1) >> 1), g = clip8((l + (-0x68 * cr >> 6) + (-0x32 * cb >> 6) + 1) >> 1),
                    b = clip8((l + (0x102 * cb >> 6) + 1) >> 1);
            uint32_t a = 0x80;
            if ((uint32_t)r < u->th0 && (uint32_t)g < u->th0 && (uint32_t)b < u->th0) r = g = b = 0, a = 0;
            else if ((uint32_t)r < u->th1 && (uint32_t)g < u->th1 && (uint32_t)b < u->th1) a = 0x40;
            if (sgn) { r ^= 0x80; g ^= 0x80; b ^= 0x80; }
            if (!rgb16) { put32(o, (uint32_t)r | (uint32_t)g << 8 | (uint32_t)b << 16 | a << 24); o += 4; continue; }
            if (dither) { int d = dm[y & 3][x & 3]; r = clip8(r + d); g = clip8(g + d); b = clip8(b + d); }
            uint32_t p = (uint32_t)(r >> 3 | g >> 3 << 5 | b >> 3 << 10) | (a == 0x40 ? 0x8000u : 0);
            *o++ = (uint8_t)p; *o++ = (uint8_t)(p >> 8);
        }
    u->out_qw += rgb16 ? 32 : 64;
}

/* ---- commands ------------------------------------------------------------ */
enum { S_SKIP = 0, S_START, S_TYPE, S_BLOCKS, S_INC, S_END, S_FLUSH, S_LOAD };

/* One step of the command: 1 went on, 0 waits, 2 finished. */
static int step(Ps2Ctx* c, Ps2Hw* hw, uint32_t pc) {
    Ps2Ipu* u = &hw->ipu;
    uint32_t cmd = u->cmd, code = cmd >> 28;
    const Vlc* e;
    int r;
    switch (u->step) {
    case S_SKIP: /* FB */
        while (u->skip) {
            int n = u->skip > 32 ? 32 : u->skip;
            if (!need(c, hw, n, pc)) return 0;
            drop(u, n);
            u->skip -= n;
        }
        u->step = S_START;
        return 1;
    case S_START:
        switch (code) {
        case 1: /* IDEC: intra macroblocks up to the end of the slice */
            reset_dc(u);
            u->step = S_TYPE;
            return 1;
        case 2: /* BDEC: one macroblock */
            if (cmd & (1u << 26)) reset_dc(u);
            u->dt = (cmd >> 25) & 1;
            if (cmd & (1u << 27)) start_mb(u, 1, 0x3f);
            else {
                if ((r = vlc(c, hw, vlc_cbp, &e, pc)) <= 0) goto bad;
                drop(u, e->len);
                start_mb(u, 0, e->val);
            }
            u->step = S_BLOCKS;
            return 1;
        case 3: { /* VDEC */
            const Vlc* t[4] = {vlc_mbai, vlc_type_i, vlc_motion, vlc_dmv};
            uint32_t tbl = (cmd >> 26) & 3u, pct = (u->ctrl >> 24) & 7u;
            if (tbl == 1) t[1] = pct == 2 ? vlc_type_p : pct == 3 ? vlc_type_b : pct == 4 ? vlc_type_d : vlc_type_i;
            if ((r = vlc(c, hw, t[tbl], &e, pc)) <= 0) goto bad;
            int len = e->len, v = e->val;
            if (tbl == 2 && v) {
                if (!need(c, hw, len + 1, pc)) return 0;
                if (peek(u) << len >> 31) v = -v;
                ++len;
            }
            drop(u, len);
            u->data = (uint32_t)len << 16 | ((uint32_t)v & 0xffffu);
            return 2;
        }
        case 4: /* FDEC: the next 32 bits, not consumed */
            if (!need(c, hw, 32, pc)) return 0;
            u->data = peek(u);
            return 2;
        case 5: case 6: u->left = 0; u->step = S_LOAD; return 1;
        case 7:
            u->left = (int)(cmd & 0x7ffu);
            u->n = 0;
            u->step = S_LOAD;
            return 1;
        case 9: u->th0 = cmd & 0x1ffu; u->th1 = cmd >> 16 & 0x1ffu; return 2;
        default: ps2_fault(c, PS2_FAULT_ADDRESS, pc, PS2_IPU_CMD); /* PACK and unknown codes: not implemented */
        }
    case S_LOAD: /* bytes from the stream: matrices, colour table, RAW8 macroblocks */
        if (code == 7 && (u->left == 0 || u->out_qw > 8)) return u->left ? 0 : 2;
        if (!need(c, hw, 8, pc)) return 0;
        {
            uint8_t b = (uint8_t)(peek(u) >> 24);
            drop(u, 8);
            if (code == 5) { u->iq[cmd >> 27 & 1u][zigzag[u->left]] = b; return ++u->left == 64 ? 2 : 1; }
            if (code == 6) { u->vq[u->left] = b; return ++u->left == 32 ? 2 : 1; }
            u->raw[u->n++] = b;
            if (u->n == 384) {
                convert(u, u->raw, cmd >> 27 & 1, cmd >> 26 & 1, 0);
                ++u->macroblocks;
                u->n = 0;
                --u->left;
            }
            return 1;
        }
    case S_TYPE: /* IDEC: macroblock type, dct_type, scale */
        if ((r = vlc(c, hw, vlc_type_i, &e, pc)) <= 0) goto bad;
        {
            int dtd = (cmd >> 24) & 1, len = e->len + dtd + (e->val & MB_QUANT ? 5 : 0);
            if (!need(c, hw, len, pc)) return 0;
            uint32_t w = peek(u) << e->len;
            u->dt = dtd ? (int)(w >> 31) : 0;
            if (dtd) w <<= 1;
            if (e->val & MB_QUANT) set_quant(u, w >> 27);
            drop(u, len);
        }
        start_mb(u, 1, 0x3f);
        u->step = S_BLOCKS;
        return 1;
    case S_BLOCKS:
        if ((r = blocks(c, hw, pc)) <= 0) goto bad;
        ++u->macroblocks;
        u->step = S_FLUSH;
        return 1;
    case S_FLUSH: /* the decoded macroblock leaves once the output FIFO has room */
        if (u->out_qw > 8) return 0;
        if (code == 1) {
            for (int i = 0; i < 384; ++i) u->raw[i] = (uint8_t)u->mb[i];
            convert(u, u->raw, cmd >> 27 & 1, cmd >> 26 & 1, cmd >> 25 & 1);
            u->step = S_INC;
            u->left = 0;
            return 1;
        }
        for (int i = 0; i < 384; ++i) { u->out[16 * u->out_qw + 2 * i] = (uint8_t)u->mb[i]; u->out[16 * u->out_qw + 2 * i + 1] = (uint8_t)(u->mb[i] >> 8); }
        u->out_qw += 48;
        u->step = S_END;
        return 1;
    case S_INC: /* IDEC: address increment, or the end of the slice */
        if ((r = vlc(c, hw, vlc_mbai, &e, pc)) == 0) return 0;
        if (r < 0) { u->step = S_END; return 1; }
        drop(u, e->len);
        if (e->val < 34 && (u->left || e->val != 1)) reset_dc(u);
        if (e->val == 35) u->left = 1;
        if (e->val < 34) u->step = S_TYPE;
        return 1;
    case S_END: /* a start code comes after 8 zero bits: aligned on it */
        if (!need(c, hw, 8, pc)) return 0;
        if (peek(u) >> 24 == 0) { drop(u, -u->bp & 7); u->ctrl |= CTRL_SCD; }
        return 2;
    default: return 2;
    }
bad:
    if (r == 0) return 0;
    ++u->errors;
    u->ctrl |= CTRL_ECD;
    return 2;
}

void ps2_ipu_run(Ps2Ctx* c, Ps2Hw* hw, uint32_t pc) {
    Ps2Ipu* u = &hw->ipu;
    for (;;) {
        int went = drain(c, hw, pc);
        if (u->busy == 1) {
            int r;
            while ((r = step(c, hw, pc)) == 1) went = 1;
            if (r == 2) { u->busy = 2; went = 1; }
        }
        if (u->busy == 2 && u->out_qw <= 8) { /* finished once its output fits in the FIFO */
            u->busy = 0;
            hw->intc |= 1u << INTC_IPU;
        }
        if (!went) break;
    }
    while (u->in_qw < 8 && pull(c, hw, pc)) {} /* the input FIFO fills by itself */
}

static void command(Ps2Ctx* c, Ps2Hw* hw, uint32_t v, uint32_t pc) {
    Ps2Ipu* u = &hw->ipu;
    build_tables();
    ++u->cmds[v >> 28];
    if (u->busy) ps2_fault(c, PS2_FAULT_ADDRESS, pc, PS2_IPU_CMD); /* undefined by the manual */
    u->ctrl &= ~(CTRL_ECD | CTRL_SCD);
    if (v >> 28 == 0) { u->in_qw = 0; u->bp = (int)(v & 127u); ps2_ipu_run(c, hw, pc); return; }
    if ((v >> 28 == 1 || v >> 28 == 2) && (u->ctrl & CTRL_IVF)) ps2_fault(c, PS2_FAULT_ADDRESS, pc, PS2_IPU_CTRL);
    u->cmd = v;
    u->step = S_SKIP;
    u->skip = v >> 28 >= 6 ? 0 : (int)(v & 63u);
    if (v >> 28 == 1 || v >> 28 == 2) set_quant(u, v >> 16);
    u->busy = 1;
    ps2_ipu_run(c, hw, pc);
}

int ps2_ipu_store(Ps2Ctx* c, Ps2Hw* hw, uint32_t phys, uint32_t size, uint64_t v, uint32_t pc) {
    Ps2Ipu* u = &hw->ipu;
    uint32_t w = (uint32_t)v;
    if (size == 8 && phys == PS2_IPU_FIFO_IN) { u->half[0] = v; return 1; }
    if (size == 8 && phys == PS2_IPU_FIFO_IN + 8u) {
        if (u->in_qw == PS2_IPU_IN_QW) ps2_fault(c, PS2_FAULT_ADDRESS, pc, phys); /* the EE would wait */
        uint8_t* q = u->in + 16 * u->in_qw++;
        put32(q, (uint32_t)u->half[0]); put32(q + 4, (uint32_t)(u->half[0] >> 32));
        put32(q + 8, w); put32(q + 12, (uint32_t)(v >> 32));
        ++u->qw_in;
        ps2_ipu_run(c, hw, pc);
        return 1;
    }
    if (size != 4) return 0;
    switch (phys) {
    case PS2_IPU_CMD: command(c, hw, w, pc); return 1;
    case PS2_IPU_CTRL:
        if (w & CTRL_RST) { u->busy = u->in_qw = u->bp = u->out_qw = 0; u->ctrl = 0; }
        u->ctrl = (u->ctrl & ~CTRL_MODE) | (w & CTRL_MODE);
        return 1;
    case PS2_IPU_D3: u->chcr3 = w; break;
    case PS2_IPU_D3 + 0x10: u->madr3 = w & ~15u; return 1;
    case PS2_IPU_D3 + 0x20: u->qwc3 = w & 0xffffu; return 1;
    case PS2_IPU_D4: u->chcr4 = w; break;
    case PS2_IPU_D4 + 0x10: u->madr4 = w & ~15u; return 1;
    case PS2_IPU_D4 + 0x20: u->qwc4 = w & 0xffffu; return 1;
    case PS2_IPU_D4 + 0x30: u->tadr4 = w & ~15u; return 1;
    default: return 0;
    }
    if (w & CHCR_STR) ps2_ipu_run(c, hw, pc);
    return 1;
}

int ps2_ipu_load(Ps2Ctx* c, Ps2Hw* hw, uint32_t phys, uint32_t size, uint64_t* v, uint32_t pc) {
    Ps2Ipu* u = &hw->ipu;
    int fp = u->in_qw < 2 ? u->in_qw : 2;
    (void)c; (void)pc;
    if (size != 4 && size != 8) return 0;
    uint64_t r;
    switch (phys & ~4u) {
    case PS2_IPU_CMD: r = u->data | (u->busy ? (uint64_t)BUSY << 32 : 0); break;
    case PS2_IPU_TOP:
        /* BUSY with fewer than 32 bits held, but those bits are there: sceMpeg keeps them,
         * 32 - (BP & 31) of them. Given as 0, they look like the end of a slice (DEC-212). */
        r = peek(u) | (avail(u) >= 32 && !u->busy ? 0 : (uint64_t)BUSY << 32);
        break;
    case PS2_IPU_CTRL:
        r = u->ctrl | (uint32_t)(u->in_qw - fp) | (uint32_t)(u->out_qw < 8 ? u->out_qw : 8) << 4 | (u->busy ? BUSY : 0);
        break;
    case PS2_IPU_BP: r = (uint32_t)u->bp | (uint32_t)(u->in_qw - fp) << 8 | (uint32_t)fp << 16; break;
    case PS2_IPU_D3: r = u->chcr3; break;
    case PS2_IPU_D3 + 0x10: r = u->madr3; break;
    case PS2_IPU_D3 + 0x20: r = u->qwc3; break;
    case PS2_IPU_D4: r = u->chcr4; break;
    case PS2_IPU_D4 + 0x10: r = u->madr4; break;
    case PS2_IPU_D4 + 0x20: r = u->qwc4; break;
    case PS2_IPU_D4 + 0x30: r = u->tadr4; break;
    default: return 0;
    }
    if (phys & 4u) { if (size != 4 || phys >= PS2_IPU_D3) return 0; r >>= 32; }
    *v = size == 4 ? (uint32_t)r : r;
    return 1;
}
