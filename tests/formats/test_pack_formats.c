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
