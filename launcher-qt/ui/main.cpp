// FR : Point d'entrée du DBZ Launcher (interface Qt Widgets).
#include "core/DataLayout.hpp"
#include "core/Device.hpp"
#include "core/Logger.hpp"
#include "ui/AppContext.hpp"

#include "core/Lang.hpp"
#include "ui/GamepadNavigator.hpp"
#include "ui/MainWindow.hpp"
#include "ui/SecretShortcut.hpp"
#include "ui/Theme.hpp"

#include <QApplication>
#include <QFileInfo>
#include <QMessageBox>
#include <QScreen>
#include <QTimer>

#ifdef Q_OS_ANDROID
#include <QAbstractScrollArea>
#include <QBackingStore>
#include <QPointer>
#include <QScroller>
#include <QWindow>

#include <jni.h>
#endif

#include <algorithm>
#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

using namespace dbzl;

namespace {
// the program's folder, known before QApplication exists (the data folder is needed first)
QString exeDir(const char* argv0) {
#ifdef Q_OS_WIN
    Q_UNUSED(argv0);
    wchar_t b[32768];
    const DWORD n = GetModuleFileNameW(nullptr, b, 32768);
    return n > 0 && n < 32768 ? QFileInfo(QString::fromWCharArray(b, int(n))).absolutePath() : QString();
#else
    const QString self = QFileInfo(QStringLiteral("/proc/self/exe")).canonicalFilePath();
    return QFileInfo(self.isEmpty() ? QString::fromLocal8Bit(argv0) : self).absolutePath();
#endif
}

#ifdef Q_OS_ANDROID
constexpr bool kAndroid = true;
#else
constexpr bool kAndroid = false;
#endif

// The screen in the system's points, before the real QApplication (its
// interface scale can only be set before it exists).
QSize screenPoints(int& argc, char** argv) {
#ifdef Q_OS_ANDROID
    Q_UNUSED(argc);
    Q_UNUSED(argv);
    const QStringList s = qEnvironmentVariable("PS2_ANDROID_SCREEN").split(QLatin1Char('x')); // OpendbzdcActivity, dp
    return s.size() == 2 ? QSize(s[0].toInt(), s[1].toInt()) : QSize();
#else
    QGuiApplication probe(argc, argv);
    const QScreen* s = QGuiApplication::primaryScreen();
    return s ? s->availableGeometry().size() : QSize();
#endif
}
} // namespace

#ifdef Q_OS_ANDROID
namespace {
QPointer<ui::GamepadNavigator> g_pad;

// lists and pages follow the finger
class TouchScroll : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() == QEvent::Show)
            if (auto* a = qobject_cast<QAbstractScrollArea*>(o); a && !QScroller::hasScroller(a->viewport())) {
                QScroller::grabGesture(a->viewport(), QScroller::LeftMouseButtonGesture);
                QScrollerProperties p = QScroller::scroller(a->viewport())->scrollerProperties();
                p.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
                p.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
                QScroller::scroller(a->viewport())->setScrollerProperties(p);
            }
        return QObject::eventFilter(o, e);
    }
};

// Qt 6.8 on Android with an interface scale: a part of a window is copied to
// the screen from an offset scaled twice, which leaves a strip of the former
// picture. The whole window starts at 0: it is copied after each drawing.
class WholeWindow : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* o, QEvent* e) override {
        auto* w = e->type() == QEvent::UpdateRequest && !inside_ ? qobject_cast<QWidget*>(o) : nullptr;
        if (!w || !w->isWindow()) return QObject::eventFilter(o, e);
        w->update(); // joins this same request: one copy, of the whole window
        inside_ = true;
        QCoreApplication::sendEvent(w, e);
        inside_ = false;
        return true;
    }

private:
    bool inside_ = false;
};
} // namespace

// gamepad and back key, read by OpendbzdcActivity (Android's thread)
extern "C" JNIEXPORT void JNICALL Java_org_ps2native_dbzbudokai_OpendbzdcActivity_nativePad(JNIEnv*, jclass, jint button, jint dx, jint dy) {
    if (!qApp) return;
    QMetaObject::invokeMethod(qApp, [button, dx, dy] { if (g_pad) g_pad->androidInput(button, dx, dy); }, Qt::QueuedConnection);
}
#endif

int main(int argc, char** argv) {
    const DataLayout layout = DataLayout::fromEnvironment(exeDir(argv[0]));
    QString err;
    const bool dataOk = layout.ensure(&err);

    // interface size (Settings > Interface), read before QApplication exists
    {
        SettingsManager early(layout.settingsFile());
        early.load();
        setLanguage(languageFor(early.stringValue(QStringLiteral("general/language")))); // DEC-213
        // 100 % = what suits this screen (DEC-205); the setting enlarges or reduces it
        const int wanted = std::clamp(early.intValue(QStringLiteral("interface/scalePercent")), 50, 300);
        if (!qEnvironmentVariableIsSet("QT_SCALE_FACTOR")) {
            const int scale = device::autoScalePercent(screenPoints(argc, argv), kAndroid) * wanted / 100;
            if (scale != 100) qputenv("QT_SCALE_FACTOR", QByteArray::number(scale / 100.0, 'f', 2));
        }
    }

#ifndef Q_OS_WIN
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs); // the launcher's own look; on Linux, no window of another program (DEC-219)
#endif
    QApplication app(argc, argv);
#ifdef Q_OS_ANDROID
    QApplication::setStyle(QStringLiteral("fusion"));
    TouchScroll touch;
    app.installEventFilter(&touch);
    WholeWindow whole;
    app.installEventFilter(&whole);
#endif
    QApplication::setApplicationName(QStringLiteral("Opendbzdc"));
    QApplication::setApplicationDisplayName(QStringLiteral("Opendbzdc")); // DEC-192: also ends the title of every dialog
    QApplication::setApplicationVersion(QStringLiteral(DBZL_VERSION));
    QApplication::setDesktopFileName(qEnvironmentVariable("FLATPAK_ID", QStringLiteral("dbz-launcher"))); // icon of the window

    if (!dataOk) {
        QMessageBox::critical(nullptr, QStringLiteral("Opendbzdc"), TR("Dossier de données inutilisable :\n%1").arg(err));
        return 1;
    }
    Logger::instance().open(layout.logs());

    if (const QScreen* s = QGuiApplication::primaryScreen()) device::setScreen((QSizeF(s->size()) * s->devicePixelRatio()).toSize());
    ui::AppContext ctx(layout);
    QString settingsError;
    if (!ctx.settings.load(&settingsError))
        Logger::instance().warning(QStringLiteral("settings"), settingsError + QStringLiteral(" (valeurs par défaut utilisées, fichier conservé)"));
    Logger::instance().setLevel(Logger::levelFromName(ctx.settings.stringValue(QStringLiteral("advanced/logLevel"))));
    Logger::instance().info(QStringLiteral("ui"), QStringLiteral("Opendbzdc %1, données %2").arg(QStringLiteral(DBZL_VERSION), layout.root()));
    ui::applyTheme(app, ctx.settings.stringValue(QStringLiteral("general/theme")), layout.library() + QStringLiteral("/theme/user.qss"));

    QString libError;
    if (!ctx.games.load(&libError)) Logger::instance().warning(QStringLiteral("library"), libError);

    // read-only images installed with the launcher (covers, logos, banners; see launcher-qt/assets/README.md)
    {
        const QString appDir = QApplication::applicationDirPath();
        QStringList dirs{appDir + QStringLiteral("/assets"), appDir + QStringLiteral("/../share/dbz-launcher/assets")};
        if (const QString src = developmentSource(appDir); !src.isEmpty()) dirs << src + QStringLiteral("/launcher-qt/assets"); // build folder
#ifdef Q_OS_ANDROID
        dirs = {QStringLiteral("assets:/launcher")}; // in the APK
#endif
        ctx.assets.setImageDirs(dirs);
    }
#ifdef Q_OS_ANDROID
    ctx.tools = Toolchain::locate(layout.root(), &ctx.toolsError);
#else
    ctx.tools = Toolchain::locate(QApplication::applicationDirPath(), &ctx.toolsError);
#endif
    if (!ctx.toolsError.isEmpty()) Logger::instance().warning(QStringLiteral("tools"), ctx.toolsError);

#ifndef Q_OS_ANDROID // DEC-203: the app has no network permission, the browser shows the site
    ctx.siteUrl = QStringLiteral("https://opendbz.hunterz-assaderie.com");
#endif
    ui::SecretShortcut secret;
    app.installEventFilter(&secret);
    ui::GamepadNavigator pad({ctx.tools.toolsDir + QStringLiteral("/gamecontrollerdb.txt"), layout.root() + QStringLiteral("/gamecontrollerdb.txt")});

    bool first = true;
    while (true) { // once more when another language is chosen (DEC-213)
    ui::MainWindow w(ctx, &pad, &secret);
#ifdef Q_OS_ANDROID
    g_pad = &pad;
    w.showFullScreen();
#else
    // a screen as small as the window (Steam Deck, small laptop): all of it
    const QSize room = w.screen()->availableGeometry().size();
    if (room.width() <= 1280 || room.height() <= 800) w.showMaximized();
    else w.show();
#endif
    QTimer::singleShot(500, &w, [&w] { w.measureQuality(); }); // DEC-208, once the window is drawn
    if (first && ctx.settings.boolValue(QStringLiteral("general/checkUpdates"))) w.checkUpdates(false); // DEC-195
    if (first) w.startSite(); // DEC-217
    if (first && !libError.isEmpty())
        QMessageBox::warning(&w, TR("Bibliothèque"), libError);
    if (first && !settingsError.isEmpty())
        QMessageBox::warning(&w, TR("Paramètres"),
                             TR("%1\nLes valeurs par défaut sont utilisées ; le fichier n'est pas remplacé tant que vous ne modifiez rien.").arg(settingsError));
    if (!first) w.showSettings();
    first = false;
    const int code = app.exec();
    if (code != ui::MainWindow::kNewLanguage) return code;
    setLanguage(languageFor(ctx.settings.stringValue(QStringLiteral("general/language"))));
    }
}
