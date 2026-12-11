// FR : Ouverture d'une image disque et reconnaissance de son conteneur (ISO 2048 ou BIN brut 2352).
// The container is found from the bytes, never from the file extension:
//   - Iso2048  : 2048-byte sectors, ISO 9660 volume descriptor "CD001" at sector 16;
//   - RawCd2352: 2352-byte raw CD sectors (sync pattern 00 FF*10 00), mode 1
//                (user data at +16) or mode 2 form 1 (+24), exposed as a
//                2048-byte logical view so the ISO 9660 reader can parse it;
//   - Unknown  : anything else (GameCube / Xbox discs are recognised by the
//                platform probes on the raw bytes).
#pragma once

#include "core/source.hpp"
#include "iso/iso9660.hpp"

#include <QString>

#include <memory>

namespace ps2 {
class ReadOnlyFile;
}

namespace dbzl {

enum class ContainerFormat { Unknown, Iso2048, RawCd2352 };
QString containerName(ContainerFormat f);

// 2048-byte user-data view of a raw 2352-byte CD image.
class RawCdSource final : public ps2::Source {
public:
    RawCdSource(const ps2::Source& raw, std::uint32_t dataOffset);
    std::uint64_t size() const override { return sectors_ * 2048u; }
    void read_at(std::uint64_t offset, std::span<std::uint8_t> out) const override;

private:
    const ps2::Source& raw_;
    std::uint32_t dataOffset_;
    std::uint64_t sectors_;
};

class DiscImage {
public:
    ~DiscImage();
    DiscImage(const DiscImage&) = delete;
    DiscImage& operator=(const DiscImage&) = delete;

    // Opens read only. nullptr + message if the file cannot be opened.
    static std::unique_ptr<DiscImage> open(const QString& path, QString* error);

    ContainerFormat format() const { return format_; }
    const ps2::Source& raw() const;
    // 2048-byte logical view (the file itself, or the raw CD adapter); nullptr for Unknown.
    const ps2::Source* logical() const;
    // ISO 9660 file system of the logical view, parsed on first use; nullptr
    // if absent or invalid (isoError() says why).
    const ps2::IsoImage* iso() const;
    const QString& isoError() const { return isoError_; }

    // Bounded read of the raw bytes; false if out of the file.
    bool readRaw(std::uint64_t offset, std::span<std::uint8_t> out) const;

private:
    DiscImage() = default;
    std::unique_ptr<ps2::ReadOnlyFile> file_;
    std::unique_ptr<RawCdSource> rawView_;
    ContainerFormat format_ = ContainerFormat::Unknown;
    mutable std::unique_ptr<ps2::IsoImage> iso_;
    mutable bool isoTried_ = false;
    mutable QString isoError_;
};

} // namespace dbzl
