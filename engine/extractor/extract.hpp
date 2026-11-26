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

} // namespace ps2
