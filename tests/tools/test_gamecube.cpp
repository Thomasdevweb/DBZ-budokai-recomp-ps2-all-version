// FR : Tests des lecteurs GameCube : disque GCM synthétique, textures GX, #ACT, .tpl, .bnr, #ACO, #ACB, mutations ; disques réels si GC_TEST_ISO_* est défini.
// GameCube readers (games/dbz_budokai/assets/gc/). Without arguments:
// synthetic data only (a small GCM image built here, every GX texture
// format, the game's containers) plus mutation runs (every byte of the
// headers changed, every truncation) that must never read out of bounds
// (run under ASan in the debug build). With --real: the user's discs,
// GC_TEST_ISO_GD7E70 (Budokai USA) and / or GC_TEST_ISO_GZBJB2 (Japan);
// exit 77 if neither is set. Every texture, model and bundle is read.
extern "C" {
#include "dbz_budokai/assets/gc/gc_disc.h"
#include "dbz_budokai/assets/gc/gc_formats.h"
#include "dbz_budokai/assets/gc/gc_gx.h"
}

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int checks, failures;
#define CHECK(c)                                                                                                                                     \
    do {                                                                                                                                             \
        ++checks;                                                                                                                                    \
        if (!(c)) {                                                                                                                                  \
            ++failures;                                                                                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                                                 \
        }                                                                                                                                            \
    } while (0)

using Bytes = std::vector<std::uint8_t>;

static void w32(Bytes& b, std::size_t o, std::uint32_t v) {
    if (b.size() < o + 4) b.resize(o + 4);
    b[o] = std::uint8_t(v >> 24); b[o + 1] = std::uint8_t(v >> 16); b[o + 2] = std::uint8_t(v >> 8); b[o + 3] = std::uint8_t(v);
}
static void w16(Bytes& b, std::size_t o, std::uint32_t v) {
    if (b.size() < o + 2) b.resize(o + 2);
    b[o] = std::uint8_t(v >> 8); b[o + 1] = std::uint8_t(v);
}
static void wstr(Bytes& b, std::size_t o, const char* s) {
    const std::size_t n = std::strlen(s) + 1;
    if (b.size() < o + n) b.resize(o + n);
    std::memcpy(b.data() + o, s, n);
}

// ---- disc ------------------------------------------------------------------

static int memRead(void* user, std::uint64_t off, void* dst, std::size_t n) {
    const Bytes* b = static_cast<const Bytes*>(user);
    if (off > b->size() || n > b->size() - off) return 0;
    std::memcpy(dst, b->data() + off, n);
    return 1;
}

// root / "a.txt" (8 bytes at 0x8000) / "DIR" / "DIR/b.bin" (3 bytes) / "DIR/SUB" / "DIR/SUB/c" (0 bytes) / "z.bnr"
static Bytes makeDisc() {
    Bytes d(0x9000, 0);
    std::memcpy(d.data(), "GD7E70", 6);
    d[7] = 1; // version
    w32(d, 0x1C, GC_DISC_MAGIC);
    wstr(d, 0x20, "Dragon Ball Z Budokai");
    w32(d, 0x420, 0x2000);
    const std::uint32_t fst = 0x4000, count = 7;
    w32(d, 0x424, fst);
    w32(d, 0x440 + 0x18, 1); // bi2: USA
    Bytes names;
    auto name = [&](const char* s) { const std::uint32_t o = std::uint32_t(names.size()); wstr(names, o, s); return o; };
    struct E { std::uint32_t t, a, b; } e[count];
    e[0] = {0x01000000, 0, count};
    e[1] = {name("a.txt"), 0x8000, 8};
    e[2] = {0x01000000 | name("DIR"), 0, 6};
    e[3] = {name("b.bin"), 0x8010, 3};
    e[4] = {0x01000000 | name("SUB"), 2, 6};
    e[5] = {name("c"), 0x8020, 0};
    e[6] = {name("z.bnr"), 0x8020, 4};
    for (std::uint32_t i = 0; i < count; ++i) {
        w32(d, fst + 12 * i, e[i].t);
        w32(d, fst + 12 * i + 4, e[i].a);
        w32(d, fst + 12 * i + 8, e[i].b);
    }
    std::memcpy(d.data() + fst + 12 * count, names.data(), names.size());
    w32(d, 0x428, std::uint32_t(12 * count + names.size()));
    w32(d, 0x42C, std::uint32_t(12 * count + names.size()));
    std::memcpy(d.data() + 0x8000, "abcdefgh", 8);
    std::memcpy(d.data() + 0x8010, "xyz", 3);
    std::memcpy(d.data() + 0x8020, "BNR1", 4);
    return d;
}

static void testDisc() {
    Bytes img = makeDisc();
    CHECK(gc_disc_probe(img.data(), img.size()));
    GcDisc d;
    char err[128] = {};
    CHECK(gc_disc_open(&d, memRead, &img, img.size(), err, sizeof err));
    CHECK(std::strcmp(d.h.game_id, "GD7E70") == 0);
    CHECK(std::strcmp(d.h.maker, "70") == 0);
    CHECK(d.h.version == 1);
    CHECK(d.h.region == GC_REGION_USA);
    CHECK(gc_region_from_code(d.h.game_code[3]) == GC_REGION_USA);
    CHECK(std::strcmp(d.h.title, "Dragon Ball Z Budokai") == 0);
    CHECK(d.count == 7);
    char path[GC_DISC_PATH_MAX];
    CHECK(gc_disc_path(&d, 5, path, sizeof path) && std::strcmp(path, "DIR/SUB/c") == 0);
    CHECK(gc_disc_path(&d, 6, path, sizeof path) && std::strcmp(path, "z.bnr") == 0);
    CHECK(!gc_disc_path(&d, 5, path, 5)); // too small
    CHECK(d.e[6].parent == 0 && d.e[3].parent == 2 && d.e[5].parent == 4);
    CHECK(gc_disc_find(&d, "/dir/b.BIN") == 3);
    CHECK(gc_disc_find(&d, "DIR/SUB/c") == 5);
    CHECK(gc_disc_find(&d, "z.bnr") == 6);
    CHECK(gc_disc_find(&d, "b.bin") == -1);
    CHECK(gc_disc_find(&d, "a.txt/x") == -1);
    CHECK(gc_disc_find(&d, "/") == 0);
    char buf[8];
    CHECK(gc_disc_read(&d, 1, 2, buf, 3) && std::memcmp(buf, "cde", 3) == 0);
    CHECK(!gc_disc_read(&d, 1, 6, buf, 3)); // past the end of the file
    CHECK(!gc_disc_read(&d, 2, 0, buf, 1)); // directory
    CHECK(gc_disc_read(&d, 5, 0, buf, 0));  // empty file
    std::FILE* tmp = std::tmpfile();
    CHECK(tmp && gc_disc_copy(&d, 1, tmp, nullptr, nullptr, nullptr) == 1);
    if (tmp) {
        std::rewind(tmp);
        char back[9] = {};
        CHECK(std::fread(back, 1, 8, tmp) == 8 && std::strcmp(back, "abcdefgh") == 0);
        const volatile int cancel = 1;
        CHECK(gc_disc_copy(&d, 1, tmp, nullptr, nullptr, &cancel) == -1);
        std::fclose(tmp);
    }
    gc_disc_close(&d);

    // refused: no magic, bad root, file past the end, wrong parent, nested overflow, name out of the table, truncated image
    auto refused = [&](Bytes b, std::uint64_t size) {
        GcDisc x;
        const bool ok = gc_disc_open(&x, memRead, &b, size, err, sizeof err);
        gc_disc_close(&x);
        return !ok && err[0] != 0;
    };
    Bytes b = img; b[0x1C] = 0; CHECK(refused(b, b.size()));
    b = img; b[0x4000] = 0; CHECK(refused(b, b.size()));                     // root not a directory
    b = img; w32(b, 0x4000 + 8, 0x10000000); CHECK(refused(b, b.size()));    // root count huge
    b = img; w32(b, 0x4000 + 12 + 8, 0x10000); CHECK(refused(b, b.size()));  // a.txt past the image
    b = img; w32(b, 0x4000 + 48 + 4, 0); CHECK(refused(b, b.size()));        // SUB's parent wrong
    b = img; w32(b, 0x4000 + 48 + 8, 7); CHECK(refused(b, b.size()));        // SUB ends after DIR
    b = img; w32(b, 0x4000 + 12, 0x00FFFFFF); CHECK(refused(b, b.size()));   // name offset
    b = img; w32(b, 0x424, 0x8FF0); CHECK(refused(b, b.size()));             // FST past the end
    b = img; CHECK(refused(b, 0x8010));                                      // truncated image
    b = img; std::memcpy(b.data(), "gd7e70", 6); CHECK(refused(b, b.size())); // game id not A-Z0-9

    // mutations: every byte of the header and FST, every truncation: no crash, no out-of-bounds read (ASan)
    const std::uint32_t fstEnd = 0x4000 + 12 * 7 + 40;
    int opened = 0;
    for (std::uint32_t o = 0; o < fstEnd; ++o) {
        if (o >= 0x460 && o < 0x4000) continue;
        for (std::uint8_t v : {std::uint8_t(0), std::uint8_t(0xFF), std::uint8_t(0x01), std::uint8_t(0x80)}) {
            Bytes m = img;
            m[o] = v;
            GcDisc x;
            if (gc_disc_open(&x, memRead, &m, m.size(), nullptr, 0)) {
                ++opened;
                char p[64];
                for (std::uint32_t i = 0; i < x.count; ++i) {
                    gc_disc_path(&x, i, p, sizeof p);
                    char c[16];
                    gc_disc_read(&x, i, 0, c, sizeof c);
                }
                gc_disc_find(&x, "DIR/SUB/c");
            }
            gc_disc_close(&x);
        }
    }
    CHECK(opened > 0);
    for (std::uint64_t n = 0; n < 0x8023; n += 97) { // every size that cuts a file
        GcDisc x;
        if (gc_disc_open(&x, memRead, &img, n, nullptr, 0)) CHECK(false);
        gc_disc_close(&x);
    }
}

// ---- GX textures -------------------------------------------------------------

static const std::uint8_t* px(const std::vector<std::uint8_t>& rgba, std::uint32_t w, std::uint32_t x, std::uint32_t y) {
    return rgba.data() + (std::size_t(y) * w + x) * 4;
}
static bool is(const std::uint8_t* p, int r, int g, int b, int a) { return p[0] == r && p[1] == g && p[2] == b && p[3] == a; }

static void testGx() {
    CHECK(gc_tex_size(GC_TF_I4, 8, 8) == 32);
    CHECK(gc_tex_size(GC_TF_I4, 9, 1) == 64);   // padded to 16x8
    CHECK(gc_tex_size(GC_TF_C8, 56, 19) == 1120); // 56x20, real #ACT texture
    CHECK(gc_tex_size(GC_TF_RGBA8, 4, 4) == 64);
    CHECK(gc_tex_size(GC_TF_CMPR, 256, 256) == 32768);
    CHECK(gc_tex_size(7, 4, 4) == 0);
    CHECK(gc_tex_size(GC_TF_I8, 0, 4) == 0);
    CHECK(gc_tex_size(GC_TF_I8, 2048, 4) == 0);
    CHECK(std::strcmp(gc_tex_format_name(GC_TF_CMPR), "CMPR") == 0);

    std::vector<std::uint8_t> out(16 * 8 * 4);
    // I4: 16x8 = two 8x8 tiles; tile 0 pixel (1,0) = 0xF, tile 1 pixel (0,0) = 0x8
    Bytes s(64, 0);
    s[0] = 0x0F; s[32] = 0x80;
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_I4, 16, 8, nullptr, 0, 0, out.data()));
    CHECK(is(px(out, 16, 0, 0), 0, 0, 0, 255) && is(px(out, 16, 1, 0), 255, 255, 255, 255) && is(px(out, 16, 8, 0), 0x88, 0x88, 0x88, 255));
    CHECK(!gc_tex_decode(s.data(), 63, GC_TF_I4, 16, 8, nullptr, 0, 0, out.data())); // too short
    // I8 8x4: row 1 pixel 2 = byte 10
    s.assign(32, 0); s[10] = 0x40;
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_I8, 8, 4, nullptr, 0, 0, out.data()) && is(px(out, 8, 2, 1), 0x40, 0x40, 0x40, 255));
    // IA4 / IA8
    s.assign(32, 0); s[0] = 0x3C;
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_IA4, 8, 4, nullptr, 0, 0, out.data()) && is(px(out, 8, 0, 0), 0xCC, 0xCC, 0xCC, 0x33));
    s.assign(32, 0); s[2] = 0x80; s[3] = 0x10;
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_IA8, 4, 4, nullptr, 0, 0, out.data()) && is(px(out, 4, 1, 0), 0x10, 0x10, 0x10, 0x80));
    // RGB565 / RGB5A3 (both modes)
    s.assign(32, 0); w16(s, 0, 0xF800); w16(s, 2, 0x07E0);
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_RGB565, 4, 4, nullptr, 0, 0, out.data()));
    CHECK(is(px(out, 4, 0, 0), 255, 0, 0, 255) && is(px(out, 4, 1, 0), 0, 255, 0, 255));
    s.assign(32, 0); w16(s, 0, 0x801F); w16(s, 2, 0x4F00);
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_RGB5A3, 4, 4, nullptr, 0, 0, out.data()));
    CHECK(is(px(out, 4, 0, 0), 0, 0, 255, 255) && is(px(out, 4, 1, 0), 255, 0, 0, 0x92));
    // RGBA8: A,R pairs then G,B pairs
    s.assign(64, 0); s[2] = 0x11; s[3] = 0x22; s[34] = 0x33; s[35] = 0x44;
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_RGBA8, 4, 4, nullptr, 0, 0, out.data()) && is(px(out, 4, 1, 0), 0x22, 0x33, 0x44, 0x11));
    // C4 / C8 / C14X2 with each TLUT format
    Bytes pal(2 * 16384, 0);
    w16(pal, 2, 0x8000 | 0x7C00); // entry 1 RGB5A3 red opaque
    w16(pal, 2 * 300, 0xF800);    // entry 300 RGB565 red
    s.assign(32, 0); s[0] = 0x01;
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_C4, 8, 8, pal.data(), 16, GC_TL_RGB5A3, out.data()));
    CHECK(is(px(out, 8, 1, 0), 255, 0, 0, 255) && is(px(out, 8, 0, 0), 0, 0, 0, 0));
    s.assign(32, 0); s[0] = 1; s[1] = 200;
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_C8, 8, 4, pal.data(), 16, GC_TL_RGB5A3, out.data()));
    CHECK(is(px(out, 8, 0, 0), 255, 0, 0, 255) && is(px(out, 8, 1, 0), 0, 0, 0, 0)); // index past a 16-entry palette
    s.assign(32, 0); w16(s, 0, 0xC000 | 300);
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_C14X2, 4, 4, pal.data(), 16384, GC_TL_RGB565, out.data()) && is(px(out, 4, 0, 0), 255, 0, 0, 255));
    w16(pal, 2, 0x80FF);
    s.assign(32, 0); s[0] = 1;
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_C8, 8, 4, pal.data(), 256, GC_TL_IA8, out.data()) && is(px(out, 8, 0, 0), 255, 255, 255, 0x80));
    CHECK(!gc_tex_decode(s.data(), s.size(), GC_TF_C8, 8, 4, pal.data(), 256, 3, out.data())); // bad TLUT format
    // CMPR: sub-block 1 (top right) red/blue 4-colour; sub-block 2 (bottom left) 3-colour with transparency
    s.assign(32, 0);
    w16(s, 8, 0xF800); w16(s, 10, 0x001F); s[12] = 0x1B; // row 0: indices 0,1,2,3
    w16(s, 16, 0x001F); w16(s, 18, 0xF800); s[20] = 0xC0; // colour0 < colour1: index 3 transparent
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_CMPR, 8, 8, nullptr, 0, 0, out.data()));
    CHECK(is(px(out, 8, 4, 0), 255, 0, 0, 255) && is(px(out, 8, 5, 0), 0, 0, 255, 255));
    CHECK(is(px(out, 8, 6, 0), 159, 0, 95, 255) && is(px(out, 8, 7, 0), 95, 0, 159, 255));
    CHECK(is(px(out, 8, 0, 4), 0, 0, 0, 0) && is(px(out, 8, 1, 4), 0, 0, 255, 255));
    // non-multiple size: 5x3 RGB5A3 reads the padded 8x4 layout
    s.assign(gc_tex_size(GC_TF_RGB5A3, 5, 3), 0);
    w16(s, 32, 0xFFFF); // tile 1 pixel 0 = (4, 0)
    out.assign(5 * 3 * 4, 0);
    CHECK(gc_tex_decode(s.data(), s.size(), GC_TF_RGB5A3, 5, 3, nullptr, 0, 0, out.data()) && is(px(out, 5, 4, 0), 255, 255, 255, 255));
}

// ---- #ACT / .tpl / .bnr -------------------------------------------------------

static void actTex(Bytes& a, std::uint32_t h, std::uint32_t fmt, std::uint32_t w, std::uint32_t hh, std::uint32_t pix, std::uint32_t pixs,
                   std::uint32_t hasPal, std::uint32_t tl, std::uint32_t pal, std::uint32_t pals) {
    w32(a, h + 4, 0x60); w32(a, h + 8, fmt); w16(a, h + 0x10, w); w16(a, h + 0x12, hh);
    w32(a, h + 0x14, pix); w32(a, h + 0x18, pixs); w32(a, h + 0x1c, hasPal); w32(a, h + 0x20, tl); w32(a, h + 0x24, pal); w32(a, h + 0x28, pals);
}

static Bytes makeAct() {
    Bytes a(0x400, 0);
    std::memcpy(a.data(), "#ACT", 4);
    w32(a, 0x10, 3); w32(a, 0x14, 0x20);
    w32(a, 0x20, 0x30); w32(a, 0x24, 0); w32(a, 0x28, 0x60);
    actTex(a, 0x30, GC_TF_C8, 8, 4, 0x100, 32, 1, GC_TL_RGB5A3, 0x120, 0x20);
    actTex(a, 0x60, GC_TF_CMPR, 8, 8, 0x200, 0, 0, 0, 0, 0); // size 0: computed (Japanese "@" files)
    a[0x100] = 1;
    w16(a, 0x122, 0xFC00); // entry 1: red
    w16(a, 0x200, 0xFFFF); w16(a, 0x202, 0x0000);
    return a;
}

static void testAct() {
    Bytes a = makeAct();
    std::uint32_t n = 0;
    CHECK(gc_act_check(a.data(), a.size(), &n) && n == 3);
    GcTexInfo t;
    CHECK(gc_act_texture(a.data(), a.size(), 0, &t) && t.fmt == GC_TF_C8 && t.w == 8 && t.h == 4 && t.pal_entries == 16 && t.flags == 0x60);
    std::vector<std::uint8_t> rgba(8 * 8 * 4);
    CHECK(gc_tex_info_decode(a.data(), a.size(), &t, rgba.data()) && is(rgba.data(), 255, 0, 0, 255));
    CHECK(!gc_act_texture(a.data(), a.size(), 1, &t)); // empty slot
    CHECK(gc_act_texture(a.data(), a.size(), 2, &t) && t.fmt == GC_TF_CMPR && t.pix_size == 32 && !t.has_pal);
    CHECK(gc_tex_info_decode(a.data(), a.size(), &t, rgba.data()) && is(rgba.data(), 255, 255, 255, 255));
    CHECK(!gc_act_texture(a.data(), a.size(), 3, &t));
    Bytes b = a; w32(b, 0x38, 7); CHECK(!gc_act_check(b.data(), b.size(), &n));          // unknown format
    b = a; w32(b, 0x44, 0x3F0); CHECK(!gc_act_check(b.data(), b.size(), &n));            // pixels past the end
    b = a; w32(b, 0x48, 31); CHECK(!gc_act_check(b.data(), b.size(), &n));               // fewer bytes than the level
    b = a; w32(b, 0x4c, 0); CHECK(!gc_act_check(b.data(), b.size(), &n));                // C8 without palette
    b = a; w32(b, 0x54, 0x3FE); CHECK(!gc_act_check(b.data(), b.size(), &n));            // palette past the end
    b = a; w32(b, 0x10, 0x100000); CHECK(!gc_act_check(b.data(), b.size(), &n));         // count
    b = a; w16(b, 0x40, 0); CHECK(!gc_act_check(b.data(), b.size(), &n));               // width 0
    CHECK(!gc_act_check(a.data(), 0x2b, &n));
    for (std::size_t o = 0; o < 0x90; ++o)
        for (std::uint8_t v : {std::uint8_t(0), std::uint8_t(0xFF), std::uint8_t(0x7F)}) {
            Bytes m = a;
            m[o] = v;
            std::uint32_t c;
            if (gc_act_check(m.data(), m.size(), &c))
                for (std::uint32_t i = 0; i < c; ++i)
                    if (gc_act_texture(m.data(), m.size(), i, &t)) {
                        std::vector<std::uint8_t> r(std::size_t(t.w) * t.h * 4);
                        CHECK(gc_tex_info_decode(m.data(), m.size(), &t, r.data()));
                    }
        }
    for (std::size_t s = 0; s < a.size(); ++s) {
        std::uint32_t c;
        Bytes m(a.begin(), a.begin() + std::ptrdiff_t(s));
        if (gc_act_check(m.data(), m.size(), &c))
            for (std::uint32_t i = 0; i < c; ++i)
                if (gc_act_texture(m.data(), m.size(), i, &t)) {
                    std::vector<std::uint8_t> r(std::size_t(t.w) * t.h * 4);
                    CHECK(gc_tex_info_decode(m.data(), m.size(), &t, r.data()));
                }
    }
}

static void testTpl() {
    Bytes a(0x200, 0);
    w32(a, 0, 0x0020AF30); w32(a, 4, 2); w32(a, 8, 0x0C);
    w32(a, 0x0C, 0x20); w32(a, 0x10, 0); w32(a, 0x14, 0x50); w32(a, 0x18, 0x80);
    w16(a, 0x20, 4); w16(a, 0x22, 4); w32(a, 0x24, GC_TF_RGBA8); w32(a, 0x28, 0x100);
    w16(a, 0x50, 4); w16(a, 0x52, 8); w32(a, 0x54, GC_TF_C4); w32(a, 0x58, 0x140);
    w16(a, 0x80, 16); w32(a, 0x84, GC_TL_RGB565); w32(a, 0x88, 0x180);
    a[0x100] = 0xFF; a[0x101] = 0x10; a[0x120] = 0x20; a[0x121] = 0x30;
    a[0x140] = 0x02; w16(a, 0x184, 0x001F);
    std::uint32_t n = 0;
    CHECK(gc_tpl_check(a.data(), a.size(), &n) && n == 2);
    GcTexInfo t;
    std::vector<std::uint8_t> rgba(8 * 4 * 4);
    CHECK(gc_tpl_texture(a.data(), a.size(), 0, &t) && t.fmt == GC_TF_RGBA8 && t.w == 4 && t.h == 4);
    CHECK(gc_tex_info_decode(a.data(), a.size(), &t, rgba.data()) && is(rgba.data(), 0x10, 0x20, 0x30, 0xFF));
    CHECK(gc_tpl_texture(a.data(), a.size(), 1, &t) && t.fmt == GC_TF_C4 && t.w == 8 && t.h == 4 && t.pal_entries == 16);
    CHECK(gc_tex_info_decode(a.data(), a.size(), &t, rgba.data()) && is(px(rgba, 8, 1, 0), 0, 0, 255, 255));
    Bytes b = a; w32(b, 0x88, 0x1F8); CHECK(!gc_tpl_check(b.data(), b.size(), &n));
    b = a; w32(b, 4, 0x7FFFFFFF); CHECK(!gc_tpl_check(b.data(), b.size(), &n));
    b = a; w32(b, 0x14, 0x1F0); CHECK(!gc_tpl_check(b.data(), b.size(), &n));
    for (std::size_t o = 0; o < 0x90; ++o) {
        Bytes m = a;
        m[o] ^= 0xFF;
        std::uint32_t c;
        if (gc_tpl_check(m.data(), m.size(), &c))
            for (std::uint32_t i = 0; i < c; ++i)
                if (gc_tpl_texture(m.data(), m.size(), i, &t)) {
                    std::vector<std::uint8_t> r(std::size_t(t.w) * t.h * 4);
                    CHECK(gc_tex_info_decode(m.data(), m.size(), &t, r.data()));
                }
    }
}

static void testBnr() {
    Bytes a(0x1960, 0);
    std::memcpy(a.data(), "BNR1", 4);
    w16(a, 0x20, 0xFC00);
    wstr(a, 0x1820, "DBZ Budokai");
    wstr(a, 0x1840, "Atari");
    std::memset(a.data() + 0x18E0, 'x', 0x80); // description without a NUL: cut at 0x80
    GcBanner b;
    CHECK(gc_bnr_read(a.data(), a.size(), &b) && b.version == 1 && b.languages == 1);
    CHECK(std::strcmp(b.text[0].short_name, "DBZ Budokai") == 0 && std::strcmp(b.text[0].short_maker, "Atari") == 0);
    CHECK(std::strlen(b.text[0].description) == 0x80);
    std::vector<std::uint8_t> rgba(GC_BNR_W * GC_BNR_H * 4);
    CHECK(gc_bnr_picture(a.data(), a.size(), rgba.data()) && is(rgba.data(), 255, 0, 0, 255));
    CHECK(!gc_bnr_read(a.data(), a.size() - 1, &b));
    std::memcpy(a.data(), "BNR2", 4);
    CHECK(!gc_bnr_read(a.data(), a.size(), &b)); // BNR2 needs 6 languages
    a.resize(0x1FA0, 0);
    CHECK(gc_bnr_read(a.data(), a.size(), &b) && b.languages == 6);
}

// ---- #ACO / #ACG / #ACB -------------------------------------------------------

static Bytes makeAco() {
    Bytes a(0x400, 0);
    std::memcpy(a.data(), "#ACO", 4);
    w32(a, 0x10, 2); w32(a, 0x14, 0x30); w32(a, 0x18, 2); w32(a, 0x1c, 0x70); w32(a, 0x20, 2); w32(a, 0x24, 0x80);
    w32(a, 0x30, 0); w32(a, 0x34, 0x3F0); w32(a, 0x50, 1);
    w32(a, 0x70, 0xC0); w32(a, 0x74, 0x200);
    wstr(a, 0x80, "XGOK_BODY"); wstr(a, 0xA0, "GOK_WAIST");
    std::memcpy(a.data() + 0xC0, "#ACG", 4);
    w32(a, 0xC0 + 0x10, 1); w32(a, 0xC0 + 0x14, 0x40); w32(a, 0xC0 + 0x18, 1); w32(a, 0xC0 + 0x1c, 0x20);
    wstr(a, 0xC0 + 0x20, "GOK_L01_LHAND");
    std::memcpy(a.data() + 0x200, "#ACG", 4);
    return a;
}

static void testAco() {
    Bytes a = makeAco();
    GcAco m;
    CHECK(gc_aco_read(a.data(), a.size(), &m) && m.bones == 2 && m.parts == 2 && m.names == 2);
    char name[33];
    CHECK(gc_aco_name(a.data(), a.size(), &m, 1, name) && std::strcmp(name, "GOK_WAIST") == 0);
    CHECK(!gc_aco_name(a.data(), a.size(), &m, 2, name));
    std::uint32_t bone[8];
    CHECK(gc_aco_bone(a.data(), a.size(), &m, 1, bone) && bone[0] == 1);
    CHECK(gc_aco_part_size(a.size(), &m, 0) == 0x140 && gc_aco_part_size(a.size(), &m, 1) == 0x200);
    GcAcg g;
    const std::uint32_t ps = gc_aco_part_size(a.size(), &m, 0);
    CHECK(gc_acg_read(a.data() + m.part[0], ps, &g) && g.count == 1 && g.kind == 1);
    CHECK(gc_acg_name(a.data() + m.part[0], ps, &g, 0, name) && std::strcmp(name, "GOK_L01_LHAND") == 0);
    Bytes b = a; w32(b, 0x74, 0x3FC); CHECK(!gc_aco_read(b.data(), b.size(), &m));
    b = a; b[0x200] = 'X'; CHECK(!gc_aco_read(b.data(), b.size(), &m)); // part without #ACG
    b = a; w32(b, 0x20, 0x100); CHECK(!gc_aco_read(b.data(), b.size(), &m));
    b = a; w32(b, 0x18, 0xFFFFFFFF); CHECK(!gc_aco_read(b.data(), b.size(), &m));
    for (std::size_t o = 0; o < 0x120; ++o) {
        Bytes x = a;
        x[o] ^= 0xA5;
        if (gc_aco_read(x.data(), x.size(), &m)) {
            for (std::uint32_t i = 0; i < m.names; ++i) gc_aco_name(x.data(), x.size(), &m, i, name);
            for (std::uint32_t i = 0; i < m.bones; ++i) gc_aco_bone(x.data(), x.size(), &m, i, bone);
            for (std::uint32_t i = 0; i < m.parts; ++i) {
                const std::uint32_t s = gc_aco_part_size(x.size(), &m, i);
                if (s && gc_acg_read(x.data() + m.part[i], s, &g))
                    for (std::uint32_t k = 0; k < g.count; ++k) gc_acg_name(x.data() + m.part[i], s, &g, k, name);
            }
        }
    }

    Bytes c(0x100, 0);
    std::memcpy(c.data(), "#AMB", 4);
    w32(c, 0x10, 2); w32(c, 0x14, 0x20);
    w32(c, 0x20, 0x40); w32(c, 0x24, 0x10); w32(c, 0x28, 1); w32(c, 0x2c, 0);
    w32(c, 0x30, 0x50); w32(c, 0x34, 0xB0); w32(c, 0x38, 2); w32(c, 0x3c, 1);
    GcAcbFile f[4];
    CHECK(gc_acb_read(c.data(), c.size(), f, 4) == 2 && f[1].offset == 0x50 && f[1].size == 0xB0 && f[1].kind == 2);
    CHECK(gc_acb_read(c.data(), c.size(), nullptr, 0) == 2);
    Bytes d = c; w32(d, 0x34, 0xB1); CHECK(gc_acb_read(d.data(), d.size(), f, 4) == 0);
    d = c; w32(d, 0x10, 0x10000); CHECK(gc_acb_read(d.data(), d.size(), f, 4) == 0);

    // identification
    int magic = 0;
    CHECK(gc_identify("a/b.act", reinterpret_cast<const std::uint8_t*>("#ACT"), 4, 4, &magic) == GC_KIND_ACT && magic);
    CHECK(gc_identify("x.acb", c.data(), 16, c.size(), &magic) == GC_KIND_ACB && magic);
    CHECK(gc_identify("x.acm", reinterpret_cast<const std::uint8_t*>("#ACM"), 4, 4, &magic) == GC_KIND_GAME_OTHER);
    CHECK(gc_identify("A.SDIR", reinterpret_cast<const std::uint8_t*>("\0\0\0\0"), 4, 4, &magic) == GC_KIND_MUSYX && !magic);
    CHECK(gc_identify("A.hd", reinterpret_cast<const std::uint8_t*>("IECSsreV"), 8, 8, &magic) == GC_KIND_SCEI_SOUND && magic);
    Bytes adx(0x30, 0);
    adx[0] = 0x80; w16(adx, 2, 0x20); std::memcpy(adx.data() + 0x1E, "(c)CRI", 6);
    CHECK(gc_identify("v.bin", adx.data(), adx.size(), 0x1000, &magic) == GC_KIND_ADX && magic);
    w16(adx, 2, 0x7FC); // mark beyond the bytes read: only the name says ADX
    CHECK(gc_identify("v.adx", adx.data(), adx.size(), 0x1000, &magic) == GC_KIND_ADX && !magic);
    CHECK(gc_identify("v.bin", adx.data(), adx.size(), 0x1000, &magic) == GC_KIND_UNKNOWN);
    CHECK(gc_identify("noext", nullptr, 0, 0, &magic) == GC_KIND_UNKNOWN);
}

// ---- real discs ----------------------------------------------------------------

struct RealCounts {
    std::uint32_t files = 0, act = 0, actBad = 0, textures = 0, texBad = 0, tpl = 0, tplTex = 0, aco = 0, acoBad = 0, acg = 0, acgBad = 0, acb = 0,
                  acbBad = 0, adx = 0, adxByName = 0, musyx = 0, unknown = 0;
};

static bool realDisc(const char* path, const char* expectId, std::uint8_t expectRegion, const char* expectTitle) {
    std::FILE* f = std::fopen(path, "rb");
    CHECK(f != nullptr);
    if (!f) return false;
#if defined(_WIN32)
    _fseeki64(f, 0, SEEK_END);
    const std::uint64_t size = std::uint64_t(_ftelli64(f));
#else
    fseeko(f, 0, SEEK_END);
    const std::uint64_t size = std::uint64_t(ftello(f));
#endif
    GcDisc d;
    char err[160] = {};
    const bool ok = gc_disc_open(&d, gc_stdio_read, f, size, err, sizeof err);
    CHECK(ok);
    if (!ok) {
        std::printf("  %s: %s\n", path, err);
        std::fclose(f);
        return false;
    }
    CHECK(std::strcmp(d.h.game_id, expectId) == 0);
    CHECK(d.h.region == expectRegion);
    CHECK(std::strcmp(d.h.title, expectTitle) == 0);
    RealCounts c;
    std::vector<std::uint8_t> buf, rgba;
    char p[GC_DISC_PATH_MAX];
    for (std::uint32_t i = 1; i < d.count; ++i) {
        if (d.e[i].is_dir) continue;
        ++c.files;
        CHECK(gc_disc_path(&d, i, p, sizeof p));
        CHECK(gc_disc_find(&d, p) == i);
        std::uint8_t head[64] = {};
        const std::size_t hn = d.e[i].b < sizeof head ? d.e[i].b : sizeof head;
        CHECK(gc_disc_read(&d, i, 0, head, hn));
        int magic = 0;
        const GcKind k = gc_identify(p, head, hn, d.e[i].b, &magic);
        if (k == GC_KIND_ADX) { ++c.adx; c.adxByName += !magic; }
        if (k == GC_KIND_MUSYX) ++c.musyx;
        if (k == GC_KIND_UNKNOWN) ++c.unknown;
        if (k != GC_KIND_ACT && k != GC_KIND_TPL && k != GC_KIND_ACO && k != GC_KIND_ACB && k != GC_KIND_BNR) continue;
        buf.resize(d.e[i].b);
        CHECK(gc_disc_read(&d, i, 0, buf.data(), buf.size()));
        std::uint32_t n = 0;
        if (k == GC_KIND_ACT || k == GC_KIND_TPL) {
            const bool act = k == GC_KIND_ACT;
            const bool valid = act ? gc_act_check(buf.data(), buf.size(), &n) : gc_tpl_check(buf.data(), buf.size(), &n);
            act ? ++c.act : ++c.tpl;
            if (!valid) { ++c.actBad; std::printf("  bad texture file %s\n", p); continue; }
            for (std::uint32_t t = 0; t < n; ++t) {
                GcTexInfo ti;
                if (!(act ? gc_act_texture(buf.data(), buf.size(), t, &ti) : gc_tpl_texture(buf.data(), buf.size(), t, &ti))) continue;
                rgba.resize(std::size_t(ti.w) * ti.h * 4);
                if (gc_tex_info_decode(buf.data(), buf.size(), &ti, rgba.data())) act ? ++c.textures : ++c.tplTex;
                else ++c.texBad;
            }
        } else if (k == GC_KIND_ACO) {
            ++c.aco;
            GcAco m;
            if (!gc_aco_read(buf.data(), buf.size(), &m)) { ++c.acoBad; std::printf("  bad model %s\n", p); continue; }
            for (std::uint32_t t = 0; t < m.parts; ++t) {
                const std::uint32_t s = gc_aco_part_size(buf.size(), &m, t);
                GcAcg g;
                if (!m.part[t]) continue;
                if (gc_acg_read(buf.data() + m.part[t], s, &g)) ++c.acg;
                else ++c.acgBad;
            }
        } else if (k == GC_KIND_ACB) {
            ++c.acb;
            if (!gc_acb_read(buf.data(), buf.size(), nullptr, 0)) { ++c.acbBad; std::printf("  bad bundle %s\n", p); }
        } else if (k == GC_KIND_BNR) {
            GcBanner b;
            CHECK(gc_bnr_read(buf.data(), buf.size(), &b));
            rgba.resize(GC_BNR_W * GC_BNR_H * 4);
            CHECK(gc_bnr_picture(buf.data(), buf.size(), rgba.data()));
            std::printf("  banner: %s / %s\n", b.text[0].name, b.text[0].maker);
        }
    }
    std::printf("  %s: %u entries, %u files; #ACT %u (bad %u), textures %u (bad %u); .tpl %u (%u textures); #ACO %u (bad %u), "
                "#ACG %u (bad %u); #ACB %u (bad %u); ADX %u (by name %u); MusyX %u; unknown %u\n",
                d.h.game_id, d.count, c.files, c.act, c.actBad, c.textures, c.texBad, c.tpl, c.tplTex, c.aco, c.acoBad, c.acg, c.acgBad, c.acb,
                c.acbBad, c.adx, c.adxByName, c.musyx, c.unknown);
    CHECK(c.actBad == 0 && c.texBad == 0 && c.acoBad == 0 && c.acgBad == 0 && c.acbBad == 0);
    CHECK(c.act > 1000 && c.textures > 4000 && c.aco > 400 && c.acb > 100 && c.adx > 1500);
    if (std::strcmp(expectId, "GD7E70") == 0) {
        CHECK(d.count == 5512 && c.files == 5272);
        CHECK(c.act == 1073 && c.textures == 4955 && c.aco == 505 && c.acb == 156 && c.musyx == 784);
        CHECK(c.adx == 1544); // 1 543 .adx and other/ADX/OPT_TV.adf (an ADX too)
    } else {
        CHECK(d.count == 5527 && c.files == 5320);
        CHECK(c.act == 1109 && c.textures == 5525 && c.aco == 505 && c.acb == 158 && c.musyx == 744 && c.adx == 1544);
    }
    gc_disc_close(&d);
    std::fclose(f);
    return true;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--real") == 0) {
        const char* us = std::getenv("GC_TEST_ISO_GD7E70");
        const char* jp = std::getenv("GC_TEST_ISO_GZBJB2");
        if ((!us || !*us) && (!jp || !*jp)) {
            std::fprintf(stderr, "  SKIP: GC_TEST_ISO_GD7E70 / GC_TEST_ISO_GZBJB2 not set\n");
            return 77;
        }
        if (us && *us) realDisc(us, "GD7E70", GC_REGION_USA, "Dragon Ball Z Budokai");
        if (jp && *jp) realDisc(jp, "GZBJB2", GC_REGION_JAPAN, "DRAGON BALL Z");
    } else {
        testDisc();
        testGx();
        testAct();
        testTpl();
        testBnr();
        testAco();
    }
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
