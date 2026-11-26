// Loading of the EE boot executable from an ISO (via SYSTEM.CNF BOOT2) or
// from a standalone ELF file. Nothing is executed.
#pragma once

#include "formats/elf.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ps2 {

constexpr std::uint32_t kMaxElfBytes = 32u * 1024u * 1024u;

struct LoadedExecutable {
    std::string name;               // path inside the ISO, or file name
    std::vector<std::uint8_t> bytes; // whole ELF file
    ElfInfo elf;
    std::size_t code_index = 0;     // PT_LOAD segment containing the entry point
    const ElfSegment& code() const { return elf.segments[code_index]; }
};

LoadedExecutable load_executable(const std::filesystem::path& path);

} // namespace ps2
