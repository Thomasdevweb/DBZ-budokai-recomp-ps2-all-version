// FR : Kit de mod HD : versions ciblées, lecture des noms de texture et vérifications d'une image de remplacement (DEC-140).
// HD texture mod kit (DEC-140): the game versions a mod can target, the
// texture name read from a file name (same rule as the game's pack loader,
// ps2_texpack.h: 16 hex digits, then optionally '_', '-', ' ' or '.' and any
// words) and the checks of a replacement picture against its original.
// Qt Gui only (no widgets): tested by dbz-studio-tests.
#pragma once

#include <QImage>
#include <QSize>
#include <QString>
#include <QStringList>

#include <vector>

// Largest side the game reads (PS2_PNG_MAX_DIM in engine/formats/ps2_png.h).
constexpr int kHdMaxSide = 8192;

struct HdTarget {
    const char* serial; // "SLPS-25174"; "" = every version (mod.json without "game")
    const char* game;   // "budokai1"
    const char* label;  // French
    bool playable;      // run by this project's engine today
};
// Budokai 1, 2 and 3 versions of launcher-qt/resources/games.json (keep in step).
const std::vector<HdTarget>& hdTargets();
// Mod folder name: "<game>-<region code>-<name>", e.g. "budokai1-slps25174-textures-hd".
QString hdModId(const HdTarget& t, const QString& name);

// Texture name from a file name ("0123456789abcdef_goku.png"); false if none.
bool hdParseName(const QString& fileName, quint64* name);
QString hdNameText(quint64 name);

enum class HdLevel { Ok, Warning, Error };

struct HdCheck {
    HdLevel level = HdLevel::Ok;
    quint64 name = 0;
    QSize size, original; // original empty if unknown
    double factor = 0;    // size / original (0 if unknown or not uniform)
    QStringList notes;    // French, one line each
    QString summary() const;
};

// Checks img (already read; null if unreadable) named fileName against
// original (null if the texture is not known from the disc or an export).
HdCheck hdCheck(const QString& fileName, const QImage& img, const QImage& original);
