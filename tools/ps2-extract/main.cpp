// FR : Outil ps2-extract : le disque extrait en dossier que le jeu lit à la place de l'ISO (DEC-140).
// ps2-extract: the disc as a folder the game reads instead of the image.
//
//   ps2-extract <image.iso> <folder> [--stamp <text>]
//
// Writes <folder>.partial, then checks that every sector read from it equals
// the image's and that every file is found at the same place, then renames
// it to <folder>. An earlier <folder> is replaced only if it is an extracted
// disc (holds ps2-disc.idx). The image is only read.
#include "extractor/extract.hpp"
#include "iso/ps2_disc.h"
#include "platform/file.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int usage() {
    std::fprintf(stderr, "usage: ps2-extract <image.iso> <folder> [--stamp <text>]\n");
    return 2;
}

bool is_extracted_disc(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p / ps2::kDiscIndexName, ec);
}

// every sector and every file of the folder against the image
bool verify(const fs::path& iso_path, const fs::path& folder, const ps2::IsoImage& iso) {
    char err[256] = {};
    Ps2Disc* a = ps2_disc_open(iso_path.string().c_str(), err, sizeof err);
    Ps2Disc* b = a ? ps2_disc_open(folder.string().c_str(), err, sizeof err) : nullptr;
    bool ok = a && b && ps2_disc_sectors(a) == ps2_disc_sectors(b);
    if (!ok) std::fprintf(stderr, "ps2-extract: verification: %s\n", err[0] ? err : "volume sizes differ");
    const uint32_t blocks = ok ? ps2_disc_sectors(a) : 0, step = 512;
    std::vector<uint8_t> x(size_t(step) * ps2::kIsoSectorSize), y(x.size());
    for (uint32_t lsn = 0; ok && lsn < blocks; lsn += step) {
        const uint32_t n = std::min(step, blocks - lsn);
        ok = ps2_disc_read(a, lsn, n, x.data()) && ps2_disc_read(b, lsn, n, y.data()) &&
             std::memcmp(x.data(), y.data(), size_t(n) * ps2::kIsoSectorSize) == 0;
        if (!ok) std::fprintf(stderr, "ps2-extract: verification: sectors %u..%u differ\n", lsn, lsn + n - 1);
        if (lsn % (step * 256u) == 0) std::printf("verification: %u %%\n", unsigned(uint64_t(lsn) * 100u / blocks)), std::fflush(stdout);
    }
    for (const auto& e : iso.entries()) {
        if (!ok || e.is_directory) continue;
        uint32_t l = 0, s = 0;
        ok = ps2_disc_find(b, e.path.c_str(), &l, &s) && l == e.lba && s == e.size;
        if (!ok) std::fprintf(stderr, "ps2-extract: verification: %s not found at its place\n", e.path.c_str());
    }
    ps2_disc_close(a);
    ps2_disc_close(b);
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    fs::path image, out;
    std::string stamp;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--stamp" && i + 1 < argc) stamp = argv[++i];
        else if (!a.empty() && a[0] == '-') return usage();
        else if (image.empty()) image = a;
        else if (out.empty()) out = a;
        else return usage();
    }
    if (image.empty() || out.empty()) return usage();
    out = out.lexically_normal();
    if (!out.has_filename()) out = out.parent_path();
    const fs::path tmp = out.string() + ".partial";
    try {
        const auto t0 = std::chrono::steady_clock::now();
        ps2::ReadOnlyFile file(image);
        ps2::IsoImage iso(file);
        if (fs::exists(out) && !is_extracted_disc(out)) {
            std::fprintf(stderr, "ps2-extract: %s exists and is not an extracted disc: left as it is\n", out.string().c_str());
            return 1;
        }
        // a .partial folder is ours (an interrupted extraction)
        if (fs::exists(tmp)) fs::remove_all(tmp);
        std::printf("extraction: %s\n", image.filename().string().c_str());
        std::fflush(stdout);
        const ps2::DiscFolderStats st = ps2::extract_disc_folder(iso, tmp, stamp);
        std::printf("extraction: %llu files, %.1f MiB; other sectors stored %llu, zero %llu\n", (unsigned long long)st.files,
                    double(st.file_bytes) / 1048576.0, (unsigned long long)st.rest_sectors, (unsigned long long)st.zero_sectors);
        std::fflush(stdout);
        if (!verify(image, tmp, iso)) {
            fs::remove_all(tmp);
            return 1;
        }
        if (fs::exists(out)) fs::remove_all(out);
        fs::rename(tmp, out);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("extraction verified: %s (%.0f s)\n", out.string().c_str(), s);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ps2-extract: %s\n", e.what());
        std::error_code ec;
        fs::remove_all(tmp, ec);
        return 1;
    }
}
