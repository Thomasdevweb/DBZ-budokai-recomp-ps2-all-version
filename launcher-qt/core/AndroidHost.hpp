// FR : Ce que le lanceur demande à Android (DEC-203) : outils de l'APK, vérification de game.so, activités.
// The Android app (android/java/.../OpendbzdcActivity.java) gives its folders
// in the environment before the library starts:
//   PS2_ANDROID_LIBDIR  the programs (recompilers, Zig, ps2-game), packaged as lib*.so:
//                       the only folder an app may run programs from
//   PS2_ANDROID_APK     the APK (engine headers and Zig's library in assets/toolchain/)
//   PS2_ANDROID_STORAGE the shared storage, first folder of the file chooser
#pragma once

#include <QString>
#include <QStringList>

class QProcessEnvironment;

namespace dbzl::android {

QString libDir();
QString storageDir();
int notch(); // pixels hidden by the camera at an end of the screen

// Copies assets/toolchain/ of the APK to dir, once per APK (dir/.stamp).
// Several thousand files the first time: call it from a worker thread.
bool extractToolchain(const QString& dir, QString* error);

// "ps2-game --check-lib" in this process (libps2game.so is a library here):
// game.so is loaded, every symbol resolved; no game code runs.
bool checkGameLibrary(const QString& gameLib, QString* error);

// "ps2-game --measure" in this process (DEC-208), about two seconds: call it
// from a worker thread. The program's exit status.
int measureMachine(const QString& out);

// Starts the game's activity (its own process) with its arguments and the
// PS2_* variables of env.
bool startGame(const QStringList& args, const QProcessEnvironment& env, QString* error);
// Starts the former SDL launcher's activity (secret shortcut).
bool startLegacyLauncher(QString* error);

} // namespace dbzl::android
