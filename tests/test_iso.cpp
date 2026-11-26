#include "test.hpp"

#include "iso_builder.hpp"
#include "iso/iso9660.hpp"

using namespace ps2;
using testiso::bytes;

namespace {

std::vector<testiso::File> sample_files() {
    return {
        {"", "SYSTEM.CNF", bytes("BOOT2 = cdrom0:\\SLUS_123.45;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n")},
        {"", "SLUS_123.45", std::vector<std::uint8_t>(5000, 0xAB)},
        {"MODULES", "PADMAN.IRX", bytes("irx-data")},
        {"", "EMPTY.BIN", {}},
    };
}

} // namespace

TEST_CASE("iso: parses a well-formed synthetic image") {
    auto L = testiso::build(sample_files());
    MemorySource src(L.image);
    IsoImage iso(src);
    CHECK_EQ(iso.volume().system_id, "PLAYSTATION");
    CHECK_EQ(iso.volume().volume_id, "TESTVOL");
    CHECK_EQ(iso.volume_bytes(), L.image.size());
    CHECK(iso.warnings().empty());
    CHECK_EQ(iso.entries().size(), 5u); // 4 files + MODULES dir

    auto f = iso.find("/slus_123.45");
    CHECK(f.has_value());
    if (f) {
        CHECK_EQ(f->size, 5000u);
        auto data = iso.open(*f).read_vec(4990, 10);
        CHECK_EQ(data[9], 0xAB);
        CHECK_THROWS(FormatError, iso.open(*f).read_vec(4995, 10));
    }
    auto irx = iso.find("/MODULES/PADMAN.IRX");
    CHECK(irx.has_value());
    if (irx) CHECK_EQ(iso.open(*irx).read_vec(0, 8), bytes("irx-data"));
    auto empty = iso.find("/EMPTY.BIN");
    CHECK(empty.has_value() && empty->size == 0);
    CHECK(!iso.find("/NOPE").has_value());
}

TEST_CASE("iso: rejects missing CD001 signature") {
    auto L = testiso::build(sample_files());
    L.image[16 * 2048 + 1] = 'X';
    MemorySource src(L.image);
    CHECK_THROWS(FormatError, IsoImage(src));
}

TEST_CASE("iso: rejects image shorter than descriptor area") {
    std::vector<std::uint8_t> tiny(16 * 2048 + 100, 0);
    MemorySource src(tiny);
    CHECK_THROWS(FormatError, IsoImage(src));
}

TEST_CASE("iso: rejects truncated image (volume larger than file)") {
    auto L = testiso::build(sample_files());
    L.image.resize(L.image.size() - 2048);
    MemorySource src(L.image);
    CHECK_THROWS(FormatError, IsoImage(src));
}

TEST_CASE("iso: warns on trailing data beyond volume") {
    auto L = testiso::build(sample_files());
    L.image.resize(L.image.size() + 4096, 0);
    MemorySource src(L.image);
    IsoImage iso(src);
    CHECK_EQ(iso.warnings().size(), 1u);
}

TEST_CASE("iso: rejects file extent outside volume") {
    auto L = testiso::build(sample_files());
    testiso::put_u32_both(L.image, L.record_offsets[1] + 2, 0x7fffffff);
    MemorySource src(L.image);
    CHECK_THROWS(FormatError, IsoImage(src));
}

TEST_CASE("iso: rejects file size running past volume end") {
    auto L = testiso::build(sample_files());
    testiso::put_u32_both(L.image, L.record_offsets[1] + 10, 0xffffffff);
    MemorySource src(L.image);
    CHECK_THROWS(FormatError, IsoImage(src));
}

TEST_CASE("iso: rejects directory loop") {
    auto L = testiso::build(sample_files());
    // Point the MODULES directory at the root directory extent.
    testiso::put_u32_both(L.image, L.subdir_record_offset + 2, L.root_lba);
    MemorySource src(L.image);
    CHECK_THROWS(FormatError, IsoImage(src));
}

TEST_CASE("iso: rejects path traversal names") {
    for (const char* bad : {"..", "A/B", "A\\B", "C:X"}) {
        std::vector<testiso::File> files{{"", bad, bytes("x")}};
        // Builder appends ";1"; the parser strips it before validation.
        auto L = testiso::build(files);
        MemorySource src(L.image);
        CHECK_THROWS(FormatError, IsoImage(src));
    }
}

TEST_CASE("iso: rejects record overflowing its declared length") {
    auto L = testiso::build(sample_files());
    L.image[L.record_offsets[0] + 32] = 250; // name length > record length
    MemorySource src(L.image);
    CHECK_THROWS(FormatError, IsoImage(src));
}

TEST_CASE("iso: rejects too-short directory record") {
    auto L = testiso::build(sample_files());
    L.image[L.record_offsets[0]] = 10;
    MemorySource src(L.image);
    CHECK_THROWS(FormatError, IsoImage(src));
}

TEST_CASE("iso: rejects unsupported block size and multi-extent") {
    {
        auto L = testiso::build(sample_files());
        L.image[16 * 2048 + 128] = 0; // block size 0x0000
        L.image[16 * 2048 + 129] = 0x02; // 512
        MemorySource src(L.image);
        CHECK_THROWS(FormatError, IsoImage(src));
    }
    {
        auto L = testiso::build(sample_files());
        L.image[L.record_offsets[1] + 25] |= 0x80;
        MemorySource src(L.image);
        CHECK_THROWS(FormatError, IsoImage(src));
    }
}

TEST_CASE("iso: enforces entry and depth limits") {
    auto L = testiso::build(sample_files());
    MemorySource src(L.image);
    IsoLimits few;
    few.max_entries = 2;
    CHECK_THROWS(FormatError, IsoImage(src, few));
    IsoLimits flat;
    flat.max_depth = 0;
    CHECK_THROWS(FormatError, IsoImage(src, flat));
}

TEST_CASE("iso: path component validation") {
    CHECK(is_safe_path_component("SLPS_251.74"));
    CHECK(!is_safe_path_component(""));
    CHECK(!is_safe_path_component("."));
    CHECK(!is_safe_path_component(".."));
    CHECK(!is_safe_path_component("a/b"));
    CHECK(!is_safe_path_component(std::string("a\0b", 3)));
}
