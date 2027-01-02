// FR : Lancement du jeu reconstruit : ps2-game + la bibliothèque native du projet, mêmes variables que l'ancien lanceur.
// No emulation (DEC-001): ps2-game is the native host; the game's code is the
// library compiled by the pipeline. Saves, display.ini, the gamepad and the
// texture pack are the ones the SDL launcher uses (shared data folder, DEC-092),
// so the player keeps everything when switching launchers.
#pragma once

#include "core/DataLayout.hpp"
#include "core/GameCatalog.hpp"
#include "core/GameManager.hpp"
#include "core/Toolchain.hpp"

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace dbzl {

struct LaunchPlan {
    QString program;
    QStringList arguments;
    QProcessEnvironment environment;
    QString logFile; // stdout + stderr of the game
    QString error;   // non-empty: cannot launch
    QString versionFolder; // DEC-128: "DBZ1/EUR" when the version is installed in its own folder
    bool ok() const { return error.isEmpty(); }
};

class GameRunner {
public:
    GameRunner(DataLayout layout, Toolchain tools, GameCatalog catalog = GameCatalog::builtin());
    // Everything needed to start the game of a decompiled project; nothing is
    // started here. A catalogued version with a folder (DEC-128) is first
    // installed in it (copies only what changed) and gets its own save,
    // display settings and window title.
    LaunchPlan plan(const Project& project) const;
    // DEC-147: the game's diagnostic log ("off", "light", "full"; anything
    // else = off), written next to the game's log in logs/diagnostic. A
    // PS2_DEBUG already in the environment (set by hand) is kept.
    static void applyDiagnostics(LaunchPlan& plan, const QString& mode);
    // DEC-212: a European game with the Japanese opening: taken from the
    // player's Japanese disc of the same game, when both are decompiled.
    // The Japanese project used, nullopt if there is none.
    static std::optional<Project> japaneseOf(const Project& project, const QList<Project>& all);
    static void applyOpening(LaunchPlan& plan, const Project& project, const QList<Project>& all, bool on);
    // DEC-174: what the last game drew with, from its journal: a sentence
    // for the player ("" before the first game), and a warning ("" if none)
    static QString lastRun(const QString& projectDir, QString* warning);

private:
    DataLayout layout_;
    Toolchain tools_;
    GameCatalog catalog_;
};

} // namespace dbzl
