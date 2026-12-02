// FR : Ouverture d'un disque PS2 (ISO) en lecture seule.
#include "iso/ps2_disc.h"

#include "iso/iso9660.hpp"
#include "platform/file.hpp"

#include <cstdio>
#include <exception>
#include <memory>
#include <span>

struct Ps2Disc {
    std::unique_ptr<ps2::ReadOnlyFile> file;
    std::unique_ptr<ps2::IsoImage> iso;
};

extern "C" Ps2Disc* ps2_disc_open(const char* iso_path, char* err, size_t err_size) {
    try {
        auto d = std::make_unique<Ps2Disc>();
        d->file = std::make_unique<ps2::ReadOnlyFile>(iso_path);
        d->iso = std::make_unique<ps2::IsoImage>(*d->file);
        return d.release();
    } catch (const std::exception& e) {
        if (err && err_size) std::snprintf(err, err_size, "%s", e.what());
        return nullptr;
    }
}

extern "C" void ps2_disc_close(Ps2Disc* d) { delete d; }

extern "C" int ps2_disc_find(Ps2Disc* d, const char* path, uint32_t* lsn, uint32_t* size) {
    if (!d || !path) return 0;
    auto e = d->iso->find(path);
    if (!e || e->is_directory) return 0;
    if (lsn) *lsn = e->lba;
    if (size) *size = e->size;
    return 1;
}

extern "C" uint32_t ps2_disc_sectors(Ps2Disc* d) { return d ? d->iso->volume().volume_space_blocks : 0; }

extern "C" int ps2_disc_read(Ps2Disc* d, uint32_t lsn, uint32_t count, uint8_t* out) {
    if (!d || !out) return 0;
    const uint64_t end = uint64_t(lsn) + count;
    if (end > d->iso->volume().volume_space_blocks || uint64_t(end) * ps2::kIsoSectorSize > d->file->size()) return 0;
    try {
        d->file->read_at(uint64_t(lsn) * ps2::kIsoSectorSize, std::span<uint8_t>(out, size_t(count) * ps2::kIsoSectorSize));
    } catch (const std::exception&) {
        return 0;
    }
    return 1;
}
