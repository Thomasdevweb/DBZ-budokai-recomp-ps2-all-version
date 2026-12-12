// FR : Tests du cache de textures des packs (ISSUE-120) : préchargement, budget mémoire, demande, niveaux réduits.
//
// Texture cache of the packs (ISSUE-120): smaller levels (alpha-weighted),
// preload of a whole pack, memory budget (preload stops, on-demand loads
// evict the least recently used), a texture asked before it is ready, an
// unreadable entry, many threads asking at once.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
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

// DEC-132: usage list file: written and read back in order; merge keeps
// the old order, adds new names after it, updates sizes, stays bounded;
// any damage makes the whole file ignored
static void write_text(const char* path, const char* t) {
    FILE* f = std::fopen(path, "wb");
    std::fputs(t, f);
    std::fclose(f);
}

static void usage_file() {
    using ps2gpu::TexUsage;
    const char* path = "texcache_usage.txt";
    std::vector<TexUsage> l = {{0x00000000000000abull, 100}, {0xffffffffffffffffull, 0}, {0x1234567890abcdefull, 5000000000ull}};
    CHECK(ps2gpu::texusage_write(path, l));
    std::vector<TexUsage> r;
    CHECK(ps2gpu::texusage_read(path, 10, &r));
    CHECK(r.size() == 3 && r[0].name == 0xab && r[0].bytes == 100 && r[1].name == ~0ull && r[1].bytes == 0 && r[2].name == 0x1234567890abcdefull &&
          r[2].bytes == 5000000000ull);
    CHECK(!ps2gpu::texusage_read(path, 2, &r) && r.empty()); // more entries than allowed: ignored
    std::FILE* tf = std::fopen("texcache_usage.txt.tmp", "rb");
    CHECK(tf == nullptr); // no temporary file left
    if (tf) std::fclose(tf);
    // merge
    std::vector<TexUsage> now = {{0x5, 7}, {0xab, 300}, {0x6, 0}};
    std::vector<TexUsage> m = ps2gpu::texusage_merge(l, now, 10);
    CHECK(m.size() == 5 && m[0].name == 0xab && m[0].bytes == 300 && m[1].name == ~0ull && m[2].name == 0x1234567890abcdefull && m[3].name == 0x5 &&
          m[4].name == 0x6);
    m = ps2gpu::texusage_merge(l, now, 4);
    CHECK(m.size() == 4 && m[3].name == 0x5);
    std::vector<TexUsage> keep = ps2gpu::texusage_merge(l, {{0xab, 0}}, 10);
    CHECK(keep.size() == 3 && keep[0].bytes == 100); // unknown size: the old one kept
    // damaged files
    const char* bad[] = {
        "",                                                          // no header
        "ps2-texture-usage 2\n00000000000000ab 1\n",                // another version
        "ps2-texture-usage 1\n00000000000000aB 1\n",                // upper case
        "ps2-texture-usage 1\n00000000000000ab 1",                   // no end of line
        "ps2-texture-usage 1\n00000000000000ab\n",                  // no size
        "ps2-texture-usage 1\n000000000000ab 1\n",                  // short name
        "ps2-texture-usage 1\n00000000000000ab 1\n00000000000000ab 2\n", // twice
        "ps2-texture-usage 1\n00000000000000ab 12345678901234567890\n",  // size too long
        "ps2-texture-usage 1\r\n00000000000000ab 1\r\n",          // other line ends
    };
    for (const char* b : bad) {
        write_text(path, b);
        r.push_back({1, 1});
        CHECK(!ps2gpu::texusage_read(path, 10, &r) && r.empty());
    }
    write_text(path, "ps2-texture-usage 1\n");
    CHECK(ps2gpu::texusage_read(path, 10, &r) && r.empty()); // empty list: valid
    std::remove(path);
    CHECK(!ps2gpu::texusage_read(path, 10, &r) && r.empty()); // missing
    CHECK(!ps2gpu::texusage_read(nullptr, 10, &r));
    // budget: the list and half more plus 512 MiB, at least 1 GiB, at most RAM/4
    CHECK(ps2gpu::texusage_budget(0) == std::min<size_t>(size_t{1} << 30, TexCache::auto_budget()));
    CHECK(ps2gpu::texusage_budget(uint64_t{2} << 30) == std::min<size_t>((size_t{3} << 30) + (size_t{512} << 20), TexCache::auto_budget()));
}

// DEC-132: preload order from a usage list, eviction keeps listed ones
// over other preloaded ones, usage() order, extra workers
static void usage_order() {
    Ps2TexPack* pack = make_pack(8);
    if (!pack) { CHECK(false); return; }
    {
        // list 7, 5, an unknown name, 7 again; room for 3; one worker, no extra
        std::vector<uint64_t> first = {name_of(7), name_of(5), 0x3333333333333333ull, name_of(7)};
        TexCache c(pack, 3 * kTexBytes, 1, true, &first, 0);
        c.wait();
        TexCache::Stats s = c.stats();
        CHECK(s.preloaded == 3 && s.preload_full && s.preload_total == 9); // 8 + the damaged entry, the unknown name not counted
        std::shared_ptr<const TexCache::Tex> t;
        // texture 3 asked: room made by dropping 0 (preloaded, not listed), not 7 or 5
        CHECK(c.get(name_of(3), &t) == TexCache::PENDING);
        c.wait();
        CHECK(c.get(name_of(3), &t) == TexCache::READY && t && t->px[0] == 3);
        CHECK(c.get(name_of(7), &t) == TexCache::READY && t && t->px[0] == 7);
        CHECK(c.get(name_of(5), &t) == TexCache::READY);
        CHECK(c.get(name_of(0), &t) == TexCache::PENDING);
        CHECK(c.get(kBad, &t) != TexCache::READY);
        c.wait();
        std::vector<ps2gpu::TexUsage> u = c.usage();
        // first requests in order, sizes known, the unreadable one left out
        CHECK(u.size() == 4 && u[0].name == name_of(3) && u[1].name == name_of(7) && u[2].name == name_of(5) && u[3].name == name_of(0));
        CHECK(u.size() == 4 && u[0].bytes == kTexBytes && u[1].bytes == kTexBytes);
    }
    ps2_texpack_close(pack);
    std::remove(kZip);
    {
        // one worker busy with a large texture, the game asks for a small
        // one: an extra worker decodes it, then leaves after 1 s without
        // demand. DEC-134: decoding held until both are taken (the test
        // timed nothing then: it failed now and then under ctest -j8)
        std::vector<std::string> names;
        std::vector<std::vector<uint8_t>> data;
        const uint32_t bw = 2048, bh = 2048;
        std::vector<uint8_t> big(size_t{bw} * bh * 4);
        for (size_t k = 0; k < big.size(); ++k) big[k] = static_cast<uint8_t>(k * 2654435761u >> 24); // noise: slow to inflate
        size_t sz = 0;
        uint8_t* png = ps2_png_write(big.data(), bw, bh, &sz);
        names.push_back("t/0000000000000001.png");
        data.emplace_back(png, png + sz);
        std::free(png);
        std::vector<uint8_t> small(size_t{kW} * kH * 4, 77);
        png = ps2_png_write(small.data(), kW, kH, &sz);
        names.push_back("t/0000000000000002.png");
        data.emplace_back(png, png + sz);
        std::free(png);
        write_zip(kZip, names, data);
        char err[256];
        Ps2TexPack* p2 = ps2_texpack_open(kZip, err, sizeof err);
        CHECK(p2 != nullptr);
        if (p2) {
            TexCache c(p2, size_t{256} << 20, 1, false, nullptr, 2);
            c.hold_decoding(true);
            std::shared_ptr<const TexCache::Tex> t;
            CHECK(c.get(1, &t) == TexCache::PENDING); // the large one: taken by the worker
            while (c.stats().running < 1) std::this_thread::yield();
            CHECK(c.get(2, &t) == TexCache::PENDING); // the small one: an extra worker
            TexCache::Stats s = c.stats();
            CHECK(s.extra_started == 1);
            while (c.stats().running < 2) std::this_thread::yield();
            c.hold_decoding(false);
            c.wait();
            CHECK(c.get(2, &t) == TexCache::READY && t && t->w == kW && t->px[0] == 77);
            CHECK(c.get(1, &t) == TexCache::READY && t && t->w == bw);
            s = c.stats();
            CHECK(s.extra_started == 1 && s.extra_decoded == 1);
            std::printf("texcache: large decode running when asked: extra started %llu, decoded %llu\n",
                        static_cast<unsigned long long>(s.extra_started), static_cast<unsigned long long>(s.extra_decoded));
            // it leaves after 1 s without demand (bounded wait, generous under load)
            for (int i = 0; i < 200 && c.stats().extra_live != 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            CHECK(c.stats().extra_live == 0);
        }
        ps2_texpack_close(p2);
        std::remove(kZip);
    }
    CHECK(TexCache::auto_extra(4) >= 0 && TexCache::auto_extra(4) <= 4);
}

// DEC-133 (report-05): a burst of requests while the workers are idle
// (preload over, list incomplete): asked faster than the workers wake up,
// the requests queue; extra workers must start then too (they did not:
// only "every worker running" was counted, not what was queued)
static void extra_burst() {
    std::vector<std::string> names;
    std::vector<std::vector<uint8_t>> data;
    const uint32_t w = 512, h = 512, n = 6;
    std::vector<uint8_t> px(size_t{w} * h * 4);
    for (uint32_t i = 0; i < n; ++i) {
        for (size_t k = 0; k < px.size(); ++k) px[k] = static_cast<uint8_t>((k + i * 7919u) * 2654435761u >> 24); // noise: slow to inflate
        size_t sz = 0;
        uint8_t* png = ps2_png_write(px.data(), w, h, &sz);
        char nm[64];
        std::snprintf(nm, sizeof nm, "t/%016llx.png", static_cast<unsigned long long>(name_of(i)));
        names.push_back(nm);
        data.emplace_back(png, png + sz);
        std::free(png);
    }
    write_zip(kZip, names, data);
    char err[256];
    Ps2TexPack* pack = ps2_texpack_open(kZip, err, sizeof err);
    CHECK(pack != nullptr);
    if (pack) {
        TexCache c(pack, size_t{256} << 20, 2, false, nullptr, 2); // 2 workers, idle (no preload), 2 extra at most
        std::shared_ptr<const TexCache::Tex> t;
        c.hold_decoding(true); // none finishes during the burst, whatever the load (ctest -j8)
        for (uint32_t i = 0; i < n; ++i) CHECK(c.get(name_of(i), &t) == TexCache::PENDING);
        TexCache::Stats s = c.stats();
        CHECK(s.extra_started == 2); // 6 queued for 2 workers
        CHECK(s.demand_peak == n);
        while (c.stats().running < 4) std::this_thread::yield(); // each worker and extra holds one
        c.hold_decoding(false);
        c.wait();
        bool all = true;
        for (uint32_t i = 0; i < n; ++i) all = all && c.get(name_of(i), &t) == TexCache::READY && t && t->w == w;
        CHECK(all);
        s = c.stats();
        CHECK(s.on_demand == n && s.extra_decoded >= 2);
        std::printf("texcache: burst of %u: extra started %llu, decoded %llu\n", n, static_cast<unsigned long long>(s.extra_started),
                    static_cast<unsigned long long>(s.extra_decoded));
    }
    if (pack) {
        // the same with the budget full (report-06: preload stopped at the
        // budget, workers idle; every texture asked makes room by eviction)
        const size_t one = ps2gpu::mip_texels(w, h, 9) * 4u;
        TexCache c(pack, 2 * one, 2, true, nullptr, 2);
        c.wait();
        TexCache::Stats s = c.stats();
        CHECK(s.preload_full && s.preloaded == 2);
        std::shared_ptr<const TexCache::Tex> t;
        c.hold_decoding(true);
        // (which 2 were kept depends on which preload decodes ended first:
        // every name asked, the other 4 are queued)
        uint32_t pending = 0;
        for (uint32_t i = 0; i < n; ++i) pending += c.get(name_of(i), &t) == TexCache::PENDING;
        CHECK(pending == n - 2);
        s = c.stats();
        CHECK(s.extra_started == 2); // 4 queued for 2 workers
        CHECK(s.demand_peak == 4);
        c.hold_decoding(false);
        std::printf("texcache: burst of 4 with the budget full: extra started %llu\n", static_cast<unsigned long long>(s.extra_started));
        c.wait();
        for (uint32_t i = 0; i < n; ++i) { // (the budget holds 2: asking makes room)
            while (c.get(name_of(i), &t) == TexCache::PENDING) c.wait();
            CHECK(t && t->w == w);
        }
    }
    ps2_texpack_close(pack);
    std::remove(kZip);
}

int main() {
    mips();
    preload_all();
    budget_and_demand();
    usage_file();
    usage_order();
    extra_burst();
    CHECK(TexCache::auto_budget() >= (size_t{256} << 20));
    CHECK(TexCache::auto_workers() >= 1 && TexCache::auto_workers() <= 4);
    std::printf("texcache: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
