// FR : Compte du site (DEC-217) : clé du lanceur gardée sur ce PC, lecture des réponses du site, choix à faire pour chaque mod.
// No network here (ui/SiteClient.cpp does it). The launcher never sees the
// player's password: the site gives it a key once the player has accepted a
// code (docs of the API: inc/API.md on the site). The memory cards stay on
// this computer: nothing here reads or sends them.
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace dbzl {

struct SiteMod {
    QString id, name, version, author, description, game, sha256, url;
    qint64 size = 0;
    std::optional<bool> active; // the player's choice on the site; nullopt: never chosen
};

struct SiteLink {
    QString device; // secret, kept in memory only
    QString code;   // "BCDF-GHJK", shown to the player
    QString url;    // page to open, with the code
    int seconds = 900, interval = 3;
};

// What the two sides knew of a mod when they last agreed.
struct SiteModState {
    std::optional<bool> active;
    QString sha256; // the archive installed from the site, "" if it did not come from there
};

enum class SiteModStep {
    None,
    Install, // chosen on the site, not here yet
    Replace, // installed from the site, which now has another version
    SwitchOn,
    SwitchOff,
    Tell // the last change was made here: the site is told
};

class SiteAccount {
public:
    // file: <root>/Library/site.json
    explicit SiteAccount(QString file);

    bool connected() const { return !token_.isEmpty(); }
    QString token() const { return token_; }
    QString userName() const { return user_; }
    bool connect(const QString& token, const QString& user, QString* error = nullptr);
    // Forgets the key and the name; the mods stay installed.
    bool disconnect(QString* error = nullptr);

    SiteModState mod(const QString& id) const { return mods_.value(id); }
    bool setMod(const QString& id, const SiteModState& s, QString* error = nullptr);

    // ---- the site's answers; nullopt / empty + error when they are not what is expected
    static std::optional<SiteLink> parseLink(const QByteArray& json, const QString& site);
    static std::optional<QList<SiteMod>> parseMods(const QByteArray& json, const QString& site);
    static bool validToken(const QString& s);

    // here: nullopt when the mod is not installed, else whether it is on
    static SiteModStep step(const SiteMod& onSite, std::optional<bool> here, const SiteModState& known);
    // size and SHA-256 of a downloaded archive
    static bool checkArchive(const QString& path, const SiteMod& m, QString* error);
    // {"earned": {"<id>": "<UTC date>"}}
    static QByteArray trophiesBody(const QHash<QString, QDateTime>& earned);
    // "PC Windows 11", "Steam Deck": no name of the computer or of its user
    static QString deviceName();

private:
    bool save(QString* error) const;
    QString file_, token_, user_;
    QHash<QString, SiteModState> mods_;
};

} // namespace dbzl
