#include "test.hpp"

#include "iso_builder.hpp"
#include "core/sha256.hpp"
#include "extractor/extract.hpp"
#include "iso/ps2_disc.h"
#include "platform/file.hpp"

#include <chrono>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <thread>

using namespace ps2;
using testiso::bytes;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("ps2-tests-" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};

} // namespace

TEST_CASE("extract: writes files and verifiable manifest") {
    std::vector<testiso::File> files{
        {"", "SYSTEM.CNF", bytes("BOOT2 = cdrom0:\\A;1\n")},
        {"MODULES", "X.IRX", std::vector<std::uint8_t>(3000, 7)},
        {"", "EMPTY", {}},
    };
    auto L = testiso::build(files);
    MemorySource src(L.image);
    IsoImage iso(src);
    TempDir tmp;
    auto out = tmp.path / "game";
    auto manifest = extract_all(iso, out);
    write_manifest(manifest, out);
    CHECK_EQ(manifest.size(), 3u);
    CHECK(fs::exists(out / "manifest.json"));
    CHECK_EQ(fs::file_size(out / "files" / "MODULES" / "X.IRX"), 3000u);
    CHECK_EQ(fs::file_size(out / "files" / "EMPTY"), 0u);
    for (const auto& m : manifest) {
        ReadOnlyFile f(m.host_path);
        auto data = f.read_vec(0, static_cast<std::size_t>(f.size()));
        CHECK_EQ(sha256_hex(data), m.sha256);
    }
    // Second extraction into the same (now non-empty) directory must refuse.
    CHECK_THROWS(IoError, extract_all(iso, out));
}

TEST_CASE("extract: never overwrites an existing file") {
    TempDir tmp;
    auto p = tmp.path / "f";
    write_new_file(p, bytes("one"));
    CHECK_THROWS(IoError, write_new_file(p, bytes("two")));
    ReadOnlyFile f(p);
    CHECK_EQ(f.read_vec(0, 3), bytes("one"));
}

TEST_CASE("extract: safe_output_path refuses escapes") {
    fs::path root = "/tmp/root";
    CHECK_EQ(safe_output_path(root, "/A/B.BIN"), root / "A" / "B.BIN");
    CHECK_THROWS(FormatError, safe_output_path(root, "/../etc/passwd"));
    CHECK_THROWS(FormatError, safe_output_path(root, "/A/../../x"));
    CHECK_THROWS(FormatError, safe_output_path(root, "relative"));
    CHECK_THROWS(FormatError, safe_output_path(root, "/A//B"));
    CHECK_THROWS(FormatError, safe_output_path(root, "/"));
}

// DEC-140: the folder serves exactly the image's sectors and files
TEST_CASE("extract: disc folder reads like the image") {
    std::vector<std::uint8_t> big(5000);
    for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i * 7 + 1);
    std::vector<testiso::File> files{
        {"", "SYSTEM.CNF", bytes("BOOT2 = cdrom0:\\A;1\n")},
        {"USR", "DATA.AFS", big},                                  // two whole sectors + a partial one
        {"USR", "EVEN.BIN", std::vector<std::uint8_t>(4096, 9)},    // whole sectors only
        {"", "ZERO.BIN", std::vector<std::uint8_t>(2048, 0)},       // a file of zeros
        {"", "EMPTY", {}},
    };
    auto L = testiso::build(files);
    TempDir tmp;
    const fs::path image = tmp.path / "disc.iso", folder = tmp.path / "game_files";
    write_new_file(image, L.image);
    MemorySource src(L.image);
    IsoImage iso(src);
    const DiscFolderStats st = extract_disc_folder(iso, folder, "test stamp");
    CHECK_EQ(st.files, 5u);
    CHECK_EQ(fs::file_size(folder / "USR" / "DATA.AFS"), 5000u);
    CHECK(fs::exists(folder / kDiscIndexName));
    CHECK_THROWS(IoError, extract_disc_folder(iso, folder, "again")); // never into a non-empty folder

    char err[256] = {};
    Ps2Disc* a = ps2_disc_open(image.string().c_str(), err, sizeof err);
    Ps2Disc* b = ps2_disc_open(folder.string().c_str(), err, sizeof err);
    CHECK(a != nullptr);
    CHECK(b != nullptr);
    if (!a || !b) return;
    CHECK_EQ(ps2_disc_sectors(a), ps2_disc_sectors(b));
    const std::uint32_t n = ps2_disc_sectors(a);
    std::vector<std::uint8_t> x(size_t(n) * kIsoSectorSize), y(x.size());
    CHECK(ps2_disc_read(a, 0, n, x.data()));
    CHECK(ps2_disc_read(b, 0, n, y.data()));
    CHECK(x == y);
    // reads that start inside a segment and cross several
    for (std::uint32_t l = 0; l + 3 <= n; ++l) {
        CHECK(ps2_disc_read(b, l, 3, y.data()));
        CHECK(std::memcmp(y.data(), x.data() + size_t(l) * kIsoSectorSize, 3 * kIsoSectorSize) == 0);
    }
    CHECK(!ps2_disc_read(b, n - 1, 2, y.data())); // beyond the volume
    for (const auto& e : iso.entries()) {
        if (e.is_directory) continue;
        std::uint32_t l1 = 0, s1 = 0, l2 = 0, s2 = 0;
        CHECK(ps2_disc_find(a, e.path.c_str(), &l1, &s1));
        CHECK(ps2_disc_find(b, e.path.c_str(), &l2, &s2));
        CHECK_EQ(l1, l2);
        CHECK_EQ(s1, s2);
    }
    CHECK(ps2_disc_find(b, "/usr/data.afs", nullptr, nullptr)); // any case
    CHECK(!ps2_disc_find(b, "/USR/NONE.BIN", nullptr, nullptr));
    {   // DEC-142: every file read once in the background; an image: nothing
        std::uint64_t all = 0;
        for (const auto& e : iso.entries())
            if (!e.is_directory) all += e.size;
        int done = 0;
        for (int i = 0; i < 1000 && !done; ++i) {
            ps2_disc_prefetched(b, &done, nullptr);
            if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(done);
        CHECK_EQ(ps2_disc_prefetched(b, nullptr, nullptr), all);
        CHECK_EQ(ps2_disc_prefetched(a, &done, nullptr), 0u);
        CHECK(done);
    }
    ps2_disc_close(b);

    // a file whose size changed after the extraction is not read
    std::uint32_t lsn = 0;
    CHECK(ps2_disc_find(a, "/USR/DATA.AFS", &lsn, nullptr));
    { std::ofstream(folder / "USR" / "DATA.AFS", std::ios::binary | std::ios::app) << 'x'; }
    b = ps2_disc_open(folder.string().c_str(), err, sizeof err);
    CHECK(b != nullptr);
    if (b) CHECK(!ps2_disc_read(b, lsn, 1, y.data()));
    ps2_disc_close(b);

    // an index whose segments do not follow each other is refused
    { std::ofstream(folder / kDiscIndexName, std::ios::binary | std::ios::app) << "Z 999999 1\n"; }
    CHECK(ps2_disc_open(folder.string().c_str(), err, sizeof err) == nullptr);
    ps2_disc_close(a);
}

