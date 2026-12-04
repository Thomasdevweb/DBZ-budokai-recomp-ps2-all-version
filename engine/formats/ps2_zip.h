/* .zip archives (PKWARE APPNOTE), DEC-073: community texture packs.
 *
 * Reads the central directory of an archive held in memory, or (DEC-104)
 * of an archive left on disk: then only the directory is kept in memory
 * and each entry is read from the file when it is extracted (packs of
 * several GiB). ZIP64 records (archives over 4 GiB, or entries written past
 * 2 GiB by some tools) are read; each entry itself stays under 4 GiB. Extracts
 * entries stored (method 0) or deflated (method 8), CRC-32 checked.
 * Encryption, multi-disk archives and other methods are refused. Names are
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
    uint64_t local_offset;
    int is_dir;
} Ps2ZipEntry;

typedef struct Ps2Zip {
    const uint8_t* data; /* the archive in memory, or NULL: */
    char* path;          /* the archive on disk (malloc'd) */
    uint64_t size;
    Ps2ZipEntry* entries; /* malloc'd */
    uint32_t count;
} Ps2Zip;

/* 1 if the archive's directory was read (entries with names longer than 255
 * bytes are skipped). Free with ps2_zip_close. */
int ps2_zip_open(Ps2Zip* z, const uint8_t* data, size_t size);
/* DEC-104: the same for a file (UTF-8 path), read only where needed. */
int ps2_zip_open_file(Ps2Zip* z, const char* path);
void ps2_zip_close(Ps2Zip* z);
/* Entry i into a malloc'd buffer of e->size bytes (free() it); NULL if the
 * entry cannot be read, is larger than max_size, or fails its CRC. For an
 * archive on disk the file is opened for each call: callers on several
 * threads do not share a file position. */
uint8_t* ps2_zip_extract(const Ps2Zip* z, uint32_t i, size_t max_size);
int ps2_zip_safe_name(const char* name);

#ifdef __cplusplus
}
#endif
#endif
