// Game analysis report: combines ISO, SYSTEM.CNF, ELF and archive parsers
// into one structured result, serialisable to JSON. Shared by the CLI and,
// later, the launcher.
#pragma once

#include "formats/elf.hpp"
#include "formats/system_cnf.hpp"
#include "iso/iso9660.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ps2 {

struct AnalyzeOptions {
    bool hash_image = false; // SHA-256 of the whole image (reads every byte)
};

struct FileReport {
    IsoEntry entry;
    std::string kind;      // boot-executable, elf, iop-module, afs-archive, boot-config, unknown
    std::string signature; // first 4 bytes (see signature_of)
};

struct AfsReport {
    std::string iso_path;
    std::size_t entries = 0;
    std::size_t non_empty = 0;
    bool has_name_table = false;
    std::vector<std::pair<std::string, std::size_t>> signatures; // sorted by count desc
    std::string error; // non-empty if parsing failed
};

struct ElfReport {
    std::string iso_path;
    ElfInfo info;
};

struct GameReport {
    std::string image_path;
    std::uint64_t image_size = 0;
    std::string image_sha256; // empty unless requested
    PrimaryVolume volume;
    std::vector<std::string> warnings;
    std::optional<SystemCnf> system_cnf;
    std::vector<FileReport> files;
    std::uint64_t file_bytes = 0;
    std::optional<ElfReport> boot_elf;
    std::vector<ElfReport> iop_modules;
    std::vector<AfsReport> archives;
};

GameReport analyze_image(const Source& image, const std::string& image_path, const AnalyzeOptions& opt);
std::string report_to_json(const GameReport& r);

} // namespace ps2
