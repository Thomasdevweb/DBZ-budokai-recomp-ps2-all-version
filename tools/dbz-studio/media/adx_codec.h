/* FR : Décodeur et encodeur CRI ADX écrits pour le projet (types 3 et 4, versions 3 et 4, boucles), bornés, sans Qt. */
/* CRI ADX (the sound format of every Budokai: PS2 AFS entries, GameCube .adx
 * files). Own bounded decoder and encoder, no third-party code.
 *
 * Layout (big-endian): 0x00 u16 0x8000, 0x02 u16 copyright offset (audio
 * data starts at offset + 4, "(c)CRI" just before), 0x04 encoding (2 fixed
 * coefficients, 3 standard, 4 exponential scale, 0x10/0x11 AHX), 0x05
 * block size (18), 0x06 sample bits (4), 0x07 channels, 0x08 rate, 0x0C
 * total samples, 0x10 high-pass cutoff (Hz, gives the two prediction
 * coefficients), 0x12 version (3, 4, 5), 0x13 flags (8 / 9 = encrypted).
 * Loop info: version 3 at 0x14, version 4 at 0x18 + history area (8 bytes
 * for 1-2 channels, 4 per channel above), only when the header is large
 * enough (24 bytes: padding u16, flag u16, flag u32, start sample, start
 * byte, end sample, end byte). Frames: per channel, u16 scale then 32
 * signed 4-bit samples (high nibble first); channels interleaved frame by
 * frame. End marker: a block whose scale has bit 15 set (0x8001).
 *
 * Decoding rule: s = nibble * scale + ((c1 * h1 + c2 * h2) >> 12), clamped
 * to 16 bits; type 4 uses scale' = 1 << (12 - scale); coefficients rounded
 * to nearest. Bit-exact with libavcodec's adpcm_adx (through VLC) on real
 * Budokai 1 and 3 files (mono 24 kHz v3, stereo 48 kHz v3 and v4 looped);
 * ⚠ not compared with CRI's own library. */
#ifndef DBZ_ADX_CODEC_H
#define DBZ_ADX_CODEC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ADX_MAX_CHANNELS 8
#define ADX_FRAME_SAMPLES 32

enum {
    ADX_OK = 0,
    ADX_ERR_SHORT = -1,     /* fewer bytes than the header needs */
    ADX_ERR_MAGIC = -2,     /* not 0x8000 / no "(c)CRI" */
    ADX_ERR_AHX = -3,       /* AHX (MPEG-2 layer II based): not supported */
    ADX_ERR_ENCRYPTED = -4, /* key type 8 / 9: per-game keys, not supported */
    ADX_ERR_ENCODING = -5,  /* encoding other than 3 / 4 (e.g. 2, fixed) */
    ADX_ERR_LAYOUT = -6,    /* block size, bits, channels or rate out of range */
    ADX_ERR_MEMORY = -7,
    ADX_ERR_PARAM = -8
};

typedef struct AdxHeader {
    uint32_t data_offset;   /* first audio byte (copyright offset + 4) */
    uint8_t encoding;       /* 3 or 4 */
    uint8_t block_size;     /* bytes per channel frame (18) */
    uint8_t sample_bits;    /* 4 */
    uint8_t channels;
    uint32_t rate;
    uint32_t total_samples; /* per channel */
    uint16_t highpass;      /* cutoff in Hz */
    uint8_t version, flags;
    int16_t coef1, coef2;
    /* loop (version 3 / 4 with room for it) */
    int has_loop_info;      /* the loop fields are present in the header */
    int loop;               /* loop enabled */
    uint16_t loop_padding;  /* silent samples added before the start so the loop start is frame-aligned */
    uint32_t loop_start, loop_start_byte, loop_end, loop_end_byte;
    /* version 4: history the first frame starts from */
    int16_t hist[ADX_MAX_CHANNELS][2];
} AdxHeader;

/* Text for an error code (French, for the user interface). */
const char* adx_error_text(int code);

/* Coefficients for a cutoff (Hz) at a rate (Hz). */
void adx_coefficients(uint32_t cutoff, uint32_t rate, int16_t* coef1, int16_t* coef2);

/* Reads and checks the header of d[0..n). ADX_OK or an error code. */
int adx_parse(const uint8_t* d, size_t n, AdxHeader* h);

/* Bytes of one frame group (all channels). */
size_t adx_frame_bytes(const AdxHeader* h);

/* Decodes the whole stream into out (total_samples * channels int16,
 * interleaved). Returns the number of sample frames decoded: total_samples,
 * or less if the data is truncated (the rest of out is zeroed). */
uint32_t adx_decode(const AdxHeader* h, const uint8_t* d, size_t n, int16_t* out);

/* Encoder parameters. */
typedef struct AdxEncodeParams {
    uint32_t rate;
    uint8_t channels;      /* 1..8 */
    uint8_t version;       /* 3 or 4 (0 = 3, as Budokai 1) */
    uint16_t cutoff;       /* 0 = 500 Hz */
    int loop;              /* loop points given (in input samples) */
    uint32_t loop_start, loop_end; /* end exclusive, as in the CRI header */
    /* Re-encoding an ADX: its header (same rate, channels, samples). The
     * data offset, loop fields (padding, samples, bytes) and version are
     * kept exactly; the input already holds the padding. NULL otherwise. */
    const AdxHeader* keep;
    size_t pad_to;         /* pad the output with zeros up to this size (0 = none) */
} AdxEncodeParams;

/* Encodes frames sample frames of interleaved 16-bit PCM. On ADX_OK, *out
 * is malloc'd (free() it) and *out_size its size. When a loop start is not
 * frame-aligned (and keep is NULL), silent samples are added before the
 * audio (the CRI way) and the loop points shifted by them. */
int adx_encode(const int16_t* pcm, uint32_t frames, const AdxEncodeParams* p, uint8_t** out, size_t* out_size);

#ifdef __cplusplus
}
#endif
#endif
