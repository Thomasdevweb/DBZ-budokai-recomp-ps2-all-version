// FR : Bibliothèque des projets : un espace de travail par ISO, jamais écrasé ni supprimé automatiquement.
// Each registered disc gets <Library>/Games/<serial>_<12 hex of SHA-256>/
// with metadata.json, manifest.json and the folders extracted/, source/,
// build/, reports/, logs/. The index library.json lists them; it is written
// atomically and can be rebuilt from the workspaces' metadata.json files.
//
// Rules (DEC-093):
//   - same SHA-256 registered twice = the existing project (nothing created);
//   - two ISOs with the same file name but different content = two projects;
//   - an existing folder that does not belong to the same disc is never
//     reused or overwritten (registration fails with an explanation);
//   - nothing is ever deleted here; removal goes through removeProject(),
//     which moves the workspace to Backups/ (never a hard delete).
#pragma once

#include "core/DataLayout.hpp"
#include "core/IsoManager.hpp"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <optional>

namespace dbzl {

enum class ProjectState {
    Registered,  // ISO verified, nothing produced yet
    Decompiling, // a job started and did not finish (crash or cancel: resume or verify)
    Decompiled,  // every step finished and verified: JOUER available
    Failed       // last job failed (see logs/)
};
QString projectStateName(ProjectState s);
std::optional<ProjectState> projectStateFromName(const QString& s);

struct Project {
    QString id; // "SLPS-25174_9ca06c05b30f"
    QString dir;
    QString title, localTitle, edition, gameId, serial, region, platformId, platformName;
    QString isoPath, isoFileName, sha256;
    qint64 isoSize = 0;
    bool isoCopied = false; // original.iso present in the workspace
    ProjectState state = ProjectState::Registered;
    QDateTime added, updated;

    QJsonObject toJson() const;
    static std::optional<Project> fromJson(const QJsonObject& o);
};

struct RegisterResult {
    std::optional<Project> project;
    bool created = false; // false: the disc was already registered
    QString error;
};

class GameManager {
public:
    explicit GameManager(DataLayout layout);

    // Reads library.json; if it is missing or damaged, rebuilds the list from
    // the workspaces' metadata.json (the damaged index is kept as .bad).
    bool load(QString* error = nullptr);

    const QList<Project>& projects() const { return projects_; }
    std::optional<Project> find(const QString& id) const;
    std::optional<Project> findBySha256(const QString& sha256) const;

    // Workspace id for a disc: serial (or "UNKNOWN") + "_" + first 12 hex digits of the SHA-256.
    static QString workspaceId(const QString& serial, const QString& sha256);

    // Only a report with canDecompile() can be registered.
    RegisterResult registerDisc(const DiscReport& report);

    bool setState(const QString& id, ProjectState state, QString* error = nullptr);
    // The ISO moved: accepted only if the new file has the same SHA-256 (caller checks it).
    bool relocateIso(const QString& id, const QString& newPath, QString* error = nullptr);
    // Moves the workspace to <Backups>/<id>-<date> and drops it from the index.
    bool removeProject(const QString& id, QString* error = nullptr);

    const DataLayout& layout() const { return layout_; }

private:
    bool saveIndex(QString* error) const;
    bool writeMetadata(const Project& p, QString* error) const;
    void rebuildFromWorkspaces();

    DataLayout layout_;
    QList<Project> projects_;
};

} // namespace dbzl
