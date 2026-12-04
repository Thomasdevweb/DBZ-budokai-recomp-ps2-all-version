/* DEFLATE, PNG and .zip readers of the texture packs (DEC-073): known
 * files made by Python's zlib / zipfile, PNG write then read, and damaged
 * inputs (every truncation, bit flips) that must fail cleanly (run under
 * AddressSanitizer in the debug-asan build). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "formats/ps2_inflate.h"
#include "formats/ps2_png.h"
#include "formats/ps2_zip.h"
#include "pack_fixtures.h"

static int checks, failures;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void inflate_known(void) {
    static uint8_t out[6000], want[5000];
    for (int i = 0; i < 5000; ++i) want[i] = (uint8_t)(((i * 7) ^ (i >> 3)) % 23 + 65);
    size_t n = 0;
    CHECK(ps2_zlib_inflate(zlib_dyn, sizeof zlib_dyn, out, sizeof out, &n) == PS2_INFLATE_OK);
    CHECK(n == 5000 && memcmp(out, want, 5000) == 0);
    CHECK(ps2_zlib_inflate(zlib_stored, sizeof zlib_stored, out, sizeof out, &n) == PS2_INFLATE_OK);
    CHECK(n == 5000 && memcmp(out, want, 5000) == 0);
    /* output too small */
    CHECK(ps2_zlib_inflate(zlib_dyn, sizeof zlib_dyn, out, 4999, &n) == PS2_INFLATE_FULL);
    /* Adler-32 checked */
    static uint8_t bad[sizeof zlib_dyn];
    memcpy(bad, zlib_dyn, sizeof bad);
    bad[sizeof bad - 1] ^= 1;
    CHECK(ps2_zlib_inflate(bad, sizeof bad, out, sizeof out, &n) == PS2_INFLATE_BAD);
    /* every truncation fails without reading past the end */
    int clean = 1;
    for (size_t k = 0; k < sizeof zlib_dyn; ++k) {
        uint8_t* t = malloc(k ? k : 1);
        memcpy(t, zlib_dyn, k);
        if (ps2_zlib_inflate(t, k, out, sizeof out, &n) == PS2_INFLATE_OK) clean = 0;
        free(t);
    }
    CHECK(clean);
    /* bit flips: any result, never out of range (ASan) */
    for (size_t k = 2; k < sizeof zlib_dyn; k += 7) {
        memcpy(bad, zlib_dyn, sizeof bad);
        bad[k] ^= (uint8_t)(1u << (k % 8));
        (void)ps2_zlib_inflate(bad, sizeof bad, out, sizeof out, &n);
    }
    /* ISSUE-120 (table decoder, 64-bit bit buffer): a Huffman block, an
     * empty stored block (zlib Z_FULL_FLUSH: bytes read ahead go back to the
     * input) then Huffman blocks with overlapping copies; Python's zlib */
    static const uint8_t mixed[] = {
        0x78, 0xda, 0xca, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8, 0x40, 0x22, 0xcb, 0xf3, 0x8b, 0x72, 0x52,
        0x50, 0x44, 0x46, 0xc5, 0x87, 0xae, 0x38, 0x00, 0x00, 0x00, 0xff, 0xff, 0x63, 0x60, 0x64, 0x62,
        0x66, 0x61, 0x65, 0x63, 0xe7, 0xe0, 0xe4, 0xe2, 0xe6, 0xe1, 0xe5, 0xe3, 0x17, 0x10, 0x14, 0x12,
        0x16, 0x11, 0x15, 0x13, 0x97, 0x90, 0x94, 0x92, 0x96, 0x91, 0x95, 0x93, 0x57, 0x50, 0x54, 0x52,
        0x56, 0x51, 0x55, 0x53, 0xd7, 0xd0, 0xd4, 0xd2, 0xd6, 0xd1, 0xd5, 0xd3, 0x37, 0x30, 0x34, 0x32,
        0x36, 0x31, 0x35, 0x33, 0xb7, 0xb0, 0xb4, 0xb2, 0xb6, 0xb1, 0xb5, 0xb3, 0x77, 0x70, 0x74, 0x72,
        0x76, 0x71, 0x75, 0x73, 0xf7, 0xf0, 0xf4, 0xf2, 0xf6, 0xf1, 0xf5, 0xf3, 0x0f, 0x08, 0x0c, 0x0a,
        0x0e, 0x09, 0x0d, 0x0b, 0x8f, 0x88, 0x8c, 0x8a, 0x8e, 0x89, 0x8d, 0x8b, 0x4f, 0x48, 0x4c, 0x4a,
        0x4e, 0x49, 0x4d, 0x4b, 0xcf, 0xc8, 0xcc, 0xca, 0xce, 0xc9, 0xcd, 0xcb, 0x2f, 0x28, 0x2c, 0x2a,
        0x2e, 0x29, 0x2d, 0x2b, 0xaf, 0xa8, 0xac, 0xaa, 0xae, 0xa9, 0xad, 0xab, 0x6f, 0x68, 0x6c, 0x6a,
        0x6e, 0x69, 0x6d, 0x6b, 0xef, 0xe8, 0xec, 0xea, 0xee, 0xe9, 0xed, 0xeb, 0x9f, 0x30, 0x71, 0xd2,
        0xe4, 0x29, 0x53, 0xa7, 0x4d, 0x9f, 0x31, 0x73, 0xd6, 0xec, 0x39, 0x73, 0xe7, 0xcd, 0x5f, 0xb0,
        0x70, 0xd1, 0xe2, 0x25, 0x4b, 0x97, 0x2d, 0x5f, 0xb1, 0x72, 0xd5, 0xea, 0x35, 0x6b, 0xd7, 0xad,
        0xdf, 0xb0, 0x71, 0xd3, 0xe6, 0x2d, 0x5b, 0xb7, 0x6d, 0xdf, 0xb1, 0x73, 0xd7, 0xee, 0x3d, 0x7b,
        0xf7, 0xed, 0x3f, 0x70, 0xf0, 0xd0, 0xe1, 0x23, 0x47, 0x8f, 0x1d, 0x3f, 0x71, 0xf2, 0xd4, 0xe9,
        0x33, 0x67, 0xcf, 0x9d, 0xbf, 0x70, 0xf1, 0xd2, 0xe5, 0x2b, 0x57, 0xaf, 0x5d, 0xbf, 0x71, 0xf3,
        0xd6, 0xed, 0x3b, 0x77, 0xef, 0xdd, 0x7f, 0xf0, 0xf0, 0xd1, 0xe3, 0x27, 0x4f, 0x9f, 0x3d, 0x7f,
        0xf1, 0xf2, 0xd5, 0xeb, 0x37, 0x6f, 0xdf, 0xbd, 0xff, 0xf0, 0xf1, 0xd3, 0xe7, 0x2f, 0x5f, 0xbf,
        0x7d, 0xff, 0xf1, 0xf3, 0xd7, 0xef, 0x3f, 0x7f, 0xff, 0xfd, 0x67, 0x18, 0xf5, 0xff, 0x88, 0xf6,
        0x3f, 0x00, 0x72, 0x5d, 0x30, 0x6f};
    static uint8_t want2[480 + 768];
    for (int i = 0; i < 480; ++i) want2[i] = (uint8_t)"hello hello hello world "[i % 24];
    for (int i = 0; i < 768; ++i) want2[480 + i] = (uint8_t)(i & 255);
    CHECK(ps2_zlib_inflate(mixed, sizeof mixed, out, sizeof out, &n) == PS2_INFLATE_OK);
    CHECK(n == sizeof want2 && memcmp(out, want2, sizeof want2) == 0);
    /* raw stream followed by other bytes: in_used stops at the stream's end */
    static uint8_t tail[sizeof mixed + 16];
    memcpy(tail, mixed + 2, sizeof mixed - 6);
    memset(tail + sizeof mixed - 6, 0xa5, sizeof tail - (sizeof mixed - 6));
    size_t used = 0;
    CHECK(ps2_inflate(tail, sizeof tail, out, sizeof out, &n, &used) == PS2_INFLATE_OK);
    CHECK(used == sizeof mixed - 6 && n == sizeof want2);
    int clean2 = 1;
    for (size_t k = 0; k < sizeof mixed; ++k) { /* exact-size copies: ASan sees any read past the end */
        uint8_t* t = malloc(k ? k : 1);
        memcpy(t, mixed, k);
        if (ps2_zlib_inflate(t, k, out, sizeof out, &n) == PS2_INFLATE_OK) clean2 = 0;
        free(t);
    }
    CHECK(clean2);
    /* CRC-32 and Adler-32 reference values ("123456789") */
    CHECK(ps2_crc32(0, (const uint8_t*)"123456789", 9) == 0xcbf43926u);
    CHECK(ps2_adler32(1, (const uint8_t*)"123456789", 9) == 0x091e01deu);
}

static void png_known(void) {
    uint8_t* px = NULL;
    uint32_t w = 0, h = 0;
    CHECK(ps2_png_read(png_rgba, sizeof png_rgba, &px, &w, &h));
    CHECK(w == 5 && h == 4 && px && memcmp(px, png_rgba_pixels, sizeof png_rgba_pixels) == 0); /* filters 1..4 */
    free(px);
    CHECK(ps2_png_read(png_rgba_fixed, sizeof png_rgba_fixed, &px, &w, &h));
    CHECK(w == 5 && h == 4 && px && memcmp(px, png_rgba_pixels, sizeof png_rgba_pixels) == 0);
    free(px);
    /* 4-bit palette with tRNS: entries 0 (red, alpha 128), 1 (green), 2 (blue, opaque) */
    CHECK(ps2_png_read(png_pal, sizeof png_pal, &px, &w, &h));
    static const uint8_t want[24] = {255, 0, 0, 128, 0, 255, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 255, 0, 255, 255, 0, 0, 128};
    CHECK(w == 3 && h == 2 && px && memcmp(px, want, 24) == 0);
    free(px);
    /* write, read back */
    uint8_t img[7 * 3 * 4];
    for (int i = 0; i < (int)sizeof img; ++i) img[i] = (uint8_t)(i * 37 + 11);
    size_t sz = 0;
    uint8_t* f = ps2_png_write(img, 7, 3, &sz);
    CHECK(f != NULL);
    CHECK(f && ps2_png_read(f, sz, &px, &w, &h) && w == 7 && h == 3 && memcmp(px, img, sizeof img) == 0);
    free(px);
    /* damaged files: every truncation refused, flips handled */
    int clean = 1;
    for (size_t k = 0; f && k < sz; ++k)
        if (ps2_png_read(f, k, &px, &w, &h)) { clean = 0; free(px); }
    CHECK(clean);
    static uint8_t bad[sizeof png_rgba];
    for (size_t k = 0; k < sizeof bad; ++k) {
        memcpy(bad, png_rgba, sizeof bad);
        bad[k] ^= 0x10;
        if (ps2_png_read(bad, sizeof bad, &px, &w, &h)) free(px); /* CRC catches almost all: never out of range */
    }
    free(f);
    CHECK(ps2_png_write(img, 0, 3, &sz) == NULL);
}

static void zip_known(void) {
    Ps2Zip z;
    CHECK(ps2_zip_open(&z, zip_pack, sizeof zip_pack));
    CHECK(z.count == 4);
    int found_png = 0, found_ini = 0, found_evil = 0, found_dir = 0;
    for (uint32_t i = 0; i < z.count; ++i) {
        const Ps2ZipEntry* e = &z.entries[i];
        if (strcmp(e->name, "textures/0123456789abcdef.png") == 0) {
            uint8_t* d = ps2_zip_extract(&z, i, 1u << 20);
            found_png = d && e->size == sizeof png_rgba && memcmp(d, png_rgba, sizeof png_rgba) == 0 && e->method == 8;
            free(d);
            CHECK(ps2_zip_extract(&z, i, 10) == NULL); /* larger than allowed */
            CHECK(ps2_zip_safe_name(e->name));
        } else if (strcmp(e->name, "pack.ini") == 0) {
            uint8_t* d = ps2_zip_extract(&z, i, 1024);
            found_ini = d && e->method == 0 && e->size == 10 && memcmp(d, "name=Test\n", 10) == 0;
            free(d);
        } else if (strcmp(e->name, "../evil.png") == 0) {
            found_evil = 1;
            CHECK(!ps2_zip_safe_name(e->name));
        } else if (strcmp(e->name, "textures/") == 0) {
            found_dir = e->is_dir;
            CHECK(ps2_zip_extract(&z, i, 1024) == NULL);
        }
    }
    CHECK(found_png);
    CHECK(found_ini);
    CHECK(found_evil);
    CHECK(found_dir);
    ps2_zip_close(&z);
    CHECK(!ps2_zip_safe_name("/etc/passwd"));
    CHECK(!ps2_zip_safe_name("C:/x.png"));
    CHECK(!ps2_zip_safe_name("a\\..\\b"));
    CHECK(!ps2_zip_safe_name("a/../b"));
    CHECK(!ps2_zip_safe_name("a//b"));
    CHECK(!ps2_zip_safe_name("./a"));
    CHECK(ps2_zip_safe_name("textures/a.png"));
    CHECK(ps2_zip_safe_name("a..b/c"));
    /* damaged archives: open or extract may fail, never out of range */
    static uint8_t bad[sizeof zip_pack];
    int truncs = 1;
    for (size_t k = 0; k < sizeof zip_pack; ++k) {
        if (ps2_zip_open(&z, zip_pack, k)) {
            for (uint32_t i = 0; i < z.count; ++i) free(ps2_zip_extract(&z, i, 1u << 20));
            ps2_zip_close(&z);
            truncs = 0; /* the directory is at the end: any truncation loses it */
        }
    }
    CHECK(truncs);
    for (size_t k = 0; k < sizeof bad; ++k) {
        memcpy(bad, zip_pack, sizeof bad);
        bad[k] ^= 0xff;
        if (ps2_zip_open(&z, bad, sizeof bad)) {
            for (uint32_t i = 0; i < z.count; ++i) free(ps2_zip_extract(&z, i, 1u << 20));
            ps2_zip_close(&z);
        }
    }
}

/* DEC-104: the archive read from a file gives the same entries and bytes
 * as in memory; damaged or truncated files never read out of range */
static int write_file(const char* path, const uint8_t* d, size_t n) {
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(d, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}
/* DEC-104: a ZIP64 archive (all of the entry's values and the directory's
 * place in ZIP64 records, as tools write past 2 or 4 GiB) */
static size_t put16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); return 2; }
static size_t put32(uint8_t* p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); return 4; }
static size_t put64(uint8_t* p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); return 8; }
static size_t zip64_archive(uint8_t* b) {
    static const char text[] = "hello zip64";
    const uint32_t n = sizeof text - 1, crc = ps2_crc32(0, (const uint8_t*)text, n);
    size_t o = 0;
    o += put32(b + o, 0x04034b50u); o += put16(b + o, 45); o += put16(b + o, 0); o += put16(b + o, 0);
    o += put32(b + o, 0); o += put32(b + o, crc); o += put32(b + o, n); o += put32(b + o, n);
    o += put16(b + o, 5); o += put16(b + o, 0); memcpy(b + o, "a.txt", 5); o += 5;
    memcpy(b + o, text, n); o += n;
    size_t cd = o;
    o += put32(b + o, 0x02014b50u); o += put16(b + o, 45); o += put16(b + o, 45); o += put16(b + o, 0); o += put16(b + o, 0);
    o += put32(b + o, 0); o += put32(b + o, crc); o += put32(b + o, 0xffffffffu); o += put32(b + o, 0xffffffffu);
    o += put16(b + o, 5); o += put16(b + o, 28); o += put16(b + o, 0); o += put16(b + o, 0); o += put16(b + o, 0);
    o += put32(b + o, 0); o += put32(b + o, 0xffffffffu); memcpy(b + o, "a.txt", 5); o += 5;
    o += put16(b + o, 1); o += put16(b + o, 24); o += put64(b + o, n); o += put64(b + o, n); o += put64(b + o, 0);
    size_t cd_size = o - cd, z64 = o;
    o += put32(b + o, 0x06064b50u); o += put64(b + o, 44); o += put16(b + o, 45); o += put16(b + o, 45);
    o += put32(b + o, 0); o += put32(b + o, 0); o += put64(b + o, 1); o += put64(b + o, 1); o += put64(b + o, cd_size); o += put64(b + o, cd);
    o += put32(b + o, 0x07064b50u); o += put32(b + o, 0); o += put64(b + o, z64); o += put32(b + o, 1);
    o += put32(b + o, 0x06054b50u); o += put16(b + o, 0); o += put16(b + o, 0); o += put16(b + o, 0xffffu); o += put16(b + o, 0xffffu);
    o += put32(b + o, 0xffffffffu); o += put32(b + o, 0xffffffffu); o += put16(b + o, 0);
    return o;
}
static void zip64_known(void) {
    static uint8_t b[512], bad[512];
    size_t n = zip64_archive(b);
    Ps2Zip z;
    CHECK(ps2_zip_open(&z, b, n));
    CHECK(z.count == 1 && strcmp(z.entries[0].name, "a.txt") == 0 && z.entries[0].size == 11 && z.entries[0].local_offset == 0);
    uint8_t* d = z.count ? ps2_zip_extract(&z, 0, 64) : NULL;
    CHECK(d && memcmp(d, "hello zip64", 11) == 0);
    free(d);
    ps2_zip_close(&z);
    const char* path = "test_pack_formats_zip64.tmp";
    FILE* f = fopen(path, "wb");
    CHECK(f && fwrite(b, 1, n, f) == n);
    if (f) fclose(f);
    CHECK(ps2_zip_open_file(&z, path));
    d = z.count ? ps2_zip_extract(&z, 0, 64) : NULL;
    CHECK(d && memcmp(d, "hello zip64", 11) == 0);
    free(d);
    ps2_zip_close(&z);
    remove(path);
    for (size_t k = 0; k < n; ++k) { /* damaged: never out of range */
        memcpy(bad, b, n);
        bad[k] ^= 0xff;
        if (ps2_zip_open(&z, bad, n)) {
            for (uint32_t i = 0; i < z.count; ++i) free(ps2_zip_extract(&z, i, 1u << 20));
            ps2_zip_close(&z);
        }
        CHECK(!ps2_zip_open(&z, b, k) || (ps2_zip_close(&z), 0));
    }
}

static void zip_file(void) {
    const char* path = "test_pack_formats_zip.tmp";
    Ps2Zip m, z;
    CHECK(write_file(path, zip_pack, sizeof zip_pack));
    CHECK(ps2_zip_open(&m, zip_pack, sizeof zip_pack));
    CHECK(ps2_zip_open_file(&z, path));
    CHECK(z.count == m.count && z.data == NULL && z.size == sizeof zip_pack);
    for (uint32_t i = 0; i < z.count && i < m.count; ++i) {
        CHECK(strcmp(z.entries[i].name, m.entries[i].name) == 0);
        uint8_t* a = ps2_zip_extract(&m, i, 1u << 20);
        uint8_t* b = ps2_zip_extract(&z, i, 1u << 20);
        CHECK((a == NULL) == (b == NULL));
        if (a && b) CHECK(memcmp(a, b, m.entries[i].size) == 0);
        free(a);
        free(b);
    }
    ps2_zip_close(&m);
    ps2_zip_close(&z);
    CHECK(!ps2_zip_open_file(&z, "no_such_file.zip"));
    static uint8_t bad[sizeof zip_pack];
    for (size_t k = 0; k < sizeof zip_pack; ++k) {
        CHECK(write_file(path, zip_pack, k));
        CHECK(!ps2_zip_open_file(&z, path)); /* the directory is at the end */
        memcpy(bad, zip_pack, sizeof bad);
        bad[k] ^= 0xff;
        CHECK(write_file(path, bad, sizeof bad));
        if (ps2_zip_open_file(&z, path)) {
            for (uint32_t i = 0; i < z.count; ++i) free(ps2_zip_extract(&z, i, 1u << 20));
            ps2_zip_close(&z);
        }
    }
    /* the file changed after the directory was read: extraction fails cleanly */
    CHECK(write_file(path, zip_pack, sizeof zip_pack));
    CHECK(ps2_zip_open_file(&z, path));
    CHECK(write_file(path, zip_pack, 40));
    for (uint32_t i = 0; i < z.count; ++i) CHECK(ps2_zip_extract(&z, i, 1u << 20) == NULL || z.entries[i].local_offset + 30u + z.entries[i].comp_size <= 40u);
    ps2_zip_close(&z);
    remove(path);
}

int main(void) {
    inflate_known();
    png_known();
    zip_file();
    zip64_known();
    zip_known();
    printf("pack-formats: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
