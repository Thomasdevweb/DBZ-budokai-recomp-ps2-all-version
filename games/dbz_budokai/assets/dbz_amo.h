/* FR : Modèles 3D (#AMO) et paquets (#AMB) du jeu : structure lue (os, parties #AMG, noms), sans la géométrie (DEC-102). */
/* Models "#AMO" and bundles "#AMB" of SLPS-25174 (DEC-102): structure only.
 *
 * #AMO (found on 398 of the 399 models of DATA_JP.AFS): +0x10 u32 bones,
 * +0x14 u32 offset of the bone table, +0x18 u32 parts, +0x1c u32 offset of
 * the parts' offsets (u32 each, "#AMG" blocks: geometry of the model at
 * one level of detail or one piece ⚠), +0x20 u32 names, +0x24 u32 offset
 * of the names (32 bytes each, NUL-padded ASCII: "X16G_BODY", ...).
 * An #AMG block holds one 0x50-byte record per bone (rotation quaternion,
 * translation, scale as floats, offsets of its vertex lists) and vertex
 * data (texture coordinates, positions and normals as 32-bit floats, in
 * lists per skinning weight) ⚠ not decoded yet: the geometry (triangle
 * order, weights) needs more analysis before it can be exported.
 *
 * #AMB: +0x10 u32 count, +0x14 u32 offset of a table of 16-byte entries
 * {u32 offset, u32 size, u32 kind, u32 index} (files inside: models,
 * textures, ...). */
#ifndef DBZ_AMO_H
#define DBZ_AMO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DBZ_AMO_MAX_PARTS 256
#define DBZ_AMO_MAX_NAMES 1024
#define DBZ_AMO_MAX_BONES 1024
#define DBZ_AMB_MAX_FILES 4096

typedef struct DbzAmo {
    uint32_t bones, bone_table;
    uint32_t parts;
    uint32_t part[DBZ_AMO_MAX_PARTS]; /* offsets of the #AMG blocks (0: none) */
    uint32_t names, name_table;
} DbzAmo;

/* 1 if data[0..size) is an #AMO whose tables stay inside it. */
int dbz_amo_read(const uint8_t* data, size_t size, DbzAmo* m);
/* Name i (32 bytes, NUL-terminated copy into out[33]); 0 if out of range. */
int dbz_amo_name(const uint8_t* data, size_t size, const DbzAmo* m, uint32_t i, char out[33]);
/* Size of part i: up to the next part (or the names / the end). */
uint32_t dbz_amo_part_size(size_t size, const DbzAmo* m, uint32_t i);

typedef struct DbzAmbFile {
    uint32_t offset, size, kind, index;
} DbzAmbFile;

/* Files of an #AMB (at most max written); the number, 0 if not a valid one. */
uint32_t dbz_amb_read(const uint8_t* data, size_t size, DbzAmbFile* files, uint32_t max);

#ifdef __cplusplus
}
#endif
#endif
