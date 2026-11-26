#include "test.hpp"

#include "iso_builder.hpp"
#include "core/sha256.hpp"
#include "extractor/extract.hpp"
#include "platform/file.hpp"

#include <chrono>
#include <filesystem>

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
