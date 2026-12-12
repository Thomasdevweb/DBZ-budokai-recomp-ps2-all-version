/* FR : Tests des mods (DEC-101) : JSON, manifeste, patchs, état, fichiers AFS remplacés sur le disque, packs de textures multi-sources. */
/* Mods (DEC-101): JSON reader, manifest checks, memory patches, the state
 * file, AFS entries replaced through the disc overlay, texture packs made
 * of several sources (folder and zipped mod). */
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
#include "formats/ps2_json.h"
#include "formats/ps2_png.h"
#include "graphics/ps2_texpack.h"
#include "runtime/ps2_mods.h"

static int checks, failures;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static Ps2Json* J(const char* s) {
    char err[200];
    Ps2Json* j = ps2_json_parse(s, strlen(s), err, sizeof err);
    return j;
}
static int bad_json(const char* s) {
    char err[200];
    Ps2Json* j = ps2_json_parse(s, strlen(s), err, sizeof err);
    ps2_json_free(j);
    return j == NULL && err[0] != 0;
}

static void json(void) {
    Ps2Json* j = J("{\"a\": [1, -2.5e1, true, false, null, \"x\\u00e9\\ud83d\\ude00\\n\"], \"b\": {\"c\": \"0x10\"}, \"d\": 4294967295}");
    CHECK(j != NULL);
    if (j) {
        const Ps2Json* a = ps2_json_get(j, "a");
        CHECK(ps2_json_count(a) == 6);
        CHECK(ps2_json_at(a, 0)->num == 1.0 && ps2_json_at(a, 1)->num == -25.0);
        int b = 0;
        CHECK(ps2_json_bool(ps2_json_at(a, 2), &b) && b == 1);
        CHECK(ps2_json_bool(ps2_json_at(a, 3), &b) && b == 0);
        CHECK(ps2_json_at(a, 4)->type == PS2_JSON_NULL);
        CHECK(strcmp(ps2_json_string(ps2_json_at(a, 5), ""), "x\xc3\xa9\xf0\x9f\x98\x80\n") == 0);
        uint32_t v = 0;
        CHECK(ps2_json_u32(ps2_json_get(ps2_json_get(j, "b"), "c"), &v) && v == 16);
        CHECK(ps2_json_u32(ps2_json_get(j, "d"), &v) && v == 4294967295u);
        CHECK(ps2_json_at(a, 6) == NULL && ps2_json_get(j, "zz") == NULL);
        ps2_json_free(j);
    }
    Ps2Json* k = J(" \xef\xbb\xbf");
    CHECK(k == NULL);
    k = J("\xef\xbb\xbf[0.5, 1e-2, 0]");
    CHECK(k && ps2_json_at(k, 0)->num == 0.5 && ps2_json_at(k, 1)->num > 0.0099 && ps2_json_at(k, 1)->num < 0.0101);
    ps2_json_free(k);
    CHECK(bad_json(""));
    CHECK(bad_json("{\"a\":1,}"));
    CHECK(bad_json("[1 2]"));
    CHECK(bad_json("{\"a\":1,\"a\":2}"));
    CHECK(bad_json("\"\\ud800\""));
    CHECK(bad_json("\"\\udc00\""));
    CHECK(bad_json("\"\xc3\x28\""));
    CHECK(bad_json("\"a\nb\""));
    CHECK(bad_json("01"));
    CHECK(bad_json("1."));
    CHECK(bad_json("[1] 2"));
    CHECK(bad_json("tru"));
    CHECK(bad_json("\"\\q\""));
    char deep[200];
    memset(deep, '[', 100);
    memset(deep + 100, ']', 100);
    CHECK(ps2_json_parse(deep, 200, deep, 0) == NULL); /* deeper than 32 */
    uint32_t v;
    Ps2Json* n = J("[-1, 1.5, 4294967296, \"0x123456789\", \"12a\", \"\"]");
    for (size_t i = 0; n && i < 6; ++i) CHECK(!ps2_json_u32(ps2_json_at(n, i), &v));
    ps2_json_free(n);
}

static int parse(Ps2Mod* m, const char* s, char* err) {
    memset(m, 0, sizeof *m);
    return ps2_mod_parse(m, s, strlen(s), err, 200);
}

static void manifest(void) {
    char err[200];
    Ps2Mod m;
    const char* ok =
        "{\"format\":1,\"id\":\"goku-hd\",\"name\":\"Goku HD\",\"version\":\"1.0\",\"scope\":\"game\",\"enabled_by_default\":true,"
        "\"textures\":\"textures\",\"files\":[{\"archive\":\"/USR/DATA_JP.AFS\",\"entry\":3,\"file\":\"files/3.bin\"}],"
        "\"patches\":[{\"address\":\"0x00100000\",\"type\":\"u32\",\"value\":\"0xdeadbeef\"},"
        "{\"address\":\"0xa0100010\",\"type\":\"u8\",\"value\":255,\"when\":\"once\",\"if\":{\"address\":\"0x100020\",\"type\":\"u16\",\"equals\":7}},"
        "{\"address\":\"0x100030\",\"type\":\"f32\",\"value\":0.75}]}";
    CHECK(parse(&m, ok, err));
    CHECK(strcmp(m.id, "goku-hd") == 0 && strcmp(m.name, "Goku HD") == 0 && m.scope == PS2_MOD_SCOPE_GAME && m.enabled_by_default);
    CHECK(strcmp(m.textures, "textures") == 0 && m.files == 1 && m.file[0].entry == 3 && strcmp(m.file[0].file, "files/3.bin") == 0);
    CHECK(m.patches == 3 && m.patch[0].value == 0xdeadbeefu && m.patch[0].size == 4);
    CHECK(m.patch[1].addr == 0x00100010u && m.patch[1].once && m.patch[1].has_if && m.patch[1].if_size == 2 && m.patch[1].if_value == 7);
    CHECK(m.patch[2].value == 0x3f400000u);
    /* patches written into memory */
    static uint8_t ram[0x200000];
    m.enabled = 1;
    CHECK(ps2_mods_patch(&m, 1, ram, sizeof ram) == 2); /* "if" not met yet */
    CHECK(ram[0x100000] == 0xef && ram[0x100003] == 0xde && ram[0x100010] == 0);
    ram[0x100020] = 7;
    CHECK(ps2_mods_patch(&m, 1, ram, sizeof ram) == 3 && ram[0x100010] == 255);
    ram[0x100010] = 1;
    CHECK(ps2_mods_patch(&m, 1, ram, sizeof ram) == 2 && ram[0x100010] == 1); /* once: done */
    ps2_mod_rearm(&m);
    CHECK(ps2_mods_patch(&m, 1, ram, sizeof ram) == 3 && ram[0x100010] == 255);
    m.enabled = 0;
    ram[0x100000] = 0;
    CHECK(ps2_mods_patch(&m, 1, ram, sizeof ram) == 0 && ram[0x100000] == 0);
    m.enabled = 1;
    CHECK(ps2_mods_patch(&m, 1, ram, 0x100002) == 0); /* outside the memory given: skipped */
    ps2_mod_free(&m);
    /* refused manifests */
    CHECK(!parse(&m, "{\"format\":2,\"id\":\"a\",\"name\":\"A\"}", err) && strstr(err, "format"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"A b\",\"name\":\"A\"}", err) && strstr(err, "id"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\"}", err) && strstr(err, "name"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\",\"name\":\"A\",\"scope\":\"both\"}", err) && strstr(err, "scope"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\",\"name\":\"A\",\"textures\":\"../x\"}", err) && strstr(err, "textures"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\",\"name\":\"A\",\"patches\":[{\"address\":2,\"type\":\"u32\",\"value\":1}]}", err) &&
          strstr(err, "aligned"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\",\"name\":\"A\",\"patches\":[{\"address\":2,\"type\":\"u8\",\"value\":256}]}", err) &&
          strstr(err, "value"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\",\"name\":\"A\",\"patches\":[{\"address\":4,\"type\":\"i64\",\"value\":1}]}", err) &&
          strstr(err, "type"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\",\"name\":\"A\",\"patches\":[{\"address\":4,\"value\":1,\"when\":\"never\"}]}", err) &&
          strstr(err, "when"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\",\"name\":\"A\",\"files\":[{\"archive\":\"USR/A.AFS\",\"entry\":1,\"file\":\"x\"}]}", err) &&
          strstr(err, "file 1"));
    CHECK(!parse(&m, "{\"format\":1,\"id\":\"a\",\"name\":\"A\",\"files\":[{\"archive\":\"/A.AFS\",\"entry\":1,\"file\":\"/etc/x\"}]}", err));
    CHECK(!parse(&m, "[1]", err));
    CHECK(!parse(&m, "{\"format\":1,", err) && strstr(err, "line 1"));
    /* paths inside a mod */
    CHECK(ps2_mod_path_ok("textures/a.png") && ps2_mod_path_ok("a"));
    CHECK(!ps2_mod_path_ok("") && !ps2_mod_path_ok("/a") && !ps2_mod_path_ok("a/../b") && !ps2_mod_path_ok("./a") &&
          !ps2_mod_path_ok("a//b") && !ps2_mod_path_ok("C:/a") && !ps2_mod_path_ok("a\\b") && !ps2_mod_path_ok("a/"));
    /* state file */
    const char* st = "# x\nalpha=1\nbeta=0\r\ngamma=2\nalph=0\n";
    CHECK(ps2_mods_state(st, "alpha", 0) == 1 && ps2_mods_state(st, "beta", 1) == 0 && ps2_mods_state(st, "gamma", 1) == 1 &&
          ps2_mods_state(st, "delta", 0) == 0 && ps2_mods_state(st, "alph", 1) == 0);
    Ps2Mod two[2];
    memset(two, 0, sizeof two);
    strcpy(two[0].id, "a");
    two[0].enabled = 1;
    strcpy(two[1].id, "b.c");
    char out[200];
    size_t l = ps2_mods_state_write(two, 2, out, sizeof out);
    CHECK(l && strstr(out, "\na=1\nb.c=0\n") && ps2_mods_state(out, "a", 0) == 1 && ps2_mods_state(out, "b.c", 1) == 0);
    CHECK(ps2_mods_state_write(two, 2, out, 20) == 0);
}

/* a disc of 64 sectors: an AFS archive of 6 sectors at sector 10, 3 entries
 * at offsets 2048 (3000 bytes, then a free sector), 8192 and 10240 */
static uint8_t disc[64 * 2048];
static uint32_t base_reads;
static int same(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b)
        if ((*a >= 'a' && *a <= 'z' ? *a - 32 : *a) != *b) return 0;
    return *a == *b;
}
static int dfind(void* u, const char* path, uint32_t* lsn, uint32_t* size) {
    (void)u;
    if (same(path, "/USR/DATA.AFS")) { *lsn = 10; *size = 6 * 2048; return 1; }
    if (strcmp(path, "/OTHER.BIN") == 0) { *lsn = 20; *size = 2048; return 1; }
    return 0;
}
static int dread(void* u, uint32_t lsn, uint32_t n, uint8_t* out) {
    (void)u;
    if ((uint64_t)lsn + n > 64) return 0;
    ++base_reads;
    memcpy(out, disc + (size_t)lsn * 2048, (size_t)n * 2048);
    return 1;
}
static void put32le(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32le(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void overlay(void) {
    uint8_t* a = disc + 10 * 2048;
    memcpy(a, "AFS", 4);
    put32le(a + 4, 3);
    put32le(a + 8, 2048); put32le(a + 12, 3000);
    put32le(a + 16, 8192); put32le(a + 20, 2048);
    put32le(a + 24, 10240); put32le(a + 28, 100);
    memset(a + 2048, 0xa0, 3 * 2048);
    memset(a + 8192, 0xa1, 2048);
    memset(a + 10240, 0xa2, 2048);
    memset(disc + 20 * 2048, 0x55, 2048);
    char err[200];
    Ps2ModDisc* d = ps2_mod_disc_new(NULL, dfind, dread, 64);
    CHECK(d != NULL);
    if (!d) return;
    uint8_t small[5000], big[9000], buf[8 * 2048];
    memset(small, 0x11, sizeof small);
    memset(big, 0x22, sizeof big);
    /* entry 0: 5000 bytes fit in its 2 sectors + the free one (up to entry 1) */
    CHECK(ps2_mod_disc_replace(d, "/usr/data.afs", 0, small, sizeof small, err, sizeof err));
    /* entry 2: 9000 bytes do not fit in its 1 sector (up to the archive's
     * end): refused, nothing changes (DEC-101: the game needs the layout) */
    CHECK(!ps2_mod_disc_replace(d, "/USR/DATA.AFS", 2, big, sizeof big, err, sizeof err) && strstr(err, "not supported"));
    CHECK(ps2_mod_disc_replaced(d) == 1);
    /* entry 1: 2048 bytes fit exactly */
    memset(big, 0x22, 2048);
    CHECK(ps2_mod_disc_replace(d, "/USR/DATA.AFS", 1, big, 2048, err, sizeof err));
    CHECK(!ps2_mod_disc_replace(d, "/USR/DATA.AFS", 1, big, 2049, err, sizeof err));
    CHECK(ps2_mod_disc_replaced(d) == 2);
    CHECK(ps2_mod_disc_read(d, 10, 1, buf));
    CHECK(get32le(buf + 8) == 2048 && get32le(buf + 12) == 5000);
    CHECK(get32le(buf + 16) == 8192 && get32le(buf + 20) == 2048);
    CHECK(get32le(buf + 24) == 10240 && get32le(buf + 28) == 100);
    CHECK(ps2_mod_disc_read(d, 11, 3, buf));
    CHECK(buf[0] == 0x11 && buf[4999] == 0x11 && buf[5000] == 0 && buf[3 * 2048 - 1] == 0);
    CHECK(ps2_mod_disc_read(d, 13, 2, buf) && buf[903] == 0x11 && buf[904] == 0 && buf[2048] == 0x22); /* entry 1 replaced */
    CHECK(ps2_mod_disc_read(d, 15, 1, buf) && buf[0] == 0xa2); /* entry 2 untouched */
    CHECK(!ps2_mod_disc_read(d, 62, 4, buf)); /* past the disc's end */
    uint32_t lsn, size;
    CHECK(ps2_mod_disc_find(d, "/USR/DATA.AFS", &lsn, &size) && lsn == 10 && size == 6 * 2048);
    CHECK(ps2_mod_disc_find(d, "/OTHER.BIN", &lsn, &size) && size == 2048);
    CHECK(!ps2_mod_disc_find(d, "/NONE", &lsn, &size));
    CHECK(ps2_mod_disc_read(d, 20, 1, buf) && buf[0] == 0x55);
    /* the same entry again: the newer data wins */
    small[0] = 0x33;
    CHECK(ps2_mod_disc_replace(d, "/USR/DATA.AFS", 0, small, 100, err, sizeof err));
    CHECK(ps2_mod_disc_replaced(d) == 2);
    CHECK(ps2_mod_disc_read(d, 11, 1, buf) && buf[0] == 0x33 && buf[100] == 0);
    CHECK(ps2_mod_disc_read(d, 10, 1, buf) && get32le(buf + 12) == 100);
    CHECK(ps2_mod_disc_hits(d) > 0);
    /* refused */
    CHECK(!ps2_mod_disc_replace(d, "/USR/DATA.AFS", 3, small, 10, err, sizeof err) && strstr(err, "past"));
    CHECK(!ps2_mod_disc_replace(d, "/OTHER.BIN", 0, small, 10, err, sizeof err) && strstr(err, "not an AFS"));
    CHECK(!ps2_mod_disc_replace(d, "/NONE.AFS", 0, small, 10, err, sizeof err) && strstr(err, "not on the disc"));
    ps2_mod_disc_free(d);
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

static void write_file(const char* path, const void* d, size_t n) {
    FILE* f = fopen(path, "wb");
    if (f) { fwrite(d, 1, n, f); fclose(f); }
}

static void packs(void) {
    uint8_t px1[2 * 2 * 4], px2[2 * 2 * 4];
    memset(px1, 10, sizeof px1);
    memset(px2, 200, sizeof px2);
    size_t s1 = 0, s2 = 0;
    uint8_t* p1 = ps2_png_write(px1, 2, 2, &s1);
    uint8_t* p2 = ps2_png_write(px2, 2, 2, &s2);
    /* a folder mod: textures/aaaa...png and textures/sub/bbbb..._x.png */
    MKDIR("mods_test");
    MKDIR("mods_test/m1");
    MKDIR("mods_test/m1/textures");
    MKDIR("mods_test/m1/textures/sub");
    write_file("mods_test/m1/textures/aaaaaaaaaaaaaaaa.png", p1, s1);
    write_file("mods_test/m1/textures/sub/bbbbbbbbbbbbbbbb_face.png", p1, s1);
    /* a zipped mod: mod.json, textures/aaaa (loses: the folder comes first),
     * textures/cccc, and dddd outside its textures folder (ignored) */
    const char* json = "{\"format\":1,\"id\":\"z\",\"name\":\"Z\",\"textures\":\"textures\"}";
    const char* names[] = {"mod.json", "textures/aaaaaaaaaaaaaaaa.png", "textures/cccccccccccccccc.png", "dddddddddddddddd.png"};
    const uint8_t* data[] = {(const uint8_t*)json, p2, p2, p2};
    const size_t sizes[] = {strlen(json), s2, s2, s2};
    write_zip("mods_test/z.zip", 4, names, data, sizes);
    char err[200];
    Ps2TexPack* p = ps2_texpack_new();
    const char* files[] = {"aaaaaaaaaaaaaaaa.png", "sub/bbbbbbbbbbbbbbbb_face.png", "notes.txt"};
    CHECK(ps2_texpack_add_dir(p, "mods_test/m1/textures", files, 3, err, sizeof err) == 2);
    CHECK(ps2_texpack_add_zip(p, "mods_test/z.zip", "textures", err, sizeof err) == 2);
    CHECK(ps2_texpack_count(p) == 3);
    CHECK(!ps2_texpack_has(p, 0xddddddddddddddddull));
    uint32_t w, h;
    uint8_t* r = ps2_texpack_load(p, 0xaaaaaaaaaaaaaaaaull, &w, &h);
    CHECK(r && w == 2 && r[0] == 10); /* the folder (added first) wins */
    free(r);
    r = ps2_texpack_load(p, 0xccccccccccccccccull, &w, &h);
    CHECK(r && r[0] == 200 && r[3] == 100); /* alpha 200 -> 100 on the GS scale */
    free(r);
    r = ps2_texpack_load(p, 0xbbbbbbbbbbbbbbbbull, &w, &h);
    CHECK(r && r[0] == 10);
    free(r);
    /* a mod file read from the zip and from the folder */
    Ps2Mod m;
    memset(&m, 0, sizeof m);
    snprintf(m.root, sizeof m.root, "mods_test/z.zip");
    m.zipped = 1;
    size_t sz = 0;
    uint8_t* f = ps2_mod_read(&m, "mod.json", 1000, &sz);
    CHECK(f && sz == strlen(json) && memcmp(f, json, sz) == 0);
    free(f);
    CHECK(ps2_mod_read(&m, "mod.json", 10, &sz) == NULL);
    CHECK(ps2_mod_read(&m, "../z.zip", 1000, &sz) == NULL);
    snprintf(m.root, sizeof m.root, "mods_test/m1");
    m.zipped = 0;
    f = ps2_mod_read(&m, "textures/aaaaaaaaaaaaaaaa.png", 1 << 20, &sz);
    CHECK(f && sz == s1);
    free(f);
    ps2_texpack_close(p);
    remove("mods_test/m1/textures/aaaaaaaaaaaaaaaa.png");
    remove("mods_test/m1/textures/sub/bbbbbbbbbbbbbbbb_face.png");
    remove("mods_test/z.zip");
    free(p1);
    free(p2);
}

/* priority (load order): the order of the state lines, the highest first;
 * the mod with the higher priority wins the same memory and the same
 * texture; an older state file (lines by id) keeps the order by id */
static Ps2Mod* order_mods(Ps2Mod* m, const char* const ids[], int n) {
    memset(m, 0, (size_t)n * sizeof *m);
    for (int i = 0; i < n; ++i) snprintf(m[i].id, sizeof m[i].id, "%s", ids[i]);
    return m;
}
static void order(void) {
    const char* st = "# comment\nzeta=1\nalpha=0\r\nnot a line\nmid=1\n";
    CHECK(ps2_mods_rank(st, "zeta") == 0 && ps2_mods_rank(st, "alpha") == 1 && ps2_mods_rank(st, "mid") == 2);
    CHECK(ps2_mods_rank(st, "comment") == -1 && ps2_mods_rank(st, "none") == -1 && ps2_mods_rank(st, "zet") == -1);
    Ps2Mod m[5];
    const char* ids[] = {"alpha", "beta", "mid", "zeta", "aaa"};
    ps2_mods_sort(order_mods(m, ids, 5), 5, st);
    CHECK(!strcmp(m[0].id, "zeta") && !strcmp(m[1].id, "alpha") && !strcmp(m[2].id, "mid") && !strcmp(m[3].id, "aaa") &&
          !strcmp(m[4].id, "beta")); /* listed first in the file's order, the others by id */
    ps2_mods_sort(order_mods(m, ids, 5), 5, NULL);
    CHECK(!strcmp(m[0].id, "aaa") && !strcmp(m[1].id, "alpha") && !strcmp(m[4].id, "zeta"));
    /* an older file, written by id: the same order as before */
    ps2_mods_sort(order_mods(m, ids, 5), 5, "aaa=0\nalpha=1\nbeta=1\nmid=0\nzeta=1\n");
    CHECK(!strcmp(m[0].id, "aaa") && !strcmp(m[2].id, "beta") && !strcmp(m[4].id, "zeta"));
    /* written back in priority order, read back the same */
    const char* ids2[] = {"b", "a", "c"};
    order_mods(m, ids2, 3);
    m[0].enabled = m[2].enabled = 1;
    char out[300];
    CHECK(ps2_mods_state_write(m, 3, out, sizeof out) > 0 && strstr(out, "\nb=1\na=0\nc=1\n"));
    const char* ids3[] = {"c", "a", "b"};
    ps2_mods_sort(order_mods(m, ids3, 3), 3, out);
    CHECK(!strcmp(m[0].id, "b") && !strcmp(m[1].id, "a") && !strcmp(m[2].id, "c"));
    /* the same memory: the first (highest priority) wins */
    static uint8_t ram[0x1000];
    Ps2ModPatch ph = {.addr = 0x100, .value = 0x11111111u, .size = 4}, pl = {.addr = 0x100, .value = 0x22222222u, .size = 4};
    const char* ids4[] = {"high", "low"};
    order_mods(m, ids4, 2);
    m[0].patch = &ph; m[0].patches = 1; m[0].enabled = 1;
    m[1].patch = &pl; m[1].patches = 1; m[1].enabled = 1;
    CHECK(ps2_mods_patch(m, 2, ram, sizeof ram) == 2 && ram[0x100] == 0x11 && ram[0x103] == 0x11);
    m[0].enabled = 0;
    CHECK(ps2_mods_patch(m, 2, ram, sizeof ram) == 1 && ram[0x100] == 0x22);
    /* opening entries of the mods folder: a folder mod, a folder without
     * mod.json, a .zip without one (older pack), a bad manifest */
    MKDIR("mods_order_test");
    MKDIR("mods_order_test/f");
    MKDIR("mods_order_test/empty");
    MKDIR("mods_order_test/bad");
    const char* jf = "{\"format\":1,\"id\":\"f\",\"name\":\"F\",\"enabled_by_default\":true}";
    const char* jb = "{\"format\":1,\"id\":\"B\",\"name\":\"x\"}";
    write_file("mods_order_test/f/mod.json", jf, strlen(jf));
    write_file("mods_order_test/bad/mod.json", jb, strlen(jb));
    const char* zn[] = {"0123456789abcdef.png"};
    const uint8_t* zd[] = {(const uint8_t*)"x"};
    const size_t zs[] = {1};
    write_zip("mods_order_test/My Pack!.zip", 1, zn, zd, zs);
    char err[300];
    Ps2Mod o;
    CHECK(ps2_mod_open(&o, "mods_order_test/f", "f", 0, err, sizeof err) && !strcmp(o.id, "f") && o.enabled && !o.zipped &&
          !strcmp(o.root, "mods_order_test/f"));
    ps2_mod_free(&o);
    CHECK(!ps2_mod_open(&o, "mods_order_test/empty", "empty", 0, err, sizeof err) && err[0] == 0);
    CHECK(!ps2_mod_open(&o, "mods_order_test/bad", "bad", 0, err, sizeof err) && strstr(err, "id"));
    CHECK(ps2_mod_open(&o, "mods_order_test/My Pack!.zip", "My Pack!.zip", 1, err, sizeof err) && o.legacy_pack && o.zipped &&
          !strcmp(o.id, "pack-my-pack-") && !strcmp(o.name, "My Pack!") && !o.enabled);
    ps2_mod_free(&o);
    remove("mods_order_test/f/mod.json");
    remove("mods_order_test/bad/mod.json");
    remove("mods_order_test/My Pack!.zip");
}

int main(void) {
    json();
    manifest();
    overlay();
    packs();
    order();
    printf("mods: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
