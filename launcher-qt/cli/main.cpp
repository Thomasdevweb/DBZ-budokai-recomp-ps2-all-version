// FR : DBZ Launcher en ligne de commande : vérifier une ISO, décompiler, reconstruire, lancer (sans fenêtre).
//
//   dbz-launcher-cli inspect ISO            vérification complète (JSON-like report)
//   dbz-launcher-cli decompile ISO          ajoute l'ISO puis DÉCOMPILER (reprend si interrompu)
//   dbz-launcher-cli build PROJET           reconstruction incrémentale (comme avant JOUER)
//   dbz-launcher-cli play PROJET            reconstruit puis lance le jeu, attend sa fin
//   dbz-launcher-cli list                   projets enregistrés
// Données : comme le lanceur (DBZ_LAUNCHER_DATA pour un autre dossier).
#include "core/DataLayout.hpp"
#include "core/DecompilePipeline.hpp"
#include "core/GameManager.hpp"
#include "core/GameRunner.hpp"
#include "core/IsoManager.hpp"
#include "core/Logger.hpp"
#include "core/SettingsManager.hpp"
#include "core/Toolchain.hpp"

#include <QCoreApplication>
#include <QProcess>
#include <QTextStream>

#include <csignal>
#include <cstdio>

using namespace dbzl;

namespace {
std::atomic_bool g_cancel{false};
void onSignal(int) { g_cancel = true; }

QTextStream& out() {
    static QTextStream s(stdout);
    return s;
}

void printReport(const DiscReport& r) {
    out() << "fichier     : " << r.path << "\n"
          << "taille      : " << r.size << " octets\n"
          << "format      : " << containerName(r.container) << "\n"
          << "plateforme  : " << (r.platformName.isEmpty() ? QStringLiteral("-") : r.platformName) << "\n"
          << "jeu         : " << (r.title.isEmpty() ? QStringLiteral("-") : r.title) << "\n"
          << "serial      : " << (r.serial.isEmpty() ? QStringLiteral("-") : r.serial) << "\n"
          << "région      : " << (r.region.isEmpty() ? QStringLiteral("-") : r.region) << "\n"
          << "SHA-256     : " << r.sha256 << (r.sha256Known ? " (copie de référence)" : "") << "\n";
    for (const ValidationCheck& c : r.checks)
        out() << "  [" << checkStateName(c.state) << "] " << c.label << (c.detail.isEmpty() ? QString() : QStringLiteral(" : ") + c.detail) << "\n";
    out() << "verdict     : " << verdictName(r.verdict) << " — " << r.verdictMessage << "\n";
    out().flush();
}

DecompilePipeline::ProgressFn printer() {
    auto last = std::make_shared<int>(-1);
    auto lastStep = std::make_shared<int>(0);
    return [last, lastStep](const PipelineProgress& p) {
        const int pc = int(p.globalFraction * 100.0);
        if (pc == *last && p.step == *lastStep) return;
        *last = pc;
        *lastStep = p.step;
        out() << QStringLiteral("[%1%] %2/%3 %4%5 — %6")
                     .arg(pc, 3)
                     .arg(p.step)
                     .arg(p.stepCount)
                     .arg(p.stepTitle, p.skipped ? QStringLiteral(" (déjà fait)") : QString(), p.detail);
        if (p.bytesPerSecond > 0) out() << QStringLiteral(" (%1 Mo/s)").arg(p.bytesPerSecond / 1048576.0, 0, 'f', 0);
        out() << QStringLiteral("  %1 s\n").arg(double(p.elapsedMs) / 1000.0, 0, 'f', 1);
        out().flush();
    };
}

PipelineOptions options(const SettingsManager& s) {
    PipelineOptions o = pipelineOptionsFrom(s);
    const QString parts = qEnvironmentVariable("DBZL_MODULE_PARTS"); // measurements only
    if (!parts.isEmpty()) o.moduleParts = parts.toInt();
    const QString vparts = qEnvironmentVariable("DBZL_VU_PARTS");
    if (!vparts.isEmpty()) o.vuParts = vparts.toInt();
    return o;
}

int finish(const PipelineResult& r) {
    for (const QString& w : r.warnings) out() << "avertissement : " << w << "\n";
    if (!r.modifiedSources.isEmpty()) out() << "sources modifiées : " << r.modifiedSources.join(QStringLiteral(", ")) << "\n";
    out() << r.message << "\n";
    out().flush();
    return r.status == PipelineResult::Status::Succeeded ? 0 : r.status == PipelineResult::Status::Cancelled ? 3 : 1;
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    const QStringList a = app.arguments();
    if (a.size() < 2) {
        std::fprintf(stderr, "usage: dbz-launcher-cli inspect ISO | decompile ISO | build PROJET | play PROJET | list\n");
        return 2;
    }
    const DataLayout layout = DataLayout::fromEnvironment(QCoreApplication::applicationDirPath());
    QString err;
    if (!layout.ensure(&err)) {
        std::fprintf(stderr, "%s\n", qPrintable(err));
        return 1;
    }
    Logger::instance().open(layout.logs());
    SettingsManager settings(layout.settingsFile());
    settings.load();
    GameManager games(layout);
    if (!games.load(&err)) {
        std::fprintf(stderr, "%s\n", qPrintable(err));
        return 1;
    }
    const QString cmd = a[1];
    if (cmd == QStringLiteral("list")) {
        for (const Project& p : games.projects())
            out() << p.id << "  " << projectStateName(p.state) << "  " << p.title << " (" << p.region << ")  " << p.isoPath << "\n";
        return 0;
    }
    if (a.size() < 3) return 2;
    if (cmd == QStringLiteral("inspect") || cmd == QStringLiteral("decompile")) {
        IsoManager im(GameCatalog::builtin(), layout.cache() + QStringLiteral("/sha256.json"));
        const DiscReport r = im.inspect(a[2], {}, &g_cancel);
        printReport(r);
        if (cmd == QStringLiteral("inspect")) return r.canDecompile() ? 0 : 1;
        const RegisterResult reg = games.registerDisc(r);
        if (!reg.project) {
            std::fprintf(stderr, "%s\n", qPrintable(reg.error));
            return 1;
        }
        out() << (reg.created ? "projet créé : " : "projet existant : ") << reg.project->id << "\n" << reg.project->dir << "\n";
        out().flush();
        const Toolchain tools = Toolchain::locate(QCoreApplication::applicationDirPath(), &err);
        if (!err.isEmpty()) {
            std::fprintf(stderr, "%s\n", qPrintable(err));
            return 1;
        }
        DecompilePipeline pipe(games, reg.project->id, tools, options(settings));
        return finish(pipe.decompile(printer(), &g_cancel));
    }
    const auto project = games.find(a[2]);
    if (!project) {
        std::fprintf(stderr, "projet inconnu : %s\n", qPrintable(a[2]));
        return 1;
    }
    const Toolchain tools = Toolchain::locate(QCoreApplication::applicationDirPath(), &err);
    if (!err.isEmpty()) {
        std::fprintf(stderr, "%s\n", qPrintable(err));
        return 1;
    }
    if (cmd == QStringLiteral("build") || cmd == QStringLiteral("play")) {
        DecompilePipeline pipe(games, project->id, tools, options(settings));
        const int rc = finish(pipe.rebuild(settings.boolValue(QStringLiteral("games/verifyBeforePlay")), printer(), &g_cancel));
        if (rc != 0 || cmd == QStringLiteral("build")) return rc;
        const LaunchPlan plan = GameRunner(layout, tools).plan(*games.find(project->id));
        if (!plan.ok()) {
            std::fprintf(stderr, "%s\n", qPrintable(plan.error));
            return 1;
        }
        QProcess game;
        game.setProgram(plan.program);
        game.setArguments(plan.arguments);
        game.setProcessEnvironment(plan.environment);
        game.setStandardOutputFile(plan.logFile, QIODevice::Truncate);
        game.setProcessChannelMode(QProcess::MergedChannels);
        game.start();
        if (!game.waitForStarted(30000)) {
            std::fprintf(stderr, "lancement impossible : %s\n", qPrintable(game.errorString()));
            return 1;
        }
        out() << "jeu lancé (journal : " << plan.logFile << ")\n";
        out().flush();
        game.waitForFinished(-1);
        return game.exitCode();
    }
    return 2;
}
