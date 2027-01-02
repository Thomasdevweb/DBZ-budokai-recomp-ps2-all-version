// FR : Fenêtre principale : navigation, enchaînement ISO -> DÉCOMPILER -> JOUER, travaux lourds hors du thread de l'interface.
#pragma once

#include "core/DecompilePipeline.hpp"
#include "core/DetachedGame.hpp"
#include "core/IsoManager.hpp"
#include "core/Quality.hpp"
#include "ui/AppContext.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QMainWindow>

#include <atomic>
#include <memory>

class QLabel;
class QLockFile;
class QProcess;
class QPushButton;
class QStackedWidget;
class QThread;
class UiTests; // tests/test_ui.cpp drives the real flows

namespace dbzl::ui {

class AccountPage;
class GamePage;
class GamepadNavigator;
class HomePage;
class IsoPage;
class LibraryPage;
class ModsPage;
class ProgressPage;
class SecretShortcut;
class SettingsPage;
class SiteClient;
class TrophyPage;
class UpdateBar;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(AppContext& ctx, GamepadNavigator* pad, SecretShortcut* secret, QWidget* parent = nullptr);
    void showSettings();
    static constexpr int kNewLanguage = 77; // exit code of the event loop: make the window again (DEC-213)
    void setStatus(const QString& text); // the running job, in the header
    ~MainWindow() override;
    // DEC-208: best picture of this machine, measured in the background
    void measureQuality(bool asked = false);
    void startSite(); // DEC-217: mods and trophies of the connected account
    void checkUpdates(bool told); // DEC-195; told: also when nothing is new

protected:
    void closeEvent(QCloseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    friend class ::UiTests;
    enum class Job { None, Inspect, Decompile, Rebuild };

    // navigation
    void showPage(QWidget* page);
    void showHome();
    void showGame();
    void showLibrary();
    void showMods(); // DEC-136
    void showTrophies(); // DEC-194
    void showAccount(); // DEC-217
    void sendTrophies();
    void showAccountName();
    void refreshAll();
    void refreshVersions();
    std::optional<Project> currentProject() const;
    void selectProject(const QString& id);
    void step(int delta);
    void selectGame(const QString& gameId);
    std::optional<Project> homeProject() const; // project shown on the home page for the selected game
    void homePrimary();

    // flows
    void chooseIso();
    void startInspect(const QString& path);
    void inspectFinished(const DiscReport& r);
    void registerAndDecompile();
    void startPipeline(const QString& projectId, bool rebuild);
    void askQuit();
    void pipelineFinished(const QString& projectId, bool rebuild, const PipelineResult& r);
    void requestCancel();
    void play();
    void launchGame(const Project& p);
    // DEC-143: the game runs on its own; the launcher quits once its window is open
    void launchDetached(const Project& p, const LaunchPlan& plan);
    bool gameActive() const { return gameProcess_ || startingGame_; }
    void removeProject(const QString& id);
    void changeCover();
    void openPath(const QString& path);
    void launchLegacy();

    // settings
    void settingChanged(const QString& key);
    void applySettings();
    bool setAutostart(bool on, QString* error);
    void clearCache();
    QString diagnostics() const;

    bool busy() const { return job_ != Job::None; }
    void notify(const QString& message);

    AppContext& ctx_;
    GamepadNavigator* pad_;
    SecretShortcut* secret_;
    QStackedWidget* stack_;
    QPushButton* navHome_;
    QPushButton* navLibrary_;
    QPushButton* navSettings_;
    QPushButton* navMods_;
    QPushButton* navTrophies_;
    QPushButton* navAccount_;
    QLabel* brand_;
    QLabel* logo_;
    QLayout* topLayout_;
    UpdateBar* updateBar_;
    QPushButton* status_;
    QString statusText_;
    HomePage* home_;
    GamePage* game_;
    IsoPage* iso_;
    ProgressPage* progress_;
    LibraryPage* library_;
    SettingsPage* settings_;
    QualityProbe* probe_ = nullptr;
    int probeTries_ = 0;
    void showQuality(const Quality& q);
    ModsPage* mods_;
    TrophyPage* trophies_;
    SiteClient* site_;
    AccountPage* account_;

    QString currentId_;
    QString selectedGameId_; // game highlighted in the JEUX column
    Job job_ = Job::None;
    QThread* worker_ = nullptr;
    std::shared_ptr<std::atomic_bool> cancel_;
    std::unique_ptr<QLockFile> lock_;
    QElapsedTimer jobClock_;
    std::optional<DiscReport> lastReport_;
    QString jobProjectId_;
    QHash<QString, QStringList> modified_; // project -> sources edited by the player (last build)
    QProcess* gameProcess_ = nullptr;
    std::unique_ptr<DetachedGame> startingGame_; // DEC-143: started, window not open yet
    QString gameProjectId_;
    QString lastIsoDir_;
    QPushButton* quit_ = nullptr; // none on Android
    QStringList redoAsked_; // DEC-218: the question is put once per game and per start of the launcher
    bool playAfterBuild_ = false; // JOUER: launch once the incremental build succeeds
};

} // namespace dbzl::ui
