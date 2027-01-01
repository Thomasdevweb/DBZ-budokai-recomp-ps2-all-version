// FR : « Mes jeux » : tous les projets (un par ISO), ouverture, ajout, retrait vers Backups après confirmation.
#pragma once

#include "core/GameManager.hpp"

#include <QWidget>

class QLabel;
class QListWidget;
class QPushButton;

namespace dbzl::ui {

class LibraryPage : public QWidget {
    Q_OBJECT
public:
    explicit LibraryPage(QWidget* parent = nullptr);
    // covers, logos: projectId -> image path (may be empty); the logo is used without a cover
    void setProjects(const QList<Project>& projects, const QHash<QString, QString>& covers, const QHash<QString, QString>& logos, const QString& selectedId, bool busy);
    QString selectedId() const;
    void focusList();

Q_SIGNALS:
    void openRequested(const QString& id);
    void addRequested();
    void removeRequested(const QString& id);
    void openFolderRequested(const QString& id);
    void back();

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    void updateButtons();
    QListWidget* list_;
    QLabel* empty_;
    QPushButton* open_;
    QPushButton* add_;
    QPushButton* folder_;
    QPushButton* remove_;
    QPushButton* back_;
    bool busy_ = false;
};

} // namespace dbzl::ui
