// FR : Page « Mods » du launcher Qt : liste, interrupteur par mod, priorité, conflits, import, restauration ; travaux lourds hors du thread de l'interface (DEC-136).
// Mods page (DEC-136). Every disk operation (scan, analysis, import, restore,
// hashing) runs on a worker thread through ModManager; the page only shows
// results. All controls are buttons or lists, so the gamepad navigator
// (directional focus, A = click, B = Escape = back) reaches all of them.
#pragma once

#include "core/ModManager.hpp"

#include <QSet>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>

class QComboBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QThread;
class QVBoxLayout;
class UiTests;

namespace dbzl::ui {

struct AppContext;

class ModsPage : public QWidget {
    Q_OBJECT
public:
    explicit ModsPage(AppContext& ctx, QWidget* parent = nullptr);
    ~ModsPage() override;

    // Version the compatibility is checked against (the selected game's serial).
    void setCurrentVersion(const QString& serial);
    // Rescans the mods folder (worker thread).
    void reload();
    void focusFirst();
    bool busy() const { return job_ != nullptr; }

Q_SIGNALS:
    void openFolderRequested(const QString& path);
    void back();

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    friend class ::UiTests;
    struct Result {
        QList<ModInfo> mods;
        QStringList log;
        ModAnalysis analysis;
        QString message, error; // of the action run before the scan
        QStringList details;
    };
    using Action = std::function<void(const ModManager&, Result&, const ProgressFn&, const std::atomic_bool*)>;

    // Runs action then a scan and the conflict analysis on a worker thread.
    void run(const QString& what, Action action);
    void finished(const Result& r);
    void rebuildRows();
    void showDetails(const QString& id);
    void checkCritical();
    void fillVersions();
    QString currentSerial() const;

    void toggle(const QString& id, bool on);
    void moveMod(const QString& id, int delta);
    void importFolder();
    void importArchive();
    void removeMod(const QString& id);
    void restore();

    AppContext& ctx_;
    ModManager mods_;
    QComboBox* version_;
    QWidget* rowsHost_;
    QVBoxLayout* rows_;
    QLabel* empty_;
    QLabel* details_;
    QListWidget* conflicts_;
    QLabel* jobText_;
    QProgressBar* progress_;
    QPushButton* cancel_;
    QPushButton* importDir_;
    QPushButton* importZip_;
    QPushButton* openDir_;
    QPushButton* restore_;
    QPushButton* remove_;
    QPushButton* back_;

    QList<ModInfo> list_;
    ModAnalysis analysis_;
    QString selected_;      // mod whose details are shown
    QString focusKey_;      // "<id>/<button>" focused before a rebuild
    QString wantedSerial_;
    QSet<QString> kept_;    // critical conflicts the player chose to keep (this session)
    bool asking_ = false;
    QThread* job_ = nullptr;
    std::shared_ptr<std::atomic_bool> cancelFlag_;
};

} // namespace dbzl::ui
