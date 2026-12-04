// FR : Mods dans DBZ Studio : liste, état activé (mods.ini), lecture et écriture de mod.json validé par l'analyseur du jeu (DEC-101).
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

struct ModPatchRow {
    QString address, type = QStringLiteral("u32"), value, when = QStringLiteral("always");
    QString ifAddress, ifType, ifEquals, comment;
};

struct ModFileRow {
    QString archive = QStringLiteral("/USR/DATA_JP.AFS");
    quint32 entry = 0;
    QString file;
};

struct ModDraft {
    QString id, name, version = QStringLiteral("1.0"), author, description;
    QString game = QStringLiteral("SLPS-25174");
    QString scope = QStringLiteral("launcher");
    bool enabledByDefault = false;
    QString textures; // folder in the mod, empty if none
    QList<ModPatchRow> patches;
    QList<ModFileRow> files;

    QByteArray toJson() const;
    // Fills from a mod.json text; false and a message if it is not valid.
    bool fromJson(const QByteArray& text, QString* err);
};

struct ModEntry {
    QString id, name, version, scope, root, description;
    bool zipped = false, legacy = false, enabled = false;
    int patches = 0, files = 0;
    bool hasTextures = false;
};

class ModStore {
public:
    explicit ModStore(QString modsDir);
    QString dir() const { return dir_; }
    QString statePath() const;
    // Scans the folder (same rules as the launcher and the game).
    QList<ModEntry> list(QString* log = nullptr) const;
    // mods.ini written with every listed mod's state, `id` set to `on`.
    bool setEnabled(const QString& id, bool on, QString* err) const;
    // Checks the draft with the game's parser, then writes <dir>/<id>/mod.json.
    bool save(const ModDraft& d, QString* err) const;
    bool load(const QString& id, ModDraft* d, QString* err) const;
    QString modPath(const QString& id) const { return dir_ + QLatin1Char('/') + id; }
    // A folder name the game accepts as an id (a-z 0-9 . _ -).
    static QString makeId(const QString& from);
    static bool validate(const QByteArray& json, QString* err);

private:
    QString dir_;
};
