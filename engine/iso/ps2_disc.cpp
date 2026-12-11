// FR : Ouverture d'un disque PS2 (ISO, ou dossier extrait : DEC-140) en lecture seule.
#include "iso/ps2_disc.h"

#include "core/error.hpp"
#include "extractor/extract.hpp"
#include "iso/iso9660.hpp"
#include "platform/file.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

// DEC-140: the disc extracted by ps2::extract_disc_folder
struct FolderFile {
    std::filesystem::path host;
    std::uint32_t lsn = 0, size = 0;
    std::unique_ptr<ps2::ReadOnlyFile> f; // opened at the first read
};
struct Seg {
    std::uint32_t lsn, count;
    char kind;          // 'M' sectors of files[ref], 'R' of the rest file at sector ref, 'Z' zeros
    std::uint64_t ref;
};

std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

// Reads come from one thread at a time (the IOP services), as with the image.
struct Ps2Disc {
    // image
    std::unique_ptr<ps2::ReadOnlyFile> file;
    std::unique_ptr<ps2::IsoImage> iso;
    // extracted folder (DEC-140)
    std::uint32_t blocks = 0;
    std::vector<FolderFile> files;
    std::unordered_map<std::string, size_t> by_path; // upper-case ISO path
    std::vector<Seg> segs;                           // cover [0, blocks) in order
    std::unique_ptr<ps2::ReadOnlyFile> rest;
    // DEC-142: background read of the folder's files
    std::thread warm;
    std::atomic<bool> stop{false}, warmed{false};
    std::atomic<std::uint64_t> warm_bytes{0};
    std::atomic<std::uint32_t> warm_ms{0};
    ~Ps2Disc() {
        stop = true;
        if (warm.joinable()) warm.join();
    }
};

namespace {

// The index is checked line by line: segments must follow each other and
// cover the volume exactly, every reference must exist, file paths are
// mapped below the folder by safe_output_path (no escape).
void open_folder(Ps2Disc& d, const std::filesystem::path& root) {
    const ps2::ReadOnlyFile idx_file(root / ps2::kDiscIndexName);
    if (idx_file.size() > (std::uint64_t{64} << 20)) throw ps2::FormatError("disc index too large");
    std::string text(static_cast<size_t>(idx_file.size()), '\0');
    idx_file.read_at(0, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(text.data()), text.size()));
    d.rest = std::make_unique<ps2::ReadOnlyFile>(root / ps2::kDiscRestName);
    const std::uint64_t rest_sectors = d.rest->size() / ps2::kIsoSectorSize;
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line) || line != "ps2-disc-folder 1") throw ps2::FormatError("not a disc folder index");
    std::uint64_t next = 0; // first sector not covered yet
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream l(line);
        std::string tag;
        l >> tag;
        if (tag == "volume") {
            std::uint64_t v = 0;
            if (!(l >> v) || v == 0 || v > 0xffffffffu) throw ps2::FormatError("bad volume size");
            d.blocks = static_cast<std::uint32_t>(v);
        } else if (tag == "stamp") {
            // the launcher's identity of the image: not needed to read
        } else if (tag == "F") {
            std::uint64_t lsn = 0, size = 0;
            std::string path;
            if (!(l >> lsn >> size) || !std::getline(l >> std::ws, path) || size > 0xffffffffu) throw ps2::FormatError("bad file line");
            if (!d.blocks || lsn + (size + ps2::kIsoSectorSize - 1) / ps2::kIsoSectorSize > d.blocks) throw ps2::FormatError("file beyond the volume: " + path);
            FolderFile f;
            f.host = ps2::safe_output_path(root, path);
            f.lsn = static_cast<std::uint32_t>(lsn);
            f.size = static_cast<std::uint32_t>(size);
            d.by_path.emplace(upper(path), d.files.size());
            d.files.push_back(std::move(f));
        } else if (tag == "M" || tag == "R" || tag == "Z") {
            std::uint64_t lsn = 0, count = 0, ref = 0;
            if (!(l >> lsn >> count) || (tag != "Z" && !(l >> ref)) || count == 0) throw ps2::FormatError("bad segment line");
            if (lsn != next || lsn + count > d.blocks) throw ps2::FormatError("segments do not cover the volume in order");
            if (tag == "M") {
                if (ref >= d.files.size() || d.files[ref].lsn != lsn || count > d.files[ref].size / ps2::kIsoSectorSize)
                    throw ps2::FormatError("bad file segment");
            } else if (tag == "R" && ref + count > rest_sectors) {
                throw ps2::FormatError("segment beyond the rest file");
            }
            d.segs.push_back({static_cast<std::uint32_t>(lsn), static_cast<std::uint32_t>(count), tag[0], ref});
            next = lsn + count;
        } else {
            throw ps2::FormatError("unknown index line: " + tag);
        }
    }
    if (!d.blocks || next != d.blocks) throw ps2::FormatError("segments do not cover the volume");
}

bool read_folder(Ps2Disc& d, std::uint32_t lsn, std::uint32_t count, std::uint8_t* out) {
    if (std::uint64_t(lsn) + count > d.blocks) return false;
    auto it = std::upper_bound(d.segs.begin(), d.segs.end(), lsn, [](std::uint32_t v, const Seg& s) { return v < s.lsn; });
    if (it == d.segs.begin()) return false;
    --it;
    while (count) {
        const Seg& s = *it;
        const std::uint32_t skip = lsn - s.lsn, n = std::min(count, s.count - skip);
        const std::span<std::uint8_t> dst(out, size_t(n) * ps2::kIsoSectorSize);
        if (s.kind == 'Z') {
            std::memset(dst.data(), 0, dst.size());
        } else if (s.kind == 'R') {
            d.rest->read_at((s.ref + skip) * ps2::kIsoSectorSize, dst);
        } else {
            FolderFile& f = d.files[static_cast<size_t>(s.ref)];
            if (!f.f) {
                auto opened = std::make_unique<ps2::ReadOnlyFile>(f.host);
                if (opened->size() != f.size) return false; // changed since the extraction
                f.f = std::move(opened);
            }
            f.f->read_at(std::uint64_t(skip) * ps2::kIsoSectorSize, dst);
        }
        out += dst.size();
        lsn += n;
        count -= n;
        ++it;
    }
    return true;
}

// DEC-142: each file read once from start to end in 1 MiB pieces, through
// its own handle (the game's reads never wait for this thread), at
// background priority (Windows: CPU and disk). Stops at close.
void start_warm(Ps2Disc& d) {
    const char* e = std::getenv("PS2_DISC_PREFETCH");
    if (e && e[0] == '0') { d.warmed = true; return; }
    std::vector<std::filesystem::path> paths;
    paths.reserve(d.files.size());
    for (const FolderFile& f : d.files) paths.push_back(f.host);
    d.warm = std::thread([&d, paths = std::move(paths)] {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
#endif
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<std::uint8_t> buf(1u << 20);
        for (const auto& p : paths) {
            try {
                ps2::ReadOnlyFile f(p);
                const std::uint64_t size = f.size();
                for (std::uint64_t at = 0; at < size && !d.stop; at += buf.size()) {
                    const std::uint64_t n = std::min<std::uint64_t>(buf.size(), size - at);
                    f.read_at(at, std::span<std::uint8_t>(buf.data(), static_cast<size_t>(n)));
                    d.warm_bytes += n;
                }
            } catch (const std::exception&) {
                // the game's own read reports a missing or changed file
            }
            if (d.stop) break;
        }
        d.warm_ms = static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
        d.warmed = true;
    });
}

} // namespace

extern "C" uint64_t ps2_disc_prefetched(Ps2Disc* d, int* done, uint32_t* ms) {
    if (done) *done = !d->warm.joinable() || d->warmed;
    if (ms) *ms = d->warm_ms;
    return d->warm_bytes;
}

extern "C" Ps2Disc* ps2_disc_open(const char* iso_path, char* err, size_t err_size) {
    try {
        auto d = std::make_unique<Ps2Disc>();
        std::error_code ec;
        if (std::filesystem::is_directory(iso_path, ec)) {
            open_folder(*d, iso_path);
            start_warm(*d);
        } else {
            d->file = std::make_unique<ps2::ReadOnlyFile>(iso_path);
            d->iso = std::make_unique<ps2::IsoImage>(*d->file);
            d->blocks = d->iso->volume().volume_space_blocks;
        }
        return d.release();
    } catch (const std::exception& e) {
        if (err && err_size) std::snprintf(err, err_size, "%s", e.what());
        return nullptr;
    }
}

extern "C" void ps2_disc_close(Ps2Disc* d) { delete d; }

extern "C" int ps2_disc_find(Ps2Disc* d, const char* path, uint32_t* lsn, uint32_t* size) {
    if (!d || !path) return 0;
    if (!d->iso) {
        auto it = d->by_path.find(upper(path));
        if (it == d->by_path.end()) return 0;
        if (lsn) *lsn = d->files[it->second].lsn;
        if (size) *size = d->files[it->second].size;
        return 1;
    }
    auto e = d->iso->find(path);
    if (!e || e->is_directory) return 0;
    if (lsn) *lsn = e->lba;
    if (size) *size = e->size;
    return 1;
}

extern "C" uint32_t ps2_disc_sectors(Ps2Disc* d) { return d ? d->blocks : 0; }

extern "C" int ps2_disc_read(Ps2Disc* d, uint32_t lsn, uint32_t count, uint8_t* out) {
    if (!d || !out) return 0;
    try {
        if (!d->iso) return read_folder(*d, lsn, count, out) ? 1 : 0;
        const uint64_t end = uint64_t(lsn) + count;
        if (end > d->blocks || uint64_t(end) * ps2::kIsoSectorSize > d->file->size()) return 0;
        d->file->read_at(uint64_t(lsn) * ps2::kIsoSectorSize, std::span<uint8_t>(out, size_t(count) * ps2::kIsoSectorSize));
    } catch (const std::exception&) {
        return 0;
    }
    return 1;
}
