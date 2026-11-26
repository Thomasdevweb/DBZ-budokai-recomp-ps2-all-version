// AFS archives (CRI Middleware container): "AFS\0", entry count, then
// (offset, size) pairs; an optional name table may follow the entry table.
#pragma once

#include "core/source.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ps2 {

struct AfsEntry {
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    std::string name; // empty when the archive has no name table
};

struct AfsArchive {
    std::vector<AfsEntry> entries;
    bool has_name_table = false;
};

constexpr std::uint32_t kAfsMaxEntries = 1'000'000;

bool is_afs(const Source& src);

// Throws FormatError if the header is invalid or any entry lies outside the
// archive.
AfsArchive parse_afs(const Source& src);

// Short signature of a data blob: printable 4-char tag ("#AMT", "IECS") or
// hex of the first 4 bytes ("80000020"); "(empty)" for zero-sized entries.
std::string signature_of(const Source& src, std::uint64_t offset, std::uint32_t size);

} // namespace ps2
