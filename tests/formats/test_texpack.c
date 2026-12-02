/* Texture packs (DEC-073): decoding as the GS reads, names, export, a pack
 * .zip read back, damaged pack entries kept as originals. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "formats/ps2_inflate.h"
#include "formats/ps2_png.h"
#include "graphics/ps2_gs.h"
#include "graphics/ps2_texpack.h"

static int checks, failures;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t vram[PS2_GS_VRAM_WORDS];

static uint64_t tex0(uint32_t tbp, uint32_t tbw, uint32_t psm, uint32_t tw, uint32_t th, uint32_t cpsm, uint32_t csa) {
    return (uint64_t)tbp | (uint64_t)tbw << 14 | (uint64_t)psm << 20 | (uint64_t)tw << 26 | (uint64_t)th << 30 | (uint64_t)cpsm << 51 |
           (uint64_t)csa << 56;
}

/* a .zip with stored entries */
static void put16(FILE* f, unsigned v) { fputc((int)(v & 255), f); fputc((int)(v >> 8 & 255), f); }
static void put32(FILE* f, uint32_t v) { put16(f, v & 0xffffu); put16(f, v >> 16); }
static void write_zip(const char* path, int n, const char* const names[], const uint8_t* const data[], const size_t sizes[]) {
    FILE* f = fopen(path, "wb");
    long off[8];
    for (int i = 0; i < n; ++i) {
        off[i] = ftell(f);
        uint32_t crc = ps2_crc32(0, data[i], sizes[i]);
        put32(f, 0x04034b50u); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, crc); put32(f, (uint32_t)sizes[i]); put32(f, (uint32_t)sizes[i]);
        put16(f, (unsigned)strlen(names[i])); put16(f, 0);
        fwrite(names[i], 1, strlen(names[i]), f);
        fwrite(data[i], 1, sizes[i], f);
    }
    long cd = ftell(f);
    for (int i = 0; i < n; ++i) {
        uint32_t crc = ps2_crc32(0, data[i], sizes[i]);
        put32(f, 0x02014b50u); put16(f, 20); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, crc); put32(f, (uint32_t)sizes[i]); put32(f, (uint32_t)sizes[i]);
        put16(f, (unsigned)strlen(names[i])); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0); put32(f, 0);
        put32(f, (uint32_t)off[i]);
        fwrite(names[i], 1, strlen(names[i]), f);
    }
    long end = ftell(f);
    put32(f, 0x06054b50u); put16(f, 0); put16(f, 0); put16(f, (unsigned)n); put16(f, (unsigned)n);
    put32(f, (uint32_t)(end - cd)); put32(f, (uint32_t)cd); put16(f, 0);
    fclose(f);
}

int main(void) {
    Ps2Gs gs;
    ps2_gs_init(&gs, vram);
    /* 32-bit texture 4 x 2 at block 64 */
    for (uint32_t y = 0; y < 2; ++y)
        for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, 64, 1, x, y, 0x80000000u | (y * 4 + x) * 0x010203u);
    uint8_t a[4 * 2 * 4], b[4 * 2 * 4];
    const uint64_t t32 = tex0(64, 1, PS2_PSMCT32, 2, 1, 0, 0);
    CHECK(ps2_texpack_decode(&gs, t32, 0, NULL, a));
    CHECK(a[4 * 5 + 0] == 15 && a[4 * 5 + 1] == 10 && a[4 * 5 + 2] == 5 && a[4 * 5 + 3] == 0x80);
    uint64_t h32 = ps2_texpack_hash(a, 4, 2);
    /* the same picture elsewhere in local memory: the same name */
    for (uint32_t y = 0; y < 2; ++y)
        for (uint32_t x = 0; x < 4; ++x) ps2_gs_write_pixel(vram, PS2_PSMCT32, 2048, 2, x, y, 0x80000000u | (y * 4 + x) * 0x010203u);
    CHECK(ps2_texpack_decode(&gs, tex0(2048, 2, PS2_PSMCT32, 2, 1, 0, 0), 0, NULL, b) && memcmp(a, b, sizeof a) == 0);
    CHECK(ps2_texpack_hash(b, 4, 2) == h32);
    CHECK(ps2_texpack_hash(b, 2, 4) != h32); /* the size is part of the name */
    b[3] ^= 1;
    CHECK(ps2_texpack_hash(b, 4, 2) != h32);
    /* 24-bit: alpha TA0, or 0 for black with AEM */
    ps2_gs_write_pixel(vram, PS2_PSMCT32, 4096, 1, 0, 0, 0x00000000u);
    ps2_gs_write_pixel(vram, PS2_PSMCT32, 4096, 1, 1, 0, 0x00102030u);
    CHECK(ps2_texpack_decode(&gs, tex0(4096, 1, PS2_PSMCT24, 1, 0, 0, 0), 0x8040ull | 1ull << 15, NULL, a));
    CHECK(a[3] == 0 && a[4] == 0x30 && a[5] == 0x20 && a[6] == 0x10 && a[7] == 0x40);
    /* 8-bit with a 32-bit CLUT given by the caller (CSM1 halfword order) */
    uint16_t clut[512] = {0};
    clut[7] = 0x2211;        /* entry 7: R 0x11 G 0x22 */
    clut[256 + 7] = 0x7f33;  /* B 0x33 A 0x7f */
    ps2_gs_write_pixel(vram, PS2_PSMT8, 6144, 2, 0, 0, 7);
    ps2_gs_write_pixel(vram, PS2_PSMT8, 6144, 2, 1, 0, 7);
    CHECK(ps2_texpack_decode(&gs, tex0(6144, 2, PS2_PSMT8, 1, 0, 0, 0), 0, clut, a));
    CHECK(a[0] == 0x11 && a[1] == 0x22 && a[2] == 0x33 && a[3] == 0x7f && memcmp(a, a + 4, 4) == 0);
    /* 16-bit CLUT: TEXA alpha */
    clut[3] = 0x801f; /* red, bit 15 -> TA1 */
    ps2_gs_write_pixel(vram, PS2_PSMT4, 8192, 2, 0, 0, 3);
    CHECK(ps2_texpack_decode(&gs, tex0(8192, 2, PS2_PSMT4, 0, 0, PS2_PSMCT16, 0), 0x55ull << 32 | 0x22u, clut, a));
    CHECK(a[0] == 0xf8 && a[1] == 0 && a[2] == 0 && a[3] == 0x55);
    CHECK(!ps2_texpack_decode(&gs, tex0(0, 1, 0x3f, 1, 1, 0, 0), 0, NULL, a));

    /* export: alpha doubled, written once */
    const char* dir = ".";
    CHECK(ps2_texpack_decode(&gs, t32, 0, NULL, a));
    char path[64];
    snprintf(path, sizeof path, "./%016llx.png", (unsigned long long)h32);
    remove(path);
    CHECK(ps2_texpack_export(dir, h32, a, 4, 2) == 1);
    CHECK(ps2_texpack_export(dir, h32, a, 4, 2) == 0);
    FILE* f = fopen(path, "rb");
    static uint8_t file[4096];
    size_t fsz = f ? fread(file, 1, sizeof file, f) : 0;
    if (f) fclose(f);
    uint8_t* px = NULL;
    uint32_t w = 0, h = 0;
    CHECK(ps2_png_read(file, fsz, &px, &w, &h) && w == 4 && h == 2 && px[3] == 255 && px[4 * 5] == 15);
    free(px);
    remove(path);

    /* a pack: a larger replacement (8 x 4, alpha 254 -> 0x7f), a damaged one */
    uint8_t big[8 * 4 * 4];
    for (int i = 0; i < 8 * 4; ++i) { big[i * 4] = (uint8_t)i; big[i * 4 + 1] = 1; big[i * 4 + 2] = 2; big[i * 4 + 3] = 254; }
    size_t psz = 0;
    uint8_t* png = ps2_png_write(big, 8, 4, &psz);
    uint8_t broken[40];
    memcpy(broken, png, sizeof broken);
    char n1[64], n2[64];
    snprintf(n1, sizeof n1, "textures/%016llx.png", (unsigned long long)h32);
    snprintf(n2, sizeof n2, "%016llX.PNG", 0x123456789abcdef0ull);
    const char* names[] = {"pack.ini", n1, n2};
    const uint8_t* data[] = {(const uint8_t*)"name=x\n", png, broken};
    const size_t sizes[] = {7, psz, sizeof broken};
    write_zip("texpack_test.zip", 3, names, data, sizes);
    char err[256];
    Ps2TexPack* p = ps2_texpack_open("texpack_test.zip", err, sizeof err);
    CHECK(p != NULL);
    if (p) {
        CHECK(ps2_texpack_count(p) == 2);
        CHECK(ps2_texpack_has(p, h32));
        CHECK(ps2_texpack_has(p, 0x123456789abcdef0ull));
        CHECK(!ps2_texpack_has(p, h32 ^ 1));
        uint8_t* r = ps2_texpack_load(p, h32, &w, &h);
        CHECK(r && w == 8 && h == 4 && r[4 * 3] == 3 && r[3] == 0x7f);
        free(r);
        CHECK(ps2_texpack_load(p, 0x123456789abcdef0ull, &w, &h) == NULL); /* damaged: the original stays */
        CHECK(ps2_texpack_load(p, 42, &w, &h) == NULL);
        ps2_texpack_close(p);
    }
    /* DEC-085: free names. "<name>_words.png", and textures.txt naming
     * any file (one file for two textures; it wins over a file name; bad
     * lines skipped) */
    {
        char m1[96], m2[64], list[512];
        snprintf(m1, sizeof m1, "hud/%016llx_goku face.PNG", (unsigned long long)0x1111111111111111ull);
        snprintf(m2, sizeof m2, "%016llxx.png", (unsigned long long)0x2222222222222222ull); /* no separator: not a name */
        snprintf(list, sizeof list,
                 "# my pack\r\n%016llx = art/sky.png\n  %016llX=art/sky.png  # same file\n"
                 "%016llx = missing.png\nnot a line\n%016llx = hud/%016llx_goku face.PNG\n",
                 (unsigned long long)0x3333333333333333ull, (unsigned long long)0x4444444444444444ull,
                 (unsigned long long)0x5555555555555555ull, (unsigned long long)0x1111111111111111ull,
                 (unsigned long long)0x1111111111111111ull);
        size_t bsz = 0;
        uint8_t* png2 = ps2_png_write(big, 4, 2, &bsz);
        const char* nm[] = {"textures.txt", m1, m2, "art/sky.png", "art/x.png"};
        const uint8_t* dm[] = {(const uint8_t*)list, png, png, png2, png};
        const size_t sm[] = {strlen(list), psz, psz, bsz, psz};
        write_zip("texpack_test.zip", 5, nm, dm, sm);
        Ps2TexPack* q = ps2_texpack_open("texpack_test.zip", err, sizeof err);
        CHECK(q != NULL);
        if (q) {
            CHECK(ps2_texpack_count(q) == 3); /* 1111 (list and name, once), 3333, 4444 */
            CHECK(ps2_texpack_has(q, 0x1111111111111111ull));
            CHECK(!ps2_texpack_has(q, 0x2222222222222222ull));
            CHECK(!ps2_texpack_has(q, 0x5555555555555555ull));
            uint8_t* r = ps2_texpack_load(q, 0x4444444444444444ull, &w, &h);
            CHECK(r && w == 4 && h == 2);
            free(r);
            r = ps2_texpack_load(q, 0x1111111111111111ull, &w, &h);
            CHECK(r && w == 8 && h == 4);
            free(r);
            ps2_texpack_close(q);
        }
        free(png2);
    }
    free(png);
    /* not a pack */
    const char* n3[] = {"readme.txt"};
    const uint8_t* d3[] = {(const uint8_t*)"hi"};
    const size_t s3[] = {2};
    write_zip("texpack_test.zip", 1, n3, d3, s3);
    CHECK(ps2_texpack_open("texpack_test.zip", err, sizeof err) == NULL);
    CHECK(ps2_texpack_open("no_such_pack.zip", err, sizeof err) == NULL);
    remove("texpack_test.zip");
    printf("texpack: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
