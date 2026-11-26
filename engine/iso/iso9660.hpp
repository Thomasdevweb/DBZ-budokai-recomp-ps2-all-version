// Read-only ISO 9660 reader for PS2 discs (CD and DVD).
//
// Scope: primary volume descriptor, directory hierarchy, single-extent
// files, 2048-byte logical blocks. PS2 DVDs are ISO 9660 + UDF bridge
// discs; the ISO 9660 view is sufficient to reach every boot-relevant file.
// Not supported (rejected with FormatError): multi-extent files, block
// sizes other than 2048, interleaved files, Joliet/Rock Ridge names.
#pragma once

#include "core/source.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ps2 {

constexpr std::uint32_t kIsoSectorSize = 2048;

struct IsoLimits {
    std::uint32_t max_depth = 32;
    std::size_t max_entries = 1'000'000;
    std::uint32_t max_directory_bytes = 16u * 1024u * 1024u;
};

struct IsoEntry {
    std::string path;      // "/MODULES/PADMAN.IRX" (version suffix ";1" removed)
    std::uint32_t lba = 0; // first logical block
    std::uint32_t size = 0;
    bool is_directory = false;

    std::uint64_t byte_offset() const { return std::uint64_t(lba) * kIsoSectorSize; }
};

struct PrimaryVolume {
    std::string system_id;
    std::string volume_id;
    std::uint32_t volume_space_blocks = 0;
    std::uint16_t logical_block_size = 0;
    std::uint32_t root_lba = 0;
    std::uint32_t root_size = 0;
};

class IsoImage;

// A file inside the image, exposed as a bounded Source.
class IsoFileSource final : public Source {
public:
    IsoFileSource(const Source& image, const IsoEntry& entry) : image_(image), entry_(entry) {}
    std::uint64_t size() const override { return entry_.size; }
    void read_at(std::uint64_t offset, std::span<std::uint8_t> out) const override;

private:
    const Source& image_;
    IsoEntry entry_;
};

class IsoImage {
public:
    // The image source must outlive the IsoImage. Throws FormatError.
    explicit IsoImage(const Source& image, IsoLimits limits = {});

    const PrimaryVolume& volume() const { return pvd_; }
    const std::vector<IsoEntry>& entries() const { return entries_; }
    const std::vector<std::string>& warnings() const { return warnings_; }
    const Source& image() const { return image_; }

    // Case-insensitive lookup ("/system.cnf" matches "/SYSTEM.CNF").
    std::optional<IsoEntry> find(const std::string& path) const;
    IsoFileSource open(const IsoEntry& entry) const;

    // Bytes covered by the volume descriptor (blocks * 2048).
    std::uint64_t volume_bytes() const { return std::uint64_t(pvd_.volume_space_blocks) * kIsoSectorSize; }

private:
    void read_pvd();
    void walk();

    const Source& image_;
    IsoLimits limits_;
    PrimaryVolume pvd_;
    std::vector<IsoEntry> entries_;
    std::vector<std::string> warnings_;
};

// Validates one ISO path component; returns false for empty names, "." and
// "..", separators, NUL/control characters.
bool is_safe_path_component(const std::string& name);

} // namespace ps2
