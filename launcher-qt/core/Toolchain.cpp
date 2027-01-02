// FR : Recherche des outils, arguments du compilateur repris de launcher_core.c (mêmes options que l'ancien lanceur).
#include "core/Toolchain.hpp"

#include "core/Lang.hpp"

#include "launcher_core.h"

#ifdef Q_OS_ANDROID
#include "core/AndroidHost.hpp"
#endif

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <vector>

namespace dbzl {

QString exeName(const QString& base) {
#ifdef _WIN32
    return base + QStringLiteral(".exe");
#else
    return base;
#endif
}

QString gameLibName() { return QString::fromLatin1(LC_GAMELIB); }

QString developmentSource(const QString& appDir) {
    QFile f(appDir + QStringLiteral("/dbzl-source.txt"));
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.read(4096)).trimmed() : QString();
}

// the names of launcher_core.h: lib*.so on Android (DEC-109)
QString Toolchain::recomp() const { return toolsDir + QStringLiteral("/" LC_TOOL_RECOMP); }
QString Toolchain::vurecomp() const { return toolsDir + QStringLiteral("/" LC_TOOL_VURECOMP); }
QString Toolchain::game() const { return toolsDir + QStringLiteral("/" LC_TOOL_GAME); }
QString Toolchain::legacyLauncher() const {
    // packages: the old launcher keeps its place (Lancer.exe / ps2-launcher next to us or in bin/)
    // (the Windows package names it Lancer.exe, scripts/package_windows.py)
    for (const QString& d : {appDir, toolsDir})
        for (const QString& name : {QStringLiteral("ps2-launcher"), TR("Lancer")}) {
            const QString p = d + QLatin1Char('/') + exeName(name);
            if (QFileInfo(p).isFile()) return p;
        }
    return {};
}

#ifdef Q_OS_ANDROID
// DEC-203: programs in the app's library folder; headers and Zig's library
// copied from the APK by prepare() before the first use
Toolchain Toolchain::locate(const QString& dataDir, QString* error) {
    Toolchain t;
    t.appDir = t.toolsDir = QDir::cleanPath(android::libDir());
    t.zig = t.toolsDir + (lc_android_old_zig_here() ? QStringLiteral("/" LC_TOOL_ZIG_OLD) : QStringLiteral("/" LC_TOOL_ZIG)); // DEC-206
    for (const QString& tool : {t.recomp(), t.vurecomp(), t.game(), t.zig})
        if (!QFileInfo(tool).isFile()) {
            if (error) *error = TR("outil manquant : %1").arg(tool);
            return t;
        }
    const QString tc = dataDir + QStringLiteral("/toolchain");
    t.includeDir = tc + QStringLiteral("/include");
    t.zigLib = tc + (lc_android_old_zig_here() ? QStringLiteral("/" LC_ZIG_LIB_OLD) : QStringLiteral("/" LC_ZIG_LIB));
    t.hostLib = t.game(); // game.so needs libps2game.so by name
    t.compilerPrefix = {t.zig, QStringLiteral("cc")};
    t.compilerLabel = QStringLiteral("<apk>/%1 cc").arg(QFileInfo(t.zig).completeBaseName());
    char cpu[256];
    lc_host_cpu(cpu, sizeof cpu);
    t.cpu = QString::fromUtf8(cpu);
    if (error) error->clear();
    return t;
}

bool Toolchain::prepare(QString* error) const { return android::extractToolchain(QFileInfo(includeDir).path(), error); }
#else
bool Toolchain::prepare(QString*) const { return true; }

Toolchain Toolchain::locate(const QString& appDirIn, QString* error) {
    Toolchain t;
    t.appDir = QDir::cleanPath(appDirIn);
    t.toolsDir = t.appDir + QStringLiteral("/bin");
    if (!QFileInfo(t.game()).isFile()) t.toolsDir = t.appDir;
    const QString forced = qEnvironmentVariable("PS2_LAUNCHER_TOOLS");
    if (!forced.isEmpty()) t.toolsDir = QDir::cleanPath(forced);
    for (const QString& tool : {t.recomp(), t.vurecomp(), t.game()}) {
        if (!QFileInfo(tool).isFile()) {
            if (error) *error = TR("outil manquant : %1").arg(tool);
            return t;
        }
    }
    t.includeDir = t.appDir + QStringLiteral("/include");
    if (!QFileInfo(t.includeDir).isDir()) {
        const QString src = developmentSource(t.appDir); // build folder
        if (!src.isEmpty()) t.includeDir = src + QStringLiteral("/engine");
    }
    if (!QFileInfo(t.includeDir + QStringLiteral("/runtime/ps2_runtime.h")).isFile()) {
        if (error) *error = TR("en-têtes du moteur introuvables : %1").arg(t.includeDir);
        return t;
    }
#ifdef _WIN32
    t.hostLib = t.toolsDir + QStringLiteral("/" LC_HOST_IMPLIB);
    if (!QFileInfo(t.hostLib).isFile()) {
        if (error) *error = TR("bibliothèque d'import manquante : %1").arg(t.hostLib);
        return t;
    }
#endif
    const QString zig = t.appDir + QLatin1Char('/') + exeName(QStringLiteral("toolchain/zig/zig"));
    if (QFileInfo(zig).isFile()) t.zig = zig;
    const QByteArray zigUtf8 = t.zig.toUtf8(), cc = qgetenv("CC");
    const char* prefix[2] = {nullptr, nullptr};
    const int n = lc_compiler(zigUtf8.constData(), cc.isEmpty() ? nullptr : cc.constData(), prefix);
    for (int i = 0; i < n; ++i) t.compilerPrefix << QString::fromUtf8(prefix[i]);
    // like the SDL launcher (DEC-092): the bundled compiler is named relative to the package
    t.compilerLabel = t.zig.isEmpty() ? t.compilerPrefix.join(QLatin1Char(' ')) : QStringLiteral("<paquet>/toolchain/zig/zig cc");
    char cpu[256];
    lc_host_cpu(cpu, sizeof cpu);
    t.cpu = QString::fromUtf8(cpu);
    if (error) error->clear();
    return t;
}
#endif

namespace {
QStringList toList(const char* const* argv) {
    QStringList out;
    for (int i = 0; argv[i]; ++i) out << QString::fromUtf8(argv[i]);
    return out;
}
} // namespace

QStringList Toolchain::compileArgs(const QString& src, const QString& obj) const {
    std::vector<QByteArray> keep;
    for (const QString& p : compilerPrefix) keep.push_back(p.toUtf8());
    const char* prefix[2] = {keep.size() > 0 ? keep[0].constData() : "cc", keep.size() > 1 ? keep[1].constData() : nullptr};
    const QByteArray inc = includeDir.toUtf8(), s = src.toUtf8(), o = obj.toUtf8();
    char storage[LC_PATH + 8];
    const char* argv[LC_MAX_ARGS];
    if (!lc_compile_args(prefix, int(keep.size()), inc.constData(), s.constData(), o.constData(), storage, sizeof storage, argv))
        return {};
    return toList(argv);
}

QStringList Toolchain::linkArgs(const QStringList& objs, const QString& out) const {
    std::vector<QByteArray> keep;
    for (const QString& p : compilerPrefix) keep.push_back(p.toUtf8());
    const char* prefix[2] = {keep.size() > 0 ? keep[0].constData() : "cc", keep.size() > 1 ? keep[1].constData() : nullptr};
    std::vector<QByteArray> o;
    for (const QString& x : objs) o.push_back(x.toUtf8());
    std::vector<const char*> op;
    for (const QByteArray& x : o) op.push_back(x.constData());
    const QByteArray outU = out.toUtf8(), host = hostLib.toUtf8();
    std::vector<const char*> argv(op.size() + 16, nullptr);
    if (!lc_link_args(prefix, int(keep.size()), op.data(), int(op.size()), hostLib.isEmpty() ? nullptr : host.constData(),
                      outU.constData(), argv.data(), int(argv.size())))
        return {};
    return toList(argv.data());
}

} // namespace dbzl
