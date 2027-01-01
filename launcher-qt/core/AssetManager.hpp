// FR : Jaquettes : images du joueur dans Library/covers, jamais codées en dur.
// Lookup order for a project's cover (first file found wins):
//   covers/<project id>.<ext>          one dump in particular
//   covers/<serial>.<ext>              one version (e.g. SLPS-25174.png)
//   covers/<game id>_<region>.<ext>    one region (e.g. budokai1_jp.jpg)
//   covers/<game id>.<ext>             every version of a game (e.g. budokai1.jpg)
// then the same names in the image folders given to setImageDirs() (images
// installed next to the launcher, read only). Logos and banners of the game
// list: logo_<game id>_<region>, logo_<game id>, banner_<game id>. Trophy images:
// <Library>/trophies/<trophy id>.<ext>, then trophies/<trophy id> in the image folders.
// ext: png, jpg, jpeg, webp. Without an image, the interface draws a neutral
// one from the title. setCover() copies the chosen image under
// <serial>.<ext>; an existing cover is moved to Backups/, never overwritten.
#pragma once

#include "core/DataLayout.hpp"
#include "core/GameManager.hpp"

#include <QString>
#include <QStringList>

namespace dbzl {

class AssetManager {
public:
    explicit AssetManager(DataLayout layout);
    static QStringList imageExtensions();

    // Empty if the player has no cover for this project.
    QString coverFor(const Project& p) const;
    QString coverFor(const QString& projectId, const QString& serial, const QString& gameId) const;
    // the logo of a version (its region first); without serial, the game's
    QString logoFor(const QString& gameId, const QString& serial = {}) const;
    QString trophyIcon(const QString& trophyId) const; // empty: drawn by the launcher
    QString bannerFor(const QString& gameId) const;
    // read-only folders searched after the player's covers/
    void setImageDirs(const QStringList& dirs) { imageDirs_ = dirs; }
    const QStringList& imageDirs() const { return imageDirs_; }
    // Copies image (checked to be a PNG/JPEG/WebP by its first bytes) as the cover of this version.
    bool setCover(const Project& p, const QString& image, QString* error);

    // first existing image among these base names (covers/, then the image folders)
    QString find(const QStringList& names) const;

private:
    DataLayout layout_;
    QStringList imageDirs_;
};

} // namespace dbzl
