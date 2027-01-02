// FR : Vérification complète d'une ISO choisie par le joueur : existence, accès, format, SHA-256,
// plateforme, jeu, région, serial, prise en charge. Fonction lente (lecture complète pour le hash) :
// à appeler hors du thread de l'interface.
#pragma once

#include "core/DiscImage.hpp"
#include "core/FileHasher.hpp"
#include "core/GameCatalog.hpp"

#include <QDateTime>
#include <QList>
#include <QString>

#include <atomic>

namespace dbzl {

enum class CheckState { Passed, Warning, Failed, Skipped };

struct ValidationCheck {
    QString id;    // "exists", "readable", "format", "filesystem", "sha256", "platform", "serial", "support"
    QString label; // French, for the screen
    CheckState state = CheckState::Skipped;
    QString detail;
};

enum class Verdict {
    Ready,       // valid PS2 disc of a playable version: DÉCOMPILER offered
    Unsupported, // valid disc, but platform / version / container not supported (explained)
    Invalid,     // missing, unreadable, damaged or not a disc image
    Cancelled
};

struct DiscReport {
    QString path; // absolute, canonical when the file exists
    QString fileName;
    qint64 size = 0;
    QDateTime modified;
    ContainerFormat container = ContainerFormat::Unknown;
    QString volumeId;

    QString platformId, platformName, platformMessage;
    bool platformEnabled = false;

    QString serial, region, title, localTitle, edition, gameId, videoMode, discVersion;
    SupportLevel support = SupportLevel::Unknown;
    bool serialVerified = false;

    QString sha256;
    bool sha256Known = false; // equals a known good dump of the catalogue
    bool sha256FromCache = false;
    bool programKnown = false; // another copy, but the game's program is the verified one (DEC-220)

    QList<ValidationCheck> checks;
    Verdict verdict = Verdict::Invalid;
    QString verdictMessage;

    bool canDecompile() const { return verdict == Verdict::Ready; }
    const ValidationCheck* check(const QString& id) const;
};

QString verdictName(Verdict v);
QString checkStateName(CheckState s);

class IsoManager {
public:
    // hashCachePath: JSON file remembering SHA-256 by (path, size, mtime);
    // empty = no cache.
    IsoManager(GameCatalog catalog, QString hashCachePath);

    // progress reports bytes hashed (the only long step).
    DiscReport inspect(const QString& path, const ProgressFn& progress = {}, const std::atomic_bool* cancel = nullptr) const;

    const GameCatalog& catalog() const { return catalog_; }

private:
    QString cachedHash(const QString& path, qint64 size, qint64 mtimeMs) const;
    void storeHash(const QString& path, qint64 size, qint64 mtimeMs, const QString& sha) const;

    GameCatalog catalog_;
    QString cachePath_;
};

} // namespace dbzl
