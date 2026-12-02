// FR : Extraction sûre des fichiers d'une ISO (jamais d'écrasement, chemins vérifiés).
#include "extractor/extract.hpp"

#include "core/json_writer.hpp"
#include "core/sha256.hpp"
#include "platform/file.hpp"

#include <algorithm>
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

} // namespace ps2
