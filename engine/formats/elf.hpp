// ELF32 little-endian MIPS executables (EE main executables and IRX headers).
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ps2 {

struct ElfSegment {
    std::uint32_t type = 0;
    std::uint32_t offset = 0;
    std::uint32_t vaddr = 0;
    std::uint32_t file_size = 0;
    std::uint32_t mem_size = 0;
    std::uint32_t flags = 0;
};

struct ElfSection {
    std::string name;
    std::uint32_t type = 0;
    std::uint32_t flags = 0;
    std::uint32_t addr = 0;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
};

struct ElfInfo {
    std::uint16_t type = 0;    // 2 = EXEC
    std::uint16_t machine = 0; // 8 = MIPS
    std::uint32_t entry = 0;
    std::uint32_t flags = 0;
    bool is_r5900 = false;     // EF_MIPS_MACH == 5900 (Emotion Engine)
    std::vector<ElfSegment> segments;
    std::vector<ElfSection> sections;
    std::size_t symbol_count = 0; // entries in .symtab (excluding null symbol)
};

constexpr std::uint32_t kPtLoad = 1;

// Parses headers and validates every table and loadable segment against the
// buffer size. Throws FormatError on malformed input.
ElfInfo parse_elf(std::span<const std::uint8_t> data);

} // namespace ps2
