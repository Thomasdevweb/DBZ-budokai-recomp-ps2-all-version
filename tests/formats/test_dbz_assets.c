/* FR : Tests des formats du jeu (DEC-102) : textures #AMT (décodage, CSM1, nom de pack), modèles #AMO, paquets #AMB ; disque réel si PS2_TEST_ISO_SLPS25174. */
/* Game formats (DEC-102): #AMT textures (decoding, CSM1 palettes, texture
 * pack names equal to the engine's), #AMO / #AMB structure, bad offsets
 * refused. With PS2_TEST_ISO_SLPS25174 set, every file of DATA_JP.AFS is
 * read and the counts are compared with the reference (exit 77 without). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbz_budokai/assets/dbz_amo.h"
#include "dbz_budokai/assets/dbz_amt.h"
#include "graphics/ps2_texpack.h"
#include "iso/ps2_disc.h"

static int checks, failures;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void w32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void w16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

/* texture header at h: psm, tw, th, w, h, pixels at pix (+0x20), palette at pal (+0x20) */
static void tex(uint8_t* a, uint32_t h, uint32_t psm, uint32_t tw, uint32_t th, uint32_t w, uint32_t hh, uint32_t pix, uint32_t pixs,
                uint32_t pal, uint32_t pals) {
    w32(a + h + 8, psm);
    w16(a + h + 0xc, tw);
    w16(a + h + 0xe, th);
    w16(a + h + 0x10, w);
    w16(a + h + 0x12, hh);
    w32(a + h + 0x14, pix);
    w32(a + h + 0x18, pixs);
    w32(a + h + 0x24, pal);
    w32(a + h + 0x28, pals);
}

static uint8_t arc[0x1000];

/* 4 slots: T8 4x2 (TW 2, TH 1), empty, T4 2x2, CT32 1x1 */
static void build(void) {
    memset(arc, 0, sizeof arc);
    memcpy(arc, "#AMT", 4);
    w32(arc + 0x10, 4);
    w32(arc + 0x20, 0x40);
    w32(arc + 0x24, 0);
    w32(arc + 0x28, 0x70);
    w32(arc + 0x2c, 0xa0);
    tex(arc, 0x40, DBZ_PSMT8, 2, 1, 4, 2, 0x100, 8, 0x200, 0x400);
    tex(arc, 0x70, DBZ_PSMT4, 1, 1, 2, 2, 0x140, 2, 0x180, 0x40);
    tex(arc, 0xa0, DBZ_PSMCT32, 0, 0, 1, 1, 0x700, 4, 0, 0);
    const uint8_t t8[8] = {0, 8, 16, 24, 255, 9, 17, 1};
    memcpy(arc + 0x120, t8, 8);
    for (uint32_t i = 0; i < 256; ++i) { /* stored colour s: R = s, G = 255 - s, B = 7, A = 0x80 (s = 0: transparent) */
        uint8_t* c = arc + 0x220 + 4 * i;
        c[0] = (uint8_t)i; c[1] = (uint8_t)(255 - i); c[2] = 7; c[3] = i ? 0x80 : 0;
    }
    arc[0x160] = 0x21; /* pixels 1, 2 */
    arc[0x161] = 0x0f; /* pixels 15, 0 */
    for (uint32_t i = 0; i < 16; ++i) { uint8_t* c = arc + 0x1a0 + 4 * i; c[0] = (uint8_t)(i * 16); c[1] = 1; c[2] = 2; c[3] = 0x40; }
    arc[0x720] = 9; arc[0x721] = 8; arc[0x722] = 7; arc[0x723] = 0x7f;
}

static void textures(void) {
    build();
    uint32_t n = 0;
    CHECK(dbz_amt_check(arc, sizeof arc, &n) && n == 4);
    DbzAmtTex t;
    CHECK(!dbz_amt_texture(arc, sizeof arc, 1, &t)); /* empty slot */
    CHECK(!dbz_amt_texture(arc, sizeof arc, 4, &t));
    CHECK(dbz_amt_texture(arc, sizeof arc, 0, &t) && t.w == 4 && t.h == 2 && t.pix == 0x120 && t.pal == 0x220);
    uint8_t rgba[4 * 2 * 4], gs[4 * 2 * 4];
    CHECK(dbz_amt_decode(arc, sizeof arc, &t, rgba, 0) && dbz_amt_decode(arc, sizeof arc, &t, gs, 1));
    /* CSM1: index 8 is stored at 16, 16 at 8, 24 stays, 9 at 17, 17 at 9, 255 stays */
    CHECK(rgba[0] == 0 && rgba[3] == 0);
    CHECK(rgba[4] == 16 && rgba[7] == 255 && gs[7] == 0x80);
    CHECK(rgba[8] == 8 && rgba[12] == 24 && rgba[16] == 255 && rgba[20] == 17 && rgba[24] == 9 && rgba[28] == 1);
    CHECK(rgba[5] == 255 - 16 && rgba[6] == 7);
    /* the pack name is the engine's hash of the GS picture */
    CHECK(dbz_amt_pack_name(arc, sizeof arc, &t) == ps2_texpack_hash(gs, 4, 2));
    CHECK(dbz_amt_texture(arc, sizeof arc, 2, &t) && t.psm == DBZ_PSMT4);
    uint8_t r4[2 * 2 * 4], g4[2 * 2 * 4];
    CHECK(dbz_amt_decode(arc, sizeof arc, &t, r4, 0) && dbz_amt_decode(arc, sizeof arc, &t, g4, 1));
    CHECK(r4[0] == 16 && r4[4] == 32 && r4[8] == 240 && r4[12] == 0 && r4[3] == 0x80 && g4[3] == 0x40);
    CHECK(dbz_amt_pack_name(arc, sizeof arc, &t) == ps2_texpack_hash(g4, 2, 2));
    CHECK(dbz_amt_texture(arc, sizeof arc, 3, &t) && t.psm == DBZ_PSMCT32 && t.pal_size == 0);
    uint8_t r32[4];
    CHECK(dbz_amt_decode(arc, sizeof arc, &t, r32, 0) && r32[0] == 9 && r32[2] == 7 && r32[3] == 254);
    /* a stored size smaller than the GS size: no pack name */
    tex(arc, 0x40, DBZ_PSMT8, 3, 1, 4, 2, 0x100, 8, 0x200, 0x400);
    CHECK(dbz_amt_texture(arc, sizeof arc, 0, &t) && dbz_amt_pack_name(arc, sizeof arc, &t) == 0);
    /* refused: data past the end, sizes that do not match, GS size too small, unknown format */
    build();
    tex(arc, 0x40, DBZ_PSMT8, 2, 1, 4, 2, 0xff0, 8, 0x200, 0x400);
    CHECK(!dbz_amt_texture(arc, sizeof arc, 0, &t) && !dbz_amt_check(arc, sizeof arc, &n));
    build();
    tex(arc, 0x40, DBZ_PSMT8, 2, 1, 4, 2, 0x100, 9, 0x200, 0x400);
    CHECK(!dbz_amt_texture(arc, sizeof arc, 0, &t));
    build();
    tex(arc, 0x40, DBZ_PSMT8, 1, 1, 4, 2, 0x100, 8, 0x200, 0x400);
    CHECK(!dbz_amt_texture(arc, sizeof arc, 0, &t));
    build();
    tex(arc, 0x40, 0x02, 2, 1, 4, 2, 0x100, 16, 0, 0);
    CHECK(!dbz_amt_texture(arc, sizeof arc, 0, &t));
    build();
    w32(arc + 0x40 + 0x14, 0xfffffff0u);
    CHECK(!dbz_amt_texture(arc, sizeof arc, 0, &t));
    build();
    w32(arc + 0x10, 0x10000);
    CHECK(!dbz_amt_check(arc, sizeof arc, &n));
    build();
    CHECK(!dbz_amt_check(arc, 0x30, &n));
    /* found inside a larger file, at a 16-byte boundary */
    build();
    static uint8_t big[0x3000];
    memset(big, 0x55, sizeof big);
    memcpy(big + 0x800, arc, 0x800);
    memcpy(big + 0x1800, arc, 0x800);
    memcpy(big + 0x2010, "#AMT", 4); /* a lone magic: not an archive */
    memcpy(big + 0x2e00, arc, 0x200); /* cut by the end of the file: its palette would be past it */
    uint32_t offs[4];
    CHECK(dbz_amt_find(big, sizeof big, offs, 4) == 2 && offs[0] == 0x800 && offs[1] == 0x1800);
    CHECK(dbz_amt_find(big, sizeof big, offs, 1) == 2 && offs[0] == 0x800); /* counted past max, not written */
}

static void models(void) {
    static uint8_t m[0x400];
    memset(m, 0, sizeof m);
    memcpy(m, "#AMO", 4);
    w32(m + 0x10, 3);     /* bones */
    w32(m + 0x14, 0x40);
    w32(m + 0x18, 2);     /* parts */
    w32(m + 0x1c, 0x30);
    w32(m + 0x20, 2);     /* names */
    w32(m + 0x24, 0x300);
    w32(m + 0x30, 0x100);
    w32(m + 0x34, 0x200);
    memcpy(m + 0x100, "#AMG", 4);
    memcpy(m + 0x200, "#AMG", 4);
    memcpy(m + 0x300, "X16G_BODY", 9);
    memcpy(m + 0x320, "16G_WAIST", 9);
    DbzAmo a;
    char nm[33];
    CHECK(dbz_amo_read(m, sizeof m, &a) && a.bones == 3 && a.parts == 2 && a.part[1] == 0x200 && a.names == 2);
    CHECK(dbz_amo_name(m, sizeof m, &a, 1, nm) && strcmp(nm, "16G_WAIST") == 0 && !dbz_amo_name(m, sizeof m, &a, 2, nm));
    CHECK(dbz_amo_part_size(sizeof m, &a, 0) == 0x100 && dbz_amo_part_size(sizeof m, &a, 1) == 0x100);
    w32(m + 0x34, 0x210);
    CHECK(!dbz_amo_read(m, sizeof m, &a)); /* a part that is not #AMG */
    w32(m + 0x34, 0x200);
    w32(m + 0x20, 100);
    CHECK(!dbz_amo_read(m, sizeof m, &a)); /* names past the end */
    static uint8_t b[0x200];
    memset(b, 0, sizeof b);
    memcpy(b, "#AMB", 4);
    w32(b + 0x10, 2);
    w32(b + 0x14, 0x20);
    w32(b + 0x20, 0x80); w32(b + 0x24, 0x40); w32(b + 0x28, 1); w32(b + 0x2c, 1);
    w32(b + 0x30, 0xc0); w32(b + 0x34, 0x140); w32(b + 0x38, 2); w32(b + 0x3c, 1);
    DbzAmbFile f[4];
    CHECK(dbz_amb_read(b, sizeof b, f, 4) == 2 && f[1].offset == 0xc0 && f[1].kind == 2);
    w32(b + 0x34, 0x141);
    CHECK(dbz_amb_read(b, sizeof b, f, 4) == 0);
}

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* the real disc: counts of the analysis (2026-12-04) */
static int real_disc(void) {
    const char* iso = getenv("PS2_TEST_ISO_SLPS25174");
    if (!iso || !*iso) return 0;
    char err[256];
    Ps2Disc* d = ps2_disc_open(iso, err, sizeof err);
    CHECK(d != NULL);
    if (!d) return 1;
    uint32_t lsn, size;
    CHECK(ps2_disc_find(d, "/USR/DATA_JP.AFS", &lsn, &size));
    uint8_t* toc = malloc(11 * 2048);
    CHECK(ps2_disc_read(d, lsn, 11, toc) && memcmp(toc, "AFS", 4) == 0 && rd32(toc + 4) == 2572);
    uint32_t top = 0, top_bad = 0, emb = 0, texs = 0, named = 0, amo = 0, amo_bad = 0, amb = 0, amb_files = 0;
    static uint32_t offs[4096];
    for (uint32_t i = 0; i < 2572; ++i) {
        uint32_t off = rd32(toc + 8 + 8 * i), sz = rd32(toc + 12 + 8 * i);
        if (sz < 16) continue;
        uint32_t secs = (sz + 2047) / 2048;
        uint8_t* f = malloc((size_t)secs * 2048);
        if (!f || !ps2_disc_read(d, lsn + off / 2048, secs, f)) { CHECK(0); free(f); break; }
        uint32_t c;
        if (memcmp(f, "#AMT", 4) == 0) { if (dbz_amt_check(f, sz, &c)) ++top; else ++top_bad; }
        uint32_t k = dbz_amt_find(f, sz, offs, 4096);
        for (uint32_t a = 0; a < k && a < 4096; ++a) {
            emb += offs[a] != 0;
            if (!dbz_amt_check(f + offs[a], sz - offs[a], &c)) continue;
            for (uint32_t t = 0; t < c; ++t) {
                DbzAmtTex x;
                if (!dbz_amt_texture(f + offs[a], sz - offs[a], t, &x)) continue;
                ++texs;
                named += dbz_amt_pack_name(f + offs[a], sz - offs[a], &x) != 0;
            }
        }
        DbzAmo m;
        if (memcmp(f, "#AMO", 4) == 0) { if (dbz_amo_read(f, sz, &m)) ++amo; else ++amo_bad; }
        static DbzAmbFile bf[DBZ_AMB_MAX_FILES];
        uint32_t nb = dbz_amb_read(f, sz, bf, DBZ_AMB_MAX_FILES);
        amb += nb != 0;
        amb_files += nb;
        free(f);
    }
    printf("real disc: #AMT %u (+%u refused), inside other files %u, textures %u, with a pack name %u, #AMO %u (+%u), #AMB %u (%u files)\n",
           top, top_bad, emb, texs, named, amo, amo_bad, amb, amb_files);
    CHECK(top == 938 && top_bad == 1 && emb == 756 && texs == 8472 && named == 4165);
    CHECK(amo == 398 && amo_bad == 1 && amb == 158 && amb_files == 3051);
    free(toc);
    ps2_disc_close(d);
    return 1;
}

int main(void) {
    textures();
    models();
    int real = real_disc();
    printf("dbz-assets: %d checks, %d failures%s\n", checks, failures, real ? "" : " (real disc skipped: PS2_TEST_ISO_SLPS25174)");
    return failures ? 1 : 0;
}
