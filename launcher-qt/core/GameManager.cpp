// FR : Bibliothèque des projets et espaces de travail.
#include "core/GameManager.hpp"

#include "core/JsonFile.hpp"
#include "core/Logger.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>

namespace dbzl {

namespace {
constexpr int kIndexVersion = 1;
const char* const kSubdirs[] = {"extracted", "source", "build", "reports", "logs"};

QString log() { return QStringLiteral("library"); }
} // namespace

QString projectStateName(ProjectState s) {
    switch (s) {
    case ProjectState::Registered: return QStringLiteral("registered");
    case ProjectState::Decompiling: return QStringLiteral("decompiling");
    case ProjectState::Decompiled: return QStringLiteral("decompiled");
    case ProjectState::Failed: return QStringLiteral("failed");
    }
    return QStringLiteral("registered");
}

std::optional<ProjectState> projectStateFromName(const QString& s) {
    for (ProjectState st : {ProjectState::Registered, ProjectState::Decompiling, ProjectState::Decompiled, ProjectState::Failed})
        if (projectStateName(st) == s) return st;
    return std::nullopt;
}

QJsonObject Project::toJson() const {
    QJsonObject o;
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("title"), title);
    o.insert(QStringLiteral("localTitle"), localTitle);
    o.insert(QStringLiteral("edition"), edition);
    o.insert(QStringLiteral("gameId"), gameId);
    o.insert(QStringLiteral("serial"), serial);
    o.insert(QStringLiteral("region"), region);
    o.insert(QStringLiteral("platform"), platformId);
    o.insert(QStringLiteral("platformName"), platformName);
    o.insert(QStringLiteral("isoPath"), isoPath);
    o.insert(QStringLiteral("isoFileName"), isoFileName);
    o.insert(QStringLiteral("isoSize"), isoSize);
    o.insert(QStringLiteral("isoCopied"), isoCopied);
    o.insert(QStringLiteral("sha256"), sha256);
    o.insert(QStringLiteral("state"), projectStateName(state));
    o.insert(QStringLiteral("added"), added.toString(Qt::ISODate));
    o.insert(QStringLiteral("updated"), updated.toString(Qt::ISODate));
    return o;
}

std::optional<Project> Project::fromJson(const QJsonObject& o) {
    Project p;
    p.id = o.value(QStringLiteral("id")).toString();
    p.sha256 = o.value(QStringLiteral("sha256")).toString();
    const auto st = projectStateFromName(o.value(QStringLiteral("state")).toString());
    if (p.id.isEmpty() || p.sha256.size() != 64 || !st) return std::nullopt;
    if (GameManager::workspaceId(o.value(QStringLiteral("serial")).toString(), p.sha256) != p.id) return std::nullopt;
    p.state = *st;
    p.title = o.value(QStringLiteral("title")).toString();
    p.localTitle = o.value(QStringLiteral("localTitle")).toString();
    p.edition = o.value(QStringLiteral("edition")).toString();
    p.gameId = o.value(QStringLiteral("gameId")).toString();
    p.serial = o.value(QStringLiteral("serial")).toString();
    p.region = o.value(QStringLiteral("region")).toString();
    p.platformId = o.value(QStringLiteral("platform")).toString();
    p.platformName = o.value(QStringLiteral("platformName")).toString();
    p.isoPath = o.value(QStringLiteral("isoPath")).toString();
    p.isoFileName = o.value(QStringLiteral("isoFileName")).toString();
    p.isoSize = o.value(QStringLiteral("isoSize")).toInteger();
    p.isoCopied = o.value(QStringLiteral("isoCopied")).toBool();
    p.added = QDateTime::fromString(o.value(QStringLiteral("added")).toString(), Qt::ISODate);
    p.updated = QDateTime::fromString(o.value(QStringLiteral("updated")).toString(), Qt::ISODate);
    return p;
}

GameManager::GameManager(DataLayout layout) : layout_(std::move(layout)) {}

QString GameManager::workspaceId(const QString& serial, const QString& sha256) {
    static const QRegularExpression serialRe(QStringLiteral("^[A-Z]{4}-[0-9]{5}$"));
    const QString s = serialRe.match(serial).hasMatch() ? serial : QStringLiteral("UNKNOWN");
    return s + QLatin1Char('_') + sha256.left(12).toLower();
}

bool GameManager::load(QString* error) {
    projects_.clear();
    if (!layout_.ensure(error)) return false;
    const QString index = layout_.libraryIndex();
    if (!QFile::exists(index)) {
        rebuildFromWorkspaces();
        return projects_.isEmpty() || saveIndex(error);
    }
    QString err;
    const auto root = readJsonObject(index, &err);
    if (!root) {
        Logger::instance().error(log(), QStringLiteral("index illisible, reconstruit depuis les espaces de travail : %1").arg(err));
        const QString bad = index + QStringLiteral(".bad");
        QFile::remove(bad);
        QFile::rename(index, bad);
        rebuildFromWorkspaces();
        return saveIndex(error);
    }
    for (const QJsonValue& v : root->value(QStringLiteral("projects")).toArray()) {
        auto p = Project::fromJson(v.toObject());
        if (!p) {
            Logger::instance().warning(log(), QStringLiteral("entrée de library.json ignorée (incomplète)"));
            continue;
        }
        p->dir = layout_.games() + QLatin1Char('/') + p->id;
        projects_ << *p;
    }
    return true;
}

void GameManager::rebuildFromWorkspaces() {
    const QDir games(layout_.games());
    for (const QString& name : games.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const auto meta = readJsonObject(games.filePath(name) + QStringLiteral("/metadata.json"));
        if (!meta) continue;
        auto p = Project::fromJson(*meta);
        if (!p || p->id != name) continue;
        p->dir = games.filePath(name);
        projects_ << *p;
    }
}

bool GameManager::saveIndex(QString* error) const {
    QJsonArray arr;
    for (const Project& p : projects_) arr.append(p.toJson());
    QJsonObject root;
    root.insert(QStringLiteral("version"), kIndexVersion);
    root.insert(QStringLiteral("projects"), arr);
    return writeJsonAtomic(layout_.libraryIndex(), root, error);
}

bool GameManager::writeMetadata(const Project& p, QString* error) const {
    return writeJsonAtomic(p.dir + QStringLiteral("/metadata.json"), p.toJson(), error);
}

std::optional<Project> GameManager::find(const QString& id) const {
    for (const Project& p : projects_)
        if (p.id == id) return p;
    return std::nullopt;
}

std::optional<Project> GameManager::findBySha256(const QString& sha256) const {
    for (const Project& p : projects_)
        if (p.sha256.compare(sha256, Qt::CaseInsensitive) == 0) return p;
    return std::nullopt;
}

RegisterResult GameManager::registerDisc(const DiscReport& report) {
    RegisterResult r;
    if (!report.canDecompile()) {
        r.error = QStringLiteral("disque non accepté : %1").arg(report.verdictMessage);
        return r;
    }
    if (auto existing = findBySha256(report.sha256)) {
        // same disc: keep its data; only remember where the ISO is now if it moved
        if (existing->isoPath != report.path && !QFileInfo::exists(existing->isoPath)) relocateIso(existing->id, report.path);
        r.project = find(existing->id);
        return r;
    }
    Project p;
    p.id = workspaceId(report.serial, report.sha256);
    p.dir = layout_.games() + QLatin1Char('/') + p.id;
    if (QFileInfo::exists(p.dir)) {
        // a folder that is not in the index: adopt it only if it describes this very disc
        const auto meta = readJsonObject(p.dir + QStringLiteral("/metadata.json"));
        const auto other = meta ? Project::fromJson(*meta) : std::nullopt;
        if (!other || other->sha256 != report.sha256) {
            r.error = QStringLiteral("le dossier %1 existe déjà et ne correspond pas à ce disque : il n'est ni réutilisé ni écrasé")
                          .arg(p.dir);
            return r;
        }
        Project adopted = *other;
        adopted.dir = p.dir;
        projects_ << adopted;
        QString err;
        if (!saveIndex(&err)) {
            projects_.removeLast();
            r.error = err;
            return r;
        }
        Logger::instance().info(log(), QStringLiteral("espace de travail existant réintégré : %1").arg(p.id));
        r.project = adopted;
        return r;
    }
    p.title = report.title;
    p.localTitle = report.localTitle;
    p.edition = report.edition;
    p.gameId = report.gameId;
    p.serial = report.serial;
    p.region = report.region;
    p.platformId = report.platformId;
    p.platformName = report.platformName;
    p.isoPath = report.path;
    p.isoFileName = report.fileName;
    p.isoSize = report.size;
    p.sha256 = report.sha256;
    p.state = ProjectState::Registered;
    p.added = p.updated = QDateTime::currentDateTimeUtc();

    // build the workspace in Temporary/, then rename: never a half-created project
    const QString tmp = layout_.temporary() + QStringLiteral("/new-") + p.id;
    QDir(tmp).removeRecursively(); // only our own leftover from an interrupted registration
    for (const char* sub : kSubdirs) {
        if (!QDir().mkpath(tmp + QLatin1Char('/') + QString::fromLatin1(sub))) {
            r.error = QStringLiteral("impossible de créer %1").arg(tmp);
            return r;
        }
    }
    QJsonObject manifest;
    manifest.insert(QStringLiteral("version"), 1);
    manifest.insert(QStringLiteral("sha256"), p.sha256);
    manifest.insert(QStringLiteral("steps"), QJsonObject{});
    Project staged = p;
    staged.dir = tmp;
    if (!writeMetadata(staged, &r.error) || !writeJsonAtomic(tmp + QStringLiteral("/manifest.json"), manifest, &r.error)) {
        QDir(tmp).removeRecursively();
        return r;
    }
    if (!QDir().rename(tmp, p.dir)) {
        QDir(tmp).removeRecursively();
        r.error = QStringLiteral("impossible de placer l'espace de travail dans %1").arg(p.dir);
        return r;
    }
    projects_ << p;
    if (!saveIndex(&r.error)) {
        projects_.removeLast(); // the folder stays and will be adopted next time
        return r;
    }
    Logger::instance().info(log(), QStringLiteral("projet créé : %1 (%2)").arg(p.id, p.isoPath));
    r.project = p;
    r.created = true;
    return r;
}

bool GameManager::setState(const QString& id, ProjectState state, QString* error) {
    for (Project& p : projects_) {
        if (p.id != id) continue;
        const Project before = p;
        p.state = state;
        p.updated = QDateTime::currentDateTimeUtc();
        if (!writeMetadata(p, error) || !saveIndex(error)) {
            p = before;
            return false;
        }
        return true;
    }
    if (error) *error = QStringLiteral("projet inconnu : %1").arg(id);
    return false;
}

bool GameManager::relocateIso(const QString& id, const QString& newPath, QString* error) {
    for (Project& p : projects_) {
        if (p.id != id) continue;
        const Project before = p;
        p.isoPath = QFileInfo(newPath).canonicalFilePath();
        p.isoFileName = QFileInfo(newPath).fileName();
        p.updated = QDateTime::currentDateTimeUtc();
        if (p.isoPath.isEmpty() || !writeMetadata(p, error) || !saveIndex(error)) {
            p = before;
            return false;
        }
        return true;
    }
    if (error) *error = QStringLiteral("projet inconnu : %1").arg(id);
    return false;
}

bool GameManager::removeProject(const QString& id, QString* error) {
    for (qsizetype i = 0; i < projects_.size(); ++i) {
        if (projects_[i].id != id) continue;
        const QString dest = layout_.backups() + QLatin1Char('/') + id + QLatin1Char('-') +
                             QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        if (QFileInfo::exists(projects_[i].dir) && !QDir().rename(projects_[i].dir, dest)) {
            if (error) *error = QStringLiteral("impossible de déplacer %1 vers %2").arg(projects_[i].dir, dest);
            return false;
        }
        const Project removed = projects_.takeAt(i);
        if (!saveIndex(error)) {
            projects_.insert(i, removed);
            return false;
        }
        Logger::instance().info(log(), QStringLiteral("projet %1 retiré, données conservées dans %2").arg(id, dest));
        return true;
    }
    if (error) *error = QStringLiteral("projet inconnu : %1").arg(id);
    return false;
}

} // namespace dbzl
