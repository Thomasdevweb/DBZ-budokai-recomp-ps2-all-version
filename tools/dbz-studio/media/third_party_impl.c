/* FR : Implémentation unique des bibliothèques tierces du studio (pl_mpeg, minimp3), compilée sans avertissements (DEC-142). */
/* The single compilation unit of the studio's third-party decoders
 * (third_party/README.md): pl_mpeg (MPEG-1 video of the SFD movies) and
 * minimp3 (MP3). Their own code, unchanged; the project's wrappers are
 * mpeg_video.c and mp3_decode.c. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PL_MPEG_IMPLEMENTATION
#include "third_party/pl_mpeg.h"

#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3.h"
#include "third_party/minimp3_ex.h"

/* Project helper (not pl_mpeg's code; it needs pl_mpeg's private structures,
 * so it lives in this unit). FR : fin de flux complète pour un tampon en
 * mémoire. On a whole stream in fixed memory, plm_video_decode() stops one
 * picture early (it waits for a next picture start code, and the buffer is
 * not marked ended), and when the stream ends with B pictures it never
 * returns the last reference picture (the SFD movies of the game end with
 * P B B). This returns those pictures too, in display order. */
plm_frame_t* dbz_plm_video_decode_all(plm_video_t* self) {
    plm_frame_t* f = plm_video_decode(self);
    if (f) return f;
    if (self->buffer->mode == PLM_BUFFER_MODE_FIXED_MEM && !self->buffer->has_ended) {
        self->buffer->has_ended = TRUE; /* all the data is in the buffer */
        f = plm_video_decode(self);
        if (f) return f;
    }
    if (self->has_reference_frame && !self->assume_no_b_frames && plm_buffer_has_ended(self->buffer)) {
        self->has_reference_frame = FALSE;
        f = &self->frame_backward; /* the newest reference picture, not shown yet */
        f->time = self->time;
        self->frames_decoded++;
        self->time = (double)self->frames_decoded / self->framerate;
        return f;
    }
    return NULL;
}
