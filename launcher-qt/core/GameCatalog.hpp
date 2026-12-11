// FR : Catalogue des jeux connus (données JSON, pas de code) : serial → jeu, région, prise en charge.
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace dbzl {

enum class SupportLevel {
    Playable,   // rebuilt by this engine and tested (today only SLPS-25174)
    Recognized, // identified, not rebuilt: shown as "non pris en charge"
    Unknown     // serial not in the catalogue
};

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
    QStringList knownSha256;   // known good dumps (information only)
    // multi-version install: folder below the data root ("DBZ1/JAP"), used for
    // the installed game, save/<folder> and config/<folder>; empty: the old
    // shared layout. FR : dossier de la version (installation, sauvegardes, réglages).
    QString folder;
    QString windowTitle; // title of the game's window (PS2_RUNNER_TITLE); empty: the default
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

    // Region from the product code prefix when the serial is not catalogued
    // (SLPS/SLPM/SCPS… Japon, SLUS/SCUS États-Unis, SLES/SCES Europe, SLKA/SCKA
    // Corée, SCCS Chine); empty if the prefix is not a known one.
    static QString regionFromSerial(const QString& serial);
    // short code used in image names: "jp", "us", "eu", "kr", "cn", "asia" (empty if unknown)
    static QString regionCode(const QString& serial);
    static QString supportName(SupportLevel s);
    // a version folder: 1 to 4 segments of letters, digits, '_' or '-', joined by '/'
    static bool validFolder(const QString& folder);

private:
    QList<CatalogVersion> versions_;
};

} // namespace dbzl
