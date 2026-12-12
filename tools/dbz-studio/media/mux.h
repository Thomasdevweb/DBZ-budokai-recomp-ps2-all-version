/* FR : Conteneurs vidéo écrits par le projet (MKV, AVI, MP4) : vidéo MPEG-1 recopiée sans réencodage, son PCM 16 bits (DEC-137). */
/* Video containers written by the project for the SFD movies: the MPEG-1
 * video access units are copied as they are (no re-encoding, no loss) and
 * the sound is 16-bit PCM (the movie's ADX decoded). B-frames: Matroska
 * gets each block's presentation time, MP4 composition offsets with an
 * edit list, AVI the decode order (as MPEG-1 in AVI is usually stored).
 * The whole file is built in memory, then written. */
#ifndef DBZ_MUX_H
#define DBZ_MUX_H

#include "sfd.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { MUX_MKV = 0, MUX_AVI = 1, MUX_MP4 = 2 };

typedef struct MuxInput {
    const uint8_t* es;          /* MPEG-1 video elementary stream */
    const SfdVideo* video;      /* its index */
    const int16_t* pcm;         /* interleaved, may be NULL (no sound) */
    uint32_t frames, rate, channels; /* sound */
    const char* app;            /* writing application, e.g. "DBZ Studio 0.2.0" */
} MuxInput;

enum { MUX_OK = 0, MUX_E_ARG = -1, MUX_E_MEMORY = -2, MUX_E_TOO_LARGE = -3, MUX_E_WRITE = -4 };
const char* mux_error_text(int code); /* French */

/* Builds the container in memory (*out malloc'd, free() it). */
int mux_build(int kind, const MuxInput* in, uint8_t** out, size_t* out_size);
/* Builds and writes to path (UTF-8). */
int mux_write_file(int kind, const MuxInput* in, const char* path);
const char* mux_extension(int kind); /* "mkv", "avi", "mp4" */

#ifdef __cplusplus
}
#endif
#endif
