/* FR : Fichiers du disque GameCube de Budokai : textures #ACT et .tpl, bannière .bnr, modèles #ACO/#ACG (structure), paquets #ACB, identification des types. */
/* Files of Dragon Ball Z Budokai on GameCube (GD7E70, GZBJB2). Big-endian.
 * Layouts found by reading the two discs (every #ACT, .tpl, .bnr, #ACO and
 * #ACB of both decoded or walked by the real-disc test), not documented
 * by the developer; ⚠ marks the fields whose meaning is guessed.
 *
 * #ACT (textures, GameCube counterpart of the PS2 #AMT): +0x00 "#ACT",
 *   +0x10 u32 count, +0x14 u32 0x20 (table), +0x20 count x u32 offset of
 *   each texture's 0x30-byte header (0 = empty slot). Header:
 *   +0x00 u32 index (0, or the slot in the "@" files of the Japanese disc),
 *   +0x04 u32 ⚠ flags (0x60, 0x40, 0x21, 0x161...), +0x08 u32 GX format,
 *   +0x0c u16 / +0x0e u16 log2 of width / height (rounded down),
 *   +0x10 u16 width, +0x12 u16 height, +0x14 u32 offset of the pixels,
 *   +0x18 u32 their bytes (0 in the Japanese "@" files: computed),
 *   +0x1c u32 1 if a palette follows, +0x20 u32 TLUT format, +0x24 u32
 *   offset of the palette, +0x28 u32 its bytes (0 in the "@" files),
 *   +0x2c u32 extra mipmap levels (0-10; ⚠ other values in the "@" files
 *   are not a count and are ignored). Offsets are from the archive start.
 * .tpl (Nintendo): u32 0x0020AF30, u32 count, u32 table offset; table of
 *   {u32 image header, u32 palette header}; image header {u16 height,
 *   u16 width, u32 format, u32 data, ...}; palette header {u16 entries,
 *   u8, u8, u32 format, u32 data}.
 * .bnr: "BNR1" (one language) or "BNR2" (six), 96 x 32 RGB5A3 picture at
 *   0x20, then per language 0x140 bytes: short name (0x20), short maker
 *   (0x20), name (0x40), maker (0x40), description (0x80). Text is
 *   Shift-JIS on Japanese discs, Windows-1252 otherwise.
 * #ACO (models, counterpart of the PS2 #AMO, same header fields): +0x10
 *   u32 bones, +0x14 u32 offset of the bone table (0x20 bytes per bone),
 *   +0x18 u32 parts, +0x1c u32 offset of the parts' offsets (u32 each,
 *   "#ACG" blocks), +0x20 u32 names, +0x24 u32 offset of the names (32
 *   bytes each, NUL-padded ASCII). Bone record (8 u32): +0x00 index,
 *   +0x04 offset of the bone's data block (0x1F0 bytes each at the end of
 *   the file on GameCube, 0x20 bytes after the bone table on PS2; ⚠ content
 *   not decoded), +0x08 first child, +0x0c next sibling, +0x10 parent
 *   (offsets of bone records from the file start, 0 = none: same tree as
 *   the PS2 model, checked on Goku gok00.aco against the PS2 #AMO).
 * #ACG (one part): +0x10 u32 count, +0x14 u32 offset of count records of
 *   0x50 bytes (rotation quaternion, translation, scale as floats, then
 *   offsets of the vertex data; same record layout as the PS2 #AMG),
 *   +0x18 u32 ⚠ kind (4: whole body, 1: piece), +0x1c u32 offset of count
 *   names (32 bytes). The vertex data after the records is NOT the PS2
 *   layout (no VIF packets): ⚠ not decoded.
 * #ACB (bundle): starts with "#AMB" like the PS2 one: +0x10 u32 count,
 *   +0x14 u32 offset of 16-byte entries {u32 offset, u32 size, u32 kind,
 *   u32 index} (offsets from the bundle start). */
#ifndef GC_FORMATS_H
#define GC_FORMATS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GC_ACT_MAX_TEXTURES 4096u
#define GC_TPL_MAX_TEXTURES 1024u
#define GC_ACO_MAX_PARTS 256u
#define GC_ACO_MAX_BONES 1024u
#define GC_ACO_MAX_NAMES 1024u
#define GC_ACB_MAX_FILES 4096u

/* One texture of an #ACT or a .tpl: where its data is and how to decode it. */
typedef struct GcTexInfo {
    uint32_t fmt, w, h;
    uint32_t pix, pix_size;     /* level 0 bytes (pix_size may include mipmaps) */
    uint32_t mips;              /* extra mipmap levels (0 if unknown) */
    uint32_t has_pal, tlut_fmt, pal, pal_entries;
    uint32_t flags;             /* #ACT +0x04 (⚠ unknown meaning) */
} GcTexInfo;

/* #ACT: 1 if data is a valid one (every present texture checked); *count
 * = slots (some may be empty). */
int gc_act_check(const uint8_t* data, size_t size, uint32_t* count);
/* Texture i: 1 if present and valid, 0 for an empty slot or a bad one. */
int gc_act_texture(const uint8_t* data, size_t size, uint32_t i, GcTexInfo* t);

/* .tpl: same contract. */
int gc_tpl_check(const uint8_t* data, size_t size, uint32_t* count);
int gc_tpl_texture(const uint8_t* data, size_t size, uint32_t i, GcTexInfo* t);

/* Decodes level 0 of t (from gc_act_texture / gc_tpl_texture on the same
 * data) to t->w * t->h RGBA pixels. 1 if done. */
int gc_tex_info_decode(const uint8_t* data, size_t size, const GcTexInfo* t, uint8_t* rgba);

#define GC_BNR_W 96u
#define GC_BNR_H 32u
typedef struct GcBannerText {
    char short_name[0x21], short_maker[0x21], name[0x41], maker[0x41], description[0x81]; /* raw bytes, NUL-terminated */
} GcBannerText;
typedef struct GcBanner {
    int version;                /* 1 or 2 */
    uint32_t languages;         /* 1 (BNR1) or 6 (BNR2: English, German, French, Spanish, Italian, Dutch) */
    GcBannerText text[6];
} GcBanner;
/* 1 if data is a BNR1 / BNR2 banner. */
int gc_bnr_read(const uint8_t* data, size_t size, GcBanner* b);
/* The 96 x 32 picture as RGBA (96*32*4 bytes). */
int gc_bnr_picture(const uint8_t* data, size_t size, uint8_t* rgba);

typedef struct GcAco {
    uint32_t bones, bone_table;
    uint32_t parts;
    uint32_t part[GC_ACO_MAX_PARTS];    /* offsets of the #ACG blocks (0: none) */
    uint32_t names, name_table;
} GcAco;
/* 1 if data is an #ACO whose tables (and #ACG magics) stay inside it. */
int gc_aco_read(const uint8_t* data, size_t size, GcAco* m);
/* Name i, NUL-terminated copy into out[33]; 0 if out of range. */
int gc_aco_name(const uint8_t* data, size_t size, const GcAco* m, uint32_t i, char out[33]);
/* Bone i: its 8 words (index, data block, child, sibling, parent, 3 x ⚠ unknown). */
int gc_aco_bone(const uint8_t* data, size_t size, const GcAco* m, uint32_t i, uint32_t out[8]);
/* Bytes of part i, up to the next part or the end of the file. */
uint32_t gc_aco_part_size(size_t size, const GcAco* m, uint32_t i);

typedef struct GcAcg {
    uint32_t count, records, kind, name_table; /* offsets from the #ACG start */
} GcAcg;
/* data/size: the #ACG block (from its magic to its end). */
int gc_acg_read(const uint8_t* data, size_t size, GcAcg* g);
int gc_acg_name(const uint8_t* data, size_t size, const GcAcg* g, uint32_t i, char out[33]);

typedef struct GcAcbFile {
    uint32_t offset, size, kind, index;
} GcAcbFile;
/* Files of an #ACB (at most max written); the number, 0 if not valid. */
uint32_t gc_acb_read(const uint8_t* data, size_t size, GcAcbFile* files, uint32_t max);

/* What a file of the disc is. */
typedef enum GcKind {
    GC_KIND_UNKNOWN = 0,
    GC_KIND_ACT,        /* textures */
    GC_KIND_ACO,        /* model */
    GC_KIND_ACB,        /* bundle (#AMB) */
    GC_KIND_GAME_OTHER, /* other "#Axx" / "#Cxx" / "#SPX" containers of the game (not decoded) */
    GC_KIND_TPL,
    GC_KIND_BNR,
    GC_KIND_ADX,        /* CRI ADX sound */
    GC_KIND_MUSYX,      /* MusyX sound data (.pool .proj .samp .sdir .song): no magic, by name */
    GC_KIND_SCEI_SOUND, /* PS2 sound banks left on the disc (.hd / .sq "IECS", .bd) */
    GC_KIND_COUNT
} GcKind;
/* Kind from the first bytes (head, n of them) and the name; *by_magic
 * (may be NULL) = 1 if the bytes prove it, 0 if only the name does. */
GcKind gc_identify(const char* name, const uint8_t* head, size_t n, uint64_t size, int* by_magic);
const char* gc_kind_name(GcKind k); /* French */

#ifdef __cplusplus
}
#endif
#endif
