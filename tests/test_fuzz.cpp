// Deterministic mutation fuzzing of the ISO/ELF/AFS/analyzer path. Each
// mutated image must either parse or raise FormatError; anything else
// (crash, sanitizer report, other exception) is a failure. Run under the
// debug-asan preset to detect memory errors.
#include "test.hpp"

#include "iso_builder.hpp"
#include "analyzer/report.hpp"
#include "formats/afs.hpp"
#include "formats/elf.hpp"

#include <cstring>
#include <random>

using namespace ps2;
using testiso::bytes;

namespace {

std::vector<std::uint8_t> seed_image() {
    std::vector<std::uint8_t> elf(200, 0);
    std::memcpy(elf.data(), "\x7f" "ELF\x01\x01\x01", 7);
    elf[18] = 8;
    elf[28] = 52; elf[42] = 32; elf[44] = 1; elf[46] = 40;
    elf[52] = 1; elf[56] = 84; elf[68] = 16; elf[72] = 16;
    std::vector<std::uint8_t> afs(0x810, 0);
    std::memcpy(afs.data(), "AFS\0", 4);
    afs[4] = 1; afs[9] = 0x08; afs[12] = 16;
    std::vector<testiso::File> files{
        {"", "SYSTEM.CNF", bytes("BOOT2 = cdrom0:\\SLUS_123.45;1\r\nVER = 1.00\r\n")},
        {"", "SLUS_123.45", elf},
        {"USR", "DATA.AFS", afs},
    };
    return testiso::build(files).image;
}

template <typename F>
void fuzz(std::uint32_t seed, int iterations, const std::vector<std::uint8_t>& base, F target) {
    std::mt19937 rng(seed);
    for (int i = 0; i < iterations; ++i) {
        auto img = base;
        int edits = 1 + int(rng() % 8);
        for (int k = 0; k < edits; ++k) {
            std::size_t pos;
            // Bias mutations toward metadata (descriptors, directories, headers).
            if (rng() % 4 != 0) pos = 16 * 2048 + rng() % (img.size() - 16 * 2048 > 8 * 2048 ? 8 * 2048 : img.size() - 16 * 2048);
            else pos = rng() % img.size();
            switch (rng() % 3) {
            case 0: img[pos] = std::uint8_t(rng()); break;
            case 1: img[pos] ^= std::uint8_t(1u << (rng() % 8)); break;
            default: img[pos] = (rng() & 1) ? 0xff : 0x00; break;
            }
        }
        if (rng() % 16 == 0) img.resize(rng() % img.size());
        try {
            target(img);
        } catch (const FormatError&) {
            // expected for malformed input
        }
    }
}

} // namespace

TEST_CASE("fuzz: analyzer on mutated ISO images") {
    auto base = seed_image();
    int ok_runs = 0;
    fuzz(12345, 3000, base, [&](const std::vector<std::uint8_t>& img) {
        MemorySource src(img);
        auto r = analyze_image(src, "fuzz.iso", {});
        (void)report_to_json(r);
        ++ok_runs;
    });
    CHECK(ok_runs > 0); // the fuzzer must also exercise successful parses
}

TEST_CASE("fuzz: ELF and AFS parsers on random mutations") {
    std::mt19937 rng(777);
    for (int i = 0; i < 5000; ++i) {
        std::vector<std::uint8_t> buf(64 + rng() % 512);
        for (auto& b : buf) b = std::uint8_t(rng());
        if (i % 2 == 0) std::memcpy(buf.data(), "\x7f" "ELF\x01\x01", 6);
        else std::memcpy(buf.data(), "AFS\0", 4);
        try { (void)parse_elf(buf); } catch (const FormatError&) {}
        try {
            MemorySource s(buf);
            auto a = parse_afs(s);
            for (const auto& e : a.entries) (void)signature_of(s, e.offset, e.size);
        } catch (const FormatError&) {}
    }
}
