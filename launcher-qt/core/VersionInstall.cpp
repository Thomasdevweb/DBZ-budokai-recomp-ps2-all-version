// FR : Installation d'une version dans son dossier, sauvegardes et réglages par version (DEC-128).
#include "core/VersionInstall.hpp"

#include "core/JsonFile.hpp"
#include "core/Toolchain.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace dbzl {

VersionPaths versionPaths(const DataLayout& layout, const QString& folder) {
    VersionPaths p;
    if (!GameCatalog::validFolder(folder)) return p;
    p.install = layout.root() + QLatin1Char('/') + folder;
    p.save = layout.root() + QStringLiteral("/save/") + folder;
    p.config = layout.root() + QStringLiteral("/config/") + folder;
    return p;
}

namespace {

bool sameFile(const QFileInfo& src, const QFileInfo& dst) {
    // the copy is given the source's modification time (below), so equal size
    // and time mean the installed file is the current one
    return dst.isFile() && dst.size() == src.size() && dst.lastModified() == src.lastModified();
}

// copy beside the destination, then replace it; the source's time is kept
bool copyOver(const QString& src, const QString& dst, QString* error) {
    const QString part = dst + QStringLiteral(".part");
    if (QFileInfo::exists(part) && !QFile::remove(part)) {
        *error = QStringLiteral("Impossible de retirer %1").arg(part);
        return false;
    }
    if (!QFile::copy(src, part)) {
        *error = QStringLiteral("Copie impossible : %1 -> %2").arg(src, part);
        return false;
    }
    QFile f(part);
    if (f.open(QIODevice::ReadWrite)) {
        f.setFileTime(QFileInfo(src).lastModified(), QFileDevice::FileModificationTime);
        f.close();
    }
    // QFile::rename does not replace an existing file (Windows): the old copy goes first
    if (QFileInfo::exists(dst) && !QFile::remove(dst)) {
        QFile::remove(part);
        *error = QStringLiteral("Fichier installé verrouillé (jeu encore ouvert ?) : %1").arg(dst);
        return false;
    }
    if (!QFile::rename(part, dst)) {
        *error = QStringLiteral("Renommage impossible : %1 -> %2").arg(part, dst);
        return false;
    }
    return true;
}

} // namespace

InstallResult installVersion(const Project& project, const VersionPaths& paths) {
    InstallResult r;
    if (paths.install.isEmpty()) {
        r.error = QStringLiteral("Dossier de version invalide.");
        return r;
    }
    if (!QDir().mkpath(paths.install)) {
        r.error = QStringLiteral("Impossible de créer %1").arg(paths.install);
        return r;
    }
    const QString lib = gameLibName();
    const struct {
        QString from, name;
    } files[] = {{project.dir + QStringLiteral("/build/") + lib, lib},
                 {project.dir + QStringLiteral("/source/image.bin"), QStringLiteral("image.bin")},
                 {project.dir + QStringLiteral("/source/recomp.json"), QStringLiteral("recomp.json")}};
    for (const auto& f : files) {
        const QFileInfo src(f.from);
        if (!src.isFile()) {
            r.error = QStringLiteral("Fichier du jeu manquant : %1. Relancez DÉCOMPILER pour le reconstruire.").arg(f.from);
            return r;
        }
        const QString dst = paths.install + QLatin1Char('/') + f.name;
        if (sameFile(src, QFileInfo(dst))) continue;
        if (!copyOver(f.from, dst, &r.error)) return r;
        ++r.copied;
    }
    const QString versionFile = paths.install + QStringLiteral("/version.json");
    const auto old = readJsonObject(versionFile);
    if (r.copied || !old || old->value(QStringLiteral("project")).toString() != project.id) {
        QJsonObject v;
        v.insert(QStringLiteral("format"), QStringLiteral("dbzl-version-install/1"));
        v.insert(QStringLiteral("serial"), project.serial);
        v.insert(QStringLiteral("project"), project.id);
        v.insert(QStringLiteral("sha256"), project.sha256);
        v.insert(QStringLiteral("installed"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        if (!writeJsonAtomic(versionFile, v, &r.error)) return r;
    }
    r.ok = true;
    return r;
}

int prepareVersionData(const DataLayout& layout, const VersionPaths& paths, bool legacy, QString* error) {
    QString dummy;
    if (!error) error = &dummy;
    if (paths.save.isEmpty() || !QDir().mkpath(paths.save) || !QDir().mkpath(paths.config)) {
        *error = QStringLiteral("Impossible de créer les dossiers de la version : %1, %2").arg(paths.save, paths.config);
        return -1;
    }
    if (!legacy) return 0;
    int copied = 0;
    // the old shared memory card(s): only into an empty save folder
    const QDir oldSave(layout.root() + QStringLiteral("/save"));
    if (QDir(paths.save).entryList(QDir::Files | QDir::Hidden).isEmpty()) {
        for (const QFileInfo& fi : oldSave.entryInfoList(QDir::Files | QDir::Hidden)) {
            if (!QFile::copy(fi.filePath(), paths.save + QLatin1Char('/') + fi.fileName())) {
                *error = QStringLiteral("Copie de la sauvegarde impossible : %1").arg(fi.filePath());
                return -1;
            }
            ++copied;
        }
    }
    const QString oldDisplay = layout.root() + QStringLiteral("/display.ini");
    if (QFileInfo::exists(oldDisplay) && !QFileInfo::exists(paths.display())) {
        if (!QFile::copy(oldDisplay, paths.display())) {
            *error = QStringLiteral("Copie des réglages d'affichage impossible : %1").arg(oldDisplay);
            return -1;
        }
        ++copied;
    }
    return copied;
}

} // namespace dbzl
