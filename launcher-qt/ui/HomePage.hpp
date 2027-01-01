// FR : Écran principal, disposition du dépôt de référence : colonne « JEUX » (logos) à gauche,
// panneau de détail à droite (bannière, jaquette, badge région, bloc de vérification, LANCER / SÉLECTIONNER ISO).
// Rien ne démarre seul : chaque action est un clic (ou A à la manette). Un clic sur la jaquette ouvre le menu du jeu.
#pragma once

#include "core/GameManager.hpp"

#include <QFrame>
#include <QPixmap>
#include <QWidget>

#include <optional>

class QComboBox;
class QLabel;
class QPushButton;
class QHBoxLayout;
class QVBoxLayout;

namespace dbzl::ui {

class CoverWidget;
class ElidedLabel;

struct HomeGame {
    QString gameId;
    QString title;
    QString logoPath;  // logo_<id>; empty: the title is written instead
    QString thumbPath; // a cover of the game, shown next to the title when there is no logo
    bool installed = false; // at least one ISO of this game in the library
};

struct HomeDetail {
    QString gameId;
    QString title;
    QString serialLine, regionLine;
    QString regionBadge;               // "JP", "EU"… empty = hidden
    QString coverPath, bannerPath;
    QString logoPath;                  // on the neutral cover
    QString coverTitle, coverSubtitle; // neutral cover when there is no image
    QList<QPair<QString, QString>> versions; // (project id, label) for the combo; shown when > 1
    QString currentProjectId;          // empty: no ISO of this game yet
    enum class State { None, Ok, Warn, Bad } state = State::None;
    QString statusText, statusInfo, hash;
    QString primaryText;
    bool primaryEnabled = false;
    bool selectIsoEnabled = true;
};

class GameLogo : public QFrame {
    Q_OBJECT
public:
    explicit GameLogo(QWidget* parent = nullptr);
    void setGame(const HomeGame& g);
    void setSelected(bool on);
    const QString& gameId() const { return id_; }

Q_SIGNALS:
    void clicked(const QString& gameId);

protected:
    void mouseReleaseEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void fitLogo();
    QPixmap logo_; // full size
    QString id_;
    QLabel* image_;
    QLabel* text_;
};

class HomePage : public QWidget {
    Q_OBJECT
public:
    explicit HomePage(QWidget* parent = nullptr);
    void setQuality(const QString& name, const QString& detail); // DEC-208, empty: hidden
    void setGames(const QList<HomeGame>& games, const QString& selectedGameId);
    void setDetail(const HomeDetail& d);
    void focusCover();

Q_SIGNALS:
    void gameSelected(const QString& gameId);
    void versionSelected(const QString& projectId);
    void coverClicked();
    void primaryClicked();
    void selectIsoClicked();
    void previousProject(); // previous game in the column (Left, LB)
    void nextProject();

protected:
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void fitCover();
    void setCompact(bool on);
    QLabel* count_;
    QVBoxLayout* logos_;
    QList<GameLogo*> logoWidgets_;
    QWidget* detailContent_;
    QLabel* title_;
    QComboBox* versions_;
    QLabel* serial_;
    QLabel* region_;
    QLabel* banner_;
    QString bannerPath_;
    CoverWidget* cover_;
    QHBoxLayout* columns_;
    QVBoxLayout* side_;
    QVBoxLayout* main_;
    bool compact_ = false;
    QLabel* badge_;
    QFrame* status_;
    QLabel* statusIcon_;
    QLabel* statusText_;
    QLabel* statusInfo_;
    ElidedLabel* hash_;
    ElidedLabel* quality_;
    QPushButton* primary_;
    QPushButton* selectIso_;
    QString selectedGame_;
};

} // namespace dbzl::ui
