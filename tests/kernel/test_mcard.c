/* Tests of the memory card image (ps2_mcard.c) and its host storage
 * (ps2_mcard_store.c), DEC-035. With PS2_TEST_ISO_SLPS25174 set, the ECC
 * lookup rule is also compared with the table of the game's MCMAN.IRX. */
#define _POSIX_C_SOURCE 200809L /* mkdtemp */
#include "runtime/ps2_mcard.h"
#include "platform/ps2_mcard_store.h"
#include "iso/ps2_disc.h"
#include "mcard_fixture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifndef _WIN32
#include <sys/wait.h>
#endif

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (long long)(a), b_ = (long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llx, expected %llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static uint32_t r32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void w32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
/* data byte of the card, written straight into the image (keeps the old ECC) */
static uint8_t* at(Ps2McCard* c, uint32_t page, uint32_t off) { return c->raw + (size_t)page * PS2_MCARD_RAW_PAGE + off; }

static const Ps2McTime T = {56, 34, 12, 23, 11, 2026};

static void test_ecc(void) {
    uint8_t s[128], e[3];
    memset(s, 0, sizeof s);
    ps2_mcard_ecc(s, e);
    CHECK_EQ(e[0], 0x77); CHECK_EQ(e[1], 0x7f); CHECK_EQ(e[2], 0x7f);
    memset(s, 0xff, sizeof s);                 /* every mask has an even number of bits: entry 0 */
    ps2_mcard_ecc(s, e);
    CHECK_EQ(e[0], 0x77); CHECK_EQ(e[1], 0x7f); CHECK_EQ(e[2], 0x7f);
    memset(s, 0, sizeof s);
    s[5] = 0x01;                               /* entry 0x87: masks 0x55, 0x33, 0x0f, 0xff */
    CHECK_EQ(ps2_mcard_ecc_entry(0x01), 0x87);
    ps2_mcard_ecc(s, e);
    CHECK_EQ(e[0], 0x70); CHECK_EQ(e[1], 5); CHECK_EQ(e[2], (uint8_t)(~5 & 0x7f));
    s[100] = 0x03;                             /* entry 0x00 parity: lines unchanged */
    CHECK_EQ(ps2_mcard_ecc_entry(0x03) & 0x80, 0);
    CHECK_EQ(ps2_mcard_ecc_entry(0x80), 0xf0);              /* bit 7 of the byte: masks 0xaa, 0xcc, 0xf0, 0xff */
    for (int b = 0; b < 256; ++b) CHECK_EQ(ps2_mcard_ecc_entry((uint8_t)b) & 0x08, 0); /* bit 3 unused */
}

/* the table of the game's MCMAN.IRX (.text 0x10e38), read as data */
static int test_ecc_iso(void) {
    const char* iso = getenv("PS2_TEST_ISO_SLPS25174");
    if (!iso || !iso[0]) return 0;
    char err[256];
    Ps2Disc* d = ps2_disc_open(iso, err, sizeof err);
    CHECK(d != NULL);
    if (!d) return 0;
    uint32_t lsn, size;
    CHECK(ps2_disc_find(d, "/MODULES/MCMAN.IRX", &lsn, &size));
    uint8_t* irx = calloc((size + 2047u) / 2048u, 2048u);
    CHECK(irx && ps2_disc_read(d, lsn, (size + 2047u) / 2048u, irx));
    ps2_disc_close(d);
    int found = 0;
    uint32_t phoff = r32(irx + 0x1c), phnum = (uint32_t)(irx[0x2c] | irx[0x2d] << 8);
    for (uint32_t i = 0; i < phnum && phoff + 32 * (i + 1) <= size; ++i) {
        const uint8_t* ph = irx + phoff + 32 * i;
        uint32_t off = r32(ph + 4), va = r32(ph + 8), fs = r32(ph + 16);
        if (va <= 0x10e38u && 0x10e38u + 256 <= va + fs && off + fs <= size) {
            const uint8_t* t = irx + off + (0x10e38u - va);
            int same = 1;
            for (int b = 0; b < 256; ++b) same &= ps2_mcard_ecc_entry((uint8_t)b) == t[b];
            CHECK(same);
            found = 1;
        }
    }
    CHECK(found);
    free(irx);
    return 1;
}

/* a damaged or crafted card: sizes and chains that point to themselves must
 * end the search, not run for minutes (before: up to 2^32 turns) */
static void test_damaged(void) {
    Ps2McCard c;
    Ps2McInfo info;
    CHECK(ps2_mcard_init_blank(&c));
    ps2_mcard_format(&c, &T);
    CHECK_EQ(ps2_mcard_probe(&c, &info), PS2_MC_RES_SUCCEED);
    const uint32_t root = info.alloc_offset + info.rootdir_cluster, fat = 17; /* the first FAT cluster: after its list (16) */
    /* the root directory: 2^31 - 1 entries, its chain back to itself */
    uint8_t* e0 = c.raw + (size_t)root * PS2_MCARD_CLUSTER_PAGES * PS2_MCARD_RAW_PAGE;
    uint8_t* f0 = c.raw + (size_t)fat * PS2_MCARD_CLUSTER_PAGES * PS2_MCARD_RAW_PAGE;
    CHECK_EQ(f0[0] | f0[1] << 8 | f0[2] << 16, 0xffffff); /* the chain of the root: its end */
    w32(e0 + 4, 0x7fffffffu);
    w32(f0, 0x80000000u);
    CHECK_EQ(ps2_mcard_entspace(&c, &info, "/none"), PS2_MC_RES_BROKEN);
    /* the superblock: sizes far past the card */
    w32(c.raw + 0x30, 0x7fffffffu);
    w32(c.raw + 0x38, 0xf0000000u);
    CHECK_EQ(ps2_mcard_probe(&c, &info), PS2_MC_RES_SUCCEED);
    CHECK(info.max_allocatable <= PS2_MCARD_CLUSTERS);
    ps2_mcard_free(&c);
}

static void test_format(void) {
    Ps2McCard c;
    Ps2McInfo info;
    CHECK(ps2_mcard_init_blank(&c));
    CHECK_EQ(c.raw[0], 0xff);
    CHECK_EQ(c.raw[PS2_MCARD_IMAGE_SIZE - 1], 0xff);
    CHECK_EQ(ps2_mcard_probe(&c, &info), PS2_MC_RES_NOFORMAT);
    ps2_mcard_format(&c, &T);
    CHECK(c.dirty);
    CHECK_EQ(ps2_mcard_probe(&c, &info), PS2_MC_RES_SUCCEED);
    CHECK_EQ(info.clusters_per_card, 8192);
    CHECK_EQ(info.alloc_offset, 49);
    CHECK_EQ(info.alloc_end, 8127);
    CHECK_EQ(info.rootdir_cluster, 0);
    CHECK_EQ(info.backup_block1, 1023);
    CHECK_EQ(info.backup_block2, 1022);
    CHECK_EQ(info.ifc_list[0], 16);
    CHECK_EQ(info.ifc_list[1], 0);
    CHECK_EQ(info.bad_block_list[0], -1);
    CHECK_EQ(info.max_allocatable, 8001);
    CHECK_EQ(ps2_mcard_free_clusters(&c, &info), 8000); /* all but the root directory */
    /* superblock bytes */
    const uint8_t* sb = ps2_mcard_page(&c, 0);
    CHECK(memcmp(sb, "Sony PS2 Memory Card Format 1.2.0.0", 35) == 0);
    CHECK_EQ(sb[0x28] | sb[0x29] << 8, 512);
    CHECK_EQ(sb[0x2a], 2);
    CHECK_EQ(sb[0x2c], 16);
    CHECK_EQ(sb[0x150], 2);
    CHECK_EQ(sb[0x2e] | sb[0x2f] << 8, 0xff00);
    CHECK_EQ(r32(sb + 0x30), 8192);
    CHECK_EQ(r32(sb + 0x154), 1024);                          /* runtime fields of MCMAN's structure */
    CHECK_EQ(r32(sb + 0x158), 256);
    CHECK_EQ(r32(sb + 0x15c), 8);
    CHECK_EQ(r32(sb + 0x160), 0xffffffffu);
    CHECK_EQ(r32(sb + 0x170), 8001);
    CHECK_EQ(sb[0x180], 0xff);                                /* past the structure: erased */
    /* ECC of page 0 in the spare area, bytes 12-15 zero */
    uint8_t e[3];
    for (int s = 0; s < 4; ++s) {
        ps2_mcard_ecc(sb + 128 * s, e);
        CHECK(memcmp(sb + PS2_MCARD_PAGE + 3 * s, e, 3) == 0);
    }
    CHECK_EQ(r32(sb + PS2_MCARD_PAGE + 12), 0);
    /* indirect FAT and FAT */
    CHECK_EQ(r32(ps2_mcard_page(&c, 32)), 17);
    CHECK_EQ(r32(ps2_mcard_page(&c, 32) + 31 * 4), 48);
    CHECK_EQ(r32(ps2_mcard_page(&c, 32) + 32 * 4), 0xffffffffu);
    CHECK_EQ(r32(ps2_mcard_page(&c, 34)), 0xffffffffu);      /* root: end of chain */
    CHECK_EQ(r32(ps2_mcard_page(&c, 34) + 4), 0x7fffffffu);  /* free */
    uint32_t last = 8126;                                     /* last entry written: alloc_end - 1 */
    CHECK_EQ(r32(ps2_mcard_page(&c, 34 + last / 128) + 4 * (last % 128)), 0x7fffffffu);
    CHECK_EQ(r32(ps2_mcard_page(&c, 34 + (last + 1) / 128) + 4 * ((last + 1) % 128)), 0xffffffffu);
    /* root directory, cluster 49 = pages 98-99 */
    const uint8_t* d0 = ps2_mcard_page(&c, 98);
    const uint8_t* d1 = ps2_mcard_page(&c, 99);
    CHECK_EQ(d0[0] | d0[1] << 8, 0x8427);
    CHECK_EQ(r32(d0 + 4), 2);
    CHECK_EQ(d0[0x09], 56); CHECK_EQ(d0[0x0a], 34); CHECK_EQ(d0[0x0b], 12); CHECK_EQ(d0[0x0c], 23); CHECK_EQ(d0[0x0d], 11);
    CHECK_EQ(d0[0x0e] | d0[0x0f] << 8, 2026);
    CHECK(memcmp(d0 + 0x08, d0 + 0x18, 8) == 0);
    CHECK(strcmp((const char*)d0 + 0x40, ".") == 0);
    CHECK_EQ(d1[0] | d1[1] << 8, 0xa426);
    CHECK_EQ(r32(d1 + 4), 0);
    CHECK(strcmp((const char*)d1 + 0x40, "..") == 0);
    /* an untouched page stays erased, spare included */
    const uint8_t* p200 = ps2_mcard_page(&c, 200);
    int erased = 1;
    for (uint32_t i = 0; i < PS2_MCARD_RAW_PAGE; ++i) erased &= p200[i] == 0xff;
    CHECK(erased);
    CHECK(ps2_mcard_page(&c, PS2_MCARD_PAGES) == NULL);
    CHECK(!ps2_mcard_write_page(&c, PS2_MCARD_PAGES, d0));
    CHECK(!ps2_mcard_erase_block(&c, PS2_MCARD_PAGES / 16));

    /* what the probe refuses or counts */
    Ps2McCard k;
    CHECK(ps2_mcard_init_image(&k, c.raw, PS2_MCARD_IMAGE_SIZE));
    ps2_mcard_free(&k);
    CHECK(!ps2_mcard_init_image(&k, c.raw, PS2_MCARD_IMAGE_SIZE - 1) && k.raw == NULL);
    CHECK(!ps2_mcard_init_image(&k, NULL, PS2_MCARD_IMAGE_SIZE) && k.raw == NULL);
    CHECK(ps2_mcard_init_image(&k, c.raw, PS2_MCARD_IMAGE_SIZE));
    *at(&k, 0, 5) = 'x';                                      /* magic */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_NOFORMAT);
    memcpy(k.raw, c.raw, PS2_MCARD_IMAGE_SIZE);
    *at(&k, 0, 0x1e) = '0';                                   /* version 1.0 refused */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_NOFORMAT);
    *at(&k, 0, 0x1e) = '1';                                   /* 1.1 accepted */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_SUCCEED);
    *at(&k, 0, 0x1c) = '2'; *at(&k, 0, 0x1e) = '0';           /* 2.0 accepted (only 1.0 is refused) */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_SUCCEED);
    memcpy(k.raw, c.raw, PS2_MCARD_IMAGE_SIZE);
    *at(&k, 98, 0x40) = ',';                                  /* "." renamed */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_NOFORMAT);
    memcpy(k.raw, c.raw, PS2_MCARD_IMAGE_SIZE);
    *at(&k, 99, 0x41) = 0;                                    /* ".." -> "." */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_NOFORMAT);
    memcpy(k.raw, c.raw, PS2_MCARD_IMAGE_SIZE);
    w32(at(&k, 0, 0x3c), 8200);                               /* root directory past the card */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_NOFORMAT);
    memcpy(k.raw, c.raw, PS2_MCARD_IMAGE_SIZE);
    w32(at(&k, 34, 4 * 5), 0x80000006u);                      /* cluster 5 in use */
    w32(at(&k, 34, 4 * 7), 0x00000000u);                      /* bit 31 clear: free */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_SUCCEED);
    CHECK_EQ(ps2_mcard_free_clusters(&k, &info), 7999);
    w32(at(&k, 34, 0), 0x7fffffffu);                          /* root entry free */
    CHECK_EQ(ps2_mcard_free_clusters(&k, &info), 8000);
    memcpy(k.raw, c.raw, PS2_MCARD_IMAGE_SIZE);
    w32(at(&k, 0, 0xd0), 10);                                 /* block 10 (clusters 80-87) bad */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_SUCCEED);
    CHECK_EQ(info.max_allocatable, 8009);                     /* 8001 good clusters + 8 skipped */
    w32(at(&k, 0, 0xd0), 6);                                  /* block 6 holds alloc_offset (49): checked there */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_SUCCEED);
    CHECK_EQ(info.max_allocatable, 8008);                     /* clusters 49-55 skipped */
    w32(at(&k, 0, 0xd0 + 4 * 16), 12);                        /* entries 16-31 are not read */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_SUCCEED);
    CHECK_EQ(info.max_allocatable, 8008);
    memcpy(k.raw, c.raw, PS2_MCARD_IMAGE_SIZE);
    w32(at(&k, 0, 0x50), 9000);                               /* indirect FAT past the card */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_SUCCEED);
    CHECK_EQ(ps2_mcard_free_clusters(&k, &info), PS2_MC_RES_BROKEN);
    memcpy(k.raw, c.raw, PS2_MCARD_IMAGE_SIZE);
    w32(at(&k, 32, 4), 8192);                                 /* second FAT cluster: first past the card */
    CHECK_EQ(ps2_mcard_probe(&k, &info), PS2_MC_RES_SUCCEED);
    CHECK_EQ(ps2_mcard_free_clusters(&k, &info), PS2_MC_RES_BROKEN);
    ps2_mcard_free(&k);
    ps2_mcard_free(&c);
    CHECK(c.raw == NULL);
}

static long fsize(const char* p) {
    struct stat st;
    return stat(p, &st) == 0 ? (long)st.st_size : -1;
}

#ifdef _WIN32
#include <direct.h>
static char* make_tmpdir(char* buf, size_t n) { /* Windows has no mkdtemp */
    const char* t = getenv("TEMP");
    snprintf(buf, n, "%s\\ps2-mcard-XXXXXX", t ? t : ".");
    if (_mktemp_s(buf, strlen(buf) + 1) != 0 || _mkdir(buf) != 0) return NULL;
    return buf;
}
#else
static char* make_tmpdir(char* buf, size_t n) { snprintf(buf, n, "/tmp/ps2-mcard-XXXXXX"); return mkdtemp(buf); }
#endif

static void test_store(void) {
    char tmpl[300];
    char* root = make_tmpdir(tmpl, sizeof tmpl);
    CHECK(root != NULL);
    if (!root) return;
    char dir[512], path[600], tmp[700];
    snprintf(dir, sizeof dir, "%s/a/b/memcards", root);       /* parents created */
    Ps2McCard c;
    CHECK_EQ(ps2_mcard_load_or_create(&c, dir, 0, &T), PS2_MCS_CREATED);
    CHECK(c.raw && !c.dirty);
    CHECK(ps2_mcard_path(dir, 0, path, sizeof path));
    CHECK_EQ(fsize(path), (long)PS2_MCARD_IMAGE_SIZE);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    CHECK_EQ(fsize(tmp), -1);                                 /* no temporary file left */
    Ps2McInfo info;
    CHECK_EQ(ps2_mcard_probe(&c, &info), PS2_MC_RES_SUCCEED);
    Ps2McCard d;
    CHECK_EQ(ps2_mcard_load_or_create(&d, dir, 0, &T), PS2_MCS_OK);
    CHECK(d.raw && memcmp(c.raw, d.raw, PS2_MCARD_IMAGE_SIZE) == 0);
    /* a change saved and read back */
    uint8_t page[512];
    memset(page, 0x5a, sizeof page);
    CHECK(ps2_mcard_write_page(&d, 300, page));
    CHECK(d.dirty);
    CHECK_EQ(ps2_mcard_save(&d, path), PS2_MCS_OK);
    CHECK(!d.dirty);
    Ps2McCard e;
    CHECK_EQ(ps2_mcard_load_or_create(&e, dir, 0, &T), PS2_MCS_OK);
    CHECK(e.raw && memcmp(ps2_mcard_page(&e, 300), page, 512) == 0);
    ps2_mcard_free(&e);
    /* a file of another size is refused and left as it is */
    char path1[600];
    CHECK(ps2_mcard_path(dir, 1, path1, sizeof path1));
    FILE* f = fopen(path1, "wb");
    CHECK(f && fwrite("abc", 1, 3, f) == 3);
    if (f) fclose(f);
    CHECK_EQ(ps2_mcard_load_or_create(&e, dir, 1, &T), PS2_MCS_ERR_SIZE);
    CHECK(e.raw == NULL);
    CHECK_EQ(fsize(path1), 3);
    f = fopen(path1, "wb");                                   /* one byte too long */
    for (size_t i = 0; f && i <= PS2_MCARD_IMAGE_SIZE; ++i) fputc(0, f);
    if (f) fclose(f);
    CHECK_EQ(ps2_mcard_load_or_create(&e, dir, 1, &T), PS2_MCS_ERR_SIZE);
    CHECK_EQ(fsize(path1), (long)PS2_MCARD_IMAGE_SIZE + 1);
    /* a directory that cannot be created */
    char bad[700];
    snprintf(bad, sizeof bad, "%s/x", path1);                 /* under a file */
    CHECK_EQ(ps2_mcard_load_or_create(&e, bad, 0, &T), PS2_MCS_ERR_PATH);
    ps2_mcard_free(&c);
    ps2_mcard_free(&d);
    /* default directory */
    char def[1024];
#ifdef _WIN32
    _putenv_s("APPDATA", "C:\\Users\\u\\AppData\\Roaming");
    CHECK(ps2_mcard_default_dir(def, sizeof def) && strcmp(def, "C:\\Users\\u\\AppData\\Roaming\\ps2-native\\memcards") == 0);
#else
    setenv("XDG_DATA_HOME", "/xdg", 1);
    CHECK(ps2_mcard_default_dir(def, sizeof def) && strcmp(def, "/xdg/ps2-native/memcards") == 0);
    setenv("XDG_DATA_HOME", "", 1);
    setenv("HOME", "/home/u", 1);
    CHECK(ps2_mcard_default_dir(def, sizeof def) && strcmp(def, "/home/u/.local/share/ps2-native/memcards") == 0);
#endif
    CHECK(!ps2_mcard_default_dir(def, 10));                   /* too long */
    /* clean up */
    remove(path); remove(path1);
    snprintf(tmp, sizeof tmp, "%s/a/b/memcards", root); rmdir(tmp);
    snprintf(tmp, sizeof tmp, "%s/a/b", root); rmdir(tmp);
    snprintf(tmp, sizeof tmp, "%s/a", root); rmdir(tmp);
    rmdir(root);
    /* time: plausible JST date */
    Ps2McTime now;
    ps2_mcard_now(&now);
    {   /* UTC + 9 h, read around the call (an hour may turn meanwhile) */
        time_t s0 = time(NULL) + 9 * 3600;
        Ps2McTime n2;
        ps2_mcard_now(&n2);
        time_t s1 = time(NULL) + 9 * 3600;
        struct tm a0, a1;
        gmtime_r(&s0, &a0);
        gmtime_r(&s1, &a1);
        CHECK(n2.hour == a0.tm_hour || n2.hour == a1.tm_hour);
        CHECK(n2.day == a0.tm_mday || n2.day == a1.tm_mday);
    }
    CHECK(now.year >= 2024 && now.month >= 1 && now.month <= 12 && now.day >= 1 && now.day <= 31 && now.hour < 24);
}

/* DEC-070: saves that survive a crash, a damaged file, a change by someone
 * else, and a second game on the same cards */
static int same_file(const char* p, const Ps2McCard* c) {
    Ps2McCard x;
    int ok = ps2_mcard_load_file(&x, p) == PS2_MCS_OK && memcmp(x.raw, c->raw, PS2_MCARD_IMAGE_SIZE) == 0;
    ps2_mcard_free(&x);
    return ok;
}
static void copy_file(const char* from, const char* to) {
    Ps2McCard x;
    if (ps2_mcard_load_file(&x, from) != PS2_MCS_OK) return;
    FILE* f = fopen(to, "wb");
    if (f) { fwrite(x.raw, 1, PS2_MCARD_IMAGE_SIZE, f); fclose(f); }
    ps2_mcard_free(&x);
}
static void test_store_safety(void) {
    char tmpl[300];
    char* dir = make_tmpdir(tmpl, sizeof tmpl);
    CHECK(dir != NULL);
    if (!dir) return;
    char path[600], tmp[700], bak[700], badp[700];
    CHECK(ps2_mcard_path(dir, 0, path, sizeof path));
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(bak, sizeof bak, "%s.bak", path);
    snprintf(badp, sizeof badp, "%s.bad", path);
    Ps2McCard a, b;
    CHECK_EQ(ps2_mcard_load_or_create(&a, dir, 0, &T), PS2_MCS_CREATED);
    CHECK_EQ(fsize(bak), -1);                                  /* nothing before the first card */
    CHECK_EQ(ps2_mcard_load_file(&b, path), PS2_MCS_OK);
    uint8_t page[512];
    memset(page, 0x33, sizeof page);
    CHECK(ps2_mcard_write_page(&b, 400, page));
    CHECK_EQ(ps2_mcard_save(&b, path), PS2_MCS_OK);
    /* the previous card is kept as .bak, the new one is the card */
    CHECK(same_file(bak, &a));
    CHECK(same_file(path, &b));
    CHECK_EQ(fsize(tmp), -1);
    /* a save cut after the old card went to .bak: the new card (.tmp) is taken */
    Ps2McCard c;
    copy_file(path, tmp);
    remove(path);
    CHECK_EQ(ps2_mcard_load_or_create(&c, dir, 0, &T), PS2_MCS_OK);
    CHECK(c.raw && memcmp(c.raw, b.raw, PS2_MCARD_IMAGE_SIZE) == 0);
    CHECK_EQ(fsize(tmp), -1);
    ps2_mcard_free(&c);
    /* no card0.ps2, no .tmp: the .bak is taken (and stays) */
    remove(path);
    CHECK_EQ(ps2_mcard_load_or_create(&c, dir, 0, &T), PS2_MCS_OK);
    CHECK(c.raw && memcmp(c.raw, a.raw, PS2_MCARD_IMAGE_SIZE) == 0);
    CHECK(same_file(bak, &a));
    ps2_mcard_free(&c);
    /* a half-written card0.ps2: kept as .bad, the .bak card is used */
    FILE* f = fopen(path, "wb");
    CHECK(f && fwrite(b.raw, 1, 4096, f) == 4096);
    if (f) fclose(f);
    CHECK_EQ(ps2_mcard_load_or_create(&c, dir, 0, &T), PS2_MCS_RECOVERED);
    CHECK(c.raw && memcmp(c.raw, a.raw, PS2_MCARD_IMAGE_SIZE) == 0);
    CHECK_EQ(fsize(badp), 4096);
    CHECK(same_file(path, &a));
    ps2_mcard_free(&c);
    /* stamps: unchanged file, rewritten file, removed file */
    Ps2McStamp s0, s1;
    ps2_mcard_stamp(path, &s0);
    ps2_mcard_stamp(path, &s1);
    CHECK(s0.exists && s0.size == (long long)PS2_MCARD_IMAGE_SIZE);
    CHECK(ps2_mcard_stamp_equal(&s0, &s1));
    CHECK_EQ(ps2_mcard_save(&b, path), PS2_MCS_OK);
    ps2_mcard_stamp(path, &s1);
    CHECK(!ps2_mcard_stamp_equal(&s0, &s1));
    copy_file(bak, path);                                      /* the player puts another card in place */
    ps2_mcard_stamp(path, &s0);
    CHECK(!ps2_mcard_stamp_equal(&s0, &s1));
    remove(path);
    ps2_mcard_stamp(path, &s1);
    CHECK(!s1.exists);
    /* one game per card folder */
    Ps2McLock* l = ps2_mcard_lock(dir);
    CHECK(l != NULL);
#ifdef _WIN32
    CHECK(ps2_mcard_lock(dir) == NULL);
#else
    {
        pid_t pid = fork();
        if (pid == 0) _exit(ps2_mcard_lock(dir) == NULL ? 0 : 1); /* another process: refused */
        int st = -1;
        CHECK(pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
#endif
    ps2_mcard_unlock(l);
    l = ps2_mcard_lock(dir);                                    /* free again */
    CHECK(l != NULL);
    ps2_mcard_unlock(l);
    ps2_mcard_free(&a);
    ps2_mcard_free(&b);
}

static void test_match(void) {
    CHECK(ps2_mcard_match("abc", "abc"));
    CHECK(!ps2_mcard_match("abcd", "abc"));
    CHECK(!ps2_mcard_match("ABC", "abc"));          /* case matters */
    CHECK(ps2_mcard_match("abc", "a?c"));
    CHECK(!ps2_mcard_match("abc", "a?"));
    CHECK(ps2_mcard_match("ab", "ab?"));            /* a '?' at the end of the name matches (0x5cc) */
    CHECK(ps2_mcard_match("abc", "a*"));
    CHECK(ps2_mcard_match("abc", "*c"));
    CHECK(!ps2_mcard_match("abc", "*d"));
    CHECK(ps2_mcard_match("abcbc", "*bc"));
    CHECK(ps2_mcard_match("abcbd", "a*b?"));
    CHECK(ps2_mcard_match("abc", "a*?"));           /* '?' after '*' takes nothing */
    CHECK(ps2_mcard_match("", "*"));
    CHECK(ps2_mcard_match("icon.sys", "*.sys"));
    CHECK(!ps2_mcard_match("icon.sys", "*.SYS"));
    CHECK(ps2_mcard_match("BISLPS-25174DBZ", "B?SLPS*"));
    CHECK(!ps2_mcard_match("BISLPS-25174DBZ", "BISLPS"));
}

static int32_t gd(Ps2McCard* c, Ps2McInfo* info, Ps2McDirSearch* s, const char* name, uint32_t flags, int32_t maxent, uint8_t* out) {
    static char buf[0x415];                          /* the server buffer: the name and what follows */
    memset(buf, 0, sizeof buf);
    strcpy(buf, name);
    return ps2_mcard_getdir(c, info, s, buf, flags, maxent, out);
}

static void test_getdir(void) {
    Ps2McCard c;
    Ps2McInfo info;
    Ps2McDirSearch s = {-1, 0, 0, 0};
    uint8_t out[16 * 0x40];
    CHECK(ps2_mcard_init_blank(&c));
    ps2_mcard_format(&c, &T);
    CHECK_EQ(ps2_mcard_probe(&c, &info), 0);
    /* the game's request on an empty card: no such directory */
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/BISLPS-25174DBZ", 0, 1, out), PS2_MC_RES_NOENTRY);
    CHECK_EQ(s.cluster, -1);
    CHECK_EQ(gd(&c, &info, &s, "/*", 0, 8, out), 0); /* empty root: "." and ".." are not listed */
    CHECK_EQ(s.cluster, 0); CHECK_EQ(s.index, 2); CHECK_EQ(s.length, 2);
    CHECK_EQ(gd(&c, &info, &s, "/", 0, -1, NULL), 0);

    fx_build(&c);
    CHECK_EQ(ps2_mcard_probe(&c, &info), 0);
    CHECK_EQ(ps2_mcard_dir_entry(&c, &info, 0, 5)[0x40], 'B');   /* third cluster of the root */
    CHECK(ps2_mcard_dir_entry(&c, &info, 0, 6) == NULL);         /* past the chain */
    CHECK(ps2_mcard_dir_entry(&c, &info, 8192 - 49, 0) == NULL);
    memset(out, 0xee, sizeof out);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/BISLPS-25174DBZ", 0, 1, out), 1);
    CHECK(strcmp((char*)out + 0x20, "BISLPS-25174DBZ") == 0);
    CHECK_EQ(r32(out + 0x10), 5000);
    CHECK_EQ(out[0x14] | out[0x15] << 8, 0x8417);
    CHECK_EQ(out[0x16] | out[0x17] << 8, 0xa55a);
    CHECK_EQ(r32(out + 0x18), 0x12345678u);
    CHECK_EQ(r32(out + 0x1c), 0);
    CHECK_EQ(out[0], 0xa0); CHECK_EQ(out[7], 0xa7);              /* created */
    CHECK_EQ(out[8], 0xe0); CHECK_EQ(out[15], 0xe7);             /* modified */
    CHECK_EQ(out[0x3f], 0);
    CHECK_EQ(out[0x40], 0xee);                                   /* one entry only */
    /* the root: directory (size 0) and file; hidden and deleted entries left out */
    CHECK_EQ(gd(&c, &info, &s, "/*", 0, 8, out), 2);
    CHECK(strcmp((char*)out + 0x20, "BISLPS-25174DBZ") == 0);
    CHECK_EQ(r32(out + 0x10), 0);
    CHECK_EQ(r32(out + 0x18), 0x11);
    CHECK(strcmp((char*)out + 0x60, "BEDATA-SYS") == 0);
    CHECK_EQ(r32(out + 0x50), 1234);
    CHECK_EQ(gd(&c, &info, &s, "/*", 0, -1, NULL), 2);           /* count only */
    CHECK_EQ(gd(&c, &info, &s, "BEDATA-SYS", 0, 4, out), 1);     /* relative: the current directory, the root */
    CHECK_EQ(gd(&c, &info, &s, "/HID", 0, 4, out), 0);
    CHECK_EQ(gd(&c, &info, &s, "/OLD", 0, 4, out), 0);
    CHECK_EQ(gd(&c, &info, &s, "/B*", 0, 1, out), 1);            /* maxent stops the listing ... */
    CHECK_EQ(gd(&c, &info, &s, "/B*", 1, 1, out), 1);            /* ... continued */
    CHECK(strcmp((char*)out + 0x20, "BEDATA-SYS") == 0);
    CHECK_EQ(gd(&c, &info, &s, "/B*", 1, 1, out), 0);
    /* a subdirectory lists "." with the directory's own entry; ".." (0xa426) is hidden */
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*", 0, 16, out), 3);
    CHECK(strcmp((char*)out + 0x20, ".") == 0);
    CHECK_EQ(out[0x14] | out[0x15] << 8, 0x8427);
    CHECK_EQ(r32(out + 0x18), 0x11);                             /* the directory's entry in the root */
    CHECK_EQ(out[0], 0x30);
    CHECK_EQ(r32(out + 0x10), 0);
    CHECK(strcmp((char*)out + 0x60, "BISLPS-25174DBZ") == 0);
    CHECK(strcmp((char*)out + 0xa0, "icon.sys") == 0);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*.sys", 0, 16, out), 1);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/", 0, 16, out), 0); /* empty pattern */
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*", 0, -1, NULL), 3);
    /* ".." not hidden: listed with the entry of the parent (the root's ".") */
    fx_entry(&c, 3, 1, 0x8426, 0, 0, 0, "..", 0, 0x90);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*", 0, 16, out), 4);
    CHECK(strcmp((char*)out + 0x60, "..") == 0);
    CHECK_EQ(out[0x40], 0x10);
    CHECK_EQ(out[0x54] | out[0x55] << 8, 0x8427);
    CHECK_EQ(r32(out + 0x50), 0);
    /* a failed search keeps the listing in progress; the pattern is read again from the new name */
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*", 0, 1, out), 1);
    CHECK_EQ(gd(&c, &info, &s, "/NOPE/*", 0, 1, out), PS2_MC_RES_NOENTRY);
    CHECK_EQ(gd(&c, &info, &s, "/NOPE/*", 1, 1, out), 1);
    CHECK(strcmp((char*)out + 0x20, "..") == 0);
    fx_entry(&c, 3, 1, 0xa426, 0, 0, 0, "..", 0, 0x90);
    CHECK_EQ(gd(&c, &info, &s, "/NOPE/i*", 1, 4, out), 1);        /* pattern "i*" at offset 6 */
    CHECK(strcmp((char*)out + 0x20, "icon.sys") == 0);
    /* paths */
    CHECK_EQ(gd(&c, &info, &s, "/BEDATA-SYS/*", 0, 4, out), PS2_MC_RES_NOTEMPTY); /* a file: its data is no "." */
    CHECK_EQ(gd(&c, &info, &s, "/BEDATA-SYS/x/*", 0, 4, out), PS2_MC_RES_NOENTRY);
    CHECK_EQ(gd(&c, &info, &s, "/HID/*", 0, 4, out), PS2_MC_RES_NOENTRY);      /* hidden: not found */
    CHECK_EQ(gd(&c, &info, &s, "/NOPE/x/*", 0, 4, out), PS2_MC_RES_NOENTRY);
    CHECK_EQ(gd(&c, &info, &s, "//*", 0, 8, out), 2);            /* "/" then an empty component: the root */
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/../*", 0, 4, out), 2); /* "..": the root */
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/../BISLPS-25174DBZ/*", 0, 8, out), 3);
    CHECK_EQ(gd(&c, &info, &s, "/../*", 0, 4, out), 2);         /* the root's parent: the root */
    CHECK_EQ(gd(&c, &info, &s, "/./*", 0, 8, out), 2);
    CHECK_EQ(s.index, 6);
    s.cluster = -1;
    CHECK_EQ(gd(&c, &info, &s, "/*", 1, 4, out), PS2_MC_RES_NOENTRY); /* nothing to continue */
    /* a directory without the execute bit cannot be crossed */
    fx_entry(&c, 1, 0, 0x8423, 4, 3, 0, "BISLPS-25174DBZ", 0x11, 0x30);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/x/*", 0, 4, out), PS2_MC_RES_DENIED);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*", 0, 8, out), 3); /* listing it does not cross it */
    fx_entry(&c, 1, 0, 0x8427, 4, 3, 0, "BISLPS-25174DBZ", 0x11, 0x30);
    /* "." not linked back to the parent */
    fx_entry(&c, 3, 0, 0x8427, 4, 0, 3, ".", 0, 0x80);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*", 0, 8, out), PS2_MC_RES_NOTEMPTY);
    fx_entry(&c, 3, 0, 0x8427, 4, 0, 2, ".", 0, 0x80);
    CHECK_EQ(gd(&c, &info, &s, "/OLD/*", 0, 4, out), PS2_MC_RES_NOENTRY);      /* deleted: not found */
    CHECK_EQ(gd(&c, &info, &s, "/BISL/*", 0, 4, out), PS2_MC_RES_NOENTRY);     /* a prefix is not the name */
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZX/*", 0, 4, out), PS2_MC_RES_NOENTRY);
    /* a file whose first cluster links back like a "." entry: not a directory, listing dropped */
    CHECK_EQ(gd(&c, &info, &s, "/*", 0, 1, out), 1);
    fx_entry(&c, 7, 0, 0x8427, 2, 0, 5, ".", 0, 0);
    CHECK_EQ(gd(&c, &info, &s, "/BEDATA-SYS/*", 0, 4, out), PS2_MC_RES_NOENTRY);
    CHECK_EQ(s.cluster, -1);
    CHECK_EQ(gd(&c, &info, &s, "/*", 1, 4, out), PS2_MC_RES_NOENTRY);
    /* an entry of the root starting at cluster 0 that is not the root's ".": listed from entry 0 */
    fx_entry(&c, 1, 0, 0x8427, 6, 0, 2, "X", 0x11, 0x30);
    CHECK_EQ(gd(&c, &info, &s, "/X/*", 0, 8, out), 3);           /* ".", X, BEDATA-SYS */
    CHECK(strcmp((char*)out + 0x20, ".") == 0);
    CHECK(strcmp((char*)out + 0x60, "X") == 0);
    fx_entry(&c, 1, 0, 0x8427, 4, 3, 0, "BISLPS-25174DBZ", 0x11, 0x30);
    /* a hidden root "." */
    fx_entry(&c, 0, 0, 0xa427, 6, 0, 0, ".", 0, 0x10);
    CHECK_EQ(gd(&c, &info, &s, "/*", 0, 8, out), PS2_MC_RES_NOENTRY);
    CHECK_EQ(gd(&c, &info, &s, "/./*", 0, 8, out), PS2_MC_RES_NOENTRY);
    fx_entry(&c, 0, 0, 0x8427, 6, 0, 0, ".", 0, 0x10);
    CHECK(ps2_mcard_dir_entry(&c, &info, 0xffffffcfu, 0) == NULL);  /* + alloc_offset would wrap to cluster 0 */
    /* a broken chain */
    fx_fat(&c, 1, 0x00000002u);                                  /* bit 31 clear: a free cluster */
    CHECK(ps2_mcard_dir_entry(&c, &info, 0, 4) == NULL);
    CHECK(ps2_mcard_dir_entry(&c, &info, 0, 3) != NULL);
    fx_fat(&c, 1, 0x7fffffffu);
    CHECK_EQ(gd(&c, &info, &s, "/*", 0, 8, out), PS2_MC_RES_BROKEN);
    fx_fat(&c, 1, 0x80000002u);
    fx_fat(&c, 2, 0x80001ff0u);                                  /* next cluster past the card */
    CHECK(ps2_mcard_dir_entry(&c, &info, 0, 6) == NULL);
    ps2_mcard_free(&c);
}

/* every page's spare area holds the ECC of its data */
static int ecc_ok(const Ps2McCard* c) {
    for (uint32_t pg = 0; pg < PS2_MCARD_PAGES; ++pg) {
        const uint8_t* d = c->raw + (size_t)pg * PS2_MCARD_RAW_PAGE;
        int erased = 1;
        for (uint32_t i = 0; i < PS2_MCARD_RAW_PAGE && erased; ++i) erased = d[i] == PS2_MCARD_ERASED;
        if (erased) continue;
        for (uint32_t k = 0; k < 4; ++k) {
            uint8_t e[3];
            ps2_mcard_ecc(d + 128 * k, e);
            if (memcmp(e, d + PS2_MCARD_PAGE + 3 * k, 3) != 0) return 0;
        }
        for (uint32_t i = 12; i < 16; ++i) if (d[PS2_MCARD_PAGE + i]) return 0;
    }
    return 1;
}
static uint16_t mode_of(const uint8_t* e) { return (uint16_t)(e[0] | e[1] << 8); }

static void test_files(void) {
    Ps2McCard c;
    Ps2McInfo info;
    Ps2McFile fh[PS2_MC_FILES];
    Ps2McDirSearch s = {-1, 0, 0, 0};
    uint8_t out[16 * 0x40], data[5000], back[5000];
    char cur[0x400];
    static const Ps2McTime T2 = {1, 2, 3, 4, 5, 2027};
    memset(fh, 0, sizeof fh);
    for (int i = 0; i < (int)sizeof data; ++i) data[i] = (uint8_t)(i * 7 + (i >> 8));
    CHECK(ps2_mcard_init_blank(&c));
    ps2_mcard_format(&c, &T);
    CHECK_EQ(ps2_mcard_probe(&c, &info), 0);
    int32_t free0 = ps2_mcard_free_clusters(&c, &info);
    CHECK_EQ(ps2_mcard_checkpath("A?"), 0);
    CHECK_EQ(ps2_mcard_checkpath("a\x01"), 0);
    CHECK_EQ(ps2_mcard_checkpath("/BISLPS-25174DBZ/x.dat"), 1);

    /* mkdir (open with 0x40): in the root only */
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ", 0x40, &T2), 0);
    CHECK_EQ(fh[0].status, 0);                                   /* no handle for a mkdir */
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ", 0x40, &T2), PS2_MC_RES_NOENTRY); /* exists */
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ/SUB", 0x40, &T2), PS2_MC_RES_DENIED);
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/NO/SUB", 0x40, &T2), PS2_MC_RES_NOENTRY);
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/A*", 0x40, &T2), PS2_MC_RES_NOENTRY);
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "", 0x203, &T2), PS2_MC_RES_NOENTRY);
    CHECK_EQ(ps2_mcard_free_clusters(&c, &info), free0 - 2);  /* the root's second cluster, the directory */
    CHECK_EQ(r32(ps2_mcard_dir_entry(&c, &info, 0, 2) + 0x10), 2);
    const uint32_t dcl = 2;
    const uint8_t* root = ps2_mcard_dir_entry(&c, &info, 0, 0);
    CHECK_EQ(r32(root + 4), 3);                                  /* ".", "..", the directory */
    CHECK_EQ(root[0x18 + 6] | root[0x18 + 7] << 8, 2027);        /* the root's "." modified */
    const uint8_t* d = ps2_mcard_dir_entry(&c, &info, 0, 2);
    CHECK_EQ(mode_of(d), 0x8427); CHECK_EQ(r32(d + 4), 2); CHECK_EQ(r32(d + 0x10), dcl);
    CHECK(strcmp((const char*)d + 0x40, "BISLPS-25174DBZ") == 0);
    CHECK_EQ(d[0x08 + 1], 1); CHECK_EQ(d[0x08 + 5], 5);          /* created at T2 */
    const uint8_t* dot = ps2_mcard_dir_entry(&c, &info, dcl, 0), *dd = ps2_mcard_dir_entry(&c, &info, dcl, 1);
    CHECK(strcmp((const char*)dot + 0x40, ".") == 0); CHECK_EQ(mode_of(dot), 0x8427);
    CHECK_EQ(r32(dot + 0x10), 0); CHECK_EQ(r32(dot + 0x14), 2); CHECK_EQ(r32(dot + 4), 0);
    CHECK(strcmp((const char*)dd + 0x40, "..") == 0); CHECK_EQ(mode_of(dd), 0x8427);
    CHECK_EQ(r32(dd + 0x10), 0); CHECK_EQ(r32(dd + 0x14), 0);
    CHECK_EQ(dd[0x08 + 5], 11);                                  /* created: the root's date (T) */
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*", 0, 8, out), 2); /* "." and ".." */

    /* a new file: written across clusters, read back */
    int32_t fd = ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ/save.dat", 0x203, &T2);
    CHECK_EQ(fd, 0);
    CHECK_EQ(fh[0].wr, 1); CHECK_EQ(fh[0].rd, 1); CHECK_EQ(fh[0].unknown2, 1); CHECK_EQ(fh[0].first, -1);
    d = ps2_mcard_dir_entry(&c, &info, dcl, 2);
    CHECK_EQ(mode_of(d), 0x8417); CHECK_EQ(r32(d + 0x10), 0xffffffffu); CHECK_EQ(r32(d + 4), 0);
    CHECK_EQ(r32(ps2_mcard_dir_entry(&c, &info, 0, 2) + 4), 3);  /* the directory: one more entry */
    CHECK_EQ(ps2_mcard_write(&c, &info, &fh[0], data, 1000, &T2), 1000);
    CHECK_EQ(ps2_mcard_write(&c, &info, &fh[0], data + 1000, 2000, &T2), 2000);
    CHECK_EQ(fh[0].size, 3000); CHECK_EQ(fh[0].pos, 3000);
    d = ps2_mcard_dir_entry(&c, &info, dcl, 2);
    CHECK_EQ(r32(d + 4), 3000); CHECK_EQ(mode_of(d), 0x8417);   /* not closed yet */
    CHECK_EQ(ps2_mcard_free_clusters(&c, &info), free0 - 6);     /* + the directory's second cluster, 3 of data */
    fh[0].pos = 0;
    memset(back, 0, sizeof back);
    CHECK_EQ(ps2_mcard_read(&c, &info, &fh[0], back, 5000), 3000); /* up to the end of the file */
    CHECK(memcmp(back, data, 3000) == 0);
    CHECK_EQ(ps2_mcard_read(&c, &info, &fh[0], back, 10), 0);
    fh[0].unknown2 = 0;                                          /* McClose */
    CHECK_EQ(ps2_mcard_update_entry(&c, &info, &fh[0], &T2), 0);
    fh[0].status = 0;
    d = ps2_mcard_dir_entry(&c, &info, dcl, 2);
    CHECK_EQ(mode_of(d), 0x8497);                                /* closed */
    uint32_t first = r32(d + 0x10);
    CHECK_EQ(first, 4);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/s*", 0, 8, out), 1);
    CHECK_EQ(r32(out + 0x10), 3000);
    /* read only: no write */
    fd = ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ/save.dat", 1, &T2);
    CHECK_EQ(fd, 0); CHECK_EQ(fh[0].wr, 0); CHECK_EQ(fh[0].size, 3000);
    fh[0].pos = 1500;
    CHECK_EQ(ps2_mcard_read(&c, &info, &fh[0], back, 1000), 1000);
    CHECK(memcmp(back, data + 1500, 1000) == 0);
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ/save.dat", 2, &T2), 1); /* a writer besides a reader */
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ/save.dat", 2, &T2), PS2_MC_RES_DENIED); /* two writers */
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ", 0, &T2), 2); /* a directory handle */
    CHECK_EQ(fh[2].dir, 1); CHECK_EQ(fh[2].size, 3);
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ", 0, &T2), PS2_MC_RES_UPLIMIT);
    CHECK_EQ(ps2_mcard_delete(&c, &info, fh, 0, "/BISLPS-25174DBZ/save.dat", 0), PS2_MC_RES_DENIED); /* open */
    memset(fh, 0, sizeof fh);
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ/none", 1, &T2), PS2_MC_RES_NOENTRY);

    /* created again: the old clusters are freed, the entry reused */
    fd = ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ/save.dat", 0x202, &T2);
    CHECK_EQ(fd, 0);
    CHECK_EQ(fh[0].index, 2);
    CHECK_EQ(ps2_mcard_free_clusters(&c, &info), free0 - 3);
    CHECK_EQ(ps2_mcard_write(&c, &info, &fh[0], data + 7, 10, &T2), 10);
    CHECK_EQ(ps2_mcard_read(&c, &info, &fh[0], back, 10), PS2_MC_RES_SUCCEED); /* pos at the end */
    fh[0].status = 0;
    CHECK_EQ(r32(ps2_mcard_dir_entry(&c, &info, dcl, 2) + 0x10), 4); /* the lowest free cluster again */
    CHECK_EQ(r32(ps2_mcard_dir_entry(&c, &info, 0, 2) + 4), 3);
    /* the directory grows by clusters (2 entries each) */
    char nm[64];
    for (int i = 0; i < 5; ++i) {
        snprintf(nm, sizeof nm, "/BISLPS-25174DBZ/f%d", i);
        fd = ps2_mcard_open(&c, &info, fh, 0, nm, 0x202, &T2);
        CHECK_EQ(fd, 0);
        CHECK_EQ(fh[0].index, (uint32_t)(3 + i));
        CHECK_EQ(ps2_mcard_write(&c, &info, &fh[0], data, 100 * (i + 1), &T2), 100 * (i + 1));
        fh[0].status = 0;
    }
    CHECK_EQ(r32(ps2_mcard_dir_entry(&c, &info, 0, 2) + 4), 8);
    CHECK(ps2_mcard_dir_entry(&c, &info, dcl, 7) != NULL);
    CHECK(ps2_mcard_dir_entry(&c, &info, dcl, 8) == NULL);
    CHECK_EQ(gd(&c, &info, &s, "/BISLPS-25174DBZ/*", 0, 16, out), 8);
    CHECK_EQ(ps2_mcard_free_clusters(&c, &info), free0 - 11); /* root +1, directory 4, data 1 + 5 */
    CHECK_EQ(ps2_mcard_entspace(&c, &info, "/BISLPS-25174DBZ"), 0);
    /* deletions: the entry stays, not existing; the slot is used again */
    CHECK_EQ(ps2_mcard_delete(&c, &info, fh, 0, "/BISLPS-25174DBZ", 0), PS2_MC_RES_NOTEMPTY);
    CHECK_EQ(ps2_mcard_delete(&c, &info, fh, 0, "/BISLPS-25174DBZ/f1", 0), 0);
    CHECK_EQ(ps2_mcard_delete(&c, &info, fh, 0, "/BISLPS-25174DBZ/f1", 0), PS2_MC_RES_NOENTRY);
    CHECK_EQ(ps2_mcard_delete(&c, &info, fh, 0, "/BISLPS-25174DBZ/f1", 1), PS2_MC_RES_UNSUPPORTED);
    CHECK_EQ(ps2_mcard_entspace(&c, &info, "/BISLPS-25174DBZ"), 1);
    CHECK_EQ(ps2_mcard_free_clusters(&c, &info), free0 - 10);
    CHECK_EQ(mode_of(ps2_mcard_dir_entry(&c, &info, dcl, 4)), 0x0417); /* never closed: no 0x80 */
    fd = ps2_mcard_open(&c, &info, fh, 0, "/BISLPS-25174DBZ/g", 0x202, &T2);
    CHECK_EQ(fh[0].index, 4);
    fh[0].status = 0;
    CHECK_EQ(r32(ps2_mcard_dir_entry(&c, &info, 0, 2) + 4), 8);
    CHECK_EQ(ps2_mcard_delete(&c, &info, fh, 0, "/", 0), PS2_MC_RES_NOENTRY);

    /* file info: dates, attr, rename; the mode of a directory only, under mask 0x180f */
    uint8_t tbl[0x40];
    memset(tbl, 0, sizeof tbl);
    for (int i = 0; i < 8; ++i) { tbl[i] = (uint8_t)(0x10 + i); tbl[8 + i] = (uint8_t)(0x20 + i); }
    tbl[0x14] = 0xff; tbl[0x15] = 0xff;
    w32(tbl + 0x18, 0xcafe);
    strcpy((char*)tbl + 0x20, "renamed");
    CHECK_EQ(ps2_mcard_setinfo(&c, &info, "/BISLPS-25174DBZ/f0", tbl, 0x1f), 0);
    d = ps2_mcard_dir_entry(&c, &info, dcl, 3);
    CHECK(strcmp((const char*)d + 0x40, "renamed") == 0);
    CHECK_EQ(d[0x08], 0x10); CHECK_EQ(d[0x18 + 7], 0x27); CHECK_EQ(r32(d + 0x20), 0xcafe);
    CHECK_EQ(mode_of(d), 0x8417);                                /* a file keeps its mode */
    CHECK_EQ(ps2_mcard_setinfo(&c, &info, "/BISLPS-25174DBZ/f2", tbl, 0x10), PS2_MC_RES_NOENTRY); /* name taken */
    strcpy((char*)tbl + 0x20, "a/b");
    CHECK_EQ(ps2_mcard_setinfo(&c, &info, "/BISLPS-25174DBZ/f2", tbl, 0x10), PS2_MC_RES_NOENTRY);
    CHECK_EQ(ps2_mcard_setinfo(&c, &info, "/BISLPS-25174DBZ", tbl, 0x4), 0);
    CHECK_EQ(mode_of(ps2_mcard_dir_entry(&c, &info, 0, 2)), (0x8427 & ~0x180f) | 0x180f);
    tbl[0x14] = 0x27; tbl[0x15] = 0x84;
    CHECK_EQ(ps2_mcard_setinfo(&c, &info, "/BISLPS-25174DBZ", tbl, 0x4), 0);
    CHECK_EQ(mode_of(ps2_mcard_dir_entry(&c, &info, 0, 2)), 0x8427);
    CHECK_EQ(ps2_mcard_setinfo(&c, &info, "/", tbl, 0x4), PS2_MC_RES_DENIED);
    CHECK_EQ(ps2_mcard_setinfo(&c, &info, "/nothing", tbl, 0x4), PS2_MC_RES_NOENTRY);

    /* the current directory */
    CHECK_EQ(ps2_mcard_chdir(&c, &info, "/BISLPS-25174DBZ", cur), 0);
    CHECK(strcmp(cur, "/BISLPS-25174DBZ") == 0);
    CHECK_EQ(info.cwd[0], 0); CHECK_EQ(info.cwd[1], 2);
    fd = ps2_mcard_open(&c, &info, fh, 0, "renamed", 1, &T2);
    CHECK_EQ(fd, 0); CHECK_EQ(fh[0].size, 100);
    fh[0].status = 0;
    CHECK_EQ(gd(&c, &info, &s, "f*", 0, 8, out), 3);             /* f2, f3, f4 */
    CHECK_EQ(ps2_mcard_chdir(&c, &info, "..", cur), 0);
    CHECK(strcmp(cur, "/") == 0);
    CHECK_EQ(info.cwd[0], 0); CHECK_EQ(info.cwd[1], 0);
    CHECK_EQ(ps2_mcard_chdir(&c, &info, "BISLPS-25174DBZ/.", cur), 0);
    CHECK(strcmp(cur, "/BISLPS-25174DBZ") == 0);
    CHECK_EQ(ps2_mcard_chdir(&c, &info, "/nothing", cur), PS2_MC_RES_NOENTRY);
    CHECK_EQ(ps2_mcard_chdir(&c, &info, "/", cur), 0);
    CHECK(strcmp(cur, "/") == 0);

    /* the card filled up */
    fd = ps2_mcard_open(&c, &info, fh, 0, "/BIG", 0x202, &T2);
    CHECK_EQ(fd, 0);
    int32_t total = 0, r;
    static uint8_t big[64 * 1024];
    memset(big, 0x5a, sizeof big);
    while ((r = ps2_mcard_write(&c, &info, &fh[0], big, (int32_t)sizeof big, &T2)) == (int32_t)sizeof big) total += r;
    CHECK_EQ(r, PS2_MC_RES_FULL);
    CHECK_EQ(ps2_mcard_free_clusters(&c, &info), 0);
    CHECK_EQ(ps2_mcard_open(&c, &info, fh, 0, "/DIR2", 0x40, &T2), PS2_MC_RES_FULL);
    fh[0].status = 0;
    CHECK(total > 7 * 1024 * 1024);
    CHECK_EQ(ps2_mcard_delete(&c, &info, fh, 0, "/BIG", 0), 0);
    CHECK_EQ(ps2_mcard_free_clusters(&c, &info), free0 - 10);    /* g holds no cluster */

    /* the card stays valid: ECC of every page, probe */
    CHECK(ecc_ok(&c));
    Ps2McInfo again;
    CHECK_EQ(ps2_mcard_probe(&c, &again), 0);
    CHECK(c.dirty);
    ps2_mcard_free(&c);
}

int main(void) {
    test_files();
    test_match();
    test_getdir();
    test_ecc();
    int iso = test_ecc_iso();
    test_format();
    test_damaged();
    test_store();
    test_store_safety();
    printf("mcard: %d checks, %d failures%s\n", checks, failures, iso ? "" : " (ISO check skipped)");
    return failures ? 1 : 0;
}
