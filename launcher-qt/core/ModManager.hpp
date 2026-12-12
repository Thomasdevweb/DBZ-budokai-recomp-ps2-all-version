// FR : Mods du launcher Qt : liste, import (dossier, .zip), compatibilité, activation et ordre écrits dans mods.ini, conflits, restauration (DEC-101, DEC-136).
// Mods of the Qt launcher. The same folder and state file the game reads
// (launcher/ps2_launcher.c, GameRunner): <data>/mods (folders and .zip with
// a mod.json, older texture packs .zip) and <data>/mods.ini ("id=1" / "id=0",
// one line per mod, the line order = priority, highest first). Manifests are
// read by the engine's own reader (ps2_mod_open, ps2_mod_parse), texture
// names by the engine's texture pack (ps2_texpack), so the launcher sees
// exactly what the game will load. No Qt Widgets here; every call may be
// slow (disk, hashing): the UI runs them on a worker thread.
// Nothing here ever writes the ISO or a mod's files: import copies (or hard
// links) into the mods folder, the state file is the only file rewritten.
#pragma once

#include "core/FileHasher.hpp"
#include "core/GameCatalog.hpp"
#include "core/GameManager.hpp"

#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>

namespace dbzl {

struct ModInfo {
    QString id, name, version, author, description;
    QString game;     // serial the mod is made for ("SLPS-25174"), empty: not given
    QString root;     // folder or .zip in the mods folder
    QString fileName; // its name in the mods folder
    bool zipped = false, legacyPack = false, enabled = false, enabledByDefault = false;
    bool gameScope = false; // "scope": "game" (also switched from the game's options)
    int patches = 0, files = 0;
    QString textures; // folder of textures in the mod ("" if none; a legacy pack: its whole content)
    int priority = 0; // 0 = highest (first line of mods.ini)
};

enum class ModCompat {
    Compatible,   // made for the selected version
    Unspecified,  // the mod names no version: loaded by every version (not checked)
    OtherVersion, // made for another catalogued version: the game skips it
    UnknownGame   // names a serial the catalogue does not know: the game skips it
};

struct ModConflict {
    enum class Kind { Texture, AfsEntry, Patch } kind = Kind::Texture;
    QStringList mods; // ids involved, highest priority first
    QString winner;   // mods.first(): its version is used
    bool critical = false;
    QString what;     // what is shared, in French
    int count = 0;    // textures shared (Texture), 1 otherwise
};

struct ModAnalysis {
    QList<ModConflict> conflicts;
    QStringList notes; // mods whose textures / files could not be read
    bool cancelled = false;
    // Lower-priority mods of the critical conflicts (to switch off unless the
    // player keeps them), each once, in the order met.
    QStringList criticalLosers() const;
};

struct ModImportResult {
    bool ok = false;
    QString id, name, dest, error;
    QStringList warnings;
    bool linked = false; // .zip: hard link (no second copy on the disk)
};

struct ModRestoreResult {
    bool ok = false;
    QString error;
    QString backup;        // copy of the previous mods.ini ("" if there was none)
    int disabled = 0;      // mods that were on
    int mods = 0;          // mods listed
    bool stateVerified = false; // mods.ini read back: every mod off
    QStringList isoOk, isoChanged, isoMissing, isoUnchecked; // "<title> <serial> : <path>"
    QStringList report;    // what was done, line by line (French)
};

class ModManager {
public:
    // dataRoot: the launchers' data folder (DataLayout::root()); backupsDir:
    // where mods.ini is copied before a restore (DataLayout::backups()).
    ModManager(QString dataRoot, QString backupsDir);

    QString modsDir() const { return modsDir_; }
    QString statePath() const { return statePath_; }

    // The mods, in priority order (highest first), as the game reads them.
    // Bad manifests are skipped and reported in log.
    QList<ModInfo> scan(QStringList* log = nullptr) const;

    // mods.ini rewritten (every listed mod, in priority order).
    bool setEnabled(const QString& id, bool on, QString* err) const;
    // Moves a mod up (delta < 0, higher priority) or down.
    bool move(const QString& id, int delta, QString* err) const;
    // Whole order, highest first; ids not given keep their place after them.
    bool setOrder(const QStringList& idsHighestFirst, QString* err) const;
    bool writeState(const QList<ModInfo>& modsInOrder, QString* err) const;

    static ModCompat compatibility(const ModInfo& m, const QString& serial, const GameCatalog& catalog, QString* text = nullptr);

    // Conflicts between the enabled mods: same texture name, same AFS entry,
    // overlapping memory patches. AFS files are compared by content (SHA-256)
    // only when two mods replace the same entry.
    ModAnalysis analyse(const ProgressFn& progress = {}, const std::atomic_bool* cancel = nullptr) const;

    // A mod folder copied into the mods folder as <id>/ (never over an
    // existing one); checked first with the game's reader.
    ModImportResult importFolder(const QString& folder, const ProgressFn& progress = {}, const std::atomic_bool* cancel = nullptr) const;
    // A .zip (a mod, or a texture pack named as the export names textures):
    // hard-linked into the mods folder when on the same disk (DEC-104), else
    // copied; never over an existing file. Switched on, as the SDL launcher does.
    ModImportResult importArchive(const QString& zipPath, const ProgressFn& progress = {}, const std::atomic_bool* cancel = nullptr) const;

    // Removes a .zip mod from the mods folder (the launcher's copy or hard
    // link: the player's own file elsewhere stays, as in the SDL launcher). A
    // folder mod is never removed here (false, reason in err).
    bool removeArchive(const QString& id, QString* err) const;

    // "Restaurer l'état d'origine": mods.ini copied into backupsDir, then
    // rewritten with every mod off and read back. The mods stay in their
    // folder (nothing deleted). With verifyIsos, each project's ISO is hashed
    // and compared with the SHA-256 recorded when it was added (the launcher
    // and the game never write it: this checks it).
    ModRestoreResult restore(const QList<Project>& projects, bool verifyIsos, const ProgressFn& progress = {},
                             const std::atomic_bool* cancel = nullptr) const;

private:
    QString root_, modsDir_, statePath_, backups_;
};

} // namespace dbzl
