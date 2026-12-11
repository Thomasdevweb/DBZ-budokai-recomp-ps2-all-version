// FR : Détection de la plateforme d'un disque par signatures et structures internes (jamais par l'extension).
// Each platform has a probe. Only enabled platforms can go further than
// detection (today: PlayStation 2). Disabled probes exist so the launcher can
// say "this is a GameCube disc, not supported" instead of "unknown file".
//
// Evidence used:
//   PS2      : ISO 9660, SYSTEM.CNF with BOOT2, boot file present, ELF32 MIPS
//   PS1      : ISO 9660, SYSTEM.CNF with BOOT (no BOOT2), or PSX.EXE at the root
//   PS3      : ISO 9660 with /PS3_DISC.SFB (magic ".SFB")
//   GameCube : magic 0xC2339F3D at offset 0x1C of the disc header (Wii: 0x5D1C9EA3 at 0x18)
//   Xbox     : XDVDFS magic "MICROSOFT*XBOX*MEDIA" at 0x10000 from the start of
//              the game partition (offset 0, XGD1 0x18300000, XGD2 0xFD90000, XGD3 0x2080000)
#pragma once

#include "core/DiscImage.hpp"

#include <QList>
#include <QMap>
#include <QString>

#include <memory>
#include <optional>

namespace dbzl {

enum class Confidence { None = 0, Possible = 1, Certain = 2 };

struct PlatformMatch {
    QString id;   // "ps2"
    QString name; // "PlayStation 2"
    Confidence confidence = Confidence::None;
    bool enabled = false;       // the launcher can rebuild games of this platform
    QString evidence;           // what was found, for the user and the logs
    QMap<QString, QString> facts; // PS2: serial, bootPath, version, videoMode
};

class PlatformProbe {
public:
    virtual ~PlatformProbe() = default;
    virtual QString id() const = 0;
    virtual QString name() const = 0;
    virtual bool enabled() const = 0;
    // Confidence None = not this platform.
    virtual PlatformMatch probe(const DiscImage& disc) const = 0;
};

struct DetectionResult {
    std::optional<PlatformMatch> best; // highest confidence, if any is above None
    QList<PlatformMatch> matches;      // every probe that found something
    bool ambiguous = false;            // two different platforms at the same best confidence
    QString message;                   // explanation in French
};

class PlatformDetector {
public:
    PlatformDetector(); // all built-in probes; only PS2 enabled
    void addProbe(std::unique_ptr<PlatformProbe> p);
    DetectionResult detect(const DiscImage& disc) const;
    QList<const PlatformProbe*> probes() const;

private:
    QList<std::shared_ptr<PlatformProbe>> probes_;
};

} // namespace dbzl
