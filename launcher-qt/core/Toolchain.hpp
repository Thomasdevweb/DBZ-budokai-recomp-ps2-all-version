// FR : Outils réels du projet utilisés par le lanceur : recompilateurs, hôte du jeu, compilateur C, en-têtes.
// Same search rules as the SDL launcher (find_paths, DEC-063), so both work
// from the build tree and from the packages:
//   tools   : <app dir>/bin if ps2-game is there, else <app dir>; PS2_LAUNCHER_TOOLS overrides
//   include : <app dir>/include, else <source tree>/engine
//   Android (DEC-203): programs in the app's library folder, the rest copied from the APK
//   compiler: bundled Zig <app dir>/toolchain/zig/zig ("zig cc"), else $CC, else "cc"
#pragma once

#include <QString>
#include <QStringList>

namespace dbzl {

struct Toolchain {
    QString appDir;
    QString toolsDir;
    QString includeDir;
    QString zig;     // empty: system compiler
    QString hostLib; // Windows: ps2-game.dll.a; Android: libps2game.so; empty elsewhere
    QString zigLib;  // Android: Zig's library folder (ZIG_LIB_DIR); empty elsewhere
    QStringList compilerPrefix; // {"zig","cc"} or {"cc"}
    QString compilerLabel;      // for build stamps and the screen
    QString cpu;                // lc_host_cpu (DEC-090: module built with -march=native)

    QString recomp() const;
    QString vurecomp() const;
    QString game() const;
    QString legacyLauncher() const; // the SDL launcher (Easter egg)

    // nullopt-like: ok=false and error set when a required piece is missing.
    // appDir: the program's folder; on Android the data folder.
    static Toolchain locate(const QString& appDir, QString* error);
    // Android: copies the compiler's files out of the APK the first time (worker thread).
    bool prepare(QString* error) const;

    QStringList compileArgs(const QString& src, const QString& obj) const;               // full argv
    QStringList linkArgs(const QStringList& objs, const QString& out) const;             // full argv
};

QString exeName(const QString& base); // + ".exe" on Windows
QString gameLibName();                // game.so / game.dll
// Source tree of a program started from its build folder (dbzl-source.txt
// next to it, written by CMake); empty in a package.
QString developmentSource(const QString& appDir);

} // namespace dbzl
