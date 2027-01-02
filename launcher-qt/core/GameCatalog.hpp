// FR : Catalogue des jeux connus (données JSON, pas de code) : serial → jeu, région, prise en charge.
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace dbzl {

enum class SupportLevel {
    Playable,   // rebuilt by this engine and tested (Budokai 1: JAP, EUR, USA)
    Experimental, // rebuilt, started on a test bench only: offered with that name (DEC-191, Windows)
    Recognized, // identified, not rebuilt: shown as "non pris en charge"
    Unknown     // serial not in the catalogue
};

// FR : versions expérimentales proposées là où elles ont été essayées (Windows).
#ifdef Q_OS_WIN
inline constexpr bool kExperimentalOffered = true;
#else
inline constexpr bool kExperimentalOffered = false;
#endif

struct CatalogVersion {
    QString serial;     // "SLPS-25174"
    QString gameId;     // "budokai1"
    QString title;      // "Dragon Ball Z: Budokai"
    QString localTitle; // title on the disc, may be empty
    QString platform;   // "ps2"
    QString region;     // "Japon"
    QString edition;    // may be empty
    SupportLevel support = SupportLevel::Unknown;
    bool verified = false;     // serial checked on a real disc by this project
    QStringList knownSha256;   // verified dumps (DEC-177)
    QString program;           // SHA-256 of their boot executable: another copy may hold the same game (DEC-220)
    // multi-version install: folder below the data root ("DBZ1/JAP"), used for
    // the installed game, save/<folder> and config/<folder>; empty: the old
    // shared layout. FR : dossier de la version (installation, sauvegardes, réglages).
    QString folder;
    QString windowTitle; // title of the game's window (PS2_RUNNER_TITLE); empty: the default
    QStringList variants; // code variants today's translation adds (DEC-218): a game prepared without them is to be prepared again
    bool legacyData = false; // used the shared save/ and display.ini before DEC-128: copied once into its folders
};

class GameCatalog {
public:
    // The catalogue compiled into the launcher (:/dbzl/games.json).
    static GameCatalog builtin();
    // Parses a catalogue; nullopt + message on any structural error.
    static std::optional<GameCatalog> fromJson(const QByteArray& json, QString* error = nullptr);

    std::optional<CatalogVersion> find(const QString& serial) const;
    const QList<CatalogVersion>& versions() const { return versions_; }
    // One more verified dump of a version (tests: images made on the fly); false if the serial is unknown.
    bool addKnownDump(const QString& serial, const QString& sha256);

    // Region from the product code prefix when the serial is not catalogued
    // (SLPS/SLPM/SCPS… Japon, SLUS/SCUS États-Unis, SLES/SCES Europe, SLKA/SCKA
    // Corée, SCCS Chine); empty if the prefix is not a known one.
    static QString regionFromSerial(const QString& serial);
    // short code used in image names: "jp", "us", "eu", "kr", "cn", "asia" (empty if unknown)
    static QString regionCode(const QString& serial);
    static QString supportName(SupportLevel s);
    // the engine rebuilds it: playable or experimental
    static bool rebuilt(SupportLevel s) { return s == SupportLevel::Playable || s == SupportLevel::Experimental; }
    // a version folder: 1 to 4 segments of letters, digits, '_' or '-', joined by '/'
    static bool validFolder(const QString& folder);

private:
    QList<CatalogVersion> versions_;
};

} // namespace dbzl
