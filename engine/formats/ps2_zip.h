/* .zip archives (PKWARE APPNOTE), DEC-073: community texture packs.
 *
 * Reads the central directory of an archive held in memory and extracts
 * entries stored (method 0) or deflated (method 8), CRC-32 checked. ZIP64,
 * encryption, multi-disk archives and other methods are refused. Names are
 * returned as stored; ps2_zip_safe_name tells whether one may become a path
 * under an extraction folder (no absolute path, no "..", no drive letter, no
 * backslash, no control character). */
#ifndef PS2_ZIP_H
#define PS2_ZIP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2ZipEntry {
    char name[256];
    uint32_t method, crc, comp_size, size;
    uint32_t local_offset;
    int is_dir;
} Ps2ZipEntry;

typedef struct Ps2Zip {
    const uint8_t* data;
    size_t size;
    Ps2ZipEntry* entries; /* malloc'd */
    uint32_t count;
} Ps2Zip;

/* 1 if the archive's directory was read (entries with names longer than 255
 * bytes are skipped). Free with ps2_zip_close. */
int ps2_zip_open(Ps2Zip* z, const uint8_t* data, size_t size);
void ps2_zip_close(Ps2Zip* z);
/* Entry i into a malloc'd buffer of e->size bytes (free() it); NULL if the
 * entry cannot be read, is larger than max_size, or fails its CRC. */
uint8_t* ps2_zip_extract(const Ps2Zip* z, uint32_t i, size_t max_size);
int ps2_zip_safe_name(const char* name);

#ifdef __cplusplus
}
#endif
#endif
