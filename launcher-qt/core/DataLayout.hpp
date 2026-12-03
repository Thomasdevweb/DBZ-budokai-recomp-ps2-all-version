// FR : Emplacements des données du lanceur (dossier par utilisateur, DEC-092 / DEC-093).
// Where the launcher keeps its data. The root is the per-user folder the SDL
// launcher already uses (DEC-092), so both launchers share saves and settings:
//   Linux / Steam Deck : $XDG_DATA_HOME/dbz-budokai-recomp (~/.local/share/...)
//   Windows            : %APPDATA%\dbz-budokai-recomp
// DBZ_LAUNCHER_DATA overrides the root (tests, portable installs).
// The Qt launcher writes only below <root>/Library.
#pragma once

#include <QString>

namespace dbzl {

class DataLayout {
public:
    explicit DataLayout(QString root);
    static DataLayout fromEnvironment();

    const QString& root() const { return root_; }
    QString library() const;      // <root>/Library
    QString libraryIndex() const; // <root>/Library/library.json
    QString games() const;        // <root>/Library/Games
    QString covers() const;       // <root>/Library/covers (player's cover images)
    QString cache() const;
    QString backups() const;
    QString temporary() const;
    QString logs() const;
    QString settingsFile() const; // <root>/Library/settings.json
    QString lockFile() const;     // <root>/Library/.build.lock (one heavy job at a time)

    // Creates the folders above (not the root's other content). False + error on failure.
    bool ensure(QString* error) const;

private:
    QString root_;
};

} // namespace dbzl
