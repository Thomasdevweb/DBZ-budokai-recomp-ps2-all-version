// Safe extraction of ISO files to a host directory with a verifiable
// manifest. The source image is never written to; existing output files are
// never overwritten.
#pragma once

#include "iso/iso9660.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace ps2 {

struct ExtractedFile {
    std::string iso_path;
    std::filesystem::path host_path;
    std::uint32_t lba = 0;
    std::uint32_t size = 0;
    std::string sha256;
};

// Maps an ISO path to a host path below root. Throws FormatError if any
// component is unsafe or if the result would escape root.
std::filesystem::path safe_output_path(const std::filesystem::path& root, const std::string& iso_path);

// Extracts every file of the image below root/files (root is created if
// missing; must be empty or absent). Returns the manifest.
std::vector<ExtractedFile> extract_all(const IsoImage& iso, const std::filesystem::path& root);

// Writes manifest.json (paths, offsets, sizes, hashes) into root.
void write_manifest(const std::vector<ExtractedFile>& files, const std::filesystem::path& root);

// DEC-140: the disc as a folder the runtime reads instead of the image
// (ps2_disc_open accepts the folder). Every file of the image sits at its
// own path below root (root/DATA.AFS, root/MODULES/...), plus two files whose
// names cannot be ISO 9660 names ('-'):
//   ps2-disc.idx  text index: the files (path, first sector, size) and how
//                 each sector of the volume is served (a file's whole
//                 sectors, a sector stored in ps2-disc.rest, or zeros);
//   ps2-disc.rest the other non-zero sectors (system area, volume
//                 descriptors, directories, the last partial sector of each
//                 file), 2048 bytes each.
// Sectors read from the folder are byte for byte those of the image.
constexpr const char* kDiscIndexName = "ps2-disc.idx";
constexpr const char* kDiscRestName = "ps2-disc.rest";

struct DiscFolderStats {
    std::uint64_t files = 0, file_bytes = 0;
    std::uint64_t file_sectors = 0, rest_sectors = 0, zero_sectors = 0;
};

// root must be absent or empty. `stamp` (one line, the caller's identity of
// the image) is written into the index. Throws FormatError / IoError.
DiscFolderStats extract_disc_folder(const IsoImage& iso, const std::filesystem::path& root, const std::string& stamp);

} // namespace ps2
