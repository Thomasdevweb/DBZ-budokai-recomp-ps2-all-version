/* C interface to the disc image for the native runtime (DEC-019): the
 * native IOP services (loadfile, cdvdfsv, fileio) look files up and read
 * sectors through it. Built on the ISO 9660 reader (iso9660.hpp); read
 * only, the original image is never modified. */
#ifndef PS2_DISC_H
#define PS2_DISC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2Disc Ps2Disc;

/* Opens and validates an image; NULL on error (message in err). */
Ps2Disc* ps2_disc_open(const char* iso_path, char* err, size_t err_size);
void ps2_disc_close(Ps2Disc* d);
/* Case-insensitive lookup of "/DIR/NAME.EXT" (no ";1"); 1 if found (file, not directory). */
int ps2_disc_find(Ps2Disc* d, const char* path, uint32_t* lsn, uint32_t* size);
/* Reads `count` 2048-byte sectors from `lsn`; 1 on success, 0 if out of the volume. */
int ps2_disc_read(Ps2Disc* d, uint32_t lsn, uint32_t count, uint8_t* out);
/* Number of 2048-byte sectors in the volume. */
uint32_t ps2_disc_sectors(Ps2Disc* d);

#ifdef __cplusplus
}
#endif
#endif
