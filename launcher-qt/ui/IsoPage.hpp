// FR : Vérification d'une ISO choisie : progression réelle du SHA-256 puis informations et verdict.
#pragma once

#include "core/IsoManager.hpp"

#include <QWidget>

#include <optional>

class QFrame;
class QLabel;
class QProgressBar;
class QPushButton;
class QVBoxLayout;

namespace dbzl::ui {

class ElidedLabel;

class IsoPage : public QWidget {
    Q_OBJECT
public:
    explicit IsoPage(QWidget* parent = nullptr);
    void startChecking(const QString& path);
    void setHashProgress(qint64 done, qint64 total, double bytesPerSecond);
    // existingProjectId: the disc is already registered (same SHA-256)
    void setReport(const DiscReport& r, const QString& existingProjectId, bool showTechnical, const QString& toolsError);

Q_SIGNALS:
    void decompileRequested();
    void openExistingRequested(const QString& projectId);
    void chooseAnotherRequested();
    void cancelRequested();
    void back();

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    QLabel* title_;
    QWidget* checking_;
    ElidedLabel* checkingFile_;
    QProgressBar* hashBar_;
    QLabel* hashInfo_;
    QPushButton* cancel_;
    QWidget* result_;
    QLabel* fields_[7];
    ElidedLabel* fileName_;
    ElidedLabel* sha_;
    QVBoxLayout* checks_;
    QFrame* verdict_;
    QLabel* verdictText_;
    QPushButton* decompile_;
    QPushButton* openExisting_;
    QPushButton* another_;
    QPushButton* back_;
    QString existingId_;
};

} // namespace dbzl::ui
