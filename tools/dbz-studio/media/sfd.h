/* FR : Vidéos SFD (Sofdec) : démultiplexage du flux MPEG-1 système (vidéo MPEG-1, son ADX) et index des images (DEC-137). */
/* SFD movies (CRI Sofdec) as found on the Budokai 2 / 3 discs: an MPEG-1
 * system stream (packs 0x000001BA) carrying one MPEG-1 video stream (0xE0)
 * and ADX audio in streams 0xC0..0xC3 (the concatenated payload of such a
 * stream is a complete ADX file). Bounded parsing: the input is untrusted;
 * every length is checked, a damaged pack is skipped up to the next pack
 * start and counted.
 *
 * The video elementary stream is indexed into access units (one coded
 * picture with the sequence / GOP headers in front of it), with the
 * picture type and its display position (GOP base + temporal reference),
 * which the containers need for B-frames. No picture is decoded here. */
#ifndef DBZ_SFD_H
#define DBZ_SFD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SFD_MAX_AUDIO 4
#define SFD_MAX_INPUT (1u << 30)        /* 1 GiB: far above any game movie */
#define SFD_MAX_PICTURES (1u << 22)

typedef struct SfdBuf {
    uint8_t* p;
    size_t n, cap;
} SfdBuf;

typedef struct SfdStreams {
    SfdBuf video;                  /* MPEG-1 video elementary stream */
    SfdBuf audio[SFD_MAX_AUDIO];   /* stream 0xC0 + i: ADX bytes */
    int64_t video_pts;             /* first PTS (90 kHz), -1 if none */
    int64_t audio_pts[SFD_MAX_AUDIO];
    uint32_t packs, pes, resyncs, mpeg2_packs, other_streams;
} SfdStreams;

enum { SFD_OK = 0, SFD_E_ARG = -1, SFD_E_NOT_SFD = -2, SFD_E_MEMORY = -3, SFD_E_TOO_LARGE = -4, SFD_E_NO_VIDEO = -5, SFD_E_VIDEO = -6 };
const char* sfd_error_text(int code); /* French */

/* 1 if d starts like an MPEG system stream (pack start code). */
int sfd_probe(const uint8_t* d, size_t n);
/* Splits d into its streams (out is zeroed first). SFD_OK or an error. */
int sfd_demux(const uint8_t* d, size_t n, SfdStreams* out);
void sfd_streams_free(SfdStreams* s);

enum { SFD_PIC_I = 1, SFD_PIC_P = 2, SFD_PIC_B = 3, SFD_PIC_D = 4 };

typedef struct SfdPicture {
    uint32_t offset, size;     /* access unit in the elementary stream */
    uint32_t display;          /* display position (0-based) */
    uint8_t type;              /* SFD_PIC_* */
} SfdPicture;

typedef struct SfdVideo {
    uint32_t width, height;
    uint32_t rate_num, rate_den; /* pictures per second = num / den */
    uint32_t aspect_code, bitrate; /* bitrate in bits/s (0: variable / unknown) */
    uint32_t count;
    SfdPicture* pic;             /* in decode (stream) order */
    uint32_t seq_offset, seq_size; /* first sequence header (with its matrices) */
} SfdVideo;

/* Indexes an MPEG-1 video elementary stream. */
int sfd_video_index(const uint8_t* es, size_t n, SfdVideo* v);
void sfd_video_free(SfdVideo* v);

#ifdef __cplusplus
}
#endif
#endif
