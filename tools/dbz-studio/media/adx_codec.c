/* FR : Décodeur et encodeur CRI ADX (types 3 et 4 en lecture, type 3 en écriture), bornés. */
#include "adx_codec.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint16_t be16(const uint8_t* p) { return (uint16_t)((unsigned)p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void wbe16(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static void wbe32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static int32_t clamp16(int32_t v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }

const char* adx_error_text(int code) {
    switch (code) {
    case ADX_OK: return "ok";
    case ADX_ERR_SHORT: return "fichier ADX tronqué (en-tête incomplet)";
    case ADX_ERR_MAGIC: return "pas un fichier ADX (signature 0x8000 / (c)CRI absente)";
    case ADX_ERR_AHX: return "AHX (ADX compressé façon MPEG) : non pris en charge";
    case ADX_ERR_ENCRYPTED: return "ADX chiffré (clé de type 8 ou 9, propre à chaque jeu) : non pris en charge";
    case ADX_ERR_ENCODING: return "type d'encodage ADX non pris en charge (seuls 3 standard et 4 exponentiel sont lus)";
    case ADX_ERR_LAYOUT: return "en-tête ADX incohérent (taille de bloc, bits, voies ou fréquence)";
    case ADX_ERR_MEMORY: return "mémoire insuffisante";
    case ADX_ERR_PARAM: return "paramètres d'encodage invalides";
    default: return "erreur ADX inconnue";
    }
}

void adx_coefficients(uint32_t cutoff, uint32_t rate, int16_t* coef1, int16_t* coef2) {
    double z = cos(2.0 * M_PI * (double)cutoff / (double)(rate ? rate : 1));
    double a = sqrt(2.0) - z, b = sqrt(2.0) - 1.0;
    double r = (a + b) * (a - b);
    double c = (a - sqrt(r > 0 ? r : 0)) / b;
    *coef1 = (int16_t)lrint(c * 8192.0);
    *coef2 = (int16_t)lrint(c * c * -4096.0);
}

static uint32_t frame_samples(const AdxHeader* h) { return (uint32_t)(h->block_size - 2u) * 8u / h->sample_bits; }

size_t adx_frame_bytes(const AdxHeader* h) { return (size_t)h->block_size * h->channels; }

int adx_parse(const uint8_t* d, size_t n, AdxHeader* h) {
    memset(h, 0, sizeof *h);
    if (!d || n < 0x14) return ADX_ERR_SHORT;
    if (d[0] != 0x80 || d[1] != 0x00) return ADX_ERR_MAGIC;
    uint32_t coff = be16(d + 2);
    if (coff < 0x10 || (size_t)coff + 4 > n) return coff < 0x10 ? ADX_ERR_MAGIC : ADX_ERR_SHORT;
    if (memcmp(d + coff - 2, "(c)CRI", 6) != 0) return ADX_ERR_MAGIC;
    h->data_offset = coff + 4;
    h->encoding = d[4];
    h->block_size = d[5];
    h->sample_bits = d[6];
    h->channels = d[7];
    h->rate = be32(d + 8);
    h->total_samples = be32(d + 12);
    h->highpass = be16(d + 16);
    h->version = d[18];
    h->flags = d[19];
    if (h->encoding == 0x10 || h->encoding == 0x11) return ADX_ERR_AHX;
    if (h->flags == 8 || h->flags == 9) return ADX_ERR_ENCRYPTED;
    if (h->encoding != 3 && h->encoding != 4) return ADX_ERR_ENCODING;
    if (h->sample_bits != 4 || h->block_size < 3 || h->channels < 1 || h->channels > ADX_MAX_CHANNELS || h->rate < 1 ||
        h->rate > 384000)
        return ADX_ERR_LAYOUT;
    adx_coefficients(h->highpass, h->rate, &h->coef1, &h->coef2);
    uint32_t loops = 0;
    if (h->version == 3) {
        loops = 0x14;
    } else if (h->version == 4) {
        uint32_t hist_size = h->channels > 2 ? 4u * h->channels : 8u;
        for (unsigned c = 0; c < h->channels && 0x18 + 4 * c + 4 <= h->data_offset - 6; ++c) {
            h->hist[c][0] = (int16_t)be16(d + 0x18 + 4 * c);
            h->hist[c][1] = (int16_t)be16(d + 0x18 + 4 * c + 2);
        }
        loops = 0x18 + hist_size;
    }
    if (loops && h->data_offset >= 6 && h->data_offset - 6 >= loops + 0x18) {
        const uint8_t* l = d + loops;
        h->has_loop_info = 1;
        h->loop_padding = be16(l);
        h->loop = be32(l + 4) != 0;
        h->loop_start = be32(l + 8);
        h->loop_start_byte = be32(l + 12);
        h->loop_end = be32(l + 16);
        h->loop_end_byte = be32(l + 20);
    }
    return ADX_OK;
}

uint32_t adx_decode(const AdxHeader* h, const uint8_t* d, size_t n, int16_t* out) {
    const uint32_t ch = h->channels, fs = frame_samples(h);
    memset(out, 0, (size_t)h->total_samples * ch * sizeof(int16_t));
    int32_t h1[ADX_MAX_CHANNELS], h2[ADX_MAX_CHANNELS];
    for (uint32_t c = 0; c < ch; ++c) {
        h1[c] = h->hist[c][0];
        h2[c] = h->hist[c][1];
    }
    uint32_t done = 0;
    size_t off = h->data_offset;
    while (done < h->total_samples) {
        if (off + (size_t)h->block_size * ch > n) break;
        uint32_t count = h->total_samples - done < fs ? h->total_samples - done : fs;
        int end = 0;
        for (uint32_t c = 0; c < ch; ++c) {
            const uint8_t* f = d + off + (size_t)c * h->block_size;
            uint32_t raw = be16(f);
            if (raw & 0x8000) {
                end = 1;
                break;
            }
            int32_t scale = h->encoding == 4 ? (raw <= 12 ? 1 << (12 - raw) : 0) : (int32_t)raw;
            int32_t s1 = h1[c], s2 = h2[c];
            for (uint32_t i = 0; i < count; ++i) {
                uint8_t b = f[2 + i / 2];
                int32_t nib = (i & 1) ? (b & 0x0F) : (b >> 4);
                if (nib >= 8) nib -= 16;
                int32_t s = clamp16(nib * scale + ((h->coef1 * s1 + h->coef2 * s2) >> 12));
                out[(size_t)(done + i) * ch + c] = (int16_t)s;
                s2 = s1;
                s1 = s;
            }
            h1[c] = s1;
            h2[c] = s2;
        }
        if (end) break;
        done += count;
        off += (size_t)h->block_size * ch;
    }
    return done;
}

/* One channel frame: 32 samples x (stride apart), history updated. Tries
 * scales around the open-loop estimate, keeps the one with the lowest
 * squared error of the decoded result (closed loop). */
static void encode_frame(const int32_t* x, uint32_t count, int32_t* h1, int32_t* h2, int16_t c1, int16_t c2,
                         uint8_t* out) {
    int32_t mx = 0, mn = 0, p1 = *h1, p2 = *h2;
    for (uint32_t i = 0; i < count; ++i) {
        int32_t r = x[i] - ((c1 * p1 + c2 * p2) >> 12);
        if (r > mx) mx = r;
        if (r < mn) mn = r;
        p2 = p1;
        p1 = x[i];
    }
    memset(out, 0, 18);
    int32_t base = mx / 7 > -mn / 8 ? mx / 7 : -mn / 8;
    if (base < 1) base = 1;
    static const int kMul[] = {6, 7, 8, 9, 10, 11, 12, 14, 16}; /* x/10 */
    int64_t best_err = -1;
    int32_t best_scale = 1;
    uint8_t best[16];
    int32_t best_h1 = *h1, best_h2 = *h2;
    for (size_t k = 0; k < sizeof kMul / sizeof kMul[0]; ++k) {
        int32_t scale = (int32_t)(((int64_t)base * kMul[k] + 9) / 10);
        if (scale < 1) scale = 1;
        if (scale > 0x7FFF) scale = 0x7FFF;
        uint8_t nb[16] = {0};
        int32_t s1 = *h1, s2 = *h2;
        int64_t err = 0;
        for (uint32_t i = 0; i < count; ++i) {
            int32_t pred = (c1 * s1 + c2 * s2) >> 12;
            int32_t diff = x[i] - pred;
            int32_t q = diff >= 0 ? (diff + scale / 2) / scale : -((-diff + scale / 2) / scale);
            if (q > 7) q = 7;
            if (q < -8) q = -8;
            int32_t y = clamp16(q * scale + pred);
            err += (int64_t)(x[i] - y) * (x[i] - y);
            nb[i / 2] |= (uint8_t)((i & 1) ? (q & 0x0F) : ((q & 0x0F) << 4));
            s2 = s1;
            s1 = y;
        }
        if (best_err < 0 || err < best_err) {
            best_err = err;
            best_scale = scale;
            memcpy(best, nb, 16);
            best_h1 = s1;
            best_h2 = s2;
        }
        if (err == 0) break;
    }
    wbe16(out, (uint32_t)best_scale);
    memcpy(out + 2, best, 16);
    *h1 = best_h1;
    *h2 = best_h2;
}

int adx_encode(const int16_t* pcm, uint32_t frames, const AdxEncodeParams* p, uint8_t** out, size_t* out_size) {
    *out = NULL;
    *out_size = 0;
    if (!p || !pcm || p->channels < 1 || p->channels > ADX_MAX_CHANNELS || p->rate < 1 || p->rate > 384000)
        return ADX_ERR_PARAM;
    const uint32_t ch = p->channels;
    uint8_t version = p->version ? p->version : 3;
    if (version != 3 && version != 4) return ADX_ERR_PARAM;
    uint16_t cutoff = p->cutoff ? p->cutoff : 500;
    uint32_t padding = 0, total = frames, data_offset;
    int loop = p->loop;
    uint32_t ls = p->loop_start, le = p->loop_end;
    const size_t fb = 18u * ch;
    uint32_t loops_at = version == 3 ? 0x14u : 0x18u + (ch > 2 ? 4u * ch : 8u);
    if (p->keep) {
        const AdxHeader* k = p->keep;
        if (k->channels != ch || k->rate != p->rate || k->total_samples != frames) return ADX_ERR_PARAM;
        version = k->version == 4 ? 4 : 3;
        loops_at = version == 3 ? 0x14u : 0x18u + (ch > 2 ? 4u * ch : 8u);
        if (!p->cutoff && k->highpass) cutoff = k->highpass;
        data_offset = k->data_offset;
        if (data_offset < 0x1A || data_offset > 0xFFFF + 4) return ADX_ERR_PARAM;
        if (k->has_loop_info && data_offset - 6 < loops_at + 0x18) return ADX_ERR_PARAM;
    } else {
        if (loop) {
            if (ls >= le || le > frames) return ADX_ERR_PARAM;
            padding = (ADX_FRAME_SAMPLES - ls % ADX_FRAME_SAMPLES) % ADX_FRAME_SAMPLES;
            ls += padding;
            le += padding;
            total += padding;
            /* CRI places the loop start on a 2048-byte sector */
            uint32_t min = (loops_at + 0x18 + 6 + 3) & ~3u;
            uint32_t at = (uint32_t)(((size_t)ls / ADX_FRAME_SAMPLES * fb) % 2048);
            data_offset = (2048 - at) % 2048;
            while (data_offset < min) data_offset += 2048;
        } else {
            data_offset = version == 3 ? 0x20 : 0x28;
        }
    }
    const uint32_t nframes = (total + ADX_FRAME_SAMPLES - 1) / ADX_FRAME_SAMPLES;
    size_t size = data_offset + (size_t)nframes * fb + 18;
    if (p->pad_to > size) size = p->pad_to;
    uint8_t* o = (uint8_t*)calloc(size, 1);
    if (!o) return ADX_ERR_MEMORY;
    o[0] = 0x80;
    wbe16(o + 2, data_offset - 4);
    o[4] = 3;
    o[5] = 18;
    o[6] = 4;
    o[7] = (uint8_t)ch;
    wbe32(o + 8, p->rate);
    wbe32(o + 12, total);
    wbe16(o + 16, cutoff);
    o[18] = version;
    o[19] = 0;
    if (p->keep) {
        const AdxHeader* k = p->keep;
        if (k->has_loop_info) {
            uint8_t* l = o + loops_at;
            wbe16(l, k->loop_padding);
            wbe16(l + 2, 1);
            wbe32(l + 4, (uint32_t)k->loop);
            wbe32(l + 8, k->loop_start);
            wbe32(l + 12, k->loop_start_byte);
            wbe32(l + 16, k->loop_end);
            wbe32(l + 20, k->loop_end_byte);
        }
    } else if (loop) {
        uint8_t* l = o + loops_at;
        wbe16(l, padding);
        wbe16(l + 2, 1);
        wbe32(l + 4, 1);
        wbe32(l + 8, ls);
        wbe32(l + 12, (uint32_t)(data_offset + (size_t)ls / ADX_FRAME_SAMPLES * fb));
        wbe32(l + 16, le);
        wbe32(l + 20, (uint32_t)(data_offset + ((size_t)le + ADX_FRAME_SAMPLES - 1) / ADX_FRAME_SAMPLES * fb));
    }
    memcpy(o + data_offset - 6, "(c)CRI", 6);
    int16_t c1, c2;
    adx_coefficients(cutoff, p->rate, &c1, &c2);
    int32_t h1[ADX_MAX_CHANNELS] = {0}, h2[ADX_MAX_CHANNELS] = {0};
    int32_t x[ADX_FRAME_SAMPLES];
    uint8_t* w = o + data_offset;
    for (uint32_t f = 0; f < nframes; ++f) {
        uint32_t first = f * ADX_FRAME_SAMPLES;
        uint32_t count = total - first < ADX_FRAME_SAMPLES ? total - first : ADX_FRAME_SAMPLES;
        for (uint32_t c = 0; c < ch; ++c) {
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t s = first + i;
                x[i] = s < padding ? 0 : pcm[(size_t)(s - padding) * ch + c];
            }
            encode_frame(x, count, &h1[c], &h2[c], c1, c2, w);
            w += 18;
        }
    }
    wbe16(w, 0x8001); /* end marker block */
    wbe16(w + 2, 0x000E);
    *out = o;
    *out_size = size;
    return ADX_OK;
}
