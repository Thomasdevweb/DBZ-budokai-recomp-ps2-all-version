// FR : Bandeau « nouvelle version » (DEC-195) : vérification des releases GitHub, téléchargement et installation sur demande.
// One request to the GitHub API when the launcher starts (Settings > Général,
// « Rechercher les mises à jour ») or on demand; nothing about the player is
// sent. Nothing is downloaded or installed before a click.
#pragma once

#include "core/UpdateManager.hpp"

#include <QFrame>

#include <functional>

class QFile;
class QLabel;
class QNetworkAccessManager;
class QNetworkReply;
class QProgressBar;
class QPushButton;
class QThread;

namespace dbzl::ui {

class UpdateBar : public QFrame {
    Q_OBJECT
public:
    // temporaryDir and backupsDir: the launcher's own folders (DataLayout)
    UpdateBar(QString version, QString appDir, QString temporaryDir, QString backupsDir, QWidget* parent = nullptr);
    ~UpdateBar() override;

    // told: say also that there is nothing new or that the check failed
    void check(bool told);
    // The answer of GitHub (or the error); also called by the tests.
    void answer(const QByteArray& json, const QString& networkError, bool told);
    // false + reason while an update must wait (game running, decompilation)
    void setReady(std::function<QString()> why) { why_ = std::move(why); }

Q_SIGNALS:
    void restartRequested(const QString& program); // installed: start the new program, then quit

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    void say(const QString& text, bool update, bool progress = false);
    void act();
    void download();
    void install(const QString& zip);
    void stop();

    QString version_, appDir_, temporaryDir_, backupsDir_;
    ReleaseInfo release_;
    std::function<QString()> why_;
    QNetworkAccessManager* net_ = nullptr;
    QNetworkReply* reply_ = nullptr; // one request at a time
    QFile* file_ = nullptr;
    QThread* worker_ = nullptr;
    QLabel* text_;
    QProgressBar* progress_;
    QPushButton* update_;
    QPushButton* page_;
    QPushButton* close_;
};

} // namespace dbzl::ui
