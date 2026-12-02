// FR : Système de fichiers ISO 9660, chaque offset et taille vérifié (ISO traitée comme malformée).
#include "iso/iso9660.hpp"

#include "core/byte_reader.hpp"

#include <algorithm>
#include <cctype>
#include <deque>
#include <set>

namespace ps2 {
namespace {

constexpr std::uint32_t kFirstDescriptorSector = 16;
constexpr std::uint32_t kMaxDescriptors = 64;
constexpr std::uint8_t kFlagDirectory = 0x02;
constexpr std::uint8_t kFlagMultiExtent = 0x80;

std::string upper(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

bool is_safe_path_component(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return false;
    for (unsigned char c : name) {
        if (c < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == ':') return false;
    }
    return true;
}

void IsoFileSource::read_at(std::uint64_t offset, std::span<std::uint8_t> out) const {
    if (!contains(offset, out.size())) throw FormatError("read beyond end of ISO file " + entry_.path);
    image_.read_at(entry_.byte_offset() + offset, out);
}

IsoImage::IsoImage(const Source& image, IsoLimits limits) : image_(image), limits_(limits) {
    if (image_.size() % kIsoSectorSize != 0) {
        warnings_.push_back("image size is not a multiple of 2048 bytes");
    }
    read_pvd();
    walk();
}

void IsoImage::read_pvd() {
    bool found = false;
    for (std::uint32_t i = 0; i < kMaxDescriptors; ++i) {
        std::uint64_t off = std::uint64_t(kFirstDescriptorSector + i) * kIsoSectorSize;
        if (!image_.contains(off, kIsoSectorSize)) throw FormatError("volume descriptor area truncated");
        auto sec = image_.read_vec(off, kIsoSectorSize);
        ByteReader r(sec);
        if (r.str(1, 5) != "CD001") throw FormatError("missing ISO 9660 signature CD001");
        std::uint8_t type = r.u8(0);
        if (type == 255) break; // set terminator
        if (type != 1 || found) continue;
        found = true;
        pvd_.system_id = trim_padding(r.str(8, 32));
        pvd_.volume_id = trim_padding(r.str(40, 32));
        pvd_.volume_space_blocks = r.u32le(80);
        if (r.u32be(84) != pvd_.volume_space_blocks) warnings_.push_back("PVD volume size LE/BE mismatch");
        pvd_.logical_block_size = r.u16le(128);
        // Root directory record: 34 bytes at offset 156.
        pvd_.root_lba = r.u32le(156 + 2);
        pvd_.root_size = r.u32le(156 + 10);
        if (!(r.u8(156 + 25) & kFlagDirectory)) throw FormatError("root record is not a directory");
    }
    if (!found) throw FormatError("no primary volume descriptor");
    if (pvd_.logical_block_size != kIsoSectorSize) throw FormatError("unsupported logical block size");
    if (volume_bytes() > image_.size()) {
        throw FormatError("image truncated: volume declares " + std::to_string(volume_bytes()) +
                          " bytes, file has " + std::to_string(image_.size()));
    }
    if (volume_bytes() < image_.size()) warnings_.push_back("image has bytes beyond the declared volume size");
}

void IsoImage::walk() {
    struct Pending { std::uint32_t lba, size, depth; std::string path; };
    std::deque<Pending> queue{{pvd_.root_lba, pvd_.root_size, 0, ""}};
    std::set<std::uint32_t> visited_dirs;
    const std::uint32_t blocks = pvd_.volume_space_blocks;

    auto check_extent = [&](std::uint32_t lba, std::uint32_t size, const std::string& path) {
        std::uint64_t nblocks = (std::uint64_t(size) + kIsoSectorSize - 1) / kIsoSectorSize;
        if (lba > blocks || nblocks > blocks - lba) throw FormatError("extent outside volume: " + path);
    };

    while (!queue.empty()) {
        Pending dir = std::move(queue.front());
        queue.pop_front();
        const std::string dir_label = dir.path.empty() ? "/" : dir.path;
        if (dir.depth > limits_.max_depth) throw FormatError("directory depth limit exceeded: " + dir_label);
        if (!visited_dirs.insert(dir.lba).second) throw FormatError("directory loop detected: " + dir_label);
        if (dir.size > limits_.max_directory_bytes) throw FormatError("directory too large: " + dir_label);
        check_extent(dir.lba, dir.size, dir_label);

        auto data = image_.read_vec(std::uint64_t(dir.lba) * kIsoSectorSize, dir.size);
        ByteReader r(data);
        std::size_t pos = 0;
        bool first_records = true;
        int dot_records = 0;
        while (pos < data.size()) {
            std::uint8_t len = r.u8(pos);
            if (len == 0) { // padding to next sector
                pos = (pos / kIsoSectorSize + 1) * kIsoSectorSize;
                continue;
            }
            if (len < 34) throw FormatError("directory record too short in " + dir_label);
            if (pos / kIsoSectorSize != (pos + len - 1) / kIsoSectorSize) {
                throw FormatError("directory record crosses sector boundary in " + dir_label);
            }
            auto rec = ByteReader(r.sub(pos, len));
            std::uint32_t lba = rec.u32le(2);
            std::uint32_t size = rec.u32le(10);
            if (rec.u32be(6) != lba || rec.u32be(14) != size) {
                warnings_.push_back("LE/BE mismatch in directory record of " + dir_label);
            }
            std::uint8_t flags = rec.u8(25);
            std::uint8_t name_len = rec.u8(32);
            if (33u + name_len > len) throw FormatError("record name overflows record in " + dir_label);
            std::string raw = rec.str(33, name_len);
            pos += len;

            if (name_len == 1 && (raw[0] == '\0' || raw[0] == '\1')) {
                if (!first_records) warnings_.push_back("misplaced '.'/'..' record in " + dir_label);
                ++dot_records;
                continue;
            }
            first_records = false;
            if (flags & kFlagMultiExtent) throw FormatError("multi-extent files are not supported: " + dir_label);

            std::string name = raw;
            if (!(flags & kFlagDirectory)) {
                if (auto semi = name.find(';'); semi != std::string::npos) name.resize(semi);
                if (!name.empty() && name.back() == '.') name.pop_back(); // "FILE." form
            }
            if (!is_safe_path_component(name)) {
                throw FormatError("unsafe file name in " + dir_label);
            }
            std::string path = dir.path + "/" + name;
            check_extent(lba, size, path);
            if (entries_.size() >= limits_.max_entries) throw FormatError("too many directory entries");

            bool is_dir = (flags & kFlagDirectory) != 0;
            entries_.push_back({path, lba, size, is_dir});
            if (is_dir) queue.push_back({lba, size, dir.depth + 1, path});
        }
        if (dot_records != 2) warnings_.push_back("directory without exactly two '.'/'..' records: " + dir_label);
    }
    std::sort(entries_.begin(), entries_.end(),
              [](const IsoEntry& a, const IsoEntry& b) { return a.path < b.path; });
}

std::optional<IsoEntry> IsoImage::find(const std::string& path) const {
    std::string want = upper(path);
    if (want.empty() || want[0] != '/') want.insert(want.begin(), '/');
    for (const auto& e : entries_) {
        if (upper(e.path) == want) return e;
    }
    return std::nullopt;
}

IsoFileSource IsoImage::open(const IsoEntry& entry) const {
    if (entry.is_directory) throw FormatError("cannot open a directory as a file: " + entry.path);
    return IsoFileSource(image_, entry);
}

} // namespace ps2
