/* FR : Disque GameCube (GCM) : en-tête boot.bin, région bi2.bin, table de fichiers (FST) gros-boutiste, lecture et extraction bornées. */
/* GameCube disc images (GCM, 1:1 dumps of the 1.4 GB mini DVD), read only.
 *
 * Layout (big-endian, PowerPC), checked on Budokai USA (GD7E70) and Japan
 * (GZBJB2):
 *   boot.bin at 0: +0x00 game code (4 chars: console 'G', 2-char game,
 *   region letter), +0x04 maker (2 chars), +0x06 disc number, +0x07
 *   version, +0x08 audio streaming, +0x09 stream buffer size, +0x1C magic
 *   0xC2339F3D, +0x20 game name (0x3E0 bytes, ASCII or Shift-JIS),
 *   +0x420 offset of the main executable (DOL), +0x424 FST offset,
 *   +0x428 FST size, +0x42C FST maximum size.
 *   bi2.bin at 0x440: +0x18 region (0 Japan, 1 USA, 2 Europe).
 *   FST: N entries of 12 bytes then the names (NUL-terminated). Entry:
 *   u8 type (0 file, 1 directory), u24 name offset, u32 file offset on
 *   the disc / parent directory index, u32 file size / index of the first
 *   entry after the directory. Entry 0 is the root; its last word is N.
 * The disc is never loaded whole: every read goes through a callback.
 * Every offset and size from the disc is checked before use. */
#ifndef GC_DISC_H
#define GC_DISC_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GC_DISC_MAGIC 0xC2339F3Du
#define GC_DISC_HEADER_SIZE 0x440u
#define GC_DISC_MAX_ENTRIES 200000u      /* Budokai: 5 512 */
#define GC_DISC_MAX_FST (16u << 20)      /* Budokai: 126 806 bytes */
#define GC_DISC_PATH_MAX 512u

enum { GC_REGION_JAPAN = 0, GC_REGION_USA = 1, GC_REGION_EUROPE = 2, GC_REGION_UNKNOWN = 0xff };

/* Reads size bytes at offset into dst; returns 1 on success, 0 otherwise. */
typedef int (*GcReadFn)(void* user, uint64_t offset, void* dst, size_t size);

typedef struct GcDiscHeader {
    char game_id[7];        /* "GD7E70": game code + maker, NUL-terminated */
    char game_code[5];      /* "GD7E" */
    char maker[3];          /* "70" */
    uint8_t disc_number, version, audio_streaming, stream_buffer;
    char title[0x3E1];      /* raw bytes up to the first NUL (encoding: see gc_region_text_is_sjis) */
    uint32_t dol_offset, fst_offset, fst_size, fst_max;
    uint8_t region;         /* bi2.bin +0x18 if read, else GC_REGION_UNKNOWN */
} GcDiscHeader;

typedef struct GcFstEntry {
    uint32_t name;          /* offset in the names */
    uint32_t a;             /* file: offset on the disc; directory: parent index */
    uint32_t b;             /* file: size; directory: first index after it */
    uint32_t parent;        /* directory holding it (computed, 0 = root) */
    uint8_t is_dir;
} GcFstEntry;

typedef struct GcDisc {
    GcDiscHeader h;
    uint64_t disc_size;
    uint32_t count;         /* entries, root included */
    GcFstEntry* e;
    char* names;            /* names table (always ends with a NUL) */
    uint32_t names_size;
    GcReadFn read;
    void* user;
} GcDisc;

/* 1 if the first 0x20 bytes carry the GameCube magic at 0x1C. */
int gc_disc_probe(const uint8_t* head, size_t size);
/* Parses boot.bin (size >= 0x440); bi2 (may be NULL) gives the region.
 * 1 if the magic is present and the fields are plausible. */
int gc_disc_parse_header(const uint8_t* boot, size_t size, const uint8_t* bi2, size_t bi2_size, GcDiscHeader* h);
/* Region from the 4th letter of the game code: 'J' Japan, 'E' USA,
 * 'P' 'D' 'F' 'S' 'I' 'U' 'X' 'Y' Europe; GC_REGION_UNKNOWN otherwise. */
uint8_t gc_region_from_code(char letter);
const char* gc_region_name(uint8_t region); /* French: "Japon", "États-Unis", "Europe", "inconnue" */

/* Reads the header and the FST through read(user, ...). disc_size: bytes
 * of the image (every file must lie inside). 1 on success; on failure 0
 * and a French message in err (if not NULL). */
int gc_disc_open(GcDisc* d, GcReadFn read, void* user, uint64_t disc_size, char* err, size_t err_size);
void gc_disc_close(GcDisc* d);

/* Name of entry i ("" for the root). */
const char* gc_disc_name(const GcDisc* d, uint32_t i);
/* Full path "dir/sub/name" (no leading '/'); 0 if it does not fit. */
int gc_disc_path(const GcDisc* d, uint32_t i, char* out, size_t out_size);
/* Index of a path ("/a/b" or "a/b", case-insensitive ASCII); 0 for the
 * root ("" or "/"), -1 if absent. */
int64_t gc_disc_find(const GcDisc* d, const char* path);
/* Reads size bytes at offset inside file i; 0 if outside the file. */
int gc_disc_read(const GcDisc* d, uint32_t i, uint64_t offset, void* dst, size_t size);

/* Copies file i to out by chunks of 1 MiB. progress (may be NULL) gets
 * (done, total); a non-zero *cancel (may be NULL) stops the copy.
 * 1 done, 0 read or write error, -1 cancelled. */
int gc_disc_copy(const GcDisc* d, uint32_t i, FILE* out, void (*progress)(void* user, uint64_t done, uint64_t total),
                 void* progress_user, const volatile int* cancel);

/* Read callback over a FILE* opened in binary mode (64-bit offsets). */
int gc_stdio_read(void* file, uint64_t offset, void* dst, size_t size);

#ifdef __cplusplus
}
#endif
#endif
