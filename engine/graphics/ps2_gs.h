/* Graphics Synthesizer data path (phase 5, milestone 5.1), C11.
 *
 * What this is: the native consumer of the GIF data stream produced by the
 * game (DEC-004, level A). GIF packets are *data* (register values, vertex
 * coordinates, image bytes), not instructions: nothing here decodes or
 * executes guest code. The module keeps the GS register state, splits the
 * stream into register writes, assembles vertices into primitives and hands
 * them to a renderer callback, and implements image transfers into a 4 MiB
 * local memory with the GS pixel layout (needed for textures and render-to-
 * texture, see ETUDE_TECHNIQUE.md section 5).
 *
 * Not done here: rasterisation (milestone 5.2, Vulkan renderer), VSync and
 * interrupts, local->host transfers, the PCRTC circuit merge. Anything
 * unsupported is counted in Ps2Gs.unsupported and reported, never
 * silently approximated.
 *
 * Every input is untrusted: packet lengths, transfer rectangles and
 * addresses are bounds-checked against the buffers they touch. */
#ifndef PS2_GS_H
#define PS2_GS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_GS_VRAM_BYTES (4u * 1024u * 1024u)
#define PS2_GS_VRAM_WORDS (PS2_GS_VRAM_BYTES / 4u)

/* General-purpose register addresses (GS User's Manual numbering). */
enum {
    PS2_GS_PRIM = 0x00, PS2_GS_RGBAQ = 0x01, PS2_GS_ST = 0x02, PS2_GS_UV = 0x03,
    PS2_GS_XYZF2 = 0x04, PS2_GS_XYZ2 = 0x05, PS2_GS_TEX0_1 = 0x06, PS2_GS_TEX0_2 = 0x07,
    PS2_GS_CLAMP_1 = 0x08, PS2_GS_CLAMP_2 = 0x09, PS2_GS_FOG = 0x0a, PS2_GS_XYZF3 = 0x0c,
    PS2_GS_XYZ3 = 0x0d, PS2_GS_TEX1_1 = 0x14, PS2_GS_TEX1_2 = 0x15, PS2_GS_TEX2_1 = 0x16,
    PS2_GS_TEX2_2 = 0x17, PS2_GS_XYOFFSET_1 = 0x18, PS2_GS_XYOFFSET_2 = 0x19,
    PS2_GS_PRMODECONT = 0x1a, PS2_GS_PRMODE = 0x1b, PS2_GS_TEXCLUT = 0x1c, PS2_GS_SCANMSK = 0x22,
    PS2_GS_MIPTBP1_1 = 0x34, PS2_GS_MIPTBP1_2 = 0x35, PS2_GS_MIPTBP2_1 = 0x36, PS2_GS_MIPTBP2_2 = 0x37,
    PS2_GS_TEXA = 0x3b, PS2_GS_FOGCOL = 0x3d, PS2_GS_TEXFLUSH = 0x3f,
    PS2_GS_SCISSOR_1 = 0x40, PS2_GS_SCISSOR_2 = 0x41, PS2_GS_ALPHA_1 = 0x42, PS2_GS_ALPHA_2 = 0x43,
    PS2_GS_DIMX = 0x44, PS2_GS_DTHE = 0x45, PS2_GS_COLCLAMP = 0x46, PS2_GS_TEST_1 = 0x47,
    PS2_GS_TEST_2 = 0x48, PS2_GS_PABE = 0x49, PS2_GS_FBA_1 = 0x4a, PS2_GS_FBA_2 = 0x4b,
    PS2_GS_FRAME_1 = 0x4c, PS2_GS_FRAME_2 = 0x4d, PS2_GS_ZBUF_1 = 0x4e, PS2_GS_ZBUF_2 = 0x4f,
    PS2_GS_BITBLTBUF = 0x50, PS2_GS_TRXPOS = 0x51, PS2_GS_TRXREG = 0x52, PS2_GS_TRXDIR = 0x53,
    PS2_GS_HWREG = 0x54, PS2_GS_SIGNAL = 0x60, PS2_GS_FINISH = 0x61, PS2_GS_LABEL = 0x62,
    PS2_GS_REG_COUNT = 0x63
};

/* Privileged registers: offsets from 0x12000000. */
enum {
    PS2_GSP_PMODE = 0x0000, PS2_GSP_SMODE1 = 0x0010, PS2_GSP_SMODE2 = 0x0020, PS2_GSP_SRFSH = 0x0030,
    PS2_GSP_SYNCH1 = 0x0040, PS2_GSP_SYNCH2 = 0x0050, PS2_GSP_SYNCV = 0x0060,
    PS2_GSP_DISPFB1 = 0x0070, PS2_GSP_DISPLAY1 = 0x0080, PS2_GSP_DISPFB2 = 0x0090,
    PS2_GSP_DISPLAY2 = 0x00a0, PS2_GSP_EXTBUF = 0x00b0, PS2_GSP_EXTDATA = 0x00c0,
    PS2_GSP_EXTWRITE = 0x00d0, PS2_GSP_BGCOLOR = 0x00e0,
    PS2_GSP_CSR = 0x1000, PS2_GSP_IMR = 0x1010, PS2_GSP_BUSDIR = 0x1040, PS2_GSP_SIGLBLID = 0x1080
};

/* Pixel storage formats (PSM field values). */
#define PS2_PSMCT32 0x00u
#define PS2_PSMCT24 0x01u
#define PS2_PSMCT16 0x02u
#define PS2_PSMCT16S 0x0au
#define PS2_PSMT8 0x13u
#define PS2_PSMT4 0x14u
#define PS2_PSMT8H 0x1bu
#define PS2_PSMT4HL 0x24u
#define PS2_PSMT4HH 0x2cu
#define PS2_PSMZ32 0x30u
#define PS2_PSMZ24 0x31u
#define PS2_PSMZ16 0x32u
#define PS2_PSMZ16S 0x3au

#define PS2_GS_OVERLAYS 2

/* Reasons counted in Ps2Gs.unsupported[] (never silently approximated). */
enum {
    PS2_GSU_PSM = 0,        /* undefined PSM, local->local with different PSMs, or non-colour display */
    PS2_GSU_TRX_DIR,        /* local->host transfer (TRXDIR = 1) */
    PS2_GSU_TRX_RANGE,      /* transfer rectangle outside the 2048x2048 space */
    PS2_GSU_PRIM7,          /* PRIM = 7 (prohibited) */
    PS2_GSU_REG,            /* write to an undefined general register address */
    PS2_GSU_MERGE,          /* both PCRTC circuits enabled: merge not modelled, circuit 1 shown */
    PS2_GSU_IMAGE_IDLE,     /* IMAGE data with no host->local transfer active (data dropped) */
    PS2_GSU_CSM2,           /* CLUT load with CSM = 1 (CSM2): not modelled, CLUT unchanged */
    PS2_GSU_CLD,            /* CLUT load control 6 or 7 (reserved): no load */
    PS2_GSU_COUNT
};

/* One assembled vertex: raw register fields, no conversion. The renderer
 * applies XYOFFSET (12.4 fixed point) and the texture-coordinate mode. */
typedef struct Ps2GsVertex {
    uint32_t x, y;    /* 12.4 fixed point window coordinates (16 bits each) */
    uint32_t z;       /* 32 bits (XYZ2/XYZ3) or 24 bits (XYZF2/XYZF3) */
    uint32_t f;       /* fog, 8 bits */
    uint32_t rgbaq_lo; /* R 0..7, G 8..15, B 16..23, A 24..31 */
    uint32_t q;       /* float bits */
    uint32_t s, t;    /* float bits */
    uint32_t uv;      /* U 0..13, V 16..29 (10.4 fixed point) */
} Ps2GsVertex;

/* A primitive ready for rasterisation, with a copy of the drawing context
 * it was kicked in (raw 64-bit register values). */
typedef struct Ps2GsPrim {
    uint32_t type;    /* 0 point .. 6 sprite, after strip/fan expansion: 0,1,3 or 6 */
    uint32_t attr;    /* PRIM bits 3..10 (IIP TME FGE ABE AA1 FST CTXT FIX), from PRIM or PRMODE */
    uint32_t nverts;  /* 1, 2 or 3 */
    Ps2GsVertex v[3]; /* in submission order; the last is the drawing (kick) vertex */
    uint64_t frame, zbuf, test, alpha, tex0, tex1, clamp, scissor, xyoffset; /* selected context */
    uint64_t texa, fogcol, dthe, colclamp, pabe, fba, texclut, dimx;
    uint64_t state; /* DEC-185: Ps2Gs.state; two primitives with the same one (not 0) differ by their vertices only */
} Ps2GsPrim;

/* Picture the PCRTC shows (ps2_gs_display_field), handed to Ps2Gs.picture. */
typedef struct Ps2GsPicture {
    uint32_t psm;
    uint32_t fbp, fbw;   /* DISPFB FBP (2048-word pages) and FBW */
    uint32_t dbx, dby;   /* first pixel read */
    uint32_t w, h;       /* picture size in PCRTC pixels and lines */
    int halve;           /* interlaced field mode: each buffer line fills two picture lines */
    uint32_t low;        /* halve: 1 if the field sits one picture line lower (even field) */
} Ps2GsPicture;

/* DEC-160: a local -> local transfer (TRXDIR 2, DIR 0, PSMCT32): w x h
 * pixels from (sx, sy) of the buffer at block sbp, width sbw (64 pixels),
 * to (dx, dy) of the buffer at block dbp, width dbw */
typedef struct Ps2GsCopy {
    uint32_t sbp, sbw, sx, sy, dbp, dbw, dx, dy, w, h;
} Ps2GsCopy;

typedef struct Ps2Gs {
    uint32_t* vram; /* PS2_GS_VRAM_WORDS words, owned by the caller */

    uint64_t reg[PS2_GS_REG_COUNT]; /* last written value of every general register */
    uint64_t state;                 /* DEC-185: raised by every write that is not a vertex (0: never written) */
    uint64_t priv[0x110];           /* privileged registers, indexed by offset >> 4 */
    uint32_t csr_events;            /* CSR SIGNAL/FINISH pending bits (0..1), raised by the data path */
    /* CSR HSINT/VSINT/EDWINT pending bits (2..4) and FIELD (bit 13), set by the
     * timing model of the kernel. Kept apart from csr_events because the data
     * path may run on another host thread (runtime/ps2_pipe.h): these two are
     * only touched by the EE thread, csr_events only by the GS thread. */
    uint32_t csr_sys;
    uint32_t csr_field;
    /* DEC-070: per frame buffer page (FBP, 9 bits), the half-line offset of
     * the last primitive drawn into it: bit 1 set once drawn, bit 0 = OFY
     * bit 3 (the game alternates OFY by half a line between fields) */
    uint8_t fb_half[512];
    /* DEC-084: in interlaced field mode (SMODE2 = 3) the game alternates OFY
     * by half a line between fields (0x7900 / 0x7908 on SLPS-25174) so that
     * a TV interleaves them. The picture is shown progressively, each field
     * line doubled: that half line only made it move up and down (the 2D
     * round back to the same lines, the 3D does not). 0 (default): OFY bit 3
     * is dropped in field mode, both fields are drawn alike and shown at the
     * same height. 1: drawn as the console does (tests of DEC-057 / 070). */
    int keep_field_offset;

    /* vertex queue */
    Ps2GsVertex queue[3];
    uint32_t queued;        /* vertices in the queue (0..3) */
    Ps2GsVertex cur;        /* RGBAQ/ST/UV/FOG accumulated for the next vertex */

    /* host->local transfer in progress */
    int trx_active;
    uint32_t trx_x, trx_y;  /* next destination pixel, relative to (DSAX, DSAY) */
    uint64_t trx_bits;      /* host data bits not yet forming a whole pixel */
    uint32_t trx_nbits;
    /* local->host transfer (TRXDIR = 1) in progress (DEC-050): trx_x/trx_y
     * are then the next source pixel, relative to (SSAX, SSAY) */
    int trx_read;
    uint64_t trx_read_pixels; /* pixels handed to the host (diagnostic) */
    int trx_peeked;           /* DEC-166: the pixels of this read are in trx_peek (read_rect) */
    uint32_t trx_peek[64];
    uint64_t gpu_copies;      /* DEC-160: local copies made by the renderer */

    uint32_t packed_q;      /* Q of the last PACKED ST, used by PACKED RGBAQ */

    /* CLUT buffer: 512 halfwords. A PSMCT32 entry i (0..255) is split into
     * its low half at clut[i] and its high half at clut[256 + i]; a 16-bit
     * entry occupies one halfword. Loaded on TEX0/TEX2 writes (CLD). */
    uint16_t clut[512];
    uint32_t cbp0, cbp1;    /* CBP recorded by CLD 2/3, compared by CLD 4/5 */
    uint64_t clut_loads;

    /* GIF stream state (a tag may span several chunks) */
    int tag_active;
    uint32_t tag_flg, tag_nreg;
    uint64_t tag_regs;       /* register descriptors, 4 bits each */
    uint32_t loops_left;     /* PACKED/IMAGE: loops (qwords for IMAGE) still to read */
    uint32_t reg_index;      /* PACKED: next descriptor in the current loop */
    uint32_t regs_left;      /* REGLIST: registers still to read (NLOOP x NREG) */
    int tag_eop;

    /* renderer hook: called for each completed primitive (may be NULL) */
    void (*prim)(void* user, const Ps2GsPrim* p);
    /* called before local memory is read or written outside the renderer
     * (transfers, PCRTC read-out): pending primitives must land first */
    void (*flush)(void* user);
    /* optional (DEC-094): like flush, but local memory has to be up to date
     * only in the 64-word blocks [lo, hi) (hi may pass the end of local
     * memory: addresses wrap). Used by the PCRTC read-out, which reads only
     * the shown buffer (NULL: flush). */
    void (*flush_blocks)(void* user, uint32_t block_lo, uint32_t block_hi);
    /* optional: non-zero when pending primitives may write a word of the
     * 64-word blocks [lo, hi). Used by the CLUT load to flush only when its
     * source may be drawn to (NULL: always flush). The renderer keeps the
     * CLUT of each pending primitive itself (it reads clut_loads). */
    int (*writes)(void* user, uint32_t block_lo, uint32_t block_hi);
    /* optional: non-zero when pending primitives may write, or read as a
     * texture, a word of the 64-word blocks [lo, hi). Used by host -> local
     * transfers to flush only when they overwrite something pending
     * primitives use (DEC-059; NULL: always flush). */
    int (*touches)(void* user, uint32_t block_lo, uint32_t block_hi);
    /* optional (DEC-073): local memory blocks [lo, hi) are about to be
     * written by a transfer (host -> local, or local -> local: all of local
     * memory), after the flush. Lets a renderer know when a texture changed. */
    void (*changed)(void* user, uint32_t block_lo, uint32_t block_hi);
    /* optional (DEC-094): a local -> local transfer is about to write blocks
     * [lo, hi) (its destination, conservative), after the flush. Called
     * instead of changed (whole memory) when set. */
    void (*copy_dest)(void* user, uint32_t block_lo, uint32_t block_hi);
    /* optional (DEC-064): the PCRTC picture read by the renderer instead of
     * local memory, e.g. from a buffer it draws at a higher resolution.
     * Called by ps2_gs_display_field after the flush, for PSMCT32/24
     * buffers only. Same contract as ps2_gs_display_field (rgba NULL: only
     * the size), the size may be larger than the PCRTC's. Returns 0 to let
     * the picture be read from local memory. */
    int (*picture)(void* user, const struct Ps2GsPicture* pic, uint8_t* rgba, size_t max_pixels, uint32_t* width,
                   uint32_t* height);
    /* optional (DEC-160): a local -> local copy made by the renderer on its
     * own GPU copies of the buffers, before any flush. Non-zero: done (the
     * renderer brings local memory up to date when something reads it); the
     * GS neither flushes, notifies nor copies. Zero: the usual path. */
    int (*local_copy)(void* user, const Ps2GsCopy* c);
    /* optional (DEC-160): a host -> local transfer is about to write blocks
     * [lo, hi) (conservative, as for changed); full (n of them, or NULL):
     * the blocks it replaces whole, which are then all it writes. Non-zero:
     * the renderer flushed what it needed and no longer holds those blocks
     * (it takes them from local memory again); the GS neither flushes nor
     * notifies. Zero: the usual path (flush_blocks, changed). */
    int (*host_pages)(void* user, uint32_t block_lo, uint32_t block_hi, const uint32_t* full, uint32_t n);
    /* optional (DEC-166): a local -> host read of a small rectangle (w * h
     * <= 64 pixels, PSMCT32 or PSMZ32, no wrap at 2048) from the renderer's
     * own copy of the buffer, pending primitives drawn first. Non-zero: out
     * holds the pixels, row by row, the values local memory would have
     * after a flush. Zero: the usual path (flush_blocks, local memory). */
    int (*read_rect)(void* user, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t* out);
    void* user;
    /* optional (DEC-199): panels laid over the picture captured (rgba not
     * NULL), on a grid of w x h pixels (w: the picture's width; h: its height,
     * or the buffer's lines): panel i (0, 1, ... up to PS2_GS_OVERLAYS - 1)
     * at rect (x, y, width, height; inside the grid), pixels R G B A bytes,
     * rows `stride` apart. 0: no panel i. The buffers of the game stay as
     * they are. FR : panneaux poses sur l'image montree seulement. */
    int (*overlay)(void* user, int i, uint32_t w, uint32_t h, const uint32_t** px, uint32_t* stride, uint32_t rect[4]);
    void* overlay_user;

    /* counters */
    uint64_t prims, reg_writes, image_qwords, packets;
    uint64_t unsupported[PS2_GSU_COUNT];
} Ps2Gs;

/* Initialises the state; vram must hold PS2_GS_VRAM_WORDS words (zeroed). */
void ps2_gs_init(Ps2Gs* gs, uint32_t* vram);

/* Writes a general register (A+D, REGLIST, PACKED after conversion). */
void ps2_gs_write(Ps2Gs* gs, uint32_t addr, uint64_t v);

/* Feeds n quadwords of GIF stream (16 bytes each, little-endian). Returns
 * the number of quadwords consumed; stops after a tag with EOP has been
 * fully processed (the remaining quadwords belong to the next packet). */
size_t ps2_gs_gif(Ps2Gs* gs, const uint8_t* qw, size_t n);
/* True if no tag is in progress (between packets). */
int ps2_gs_gif_idle(const Ps2Gs* gs);

/* Packet boundaries of a GIF stream without its effects: the same tag
 * bookkeeping as ps2_gs_gif (NLOOP, FLG, NREG, EOP), nothing written, plus
 * the CSR events the stream raises (A+D writes to SIGNAL and FINISH, the
 * only register writes that set them). Used where the stream is produced on
 * one thread and consumed on another (PATH1 XGKICK needs to know where its
 * packet ends, CSR reads need SIGNAL/FINISH without waiting for drawing).
 * Must stay in step with ps2_gs_gif: tests/gs/test_pipe.c compares the two
 * on random streams. */
typedef struct Ps2GifScan {
    int active, eop;
    uint32_t flg, nreg, loops_left, reg_index, regs_left;
    uint64_t regs;
    uint32_t events; /* as Ps2Gs.csr_events (bits 0..1); the owner clears them on CSR writes */
} Ps2GifScan;
/* Same return value as ps2_gs_gif for the same stream and state. */
size_t ps2_gif_scan(Ps2GifScan* s, const uint8_t* qw, size_t n);
/* State after the last call: a packet with EOP has just ended. */
static inline int ps2_gif_scan_ended(const Ps2GifScan* s) { return !s->active && s->eop; }

/* Privileged register access (offset from 0x12000000, 64-bit). */
void ps2_gs_priv_write(Ps2Gs* gs, uint32_t off, uint64_t v);
/* Data-path part of a CSR write: clears SIGNAL/FINISH, RESET. ps2_gs_priv_write
 * of CSR is this plus clearing csr_sys. */
void ps2_gs_csr_stream(Ps2Gs* gs, uint64_t v);
uint64_t ps2_gs_priv_read(const Ps2Gs* gs, uint32_t off);
/* CSR as read: data-path events (bits 0..1), kernel events (2..4), FIELD. */
uint64_t ps2_gs_csr_value(uint32_t events, uint32_t sys, uint32_t field);
int ps2_gs_priv_valid(uint32_t off);

/* Word index in local memory of pixel (x, y) of a PSMCT32/24 buffer whose
 * base is bp (in 64-word blocks) and width bw (in 64-pixel units). */
uint32_t ps2_gs_addr32(uint32_t bp, uint32_t bw, uint32_t x, uint32_t y);

/* Pixel access in any defined storage format (ps2_gs_psm_valid). bp is in
 * 64-word blocks, bw in 64-pixel units; coordinates are taken modulo 2048.
 * Read returns the stored field (32, 24, 16, 8 or 4 bits); write changes
 * only that field (PSMCT24/Z24 keep bits 24..31, PSMT8H/4HL/4HH change only
 * their bits of a PSMCT32 word). Undefined PSM: read 0, write ignored. */
int ps2_gs_psm_valid(uint32_t psm);
/* Line primitive (type 1) as two triangles (type 3) covering a parallelogram
 * one pixel thick along the minor axis, so that the triangle rules draw one
 * pixel per step of the major axis, the end point excluded (to confirm against
 * the console). Attributes are those of the end vertices; the last vertex of
 * both triangles comes from the kick vertex (flat colour). Returns 0 for a
 * line of zero length (nothing drawn). DEC-089.
 * FR : une ligne GS devient deux triangles (parallélogramme d'un pixel
 * d'épaisseur) ; les deux rendus (GPU et CPU) les dessinent comme les autres. */
int ps2_gs_line_triangles(const Ps2GsPrim* line, Ps2GsPrim out[2]);
uint32_t ps2_gs_psm_bits(uint32_t psm); /* bits per pixel in transfers: 32, 24, 16, 8, 4; 0 if undefined */
/* Colour of CLUT entry `index` for a texture with TEX0 value tex0 (CPSM,
 * CSA): PSMCT32 entries as R,G,B,A 8 bits each; 16-bit entries returned
 * raw in bits 0..15 (the caller expands them with TEXA). */
uint32_t ps2_gs_clut_entry(const Ps2Gs* gs, uint64_t tex0, uint32_t index);

/* Word index holding the pixel (0 if the PSM is undefined). */
uint32_t ps2_gs_word(uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y);
uint32_t ps2_gs_read_pixel(const uint32_t* vram, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y);
/* ISSUE-120: n pixels of row y from x0, as ps2_gs_read_pixel gives them
 * (whole rows of PSMCT32 / PSMT8 / PSMT4 through the transfer tables). */
void ps2_gs_read_row(const uint32_t* vram, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x0, uint32_t y, uint32_t n, uint32_t* out);
void ps2_gs_write_pixel(uint32_t* vram, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t v);

/* Local->host transfer (TRXDIR = 1, DEC-050): writes up to `qwords`
 * quadwords of the source rectangle (BITBLTBUF SBP/SBW/SPSM, TRXPOS
 * SSAX/SSAY, TRXREG) into out, pixels row by row, packed from the low end
 * like host->local data; the last quadword is padded with zeros. Returns the
 * number of quadwords written (0 when no read is in progress). */
size_t ps2_gs_trx_read(Ps2Gs* gs, uint8_t* out, size_t qwords);

/* Displayed picture of the PCRTC: the circuit selected by PMODE (circuit 1
 * if both, PS2_GSU_MERGE counted), read from DISPFB/DISPLAY. Writes width
 * and height; if rgba is non-NULL and holds at least max_pixels pixels,
 * fills it with R,G,B,255 bytes. Returns 0 if no circuit is enabled or the
 * format is unsupported. Interlaced field mode (SMODE2 INT = FFMD = 1): each
 * framebuffer line fills two picture lines (it is one line of one field),
 * and the even field (CSR FIELD = 0) is shown one picture line lower than
 * the odd one, as the television places it ⚠ (direction measured on the
 * game, DEC-057): games that draw each field half a line apart
 * (SLPS-25174) then show a still picture instead of one that moves up and
 * down by a line at every field (DEC-057). ps2_gs_display uses the GS's
 * current CSR FIELD; ps2_gs_display_field takes it from the caller (field of
 * the VBLANK being shown, when the GS runs on another thread). */
int ps2_gs_display(Ps2Gs* gs, uint8_t* rgba, size_t max_pixels, uint32_t* width, uint32_t* height);
int ps2_gs_display_field(Ps2Gs* gs, uint8_t* rgba, size_t max_pixels, uint32_t* width, uint32_t* height, uint32_t field);

#ifdef __cplusplus
}
#endif
#endif
