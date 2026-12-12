/* FR : Lecture et écriture WAV (RIFF) : PCM 8/16/24/32 bits et flottant en lecture, 16 bits en écriture, boucle « smpl ». */
/* WAV (RIFF WAVE) reader and writer.
 * Read: PCM 8 / 16 / 24 / 32 bits, IEEE float 32 / 64, WAVE_FORMAT_EXTENSIBLE
 * of those; converted to 16-bit (source_bits / source_float say what was
 * lost); loop from the first "smpl" loop (its end is inclusive in WAV).
 * Write: 16-bit PCM, "smpl" chunk when the sound loops. */
#ifndef DBZ_WAV_IO_H
#define DBZ_WAV_IO_H

#include "media_pcm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 0 on success; otherwise -1 and a French message in err. */
int wav_read(const uint8_t* d, size_t n, MediaPcm* out, char* err, size_t err_size);

/* malloc'd file (free() it), *size its length; NULL if out of memory or
 * the sound is too large for RIFF (4 GiB). */
uint8_t* wav_write(const MediaPcm* a, size_t* size);

#ifdef __cplusplus
}
#endif
#endif
