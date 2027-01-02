// FR : Tests de l'interface (plateforme offscreen) : enchaînement des pages, texte jamais coupé, raccourci secret, navigation manette.
// Captures d'écran : DBZL_UI_SHOTS=<dossier> enregistre chaque page à chaque taille.
#include "core/GameManager.hpp"
#include "core/Lang.hpp"
#include "core/SettingsManager.hpp"
#include "core/AssetManager.hpp"
#include "core/Toolchain.hpp"
#include "ui/Theme.hpp"
#include "ui/AppContext.hpp"
#include "ui/GamePage.hpp"
#include "ui/GamepadNavigator.hpp"
#include "ui/HomePage.hpp"
#include "ui/IsoPage.hpp"
#include "ui/LibraryPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/ModsPage.hpp"
#include "ui/ProgressPage.hpp"
#include "ui/SecretShortcut.hpp"
#include "ui/SettingsPage.hpp"
#include "ui/PathChooser.hpp"
#include "ui/TrophyPage.hpp"
#include "ui/UpdateBar.hpp"
#include "ui/Widgets.hpp"

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QApplication>
#include <QDir>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QKeyEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextDocument>
#include <QRegularExpression>
#include <QTimer>
#include <QPointer>
#include <QDialog>
#include <memory>
#include <QProcess>

#ifdef DBZL_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

using namespace dbzl;

namespace {

DiscReport fakeReport(const QString& isoPath, const QString& serial, const QString& title, char shaDigit) {
    DiscReport r;
    r.path = isoPath;
    r.fileName = QFileInfo(isoPath).fileName();
    r.size = QFileInfo(isoPath).size();
    r.container = ContainerFormat::Iso2048;
    r.platformId = QStringLiteral("ps2");
    r.platformName = QStringLiteral("PlayStation 2");
    r.platformEnabled = true;
    r.serial = serial;
    r.region = QStringLiteral("NTSC-J (Japon)");
    r.title = title;
    r.localTitle = QStringLiteral("ドラゴンボールZ");
    r.gameId = QStringLiteral("budokai1");
    r.videoMode = QStringLiteral("NTSC");
    r.support = SupportLevel::Playable;
    r.serialVerified = true;
    r.sha256 = QString(64, QLatin1Char(shaDigit));
    for (const char* id : {"exists", "readable", "format", "filesystem", "sha256", "platform", "serial", "support"})
        r.checks << ValidationCheck{QString::fromLatin1(id), QStringLiteral("Vérification %1").arg(QString::fromLatin1(id)), CheckState::Passed,
                                    QStringLiteral("détail de la vérification %1").arg(QString::fromLatin1(id))};
    r.verdict = Verdict::Ready;
    r.verdictMessage = QStringLiteral("Disque valide et pris en charge : vous pouvez lancer la décompilation.");
    return r;
}

QString plain(const QLabel* l) {
    if (l->textFormat() == Qt::PlainText || (l->textFormat() == Qt::AutoText && !Qt::mightBeRichText(l->text()))) return l->text();
    QTextDocument d;
    d.setHtml(l->text());
    return d.toPlainText();
}

bool reallyVisible(const QWidget* w) {
    return w->isVisible() && !w->visibleRegion().isEmpty();
}

// Every visible text fits: single-line labels are wide enough, wrapped labels
// tall enough, buttons at least their size hint, and no page scrolls sideways.
QStringList clippedTexts(QWidget* root) {
    QStringList out;
    for (QLabel* l : root->findChildren<QLabel*>()) {
        if (!reallyVisible(l) || qobject_cast<ui::ElidedLabel*>(l) || l->text().isEmpty()) continue;
        const QRect cr = l->contentsRect();
        if (l->wordWrap()) {
            const int need = l->heightForWidth(l->width());
            if (need > l->height() + 1) out << QStringLiteral("label (hauteur %1 < %2) : %3").arg(l->height()).arg(need).arg(plain(l).left(60));
        } else {
            for (const QString& line : plain(l).split(QLatin1Char('\n'))) {
                const int need = l->fontMetrics().horizontalAdvance(line);
                if (need > cr.width() + 1) out << QStringLiteral("label (largeur %1 < %2) : %3").arg(cr.width()).arg(need).arg(line.left(60));
            }
        }
    }
    for (QAbstractButton* b : root->findChildren<QAbstractButton*>()) {
        if (!reallyVisible(b) || b->text().isEmpty()) continue;
        if (b->width() + 2 < b->sizeHint().width())
            out << QStringLiteral("bouton (largeur %1 < %2) : %3").arg(b->width()).arg(b->sizeHint().width()).arg(b->text());
    }
    for (QScrollArea* s : root->findChildren<QScrollArea*>())
        if (reallyVisible(s) && s->horizontalScrollBar()->isVisible())
            out << QStringLiteral("défilement horizontal dans %1").arg(s->parentWidget() ? QString::fromLatin1(s->parentWidget()->metaObject()->className()) : QString());
    return out;
}

void settle() {
    for (int i = 0; i < 5; ++i) {
        QApplication::processEvents();
        QTest::qWait(10);
    }
}

} // namespace

class UiTests : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void initTestCase();
    void secretChordParse();
    void secretChordTriggers();
    void gamepadDirectionalFocus();
    void gamepadInsideItsWindow();
    void ownFileChooser();
    void themeVariables();
    void regionalCover();
    void emptyLibrary();
    void pagesWithProjects();
    void settingsVersionSwitch();
    void languages();
    void realIsoPlay();

private:
    void shoot(QWidget* w, const QString& name);
    QTemporaryDir tmp_;
    QString shots_;
};

void UiTests::initTestCase() {
    QVERIFY(tmp_.isValid());
    shots_ = qEnvironmentVariable("DBZL_UI_SHOTS");
    if (!shots_.isEmpty()) QDir().mkpath(shots_);
    ui::setAnimationsEnabled(false);
}

void UiTests::shoot(QWidget* w, const QString& name) {
    if (shots_.isEmpty()) return;
    w->grab().save(shots_ + QLatin1Char('/') + name + QStringLiteral(".png"));
}

void UiTests::secretChordParse() {
    ui::SecretShortcut::Chord c;
    QVERIFY(ui::SecretShortcut::parse(QStringLiteral("Ctrl+Shift+Alt+D+B"), &c));
    QCOMPARE(c.modifiers, Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier);
    QCOMPARE(c.keys, (QSet<int>{Qt::Key_D, Qt::Key_B}));
    QVERIFY(ui::SecretShortcut::parse(QStringLiteral("ctrl + F12"), &c));
    QVERIFY(!ui::SecretShortcut::parse(QStringLiteral("D"), nullptr));        // one key alone: too easy to hit
    QVERIFY(!ui::SecretShortcut::parse(QStringLiteral("Ctrl+Shift"), nullptr)); // no key
    QVERIFY(!ui::SecretShortcut::parse(QStringLiteral("Ctrl+Truc"), nullptr));
}

void UiTests::secretChordTriggers() {
    ui::SecretShortcut secret;
    qApp->installEventFilter(&secret);
    QWidget w;
    auto* l = new QVBoxLayout(&w);
    auto* button = new QPushButton(QStringLiteral("bouton"), &w);
    auto* edit = new QLineEdit(&w);
    l->addWidget(button);
    l->addWidget(edit);
    w.show();
    w.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&w));
    QSignalSpy spy(&secret, &ui::SecretShortcut::triggered);
    const Qt::KeyboardModifiers m = Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier;

    button->setFocus();
    QTest::keyPress(button, Qt::Key_D, m);
    QCOMPARE(spy.count(), 0); // B not held yet
    QTest::keyPress(button, Qt::Key_B, m);
    QCOMPARE(spy.count(), 1);
    QTest::keyRelease(button, Qt::Key_B, m);
    QTest::keyRelease(button, Qt::Key_D, m);

    // wrong modifiers
    QTest::keyPress(button, Qt::Key_D, Qt::ControlModifier);
    QTest::keyPress(button, Qt::Key_B, Qt::ControlModifier);
    QCOMPARE(spy.count(), 1);
    QTest::keyRelease(button, Qt::Key_B, Qt::ControlModifier);
    QTest::keyRelease(button, Qt::Key_D, Qt::ControlModifier);

    // typing in a text field never triggers it
    edit->setFocus();
    QTest::keyPress(edit, Qt::Key_D, m);
    QTest::keyPress(edit, Qt::Key_B, m);
    QCOMPARE(spy.count(), 1);
    QTest::keyRelease(edit, Qt::Key_B, m);
    QTest::keyRelease(edit, Qt::Key_D, m);

    // configurable
    QVERIFY(secret.setChord(QStringLiteral("Ctrl+Alt+K")));
    button->setFocus();
    QTest::keyPress(button, Qt::Key_K, Qt::ControlModifier | Qt::AltModifier);
    QCOMPARE(spy.count(), 2);
    qApp->removeEventFilter(&secret);
}

void UiTests::gamepadDirectionalFocus() {
    QWidget w;
    auto* g = new QGridLayout(&w);
    QPushButton* b[2][2];
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 2; ++c) g->addWidget(b[r][c] = new QPushButton(QStringLiteral("%1%2").arg(r).arg(c)), r, c);
    w.resize(400, 200);
    w.show();
    w.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&w));
    b[0][0]->setFocus();
    QVERIFY(ui::GamepadNavigator::moveFocus(1, 0));
    QCOMPARE(QApplication::focusWidget(), b[0][1]);
    QVERIFY(ui::GamepadNavigator::moveFocus(0, 1));
    QCOMPARE(QApplication::focusWidget(), b[1][1]);
    QVERIFY(ui::GamepadNavigator::moveFocus(-1, 0));
    QCOMPARE(QApplication::focusWidget(), b[1][0]);
    QVERIFY(!ui::GamepadNavigator::moveFocus(-1, 0)); // nothing further left
    QCOMPARE(QApplication::focusWidget(), b[1][0]);
}

// DEC-219: A opens a window that waits for its answer, B must still close it
// (a virtual gamepad of SDL, the real path of the buttons)
void UiTests::gamepadInsideItsWindow() {
#ifdef DBZL_HAVE_SDL3
    class Opener : public QWidget {
    public:
        int opened = 0, closed = 0;
        void keyPressEvent(QKeyEvent* e) override {
            if (e->key() != Qt::Key_Return) return;
            QMessageBox box(QMessageBox::Question, QStringLiteral("t"), QStringLiteral("?"), QMessageBox::Yes | QMessageBox::Cancel, this);
            ++opened;
            box.exec();
            ++closed;
        }
    };
    ui::GamepadNavigator pad({});
    if (!pad.available()) QSKIP("SDL indisponible");
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    QVERIFY2(id != 0, SDL_GetError());
    SDL_Joystick* j = SDL_OpenJoystick(id);
    QVERIFY(j);
    Opener w;
    w.setFocusPolicy(Qt::StrongFocus);
    w.resize(400, 300);
    w.show();
    w.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&w));
    w.setFocus();
    QTest::qWait(100); // the gamepad is seen
    const auto press = [j](int button) {
        SDL_SetJoystickVirtualButton(j, button, true);
        QTest::qWait(60);
        SDL_SetJoystickVirtualButton(j, button, false);
        QTest::qWait(60);
    };
    bool byPad = false;
    QTimer::singleShot(400, &w, [&] { // runs inside the window's own loop
        press(SDL_GAMEPAD_BUTTON_EAST);
        byPad = w.closed == 1 || !QApplication::activeModalWidget();
        if (QWidget* m = QApplication::activeModalWidget()) m->close(); // the test ends in any case
    });
    press(SDL_GAMEPAD_BUTTON_SOUTH);
    QTRY_COMPARE(w.closed, 1);
    QCOMPARE(w.opened, 1);
    QVERIFY(byPad);
    SDL_CloseJoystick(j);
    SDL_DetachVirtualJoystick(id);
#else
    QSKIP("SDL3 absent");
#endif
}

// DEC-219: the launcher's own list, driven by keys alone, never the system's window
void UiTests::ownFileChooser() {
    qputenv("DBZL_OWN_CHOOSER", "1"); // always so on Linux
    const QString root = tmp_.path() + QStringLiteral("/choose");
    QVERIFY(QDir().mkpath(root + QStringLiteral("/Jeux é")));
    for (const char* n : {"/Jeux é/jeu.iso", "/Jeux é/notes.txt"}) {
        QFile f(root + QString::fromUtf8(n));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
    }
    QWidget parent;
    parent.resize(1280, 800);
    parent.show();
    QStringList seen;
    const auto drive = [&](const std::function<void(QWidget*, QListWidget*)>& what) {
        QTimer::singleShot(200, this, [&, what] {
            QWidget* m = QApplication::activeModalWidget();
            auto* list = m ? m->findChild<QListWidget*>() : nullptr;
            if (!list) return;
            what(m, list);
        });
    };
    const auto go = [&](QListWidget* l, const QString& name) {
        for (int i = 0; i < l->count(); ++i) {
            seen << l->item(i)->text();
            if (l->item(i)->text().contains(name)) l->setCurrentRow(i);
        }
        QTest::keyClick(l, Qt::Key_Return);
    };
    const QString filter = QStringLiteral("Images de disque (*.iso *.bin *.img);;Tous les fichiers (*)");
    drive([&](QWidget*, QListWidget* l) {
        go(l, QStringLiteral("Jeux é"));
        go(l, QStringLiteral("jeu.iso"));
    });
    QCOMPARE(ui::chooseFile(&parent, QStringLiteral("Choisir"), root, filter), root + QStringLiteral("/Jeux é/jeu.iso"));
    QVERIFY(seen.filter(QStringLiteral("notes.txt")).isEmpty());
    drive([&](QWidget*, QListWidget* l) { QTest::keyClick(l, Qt::Key_Escape); });
    QCOMPARE(ui::chooseFile(&parent, QStringLiteral("Choisir"), root, filter), QString());
    qunsetenv("DBZL_OWN_CHOOSER");
}

// launcher.qss only uses variables both palettes define, and they resolve to colours
void UiTests::themeVariables() {
    Q_INIT_RESOURCE(ui);
    const auto read = [](const QString& p) {
        QFile f(p);
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    };
    const QString qss = read(QStringLiteral(":/dbzl/style/launcher.qss"));
    QVERIFY(!qss.isEmpty());
    const auto dark = ui::parseVariables(read(QStringLiteral(":/dbzl/style/palette-dark.qss")));
    const auto light = ui::parseVariables(read(QStringLiteral(":/dbzl/style/palette-light.qss")));
    QCOMPARE(dark.value(QStringLiteral("bg")), QStringLiteral("#4b4685"));     // the site (DEC-204)
    QCOMPARE(dark.value(QStringLiteral("primary")), QStringLiteral("#ffe019")); // the site (DEC-204)
    QCOMPARE(QSet<QString>(dark.keyBegin(), dark.keyEnd()), QSet<QString>(light.keyBegin(), light.keyEnd()));
    for (const auto* vars : {&dark, &light}) {
        const QString out = ui::resolveVariables(qss, *vars);
        QVERIFY2(!out.contains(QRegularExpression(QStringLiteral("\\$[A-Za-z]"))), "variable non résolue");
    }
    // "$accentAlt" is not cut into "$accent" + "Alt"
    QCOMPARE(ui::resolveVariables(QStringLiteral("a:$accentAlt;b:$accent"), {{QStringLiteral("accent"), QStringLiteral("#1")}, {QStringLiteral("accentAlt"), QStringLiteral("#2")}}),
             QStringLiteral("a:#2;b:#1"));
}

// SLPS-25174 (Japon) -> budokai1_jp.jpg; the player's covers/ wins over the installed images
void UiTests::regionalCover() {
    const DataLayout layout(tmp_.path() + QStringLiteral("/covers"));
    QVERIFY(layout.ensure(nullptr));
    const QString shipped = tmp_.path() + QStringLiteral("/shipped");
    QDir().mkpath(shipped);
    const auto jpeg = [](const QString& path) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray("\xff\xd8\xff\xe0", 4));
    };
    jpeg(shipped + QStringLiteral("/budokai1_jp.jpg"));
    jpeg(shipped + QStringLiteral("/budokai1_eu.jpg"));
    jpeg(shipped + QStringLiteral("/banner_budokai1.jpg"));
    AssetManager a(layout);
    a.setImageDirs({shipped});
    QCOMPARE(a.coverFor({}, QStringLiteral("SLPS-25174"), QStringLiteral("budokai1")), shipped + QStringLiteral("/budokai1_jp.jpg"));
    QCOMPARE(a.coverFor({}, QStringLiteral("SLES-51233"), QStringLiteral("budokai1")), shipped + QStringLiteral("/budokai1_eu.jpg"));
    QCOMPARE(a.coverFor({}, QStringLiteral("SLUS-20591"), QStringLiteral("budokai1")), QString()); // no US image, no wrong-region fallback
    QCOMPARE(a.bannerFor(QStringLiteral("budokai1")), shipped + QStringLiteral("/banner_budokai1.jpg"));
    jpeg(layout.covers() + QStringLiteral("/SLPS-25174.png"));
    QCOMPARE(a.coverFor({}, QStringLiteral("SLPS-25174"), QStringLiteral("budokai1")), layout.covers() + QStringLiteral("/SLPS-25174.png"));
}

void UiTests::emptyLibrary() {
    const DataLayout layout(tmp_.path() + QStringLiteral("/empty"));
    QVERIFY(layout.ensure(nullptr));
    ui::AppContext ctx(layout);
    ctx.settings.setValue(QStringLiteral("interface/animations"), false);
    QVERIFY(ctx.games.load());
    ui::MainWindow w(ctx, nullptr, nullptr);
    w.resize(1280, 800);
    w.show();
    settle();
    auto* stack = w.findChild<QStackedWidget*>();
    QVERIFY(qobject_cast<ui::HomePage*>(stack->currentWidget()));
    QStringList clipped = clippedTexts(&w);
    QVERIFY2(clipped.isEmpty(), qPrintable(clipped.join(QLatin1Char('\n'))));
    shoot(&w, QStringLiteral("home-empty"));
    // nothing registered: the library says so
    Q_EMIT w.findChild<ui::GamePage*>()->libraryRequested();
    settle();
    QVERIFY(qobject_cast<ui::LibraryPage*>(stack->currentWidget()));
    QCOMPARE(w.findChild<ui::LibraryPage*>()->findChild<QListWidget*>()->count(), 0);
}

void UiTests::pagesWithProjects() {
    const DataLayout layout(tmp_.path() + QStringLiteral("/lib"));
    QVERIFY(layout.ensure(nullptr));
    // two discs (fake ISO files: the test never decompiles)
    const QString iso1 = tmp_.path() + QStringLiteral("/Dragon Ball Z (Japan).iso");
    const QString iso2 = tmp_.path() + QStringLiteral("/Un nom de fichier très long pour vérifier que rien ne déborde - Dragon Ball Z Budokai.iso");
    for (const QString& f : {iso1, iso2}) {
        QFile o(f);
        QVERIFY(o.open(QIODevice::WriteOnly));
        o.write(QByteArray(4096, '\0'));
    }
    {
        GameManager gm(layout);
        QVERIFY(gm.load());
        const RegisterResult a = gm.registerDisc(fakeReport(iso1, QStringLiteral("SLPS-25174"), QStringLiteral("Dragon Ball Z"), 'a'));
        QVERIFY2(a.project, qPrintable(a.error));
        QVERIFY(gm.setState(a.project->id, ProjectState::Decompiled));
        const RegisterResult b = gm.registerDisc(fakeReport(iso2, QStringLiteral("SLPS-25175"), QStringLiteral("Dragon Ball Z (second disque)"), 'b'));
        QVERIFY2(b.project, qPrintable(b.error));
    }
    ui::AppContext ctx(layout);
    QVERIFY(ctx.games.load());
    QCOMPARE(ctx.games.projects().size(), 2);
#ifdef DBZL_SOURCE_DIR
    ctx.assets.setImageDirs({QStringLiteral(DBZL_SOURCE_DIR "/launcher-qt/assets")}); // images present locally, if any
#endif
    ctx.settings.setValue(QStringLiteral("interface/animations"), false);
    ui::MainWindow w(ctx, nullptr, nullptr);
    w.show();
    auto* stack = w.findChild<QStackedWidget*>();
    auto* home = w.findChild<ui::HomePage*>();
    auto* game = w.findChild<ui::GamePage*>();
    auto* iso = w.findChild<ui::IsoPage*>();
    auto* progress = w.findChild<ui::ProgressPage*>();
    auto* library = w.findChild<ui::LibraryPage*>();
    auto* settings = w.findChild<ui::SettingsPage*>();

    // nothing starts by itself: the home page waits for a click on the cover
    settle();
    QCOMPARE(stack->currentWidget(), home);

    struct Size { int w, h; const char* name; };
    QCOMPARE(w.windowTitle(), QStringLiteral("Opendbzdc")); // DEC-192
    const Size sizes[] = {{975, 450, "phone"}, {893, 451, "phonenotch"}, {800, 560, "min"}, {1280, 800, "deck"}, {1920, 1080, "fhd"}};
    const auto check = [&](QWidget* page, const QString& name) {
        for (const Size& s : sizes) {
            w.setMinimumSize(0, 0); // Android has no minimum (DEC-203)
            w.resize(s.w, s.h);
            settle();
            QCOMPARE(stack->currentWidget(), page);
            QCOMPARE(w.size(), QSize(s.w, s.h)); // no page is taller or wider than the screen
            const QStringList clipped = clippedTexts(&w);
            QVERIFY2(clipped.isEmpty(), qPrintable(QStringLiteral("%1 @ %2 :\n").arg(name, QString::fromLatin1(s.name)) + clipped.join(QLatin1Char('\n'))));
            shoot(&w, name + QLatin1Char('-') + QString::fromLatin1(s.name));
        }
    };

    home->setQuality(QStringLiteral("4K"), QStringLiteral("4K — NVIDIA GeForce RTX 5060")); // DEC-208
    settings->setQuality(QStringLiteral("4K — NVIDIA GeForce RTX 5060"), false);
    check(home, QStringLiteral("home"));
    bool version = false; // the installed version is on the first page
    for (QLabel* l : home->findChildren<QLabel*>())
        if (l->property("version").toBool()) version = l->isVisible() && l->toolTip().contains(QStringLiteral(DBZL_VERSION));
    QVERIFY(version);
    const auto nav = [&](const QString& text) {
        for (QPushButton* b : w.findChildren<QPushButton*>(QStringLiteral("nav")))
            if (b->text() == text) b->click();
        settle();
    };
    nav(QStringLiteral("Mods"));
    check(w.findChild<ui::ModsPage*>(), QStringLiteral("mods"));
    nav(QStringLiteral("Accueil"));
    Q_EMIT home->nextProject();
    settle();
    check(home, QStringLiteral("home-2"));
    Q_EMIT home->previousProject();

    // cover click -> the game's menu, JOUER for the decompiled disc
    Q_EMIT home->coverClicked();
    settle();
    QCOMPARE(stack->currentWidget(), game);
    bool play = false;
    for (QPushButton* b : game->findChildren<QPushButton*>())
        if (b->text().contains(QStringLiteral("JOUER")) && b->isVisible()) play = true;
    QVERIFY(play);
    check(game, QStringLiteral("game"));

    // ISO report page (verdict shown, DÉCOMPILER offered for a new disc)
    iso->setReport(fakeReport(iso2, QStringLiteral("SLPS-25174"), QStringLiteral("Dragon Ball Z"), 'c'), {}, true, {});
    stack->setCurrentWidget(iso);
    check(iso, QStringLiteral("iso"));

    // progress page in the middle of the compilation step
    progress->start(QStringLiteral("Dragon Ball Z"), false);
    w.setStatus(QStringLiteral("Compilation native — 52 %"));
    PipelineProgress p;
    p.step = 6;
    p.stepTitle = QStringLiteral("Compilation native");
    p.detail = QStringLiteral("source/module_part_07.c — une ligne de détail assez longue pour être élidée au besoin sans jamais déborder");
    p.stepFraction = 0.4;
    p.globalFraction = 0.52;
    p.itemsDone = 12;
    p.itemsTotal = 30;
    p.elapsedMs = 75000;
    p.warnings = 1;
    progress->setProgress(p);
    stack->setCurrentWidget(progress);
    check(progress, QStringLiteral("progress"));

    Q_EMIT game->libraryRequested();
    settle();
    QCOMPARE(stack->currentWidget(), library);
    QCOMPARE(library->findChild<QListWidget*>()->count(), 2);
    check(library, QStringLiteral("library"));

    w.findChildren<QPushButton*>().size(); // top bar
    for (QPushButton* b : w.findChildren<QPushButton*>())
        if (b->text() == QStringLiteral("Paramètres")) b->click();
    settle();
    QCOMPARE(stack->currentWidget(), settings);
    auto* cats = settings->findChild<QListWidget*>(QStringLiteral("categories"));
    QCOMPARE(cats->count(), 5);
    for (int i = 0; i < cats->count(); ++i) {
        cats->setCurrentRow(i);
        check(settings, QStringLiteral("settings-%1").arg(i));
    }

    // trophies (DEC-194): the selected game's tab, one trophy won
    {
        const QString dir = layout.root() + QStringLiteral("/save/DBZ1/JAP");
        QVERIFY(QDir().mkpath(dir));
        QFile f(dir + QStringLiteral("/trophies.txt"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("b1_saga_saiyan 2027-01-01T18:00:00\nb1_team_earth 2027-01-01T19:00:00\nb1_cup_novice 2027-01-01T20:00:00\n");
    }
    for (QPushButton* b : w.findChildren<QPushButton*>())
        if (b->text() == QStringLiteral("Trophées")) b->click();
    settle();
    auto* trophies = w.findChild<ui::TrophyPage*>();
    QCOMPARE(stack->currentWidget(), trophies);
    QCOMPARE(trophies->gameId(), QStringLiteral("budokai1"));
    auto* tl = trophies->findChild<QListWidget*>();
    QCOMPARE(tl->count(), 20);
    QCOMPARE(tl->item(0)->data(Qt::UserRole).toString(), QStringLiteral("b1_platinum"));
    int won = 0;
    for (int i = 0; i < tl->count(); ++i) won += tl->item(i)->text().contains(QStringLiteral("Obtenu le 1 janvier 2027"));
    QCOMPARE(won, 3);
    check(trophies, QStringLiteral("trophies-1"));
    trophies->step(1);
    check(trophies, QStringLiteral("trophies-2"));
    trophies->step(1);
    QCOMPARE(trophies->gameId(), QStringLiteral("budokai3"));
    check(trophies, QStringLiteral("trophies-3"));
    Q_EMIT trophies->back();
    settle();
    QCOMPARE(stack->currentWidget(), home);

    // update bar (DEC-195), with an answer made here: no network in the tests
    auto* bar = w.findChild<ui::UpdateBar*>();
    QVERIFY(!bar->isVisible());
    bar->answer("[]", {}, false);
    QVERIFY(!bar->isVisible());
    bar->answer({}, QStringLiteral("pas de réseau"), false);
    QVERIFY(!bar->isVisible()); // silent when the player asked nothing
    bar->answer("[{\"tag_name\":\"v9.0.0\",\"html_url\":\"https://github.com/Thomasdevweb/opendbzdc/releases/tag/v9.0.0\",\"assets\":[]}]", {}, false);
    if (UpdateManager::parseVersion(QStringLiteral(DBZL_VERSION))) {
        QVERIFY(bar->isVisible());
        check(home, QStringLiteral("update"));
        bar->hide();
    }

    settings->show();
    for (QPushButton* b : w.findChildren<QPushButton*>())
        if (b->text() == QStringLiteral("Paramètres")) b->click();
    settle();
    // changing a setting from the page is stored and saved at once
    cats->setCurrentRow(3);
    settle();
    QCheckBox* tech = nullptr;
    for (QCheckBox* c : settings->findChildren<QCheckBox*>())
        if (c->text().startsWith(QStringLiteral("Afficher les informations techniques"))) tech = c;
    QVERIFY(tech);
    tech->click();
    QVERIFY(ctx.settings.boolValue(QStringLiteral("interface/showTechnicalInfo")));
    SettingsManager reread(layout.settingsFile());
    QVERIFY(reread.load());
    QVERIFY(reread.boolValue(QStringLiteral("interface/showTechnicalInfo")));

    // light theme too
    ctx.settings.setValue(QStringLiteral("general/theme"), QStringLiteral("light"));
    Q_EMIT settings->changed(QStringLiteral("general/theme"));
    Q_EMIT settings->back();
    settle();
    QCOMPARE(stack->currentWidget(), home);
    check(home, QStringLiteral("home-light"));
}

// The whole path a player takes, on the real disc: choose the ISO, the
// launcher recognises the decompiled project, JOUER rebuilds incrementally
// and starts the native game (ps2-game + game.so, no emulation). Needs:
//   PS2_TEST_ISO_SLPS25174  the player's ISO
//   DBZL_UI_REAL_DATA       a TEST data folder where that ISO was already
//                           decompiled (dbz-launcher-cli decompile), never
//                           the player's real data
//   DBZL_UI_TOOLS           folder holding ps2-recomp, ps2-vurecomp, ps2-game
// The game runs headless (SDL offscreen, dummy audio) for 600 VBLANKs.
void UiTests::realIsoPlay() {
    const QString isoPath = qEnvironmentVariable("PS2_TEST_ISO_SLPS25174");
    const QString data = qEnvironmentVariable("DBZL_UI_REAL_DATA");
    const QString toolsDir = qEnvironmentVariable("DBZL_UI_TOOLS");
    if (isoPath.isEmpty() || data.isEmpty() || toolsDir.isEmpty())
        QSKIP("PS2_TEST_ISO_SLPS25174, DBZL_UI_REAL_DATA et DBZL_UI_TOOLS requis");
    const QString sums = tmp_.path() + QStringLiteral("/frame_sums.txt");
    qputenv("SDL_VIDEO_DRIVER", "offscreen");
    qputenv("SDL_AUDIO_DRIVER", "dummy");
    qputenv("PS2_RUNNER_VBLANKS", "600");
    qputenv("PS2_RUNNER_HOLD", "0");
    qputenv("PS2_RUNNER_FRAME_SUMS", sums.toUtf8());

    const DataLayout layout(data);
    QVERIFY(layout.ensure(nullptr));
    ui::AppContext ctx(layout);
    QVERIFY(ctx.settings.load());
    // the test follows the game's process: the launcher must stay (DEC-143)
    QVERIFY(ctx.settings.setValue(QStringLiteral("games/closeLauncherOnPlay"), false));
    QVERIFY(ctx.games.load());
    ctx.tools = Toolchain::locate(toolsDir, &ctx.toolsError);
    QVERIFY2(ctx.toolsError.isEmpty(), qPrintable(ctx.toolsError));
    ui::MainWindow w(ctx, nullptr, nullptr);
    w.resize(1280, 800);
    w.show();

    // 1. choose the ISO: full check off the UI thread, then the report
    w.startInspect(isoPath);
    QCOMPARE(w.job_, ui::MainWindow::Job::Inspect);
    QTRY_VERIFY_WITH_TIMEOUT(w.job_ == ui::MainWindow::Job::None, 120000);
    QVERIFY(w.lastReport_);
    QVERIFY2(w.lastReport_->canDecompile(), qPrintable(w.lastReport_->verdictMessage));
    QCOMPARE(w.lastReport_->sha256, QStringLiteral("9ca06c05b30f98e9d97ead5c77b1ec85cc9e43b82aa44197a886b36ff5a8c025"));
    const auto project = ctx.games.findBySha256(w.lastReport_->sha256);
    QVERIFY2(project, "le dossier de test doit contenir le projet décompilé");
    QCOMPARE(project->state, ProjectState::Decompiled);
    shoot(&w, QStringLiteral("real-iso"));

    // 2. same disc: the existing project is opened, nothing is created
    const int before = int(ctx.games.projects().size());
    Q_EMIT w.iso_->openExistingRequested(project->id);
    QCOMPARE(int(ctx.games.projects().size()), before);
    QCOMPARE(w.stack_->currentWidget(), w.game_);
    shoot(&w, QStringLiteral("real-game"));

    // 3. JOUER: incremental build, then the native game starts
    w.play();
    QVERIFY(w.job_ == ui::MainWindow::Job::Rebuild);
    QTRY_VERIFY_WITH_TIMEOUT(w.job_ == ui::MainWindow::Job::None, 600000);
    QVERIFY2(w.gameProcess_, "le jeu n'a pas été lancé");
    QCOMPARE(w.stack_->currentWidget(), w.game_);
    QPointer<QProcess> game = w.gameProcess_;
    QVERIFY(game->waitForStarted(30000));

    // 4. the game renders frames; then it is stopped (any dialog closed by the test)
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(sums).size() > 0 && QFile(sums).open(QIODevice::ReadOnly), 120000);
    const auto countLines = [&] {
        QFile f(sums);
        return f.open(QIODevice::ReadOnly) ? f.readAll().count('\n') : 0;
    };
    QTRY_VERIFY_WITH_TIMEOUT(countLines() >= 300 || !game, 180000);
    const qsizetype frames = countLines();
    QVERIFY2(frames >= 300, qPrintable(QStringLiteral("%1 images seulement").arg(frames)));
    QTimer closer;
    QObject::connect(&closer, &QTimer::timeout, [] {
        if (QWidget* m = QApplication::activeModalWidget()) m->close();
    });
    closer.start(50);
    if (game) game->kill();
    QTRY_VERIFY_WITH_TIMEOUT(w.gameProcess_ == nullptr, 30000);
    qInfo("%lld images rendues par le jeu natif", (long long)frames);
}

// DEC-128: Settings > Jeux lists the versions and sends the one chosen
// DEC-213: every page in every language, no text cut, at the smallest sizes
void UiTests::languages() {
    const DataLayout layout(tmp_.path() + QStringLiteral("/lang"));
    QVERIFY(layout.ensure(nullptr));
    const QString iso = tmp_.path() + QStringLiteral("/lang.iso");
    {
        QFile o(iso);
        QVERIFY(o.open(QIODevice::WriteOnly));
        o.write(QByteArray(4096, '\0'));
    }
    {
        GameManager gm(layout);
        QVERIFY(gm.load());
        DiscReport r = fakeReport(iso, QStringLiteral("SLES-51233"), QStringLiteral("Dragon Ball Z"), 'd');
        r.region = QStringLiteral("Europe");
        r.sha256 = GameCatalog::builtin().find(r.serial)->knownSha256.first();
        const RegisterResult a = gm.registerDisc(r);
        QVERIFY2(a.project, qPrintable(a.error));
        QVERIFY(gm.setState(a.project->id, ProjectState::Decompiled));
        // DEC-218: prepared by an older launcher, the page offers to do it again
        QFile rep(a.project->dir + QStringLiteral("/source/recomp.json"));
        QVERIFY(rep.open(QIODevice::WriteOnly));
        rep.write("{\"code_variants\":[]}");
    }
    const QStringList codes = languageCodes();
    QCOMPARE(codes.size(), languageNames().size());
    for (const QString& code : codes) {
        setLanguage(code);
        QCOMPARE(language(), code);
        QCOMPARE(translated(QStringLiteral("JOUER")) == QStringLiteral("JOUER"), code == QStringLiteral("fr"));
        ui::AppContext ctx(layout);
        ctx.siteUrl = QStringLiteral("http://127.0.0.1:9"); // nobody answers there: the account page, and no exchange with the real site
        QVERIFY(ctx.games.load());
        ui::MainWindow w(ctx, nullptr, nullptr);
        w.show();
        settle();
        auto* stack = w.findChild<QStackedWidget*>();
        const auto check = [&](const QString& name) {
            for (const QSize& s : {QSize(893, 451), QSize(800, 560), QSize(1280, 800)}) {
                w.setMinimumSize(0, 0);
                w.resize(s);
                settle();
                QCOMPARE(w.size(), s);
                const QStringList clipped = clippedTexts(&w);
                if (s.width() == 1280) shoot(&w, QStringLiteral("lang-%1-%2").arg(code, name));
                QVERIFY2(clipped.isEmpty(), qPrintable(QStringLiteral("%1 %2 @ %3 :\n").arg(code, name).arg(s.width()) + clipped.join(QLatin1Char('\n'))));
            }
        };
        int i = 0;
        for (QPushButton* b : w.findChildren<QPushButton*>(QStringLiteral("nav"))) {
            if (!b->isCheckable()) continue;
            b->click();
            settle();
            check(QStringLiteral("page%1").arg(i++));
        }
        QCOMPARE(i, 6);
        auto* settings = w.findChild<ui::SettingsPage*>();
        w.showSettings();
        auto* categories = settings->findChild<QListWidget*>(QStringLiteral("categories"));
        for (int c = 0; c < categories->count(); ++c) {
            categories->setCurrentRow(c);
            check(QStringLiteral("settings%1").arg(c));
        }
        Q_EMIT w.findChild<ui::HomePage*>()->coverClicked();
        settle();
        QCOMPARE(stack->currentWidget(), w.findChild<ui::GamePage*>());
        check(QStringLiteral("game"));
        bool redo = false;
        for (QPushButton* b : w.findChild<ui::GamePage*>()->findChildren<QPushButton*>()) redo |= b->isVisible() && b->text() == translated(QStringLiteral("REFAIRE LA PRÉPARATION"));
        QVERIFY(redo);
        auto* isoPage = w.findChild<ui::IsoPage*>();
        isoPage->setReport(fakeReport(iso, QStringLiteral("SLPS-25174"), QStringLiteral("Dragon Ball Z"), 'e'), {}, true, {});
        stack->setCurrentWidget(isoPage);
        check(QStringLiteral("iso"));
        auto* progress = w.findChild<ui::ProgressPage*>();
        progress->start(QStringLiteral("Dragon Ball Z"), false);
        stack->setCurrentWidget(progress);
        check(QStringLiteral("progress"));
        {
            const std::unique_ptr<QDialog> d(ui::makePathList(&w, translated(QStringLiteral("Choisir l'ISO de votre jeu")), tmp_.path(), QStringLiteral("x (*.iso)")));
            d->QWidget::show();
            for (const QSize& s : {QSize(800, 560), QSize(1280, 800)}) {
                d->resize(s);
                settle();
                const QStringList clipped = clippedTexts(d.get());
                QVERIFY2(clipped.isEmpty(), qPrintable(clipped.join(QLatin1Char('\n'))));
            }
            shoot(d.get(), QStringLiteral("lang-%1-chooser").arg(code));
        }
        if (QTest::currentTestFailed()) break;
    }
    setLanguage(QStringLiteral("fr"));
    // DEC-218: JOUER asks first; "Refaire" starts the whole preparation, which
    // stops at the check of this false ISO (a mere start would keep the state)
    ui::AppContext ctx(layout);
    QVERIFY(ctx.games.load());
    ui::MainWindow w(ctx, nullptr, nullptr);
    w.show();
    settle();
    bool asked = false;
    QTimer yes;
    connect(&yes, &QTimer::timeout, this, [&] {
        QWidget* m = QApplication::activeModalWidget();
        if (!m) return;
        for (QPushButton* b : m->findChildren<QPushButton*>())
            if (b->text() == QStringLiteral("Refaire la préparation")) {
                asked = true;
                b->click();
                return;
            }
    });
    yes.start(50);
    Q_EMIT w.findChild<ui::HomePage*>()->primaryClicked();
    QVERIFY(asked);
    QTRY_COMPARE_WITH_TIMEOUT(ctx.games.projects().first().state, ProjectState::Failed, 10000);
}

void UiTests::settingsVersionSwitch() {
    SettingsManager sm(tmp_.filePath(QStringLiteral("versions-settings.json")));
    QVERIFY(sm.load());
    dbzl::ui::SettingsPage page(sm);
    auto* combo = page.findChild<QComboBox*>(QStringLiteral("versionCombo"));
    QVERIFY(combo);
    QVERIFY(!combo->isEnabled());
    page.setVersions(QStringLiteral("Dragon Ball Z: Budokai"), {{QStringLiteral("jp"), QStringLiteral("Japon — SLPS-25174 (DBZ1/JAP)")}},
                     QStringLiteral("jp"));
    QVERIFY(!combo->isEnabled()); // one version: nothing to switch
    page.setVersions(QStringLiteral("Dragon Ball Z: Budokai"),
                     {{QStringLiteral("jp"), QStringLiteral("Japon — SLPS-25174 (DBZ1/JAP)")},
                      {QStringLiteral("eu"), QStringLiteral("Europe — SLES-51233 (DBZ1/EUR)")},
                      {QStringLiteral("us"), QStringLiteral("États-Unis — SLUS-20591 (DBZ1/USA)")}},
                     QStringLiteral("eu"));
    QVERIFY(combo->isEnabled());
    QCOMPARE(combo->count(), 3);
    QCOMPARE(combo->currentData().toString(), QStringLiteral("eu"));
    QSignalSpy chosen(&page, &dbzl::ui::SettingsPage::versionChosen);
    QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, 2)));
    QCOMPARE(chosen.count(), 1);
    QCOMPARE(chosen.first().first().toString(), QStringLiteral("us"));
}

QTEST_MAIN(UiTests)
#include "test_ui.moc"
