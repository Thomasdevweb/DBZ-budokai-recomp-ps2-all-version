// FR : Progression réelle de DÉCOMPILER (7 étapes) ou de la reconstruction avant JOUER.
#pragma once

#include "core/DecompilePipeline.hpp"

#include <QWidget>

class QLabel;
class QProgressBar;
class QPushButton;
class QPlainTextEdit;

namespace dbzl::ui {

class ElidedLabel;

class ProgressPage : public QWidget {
    Q_OBJECT
public:
    explicit ProgressPage(QWidget* parent = nullptr);
    // rebuild: the run is the incremental build before JOUER (steps 1, 6, 7 only)
    void start(const QString& gameTitle, bool rebuild);
    void setProgress(const PipelineProgress& p);
    void setFinished(const PipelineResult& r, const QString& logPath);
    void setCancelling();

Q_SIGNALS:
    void cancelRequested();
    void continueRequested(); // after a success
    void retryRequested();
    void openLogRequested();
    void back();

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    QLabel* title_;
    QLabel* subtitle_;
    QLabel* stepIcons_[7];
    QLabel* stepNames_[7];
    QProgressBar* global_;
    QProgressBar* step_;
    QLabel* stepTitle_;
    ElidedLabel* detail_;
    QLabel* stats_;
    QLabel* result_;
    QPlainTextEdit* warnings_;
    QPushButton* cancel_;
    QPushButton* cont_;
    QPushButton* retry_;
    QPushButton* log_;
    QPushButton* back_;
    int current_ = 0;
    bool rebuild_ = false;
    bool running_ = false;
};

} // namespace dbzl::ui
