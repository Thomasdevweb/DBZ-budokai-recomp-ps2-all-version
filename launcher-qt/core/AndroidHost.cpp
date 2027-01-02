// FR : Ce que le lanceur demande à Android (DEC-203).
#include "core/AndroidHost.hpp"

#include "core/Lang.hpp"

#include "formats/ps2_zip.h"
#include "launcher_core.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJniEnvironment>
#include <QJniObject>
#include <QProcessEnvironment>
#include <QSaveFile>

#include <dlfcn.h>

#include <cstdlib>
#include <cstring>
#include <memory>

namespace dbzl::android {

QString libDir() { return qEnvironmentVariable("PS2_ANDROID_LIBDIR"); }

QString storageDir() {
    const QString s = qEnvironmentVariable("PS2_ANDROID_STORAGE");
    return s.isEmpty() ? QStringLiteral("/storage/emulated/0") : s;
}

int notch() {
    const QJniObject act = QNativeInterface::QAndroidApplication::context();
    return act.isValid() ? act.callMethod<jint>("notch") : 0;
}

bool extractToolchain(const QString& dir, QString* error) {
    static const char prefix[] = "assets/toolchain/";
    const char* unused = lc_android_old_zig_here() ? LC_ZIG_LIB "/" : LC_ZIG_LIB_OLD "/"; // the other Zig's library
    const auto fail = [error](const QString& m) {
        if (error) *error = m;
        return false;
    };
    const QFileInfo apk(qEnvironmentVariable("PS2_ANDROID_APK"));
    if (!apk.isFile()) return fail(QStringLiteral("APK introuvable : %1").arg(apk.filePath()));
    const QByteArray want = QStringLiteral("%1 %2 %3 %4\n").arg(QStringLiteral(DBZL_VERSION)).arg(apk.size()).arg(apk.lastModified().toMSecsSinceEpoch()).arg(QLatin1String(unused)).toUtf8();
    const QString stamp = dir + QStringLiteral("/.stamp");
    {
        QFile f(stamp);
        if (f.open(QIODevice::ReadOnly) && f.readAll() == want) return true;
    }
    QDir(dir).removeRecursively(); // made by the launcher only
    Ps2Zip z;
    if (!ps2_zip_open_file(&z, apk.filePath().toUtf8().constData())) return fail(QStringLiteral("APK illisible : %1").arg(apk.filePath()));
    int files = 0;
    QString bad, lastDir;
    for (uint32_t i = 0; i < z.count && bad.isEmpty(); ++i) {
        const Ps2ZipEntry* e = &z.entries[i];
        if (std::strncmp(e->name, prefix, sizeof prefix - 1) != 0 || e->is_dir) continue;
        const char* rel = e->name + sizeof prefix - 1;
        if (std::strncmp(rel, unused, std::strlen(unused)) == 0) continue;
        const QString out = dir + QLatin1Char('/') + QString::fromUtf8(rel);
        bad = QString::fromUtf8(rel);
        if (!ps2_zip_safe_name(rel)) break;
        const QString parent = out.left(out.lastIndexOf(QLatin1Char('/')));
        if (parent != lastDir && !QDir().mkpath(parent)) break;
        lastDir = parent;
        const std::unique_ptr<uint8_t, decltype(&std::free)> data(ps2_zip_extract(&z, i, std::size_t(64) << 20), &std::free);
        QFile f(out);
        if (!data || !f.open(QIODevice::WriteOnly) || f.write(reinterpret_cast<const char*>(data.get()), qint64(e->size)) != qint64(e->size)) break;
        bad.clear();
        ++files;
    }
    ps2_zip_close(&z);
    if (!bad.isEmpty()) return fail(QStringLiteral("copie des outils impossible : %1 (mémoire du téléphone pleine ?)").arg(bad));
    if (files == 0) return fail(QStringLiteral("pas de chaîne de compilation dans l'APK"));
    QSaveFile s(stamp);
    if (!s.open(QIODevice::WriteOnly) || s.write(want) != want.size() || !s.commit()) return fail(TR("écriture impossible : %1").arg(stamp));
    return true;
}

int measureMachine(const QString& out) {
    void* h = dlopen((libDir() + QStringLiteral("/" LC_TOOL_GAME)).toUtf8().constData(), RTLD_NOW); // stays loaded
    auto* run = h ? reinterpret_cast<int (*)(const char*)>(dlsym(h, "ps2_measure_run")) : nullptr;
    if (!run) return 1;
    // the game's own cache (GameRunner): the GPU's programs are prepared once
    // (11 s the first time on a Galaxy S24 Ultra), here instead of in the game
    qputenv("PS2_VK_CACHE", QFileInfo(out).absolutePath().toUtf8() + "/vulkan-cache.bin");
    const int code = run(out.toUtf8().constData());
    qunsetenv("PS2_VK_CACHE");
    return code;
}

bool checkGameLibrary(const QString& gameLib, QString* error) {
    const QByteArray host = (libDir() + QStringLiteral("/" LC_TOOL_GAME)).toUtf8();
    // both stay loaded; the game itself starts in another process
    void* h = dlopen(host.constData(), RTLD_NOW);
    auto* run = h ? reinterpret_cast<int (*)(int, char**)>(dlsym(h, "SDL_main")) : nullptr;
    if (!run) {
        if (error) *error = QStringLiteral("hôte du jeu illisible : %1").arg(QString::fromUtf8(dlerror()));
        return false;
    }
    qputenv("PS2_RUNNER_GAMELIB", gameLib.toUtf8());
    char a0[] = "ps2-game", a1[] = "--check-lib";
    char* av[] = {a0, a1, nullptr};
    const int code = run(2, av);
    qunsetenv("PS2_RUNNER_GAMELIB");
    if (code != 0 && error) *error = QStringLiteral("la bibliothèque du jeu ne se charge pas (code %1)").arg(code);
    return code == 0;
}

namespace {
QJniObject javaStrings(const QStringList& l) {
    QJniEnvironment env;
    jclass str = env->FindClass("java/lang/String");
    jobjectArray a = env->NewObjectArray(jsize(l.size()), str, nullptr);
    for (int i = 0; i < l.size(); ++i) env->SetObjectArrayElement(a, i, QJniObject::fromString(l[i]).object());
    env->DeleteLocalRef(str);
    return QJniObject::fromLocalRef(a);
}

bool callActivity(const char* method, const char* signature, QString* error, const QJniObject* a = nullptr, const QJniObject* b = nullptr) {
    const QJniObject act = QNativeInterface::QAndroidApplication::context();
    if (act.isValid()) {
        if (a) act.callMethod<void>(method, signature, a->object<jobjectArray>(), b->object<jobjectArray>());
        else act.callMethod<void>(method, signature);
    }
    if (act.isValid() && !QJniEnvironment().checkAndClearExceptions()) return true;
    if (error) *error = TR("Android a refusé d'ouvrir l'écran du jeu");
    return false;
}
} // namespace

bool startGame(const QStringList& args, const QProcessEnvironment& env, QString* error) {
    QStringList vars;
    for (const QString& k : env.keys())
        if (k.startsWith(QLatin1String("PS2_"))) vars << k + QLatin1Char('=') + env.value(k);
    const QJniObject a = javaStrings(args), v = javaStrings(vars);
    return callActivity("startGame", "([Ljava/lang/String;[Ljava/lang/String;)V", error, &a, &v);
}

bool startLegacyLauncher(QString* error) { return callActivity("startLegacyLauncher", "()V", error); }

} // namespace dbzl::android
