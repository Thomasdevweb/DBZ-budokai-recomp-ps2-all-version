// Builds small synthetic ISO 9660 images in memory for tests. Exposes the
// raw layout so tests can corrupt specific fields.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace testiso {

struct File {
    std::string dir;  // "" for root, else one level: "MODULES"
    std::string name; // ISO name without ";1"
    std::vector<std::uint8_t> data;
};

struct Layout {
    std::vector<std::uint8_t> image;
    std::uint32_t root_lba = 0;
    // Byte offset (in image) of each file's directory record, by file index.
    std::vector<std::size_t> record_offsets;
    std::vector<std::uint32_t> file_lbas;
    std::size_t subdir_record_offset = 0; // record of the subdirectory in root (0 if none)
};

// At most one subdirectory level (enough for PS2 discs' layout).
Layout build(const std::vector<File>& files, const std::string& system_id = "PLAYSTATION");

std::vector<std::uint8_t> bytes(const std::string& s);

void put_u32_both(std::vector<std::uint8_t>& img, std::size_t off, std::uint32_t v);

} // namespace testiso
