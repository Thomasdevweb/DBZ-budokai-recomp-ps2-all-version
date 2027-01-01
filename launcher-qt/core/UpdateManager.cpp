// FR : Mises à jour du lanceur.
#include "core/UpdateManager.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QProcess>
#include <QRegularExpression>

namespace dbzl {

namespace {
// the repository by its number: GitHub keeps it when the project is renamed
// (DEC-203: v0.0.102 compared the addresses with the former name)
const QString kRepo = QStringLiteral("1341752309"); // Thomasdevweb/opendbzdc

using Moves = QList<QPair<QString, QString>>; // from, to, in the order done

bool move(const QString& from, const QString& to, Moves& done) {
    if (!QDir().mkpath(QFileInfo(to).absolutePath())) return false;
    if (!QDir().rename(from, to)) return false; // files and folders, same volume
    done << qMakePair(from, to);
    return true;
}

// one entry of the package; a folder in use (loaded DLL) is replaced file by file
bool put(const QString& from, const QString& to, const QString& keep, Moves& done, QString* error) {
    const bool there = QFileInfo::exists(to);
    if (there && !move(to, keep, done)) {
        if (QFileInfo(to).isDir() && QFileInfo(from).isDir()) {
            const QDir d(from);
            for (const QString& n : d.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot))
                if (!put(from + QLatin1Char('/') + n, to + QLatin1Char('/') + n, keep + QLatin1Char('/') + n, done, error)) return false;
            return true;
        }
        if (error) *error = QStringLiteral("impossible de remplacer %1 (fichier utilisé ou dossier protégé)").arg(to);
        return false;
    }
    if (!move(from, to, done)) {
        if (error) *error = QStringLiteral("impossible d'écrire %1").arg(to);
        return false;
    }
    return true;
}
} // namespace

QString UpdateManager::releasesUrl() { return QStringLiteral("https://api.github.com/repositories/%1/releases?per_page=10").arg(kRepo); }
QString UpdateManager::pageUrl() { return QStringLiteral("https://github.com/Thomasdevweb/opendbzdc/releases"); }
QString UpdateManager::assetName() { return QStringLiteral("Opendbzdc-Windows-x86_64-portable.zip"); }

std::optional<std::array<int, 3>> UpdateManager::parseVersion(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^v?(\\d{1,6})\\.(\\d{1,6})\\.(\\d{1,6})(?:[-+].*)?$"));
    const auto m = re.match(s);
    if (!m.hasMatch()) return std::nullopt;
    return std::array<int, 3>{m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt()};
}

std::optional<ReleaseInfo> UpdateManager::newer(const QByteArray& json, const QString& current, QString* error) {
    if (error) error->clear();
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isArray()) {
        if (error) *error = QStringLiteral("réponse de GitHub illisible");
        return std::nullopt;
    }
    const auto mine = parseVersion(current);
    if (!mine) {
        if (error) *error = QStringLiteral("version de développement (%1) : pas de comparaison possible").arg(current);
        return std::nullopt;
    }
    // releases of this owner only, whatever the project is called now
    static const QRegularExpression site(QStringLiteral("^https://github\\.com/Thomasdevweb/[A-Za-z0-9._-]+/releases/"));
    auto best = *mine;
    std::optional<ReleaseInfo> out;
    for (const QJsonValue& v : doc.array()) {
        const QJsonObject o = v.toObject();
        const auto ver = parseVersion(o.value(QStringLiteral("tag_name")).toString());
        const QString page = o.value(QStringLiteral("html_url")).toString();
        if (o.value(QStringLiteral("draft")).toBool() || !ver || *ver <= best || !site.match(page).hasMatch()) continue;
        best = *ver;
        ReleaseInfo r;
        r.version = QStringLiteral("v%1.%2.%3").arg((*ver)[0]).arg((*ver)[1]).arg((*ver)[2]);
        r.pageUrl = page;
        for (const QJsonValue& av : o.value(QStringLiteral("assets")).toArray()) {
            const QJsonObject a = av.toObject();
            const QString url = a.value(QStringLiteral("browser_download_url")).toString();
            const QString digest = a.value(QStringLiteral("digest")).toString();
            static const QRegularExpression sha(QStringLiteral("^sha256:[0-9a-f]{64}$"));
            if (a.value(QStringLiteral("name")).toString() != assetName() || !site.match(url).hasMatch() || !url.contains(QStringLiteral("/releases/download/")) || !sha.match(digest).hasMatch())
                continue;
            r.assetUrl = url;
            r.sha256 = digest.mid(7);
            r.size = qint64(a.value(QStringLiteral("size")).toDouble());
        }
        out = r;
    }
    return out;
}

UpdateManager::Kind UpdateManager::kind(const QString& appDir) {
#ifdef Q_OS_WIN
    if (QFileInfo(appDir + QStringLiteral("/portable.txt")).isFile() && QFileInfo(appDir + QStringLiteral("/Opendbzdc.exe")).isFile())
        return Kind::Portable;
#else
    Q_UNUSED(appDir);
#endif
    return Kind::Page;
}

QString UpdateManager::unpack(const QString& zip, const ReleaseInfo& r, const QString& workDir, QString* error) {
    auto fail = [error](const QString& m) {
        if (error) *error = m;
        return QString();
    };
    QFile f(zip);
    if (!f.open(QIODevice::ReadOnly)) return fail(QStringLiteral("paquet téléchargé introuvable"));
    if (r.size > 0 && f.size() != r.size) return fail(QStringLiteral("téléchargement incomplet"));
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f) || QString::fromLatin1(h.result().toHex()) != r.sha256)
        return fail(QStringLiteral("l'empreinte SHA-256 du paquet ne correspond pas à celle publiée : il n'est pas installé"));
    f.close();
    QDir(workDir).removeRecursively(); // our own temporary folder
    if (!QDir().mkpath(workDir)) return fail(QStringLiteral("impossible de créer %1").arg(workDir));
#ifdef Q_OS_WIN
    // Windows 10 and 11 have bsdtar, which reads .zip; it refuses names that leave the folder
    QProcess p;
    p.setWorkingDirectory(workDir);
    p.start(qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows")) + QStringLiteral("\\System32\\tar.exe"),
            {QStringLiteral("-xf"), QDir::toNativeSeparators(zip)});
    if (!p.waitForStarted() || !p.waitForFinished(600000) || p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0)
        return fail(QStringLiteral("le paquet n'a pas pu être décompressé"));
#endif
    const QStringList top = QDir(workDir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
    const QString dir = workDir + QLatin1Char('/') + top.value(0);
    if (top.size() != 1 || !QFileInfo(dir + QStringLiteral("/Opendbzdc.exe")).isFile() || !QFileInfo(dir + QStringLiteral("/bin/ps2-game.exe")).isFile())
        return fail(QStringLiteral("contenu du paquet inattendu"));
    return dir;
}

bool UpdateManager::replace(const QString& newDir, const QString& appDir, const QString& backupDir, QString* error) {
    Moves done;
    for (const QString& n : QDir(newDir).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) {
        if (n.compare(QStringLiteral("data"), Qt::CaseInsensitive) == 0 || n.compare(QStringLiteral("portable.txt"), Qt::CaseInsensitive) == 0) continue;
        if (put(newDir + QLatin1Char('/') + n, appDir + QLatin1Char('/') + n, backupDir + QLatin1Char('/') + n, done, error)) continue;
        bool back = true;
        for (auto it = done.crbegin(); it != done.crend(); ++it) back = QDir().rename(it->second, it->first) && back;
        if (!back && error) *error += QStringLiteral(" ; une partie de l'ancienne version est restée dans %1").arg(backupDir);
        return false;
    }
    return true;
}

} // namespace dbzl
