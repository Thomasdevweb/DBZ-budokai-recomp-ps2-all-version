/* FR : Encodeur et décodeur FLAC écrits pour le projet (sans dépendance), boucle en commentaires LOOPSTART / LOOPLENGTH. */
/* FLAC, own encoder and decoder (no libFLAC, no dr_flac).
 * Encoder: 16-bit input, fixed block size 4096, per channel the best of
 * constant / fixed predictor order 0..4 / verbatim, partitioned Rice
 * residual (partition order 0..8, exact bit count), stereo decorrelation
 * (independent, left-side, side-right, mid-side, smallest kept),
 * STREAMINFO with MD5, VORBIS_COMMENT with LOOPSTART / LOOPLENGTH when the
 * sound loops (the usual tags of game music rips).
 * Decoder: the whole format (fixed and variable block size, constant,
 * verbatim, fixed, LPC, wasted bits, Rice / Rice2 with escapes, every
 * channel assignment, 4..32 bits), frame CRC-16 checked, MD5 checked;
 * samples above 16 bits are rounded to 16 (source_bits says so). */
#ifndef DBZ_FLAC_CODEC_H
#define DBZ_FLAC_CODEC_H

#include "media_pcm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 0 and *out malloc'd (free() it) on success; -1 on bad input / memory. */
int flac_encode(const MediaPcm* a, uint8_t** out, size_t* out_size);

/* 0 on success. -1 and a French message in err otherwise. *md5_ok (if
 * not NULL): 1 checked and equal, 0 absent, -1 different. */
int flac_decode(const uint8_t* d, size_t n, MediaPcm* out, int* md5_ok, char* err, size_t err_size);

#ifdef __cplusplus
}
#endif
#endif
