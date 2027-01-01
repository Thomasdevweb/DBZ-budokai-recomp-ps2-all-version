// FR : Jaquettes du joueur.
#include "core/AssetManager.hpp"

#include "core/GameCatalog.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace dbzl {

namespace {
// image type from the first bytes ("" if not an image we accept)
QString sniff(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray h = f.read(12);
    if (h.startsWith("\x89PNG\r\n\x1a\n")) return QStringLiteral("png");
    if (h.startsWith("\xff\xd8\xff")) return QStringLiteral("jpg");
    if (h.size() >= 12 && h.startsWith("RIFF") && h.mid(8, 4) == "WEBP") return QStringLiteral("webp");
    return {};
}
} // namespace

AssetManager::AssetManager(DataLayout layout) : layout_(std::move(layout)) {}

QStringList AssetManager::imageExtensions() {
    return {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("webp")};
}

QString AssetManager::coverFor(const Project& p) const { return coverFor(p.id, p.serial, p.gameId); }

QString AssetManager::find(const QStringList& names) const {
    QStringList dirs{layout_.covers()};
    dirs << imageDirs_;
    for (const QString& dir : dirs)
        for (const QString& base : names) {
            if (base.isEmpty()) continue;
            for (const QString& ext : imageExtensions()) {
                const QString f = dir + QLatin1Char('/') + base + QLatin1Char('.') + ext;
                if (QFileInfo(f).isFile()) return f;
            }
        }
    return {};
}

QString AssetManager::coverFor(const QString& projectId, const QString& serial, const QString& gameId) const {
    const QString region = GameCatalog::regionCode(serial);
    return find({projectId, serial, gameId.isEmpty() || region.isEmpty() ? QString() : gameId + QLatin1Char('_') + region, gameId});
}

QString AssetManager::logoFor(const QString& gameId, const QString& serial) const {
    if (gameId.isEmpty()) return {};
    const QString base = QStringLiteral("logo_") + gameId, region = GameCatalog::regionCode(serial);
    // a game without a common logo: the European one, then another region's
    return find({region.isEmpty() ? QString() : base + QLatin1Char('_') + region, base, QStringLiteral("logos/") + gameId,
                 base + QStringLiteral("_eu"), base + QStringLiteral("_us"), base + QStringLiteral("_jp")});
}

QString AssetManager::trophyIcon(const QString& trophyId) const {
    if (trophyId.isEmpty()) return {};
    for (const QString& ext : imageExtensions()) {
        const QString f = layout_.library() + QStringLiteral("/trophies/") + trophyId + QLatin1Char('.') + ext;
        if (QFileInfo(f).isFile()) return f;
    }
    return find({QStringLiteral("trophies/") + trophyId});
}

QString AssetManager::bannerFor(const QString& gameId) const {
    if (gameId.isEmpty()) return {};
    return find({QStringLiteral("banner_") + gameId});
}

bool AssetManager::setCover(const Project& p, const QString& image, QString* error) {
    const QString type = sniff(image);
    if (type.isEmpty()) {
        if (error) *error = QStringLiteral("%1 n'est pas une image PNG, JPEG ou WebP").arg(image);
        return false;
    }
    if (!QDir().mkpath(layout_.covers())) {
        if (error) *error = QStringLiteral("impossible de créer %1").arg(layout_.covers());
        return false;
    }
    // the version's previous cover(s) go to Backups/
    for (const QString& ext : imageExtensions()) {
        const QString old = layout_.covers() + QLatin1Char('/') + p.serial + QLatin1Char('.') + ext;
        if (!QFileInfo::exists(old)) continue;
        QDir().mkpath(layout_.backups() + QStringLiteral("/covers"));
        const QString keep = layout_.backups() + QStringLiteral("/covers/") + p.serial + QLatin1Char('-') +
                             QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")) + QLatin1Char('.') + ext;
        if (!QFile::rename(old, keep)) {
            if (error) *error = QStringLiteral("impossible de mettre de côté %1").arg(old);
            return false;
        }
    }
    const QString dest = layout_.covers() + QLatin1Char('/') + p.serial + QLatin1Char('.') + type;
    if (!QFile::copy(image, dest)) {
        if (error) *error = QStringLiteral("copie impossible vers %1").arg(dest);
        return false;
    }
    return true;
}

} // namespace dbzl
