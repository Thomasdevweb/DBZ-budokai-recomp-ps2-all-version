/* FR : Images MPEG-1 des SFD par pl_mpeg, dans l'ordre d'affichage. */
#include "mpeg_video.h"

#include <stdio.h>

#include "third_party/pl_mpeg.h"

#include <stdlib.h>
#include <string.h>

/* third_party_impl.c: whole-stream decode (the last pictures included) */
plm_frame_t* dbz_plm_video_decode_all(plm_video_t* self);

struct MpegVideo {
    const uint8_t* es; /* the caller's stream: only read, never changed */
    size_t n, fed;     /* bytes given to pl_mpeg so far */
    plm_buffer_t* buf;
    plm_video_t* dec;
    uint32_t next; /* index of the picture the next decode returns */
    uint32_t w, h;
    double fps;
};

/* pl_mpeg moves unread bytes inside its buffer (plm_buffer_discard_read_bytes,
 * also on a "fixed memory" buffer, which would change the caller's data and
 * copy the rest of the stream at every picture): it gets the stream in 64 KiB
 * pieces in a buffer of its own. FR : flux donné par morceaux. */
static void feed(plm_buffer_t* b, void* user) {
    MpegVideo* v = (MpegVideo*)user;
    if (v->fed >= v->n) {
        plm_buffer_signal_end(b);
        return;
    }
    size_t k = v->n - v->fed;
    if (k > 65536) k = 65536;
    plm_buffer_write(b, (uint8_t*)(v->es + v->fed), k);
    v->fed += k;
    if (v->fed >= v->n) plm_buffer_signal_end(b);
}

MpegVideo* mpeg_video_open(const uint8_t* es, size_t n) {
    if (!es || n < 12) return NULL;
    MpegVideo* v = (MpegVideo*)calloc(1, sizeof *v);
    if (!v) return NULL;
    v->es = es;
    v->n = n;
    v->buf = plm_buffer_create_with_capacity(256 * 1024);
    if (v->buf) plm_buffer_set_load_callback(v->buf, feed, v);
    v->dec = v->buf ? plm_video_create_with_buffer(v->buf, 1) : NULL;
    if (!v->dec || !plm_video_has_header(v->dec)) {
        mpeg_video_close(v);
        return NULL;
    }
    v->w = (uint32_t)plm_video_get_width(v->dec);
    v->h = (uint32_t)plm_video_get_height(v->dec);
    v->fps = plm_video_get_framerate(v->dec);
    if (!v->w || !v->h || v->w > 4096 || v->h > 4096) {
        mpeg_video_close(v);
        return NULL;
    }
    return v;
}

void mpeg_video_close(MpegVideo* v) {
    if (!v) return;
    if (v->dec) plm_video_destroy(v->dec); /* destroys the buffer too */
    else if (v->buf) plm_buffer_destroy(v->buf);
    free(v);
}

uint32_t mpeg_video_width(const MpegVideo* v) { return v ? v->w : 0; }
uint32_t mpeg_video_height(const MpegVideo* v) { return v ? v->h : 0; }
double mpeg_video_fps(const MpegVideo* v) { return v ? v->fps : 0; }

int mpeg_video_next(MpegVideo* v, uint8_t* rgba, uint32_t* index) {
    if (!v) return 0;
    plm_frame_t* f = dbz_plm_video_decode_all(v->dec);
    if (!f) return 0;
    if (f->width != v->w || f->height != v->h) return 0; /* size change: not in the game's movies */
    const size_t px = (size_t)v->w * v->h;
    for (size_t i = 0; i < px; ++i) rgba[4 * i + 3] = 255;
    plm_frame_to_rgba(f, rgba, (int)(v->w * 4));
    if (index) *index = v->next;
    ++v->next;
    return 1;
}

int mpeg_video_seek(MpegVideo* v, uint32_t index) {
    if (!v) return 0;
    if (index < v->next) {
        v->fed = 0; /* the ring buffer restarts empty: feed from the start again */
        plm_video_rewind(v->dec);
        v->next = 0;
    }
    while (v->next < index) {
        if (!dbz_plm_video_decode_all(v->dec)) return 0;
        ++v->next;
    }
    return 1;
}
