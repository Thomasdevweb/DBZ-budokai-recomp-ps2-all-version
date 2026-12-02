// FR : Lecture des archives AFS du jeu.
#include "formats/afs.hpp"

#include "core/byte_reader.hpp"

#include <array>
#include <cstdio>

namespace ps2 {
namespace {

constexpr std::uint32_t kNameRecordSize = 48;
constexpr std::uint32_t kNameLength = 32;

bool printable_tag(const std::array<std::uint8_t, 4>& b) {
    for (auto c : b) {
        if (c < 0x20 || c > 0x7e) return false;
    }
    return true;
}

} // namespace

bool is_afs(const Source& src) {
    if (src.size() < 8) return false;
    auto h = src.read_vec(0, 4);
    return h[0] == 'A' && h[1] == 'F' && h[2] == 'S' && h[3] == 0;
}

AfsArchive parse_afs(const Source& src) {
    if (!is_afs(src)) throw FormatError("not an AFS archive");
    auto head = src.read_vec(0, 8);
    std::uint32_t count = ByteReader(head).u32le(4);
    if (count > kAfsMaxEntries) throw FormatError("AFS entry count too large");
    // Entry table plus the (name table offset, size) pair that follows it.
    std::uint64_t table_bytes = std::uint64_t(count) * 8 + 8;
    if (!src.contains(8, table_bytes)) throw FormatError("AFS entry table truncated");
    auto table = src.read_vec(8, static_cast<std::size_t>(table_bytes));
    ByteReader t(table);

    AfsArchive afs;
    afs.entries.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        AfsEntry e{t.u32le(std::size_t(i) * 8), t.u32le(std::size_t(i) * 8 + 4), {}};
        if (e.size && !src.contains(e.offset, e.size)) {
            throw FormatError("AFS entry " + std::to_string(i) + " outside archive");
        }
        afs.entries.push_back(e);
    }

    std::uint32_t names_off = t.u32le(std::size_t(count) * 8);
    std::uint32_t names_size = t.u32le(std::size_t(count) * 8 + 4);
    if (names_off != 0 && names_size >= std::uint64_t(count) * kNameRecordSize &&
        src.contains(names_off, names_size)) {
        auto names = src.read_vec(names_off, std::size_t(count) * kNameRecordSize);
        for (std::uint32_t i = 0; i < count; ++i) {
            std::string n;
            for (std::uint32_t k = 0; k < kNameLength; ++k) {
                std::uint8_t c = names[std::size_t(i) * kNameRecordSize + k];
                if (c == 0) break;
                n.push_back(static_cast<char>(c));
            }
            afs.entries[i].name = n;
        }
        afs.has_name_table = true;
    }
    return afs;
}

std::string signature_of(const Source& src, std::uint64_t offset, std::uint32_t size) {
    if (size == 0) return "(empty)";
    if (size < 4) return "(tiny)";
    auto v = src.read_vec(offset, 4);
    std::array<std::uint8_t, 4> b{v[0], v[1], v[2], v[3]};
    if (printable_tag(b)) return std::string(b.begin(), b.end());
    char buf[9];
    std::snprintf(buf, sizeof buf, "%02x%02x%02x%02x", b[0], b[1], b[2], b[3]);
    return buf;
}

} // namespace ps2
