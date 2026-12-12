/* FR : Lecture des MP3 (minimp3) en PCM 16 bits pour le studio (DEC-142). */
#ifndef DBZ_MP3_DECODE_H
#define DBZ_MP3_DECODE_H

#include "media_pcm.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Decodes a whole MP3 file (MPEG-1/2 layer III, also layers I/II) into out
 * (out->source_bits = 0: lossy source). 0 on success, else -1 and a French
 * message in err. Bounded by MEDIA_PCM_MAX_VALUES. */
int mp3_decode(const uint8_t* d, size_t n, MediaPcm* out, char* err, size_t err_size);

#ifdef __cplusplus
}
#endif
#endif
