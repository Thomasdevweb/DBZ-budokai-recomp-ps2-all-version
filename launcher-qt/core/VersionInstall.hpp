// FR : Plusieurs versions d'un jeu installées côte à côte (DEC-128) : dossier d'installation,
// sauvegardes et réglages propres à chaque version (DBZ1/JAP, DBZ1/EUR, DBZ1/USA).
//
// Several versions of a game installed side by side (DEC-128). A catalogued
// version with a folder (games.json "folder", e.g. "DBZ1/EUR") gets, below
// the data root:
//   <folder>/                 the installed game: native library, image.bin,
//                             recomp.json and version.json (which project)
//   save/<folder>/            its memory card (PS2_RUNNER_MC_DIR)
//   config/<folder>/          its display.ini (PS2_RUNNER_DISPLAY)
// The project workspace (Library/Games/<id>) stays the place where the game
// is decompiled and rebuilt; installing copies its three output files, only
// when they changed. The version that used the old shared layout (games.json
// "legacyData", the Japanese one) gets the old save/ files and display.ini
// copied once into its own folders; the originals are left in place (the
// SDL launcher still uses them). Nothing is ever deleted here.
#pragma once

#include "core/DataLayout.hpp"
#include "core/GameCatalog.hpp"
#include "core/GameManager.hpp"

#include <QString>

namespace dbzl {

struct VersionPaths {
    QString install; // <root>/<folder>
    QString save;    // <root>/save/<folder>
    QString config;  // <root>/config/<folder>
    QString display() const { return config + QStringLiteral("/display.ini"); }
};

// The folders of a version ("DBZ1/JAP"); empty paths when the folder is not valid.
VersionPaths versionPaths(const DataLayout& layout, const QString& folder);

struct InstallResult {
    bool ok = false;
    int copied = 0; // files copied (0: the installed copy was already up to date)
    QString error;
};

// Copies the game library (gameLibName()), source/image.bin and
// source/recomp.json of a decompiled project into paths.install when the
// installed file is missing or differs (size or modification time); writes
// version.json. A file being replaced is written beside it first, so a failed
// copy never leaves a half file under the real name.
InstallResult installVersion(const Project& project, const VersionPaths& paths);

// Creates save/ and config/ of the version. With legacy (the version that used
// the shared layout): the files at the top of <root>/save are copied into
// paths.save when it has no file yet, and <root>/display.ini into
// paths.config when it has none. Returns the number of files copied; -1 + error on failure.
int prepareVersionData(const DataLayout& layout, const VersionPaths& paths, bool legacy, QString* error = nullptr);

} // namespace dbzl
