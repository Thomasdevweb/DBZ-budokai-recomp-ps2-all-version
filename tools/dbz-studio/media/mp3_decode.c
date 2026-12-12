/* FR : Lecture des MP3 par minimp3 (domaine public), sortie PCM 16 bits. */
#include "mp3_decode.h"

#include "third_party/minimp3.h"
#include "third_party/minimp3_ex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int mp3_decode(const uint8_t* d, size_t n, MediaPcm* out, char* err, size_t err_size) {
    memset(out, 0, sizeof *out);
    if (!d || !n) {
        snprintf(err, err_size, "fichier vide");
        return -1;
    }
    mp3dec_t dec;
    mp3dec_file_info_t info;
    memset(&info, 0, sizeof info);
    if (mp3dec_load_buf(&dec, d, n, &info, NULL, NULL) || !info.buffer || !info.samples || info.channels < 1 || info.channels > 2 || info.hz <= 0) {
        free(info.buffer);
        snprintf(err, err_size, "aucune trame MP3 lisible");
        return -1;
    }
    if (info.samples > MEDIA_PCM_MAX_VALUES) {
        free(info.buffer);
        snprintf(err, err_size, "son trop long");
        return -1;
    }
    out->rate = (uint32_t)info.hz;
    out->channels = (uint32_t)info.channels;
    out->frames = (uint32_t)(info.samples / (size_t)info.channels);
    out->pcm = info.buffer; /* malloc'd int16 interleaved (MINIMP3_FLOAT_OUTPUT not defined) */
    out->source_bits = 0;
    return 0;
}
