// FR : Image disque : conteneur reconnu par son contenu.
#include "core/DiscImage.hpp"

#include "core/error.hpp"
#include "platform/file.hpp"

#include <QStringDecoder>

#include <array>
#include <cstring>
#include <exception>

namespace dbzl {

namespace {
constexpr std::uint32_t kRawSector = 2352;
constexpr std::array<std::uint8_t, 12> kSync = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};

bool hasVolumeDescriptor(const ps2::Source& s) {
    std::array<std::uint8_t, 6> pvd{};
    if (!s.contains(16ull * 2048ull, pvd.size())) return false;
    try {
        s.read_at(16ull * 2048ull, pvd);
    } catch (const std::exception&) {
        return false;
    }
    return pvd[0] == 1 && std::memcmp(pvd.data() + 1, "CD001", 5) == 0;
}
} // namespace

namespace {
std::uint32_t be32(std::span<const std::uint8_t> b, std::size_t o) {
    return (std::uint32_t(b[o]) << 24) | (std::uint32_t(b[o + 1]) << 16) | (std::uint32_t(b[o + 2]) << 8) | b[o + 3];
}
} // namespace

std::optional<GameCubeHeader> parseGameCubeHeader(std::span<const std::uint8_t> boot, std::span<const std::uint8_t> bi2) {
    if (boot.size() < 0x440 || be32(boot, 0x1C) != 0xC2339F3Du) return std::nullopt;
    for (std::size_t i = 0; i < 6; ++i) {
        const std::uint8_t c = boot[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return std::nullopt;
    }
    GameCubeHeader h;
    h.gameId = QString::fromLatin1(reinterpret_cast<const char*>(boot.data()), 6);
    h.gameCode = h.gameId.left(4);
    h.maker = h.gameId.mid(4, 2);
    h.discNumber = boot[6];
    h.version = boot[7];
    std::size_t n = 0;
    while (n < 0x3E0 && boot[0x20 + n]) ++n;
    const QByteArray raw(reinterpret_cast<const char*>(boot.data() + 0x20), qsizetype(n));
    QStringDecoder sjis("Shift_JIS");
    const QString title = sjis.isValid() && h.gameCode.endsWith(QLatin1Char('J')) ? sjis.decode(raw) : QString();
    h.title = (title.isEmpty() || title.contains(QChar::ReplacementCharacter) ? QString::fromLatin1(raw) : title).trimmed();
    if (bi2.size() >= 0x1C) {
        const std::uint32_t r = be32(bi2, 0x18);
        if (r <= 2) h.region = int(r);
    }
    return h;
}

QString gameCubeRegionName(const GameCubeHeader& h) {
    int r = h.region;
    if (r < 0 && h.gameCode.size() == 4) {
        const QChar c = h.gameCode.at(3);
        if (c == QLatin1Char('J')) r = 0;
        else if (c == QLatin1Char('E')) r = 1;
        else if (QStringLiteral("PDFSIUXY").contains(c)) r = 2;
    }
    switch (r) {
    case 0: return QStringLiteral("Japon");
    case 1: return QStringLiteral("États-Unis");
    case 2: return QStringLiteral("Europe");
    default: return {};
    }
}

QString containerName(ContainerFormat f) {
    switch (f) {
    case ContainerFormat::Iso2048: return QStringLiteral("ISO 9660 (secteurs de 2048 octets)");
    case ContainerFormat::RawCd2352: return QStringLiteral("image CD brute BIN/IMG (secteurs de 2352 octets)");
    case ContainerFormat::Unknown: return QStringLiteral("format inconnu");
    }
    return QStringLiteral("format inconnu");
}

RawCdSource::RawCdSource(const ps2::Source& raw, std::uint32_t dataOffset)
    : raw_(raw), dataOffset_(dataOffset), sectors_(raw.size() / kRawSector) {}

void RawCdSource::read_at(std::uint64_t offset, std::span<std::uint8_t> out) const {
    if (!contains(offset, out.size())) throw ps2::FormatError("raw CD read out of bounds");
    std::size_t done = 0;
    while (done < out.size()) {
        const std::uint64_t pos = offset + done;
        const std::uint64_t sector = pos / 2048u;
        const std::uint32_t within = static_cast<std::uint32_t>(pos % 2048u);
        const std::size_t n = std::min<std::size_t>(out.size() - done, 2048u - within);
        raw_.read_at(sector * kRawSector + dataOffset_ + within, out.subspan(done, n));
        done += n;
    }
}

DiscImage::~DiscImage() = default;

std::unique_ptr<DiscImage> DiscImage::open(const QString& path, QString* error) {
    std::unique_ptr<DiscImage> d(new DiscImage);
    try {
        d->file_ = std::make_unique<ps2::ReadOnlyFile>(std::filesystem::path(path.toStdU16String()));
    } catch (const std::exception& e) {
        if (error) *error = QStringLiteral("ouverture impossible : %1").arg(QString::fromUtf8(e.what()));
        return nullptr;
    }
    const ps2::Source& f = *d->file_;
    if (f.size() >= 0x460) {
        std::array<std::uint8_t, 0x460> head{};
        try {
            f.read_at(0, head);
            d->gameCube_ = parseGameCubeHeader(std::span<const std::uint8_t>(head.data(), 0x440),
                                               std::span<const std::uint8_t>(head.data() + 0x440, 0x20));
        } catch (const std::exception&) {
        }
    }
    if (hasVolumeDescriptor(f)) {
        d->format_ = ContainerFormat::Iso2048;
    } else if (f.size() >= 17ull * kRawSector && f.size() % kRawSector == 0) {
        std::array<std::uint8_t, 16> head{};
        f.read_at(0, head);
        if (std::memcmp(head.data(), kSync.data(), kSync.size()) == 0 && (head[15] == 1 || head[15] == 2)) {
            d->rawView_ = std::make_unique<RawCdSource>(f, head[15] == 1 ? 16u : 24u);
            if (hasVolumeDescriptor(*d->rawView_)) d->format_ = ContainerFormat::RawCd2352;
            else d->rawView_.reset();
        }
    }
    return d;
}

const ps2::Source& DiscImage::raw() const { return *file_; }

const ps2::Source* DiscImage::logical() const {
    switch (format_) {
    case ContainerFormat::Iso2048: return file_.get();
    case ContainerFormat::RawCd2352: return rawView_.get();
    case ContainerFormat::Unknown: return nullptr;
    }
    return nullptr;
}

const ps2::IsoImage* DiscImage::iso() const {
    if (!isoTried_) {
        isoTried_ = true;
        if (const ps2::Source* s = logical()) {
            try {
                iso_ = std::make_unique<ps2::IsoImage>(*s);
            } catch (const std::exception& e) {
                isoError_ = QString::fromUtf8(e.what());
            }
        } else {
            isoError_ = QStringLiteral("pas de système de fichiers ISO 9660");
        }
    }
    return iso_.get();
}

bool DiscImage::readRaw(std::uint64_t offset, std::span<std::uint8_t> out) const {
    if (!file_->contains(offset, out.size())) return false;
    try {
        file_->read_at(offset, out);
    } catch (const std::exception&) {
        return false;
    }
    return true;
}

} // namespace dbzl
