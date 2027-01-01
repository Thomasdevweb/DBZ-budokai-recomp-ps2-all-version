// FR : Point d'entrée du DBZ Launcher (interface Qt Widgets).
#include "core/DataLayout.hpp"
#include "core/Logger.hpp"
#include "ui/AppContext.hpp"
#include "ui/GamepadNavigator.hpp"
#include "ui/MainWindow.hpp"
#include "ui/SecretShortcut.hpp"
#include "ui/Theme.hpp"

#include <QApplication>
#include <QFileInfo>
#include <QMessageBox>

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
} // namespace

int main(int argc, char** argv) {
    const DataLayout layout = DataLayout::fromEnvironment(exeDir(argv[0]));
    QString err;
    const bool dataOk = layout.ensure(&err);

    // interface size (Settings > Interface), read before QApplication exists
    {
        SettingsManager early(layout.settingsFile());
        early.load();
        const int scale = early.intValue(QStringLiteral("interface/scalePercent"));
        if (scale >= 50 && scale <= 300 && scale != 100 && !qEnvironmentVariableIsSet("QT_SCALE_FACTOR"))
            qputenv("QT_SCALE_FACTOR", QByteArray::number(scale / 100.0, 'f', 2));
    }

    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Opendbzdc"));
    QApplication::setApplicationDisplayName(QStringLiteral("Opendbzdc")); // DEC-192: also ends the title of every dialog
    QApplication::setApplicationVersion(QStringLiteral(DBZL_VERSION));
    QApplication::setDesktopFileName(qEnvironmentVariable("FLATPAK_ID", QStringLiteral("dbz-launcher"))); // icon of the window

    if (!dataOk) {
        QMessageBox::critical(nullptr, QStringLiteral("Opendbzdc"), QStringLiteral("Dossier de données inutilisable :\n%1").arg(err));
        return 1;
    }
    Logger::instance().open(layout.logs());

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
#ifdef DBZL_SOURCE_DIR
        dirs << QStringLiteral(DBZL_SOURCE_DIR "/launcher-qt/assets"); // build tree
#endif
        ctx.assets.setImageDirs(dirs);
    }
    ctx.tools = Toolchain::locate(QApplication::applicationDirPath(), &ctx.toolsError);
    if (!ctx.toolsError.isEmpty()) Logger::instance().warning(QStringLiteral("tools"), ctx.toolsError);

    ui::SecretShortcut secret;
    app.installEventFilter(&secret);
    ui::GamepadNavigator pad({ctx.tools.toolsDir + QStringLiteral("/gamecontrollerdb.txt"), layout.root() + QStringLiteral("/gamecontrollerdb.txt")});

    ui::MainWindow w(ctx, &pad, &secret);
    w.show();
    if (ctx.settings.boolValue(QStringLiteral("general/checkUpdates"))) w.checkUpdates(false); // DEC-195
    if (!libError.isEmpty())
        QMessageBox::warning(&w, QStringLiteral("Bibliothèque"), libError);
    if (!settingsError.isEmpty())
        QMessageBox::warning(&w, QStringLiteral("Paramètres"),
                             QStringLiteral("%1\nLes valeurs par défaut sont utilisées ; le fichier n'est pas remplacé tant que vous ne modifiez rien.").arg(settingsError));
    return app.exec();
}
