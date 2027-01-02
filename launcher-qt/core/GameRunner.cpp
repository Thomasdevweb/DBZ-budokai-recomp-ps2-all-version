// FR : Préparation du lancement du jeu (repris de game_launch dans launcher/ps2_launcher.c).
#include "core/GameRunner.hpp"

#include "core/Lang.hpp"

#include "core/Device.hpp"
#include "core/Quality.hpp"

#include "core/VersionInstall.hpp"
#include "launcher_core.h"

#ifdef Q_OS_ANDROID
#include "core/AndroidHost.hpp"
#endif

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace dbzl {

namespace {
QByteArray readSmall(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 4 * 1024 * 1024) return {};
    return f.readAll();
}
} // namespace

GameRunner::GameRunner(DataLayout layout, Toolchain tools, GameCatalog catalog)
    : layout_(std::move(layout)), tools_(std::move(tools)), catalog_(std::move(catalog)) {}

LaunchPlan GameRunner::plan(const Project& project) const {
    LaunchPlan p;
    if (project.state != ProjectState::Decompiled) {
        p.error = TR("Ce projet n'est pas décompilé : cliquez sur DÉCOMPILER d'abord.");
        return p;
    }
    if (!QFileInfo::exists(project.isoPath)) {
        p.error = TR("ISO introuvable : %1").arg(project.isoPath);
        return p;
    }
    QString lib = project.dir + QStringLiteral("/build/") + gameLibName();
    QString image = project.dir + QStringLiteral("/source/image.bin");
    QString report = project.dir + QStringLiteral("/source/recomp.json");
    for (const QString& f : {lib, image, report}) {
        if (!QFileInfo(f).isFile()) {
            p.error = TR("Fichier du jeu manquant : %1. Relancez DÉCOMPILER pour le reconstruire.").arg(f);
            return p;
        }
    }
    // shared with the SDL launcher (DEC-092): saves, display settings, gamepad, texture pack
    const QString data = layout_.root();
    QString save = data + QStringLiteral("/save");
    QString display = data + QStringLiteral("/display.ini");
    QString lastPicture = data + QStringLiteral("/last.ppm");
    QString title = QStringLiteral("Dragon Ball Z Budokai");
    // DEC-128: a version with its own folder is installed there and keeps its
    // own save and settings (DBZ1/JAP, DBZ1/EUR, DBZ1/USA)
    // FR : version installée dans son dossier, avec ses sauvegardes et ses réglages
    if (const auto cv = catalog_.find(project.serial); cv && !cv->folder.isEmpty()) {
        const VersionPaths vp = versionPaths(layout_, cv->folder);
        const InstallResult ir = installVersion(project, vp);
        if (!ir.ok) {
            p.error = ir.error;
            return p;
        }
        QString err;
        if (prepareVersionData(layout_, vp, cv->legacyData, &err) < 0) {
            p.error = err;
            return p;
        }
        lib = vp.install + QLatin1Char('/') + gameLibName();
        image = vp.install + QStringLiteral("/image.bin");
        report = vp.install + QStringLiteral("/recomp.json");
        save = vp.save;
        display = vp.display();
        lastPicture = vp.install + QStringLiteral("/last.ppm");
        if (!cv->windowTitle.isEmpty()) title = cv->windowTitle;
        p.versionFolder = cv->folder;
    }
    char entry[9] = {0};
    if (!lc_report_entry(readSmall(report).constData(), entry)) {
        p.error = TR("Rapport de traduction illisible : %1").arg(report);
        return p;
    }
    QDir().mkpath(save);
    if (!QFileInfo::exists(display)) {
        // same first settings as the SDL launcher (display_defaults)
        const bool deck = qEnvironmentVariable("SteamDeck") == QStringLiteral("1");
        QSaveFile f(display);
        if (f.open(QIODevice::WriteOnly)) {
#ifdef Q_OS_ANDROID
            Q_UNUSED(deck);
            f.write("window = 1280x720\nfullscreen = 1\nfilter = sharp\ninteger_scale = 0\ndynamic_scale = 0\n"); // DEC-109
#else
            const QSize win = deck ? QSize(1280, 800) : device::gameWindow(device::screen()); // DEC-205
            f.write(QStringLiteral("window = %1x%2\nfullscreen = %3\nfilter = sharp\ninteger_scale = 0\n")
                        .arg(win.width()).arg(win.height()).arg(deck ? 1 : 0).toLatin1());
#endif
            f.commit();
        }
    }
    LcSettings set{};
    const QByteArray ini = readSmall(data + QStringLiteral("/launcher.ini"));
    lc_settings_read(&set, ini.constData());

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PS2_RUNNER_ISO"), project.isoPath);
    env.insert(QStringLiteral("PS2_RUNNER_GAMELIB"), lib);
    env.insert(QStringLiteral("PS2_RUNNER_MC_DIR"), save);
    env.insert(QStringLiteral("PS2_RUNNER_DISPLAY"), display);
    // DEC-132: usage list of the texture pack's textures, next to the display
    // settings (one per game version); the game reads and writes it
    env.insert(QStringLiteral("PS2_RUNNER_TEXTURE_USAGE"), QFileInfo(display).absolutePath() + QStringLiteral("/texture-usage.txt"));
    auto setDefault = [&env](const char* k, const char* v) {
        if (!env.contains(QString::fromLatin1(k))) env.insert(QString::fromLatin1(k), QString::fromLatin1(v));
    };
    if (!env.contains(QStringLiteral("PS2_RUNNER_TITLE"))) env.insert(QStringLiteral("PS2_RUNNER_TITLE"), title);
    setDefault("PS2_RUNNER_THREADS", "1");
    setDefault("PS2_VK_HARDWARE", "1");
    setDefault("PS2_RUNNER_HOLD", "0");
    // DEC-208: size drawn by the automatic setting, measured on this machine;
    // a percentage chosen by the player in the game stays his
    if (const Quality q = loadQuality(data); q.valid()) setDefault("PS2_RUNNER_AUTO_LINES", QByteArray::number(q.lines).constData());
    const QString padb = tools_.toolsDir + QStringLiteral("/gamecontrollerdb.txt");
    if (QFileInfo::exists(padb) && !env.contains(QStringLiteral("PS2_RUNNER_PAD_DB"))) env.insert(QStringLiteral("PS2_RUNNER_PAD_DB"), padb);
    const QString padu = data + QStringLiteral("/gamecontrollerdb.txt");
    if (QFileInfo::exists(padu) && !env.contains(QStringLiteral("PS2_RUNNER_PAD_DB_USER"))) env.insert(QStringLiteral("PS2_RUNNER_PAD_DB_USER"), padu);
    if (set.pad[0]) env.insert(QStringLiteral("PS2_RUNNER_PAD"), QString::fromUtf8(set.pad));
    if (set.pack[0]) {
        const QString pack = data + QStringLiteral("/mods/") + QString::fromUtf8(set.pack);
        if (QFileInfo::exists(pack)) env.insert(QStringLiteral("PS2_RUNNER_TEXTURE_PACK"), pack);
    }
    // DEC-101: mods of <data>/mods, switched on / off and ordered in
    // <data>/mods.ini (core/ModManager, same files as the SDL launcher); the
    // game skips the mods made for another version (PS2_RUNNER_GAME_ID)
    // FR : mods du dossier commun, état et ordre dans mods.ini, version du jeu lancé
    const QString modsDir = data + QStringLiteral("/mods");
    if (QFileInfo(modsDir).isDir()) {
        env.insert(QStringLiteral("PS2_RUNNER_MODS_DIR"), modsDir);
        env.insert(QStringLiteral("PS2_RUNNER_MODS_STATE"), data + QStringLiteral("/mods.ini"));
    }
    if (!project.serial.isEmpty()) env.insert(QStringLiteral("PS2_RUNNER_GAME_ID"), project.serial);
    if (set.export_textures) {
        const QString tex = data + QStringLiteral("/textures");
        QDir().mkpath(tex);
        env.insert(QStringLiteral("PS2_RUNNER_TEXTURE_EXPORT"), tex);
    }
#ifdef Q_OS_ANDROID
    // DEC-203, as the SDL launcher does on Android: the driver's pipelines are
    // kept between two games (DEC-169), the journal is copied where the player
    // can read it (DEC-116), the diagnostic panel has its folder (DEC-148)
    env.insert(QStringLiteral("PS2_VK_CACHE"), data + QStringLiteral("/vulkan-cache.bin"));
    const QString shared = android::storageDir() + QStringLiteral("/Download/DBZ-Budokai");
    if (QDir().mkpath(shared)) env.insert(QStringLiteral("PS2_ANDROID_LOG_EXPORT"), shared + QStringLiteral("/game-log.txt"));
    setDefault("PS2_DEBUG", "light");
    env.insert(QStringLiteral("PS2_DEBUG_DIR"), data + QStringLiteral("/diagnostic"));
#endif
    p.program = tools_.game();
    p.arguments = {image, QString::fromLatin1(entry), lastPicture};
    p.environment = env;
    p.logFile = project.dir + QStringLiteral("/logs/game.log");
    return p;
}

void GameRunner::applyDiagnostics(LaunchPlan& plan, const QString& mode) {
    if (mode != QStringLiteral("light") && mode != QStringLiteral("full")) return;
    if (plan.environment.contains(QStringLiteral("PS2_DEBUG"))) return;
    plan.environment.insert(QStringLiteral("PS2_DEBUG"), mode);
    plan.environment.insert(QStringLiteral("PS2_DEBUG_DIR"), QFileInfo(plan.logFile).absolutePath() + QStringLiteral("/diagnostic"));
}

std::optional<Project> GameRunner::japaneseOf(const Project& project, const QList<Project>& all) {
    if (GameCatalog::regionCode(project.serial) != QStringLiteral("eu") || project.gameId.isEmpty()) return std::nullopt;
    for (const Project& o : all)
        if (o.gameId == project.gameId && o.platformId == project.platformId && GameCatalog::regionCode(o.serial) == QStringLiteral("jp") &&
            o.state == ProjectState::Decompiled && QFileInfo(o.isoPath).isFile())
            return o;
    return std::nullopt;
}

void GameRunner::applyOpening(LaunchPlan& plan, const Project& project, const QList<Project>& all, bool on) {
    const QString key = QStringLiteral("PS2_RUNNER_OPENING");
    if (!on || plan.environment.contains(key)) return;
    if (const auto jp = japaneseOf(project, all)) plan.environment.insert(key, jp->isoPath);
}

QString GameRunner::lastRun(const QString& projectDir, QString* warning) {
    warning->clear();
    QFile f(projectDir + QStringLiteral("/logs/game.log"));
    if (!f.open(QIODevice::ReadOnly)) return {};
    LcRunStatus s;
    const QByteArray head = f.read(64 * 1024); // written at the start of the game
    if (!lc_run_status(head.constData(), &s)) return {};
    if (s.warning == LC_RUN_SOFTWARE)
        *warning = TR("La carte graphique n'est pas utilisée : le jeu sera lent. Mettez à jour son pilote.");
    else if (s.warning == LC_RUN_FALLBACK)
        *warning = TR("%1 ne fonctionne pas sur ce PC : %2 est utilisé à la place.").arg(translated(QString::fromUtf8(s.asked)), translated(QString::fromUtf8(s.renderer)));
    const QString device = QString::fromUtf8(s.device);
    return TR("%1%2, profil %3").arg(translated(QString::fromUtf8(s.renderer)), device.isEmpty() ? QString() : QStringLiteral(" · ") + device,
                                                 translated(QString::fromUtf8(s.profile)));
}

} // namespace dbzl
