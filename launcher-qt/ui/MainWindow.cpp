// FR : Fenêtre principale du DBZ Launcher.
#include "ui/MainWindow.hpp"

#include "core/Lang.hpp"

#include "ui/SiteWidgets.hpp"

#include "core/Device.hpp"
#include "core/GameRunner.hpp"
#include "core/Logger.hpp"
#include "ui/AccountPage.hpp"
#include "ui/GamePage.hpp"
#include "ui/GamepadNavigator.hpp"
#include "ui/HomePage.hpp"
#include "ui/IsoPage.hpp"
#include "ui/LibraryPage.hpp"
#include "ui/ModsPage.hpp"
#include "ui/ProgressPage.hpp"
#include "ui/SecretShortcut.hpp"
#include "ui/SettingsPage.hpp"
#include "ui/SiteClient.hpp"
#include "ui/Theme.hpp"
#include "ui/TrophyPage.hpp"
#include "ui/UpdateBar.hpp"
#include "ui/PathChooser.hpp"
#include "ui/Widgets.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLockFile>
#include <QMessageBox>
#include <QKeyEvent>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtMath>

#ifdef Q_OS_ANDROID
#include "core/AndroidHost.hpp"
#endif

namespace dbzl::ui {

namespace {
constexpr int kProgressIntervalMs = 100; // UI updates from workers, at most 10 per second

bool confirm(QWidget* parent, const QString& title, const QString& text, const QString& yes, const QString& no = TR("Annuler")) {
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton, parent);
    QPushButton* y = box.addButton(yes, QMessageBox::AcceptRole);
    QPushButton* n = box.addButton(no, QMessageBox::RejectRole);
    box.setDefaultButton(n); // the safe answer is the default
    box.setEscapeButton(n);
    box.exec();
    return box.clickedButton() == y;
}

void info(QWidget* parent, const QString& title, const QString& text, QMessageBox::Icon icon = QMessageBox::Information) {
    QMessageBox box(icon, title, text, QMessageBox::Ok, parent);
    box.exec();
}
} // namespace

MainWindow::MainWindow(AppContext& ctx, GamepadNavigator* pad, SecretShortcut* secret, QWidget* parent)
    : QMainWindow(parent), ctx_(ctx), pad_(pad), secret_(secret) {
    setWindowTitle(QStringLiteral("Opendbzdc")); // DEC-192
    if (const QString icon = ctx_.assets.find({QStringLiteral("launcher_icon")}); !icon.isEmpty()) setWindowIcon(QIcon(icon));
#ifndef Q_OS_ANDROID
#ifndef Q_OS_ANDROID // there the system gives the window its size, and the screen may still turn
    setMinimumSize(QSize(800, 560).boundedTo(screen()->availableGeometry().size()));
#endif
#endif
    resize(1280, 800); // Steam Deck screen

    auto* root = new SkyWidget;
    auto* rl = new QVBoxLayout(root);
    rl->setContentsMargins(0, 0, 0, 0);
#ifdef Q_OS_ANDROID
    // the camera's notch, on either side (the screen may be turned over)
    const int notch = qCeil(android::notch() / devicePixelRatioF());
    rl->setContentsMargins(notch, 0, notch, 0);
#endif
    rl->setSpacing(0);

    auto* top = new QWidget;
    top->setObjectName(QStringLiteral("topBar"));
    auto* tl = new QHBoxLayout(top);
    topLayout_ = tl;
    tl->setContentsMargins(16, 14, 12, 10); // room for the Mods button at 800 px (DEC-136)
    tl->setSpacing(4);
    // header of the site: the logo, which carries the name (DEC-204)
    logo_ = new QLabel;
    logo_->setAccessibleName(QStringLiteral("Opendbzdc"));
    brand_ = new QLabel;
    brand_->setObjectName(QStringLiteral("appTitle"));
    brand_->setText(QStringLiteral("Launcher"));
    navHome_ = new SlantButton(TR("Accueil"));
    navLibrary_ = new SlantButton(TR("Mes jeux"));
    navSettings_ = new SlantButton(TR("Paramètres"));
    navMods_ = new SlantButton(TR("Mods"));
    navTrophies_ = new SlantButton(TR("Trophées"));
    navAccount_ = new SlantButton;
    for (QPushButton* b : {navHome_, navLibrary_, navTrophies_, navMods_, navSettings_, navAccount_}) {
        b->setObjectName(QStringLiteral("nav"));
        b->setCheckable(true);
    }
    status_ = new SlantButton;
    status_->setObjectName(QStringLiteral("nav"));
    status_->setMinimumWidth(1); // never holds the window wider than asked (setStatus shortens it)
    status_->hide();
    tl->addWidget(logo_);
    tl->addWidget(brand_);
    tl->addStretch(1);
    tl->addWidget(status_);
    tl->addSpacing(4);
    tl->addWidget(navHome_);
    tl->addWidget(navLibrary_);
    tl->addWidget(navTrophies_);
    tl->addWidget(navMods_);
    tl->addWidget(navSettings_);
    tl->addWidget(navAccount_);
#ifndef Q_OS_ANDROID
    // DEC-219: full screen on a Steam Deck, the window has no cross of its own
    quit_ = new SlantButton(QStringLiteral("×")); // in the launcher's own font
    quit_->setObjectName(QStringLiteral("nav"));
    quit_->setStyleSheet(QStringLiteral("font-size: 22pt; padding: 0px 12px;"));
    quit_->setMinimumWidth(1); // never holds the window wider than asked
    quit_->setAccessibleName(TR("Quitter"));
    quit_->setToolTip(TR("Quitter"));
    tl->addWidget(quit_);
    connect(quit_, &QPushButton::clicked, this, &MainWindow::askQuit);
#endif
    rl->addWidget(top);
    updateBar_ = new UpdateBar(QStringLiteral(DBZL_VERSION), QApplication::applicationDirPath(), ctx_.layout.temporary(), ctx_.layout.backups());
    updateBar_->setReady([this] {
        return gameActive() || busy() ? TR("Terminez la partie ou la décompilation en cours, puis relancez la mise à jour.") : QString();
    });
    rl->addWidget(updateBar_);

    stack_ = new QStackedWidget;
    home_ = new HomePage;
    game_ = new GamePage;
    iso_ = new IsoPage;
    progress_ = new ProgressPage;
    library_ = new LibraryPage;
    settings_ = new SettingsPage(ctx_.settings);
    mods_ = new ModsPage(ctx_);
    trophies_ = new TrophyPage(ctx_.assets, ctx_.catalog, ctx_.layout);
    site_ = new SiteClient(ctx_.siteUrl, ctx_.account, this); // DEC-217
    account_ = new AccountPage(*site_);
    mods_->setSite(site_);
    showAccountName();
    for (QWidget* w : std::initializer_list<QWidget*>{home_, game_, iso_, progress_, library_, settings_, mods_, trophies_, account_}) stack_->addWidget(w);
    stack_->setMinimumHeight(200); // the tallest page does not stretch the others on a phone
    rl->addWidget(stack_, 1);
    setCentralWidget(root);

    // ---- navigation ------------------------------------------------------
    connect(navHome_, &QPushButton::clicked, this, &MainWindow::showHome);
    connect(navLibrary_, &QPushButton::clicked, this, &MainWindow::showLibrary);
    connect(navSettings_, &QPushButton::clicked, this, &MainWindow::showSettings);
    connect(navMods_, &QPushButton::clicked, this, &MainWindow::showMods);
    connect(navAccount_, &QPushButton::clicked, this, &MainWindow::showAccount);
    connect(account_, &AccountPage::back, this, &MainWindow::showHome);
    connect(account_, &AccountPage::modsRequested, this, &MainWindow::showMods);
    connect(site_, &SiteClient::accountChanged, this, [this] {
        showAccountName();
        sendTrophies();
    });
    connect(navTrophies_, &QPushButton::clicked, this, &MainWindow::showTrophies);
    connect(trophies_, &TrophyPage::back, this, &MainWindow::showHome);
    connect(settings_, &SettingsPage::checkUpdatesRequested, this, [this] { checkUpdates(true); });
    connect(updateBar_, &UpdateBar::restartRequested, this, [this](const QString& program) {
        if (QProcess::startDetached(program, {}, QFileInfo(program).absolutePath())) close();
    });
    connect(mods_, &ModsPage::back, this, &MainWindow::showHome);
    connect(mods_, &ModsPage::openFolderRequested, this, &MainWindow::openPath);
    connect(status_, &QPushButton::clicked, this, [this] {
        if (job_ == Job::Inspect) showPage(iso_);
        else if (busy()) showPage(progress_);
        else if (gameProcess_) showGame();
    });

    connect(home_, &HomePage::coverClicked, this, [this] {
        // the cover opens the game's menu; without an ISO of this game, the file chooser
        if (auto p = homeProject()) {
            selectProject(p->id);
            showGame();
        } else {
            chooseIso();
        }
    });
    connect(home_, &HomePage::gameSelected, this, &MainWindow::selectGame);
    connect(home_, &HomePage::versionSelected, this, [this](const QString& id) {
        selectProject(id);
        refreshAll();
    });
    connect(home_, &HomePage::primaryClicked, this, &MainWindow::homePrimary);
    connect(home_, &HomePage::selectIsoClicked, this, &MainWindow::chooseIso);
    connect(home_, &HomePage::previousProject, this, [this] { step(-1); });
    connect(home_, &HomePage::nextProject, this, [this] { step(1); });

    connect(game_, &GamePage::playRequested, this, &MainWindow::play);
    connect(game_, &GamePage::decompileRequested, this, [this] {
        if (auto p = currentProject()) startPipeline(p->id, false);
    });
    connect(game_, &GamePage::rebuildRequested, this, [this] {
        if (auto p = currentProject()) startPipeline(p->id, true);
    });
    connect(game_, &GamePage::addIsoRequested, this, &MainWindow::chooseIso);
    connect(game_, &GamePage::changeCoverRequested, this, &MainWindow::changeCover);
    connect(game_, &GamePage::openFolderRequested, this, [this] {
        if (auto p = currentProject()) openPath(p->dir);
    });
    connect(game_, &GamePage::libraryRequested, this, &MainWindow::showLibrary);
    connect(game_, &GamePage::back, this, &MainWindow::showHome);

    connect(iso_, &IsoPage::cancelRequested, this, [this] {
        if (job_ == Job::Inspect && cancel_) *cancel_ = true;
    });
    connect(iso_, &IsoPage::decompileRequested, this, &MainWindow::registerAndDecompile);
    connect(iso_, &IsoPage::openExistingRequested, this, [this](const QString& id) {
        selectProject(id);
        showGame();
    });
    connect(iso_, &IsoPage::chooseAnotherRequested, this, &MainWindow::chooseIso);
    connect(iso_, &IsoPage::back, this, [this] {
        if (job_ != Job::Inspect) currentProject() ? showGame() : showHome();
    });

    connect(progress_, &ProgressPage::cancelRequested, this, &MainWindow::requestCancel);
    connect(progress_, &ProgressPage::continueRequested, this, &MainWindow::showGame);
    connect(progress_, &ProgressPage::retryRequested, this, [this] {
        if (!jobProjectId_.isEmpty()) startPipeline(jobProjectId_, false);
    });
    connect(progress_, &ProgressPage::openLogRequested, this, [this] {
        if (auto p = ctx_.games.find(jobProjectId_)) openPath(p->dir + QStringLiteral("/logs"));
    });
    connect(progress_, &ProgressPage::back, this, &MainWindow::showGame);

    connect(library_, &LibraryPage::openRequested, this, [this](const QString& id) {
        selectProject(id);
        showGame();
    });
    connect(library_, &LibraryPage::addRequested, this, &MainWindow::chooseIso);
    connect(library_, &LibraryPage::removeRequested, this, &MainWindow::removeProject);
    connect(library_, &LibraryPage::openFolderRequested, this, [this](const QString& id) {
        if (auto p = ctx_.games.find(id)) openPath(p->dir);
    });
    connect(library_, &LibraryPage::back, this, &MainWindow::showHome);

    connect(settings_, &SettingsPage::changed, this, &MainWindow::settingChanged);
    connect(settings_, &SettingsPage::back, this, &MainWindow::showHome);
    connect(settings_, &SettingsPage::openDataFolderRequested, this, [this] { openPath(ctx_.layout.library()); });
    connect(settings_, &SettingsPage::openLogsRequested, this, [this] { openPath(ctx_.layout.logs()); });
    connect(settings_, &SettingsPage::versionChosen, this, [this](const QString& id) {
        selectProject(id); // same choice as the home page's version list (DEC-128)
        refreshAll();
    });
    connect(settings_, &SettingsPage::clearCacheRequested, this, &MainWindow::clearCache);
    probe_ = new QualityProbe(ctx_.tools.game(), ctx_.layout.root(), this); // DEC-208
    connect(probe_, &QualityProbe::finished, this, [this](const Quality& q, const QString& error) {
        Logger::instance().log(error.isEmpty() ? LogLevel::Info : LogLevel::Warning, QStringLiteral("quality"),
                               error.isEmpty() ? TR("%1, %2 lignes, images lourdes %3 ms").arg(q.gpu).arg(q.lines).arg(q.frameMs, 0, 'f', 1) : error);
        showQuality(q);
        if (probe_->disturbed() && ++probeTries_ < 10) QTimer::singleShot(60000, this, [this] { measureQuality(); });
    });
    connect(settings_, &SettingsPage::measureRequested, this, [this] { measureQuality(true); });
    showQuality(loadQuality(ctx_.layout.root()));
    connect(settings_, &SettingsPage::resetRequested, this, [this] {
        if (!confirm(this, TR("Réinitialiser"),
                     TR("Remettre tous les paramètres du lanceur à leur valeur par défaut ?\n"
                                    "Vos jeux, projets, sauvegardes et jaquettes ne sont pas touchés."),
                     TR("Réinitialiser")))
            return;
        ctx_.settings.resetToDefaults();
        QString err;
        if (!ctx_.settings.save(&err)) info(this, TR("Paramètres"), err, QMessageBox::Warning);
        settings_->reload();
        applySettings();
        setAutostart(false, nullptr);
    });

    if (pad_) {
        connect(pad_, &GamepadNavigator::previousRequested, this, [this] {
            if (stack_->currentWidget() == home_) step(-1);
            else if (stack_->currentWidget() == trophies_) trophies_->step(-1);
        });
        connect(pad_, &GamepadNavigator::nextRequested, this, [this] {
            if (stack_->currentWidget() == home_) step(1);
            else if (stack_->currentWidget() == trophies_) trophies_->step(1);
        });
    }
    if (secret_) connect(secret_, &SecretShortcut::triggered, this, &MainWindow::launchLegacy);

    // ---- initial state -------------------------------------------------
    const QString last = ctx_.settings.stringValue(QStringLiteral("interface/lastProject"));
    if (ctx_.games.find(last)) currentId_ = last;
    else if (!ctx_.games.projects().isEmpty()) currentId_ = ctx_.games.projects().first().id;
    if (auto p = currentProject()) selectedGameId_ = p->gameId;
    lastIsoDir_ = ctx_.settings.stringValue(QStringLiteral("games/isoFolder"));
    applySettings();
    refreshAll();
    showHome();
}

MainWindow::~MainWindow() {
    if (worker_) {
        if (cancel_) *cancel_ = true;
        worker_->wait();
    }
}

// ============================================================ navigation ==
void MainWindow::showPage(QWidget* page) {
    const bool changed = stack_->currentWidget() != page;
    stack_->setCurrentWidget(page);
    navHome_->setChecked(page == home_ || page == game_);
    navLibrary_->setChecked(page == library_);
    navSettings_->setChecked(page == settings_);
    navMods_->setChecked(page == mods_);
    navTrophies_->setChecked(page == trophies_);
    navAccount_->setChecked(page == account_);
    if (changed) fadeIn(page);
}

void MainWindow::showHome() {
    refreshAll();
    showPage(home_);
    home_->focusCover();
}

void MainWindow::showGame() {
    if (!currentProject()) return showHome();
    refreshAll();
    showPage(game_);
    game_->focusPrimary();
}

void MainWindow::showLibrary() {
    refreshAll();
    showPage(library_);
    library_->focusList();
}

// DEC-136: mods of the shared mods folder, checked against the selected version
void MainWindow::showMods() {
    const auto p = currentProject() ? currentProject() : homeProject();
    mods_->setCurrentVersion(p ? p->serial : QString());
    showPage(mods_);
    mods_->reload(); // worker thread: scan and conflicts
    mods_->focusFirst();
}

// DEC-194: trophies of the game selected on the home page
void MainWindow::showTrophies() {
    trophies_->showGame(selectedGameId_);
    showPage(trophies_);
    trophies_->focusList();
}

// DEC-217: the launcher's account on the site
void MainWindow::showAccount() {
    if (!site_->available()) { // Android: the browser
        navAccount_->setChecked(false);
        openOutside(QUrl(QStringLiteral("https://opendbz.hunterz-assaderie.com/login/?lang=") + language()));
        return;
    }
    account_->refresh();
    showPage(account_);
    account_->focusFirst();
}

void MainWindow::showAccountName() {
    const QString name = ctx_.account.userName();
    // a long name does not push the other buttons out of an 800 px window
    navAccount_->setText(!ctx_.account.connected() ? TR("Connexion") : name.size() > 9 ? name.left(8) + QStringLiteral("…") : name);
    navAccount_->setToolTip(ctx_.account.connected() ? TR("Connecté : %1").arg(name) : TR("Connecter le lanceur à votre compte du site"));
}

void MainWindow::startSite() {
    if (!site_->available() || !ctx_.account.connected()) return;
    mods_->reload(); // installs what was chosen on the site meanwhile
    sendTrophies();
}

void MainWindow::sendTrophies() {
    if (!ctx_.account.connected()) return;
    const TrophyManager all = TrophyManager::builtin();
    QHash<QString, QDateTime> earned;
    for (const QString& g : all.games()) earned.insert(all.obtained(g, ctx_.catalog, ctx_.layout));
    site_->sendTrophies(earned);
}

void MainWindow::showQuality(const Quality& q) {
    const QString text = q.valid() ? QStringLiteral("%1 — %2").arg(q.name(), q.gpu) : QString();
    settings_->setQuality(text, false);
    home_->setQuality(q.name(), text);
}

void MainWindow::measureQuality(bool asked) {
    if (busy() || gameActive()) return; // the machine is not free: the measure would be wrong
    if (probe_->start(device::screen(), asked)) settings_->setQuality({}, true);
}

void MainWindow::checkUpdates(bool told) { updateBar_->check(told); }

void MainWindow::showSettings() {
    settings_->setDiagnostics(diagnostics());
    refreshVersions();
    showPage(settings_);
    settings_->focusCategories();
}

std::optional<Project> MainWindow::currentProject() const { return ctx_.games.find(currentId_); }

void MainWindow::selectProject(const QString& id) {
    const auto p = ctx_.games.find(id);
    if (!p) return;
    currentId_ = id;
    selectedGameId_ = p->gameId;
    if (ctx_.settings.stringValue(QStringLiteral("interface/lastProject")) != id) {
        ctx_.settings.setValue(QStringLiteral("interface/lastProject"), id);
        ctx_.settings.save();
    }
}

namespace {
// games of the catalogue, in its order, with their title
QList<QPair<QString, QString>> catalogGames(const GameCatalog& c) {
    QList<QPair<QString, QString>> out;
    for (const CatalogVersion& v : c.versions()) {
        bool seen = false;
        for (const auto& g : out) seen = seen || g.first == v.gameId;
        if (!seen && !v.gameId.isEmpty()) out << qMakePair(v.gameId, v.title);
    }
    return out;
}
} // namespace

void MainWindow::step(int delta) {
    const auto games = catalogGames(ctx_.catalog);
    if (games.size() < 2) return;
    int i = 0;
    for (int k = 0; k < games.size(); ++k)
        if (games[k].first == selectedGameId_) i = k;
    selectGame(games[(i + delta + games.size()) % games.size()].first);
}

void MainWindow::selectGame(const QString& gameId) {
    selectedGameId_ = gameId;
    if (auto p = currentProject(); !p || p->gameId != gameId)
        for (const Project& q : ctx_.games.projects())
            if (q.gameId == gameId) {
                selectProject(q.id);
                break;
            }
    refreshAll();
    if (stack_->currentWidget() == home_) fadeIn(home_, 140);
}

std::optional<Project> MainWindow::homeProject() const {
    if (auto p = currentProject(); p && p->gameId == selectedGameId_) return p;
    for (const Project& q : ctx_.games.projects())
        if (q.gameId == selectedGameId_) return q;
    return std::nullopt;
}

void MainWindow::homePrimary() {
    const auto p = homeProject();
    if (!p) return chooseIso();
    selectProject(p->id);
    if (p->state == ProjectState::Decompiled) play();
    else startPipeline(p->id, false);
}

// DEC-128: the versions of the selected game for Settings > Jeux
void MainWindow::refreshVersions() {
    QList<QPair<QString, QString>> vs;
    QString title;
    for (const auto& g : catalogGames(ctx_.catalog))
        if (g.first == selectedGameId_) title = g.second;
    for (const Project& q : ctx_.games.projects()) {
        if (q.gameId != selectedGameId_) continue;
        const auto cv = ctx_.catalog.find(q.serial);
        QString label = QStringLiteral("%1 — %2").arg(translated(q.region.isEmpty() ? GameCatalog::regionFromSerial(q.serial) : q.region), q.serial);
        if (cv && !cv->folder.isEmpty()) label += QStringLiteral(" (%1)").arg(cv->folder);
        if (q.state != ProjectState::Decompiled) label += TR(" — à décompiler");
        vs << qMakePair(q.id, label);
    }
    settings_->setVersions(title, vs, currentId_);
}

void MainWindow::refreshAll() {
    const QList<Project>& ps = ctx_.games.projects();
    if (!currentId_.isEmpty() && !ctx_.games.find(currentId_)) currentId_ = ps.isEmpty() ? QString() : ps.first().id;
    if (currentId_.isEmpty() && !ps.isEmpty()) currentId_ = ps.first().id;
    const auto p = currentProject();
    const auto games = catalogGames(ctx_.catalog);
    if (selectedGameId_.isEmpty()) selectedGameId_ = p ? p->gameId : (games.isEmpty() ? QString() : games.first().first);

    // ---- home: JEUX column + detail -------------------------------------
    QList<HomeGame> hg;
    for (const auto& g : games) {
        HomeGame h;
        h.gameId = g.first;
        h.title = g.second;
        // the logo of the version in use, else the game's
        QString serial;
        for (const Project& q : ps) {
            if (q.gameId != g.first) continue;
            h.installed = true;
            if (serial.isEmpty() || q.id == currentId_) serial = q.serial;
        }
        h.logoPath = ctx_.assets.logoFor(g.first, serial);
        // without a logo: the cover of the player's version
        for (const Project& q : ps)
            if (q.gameId == g.first && h.thumbPath.isEmpty()) h.thumbPath = ctx_.assets.coverFor(q);
        hg << h;
    }
    home_->setGames(hg, selectedGameId_);

    HomeDetail d;
    d.gameId = selectedGameId_;
    for (const auto& g : games)
        if (g.first == selectedGameId_) d.title = g.second;
    const auto hp = homeProject();
    d.logoPath = ctx_.assets.logoFor(selectedGameId_, hp ? hp->serial : QString());
    if (hp) {
        const bool isoThere = QFileInfo::exists(hp->isoPath);
        const QString code = GameCatalog::regionCode(hp->serial).toUpper();
        d.title = hp->title + (hp->edition.isEmpty() ? QString() : QStringLiteral(" — ") + hp->edition);
        d.serialLine = TR("Serial : %1").arg(hp->serial);
        d.regionLine = TR("Région : %1%2").arg(translated(hp->region), hp->localTitle.isEmpty() ? QString() : QStringLiteral(" · ") + hp->localTitle);
        d.regionBadge = code;
        // the cover belongs to the version its SHA-256 identified; without an image, its logo
        d.coverPath = ctx_.assets.coverFor(*hp);
        if (!d.coverPath.isEmpty()) d.bannerPath = d.logoPath.isEmpty() ? ctx_.assets.bannerFor(selectedGameId_) : d.logoPath;
        d.coverTitle = hp->title;
        d.coverSubtitle = QStringLiteral("%1 · %2").arg(translated(hp->region), hp->serial);
        d.currentProjectId = hp->id;
        for (const Project& q : ps)
            if (q.gameId == selectedGameId_)
                d.versions << qMakePair(q.id, QStringLiteral("%1 · %2 · %3").arg(translated(q.region), q.serial, q.isoFileName));
        d.hash = QStringLiteral("SHA-256 %1").arg(hp->sha256);
        const bool blocked = busy() || gameActive() || !ctx_.toolsError.isEmpty();
        switch (hp->state) {
        case ProjectState::Decompiled:
            d.state = HomeDetail::State::Ok;
            d.statusText = TR("ISO vérifiée · prêt à jouer");
            d.statusInfo = TR("Jeu reconstruit en code natif (sans émulation). JOUER recompile seulement les sources modifiées.");
            if (translationOutdated(*hp, ctx_.catalog))
                d.statusInfo = TR("Jeu préparé avec une ancienne version : refaites la préparation pour jouer à 60 images/s.");
            d.primaryText = gameActive() ? TR("JEU EN COURS…") : playLabel();
            break;
        case ProjectState::Registered:
            d.state = HomeDetail::State::Warn;
            d.statusText = TR("ISO vérifiée · à décompiler");
            d.statusInfo = TR("La décompilation prépare le jeu une seule fois (quelques minutes).");
            d.primaryText = TR("DÉCOMPILER");
            break;
        case ProjectState::Decompiling:
            d.state = HomeDetail::State::Warn;
            d.statusText = TR("Décompilation interrompue");
            d.statusInfo = TR("Le travail déjà fait est conservé : elle reprendra où elle s'est arrêtée.");
            d.primaryText = TR("REPRENDRE");
            break;
        case ProjectState::Failed:
            d.state = HomeDetail::State::Bad;
            d.statusText = TR("Échec de la dernière décompilation");
            d.statusInfo = TR("Détails dans le journal du projet (menu du jeu > Ouvrir le dossier).");
            d.primaryText = TR("RÉESSAYER");
            break;
        }
        if (const auto cv = ctx_.catalog.find(hp->serial); cv && cv->support == SupportLevel::Experimental) { // DEC-191
            d.statusText += TR(" · EXPÉRIMENTAL");
            d.statusInfo += TR(" Version essayée jusqu'aux combats seulement : un arrêt ou un défaut est possible.");
        }
        if (!isoThere) {
            d.state = HomeDetail::State::Bad;
            d.statusText = TR("ISO introuvable");
            d.statusInfo = TR("Rebranchez le disque qui la contient, ou sélectionnez-la à nouveau (le projet est retrouvé grâce à son empreinte).");
        }
        if (!ctx_.toolsError.isEmpty()) d.statusInfo = ctx_.toolsError;
        d.primaryEnabled = isoThere && !blocked;
    } else {
        // no ISO of this game: say plainly whether the engine can rebuild it
        bool playable = false, experimental = false;
        for (const CatalogVersion& v : ctx_.catalog.versions())
            if (v.gameId == selectedGameId_ && GameCatalog::rebuilt(v.support)) {
                playable = true;
                experimental = v.support == SupportLevel::Experimental;
                d.serialLine = (experimental ? TR("Version expérimentale : %1 (%2)") : TR("Version prise en charge : %1 (%2)")).arg(v.serial, translated(v.region));
            }
        d.coverTitle = d.title;
        d.coverSubtitle = TR("Aucune ISO");
        d.state = playable ? HomeDetail::State::None : HomeDetail::State::Bad;
        d.statusText = playable ? TR("Aucune ISO sélectionnée") : TR("Non pris en charge");
        d.statusInfo = playable ? TR("Sélectionnez l'ISO de votre jeu : elle est vérifiée (structure, serial, SHA-256) puis jamais modifiée.")
                                : TR("Ce jeu est reconnu mais n'est pas encore reconstruit par le moteur : il ne peut pas être lancé.");
        d.primaryText = TR("JOUER");
        d.primaryEnabled = false;
    }
    d.selectIsoEnabled = !busy();
    home_->setDetail(d);

    if (p) {
        GamePageInfo gi;
        gi.isoPresent = QFileInfo::exists(p->isoPath);
        gi.gameRunning = gameActive();
        gi.outdated = p->state == ProjectState::Decompiled && translationOutdated(*p, ctx_.catalog);
        gi.busy = busy();
        gi.toolsError = ctx_.toolsError;
        gi.modifiedSources = modified_.value(p->id);
        gi.lastRun = GameRunner::lastRun(p->dir, &gi.lastRunWarning); // DEC-174
        gi.showTechnical = ctx_.settings.boolValue(QStringLiteral("interface/showTechnicalInfo"));
        gi.developer = ctx_.settings.boolValue(QStringLiteral("advanced/developerMode"));
        game_->setProject(*p, ctx_.assets.coverFor(*p), ctx_.assets.logoFor(p->gameId, p->serial), gi);
    }
    QHash<QString, QString> covers, logos;
    for (const Project& q : ps) {
        covers.insert(q.id, ctx_.assets.coverFor(q));
        logos.insert(q.id, ctx_.assets.logoFor(q.gameId, q.serial));
    }
    library_->setProjects(ps, covers, logos, currentId_, busy());
    refreshVersions();
}

// ================================================================= ISO ==
void MainWindow::chooseIso() {
    if (busy()) {
        info(this, TR("Opération en cours"), TR("Attendez la fin de l'opération en cours (ou annulez-la) avant d'ajouter une ISO."));
        return;
    }
    QString dir = lastIsoDir_;
    if (dir.isEmpty() || !QFileInfo(dir).isDir()) dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    // the filter only helps browsing; the format is identified from the content, never from the extension
    const QString path = chooseFile(this, TR("Choisir l'ISO de votre jeu"), dir,
                                                      TR("Images de disque (*.iso *.bin *.img);;Tous les fichiers (*)"));
    if (path.isEmpty()) return;
    lastIsoDir_ = QFileInfo(path).absolutePath();
    startInspect(path);
}

void MainWindow::startInspect(const QString& path) {
    job_ = Job::Inspect;
    cancel_ = std::make_shared<std::atomic_bool>(false);
    jobClock_.start();
    iso_->startChecking(path);
    showPage(iso_);
    setStatus(TR("Vérification de l'ISO…"));
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("vérification de %1").arg(path));

    const GameCatalog catalog = ctx_.catalog;
    const QString cache = ctx_.hashCache();
    auto cancel = cancel_;
    QPointer<MainWindow> self(this);
    worker_ = QThread::create([self, catalog, cache, path, cancel] {
        QElapsedTimer last;
        last.start();
        QElapsedTimer clock;
        clock.start();
        IsoManager im(catalog, cache);
        const DiscReport r = im.inspect(path, [&](qint64 done, qint64 total) {
            if (last.elapsed() < kProgressIntervalMs && done < total) return;
            last.restart();
            const double bps = clock.elapsed() > 200 ? double(done) * 1000.0 / double(clock.elapsed()) : 0.0;
            QMetaObject::invokeMethod(qApp, [self, done, total, bps] {
                if (self) self->iso_->setHashProgress(done, total, bps);
            }, Qt::QueuedConnection);
        }, cancel.get());
        QMetaObject::invokeMethod(qApp, [self, r] {
            if (self) self->inspectFinished(r);
        }, Qt::QueuedConnection);
    });
    connect(worker_, &QThread::finished, worker_, &QObject::deleteLater);
    worker_->start();
}

void MainWindow::inspectFinished(const DiscReport& r) {
    worker_ = nullptr;
    job_ = Job::None;
    setStatus({});
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("verdict %1 : %2").arg(verdictName(r.verdict), r.verdictMessage));
    if (r.verdict == Verdict::Cancelled) {
        currentProject() ? showGame() : showHome();
        return;
    }
    lastReport_ = r;
    QString existing;
    if (r.canDecompile()) {
        if (auto p = ctx_.games.findBySha256(r.sha256)) {
            existing = p->id;
            // same disc found somewhere else: the project follows it if its old path is gone
            if (p->isoPath != r.path && !QFileInfo::exists(p->isoPath)) {
                QString err;
                if (ctx_.games.relocateIso(p->id, r.path, &err))
                    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("ISO de %1 retrouvée : %2").arg(p->id, r.path));
                else
                    Logger::instance().warning(QStringLiteral("ui"), err);
            }
        }
    }
    iso_->setReport(r, existing, ctx_.settings.boolValue(QStringLiteral("interface/showTechnicalInfo")), ctx_.toolsError);
    refreshAll();
}

void MainWindow::registerAndDecompile() {
    if (!lastReport_ || !lastReport_->canDecompile() || busy()) return;
    const RegisterResult reg = ctx_.games.registerDisc(*lastReport_);
    if (!reg.project) {
        info(this, TR("Ajout impossible"), reg.error, QMessageBox::Warning);
        return;
    }
    selectProject(reg.project->id);
    refreshAll();
    startPipeline(reg.project->id, false);
}

// ============================================================ pipeline ==
void MainWindow::startPipeline(const QString& projectId, bool rebuild) {
    if (busy()) return;
    const auto p = ctx_.games.find(projectId);
    if (!p) return;
    if (!ctx_.toolsError.isEmpty()) {
        info(this, TR("Outils manquants"), ctx_.toolsError, QMessageBox::Warning);
        return;
    }
    // one heavy job at a time, also across launcher windows
    lock_ = std::make_unique<QLockFile>(ctx_.layout.lockFile());
    lock_->setStaleLockTime(0);
    if (!lock_->tryLock(0)) {
        lock_.reset();
        info(this, TR("Opération en cours"),
             TR("Une autre décompilation est en cours (dans une autre fenêtre du lanceur ?). Attendez qu'elle se termine."),
             QMessageBox::Warning);
        return;
    }
    job_ = rebuild ? Job::Rebuild : Job::Decompile;
    jobProjectId_ = projectId;
    cancel_ = std::make_shared<std::atomic_bool>(false);
    progress_->start(p->title, rebuild);
    showPage(progress_);
    setStatus(rebuild ? TR("Préparation du jeu…") : TR("Décompilation…"));
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("%1 de %2").arg(rebuild ? QStringLiteral("reconstruction") : QStringLiteral("décompilation"), projectId));
    refreshAll();

    // the worker has its own copy of the library (written atomically on disk);
    // the UI reloads it when the job ends, so nothing is shared between threads
    GameManager games = ctx_.games;
    const Toolchain tools = ctx_.tools;
    const PipelineOptions opt = pipelineOptionsFrom(ctx_.settings);
    const bool verify = ctx_.settings.boolValue(QStringLiteral("games/verifyBeforePlay"));
    auto cancel = cancel_;
    QPointer<MainWindow> self(this);
    worker_ = QThread::create([self, games, tools, opt, verify, cancel, projectId, rebuild]() mutable {
        auto last = std::make_shared<QElapsedTimer>();
        last->start();
        auto lastStep = std::make_shared<int>(0);
        DecompilePipeline pipe(games, projectId, tools, opt);
        const auto progress = [self, last, lastStep](const PipelineProgress& pr) {
            if (pr.step == *lastStep && last->elapsed() < kProgressIntervalMs && pr.stepFraction < 1.0) return;
            *lastStep = pr.step;
            last->restart();
            QMetaObject::invokeMethod(qApp, [self, pr] {
                if (!self) return;
                self->progress_->setProgress(pr);
                self->setStatus(QStringLiteral("%1 — %2 %").arg(pr.stepTitle).arg(int(pr.globalFraction * 100)));
            }, Qt::QueuedConnection);
        };
        const PipelineResult r = rebuild ? pipe.rebuild(verify, progress, cancel.get()) : pipe.decompile(progress, cancel.get());
        QMetaObject::invokeMethod(qApp, [self, projectId, rebuild, r] {
            if (self) self->pipelineFinished(projectId, rebuild, r);
        }, Qt::QueuedConnection);
    });
    connect(worker_, &QThread::finished, worker_, &QObject::deleteLater);
    worker_->start();
}

void MainWindow::pipelineFinished(const QString& projectId, bool rebuild, const PipelineResult& r) {
    worker_ = nullptr;
    job_ = Job::None;
    if (lock_) lock_->unlock();
    lock_.reset();
    setStatus({});
    QString err;
    if (!ctx_.games.load(&err)) Logger::instance().warning(QStringLiteral("ui"), err);
    modified_.insert(projectId, r.modifiedSources);
    const auto p = ctx_.games.find(projectId);
    const QString log = p ? p->dir + (rebuild ? QStringLiteral("/logs/build.log") : QStringLiteral("/logs/decompile.log")) : QString();
    progress_->setFinished(r, log);
    refreshAll();
    const bool ok = r.status == PipelineResult::Status::Succeeded;
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("fin : %1").arg(r.message));
    if (!rebuild) notify(ok ? TR("Décompilation terminée : le jeu est prêt.") : r.message);
    const bool launch = rebuild && ok && p && playAfterBuild_;
    playAfterBuild_ = false;
    if (launch) {
        // JOUER: the build is up to date, back to the game's menu and start it
        showGame();
        launchGame(*p);
    }
}

void MainWindow::requestCancel() {
    if (!busy() || !cancel_ || *cancel_) return;
    if (job_ != Job::Inspect &&
        !confirm(this, TR("Annuler"),
                 TR("Arrêter l'opération en cours ?\nLe travail déjà terminé est conservé et sera repris la prochaine fois."),
                 TR("Arrêter"), TR("Continuer")))
        return;
    *cancel_ = true;
    progress_->setCancelling();
}

// ================================================================ game ==
void MainWindow::play() {
    const auto p = currentProject();
    if (!p || busy() || gameActive()) return;
    if (p->state != ProjectState::Decompiled) return;
    if (translationOutdated(*p, ctx_.catalog) && !redoAsked_.contains(p->id) && QFileInfo::exists(p->isoPath) && ctx_.toolsError.isEmpty()) {
        redoAsked_ << p->id;
        if (confirm(this, TR("Préparation ancienne"),
                    TR("Ce jeu a été préparé avec une ancienne version du lanceur : il tourne à 50 images/s au lieu de 60.\n\n"
                       "Refaire la préparation prend quelques minutes. Vos sauvegardes sont conservées."),
                    TR("Refaire la préparation"), TR("Jouer sans la refaire"))) {
            startPipeline(p->id, false);
            return;
        }
    }
    // incremental: verifies the ISO (if enabled), recompiles only edited sources, then launches
    playAfterBuild_ = true;
    startPipeline(p->id, true);
    if (!busy()) playAfterBuild_ = false;
}

void MainWindow::launchGame(const Project& p) {
    LaunchPlan plan = GameRunner(ctx_.layout, ctx_.tools).plan(p);
    GameRunner::applyDiagnostics(plan, ctx_.settings.stringValue(QStringLiteral("advanced/gameDiagnostics"))); // DEC-147
    GameRunner::applyOpening(plan, p, ctx_.games.projects(), ctx_.settings.boolValue(QStringLiteral("games/japaneseOpening"))); // DEC-212
    if (!plan.ok()) {
        info(this, TR("Lancement impossible"), plan.error, QMessageBox::Warning);
        return;
    }
#ifdef Q_OS_ANDROID
    const bool detached = true; // the game is another screen: this one leaves (DEC-167)
#else
    const bool detached = ctx_.settings.boolValue(QStringLiteral("games/closeLauncherOnPlay"));
#endif
    if (detached) {
        launchDetached(p, plan);
        return;
    }
    QDir().mkpath(QFileInfo(plan.logFile).absolutePath());
    gameProcess_ = new QProcess(this);
    gameProjectId_ = p.id;
    gameProcess_->setProgram(plan.program);
    gameProcess_->setArguments(plan.arguments); // separate arguments, never a shell
    gameProcess_->setProcessEnvironment(plan.environment);
    gameProcess_->setWorkingDirectory(p.dir);
    gameProcess_->setProcessChannelMode(QProcess::MergedChannels);
    gameProcess_->setStandardOutputFile(plan.logFile, QIODevice::Truncate);
    connect(gameProcess_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        const QString msg = gameProcess_->errorString();
        gameProcess_->deleteLater();
        gameProcess_ = nullptr;
        if (pad_) pad_->setPaused(false);
        setStatus({});
        refreshAll();
        info(this, TR("Lancement impossible"), TR("Le jeu n'a pas pu démarrer : %1").arg(msg), QMessageBox::Warning);
    });
    connect(gameProcess_, &QProcess::finished, this, [this, log = plan.logFile](int code, QProcess::ExitStatus st) {
        Logger::instance().info(QStringLiteral("ui"), QStringLiteral("jeu terminé (code %1)").arg(code));
        gameProcess_->deleteLater();
        gameProcess_ = nullptr;
        if (pad_) pad_->setPaused(false);
        setStatus({});
        refreshAll();
        sendTrophies(); // won in this game
        raise();
        activateWindow();
        // ps2-game codes, as in the SDL launcher: 5 = the player closed the window (normal stop),
        // 7 = the memory card folder is in use by another running game (DEC-070)
        if (st == QProcess::NormalExit && code == 7) {
            info(this, TR("Le jeu est déjà lancé"), TR("Une seule partie à la fois, pour protéger votre sauvegarde."));
            return;
        }
        if (st == QProcess::CrashExit || (code != 0 && code != 5)) {
            QString tail;
            QFile f(log);
            if (f.open(QIODevice::ReadOnly)) {
                if (f.size() > 4000) f.seek(f.size() - 4000);
                tail = QString::fromUtf8(f.readAll()).trimmed();
            }
            QMessageBox box(QMessageBox::Warning, TR("Le jeu s'est arrêté"),
                            st == QProcess::CrashExit ? TR("Le jeu s'est arrêté brutalement.")
                                                      : TR("Le jeu s'est terminé avec le code %1.").arg(code),
                            QMessageBox::Ok, this);
            box.setInformativeText(TR("Journal : %1").arg(log));
            box.setDetailedText(tail);
            box.exec();
        }
    });
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("lancement : %1 %2").arg(plan.program, plan.arguments.join(QLatin1Char(' '))));
    gameProcess_->start();
    if (pad_) pad_->setPaused(true); // the game owns the gamepad now
    setStatus(TR("● Jeu en cours"));
    refreshAll();
}

void MainWindow::launchDetached(const Project& p, const LaunchPlan& plan) {
    auto g = std::make_unique<DetachedGame>();
    QString err;
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("lancement indépendant : %1 %2").arg(plan.program, plan.arguments.join(QLatin1Char(' '))));
    if (!g->start(plan, p.dir, &err)) {
        Logger::instance().warning(QStringLiteral("ui"), err);
        info(this, TR("Lancement impossible"), TR("Le jeu n'a pas pu démarrer : %1").arg(err), QMessageBox::Warning);
        return;
    }
    startingGame_ = std::move(g);
    gameProjectId_ = p.id;
    if (pad_) pad_->setPaused(true); // the game owns the gamepad now
    setStatus(TR("● Démarrage du jeu…"));
    refreshAll();
    auto* timer = new QTimer(this);
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    const Project project = p;
    connect(timer, &QTimer::timeout, this, [this, timer, clock, project] {
        if (!startingGame_) { // launcher closing
            timer->stop();
            timer->deleteLater();
            return;
        }
        const DetachedGame::State st = startingGame_->poll(clock->elapsed());
        if (st == DetachedGame::State::Starting) return;
        timer->stop();
        timer->deleteLater();
        const std::unique_ptr<DetachedGame> started = std::move(startingGame_);
        if (st == DetachedGame::State::Ready) {
            // the game does not depend on this process: quit and give the memory back
            Logger::instance().info(QStringLiteral("ui"), QStringLiteral("jeu démarré (pid %1, fenêtre ouverte en %2 ms) : fermeture du lanceur")
                                                             .arg(started->pid())
                                                             .arg(clock->elapsed()));
            close();
            QCoreApplication::quit();
            return;
        }
        const int code = started->exitCode();
        Logger::instance().info(QStringLiteral("ui"), QStringLiteral("jeu arrêté pendant son démarrage (code %1)").arg(code));
        if (pad_) pad_->setPaused(false);
        setStatus({});
        refreshAll();
        raise();
        activateWindow();
        // ps2-game codes (as in launchGame): 5 = window closed by the player, 7 = save folder used by another game
        if (code == 7) {
            info(this, TR("Le jeu est déjà lancé"), TR("Une seule partie à la fois, pour protéger votre sauvegarde."));
            return;
        }
        if (code == 0 || code == 5) return;
        QMessageBox box(QMessageBox::Warning, TR("Le jeu n'a pas démarré"),
                        code < 0 ? TR("Le jeu s'est arrêté pendant son démarrage.")
                                 : TR("Le jeu s'est arrêté pendant son démarrage (code %1).").arg(code),
                        QMessageBox::Retry | QMessageBox::Close, this);
        box.setInformativeText(TR("Journal : %1").arg(started->logFile()));
        box.setDetailedText(started->logTail());
        if (box.exec() == QMessageBox::Retry) launchGame(project);
    });
    timer->start(200);
}

// ============================================================= library ==
void MainWindow::removeProject(const QString& id) {
    const auto p = ctx_.games.find(id);
    if (!p || busy()) return;
    if (gameProcess_ && gameProjectId_ == id) {
        info(this, TR("Jeu en cours"), TR("Fermez le jeu avant de retirer son projet."));
        return;
    }
    if (!confirm(this, TR("Retirer le projet"),
                 TR("Retirer « %1 » (%2) de la bibliothèque ?\n\n"
                                "Rien n'est effacé : le dossier du projet (sources, modifications, compilation) est déplacé dans\n%3\n"
                                "L'ISO elle-même n'est jamais touchée. Les sauvegardes du jeu sont conservées.")
                     .arg(p->title, p->serial, ctx_.layout.backups()),
                 TR("Retirer")))
        return;
    QString err;
    if (!ctx_.games.removeProject(id, &err)) {
        info(this, TR("Retrait impossible"), err, QMessageBox::Warning);
        return;
    }
    modified_.remove(id);
    if (currentId_ == id) currentId_.clear();
    refreshAll();
}

void MainWindow::changeCover() {
    const auto p = currentProject();
    if (!p) return;
    const QString img = chooseFile(this, TR("Choisir la jaquette"),
                                                     QStandardPaths::writableLocation(QStandardPaths::PicturesLocation),
                                                     TR("Images (*.png *.jpg *.jpeg *.webp);;Tous les fichiers (*)"));
    if (img.isEmpty()) return;
    QString err;
    if (!ctx_.assets.setCover(*p, img, &err)) {
        info(this, TR("Jaquette"), err, QMessageBox::Warning);
        return;
    }
    refreshAll();
}

void MainWindow::openPath(const QString& path) {
    if (!QFileInfo::exists(path)) {
        info(this, TR("Dossier introuvable"), path, QMessageBox::Warning);
        return;
    }
#ifdef Q_OS_ANDROID
    info(this, TR("Dossier de l'application"), TR("Ce dossier est réservé à l'application, Android ne l'ouvre pas :\n%1").arg(path));
#else
    openOutside(QUrl::fromLocalFile(path));
#endif
}

void MainWindow::launchLegacy() {
    // Easter egg: the former icon of the launcher comes back with the secret shortcut
    if (const QString egg = ctx_.assets.find({QStringLiteral("easter_egg")}); !egg.isEmpty()) setWindowIcon(QIcon(egg));
#ifdef Q_OS_ANDROID
    QString err;
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("combinaison secrète : ancien lanceur"));
    if (!android::startLegacyLauncher(&err)) info(this, TR("Ancien lanceur"), err, QMessageBox::Warning);
    return;
#endif
    const QString exe = ctx_.tools.legacyLauncher();
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("combinaison secrète : ancien lanceur %1").arg(exe));
    if (exe.isEmpty() || !QFileInfo(exe).isExecutable()) {
        info(this, TR("Ancien lanceur"), TR("L'ancien lanceur (ps2-launcher) n'est pas installé à côté de celui-ci."), QMessageBox::Warning);
        return;
    }
    qint64 pid = 0;
    QProcess legacy;
    legacy.setProgram(exe);
    legacy.setWorkingDirectory(QFileInfo(exe).absolutePath());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // the same saves and settings as here, also from a portable folder (DEC-192)
    if (!env.contains(QStringLiteral("PS2_LAUNCHER_DATA"))) env.insert(QStringLiteral("PS2_LAUNCHER_DATA"), ctx_.layout.root());
    legacy.setProcessEnvironment(env);
    if (!legacy.startDetached(&pid))
        info(this, TR("Ancien lanceur"), TR("Impossible de démarrer %1").arg(exe), QMessageBox::Warning);
}

// ============================================================ settings ==
void MainWindow::settingChanged(const QString& key) {
    QString err;
    if (key == QStringLiteral("advanced/legacyLauncherShortcut") && secret_ &&
        !secret_->setChord(ctx_.settings.stringValue(key))) {
        info(this, TR("Raccourci secret"),
             TR("« %1 » n'est pas une combinaison valide (au moins deux touches, ex. Ctrl+Shift+Alt+D+B).").arg(ctx_.settings.stringValue(key)),
             QMessageBox::Warning);
        ctx_.settings.setValue(key, SettingsManager::defaults().value(QStringLiteral("advanced")).toObject().value(QStringLiteral("legacyLauncherShortcut")));
        secret_->setChord(ctx_.settings.stringValue(key));
        settings_->reload();
    }
    if (key == QStringLiteral("general/startWithSystem")) {
        if (!setAutostart(ctx_.settings.boolValue(key), &err)) {
            info(this, TR("Démarrage avec le système"), err, QMessageBox::Warning);
            ctx_.settings.setValue(key, false);
            settings_->reload();
        }
    }
    if (key == QStringLiteral("games/isoFolder")) lastIsoDir_ = ctx_.settings.stringValue(key);
    if (key == QStringLiteral("general/language")) {
        if (!ctx_.settings.save(&err)) info(this, TR("Paramètres"), err, QMessageBox::Warning);
        // the windows are made again in the new language, unless something runs
        if (busy() || gameProcess_) info(this, TR("Langue"), TR("La langue sera appliquée au prochain démarrage du lanceur."));
        else if (languageFor(ctx_.settings.stringValue(key)) != language()) QTimer::singleShot(0, qApp, [] { QCoreApplication::exit(kNewLanguage); });
        return;
    }
    if (key == QStringLiteral("interface/scalePercent"))
        info(this, TR("Taille de l'interface"), TR("La nouvelle taille sera appliquée au prochain démarrage du lanceur."));
    if (!ctx_.settings.save(&err)) info(this, TR("Paramètres"), err, QMessageBox::Warning);
    applySettings();
    if (key == QStringLiteral("performance/cacheEnabled") || key.startsWith(QStringLiteral("advanced/")) || key.startsWith(QStringLiteral("performance/")))
        settings_->setDiagnostics(diagnostics());
    refreshAll();
}

void MainWindow::applySettings() {
    applyTheme(*qApp, ctx_.settings.stringValue(QStringLiteral("general/theme")), ctx_.layout.library() + QStringLiteral("/theme/user.qss"));
    setAnimationsEnabled(ctx_.settings.boolValue(QStringLiteral("interface/animations")));
    Logger::instance().setLevel(Logger::levelFromName(ctx_.settings.stringValue(QStringLiteral("advanced/logLevel"))));
    if (secret_) secret_->setChord(ctx_.settings.stringValue(QStringLiteral("advanced/legacyLauncherShortcut")));
}

bool MainWindow::setAutostart(bool on, QString* error) {
#if defined(Q_OS_WIN)
    QSettings run(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run"), QSettings::NativeFormat);
    if (on) run.setValue(QStringLiteral("DBZLauncher"), QLatin1Char('"') + QDir::toNativeSeparators(QApplication::applicationFilePath()) + QLatin1Char('"'));
    else run.remove(QStringLiteral("DBZLauncher"));
    run.sync();
    if (run.status() != QSettings::NoError) {
        if (error) *error = TR("Impossible de modifier la clé de démarrage de l'utilisateur.");
        return false;
    }
    return true;
#else
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/autostart");
    const QString file = dir + QStringLiteral("/dbz-launcher.desktop");
    if (!on) {
        // only our own entry, recognised by its marker line
        QFile f(file);
        if (f.exists() && f.open(QIODevice::ReadOnly) && f.readAll().contains("X-DBZLauncher=true")) {
            f.close();
            f.remove();
        }
        return true;
    }
    // AppImage: the stable path is the image, not the mounted copy; Flatpak: run through flatpak
    QString exec;
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    const QString flatpakId = qEnvironmentVariable("FLATPAK_ID");
    auto quote = [](QString s) {
        s.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\"")).replace(QLatin1Char('$'), QStringLiteral("\\$"));
        return QLatin1Char('"') + s + QLatin1Char('"');
    };
    if (!flatpakId.isEmpty()) exec = QStringLiteral("flatpak run ") + flatpakId;
    else exec = quote(appImage.isEmpty() ? QApplication::applicationFilePath() : appImage);
    QDir().mkpath(dir);
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = TR("Écriture impossible : %1").arg(file);
        return false;
    }
    f.write(QStringLiteral("[Desktop Entry]\nType=Application\nName=Opendbzdc\nExec=%1\nTerminal=false\nX-DBZLauncher=true\n").arg(exec).toUtf8());
    if (!f.commit()) {
        if (error) *error = TR("Écriture impossible : %1").arg(file);
        return false;
    }
    return true;
#endif
}

void MainWindow::clearCache() {
    if (busy()) {
        info(this, TR("Cache"), TR("Attendez la fin de l'opération en cours."));
        return;
    }
    if (!confirm(this, TR("Vider le cache"),
                 TR("Vider %1 ?\n\nIl ne contient que des données recalculables (empreintes des ISO, cache du compilateur). "
                                "Vos projets, sources modifiées et sauvegardes ne sont pas touchés ; la prochaine vérification relira l'ISO en entier.")
                     .arg(ctx_.layout.cache()),
                 TR("Vider")))
        return;
    QDir d(ctx_.layout.cache());
    bool ok = d.removeRecursively();
    ok = QDir().mkpath(ctx_.layout.cache()) && ok;
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("cache vidé : %1").arg(ok ? QStringLiteral("ok") : QStringLiteral("partiellement")));
    if (!ok) info(this, TR("Cache"), TR("Une partie du cache n'a pas pu être supprimée."), QMessageBox::Warning);
}

QString MainWindow::diagnostics() const {
    QStringList l;
    l << TR("version      %1 (Qt %2)").arg(QStringLiteral(DBZL_VERSION), QString::fromLatin1(qVersion()));
    l << TR("données      %1").arg(ctx_.layout.root());
    l << TR("outils       %1").arg(ctx_.tools.toolsDir.isEmpty() ? QStringLiteral("—") : ctx_.tools.toolsDir);
    l << TR("compilateur  %1").arg(ctx_.tools.compilerLabel.isEmpty() ? QStringLiteral("—") : ctx_.tools.compilerLabel);
    l << TR("processeur   %1").arg(ctx_.tools.cpu.isEmpty() ? QStringLiteral("—") : ctx_.tools.cpu);
    l << TR("compilations %1 en parallèle").arg(pipelineOptionsFrom(ctx_.settings).threads);
    l << TR("cache        %1").arg(ctx_.hashCache().isEmpty() ? TR("désactivé") : ctx_.layout.cache());
    l << (pad_ ? pad_->status() : TR("manette : désactivée"));
    l << TR("ancien lanceur %1").arg(ctx_.tools.legacyLauncher().isEmpty() ? QStringLiteral("absent") : ctx_.tools.legacyLauncher());
    if (!ctx_.toolsError.isEmpty()) l << QStringLiteral("⚠ %1").arg(ctx_.toolsError);
    return l.join(QLatin1Char('\n'));
}

// ================================================================ misc ==
void MainWindow::setStatus(const QString& text) {
    statusText_ = text;
    // a narrow screen keeps the percentage only: a longer text would push the
    // window wider than a phone
    status_->setText(width() >= 1100 ? text : text.contains(QLatin1Char('%')) ? text.section(QStringLiteral(" — "), -1) : text.isEmpty() ? text : QStringLiteral("…"));
    status_->setToolTip(text);
    status_->setVisible(!text.isEmpty());
}

void MainWindow::notify(const QString& message) {
    if (!ctx_.settings.boolValue(QStringLiteral("general/notifications"))) return;
    if (isActiveWindow()) return;
    QApplication::alert(this); // taskbar highlight; no system tray dependency
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("notification : %1").arg(message));
}

void MainWindow::askQuit() {
    // a game or a preparation under way: closeEvent asks its own question
    if (gameProcess_ || (busy() && job_ != Job::Inspect) || confirm(this, TR("Quitter"), TR("Quitter le lanceur ?"), TR("Quitter"), TR("Rester"))) close();
}

void MainWindow::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_F11) {
        isFullScreen() ? showNormal() : showFullScreen();
        return;
    }
#ifdef Q_OS_ANDROID
    // back key on a page that does not use it: the home page, then out of the app
    if (e->key() == Qt::Key_Escape || e->key() == Qt::Key_Back) {
        if (stack_->currentWidget() != home_) showHome();
        else close();
        return;
    }
#else
    if (e->key() == Qt::Key_Escape) { // B of the gamepad
        if (stack_->currentWidget() != home_) showHome();
        else askQuit();
        return;
    }
#endif
    QMainWindow::keyPressEvent(e);
}

void MainWindow::resizeEvent(QResizeEvent* e) {
    QMainWindow::resizeEvent(e);
    const bool low = height() < 540; // a phone: the header takes one line
    brand_->setVisible(width() >= 1000);
    if (quit_) quit_->setVisible(width() >= 1000); // a narrower window is not full screen: it has its own cross
    setStatus(statusText_);
    topLayout_->setContentsMargins(12, low ? 2 : 8, 8, low ? 2 : 8);
    const qreal dpr = devicePixelRatioF();
    QPixmap logo = QPixmap(QStringLiteral(":/dbzl/style/img/logo.png")).scaledToHeight(qRound((low ? 42 : 56) * dpr), Qt::SmoothTransformation);
    logo.setDevicePixelRatio(dpr);
    logo_->setPixmap(logo);
    for (int i = 0; i < stack_->count(); ++i) { // the same pages, without their wide margins and explanations
        QWidget* page = stack_->widget(i);
        if (page == home_ || !page->layout()) continue; // the home page has its own phone layout
        if (!page->property("margins").isValid()) page->setProperty("margins", QVariant::fromValue(page->layout()->contentsMargins()));
        page->layout()->setContentsMargins(low ? QMargins(12, 6, 12, 6) : page->property("margins").value<QMargins>());
        for (QLabel* l : page->findChildren<QLabel*>(QStringLiteral("muted"), Qt::FindDirectChildrenOnly))
            if (l->wordWrap()) l->setVisible(!low);
        for (QLabel* l : page->findChildren<QLabel*>(QStringLiteral("pageTitle"))) static_cast<PageTitle*>(l)->setSmall(low);
    }
}

void MainWindow::closeEvent(QCloseEvent* e) {
    if (gameProcess_) {
        info(this, TR("Jeu en cours"), TR("Le jeu est en cours d'exécution. Fermez-le avant de quitter le lanceur."));
        e->ignore();
        return;
    }
    if (busy() && job_ != Job::Inspect) {
        if (!confirm(this, TR("Quitter"),
                     TR("Une décompilation est en cours. Quitter l'arrête ; le travail déjà terminé est conservé et sera repris."),
                     TR("Arrêter et quitter"), TR("Rester"))) {
            e->ignore();
            return;
        }
    }
    if (worker_) {
        if (cancel_) *cancel_ = true;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        worker_->wait(); // cancelled jobs stop their processes promptly
        QApplication::restoreOverrideCursor();
        worker_ = nullptr;
    }
    if (lock_) lock_->unlock();
    e->accept();
}

} // namespace dbzl::ui
