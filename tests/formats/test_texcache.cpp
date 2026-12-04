// FR : Tests du cache de textures des packs (ISSUE-120) : préchargement, budget mémoire, demande, niveaux réduits.
//
// Texture cache of the packs (ISSUE-120): smaller levels (alpha-weighted),
// preload of a whole pack, memory budget (preload stops, on-demand loads
// evict the least recently used), a texture asked before it is ready, an
// unreadable entry, many threads asking at once.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "formats/ps2_inflate.h"
#include "formats/ps2_png.h"
#include "graphics/ps2_texcache.hpp"
#include "graphics/ps2_texpack.h"

using ps2gpu::TexCache;

static int checks, failures;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// a .zip with stored entries
static void put16(FILE* f, unsigned v) { std::fputc(static_cast<int>(v & 255), f); std::fputc(static_cast<int>(v >> 8 & 255), f); }
static void put32(FILE* f, uint32_t v) { put16(f, v & 0xffffu); put16(f, v >> 16); }
static void write_zip(const char* path, const std::vector<std::string>& names, const std::vector<std::vector<uint8_t>>& data) {
    FILE* f = std::fopen(path, "wb");
    std::vector<long> off;
    for (size_t i = 0; i < names.size(); ++i) {
        off.push_back(std::ftell(f));
        uint32_t crc = ps2_crc32(0, data[i].data(), data[i].size());
        put32(f, 0x04034b50u); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, crc); put32(f, static_cast<uint32_t>(data[i].size())); put32(f, static_cast<uint32_t>(data[i].size()));
        put16(f, static_cast<unsigned>(names[i].size())); put16(f, 0);
        std::fwrite(names[i].data(), 1, names[i].size(), f);
        std::fwrite(data[i].data(), 1, data[i].size(), f);
    }
    long cd = std::ftell(f);
    for (size_t i = 0; i < names.size(); ++i) {
        uint32_t crc = ps2_crc32(0, data[i].data(), data[i].size());
        put32(f, 0x02014b50u); put16(f, 20); put16(f, 20); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0);
        put32(f, crc); put32(f, static_cast<uint32_t>(data[i].size())); put32(f, static_cast<uint32_t>(data[i].size()));
        put16(f, static_cast<unsigned>(names[i].size())); put16(f, 0); put16(f, 0); put16(f, 0); put16(f, 0); put32(f, 0);
        put32(f, static_cast<uint32_t>(off[i]));
        std::fwrite(names[i].data(), 1, names[i].size(), f);
    }
    long end = std::ftell(f);
    put32(f, 0x06054b50u); put16(f, 0); put16(f, 0); put16(f, static_cast<unsigned>(names.size())); put16(f, static_cast<unsigned>(names.size()));
    put32(f, static_cast<uint32_t>(end - cd)); put32(f, static_cast<uint32_t>(cd)); put16(f, 0);
    std::fclose(f);
}

static void mips() {
    // 4 x 2: levels 2 x 1 and 1 x 1
    uint8_t src[4 * 2 * 4] = {
        // row 0: red opaque, transparent green, blue opaque, white opaque
        255, 0, 0, 0x80, 0, 255, 0, 0, 0, 0, 255, 0x80, 255, 255, 255, 0x80,
        // row 1: red opaque, red opaque, black opaque, transparent black
        255, 0, 0, 0x80, 255, 0, 0, 0x80, 0, 0, 0, 0x80, 0, 0, 0, 0};
    auto* px = static_cast<uint8_t*>(std::malloc(sizeof src));
    std::memcpy(px, src, sizeof src);
    uint32_t levels = 9;
    px = ps2gpu::mip_chain(px, 4, 2, &levels);
    CHECK(px != nullptr && levels == 2);
    CHECK(ps2gpu::mip_texels(4, 2, 2) == 8 + 2 + 1);
    if (!px) return;
    CHECK(std::memcmp(px, src, sizeof src) == 0); // level 0 kept
    const uint8_t* l1 = px + 8 * 4;
    // left block: 3 opaque reds + a transparent green: red, alpha 3/4 (the
    // green does not tint it: alpha-weighted)
    CHECK(l1[0] == 255 && l1[1] == 0 && l1[2] == 0 && l1[3] == 0x60);
    // right block: blue, white, black opaque + transparent black: mean of the 3
    CHECK(l1[4] == 85 && l1[5] == 85 && l1[6] == 170 && l1[7] == 0x60);
    const uint8_t* l2 = l1 + 2 * 4;
    CHECK(l2[0] == 170 && l2[1] == 43 && l2[2] == 85 && l2[3] == 0x60);
    std::free(px);
    // a fully transparent block keeps its plain mean colour
    uint8_t* t = static_cast<uint8_t*>(std::calloc(2 * 1 * 4, 1));
    t[0] = 200;
    t[4] = 100;
    t = ps2gpu::mip_chain(t, 2, 1, &levels);
    CHECK(t && levels == 1 && t[8] == 150 && t[11] == 0);
    std::free(t);
    // 1 x 1: nothing to add
    t = static_cast<uint8_t*>(std::calloc(4, 1));
    t = ps2gpu::mip_chain(t, 1, 1, &levels);
    CHECK(t && levels == 0);
    std::free(t);
}

// a pack of n textures 64 x 32 (16 KiB with levels: 64x32+32x16+16x8+8x4+4x2+2x1+1x1 = 2731 texels),
// texture i has the colour (i, 2i, 3i), plus a damaged entry
static const char* kZip = "texcache_test.zip";
static constexpr uint32_t kW = 64, kH = 32;
static uint64_t name_of(uint32_t i) { return 0x1000000000000000ull + i; }
static const uint64_t kBad = 0x2000000000000000ull;

static Ps2TexPack* make_pack(uint32_t n) {
    std::vector<std::string> names;
    std::vector<std::vector<uint8_t>> data;
    std::vector<uint8_t> rgba(size_t{kW} * kH * 4);
    for (uint32_t i = 0; i < n; ++i) {
        for (size_t k = 0; k < size_t{kW} * kH; ++k) {
            rgba[k * 4] = static_cast<uint8_t>(i);
            rgba[k * 4 + 1] = static_cast<uint8_t>(2 * i);
            rgba[k * 4 + 2] = static_cast<uint8_t>(3 * i);
            rgba[k * 4 + 3] = 255;
        }
        size_t sz = 0;
        uint8_t* png = ps2_png_write(rgba.data(), kW, kH, &sz);
        char nm[64];
        std::snprintf(nm, sizeof nm, "t/%016llx.png", static_cast<unsigned long long>(name_of(i)));
        names.push_back(nm);
        data.emplace_back(png, png + sz);
        std::free(png);
    }
    char nm[64];
    std::snprintf(nm, sizeof nm, "t/%016llx.png", static_cast<unsigned long long>(kBad));
    names.push_back(nm);
    data.push_back({0x89, 'P', 'N', 'G', 1, 2, 3});
    write_zip(kZip, names, data);
    char err[256];
    return ps2_texpack_open(kZip, err, sizeof err);
}

static const size_t kTexBytes = ps2gpu::mip_texels(kW, kH, 6) * 4u;

static void preload_all() {
    Ps2TexPack* pack = make_pack(8);
    CHECK(pack != nullptr && ps2_texpack_count(pack) == 9);
    if (!pack) return;
    {
        TexCache c(pack, size_t{64} << 20, 3, true);
        c.wait();
        TexCache::Stats s = c.stats();
        CHECK(s.preloaded == 8 && s.failed == 1 && s.on_demand == 0 && s.preload_left == 0 && !s.preload_full);
        CHECK(s.bytes == 8 * kTexBytes);
        std::shared_ptr<const TexCache::Tex> t;
        CHECK(c.get(name_of(5), &t) == TexCache::READY);
        CHECK(t && t->w == kW && t->h == kH && t->levels == 6);
        // colour 5, 10, 15; alpha 255 -> 0x80 (GS scale); last level the same
        CHECK(t && t->px[0] == 5 && t->px[1] == 10 && t->px[2] == 15 && t->px[3] == 0x80);
        size_t last = (ps2gpu::mip_texels(kW, kH, 6) - 1) * 4;
        CHECK(t && t->px[last] == 5 && t->px[last + 3] == 0x80);
        CHECK(c.get(kBad, &t) == TexCache::NONE);
        CHECK(c.stats().waits == 0);
    }
    ps2_texpack_close(pack);
}

static void budget_and_demand() {
    Ps2TexPack* pack = make_pack(8);
    if (!pack) { CHECK(false); return; }
    {
        // room for 3 textures: the preload stops there (one worker: in order)
        TexCache c(pack, 3 * kTexBytes, 1, true);
        c.wait();
        TexCache::Stats s = c.stats();
        CHECK(s.preload_full && s.preloaded == 3 && s.bytes == 3 * kTexBytes);
        // the first 3 names in order are ready; the 8th is not: asked, then ready
        std::shared_ptr<const TexCache::Tex> t;
        CHECK(c.get(name_of(0), &t) == TexCache::READY);
        uint64_t g = c.ready_gen();
        CHECK(c.get(name_of(7), &t) == TexCache::PENDING);
        c.wait();
        CHECK(c.ready_gen() != g);
        CHECK(c.get(name_of(7), &t) == TexCache::READY && t && t->px[0] == 7);
        s = c.stats();
        // one evicted to make room, not texture 0 (drawn just before)
        CHECK(s.on_demand == 1 && s.evicted == 1 && s.waits == 1 && s.bytes == 3 * kTexBytes);
        CHECK(c.get(name_of(0), &t) == TexCache::READY);
        // a texture held by the caller stays valid after its eviction
        std::shared_ptr<const TexCache::Tex> held;
        CHECK(c.get(name_of(0), &held) == TexCache::READY);
        for (uint32_t i = 1; i < 7; ++i) {
            while (c.get(name_of(i), &t) == TexCache::PENDING) c.wait();
        }
        CHECK(held && held->px[0] == 0 && held->w == kW);
        CHECK(c.stats().bytes <= 3 * kTexBytes);
    }
    {
        // no preload: everything on demand; many threads asking at once
        TexCache c(pack, size_t{64} << 20, 4, false);
        std::vector<std::thread> th;
        std::atomic<int> wrong{0};
        for (int k = 0; k < 6; ++k)
            th.emplace_back([&c, &wrong, k] {
                for (int r = 0; r < 200; ++r) {
                    uint32_t i = static_cast<uint32_t>((r + k) % 8);
                    std::shared_ptr<const TexCache::Tex> t;
                    TexCache::State st = c.get(name_of(i), &t);
                    if (st == TexCache::NONE || (st == TexCache::READY && (!t || t->px[0] != i))) ++wrong;
                }
            });
        for (auto& x : th) x.join();
        c.wait();
        TexCache::Stats s = c.stats();
        CHECK(wrong.load() == 0);
        CHECK(s.preloaded == 0 && s.on_demand == 8 && s.preload_total == 0);
    }
    ps2_texpack_close(pack);
    std::remove(kZip);
}

int main() {
    mips();
    preload_all();
    budget_and_demand();
    CHECK(TexCache::auto_budget() >= (size_t{256} << 20));
    CHECK(TexCache::auto_workers() >= 1 && TexCache::auto_workers() <= 4);
    std::printf("texcache: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
