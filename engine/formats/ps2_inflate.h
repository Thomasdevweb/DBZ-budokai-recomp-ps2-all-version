/* DEFLATE decoder (RFC 1951) and zlib wrapper (RFC 1950), DEC-073.
 *
 * Reads the compressed data of .zip entries and of PNG images (community
 * texture packs). Written from the RFCs, without a library: the input is
 * untrusted, so every read and every write is bounded, and a malformed
 * stream returns an error instead of reading or writing out of range. */
#ifndef PS2_INFLATE_H
#define PS2_INFLATE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_INFLATE_OK = 0,
    PS2_INFLATE_BAD = -1,      /* malformed stream */
    PS2_INFLATE_TRUNCATED = -2,/* input ended before the last block */
    PS2_INFLATE_FULL = -3,     /* output larger than out_size */
};

/* Raw DEFLATE: in[0..in_size) -> out[0..out_size). *out_len = bytes written,
 * *in_used = input bytes consumed (whole bytes, after the final block). */
int ps2_inflate(const uint8_t* in, size_t in_size, uint8_t* out, size_t out_size, size_t* out_len, size_t* in_used);
/* zlib stream (2-byte header, DEFLATE, Adler-32 checked). */
int ps2_zlib_inflate(const uint8_t* in, size_t in_size, uint8_t* out, size_t out_size, size_t* out_len);

uint32_t ps2_adler32(uint32_t a, const uint8_t* p, size_t n);
uint32_t ps2_crc32(uint32_t crc, const uint8_t* p, size_t n); /* crc = 0 to start */

#ifdef __cplusplus
}
#endif
#endif
