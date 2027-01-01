// FR : Mises à jour du lanceur (DEC-195) : lecture des releases GitHub et remplacement du paquet portable Windows.
// No network here (ui/UpdateBar.cpp does it): the list of releases is parsed,
// the newest version picked, and the downloaded package checked and put in
// place. The releases of this project are published as pre-releases, which
// GitHub's "latest" address leaves out: the whole list is read.
//
// What may be done depends on the installation:
//   Portable: Opendbzdc on Windows with portable.txt: replaced in place;
//   Page:     everything else (.deb, .rpm, AppImage, Flatpak, source tree):
//             the release's page is opened, the system's own way applies.
#pragma once

#include <QByteArray>
#include <QString>

#include <array>
#include <optional>

namespace dbzl {

struct ReleaseInfo {
    QString version; // "v0.0.101"
    QString pageUrl;
    // package of the portable version; empty when the release has none with a checksum
    QString assetUrl;
    QString sha256;
    qint64 size = 0;
    bool installable() const { return !assetUrl.isEmpty(); }
};

class UpdateManager {
public:
    static QString releasesUrl(); // GitHub API, last releases
    static QString pageUrl();     // the same for a browser
    static QString assetName();   // "Opendbzdc-Windows-x86_64-portable.zip"

    // "v0.0.100", "0.0.100", "v0.0.100-3-gabc1234" -> {0, 0, 100}; nullopt for anything else ("dev")
    static std::optional<std::array<int, 3>> parseVersion(const QString& s);
    // The newest published release if it is newer than current. Empty + error
    // when the answer cannot be read; empty without error: up to date.
    static std::optional<ReleaseInfo> newer(const QByteArray& json, const QString& current, QString* error = nullptr);

    enum class Kind { Portable, Page };
    static Kind kind(const QString& appDir);

    // Checks the package (size, SHA-256), unpacks it below workDir and returns
    // the folder that holds the new program; empty + error otherwise.
    static QString unpack(const QString& zip, const ReleaseInfo& r, const QString& workDir, QString* error);
    // Puts the files of newDir in appDir. What they replace is moved to
    // backupDir; data/ and portable.txt are never touched. If one file cannot
    // be replaced, everything is put back. (A program that runs can be
    // renamed on Windows, not overwritten: files are only ever renamed.)
    static bool replace(const QString& newDir, const QString& appDir, const QString& backupDir, QString* error);
};

} // namespace dbzl
