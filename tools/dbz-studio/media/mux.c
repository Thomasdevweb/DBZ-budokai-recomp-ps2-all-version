/* FR : Écriture des conteneurs MKV, AVI et MP4 (vidéo MPEG-1 recopiée, son PCM 16 bits). */
#include "mux.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#endif

const char* mux_error_text(int code) {
    switch (code) {
    case MUX_OK: return "aucune erreur";
    case MUX_E_ARG: return "paramètre invalide";
    case MUX_E_MEMORY: return "mémoire insuffisante";
    case MUX_E_TOO_LARGE: return "vidéo trop grande pour ce conteneur";
    case MUX_E_WRITE: return "écriture du fichier impossible";
    default: return "erreur inconnue";
    }
}

const char* mux_extension(int kind) { return kind == MUX_AVI ? "avi" : kind == MUX_MP4 ? "mp4" : "mkv"; }

/* ---- growable byte buffer ---------------------------------------------- */
typedef struct W {
    uint8_t* p;
    size_t n, cap;
    int err;
} W;

static void w_bytes(W* w, const void* d, size_t n) {
    if (w->err) return;
    if (n > ((size_t)1 << 31) - w->n) { w->err = MUX_E_TOO_LARGE; return; }
    if (w->n + n > w->cap) {
        size_t cap = w->cap ? w->cap : 1 << 20;
        while (cap < w->n + n) cap *= 2;
        uint8_t* q = (uint8_t*)realloc(w->p, cap);
        if (!q) { w->err = MUX_E_MEMORY; return; }
        w->p = q;
        w->cap = cap;
    }
    if (d) memcpy(w->p + w->n, d, n);
    else memset(w->p + w->n, 0, n);
    w->n += n;
}
static void w_u8(W* w, unsigned v) { uint8_t b = (uint8_t)v; w_bytes(w, &b, 1); }
static void w_be16(W* w, unsigned v) { uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v}; w_bytes(w, b, 2); }
static void w_be24(W* w, uint32_t v) { uint8_t b[3] = {(uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; w_bytes(w, b, 3); }
static void w_be32(W* w, uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; w_bytes(w, b, 4); }
static void w_le16(W* w, unsigned v) { uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; w_bytes(w, b, 2); }
static void w_le32(W* w, uint32_t v) { uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; w_bytes(w, b, 4); }
static void w_fourcc(W* w, const char* s) { w_bytes(w, s, 4); }
static void put_be32(W* w, size_t at, uint32_t v) {
    if (w->err) return;
    w->p[at] = (uint8_t)(v >> 24); w->p[at + 1] = (uint8_t)(v >> 16); w->p[at + 2] = (uint8_t)(v >> 8); w->p[at + 3] = (uint8_t)v;
}
static void put_le32(W* w, size_t at, uint32_t v) {
    if (w->err) return;
    w->p[at] = (uint8_t)v; w->p[at + 1] = (uint8_t)(v >> 8); w->p[at + 2] = (uint8_t)(v >> 16); w->p[at + 3] = (uint8_t)(v >> 24);
}

/* ---- timing shared by the three containers ----------------------------- */
typedef struct Plan {
    const MuxInput* in;
    double frame_s;          /* seconds per picture */
    uint32_t display_count;  /* pictures in display order (max display + 1) */
    uint32_t audio_chunk;    /* sample frames per audio chunk (about one picture) */
} Plan;

static int plan(const MuxInput* in, Plan* p) {
    if (!in || !in->es || !in->video || !in->video->count || !in->video->rate_num) return 0;
    if (in->pcm && (!in->rate || !in->channels || in->channels > 8)) return 0;
    p->in = in;
    p->frame_s = (double)in->video->rate_den / (double)in->video->rate_num;
    uint32_t mx = 0;
    for (uint32_t i = 0; i < in->video->count; ++i)
        if (in->video->pic[i].display > mx) mx = in->video->pic[i].display;
    p->display_count = mx + 1;
    p->audio_chunk = in->pcm ? (uint32_t)((double)in->rate * p->frame_s + 0.5) : 0;
    if (in->pcm && !p->audio_chunk) p->audio_chunk = 1;
    return 1;
}
static uint32_t audio_chunks(const Plan* p) { return p->in->pcm ? (p->in->frames + p->audio_chunk - 1) / p->audio_chunk : 0; }

/* ---- Matroska ------------------------------------------------------------ */
static void e_id(W* w, uint32_t id) {
    if (id >= 0x1000000) w_be32(w, id);
    else if (id >= 0x10000) w_be24(w, id);
    else if (id >= 0x100) w_be16(w, id);
    else w_u8(w, id);
}
static void e_size(W* w, uint64_t n) { /* minimal vint, at most 8 bytes */
    int len = 1;
    while (len < 8 && n >= ((uint64_t)1 << (7 * len)) - 1) ++len;
    uint8_t b[8];
    for (int i = len - 1; i >= 0; --i) { b[i] = (uint8_t)n; n >>= 8; }
    b[0] |= (uint8_t)(0x80 >> (len - 1));
    w_bytes(w, b, (size_t)len);
}
static size_t e_open(W* w, uint32_t id) { /* size patched by e_close (8-byte vint) */
    e_id(w, id);
    const size_t at = w->n;
    w_bytes(w, NULL, 8);
    return at;
}
static void e_close(W* w, size_t at) {
    if (w->err) return;
    uint64_t n = w->n - at - 8;
    w->p[at] = 0x01;
    for (int i = 7; i >= 1; --i) { w->p[at + (size_t)i] = (uint8_t)n; n >>= 8; }
}
static void e_uint(W* w, uint32_t id, uint64_t v) {
    uint8_t b[8];
    int len = 0;
    do { b[7 - len++] = (uint8_t)v; v >>= 8; } while (v && len < 8);
    e_id(w, id);
    e_size(w, (uint64_t)len);
    w_bytes(w, b + 8 - len, (size_t)len);
}
static void e_uint8b(W* w, uint32_t id, uint64_t v) { /* fixed 8 bytes (patched later) */
    e_id(w, id);
    e_size(w, 8);
    for (int i = 7; i >= 0; --i) w_u8(w, (unsigned)(v >> (8 * i)));
}
static void e_float(W* w, uint32_t id, double d) {
    uint64_t v;
    memcpy(&v, &d, 8);
    e_id(w, id);
    e_size(w, 8);
    for (int i = 7; i >= 0; --i) w_u8(w, (unsigned)(v >> (8 * i)));
}
static void e_str(W* w, uint32_t id, const char* s) {
    const size_t n = strlen(s);
    e_id(w, id);
    e_size(w, n);
    w_bytes(w, s, n);
}
static void e_bin(W* w, uint32_t id, const void* d, size_t n) {
    e_id(w, id);
    e_size(w, n);
    w_bytes(w, d, n);
}

static void mkv_block(W* w, int track, int16_t rel_ms, int key, const uint8_t* d, size_t n) {
    e_id(w, 0xA3);
    e_size(w, 4 + (uint64_t)n);
    w_u8(w, 0x80 | (unsigned)track);
    w_be16(w, (uint16_t)rel_ms);
    w_u8(w, key ? 0x80 : 0x00);
    w_bytes(w, d, n);
}

static int build_mkv(const Plan* pl, W* w) {
    const MuxInput* in = pl->in;
    const SfdVideo* v = in->video;
    /* EBML header */
    size_t h = e_open(w, 0x1A45DFA3);
    e_uint(w, 0x4286, 1); e_uint(w, 0x42F7, 1); e_uint(w, 0x42F2, 4); e_uint(w, 0x42F3, 8);
    e_str(w, 0x4282, "matroska"); e_uint(w, 0x4287, 4); e_uint(w, 0x4285, 2);
    e_close(w, h);
    const size_t seg = e_open(w, 0x18538067);
    const size_t seg_data = w->n;
    /* SeekHead: Info, Tracks, Cues (positions patched at the end) */
    size_t pos_info, pos_tracks, pos_cues;
    const size_t sh = e_open(w, 0x114D9B74);
    static const uint8_t id_info[4] = {0x15, 0x49, 0xA9, 0x66}, id_tracks[4] = {0x16, 0x54, 0xAE, 0x6B}, id_cues[4] = {0x1C, 0x53, 0xBB, 0x6B};
    const uint8_t* ids[3] = {id_info, id_tracks, id_cues};
    size_t* poss[3] = {&pos_info, &pos_tracks, &pos_cues};
    for (int k = 0; k < 3; ++k) {
        const size_t s = e_open(w, 0x4DBB);
        e_bin(w, 0x53AB, ids[k], 4);
        *poss[k] = w->n + 3; /* id 53AC (2) + size (1) */
        e_uint8b(w, 0x53AC, 0);
        e_close(w, s);
    }
    e_close(w, sh);
    const double dur_ms = (double)pl->display_count * pl->frame_s * 1000.0;
    const size_t info_at = w->n;
    const size_t info = e_open(w, 0x1549A966);
    e_uint(w, 0x2AD7B1, 1000000); /* 1 ms */
    e_float(w, 0x4489, dur_ms);
    e_str(w, 0x4D80, in->app ? in->app : "DBZ Studio");
    e_str(w, 0x5741, in->app ? in->app : "DBZ Studio");
    e_close(w, info);
    const size_t tracks_at = w->n;
    const size_t tr = e_open(w, 0x1654AE6B);
    size_t te = e_open(w, 0xAE);
    e_uint(w, 0xD7, 1); e_uint(w, 0x73C5, 1); e_uint(w, 0x83, 1); e_uint(w, 0x9C, 0);
    e_str(w, 0x86, "V_MPEG1");
    if (v->seq_size) e_bin(w, 0x63A2, in->es + v->seq_offset, v->seq_size);
    e_uint(w, 0x23E383, (uint64_t)(pl->frame_s * 1e9 + 0.5));
    size_t vi = e_open(w, 0xE0);
    e_uint(w, 0xB0, v->width); e_uint(w, 0xBA, v->height);
    /* shown 4:3 like on the console's TV output (FR : affiché en 4:3 comme sur la console) */
    e_uint(w, 0x54B0, 4); e_uint(w, 0x54BA, 3); e_uint(w, 0x54B2, 3);
    e_close(w, vi);
    e_close(w, te);
    if (in->pcm) {
        te = e_open(w, 0xAE);
        e_uint(w, 0xD7, 2); e_uint(w, 0x73C5, 2); e_uint(w, 0x83, 2); e_uint(w, 0x9C, 0);
        e_str(w, 0x86, "A_PCM/INT/LIT");
        size_t au = e_open(w, 0xE1);
        e_float(w, 0xB5, (double)in->rate); e_uint(w, 0x9F, in->channels); e_uint(w, 0x6264, 16);
        e_close(w, au);
        e_close(w, te);
    }
    e_close(w, tr);
    /* clusters: blocks in decode order, sound interleaved by time */
    typedef struct Cue { uint32_t ms; size_t pos; } Cue;
    Cue* cues = (Cue*)malloc(sizeof(Cue) * (v->count + 1));
    if (!cues) return MUX_E_MEMORY;
    uint32_t ncue = 0, ach = 0;
    const uint32_t nach = audio_chunks(pl);
    size_t cl = 0;
    int open = 0;
    int64_t cl_ms = 0;
    for (uint32_t i = 0; i <= v->count; ++i) {
        const double t_dec = (double)i * pl->frame_s; /* decode time of picture i */
        /* sound up to this picture's decode time (all of it after the last) */
        while (ach < nach && (i == v->count || (double)ach * pl->audio_chunk / in->rate <= t_dec)) {
            const int64_t ms = (int64_t)((double)ach * pl->audio_chunk * 1000.0 / in->rate + 0.5);
            if (!open || ms - cl_ms > 30000 || ms - cl_ms < -30000) {
                if (open) e_close(w, cl);
                cl = e_open(w, 0x1F43B675);
                e_uint(w, 0xE7, (uint64_t)ms);
                cl_ms = ms;
                open = 1;
            }
            const uint32_t first = ach * pl->audio_chunk;
            const uint32_t cnt = (first + pl->audio_chunk <= in->frames) ? pl->audio_chunk : in->frames - first;
            mkv_block(w, 2, (int16_t)(ms - cl_ms), 1, (const uint8_t*)(in->pcm + (size_t)first * in->channels), (size_t)cnt * in->channels * 2);
            ++ach;
        }
        if (i == v->count) break;
        const SfdPicture* q = &v->pic[i];
        const int64_t ms = (int64_t)((double)q->display * pl->frame_s * 1000.0 + 0.5);
        const int key = q->type == SFD_PIC_I;
        if (!open || (key && (int64_t)(t_dec * 1000.0) - cl_ms >= 1000) || ms - cl_ms > 30000 || ms - cl_ms < -30000) {
            if (open) e_close(w, cl);
            const size_t cluster_pos = w->n;
            cl = e_open(w, 0x1F43B675);
            e_uint(w, 0xE7, (uint64_t)(ms < 0 ? 0 : ms));
            cl_ms = ms < 0 ? 0 : ms;
            open = 1;
            if (key) { cues[ncue].ms = (uint32_t)cl_ms; cues[ncue].pos = cluster_pos - seg_data; ++ncue; }
        }
        mkv_block(w, 1, (int16_t)(ms - cl_ms), key, in->es + q->offset, q->size);
    }
    if (open) e_close(w, cl);
    const size_t cues_at = w->n;
    const size_t cu = e_open(w, 0x1C53BB6B);
    for (uint32_t k = 0; k < ncue; ++k) {
        size_t cp = e_open(w, 0xBB);
        e_uint(w, 0xB3, cues[k].ms);
        size_t ct = e_open(w, 0xB7);
        e_uint(w, 0xF7, 1);
        e_uint(w, 0xF1, cues[k].pos);
        e_close(w, ct);
        e_close(w, cp);
    }
    e_close(w, cu);
    free(cues);
    e_close(w, seg);
    /* SeekHead positions, relative to the segment's data */
    const size_t at[3] = {info_at, tracks_at, cues_at};
    for (int k = 0; k < 3 && !w->err; ++k) {
        uint64_t rel = at[k] - seg_data;
        for (int b = 7; b >= 0; --b) { w->p[*poss[k] + (size_t)b] = (uint8_t)rel; rel >>= 8; }
    }
    return w->err;
}

/* ---- AVI ------------------------------------------------------------------- */
static int build_avi(const Plan* pl, W* w) {
    const MuxInput* in = pl->in;
    const SfdVideo* v = in->video;
    const int streams = in->pcm ? 2 : 1;
    const uint32_t block = in->pcm ? in->channels * 2 : 0;
    uint32_t maxv = 0;
    for (uint32_t i = 0; i < v->count; ++i)
        if (v->pic[i].size > maxv) maxv = v->pic[i].size;
    w_fourcc(w, "RIFF");
    const size_t riff = w->n;
    w_le32(w, 0);
    w_fourcc(w, "AVI ");
    w_fourcc(w, "LIST");
    const size_t hdrl = w->n;
    w_le32(w, 0);
    w_fourcc(w, "hdrl");
    w_fourcc(w, "avih"); w_le32(w, 56);
    w_le32(w, (uint32_t)(pl->frame_s * 1e6 + 0.5));
    w_le32(w, v->bitrate / 8 + (in->pcm ? in->rate * block : 0));
    w_le32(w, 0);
    w_le32(w, 0x10 | 0x100); /* AVIF_HASINDEX | AVIF_ISINTERLEAVED */
    w_le32(w, v->count);
    w_le32(w, 0);
    w_le32(w, (uint32_t)streams);
    w_le32(w, maxv + 8);
    w_le32(w, v->width); w_le32(w, v->height);
    w_bytes(w, NULL, 16);
    /* video stream */
    w_fourcc(w, "LIST");
    size_t strl = w->n;
    w_le32(w, 0);
    w_fourcc(w, "strl");
    w_fourcc(w, "strh"); w_le32(w, 56);
    w_fourcc(w, "vids"); w_fourcc(w, "mpg1");
    w_le32(w, 0); w_le16(w, 0); w_le16(w, 0); w_le32(w, 0);
    w_le32(w, v->rate_den); w_le32(w, v->rate_num);
    w_le32(w, 0); w_le32(w, v->count); w_le32(w, maxv); w_le32(w, 0xFFFFFFFFu); w_le32(w, 0);
    w_le16(w, 0); w_le16(w, 0); w_le16(w, v->width); w_le16(w, v->height);
    w_fourcc(w, "strf"); w_le32(w, 40);
    w_le32(w, 40); w_le32(w, v->width); w_le32(w, v->height); w_le16(w, 1); w_le16(w, 24);
    w_fourcc(w, "mpg1"); w_le32(w, v->width * v->height * 3); w_bytes(w, NULL, 16);
    put_le32(w, strl, (uint32_t)(w->n - strl - 4));
    if (in->pcm) {
        w_fourcc(w, "LIST");
        strl = w->n;
        w_le32(w, 0);
        w_fourcc(w, "strl");
        w_fourcc(w, "strh"); w_le32(w, 56);
        w_fourcc(w, "auds"); w_le32(w, 0);
        w_le32(w, 0); w_le16(w, 0); w_le16(w, 0); w_le32(w, 0);
        w_le32(w, block); w_le32(w, in->rate * block);
        w_le32(w, 0); w_le32(w, in->frames); w_le32(w, pl->audio_chunk * block); w_le32(w, 0xFFFFFFFFu); w_le32(w, block);
        w_bytes(w, NULL, 8);
        w_fourcc(w, "strf"); w_le32(w, 18);
        w_le16(w, 1); w_le16(w, in->channels); w_le32(w, in->rate); w_le32(w, in->rate * block); w_le16(w, block); w_le16(w, 16); w_le16(w, 0);
        put_le32(w, strl, (uint32_t)(w->n - strl - 4));
    }
    put_le32(w, hdrl, (uint32_t)(w->n - hdrl - 4));
    w_fourcc(w, "LIST");
    const size_t movi = w->n;
    w_le32(w, 0);
    w_fourcc(w, "movi");
    const uint32_t nach = audio_chunks(pl);
    typedef struct Ix { char id[4]; uint32_t flags, off, size; } Ix;
    Ix* ix = (Ix*)malloc(sizeof(Ix) * ((size_t)v->count + nach + 1));
    if (!ix) return MUX_E_MEMORY;
    uint32_t nix = 0, ach = 0;
    for (uint32_t i = 0; i <= v->count; ++i) {
        const double t = (double)i * pl->frame_s;
        while (ach < nach && (i == v->count || (double)ach * pl->audio_chunk / in->rate <= t)) {
            const uint32_t first = ach * pl->audio_chunk;
            const uint32_t cnt = (first + pl->audio_chunk <= in->frames) ? pl->audio_chunk : in->frames - first;
            const uint32_t bytes = cnt * block;
            memcpy(ix[nix].id, "01wb", 4); ix[nix].flags = 0x10; ix[nix].off = (uint32_t)(w->n - movi - 4); ix[nix].size = bytes; ++nix;
            w_fourcc(w, "01wb"); w_le32(w, bytes);
            w_bytes(w, in->pcm + (size_t)first * in->channels, bytes);
            if (bytes & 1) w_u8(w, 0);
            ++ach;
        }
        if (i == v->count) break;
        const SfdPicture* q = &v->pic[i];
        memcpy(ix[nix].id, "00dc", 4); ix[nix].flags = q->type == SFD_PIC_I ? 0x10 : 0; ix[nix].off = (uint32_t)(w->n - movi - 4); ix[nix].size = q->size; ++nix;
        w_fourcc(w, "00dc"); w_le32(w, q->size);
        w_bytes(w, in->es + q->offset, q->size);
        if (q->size & 1) w_u8(w, 0);
    }
    put_le32(w, movi, (uint32_t)(w->n - movi - 4));
    w_fourcc(w, "idx1"); w_le32(w, nix * 16);
    for (uint32_t k = 0; k < nix; ++k) { w_bytes(w, ix[k].id, 4); w_le32(w, ix[k].flags); w_le32(w, ix[k].off); w_le32(w, ix[k].size); }
    free(ix);
    put_le32(w, riff, (uint32_t)(w->n - 8));
    if (!w->err && w->n > 0xFFFFFFF0u) return MUX_E_TOO_LARGE;
    return w->err;
}

/* ---- MP4 (ISO base media) ----------------------------------------------- */
static size_t b_open(W* w, const char* type) {
    const size_t at = w->n;
    w_be32(w, 0);
    w_fourcc(w, type);
    return at;
}
static void b_close(W* w, size_t at) { put_be32(w, at, (uint32_t)(w->n - at)); }
static void b_full(W* w, unsigned version, uint32_t flags) { w_u8(w, version); w_be24(w, flags); }
static void w_matrix(W* w) {
    const uint32_t m[9] = {0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000};
    for (int i = 0; i < 9; ++i) w_be32(w, m[i]);
}

static int build_mp4(const Plan* pl, W* w) {
    const MuxInput* in = pl->in;
    const SfdVideo* v = in->video;
    const uint32_t vts = v->rate_num, vdelta = v->rate_den; /* video timescale: one tick per 1/num s */
    const uint32_t nach = audio_chunks(pl);
    size_t* voff = (size_t*)malloc(sizeof(size_t) * v->count);
    size_t* aoff = (size_t*)malloc(sizeof(size_t) * (nach + 1));
    if (!voff || !aoff) { free(voff); free(aoff); return MUX_E_MEMORY; }
    /* ftyp + mdat (data first: offsets known), moov at the end */
    size_t b = b_open(w, "ftyp");
    w_fourcc(w, "isom"); w_be32(w, 0x200); w_fourcc(w, "isom"); w_fourcc(w, "mp41");
    b_close(w, b);
    const size_t mdat = b_open(w, "mdat");
    uint32_t ach = 0;
    for (uint32_t i = 0; i <= v->count; ++i) {
        const double t = (double)i * pl->frame_s;
        while (ach < nach && (i == v->count || (double)ach * pl->audio_chunk / in->rate <= t)) {
            const uint32_t first = ach * pl->audio_chunk;
            const uint32_t cnt = (first + pl->audio_chunk <= in->frames) ? pl->audio_chunk : in->frames - first;
            aoff[ach] = w->n;
            w_bytes(w, in->pcm + (size_t)first * in->channels, (size_t)cnt * in->channels * 2);
            ++ach;
        }
        if (i == v->count) break;
        voff[i] = w->n;
        w_bytes(w, in->es + v->pic[i].offset, v->pic[i].size);
    }
    b_close(w, mdat);
    if (!w->err && w->n > 0xFFFFFFF0u) { free(voff); free(aoff); return MUX_E_TOO_LARGE; }
    const uint64_t vdur = (uint64_t)pl->display_count * vdelta;
    const uint32_t movie_ms = (uint32_t)((double)pl->display_count * pl->frame_s * 1000.0 + 0.5);
    const size_t moov = b_open(w, "moov");
    b = b_open(w, "mvhd");
    b_full(w, 0, 0);
    w_be32(w, 0); w_be32(w, 0); w_be32(w, 1000); w_be32(w, movie_ms);
    w_be32(w, 0x00010000); w_be16(w, 0x0100); w_bytes(w, NULL, 10); w_matrix(w); w_bytes(w, NULL, 24);
    w_be32(w, in->pcm ? 3 : 2);
    b_close(w, b);
    /* video track */
    size_t trak = b_open(w, "trak");
    b = b_open(w, "tkhd");
    b_full(w, 0, 3);
    w_be32(w, 0); w_be32(w, 0); w_be32(w, 1); w_be32(w, 0); w_be32(w, movie_ms); w_bytes(w, NULL, 8);
    w_be16(w, 0); w_be16(w, 0); w_be16(w, 0); w_be16(w, 0); w_matrix(w);
    w_be32(w, (v->height * 4 / 3) << 16); w_be32(w, v->height << 16); /* shown 4:3 */
    b_close(w, b);
    size_t edts = b_open(w, "edts");
    b = b_open(w, "elst");
    b_full(w, 0, 0);
    w_be32(w, 1); w_be32(w, movie_ms); w_be32(w, vdelta); w_be32(w, 0x00010000); /* skip the one-picture shift of the composition times */
    b_close(w, b);
    b_close(w, edts);
    size_t mdia = b_open(w, "mdia");
    b = b_open(w, "mdhd");
    b_full(w, 0, 0);
    w_be32(w, 0); w_be32(w, 0); w_be32(w, vts); w_be32(w, (uint32_t)vdur); w_be16(w, 0x55C4); w_be16(w, 0);
    b_close(w, b);
    b = b_open(w, "hdlr");
    b_full(w, 0, 0);
    w_be32(w, 0); w_fourcc(w, "vide"); w_bytes(w, NULL, 12); w_bytes(w, "VideoHandler", 13);
    b_close(w, b);
    size_t minf = b_open(w, "minf");
    b = b_open(w, "vmhd"); b_full(w, 0, 1); w_bytes(w, NULL, 8); b_close(w, b);
    size_t dinf = b_open(w, "dinf");
    size_t dref = b_open(w, "dref"); b_full(w, 0, 0); w_be32(w, 1);
    b = b_open(w, "url "); b_full(w, 0, 1); b_close(w, b);
    b_close(w, dref); b_close(w, dinf);
    size_t stbl = b_open(w, "stbl");
    size_t stsd = b_open(w, "stsd"); b_full(w, 0, 0); w_be32(w, 1);
    size_t se = b_open(w, "mp4v");
    w_bytes(w, NULL, 6); w_be16(w, 1); w_bytes(w, NULL, 16);
    w_be16(w, v->width); w_be16(w, v->height); w_be32(w, 0x00480000); w_be32(w, 0x00480000); w_be32(w, 0); w_be16(w, 1);
    w_bytes(w, NULL, 32); w_be16(w, 0x18); w_be16(w, 0xFFFF);
    uint32_t maxv = 0;
    for (uint32_t i = 0; i < v->count; ++i)
        if (v->pic[i].size > maxv) maxv = v->pic[i].size;
    b = b_open(w, "esds"); b_full(w, 0, 0);
    w_u8(w, 3); w_u8(w, 3 + 2 + 13 + 3); w_be16(w, 1); w_u8(w, 0);
    w_u8(w, 4); w_u8(w, 13); w_u8(w, 0x6A); w_u8(w, 0x11); w_be24(w, maxv); w_be32(w, v->bitrate); w_be32(w, v->bitrate);
    w_u8(w, 6); w_u8(w, 1); w_u8(w, 2);
    b_close(w, b);
    /* pixel aspect giving 4:3: (4/3) / (w/h) */
    b = b_open(w, "pasp"); w_be32(w, v->height * 4); w_be32(w, v->width * 3); b_close(w, b);
    b_close(w, se);
    b_close(w, stsd);
    b = b_open(w, "stts"); b_full(w, 0, 0); w_be32(w, 1); w_be32(w, v->count); w_be32(w, vdelta); b_close(w, b);
    /* composition offsets: (display + 1 - decode) pictures, run-length coded */
    b = b_open(w, "ctts"); b_full(w, 0, 0);
    const size_t cnt_at = w->n;
    w_be32(w, 0);
    uint32_t runs = 0;
    for (uint32_t i = 0; i < v->count;) {
        const int64_t off = ((int64_t)v->pic[i].display + 1 - (int64_t)i) * vdelta;
        uint32_t j = i + 1;
        while (j < v->count && ((int64_t)v->pic[j].display + 1 - (int64_t)j) * vdelta == off) ++j;
        w_be32(w, j - i); w_be32(w, (uint32_t)(off < 0 ? 0 : off));
        ++runs;
        i = j;
    }
    put_be32(w, cnt_at, runs);
    b_close(w, b);
    b = b_open(w, "stss"); b_full(w, 0, 0);
    const size_t ss_at = w->n;
    w_be32(w, 0);
    uint32_t keys = 0;
    for (uint32_t i = 0; i < v->count; ++i)
        if (v->pic[i].type == SFD_PIC_I) { w_be32(w, i + 1); ++keys; }
    put_be32(w, ss_at, keys);
    b_close(w, b);
    b = b_open(w, "stsc"); b_full(w, 0, 0); w_be32(w, 1); w_be32(w, 1); w_be32(w, 1); w_be32(w, 1); b_close(w, b);
    b = b_open(w, "stsz"); b_full(w, 0, 0); w_be32(w, 0); w_be32(w, v->count);
    for (uint32_t i = 0; i < v->count; ++i) w_be32(w, v->pic[i].size);
    b_close(w, b);
    b = b_open(w, "stco"); b_full(w, 0, 0); w_be32(w, v->count);
    for (uint32_t i = 0; i < v->count; ++i) w_be32(w, (uint32_t)voff[i]);
    b_close(w, b);
    b_close(w, stbl); b_close(w, minf); b_close(w, mdia); b_close(w, trak);
    if (in->pcm) {
        const uint32_t ams = (uint32_t)((double)in->frames * 1000.0 / in->rate + 0.5);
        trak = b_open(w, "trak");
        b = b_open(w, "tkhd");
        b_full(w, 0, 3);
        w_be32(w, 0); w_be32(w, 0); w_be32(w, 2); w_be32(w, 0); w_be32(w, ams); w_bytes(w, NULL, 8);
        w_be16(w, 0); w_be16(w, 1); w_be16(w, 0x0100); w_be16(w, 0); w_matrix(w); w_be32(w, 0); w_be32(w, 0);
        b_close(w, b);
        mdia = b_open(w, "mdia");
        b = b_open(w, "mdhd"); b_full(w, 0, 0);
        w_be32(w, 0); w_be32(w, 0); w_be32(w, in->rate); w_be32(w, in->frames); w_be16(w, 0x55C4); w_be16(w, 0);
        b_close(w, b);
        b = b_open(w, "hdlr"); b_full(w, 0, 0);
        w_be32(w, 0); w_fourcc(w, "soun"); w_bytes(w, NULL, 12); w_bytes(w, "SoundHandler", 13);
        b_close(w, b);
        minf = b_open(w, "minf");
        b = b_open(w, "smhd"); b_full(w, 0, 0); w_be32(w, 0); b_close(w, b);
        dinf = b_open(w, "dinf");
        dref = b_open(w, "dref"); b_full(w, 0, 0); w_be32(w, 1);
        b = b_open(w, "url "); b_full(w, 0, 1); b_close(w, b);
        b_close(w, dref); b_close(w, dinf);
        stbl = b_open(w, "stbl");
        stsd = b_open(w, "stsd"); b_full(w, 0, 0); w_be32(w, 1);
        se = b_open(w, "sowt"); /* 16-bit little-endian PCM */
        w_bytes(w, NULL, 6); w_be16(w, 1); w_be16(w, 0); w_be16(w, 0); w_be32(w, 0);
        w_be16(w, in->channels); w_be16(w, 16); w_be16(w, 0); w_be16(w, 0); w_be32(w, in->rate << 16);
        b_close(w, se);
        b_close(w, stsd);
        b = b_open(w, "stts"); b_full(w, 0, 0); w_be32(w, 1); w_be32(w, in->frames); w_be32(w, 1); b_close(w, b);
        /* chunks: all full except maybe the last */
        b = b_open(w, "stsc"); b_full(w, 0, 0);
        const uint32_t last = in->frames - (nach - 1) * pl->audio_chunk;
        if (nach > 1 && last != pl->audio_chunk) {
            w_be32(w, 2); w_be32(w, 1); w_be32(w, pl->audio_chunk); w_be32(w, 1); w_be32(w, nach); w_be32(w, last); w_be32(w, 1);
        } else {
            w_be32(w, 1); w_be32(w, 1); w_be32(w, nach == 1 ? last : pl->audio_chunk); w_be32(w, 1);
        }
        b_close(w, b);
        b = b_open(w, "stsz"); b_full(w, 0, 0); w_be32(w, in->channels * 2); w_be32(w, in->frames); b_close(w, b);
        b = b_open(w, "stco"); b_full(w, 0, 0); w_be32(w, nach);
        for (uint32_t k = 0; k < nach; ++k) w_be32(w, (uint32_t)aoff[k]);
        b_close(w, b);
        b_close(w, stbl); b_close(w, minf); b_close(w, mdia); b_close(w, trak);
    }
    b_close(w, moov);
    free(voff);
    free(aoff);
    return w->err;
}

int mux_build(int kind, const MuxInput* in, uint8_t** out, size_t* out_size) {
    if (!out || !out_size) return MUX_E_ARG;
    *out = NULL;
    *out_size = 0;
    Plan pl;
    if (!plan(in, &pl)) return MUX_E_ARG;
    W w = {0};
    const int r = kind == MUX_AVI ? build_avi(&pl, &w) : kind == MUX_MP4 ? build_mp4(&pl, &w) : build_mkv(&pl, &w);
    if (r != MUX_OK || w.err) {
        free(w.p);
        return r != MUX_OK ? r : w.err;
    }
    *out = w.p;
    *out_size = w.n;
    return MUX_OK;
}

int mux_write_file(int kind, const MuxInput* in, const char* path) {
    uint8_t* d;
    size_t n;
    const int r = mux_build(kind, in, &d, &n);
    if (r != MUX_OK) return r;
#ifdef _WIN32
    wchar_t wp[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wp, 1024)) { free(d); return MUX_E_WRITE; }
    FILE* f = _wfopen(wp, L"wb");
#else
    FILE* f = fopen(path, "wb");
#endif
    if (!f) { free(d); return MUX_E_WRITE; }
    const int ok = fwrite(d, 1, n, f) == n;
    free(d);
    if (fclose(f) != 0 || !ok) { remove(path); return MUX_E_WRITE; }
    return MUX_OK;
}
