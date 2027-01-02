// FR : Menu d'un jeu (après un clic sur la jaquette) : JOUER / DÉCOMPILER / REPRENDRE, AJOUTER / REMPLACER VOTRE ISO.
#pragma once

#include "core/GameManager.hpp"

#include <QWidget>

class QBoxLayout;
class QGridLayout;
class QLabel;
class QPushButton;

namespace dbzl::ui {

class CoverWidget;
class ElidedLabel;

struct GamePageInfo {
    bool isoPresent = true;
    bool gameRunning = false;
    bool outdated = false;      // DEC-218: translated by an older launcher, can be prepared again
    bool busy = false;          // a decompile / build job is running
    QString toolsError;         // tools missing: actions disabled, reason shown
    QStringList modifiedSources;
    QString lastRun;            // DEC-174: renderer and profile of the last game, "" before the first
    QString lastRunWarning;
    bool showTechnical = false;
    bool developer = false;     // Settings > Avancé > mode développeur: "Reconstruire seulement"
};

class GamePage : public QWidget {
    Q_OBJECT
public:
    explicit GamePage(QWidget* parent = nullptr);
    void setProject(const Project& p, const QString& coverPath, const QString& logoPath, const GamePageInfo& info);
    void focusPrimary();

Q_SIGNALS:
    void playRequested();
    void decompileRequested();
    void rebuildRequested();
    void addIsoRequested();
    void changeCoverRequested();
    void openFolderRequested();
    void libraryRequested();
    void back();

protected:
    void resizeEvent(QResizeEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    void addRow(const QString& label, QWidget* value);
    QBoxLayout* main_;
    CoverWidget* cover_;
    QLabel* title_;
    QLabel* badges_;
    QLabel* state_;
    QLabel* notice_;
    QGridLayout* grid_;
    int gridRows_ = 0;
    ElidedLabel* iso_;
    QLabel* size_;
    ElidedLabel* sha_;
    ElidedLabel* folder_;
    QLabel* platform_;
    QPushButton* primary_;
    QPushButton* redo_;
    QPushButton* addIso_;
    QPushButton* cover2_;
    QPushButton* folderBtn_;
    QPushButton* library_;
    QPushButton* rebuild_;
    QPushButton* back_;
    enum class Action { Play, Decompile, None } action_ = Action::None;
};

} // namespace dbzl::ui
