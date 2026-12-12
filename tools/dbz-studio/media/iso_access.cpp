// FR : Accès en lecture seule à une ISO PS2 (lecteur ISO 9660 du moteur).
#include "iso_access.h"

#include "core/error.hpp"
#include "iso/iso9660.hpp"
#include "platform/file.hpp"

#include <QMutexLocker>

#include <exception>

IsoAccess::IsoAccess() = default;
IsoAccess::~IsoAccess() = default;

bool IsoAccess::open(const QString& isoPath, QString* err) {
    try {
        auto file = std::make_unique<ps2::ReadOnlyFile>(std::filesystem::path(isoPath.toStdU16String()));
        auto iso = std::make_unique<ps2::IsoImage>(*file);
        QMutexLocker lock(&mutex_);
        iso_ = std::move(iso);
        file_ = std::move(file);
        path_ = isoPath;
        return true;
    } catch (const std::exception& e) {
        if (err) *err = QString::fromUtf8(e.what());
        return false;
    }
}

void IsoAccess::close() {
    QMutexLocker lock(&mutex_);
    iso_.reset();
    file_.reset();
    path_.clear();
}

std::vector<IsoFileInfo> IsoAccess::files(const QString& suffix) const {
    std::vector<IsoFileInfo> out;
    QMutexLocker lock(&mutex_);
    if (!iso_) return out;
    for (const auto& e : iso_->entries()) {
        if (e.is_directory) continue;
        QString p = QString::fromStdString(e.path);
        if (p.endsWith(suffix, Qt::CaseInsensitive)) out.push_back({p, e.byte_offset(), e.size});
    }
    return out;
}

QByteArray IsoAccess::read(uint64_t offset, uint32_t len) const {
    QMutexLocker lock(&mutex_);
    if (!file_) return {};
    const uint64_t size = file_->size();
    if (offset >= size) return {};
    if (len > size - offset) len = static_cast<uint32_t>(size - offset);
    QByteArray out(static_cast<qsizetype>(len), Qt::Uninitialized);
    try {
        file_->read_at(offset, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(out.data()), out.size()));
    } catch (const std::exception&) {
        return {};
    }
    return out;
}
