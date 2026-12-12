/* FR : Lecture et écriture WAV, bornées. */
#include "wav_io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (unsigned)p[1] << 8); }
static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void w16(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void w32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static int fail(char* err, size_t n, const char* msg) {
    if (err && n) snprintf(err, n, "%s", msg);
    return -1;
}

static int16_t from_double(double v) {
    v = v * 32768.0;
    v = v < 0 ? v - 0.5 : v + 0.5; /* round half away from zero */
    if (v >= 32767.0) return 32767;
    if (v <= -32768.0) return -32768;
    return (int16_t)v;
}

int wav_read(const uint8_t* d, size_t n, MediaPcm* out, char* err, size_t err_size) {
    memset(out, 0, sizeof *out);
    if (n < 12 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0)
        return fail(err, err_size, "pas un fichier WAV (RIFF/WAVE absent)");
    const uint8_t* fmt = NULL;
    uint32_t fmt_size = 0;
    const uint8_t* data = NULL;
    size_t data_size = 0;
    int loop = 0;
    uint32_t ls = 0, le = 0;
    size_t pos = 12;
    while (pos + 8 <= n) {
        uint32_t sz = le32(d + pos + 4);
        const uint8_t* body = d + pos + 8;
        size_t avail = n - pos - 8;
        if (memcmp(d + pos, "fmt ", 4) == 0) {
            if (sz < 16 || sz > avail) return fail(err, err_size, "bloc « fmt » du WAV invalide");
            fmt = body;
            fmt_size = sz;
        } else if (memcmp(d + pos, "data", 4) == 0) {
            data = body;
            data_size = sz <= avail ? sz : avail; /* truncated files: keep what is there */
        } else if (memcmp(d + pos, "smpl", 4) == 0 && sz >= 36 + 24 && sz <= avail) {
            if (le32(body + 28) >= 1) {
                ls = le32(body + 36 + 8);
                le = le32(body + 36 + 12) + 1u; /* inclusive in WAV */
                loop = 1;
            }
        }
        if (sz > avail) break;
        pos += 8 + (size_t)sz + (sz & 1);
    }
    if (!fmt) return fail(err, err_size, "bloc « fmt » absent du WAV");
    if (!data) return fail(err, err_size, "bloc « data » absent du WAV");
    uint16_t tag = le16(fmt);
    uint32_t ch = le16(fmt + 2), rate = le32(fmt + 4), bits = le16(fmt + 14);
    uint16_t align = le16(fmt + 12);
    if (tag == 0xFFFE && fmt_size >= 40) tag = le16(fmt + 24); /* extensible: sub-format GUID starts with the tag */
    int is_float = tag == 3;
    if (tag != 1 && tag != 3) return fail(err, err_size, "WAV compressé (ni PCM ni flottant) : non pris en charge");
    if (ch < 1 || ch > 8 || rate < 1 || rate > 384000) return fail(err, err_size, "WAV : voies ou fréquence hors limites");
    if (is_float ? (bits != 32 && bits != 64) : (bits != 8 && bits != 16 && bits != 24 && bits != 32))
        return fail(err, err_size, "WAV : profondeur de bits non prise en charge");
    uint32_t bps = bits / 8;
    if (align != bps * ch) return fail(err, err_size, "WAV : alignement des blocs incohérent");
    size_t frames = data_size / align;
    if (frames * ch > MEDIA_PCM_MAX_VALUES) return fail(err, err_size, "WAV trop grand");
    int16_t* pcm = (int16_t*)malloc((frames ? frames : 1) * ch * sizeof(int16_t));
    if (!pcm) return fail(err, err_size, "mémoire insuffisante");
    for (size_t i = 0; i < frames * ch; ++i) {
        const uint8_t* s = data + i * bps;
        int16_t v;
        if (is_float) {
            double f;
            if (bits == 32) {
                uint32_t u = le32(s);
                float ff;
                memcpy(&ff, &u, 4);
                f = ff;
            } else {
                uint64_t u = (uint64_t)le32(s) | (uint64_t)le32(s + 4) << 32;
                memcpy(&f, &u, 8);
            }
            v = isnan(f) ? 0 : from_double(f);
        } else if (bits == 8) {
            v = (int16_t)(((int)s[0] - 128) * 256);
        } else if (bits == 16) {
            v = (int16_t)le16(s);
        } else if (bits == 24) {
            int32_t x = (int32_t)((uint32_t)s[0] << 8 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 24) >> 8;
            v = from_double((double)x / 8388608.0);
        } else {
            v = from_double((double)(int32_t)le32(s) / 2147483648.0);
        }
        pcm[i] = v;
    }
    out->rate = rate;
    out->channels = ch;
    out->frames = (uint32_t)frames;
    out->pcm = pcm;
    out->source_bits = bits;
    out->source_float = is_float;
    if (loop && ls < le && le <= frames) {
        out->loop = 1;
        out->loop_start = ls;
        out->loop_end = le;
    }
    return 0;
}

uint8_t* wav_write(const MediaPcm* a, size_t* size) {
    uint64_t data = (uint64_t)a->frames * a->channels * 2;
    size_t smpl = a->loop ? 8 + 36 + 24 : 0;
    if (data + 44 + smpl > 0xFFFFFFF0u) return NULL;
    size_t total = 44 + (size_t)data + smpl;
    uint8_t* o = (uint8_t*)malloc(total);
    if (!o) return NULL;
    memcpy(o, "RIFF", 4);
    w32(o + 4, (uint32_t)(total - 8));
    memcpy(o + 8, "WAVEfmt ", 8);
    w32(o + 16, 16);
    w16(o + 20, 1);
    w16(o + 22, a->channels);
    w32(o + 24, a->rate);
    w32(o + 28, a->rate * a->channels * 2);
    w16(o + 32, a->channels * 2);
    w16(o + 34, 16);
    memcpy(o + 36, "data", 4);
    w32(o + 40, (uint32_t)data);
    uint8_t* p = o + 44;
    for (size_t i = 0; i < (size_t)a->frames * a->channels; ++i, p += 2) w16(p, (uint16_t)a->pcm[i]);
    if (a->loop) {
        memset(p, 0, smpl);
        memcpy(p, "smpl", 4);
        w32(p + 4, 36 + 24);
        w32(p + 8 + 8, (uint32_t)(1000000000.0 / a->rate)); /* sample period, ns */
        w32(p + 8 + 12, 60);                                /* MIDI unity note */
        w32(p + 8 + 28, 1);                                 /* one loop */
        w32(p + 8 + 36 + 8, a->loop_start);
        w32(p + 8 + 36 + 12, a->loop_end - 1); /* inclusive */
    }
    *size = total;
    return o;
}
