// FR : Données du jeu pour DBZ Studio : ISO en lecture seule, archives AFS, catalogue des textures et des modèles (DEC-102).
// Game data read by DBZ Studio (DEC-102): the user's ISO (read only, never
// written), its AFS archives, and the catalogue of textures (#AMT, on their
// own or inside other files) and models (#AMO, on their own or in #AMB).
#pragma once

#include <QByteArray>
#include <QCache>
#include <QImage>
#include <QMutex>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

extern "C" {
#include "dbz_budokai/assets/dbz_amo.h"
#include "dbz_budokai/assets/dbz_amt.h"
}

namespace ps2 {
class ReadOnlyFile;
class IsoImage;
} // namespace ps2

struct AfsEntryInfo {
    quint32 offset = 0, size = 0;
    QString sig; // "#AMT", "IECS", hex of the first bytes...
};

struct AfsInfo {
    QString path; // "/USR/DATA_JP.AFS"
    quint32 lba = 0, size = 0;
    std::vector<AfsEntryInfo> entries;
};

struct TexRef {
    int arch = 0, entry = 0;
    quint32 arcOff = 0;   // offset of the #AMT inside the entry
    quint32 index = 0;    // texture in the #AMT
    DbzAmtTex t{};
    quint64 name = 0;     // texture pack name, 0 if not computable
    QString label() const;
    QString fileStem() const; // "<name>_e0006_t000" or "e0006_0x1234_t000"
};

struct ModelRef {
    int arch = 0, entry = 0;
    quint32 off = 0, size = 0; // the #AMO inside the entry (a bundle's file) or the whole entry
    int bundleFile = -1;       // index in the #AMB, -1 if the entry itself
    bool valid = false;        // structure read
    DbzAmo amo{};
    QString label() const;
};

class GameData {
public:
    GameData();
    ~GameData();

    // Opens an ISO (read only); false and a message on error.
    bool open(const QString& isoPath, QString* err);
    bool isOpen() const { return iso_ != nullptr; }
    QString isoPath() const { return isoPath_; }
    QString bootName() const { return boot_; }
    QString volumeId() const { return volume_; }

    const std::vector<AfsInfo>& archives() const { return archives_; }
    int archiveIndex(const QString& path) const;
    // Bytes of an entry (cached); empty on error.
    QByteArray entry(int arch, int entry) const;

    // Catalogue: every texture and model of every archive (reads the
    // entries once). progress(done, total); cancel stops it early.
    void buildCatalogue(const std::function<void(int, int)>& progress, const std::atomic<bool>* cancel);
    bool catalogued() const { return catalogued_; }
    const std::vector<TexRef>& textures() const { return textures_; }
    const std::vector<ModelRef>& models() const { return models_; }

    // A texture as an image: usual alpha (0..255).
    QImage textureImage(const TexRef& r) const;

private:
    std::unique_ptr<ps2::ReadOnlyFile> file_;
    std::unique_ptr<ps2::IsoImage> iso_;
    QString isoPath_, boot_, volume_;
    std::vector<AfsInfo> archives_;
    std::vector<TexRef> textures_;
    std::vector<ModelRef> models_;
    bool catalogued_ = false;
    mutable QMutex mutex_;
    mutable QCache<qint64, QByteArray> cache_;
    QByteArray readRaw(int arch, int entry) const;
};

// Data folder shared with the launcher and the game (SDL_GetPrefPath("",
// "dbz-budokai-recomp"): ~/.local/share/dbz-budokai-recomp on Linux,
// %APPDATA%\dbz-budokai-recomp on Windows) and its parts.
QString studioDataDir();
QString studioModsDir();
QString studioExportDir();
// The ISO chosen in the launcher (launcher.ini "iso="), empty if none.
QString launcherIso();
