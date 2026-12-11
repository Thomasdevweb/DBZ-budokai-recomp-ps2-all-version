// FR : Préparation du lancement du jeu (repris de game_launch dans launcher/ps2_launcher.c).
#include "core/GameRunner.hpp"

#include "launcher_core.h"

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

GameRunner::GameRunner(DataLayout layout, Toolchain tools) : layout_(std::move(layout)), tools_(std::move(tools)) {}

LaunchPlan GameRunner::plan(const Project& project) const {
    LaunchPlan p;
    if (project.state != ProjectState::Decompiled) {
        p.error = QStringLiteral("Ce projet n'est pas décompilé : cliquez sur DÉCOMPILER d'abord.");
        return p;
    }
    if (!QFileInfo::exists(project.isoPath)) {
        p.error = QStringLiteral("ISO introuvable : %1").arg(project.isoPath);
        return p;
    }
    const QString lib = project.dir + QStringLiteral("/build/") + gameLibName();
    const QString image = project.dir + QStringLiteral("/source/image.bin");
    const QString report = project.dir + QStringLiteral("/source/recomp.json");
    for (const QString& f : {lib, image, report}) {
        if (!QFileInfo(f).isFile()) {
            p.error = QStringLiteral("Fichier du jeu manquant : %1. Relancez DÉCOMPILER pour le reconstruire.").arg(f);
            return p;
        }
    }
    char entry[9] = {0};
    if (!lc_report_entry(readSmall(report).constData(), entry)) {
        p.error = QStringLiteral("Rapport de traduction illisible : %1").arg(report);
        return p;
    }
    // shared with the SDL launcher (DEC-092): saves, display settings, gamepad, texture pack
    const QString data = layout_.root();
    const QString save = data + QStringLiteral("/save");
    const QString display = data + QStringLiteral("/display.ini");
    QDir().mkpath(save);
    if (!QFileInfo::exists(display)) {
        // same first settings as the SDL launcher (display_defaults)
        const bool deck = qEnvironmentVariable("SteamDeck") == QStringLiteral("1");
        QSaveFile f(display);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(deck ? "window = 1280x800\nfullscreen = 1\nfilter = sharp\ninteger_scale = 0\n"
                         : "window = 1440x1080\nfullscreen = 0\nfilter = sharp\ninteger_scale = 0\n");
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
    auto setDefault = [&env](const char* k, const char* v) {
        if (!env.contains(QString::fromLatin1(k))) env.insert(QString::fromLatin1(k), QString::fromLatin1(v));
    };
    setDefault("PS2_RUNNER_TITLE", "Dragon Ball Z Budokai");
    setDefault("PS2_RUNNER_THREADS", "1");
    setDefault("PS2_VK_HARDWARE", "1");
    setDefault("PS2_RUNNER_HOLD", "0");
    const QString padb = tools_.toolsDir + QStringLiteral("/gamecontrollerdb.txt");
    if (QFileInfo::exists(padb) && !env.contains(QStringLiteral("PS2_RUNNER_PAD_DB"))) env.insert(QStringLiteral("PS2_RUNNER_PAD_DB"), padb);
    const QString padu = data + QStringLiteral("/gamecontrollerdb.txt");
    if (QFileInfo::exists(padu) && !env.contains(QStringLiteral("PS2_RUNNER_PAD_DB_USER"))) env.insert(QStringLiteral("PS2_RUNNER_PAD_DB_USER"), padu);
    if (set.pad[0]) env.insert(QStringLiteral("PS2_RUNNER_PAD"), QString::fromUtf8(set.pad));
    if (set.pack[0]) {
        const QString pack = data + QStringLiteral("/mods/") + QString::fromUtf8(set.pack);
        if (QFileInfo::exists(pack)) env.insert(QStringLiteral("PS2_RUNNER_TEXTURE_PACK"), pack);
    }
    if (set.export_textures) {
        const QString tex = data + QStringLiteral("/textures");
        QDir().mkpath(tex);
        env.insert(QStringLiteral("PS2_RUNNER_TEXTURE_EXPORT"), tex);
    }
    p.program = tools_.game();
    p.arguments = {image, QString::fromLatin1(entry), data + QStringLiteral("/last.ppm")};
    p.environment = env;
    p.logFile = project.dir + QStringLiteral("/logs/game.log");
    return p;
}

} // namespace dbzl
