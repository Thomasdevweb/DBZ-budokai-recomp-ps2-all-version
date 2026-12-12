/* FR : Démultiplexage des SFD et index des images MPEG-1 (lecture bornée). */
#include "sfd.h"

#include <stdlib.h>
#include <string.h>

const char* sfd_error_text(int code) {
    switch (code) {
    case SFD_OK: return "aucune erreur";
    case SFD_E_ARG: return "paramètre invalide";
    case SFD_E_NOT_SFD: return "pas un flux MPEG système (SFD)";
    case SFD_E_MEMORY: return "mémoire insuffisante";
    case SFD_E_TOO_LARGE: return "fichier trop grand";
    case SFD_E_NO_VIDEO: return "aucun flux vidéo";
    case SFD_E_VIDEO: return "flux vidéo MPEG-1 illisible";
    default: return "erreur inconnue";
    }
}

static int buf_add(SfdBuf* b, const uint8_t* p, size_t n) {
    if (n > SFD_MAX_INPUT - b->n) return 0;
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap : 65536;
        while (cap < b->n + n) cap *= 2;
        uint8_t* q = (uint8_t*)realloc(b->p, cap);
        if (!q) return 0;
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->n, p, n);
    b->n += n;
    return 1;
}

int sfd_probe(const uint8_t* d, size_t n) { return d && n >= 12 && d[0] == 0 && d[1] == 0 && d[2] == 1 && d[3] == 0xBA; }

void sfd_streams_free(SfdStreams* s) {
    if (!s) return;
    free(s->video.p);
    for (int i = 0; i < SFD_MAX_AUDIO; ++i) free(s->audio[i].p);
    memset(s, 0, sizeof *s);
}

static int64_t read_pts(const uint8_t* p) {
    /* 5 bytes: '001x' or '0011' marker, PTS[32..30], 1, PTS[29..15], 1, PTS[14..0], 1 */
    return ((int64_t)((p[0] >> 1) & 7) << 30) | ((int64_t)p[1] << 22) | ((int64_t)(p[2] >> 1) << 15) | ((int64_t)p[3] << 7) | (p[4] >> 1);
}

/* Next pack start (00 00 01 BA) at or after i; n if none. */
static size_t next_pack(const uint8_t* d, size_t n, size_t i) {
    for (; i + 4 <= n; ++i)
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1 && d[i + 3] == 0xBA) return i;
    return n;
}

int sfd_demux(const uint8_t* d, size_t n, SfdStreams* out) {
    if (!d || !out) return SFD_E_ARG;
    memset(out, 0, sizeof *out);
    out->video_pts = -1;
    for (int i = 0; i < SFD_MAX_AUDIO; ++i) out->audio_pts[i] = -1;
    if (n > SFD_MAX_INPUT) return SFD_E_TOO_LARGE;
    if (!sfd_probe(d, n)) return SFD_E_NOT_SFD;
    size_t i = 0;
    while (i + 4 <= n) {
        if (!(d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1)) {
            ++out->resyncs;
            i = next_pack(d, n, i + 1);
            continue;
        }
        const uint8_t code = d[i + 3];
        if (code == 0xB9) break; /* program end */
        if (code == 0xBA) {
            if (i + 5 > n) break;
            size_t len;
            if ((d[i + 4] >> 6) == 1) { /* MPEG-2 pack: 14 bytes + stuffing */
                if (i + 14 > n) break;
                len = 14 + (d[i + 13] & 7);
                ++out->mpeg2_packs;
            } else {
                len = 12;
            }
            ++out->packs;
            i += len;
            continue;
        }
        if (code < 0xBB) { /* not a system start code here: damaged */
            ++out->resyncs;
            i = next_pack(d, n, i + 1);
            continue;
        }
        if (i + 6 > n) break;
        const size_t plen = ((size_t)d[i + 4] << 8) | d[i + 5];
        const size_t start = i + 6, end = start + plen;
        if (end > n) { /* truncated packet: keep nothing of it */
            ++out->resyncs;
            break;
        }
        i = end;
        if (code == 0xBB || code == 0xBE || code == 0xBF || code == 0xBC) continue; /* system header, padding, private 2, map */
        ++out->pes;
        const int video = code >= 0xE0 && code <= 0xEF, audio = code >= 0xC0 && code <= 0xC0 + SFD_MAX_AUDIO - 1;
        /* PES header: MPEG-1 (stuffing, STD, PTS/DTS) or MPEG-2 ('10' flags) */
        size_t p = start;
        int64_t pts = -1;
        if (p < end && (d[p] & 0xC0) == 0x80) {
            if (p + 3 > end) continue;
            const unsigned flags = d[p + 1], hl = d[p + 2];
            if ((flags & 0x80) && p + 3 + 5 <= end) pts = read_pts(d + p + 3);
            p += 3 + hl;
        } else {
            while (p < end && d[p] == 0xFF && p - start < 16) ++p; /* stuffing */
            if (p < end && (d[p] & 0xC0) == 0x40) p += 2;           /* STD buffer */
            if (p >= end) continue;
            if ((d[p] & 0xF0) == 0x20) {
                if (p + 5 > end) continue;
                pts = read_pts(d + p);
                p += 5;
            } else if ((d[p] & 0xF0) == 0x30) {
                if (p + 10 > end) continue;
                pts = read_pts(d + p);
                p += 10;
            } else if (d[p] == 0x0F) {
                p += 1;
            } else {
                continue; /* not a valid MPEG-1 PES header */
            }
        }
        if (p > end) continue;
        if (video && code == 0xE0) {
            if (out->video_pts < 0 && pts >= 0) out->video_pts = pts;
            if (!buf_add(&out->video, d + p, end - p)) return SFD_E_MEMORY;
        } else if (audio) {
            const int k = code - 0xC0;
            if (out->audio_pts[k] < 0 && pts >= 0) out->audio_pts[k] = pts;
            if (!buf_add(&out->audio[k], d + p, end - p)) return SFD_E_MEMORY;
        } else {
            ++out->other_streams;
        }
    }
    return out->video.n ? SFD_OK : SFD_E_NO_VIDEO;
}

void sfd_video_free(SfdVideo* v) {
    if (!v) return;
    free(v->pic);
    memset(v, 0, sizeof *v);
}

int sfd_video_index(const uint8_t* es, size_t n, SfdVideo* v) {
    static const uint32_t rates[16][2] = {{0, 1},       {24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1}, {50, 1}, {60000, 1001},
                                          {60, 1},      {0, 1},        {0, 1},  {0, 1},  {0, 1},        {0, 1},  {0, 1},  {0, 1}};
    if (!es || !v) return SFD_E_ARG;
    memset(v, 0, sizeof *v);
    if (n > SFD_MAX_INPUT) return SFD_E_TOO_LARGE;
    size_t cap = 0;
    int64_t header_at = -1;   /* first sequence / GOP header since the last picture */
    int64_t open_pic = -1;    /* index of the picture being collected */
    uint32_t gop_base = 0, gop_max = 0, gop_seen = 0;
    for (size_t i = 0; i + 4 <= n; ++i) {
        if (!(es[i] == 0 && es[i + 1] == 0 && es[i + 2] == 1)) continue;
        const uint8_t c = es[i + 3];
        if (c >= 0x01 && c <= 0xAF) { /* slice: skip its data quickly */
            i += 3;
            continue;
        }
        if (c == 0xB3 || c == 0xB8 || c == 0x00 || c == 0xB7) {
            /* the open picture ends at the first header or picture after it */
            const size_t au_end = (header_at >= 0 && c != 0xB7) ? (size_t)header_at : i;
            if (open_pic >= 0 && (c == 0x00 || c == 0xB7 || header_at < 0)) {
                SfdPicture* q = &v->pic[open_pic];
                q->size = (uint32_t)(au_end - q->offset);
                open_pic = -1;
            }
        }
        if (c == 0xB3) {
            if (i + 12 > n) break;
            if (!v->width) {
                v->width = ((uint32_t)es[i + 4] << 4) | (es[i + 5] >> 4);
                v->height = ((uint32_t)(es[i + 5] & 15) << 8) | es[i + 6];
                v->aspect_code = es[i + 7] >> 4;
                v->rate_num = rates[es[i + 7] & 15][0];
                v->rate_den = rates[es[i + 7] & 15][1];
                const uint32_t br = ((uint32_t)es[i + 8] << 10) | ((uint32_t)es[i + 9] << 2) | (es[i + 10] >> 6);
                v->bitrate = br == 0x3FFFF ? 0 : br * 400u;
                v->seq_offset = (uint32_t)i;
                /* header: 12 bytes + optional intra / non-intra matrices of 64 bytes */
                size_t len = 12;
                if (es[i + 11] & 2) len += 64;                                   /* load_intra_quantiser_matrix */
                if (i + len <= n && (es[i + len - 1] & 1)) len += 64;            /* load_non_intra */
                v->seq_size = (uint32_t)(i + len <= n ? len : n - i);
            }
            if (header_at < 0) header_at = (int64_t)i;
        } else if (c == 0xB8) {
            if (gop_seen) gop_base += gop_max + 1;
            gop_seen = 1;
            gop_max = 0;
            if (header_at < 0) header_at = (int64_t)i;
        } else if (c == 0x00) {
            if (i + 6 > n) break;
            const uint32_t tref = ((uint32_t)es[i + 4] << 2) | (es[i + 5] >> 6);
            const uint8_t type = (es[i + 5] >> 3) & 7;
            if (v->count >= SFD_MAX_PICTURES) return SFD_E_TOO_LARGE;
            if (v->count == cap) {
                cap = cap ? cap * 2 : 1024;
                SfdPicture* q = (SfdPicture*)realloc(v->pic, cap * sizeof *q);
                if (!q) return SFD_E_MEMORY;
                v->pic = q;
            }
            SfdPicture* q = &v->pic[v->count];
            q->offset = (uint32_t)(header_at >= 0 ? (size_t)header_at : i);
            q->size = 0;
            q->type = type;
            q->display = gop_base + tref;
            if (tref > gop_max) gop_max = tref;
            open_pic = v->count++;
            header_at = -1;
        } else if (c == 0xB7) {
            header_at = -1;
        }
    }
    if (open_pic >= 0) v->pic[open_pic].size = (uint32_t)(n - v->pic[open_pic].offset);
    if (!v->width || !v->count || !v->rate_num) return SFD_E_VIDEO;
    return SFD_OK;
}
