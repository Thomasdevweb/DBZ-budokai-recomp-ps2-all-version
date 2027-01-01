// FR : Page « Trophées » (DEC-194) : Budokai 1, 2 et 3 séparés, un platine chacun.
#pragma once

#include "core/AssetManager.hpp"
#include "core/TrophyManager.hpp"

#include <QPixmap>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;

namespace dbzl::ui {

// The image of a trophy: the player's (image) or one drawn here, in a frame
// of the grade's colour; grey and dark until it is obtained.
QPixmap trophyPixmap(const Trophy& t, const QString& image, bool obtained, int size);
QString gradeLabel(TrophyGrade g);

class TrophyPage : public QWidget {
    Q_OBJECT
public:
    TrophyPage(const AssetManager& assets, const GameCatalog& catalog, const DataLayout& layout, QWidget* parent = nullptr);
    void showGame(const QString& gameId); // reads the trophies again
    void step(int delta);                 // previous / next game (L1 / R1)
    void focusList();
    const QString& gameId() const { return game_; }

Q_SIGNALS:
    void back();

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    const AssetManager& assets_;
    const GameCatalog& catalog_;
    DataLayout layout_;
    TrophyManager trophies_;
    QString game_;
    QList<QPushButton*> tabs_;
    QLabel* summary_;
    QProgressBar* bar_;
    QListWidget* list_;
};

} // namespace dbzl::ui
