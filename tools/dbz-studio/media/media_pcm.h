/* FR : Son PCM 16 bits commun aux formats du studio (ADX, WAV, FLAC, MP3), points de boucle, empreinte MD5. */
/* 16-bit PCM shared by the studio's audio formats, with loop points. */
#ifndef DBZ_MEDIA_PCM_H
#define DBZ_MEDIA_PCM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Largest sound accepted (sample frames x channels): 2^28 values = 512 MiB
 * of 16-bit PCM, far above any game sound; guards malformed headers. */
#define MEDIA_PCM_MAX_VALUES (1u << 28)

typedef struct MediaPcm {
    uint32_t rate;
    uint32_t channels;
    uint32_t frames;     /* sample frames (samples per channel) */
    int16_t* pcm;        /* frames * channels, interleaved, malloc'd */
    int loop;            /* loop points known */
    uint32_t loop_start; /* first sample of the loop */
    uint32_t loop_end;   /* sample after the last one of the loop */
    uint32_t source_bits; /* bit depth of the source (16 if lossless here); 0 = lossy source (ADX, MP3) */
    int source_float;     /* the source was floating point */
} MediaPcm;

void media_pcm_free(MediaPcm* a);

/* MD5 (RFC 1321), used by FLAC's STREAMINFO. */
typedef struct MediaMd5 {
    uint32_t s[4];
    uint32_t k[64]; /* constants, computed per context (no shared state between threads) */
    uint64_t len;
    uint8_t buf[64];
} MediaMd5;
void media_md5_init(MediaMd5* m);
void media_md5_update(MediaMd5* m, const void* data, size_t n);
void media_md5_final(MediaMd5* m, uint8_t out[16]);

#ifdef __cplusplus
}
#endif
#endif
