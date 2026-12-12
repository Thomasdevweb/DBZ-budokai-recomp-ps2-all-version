// FR : Accès en lecture seule aux fichiers d'une ISO PS2 pour les pages médias (lectures partielles, sûres entre fils).
// Read-only access to the files of a PS2 ISO for the media pages: partial
// reads (an ADX header, an SFD packet) that GameData::entry (whole entries)
// does not offer. Uses the engine's ISO 9660 reader; reads are serialised
// (one host file shared by the worker threads). The ISO is never written.
#pragma once

#include <QByteArray>
#include <QMutex>
#include <QString>

#include <cstdint>
#include <memory>
#include <vector>

namespace ps2 {
class ReadOnlyFile;
class IsoImage;
} // namespace ps2

struct IsoFileInfo {
    QString path; // "/USR/OPENING.SFD"
    uint64_t offset = 0; // byte offset in the image
    uint32_t size = 0;
};

class IsoAccess {
public:
    IsoAccess();
    ~IsoAccess();
    bool open(const QString& isoPath, QString* err);
    void close();
    bool isOpen() const { return iso_ != nullptr; }
    QString path() const { return path_; }
    // Files whose name ends with suffix (case ignored), e.g. ".SFD".
    std::vector<IsoFileInfo> files(const QString& suffix) const;
    // Bytes [offset, offset + len) of the image, clipped to its end; empty on error.
    QByteArray read(uint64_t offset, uint32_t len) const;

private:
    std::unique_ptr<ps2::ReadOnlyFile> file_;
    std::unique_ptr<ps2::IsoImage> iso_;
    QString path_;
    mutable QMutex mutex_;
};
