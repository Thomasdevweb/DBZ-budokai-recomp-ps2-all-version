// FR : Emplacements des données du lanceur.
#include "core/DataLayout.hpp"

#include "core/Lang.hpp"

#include <QDir>
#include <QFileInfo>

namespace dbzl {

DataLayout::DataLayout(QString root) : root_(QDir::cleanPath(std::move(root))) {}

DataLayout DataLayout::fromEnvironment(const QString& appDir) {
    const QString forced = qEnvironmentVariable("DBZ_LAUNCHER_DATA");
    if (!forced.isEmpty()) return DataLayout(forced);
    if (!appDir.isEmpty() && QFileInfo(appDir + QStringLiteral("/portable.txt")).isFile()) return DataLayout(appDir + QStringLiteral("/data"));
#ifdef _WIN32
    // same folder as SDL_GetPrefPath("", "dbz-budokai-recomp") (roaming AppData)
    QString base = qEnvironmentVariable("APPDATA");
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/AppData/Roaming");
#else
    QString base = qEnvironmentVariable("XDG_DATA_HOME");
    if (base.isEmpty() || !QDir::isAbsolutePath(base)) base = QDir::homePath() + QStringLiteral("/.local/share");
#endif
    return DataLayout(base + QStringLiteral("/dbz-budokai-recomp"));
}

QString DataLayout::library() const { return root_ + QStringLiteral("/Library"); }
QString DataLayout::libraryIndex() const { return library() + QStringLiteral("/library.json"); }
QString DataLayout::games() const { return library() + QStringLiteral("/Games"); }
QString DataLayout::covers() const { return library() + QStringLiteral("/covers"); }
QString DataLayout::cache() const { return library() + QStringLiteral("/Cache"); }
QString DataLayout::backups() const { return library() + QStringLiteral("/Backups"); }
QString DataLayout::temporary() const { return library() + QStringLiteral("/Temporary"); }
QString DataLayout::logs() const { return library() + QStringLiteral("/logs"); }
QString DataLayout::settingsFile() const { return library() + QStringLiteral("/settings.json"); }
QString DataLayout::lockFile() const { return library() + QStringLiteral("/.build.lock"); }

bool DataLayout::ensure(QString* error) const {
    for (const QString& d : {games(), covers(), cache(), backups(), temporary(), logs()}) {
        if (!QDir().mkpath(d)) {
            if (error) *error = TR("impossible de créer le dossier %1").arg(d);
            return false;
        }
    }
    return true;
}

} // namespace dbzl
