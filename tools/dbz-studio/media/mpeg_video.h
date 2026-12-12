/* FR : Décodage des images MPEG-1 des SFD (pl_mpeg) : images RGBA dans l'ordre d'affichage, retour au début, saut (DEC-142). */
/* MPEG-1 video pictures of the SFD movies, decoded by pl_mpeg
 * (third_party/README.md) from the elementary stream that sfd_demux()
 * extracted: RGBA pictures in display order. Seeking goes back to the start
 * and decodes forward without converting the skipped pictures. */
#ifndef DBZ_MPEG_VIDEO_H
#define DBZ_MPEG_VIDEO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MpegVideo MpegVideo;

/* es[0..n) must stay valid while the decoder is used. NULL if no sequence
 * header can be read. */
MpegVideo* mpeg_video_open(const uint8_t* es, size_t n);
void mpeg_video_close(MpegVideo* v);
uint32_t mpeg_video_width(const MpegVideo* v);
uint32_t mpeg_video_height(const MpegVideo* v);
double mpeg_video_fps(const MpegVideo* v);
/* Next picture in display order into rgba (width * height * 4 bytes, alpha
 * set to 255); its index (0-based) in *index. 0 at the end of the stream. */
int mpeg_video_next(MpegVideo* v, uint8_t* rgba, uint32_t* index);
/* Skips pictures without converting them until the next call of
 * mpeg_video_next returns picture `index` (rewinds if it is behind). 0 if
 * the stream ends before. */
int mpeg_video_seek(MpegVideo* v, uint32_t index);

#ifdef __cplusplus
}
#endif
#endif
