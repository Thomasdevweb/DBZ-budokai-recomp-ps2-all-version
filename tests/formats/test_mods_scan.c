/* FR : Test de la recherche des mods dans un dossier (DEC-101) : dossiers, .zip, anciens packs, manifestes refusés, état, textures. */
/* Mods found in a folder (DEC-101): a folder mod, a zipped mod, an older
 * texture pack, a bad manifest, a folder without manifest, an id met twice;
 * the state file; the textures of the enabled mods. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0755)
#endif

#include "formats/ps2_inflate.h"
#include "formats/ps2_png.h"
#include "platform/ps2_mods_scan.h"

static int checks, failures;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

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
static void write_file(const char* path, const void* d, size_t n) {
    FILE* f = fopen(path, "wb");
    if (f) { fwrite(d, 1, n, f); fclose(f); }
}
static void write_text(const char* path, const char* t) { write_file(path, t, strlen(t)); }

int main(void) {
    uint8_t px[2 * 2 * 4];
    memset(px, 50, sizeof px);
    size_t ps = 0;
    uint8_t* png = ps2_png_write(px, 2, 2, &ps);
    const char* D = "mods_scan_test";
    MKDIR(D);
    MKDIR("mods_scan_test/folder");
    MKDIR("mods_scan_test/folder/tex");
    MKDIR("mods_scan_test/folder/tex/deep");
    write_text("mods_scan_test/folder/mod.json",
               "{\"format\":1,\"id\":\"b-folder\",\"name\":\"Folder\",\"scope\":\"game\",\"textures\":\"tex\",\"enabled_by_default\":true}");
    write_file("mods_scan_test/folder/tex/deep/1111111111111111.png", png, ps);
    write_text("mods_scan_test/folder/tex/readme.txt", "x");
    MKDIR("mods_scan_test/bad");
    write_text("mods_scan_test/bad/mod.json", "{\"format\":1,\"id\":\"Bad Id\",\"name\":\"x\"}");
    MKDIR("mods_scan_test/plain");
    write_text("mods_scan_test/plain/notes.txt", "not a mod");
    MKDIR("mods_scan_test/twin");
    write_text("mods_scan_test/twin/mod.json", "{\"format\":1,\"id\":\"b-folder\",\"name\":\"Twin\"}");
    const char* json = "{\"format\":1,\"id\":\"a-zip\",\"name\":\"Zip\",\"textures\":\"t\"}";
    const char* zn[] = {"mod.json", "t/2222222222222222.png"};
    const uint8_t* zd[] = {(const uint8_t*)json, png};
    const size_t zs[] = {strlen(json), ps};
    write_zip("mods_scan_test/zipped.zip", 2, zn, zd, zs);
    const char* ln[] = {"3333333333333333.png"};
    const uint8_t* ld[] = {png};
    const size_t ls[] = {ps};
    write_zip("mods_scan_test/Old Pack.ZIP", 1, ln, ld, ls);

    Ps2Mod mods[8];
    uint32_t n = ps2_mods_scan(D, mods, 8, "a-zip=1\nb-folder=0\npack-old-pack=1\n", stdout);
    CHECK(n == 3);
    if (n == 3) {
        CHECK(strcmp(mods[0].id, "a-zip") == 0 && mods[0].zipped && mods[0].enabled && !mods[0].legacy_pack);
        CHECK(strcmp(mods[1].id, "b-folder") == 0 && !mods[1].zipped && !mods[1].enabled && mods[1].scope == PS2_MOD_SCOPE_GAME);
        CHECK(strcmp(mods[2].id, "pack-old-pack") == 0 && mods[2].legacy_pack && mods[2].enabled && strcmp(mods[2].name, "Old Pack") == 0);
        Ps2TexPack* p = ps2_texpack_new();
        CHECK(ps2_mods_add_textures(mods, n, p, stdout) == 2); /* folder mod off */
        CHECK(ps2_texpack_has(p, 0x2222222222222222ull) && ps2_texpack_has(p, 0x3333333333333333ull) &&
              !ps2_texpack_has(p, 0x1111111111111111ull));
        ps2_texpack_close(p);
        mods[1].enabled = 1;
        p = ps2_texpack_new();
        CHECK(ps2_mods_add_textures(mods, n, p, stdout) == 3);
        CHECK(ps2_texpack_has(p, 0x1111111111111111ull));
        ps2_texpack_close(p);
        char st[512];
        CHECK(ps2_mods_state_write(mods, n, st, sizeof st) > 0 && ps2_mods_state(st, "b-folder", 0) == 1);
    }
    for (uint32_t i = 0; i < n; ++i) ps2_mod_free(&mods[i]);
    /* without state: the manifests' defaults; older packs off */
    n = ps2_mods_scan(D, mods, 8, NULL, NULL);
    CHECK(n == 3 && !mods[0].enabled && mods[1].enabled && !mods[2].enabled);
    for (uint32_t i = 0; i < n; ++i) ps2_mod_free(&mods[i]);
    CHECK(ps2_mods_scan("mods_scan_test/none", mods, 8, NULL, NULL) == 0);
    free(png);
    printf("mods-scan: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
