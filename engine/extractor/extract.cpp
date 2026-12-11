// FR : Extraction sûre des fichiers d'une ISO (jamais d'écrasement, chemins vérifiés).
#include "extractor/extract.hpp"

#include "core/json_writer.hpp"
#include "core/sha256.hpp"
#include "platform/file.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>

namespace ps2 {

std::filesystem::path safe_output_path(const std::filesystem::path& root, const std::string& iso_path) {
    std::filesystem::path out = root;
    std::string_view rest = iso_path;
    if (rest.empty() || rest.front() != '/') throw FormatError("ISO path must be absolute: " + iso_path);
    rest.remove_prefix(1);
    if (rest.empty()) throw FormatError("ISO path names no file: " + iso_path);
    while (!rest.empty()) {
        auto slash = rest.find('/');
        std::string comp(rest.substr(0, slash));
        if (!is_safe_path_component(comp)) throw FormatError("unsafe path component in " + iso_path);
        out /= comp;
        if (slash == std::string_view::npos) break;
        rest.remove_prefix(slash + 1);
    }
    // Defence in depth: the normalized path must remain inside root.
    auto norm_root = root.lexically_normal();
    auto norm_out = out.lexically_normal();
    auto rel = norm_out.lexically_relative(norm_root);
    if (rel.empty() || *rel.begin() == "..") throw FormatError("path escapes extraction root: " + iso_path);
    return out;
}

std::vector<ExtractedFile> extract_all(const IsoImage& iso, const std::filesystem::path& root) {
    namespace fs = std::filesystem;
    if (fs::exists(root) && !fs::is_empty(root)) {
        throw IoError("extraction directory is not empty: " + root.string());
    }
    fs::create_directories(root);
    // Files go below root/files so no ISO path can collide with manifest.json.
    const fs::path files_root = root / "files";

    std::vector<ExtractedFile> manifest;
    std::vector<std::uint8_t> buf(1u << 20);
    for (const auto& e : iso.entries()) {
        auto host = safe_output_path(files_root, e.path);
        if (e.is_directory) {
            fs::create_directories(host);
            continue;
        }
        fs::create_directories(host.parent_path());
        auto src = iso.open(e);
        NewFile out(host);
        Sha256 hash;
        for (std::uint64_t off = 0; off < e.size;) {
            std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), e.size - off));
            std::span<std::uint8_t> chunk(buf.data(), n);
            src.read_at(off, chunk);
            hash.update(chunk);
            out.write(chunk);
            off += n;
        }
        out.close();
        if (fs::file_size(host) != e.size) throw IoError("size mismatch after extraction: " + host.string());
        manifest.push_back({e.path, host, e.lba, e.size, Sha256::hex(hash.finish())});
    }
    return manifest;
}

void write_manifest(const std::vector<ExtractedFile>& files, const std::filesystem::path& root) {
    JsonWriter j;
    j.begin_object();
    j.field("format", "ps2-extract-manifest/1");
    j.key("files");
    j.begin_array();
    for (const auto& f : files) {
        j.begin_object();
        j.field("iso_path", f.iso_path);
        j.field("lba", std::uint64_t(f.lba));
        j.field("size", std::uint64_t(f.size));
        j.field("sha256", f.sha256);
        j.end_object();
    }
    j.end_array();
    j.end_object();
    std::string text = j.str() + "\n";
    write_new_file(root / "manifest.json",
                   std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

namespace {

bool same_name(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::toupper(static_cast<unsigned char>(a[i])) != std::toupper(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

} // namespace

DiscFolderStats extract_disc_folder(const IsoImage& iso, const std::filesystem::path& root, const std::string& stamp) {
    namespace fs = std::filesystem;
    if (stamp.find('\n') != std::string::npos || stamp.find('\r') != std::string::npos) throw FormatError("stamp must be one line");
    if (fs::exists(root) && !fs::is_empty(root)) throw IoError("extraction directory is not empty: " + root.string());
    const std::uint32_t blocks = iso.volume().volume_space_blocks;
    if (iso.image().size() < iso.volume_bytes()) throw FormatError("image shorter than its volume");
    fs::create_directories(root);

    // files in sector order; a file whose sectors start inside an earlier
    // file's (shared or overlapping extents) is still extracted, its
    // sectors are served from the earlier one
    std::vector<const IsoEntry*> files;
    for (const auto& e : iso.entries()) {
        const auto first = e.path.substr(1, e.path.find('/', 1) == std::string::npos ? std::string::npos : e.path.find('/', 1) - 1);
        if (same_name(first, kDiscIndexName) || same_name(first, kDiscRestName)) throw FormatError("ISO path reserved by the extraction: " + e.path);
        if (!e.is_directory) files.push_back(&e);
    }
    std::stable_sort(files.begin(), files.end(), [](const IsoEntry* a, const IsoEntry* b) { return a->lba < b->lba; });

    DiscFolderStats st;
    std::string idx = "ps2-disc-folder 1\nvolume " + std::to_string(blocks) + "\nstamp " + stamp + "\n";
    std::string segs;
    std::vector<std::uint8_t> buf(1u << 20);
    NewFile rest(root / kDiscRestName);
    std::uint64_t rest_at = 0; // sectors written to rest
    // run of segments being built: kind 'R' / 'Z' merged while contiguous
    char run = 0;
    std::uint32_t run_lsn = 0, run_n = 0;
    std::uint64_t run_rest = 0;
    auto flush_run = [&] {
        if (!run) return;
        segs += run == 'R' ? "R " + std::to_string(run_lsn) + " " + std::to_string(run_n) + " " + std::to_string(run_rest) + "\n"
                           : "Z " + std::to_string(run_lsn) + " " + std::to_string(run_n) + "\n";
        run = 0;
    };
    // sectors [from, to) not in a file: stored or zeros
    auto gap = [&](std::uint32_t from, std::uint32_t to) {
        std::vector<std::uint8_t> sec(kIsoSectorSize);
        while (from < to) {
            const std::uint32_t n = std::min<std::uint32_t>(to - from, static_cast<std::uint32_t>(buf.size() / kIsoSectorSize));
            iso.image().read_at(std::uint64_t(from) * kIsoSectorSize, std::span<std::uint8_t>(buf.data(), size_t(n) * kIsoSectorSize));
            for (std::uint32_t i = 0; i < n; ++i) {
                const std::uint8_t* s = buf.data() + size_t(i) * kIsoSectorSize;
                const bool zero = std::all_of(s, s + kIsoSectorSize, [](std::uint8_t b) { return b == 0; });
                const char kind = zero ? 'Z' : 'R';
                if (run != kind) {
                    flush_run();
                    run = kind;
                    run_lsn = from + i;
                    run_n = 0;
                    run_rest = rest_at;
                }
                ++run_n;
                if (zero) {
                    ++st.zero_sectors;
                } else {
                    rest.write(std::span<const std::uint8_t>(s, kIsoSectorSize));
                    ++rest_at;
                    ++st.rest_sectors;
                }
            }
            from += n;
        }
    };

    std::uint32_t cursor = 0; // first sector not yet described
    for (size_t fi = 0; fi < files.size(); ++fi) {
        const IsoEntry& e = *files[fi];
        const std::uint64_t end_sector = std::uint64_t(e.lba) + (std::uint64_t(e.size) + kIsoSectorSize - 1) / kIsoSectorSize;
        if (end_sector > blocks) throw FormatError("file beyond the volume: " + e.path);
        // the file itself
        const fs::path host = safe_output_path(root, e.path);
        fs::create_directories(host.parent_path());
        {
            auto src = iso.open(e);
            NewFile out(host);
            for (std::uint64_t off = 0; off < e.size;) {
                const size_t n = static_cast<size_t>(std::min<std::uint64_t>(buf.size(), e.size - off));
                std::span<std::uint8_t> chunk(buf.data(), n);
                src.read_at(off, chunk);
                out.write(chunk);
                off += n;
            }
            out.close();
        }
        if (fs::file_size(host) != e.size) throw IoError("size mismatch after extraction: " + host.string());
        idx += "F " + std::to_string(e.lba) + " " + std::to_string(e.size) + " " + e.path + "\n";
        ++st.files;
        st.file_bytes += e.size;
        // its whole sectors, when they start after what is described
        const std::uint32_t whole = e.size / kIsoSectorSize;
        if (whole == 0 || e.lba < cursor) continue;
        gap(cursor, e.lba);
        flush_run();
        segs += "M " + std::to_string(e.lba) + " " + std::to_string(whole) + " " + std::to_string(st.files - 1) + "\n";
        st.file_sectors += whole;
        cursor = e.lba + whole;
    }
    gap(cursor, blocks);
    flush_run();
    rest.close();
    idx += segs;
    write_new_file(root / kDiscIndexName, std::span(reinterpret_cast<const std::uint8_t*>(idx.data()), idx.size()));
    return st;
}

} // namespace ps2
