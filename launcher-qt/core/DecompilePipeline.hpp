// FR : Chaîne DÉCOMPILER (7 étapes réelles) et reconstruction incrémentale avant JOUER.
//
//   1/7 Vérification de l'ISO       SHA-256 identique à celui du projet, structure PS2
//   2/7 Analyse du système de fichiers  liste ISO 9660 -> reports/filesystem.json, espace disque
//   3/7 Extraction des données      fichiers du disque -> extracted/files/ (lecture par LBA
//                                   croissant, SHA-256 par fichier, reprise par journal)
//   4/7 Analyse des exécutables     ELF, modules IOP, archives AFS -> reports/analysis.json,
//                                   formats non reconnus -> reports/unknown_formats.json (conservés tels quels)
//   5/7 Traduction statique du code ps2-recomp + ps2-vurecomp -> source/ (C modifiable)
//   6/7 Compilation native          unités C -> build/obj/, seules les unités changées
//   7/7 Vérification finale         édition de liens, ps2-game --check-lib, game.so en place
//
// Every finished step is written to manifest.json; an interrupted run
// (cancel, crash) resumes at the first unfinished step. Generated sources are
// never overwritten once the translation step is done: they belong to the
// player, who may edit them; JOUER recompiles only what changed.
//
// Runs synchronously: call it from a worker thread.
#pragma once

#include "core/DataLayout.hpp"
#include "core/GameManager.hpp"
#include "core/Toolchain.hpp"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

namespace dbzl {

struct PipelineProgress {
    int step = 0;        // 1-based
    int stepCount = 7;
    QString stepTitle;   // "Extraction des données"
    QString detail;      // current file or operation
    double stepFraction = 0;   // 0..1 of the current step, from real counts
    double globalFraction = 0; // weighted by the measured cost of each step (see kStepWeights)
    qint64 bytesDone = 0, bytesTotal = 0;
    int itemsDone = 0, itemsTotal = 0; // files or compilation units
    qint64 elapsedMs = 0;
    double bytesPerSecond = 0; // 0 when the step does not move bytes
    int warnings = 0;
    bool skipped = false; // step already done in a previous run
};

struct PipelineResult {
    enum class Status { Succeeded, Failed, Cancelled } status = Status::Failed;
    QString message;
    QStringList warnings;
    int unitsCompiled = 0, unitsReused = 0;
    QStringList modifiedSources; // sources that differ from what the translation produced
};

struct PipelineOptions {
    int threads = 1;
    bool lowPriority = true;
    bool reverifyExtracted = false; // recompute the SHA-256 of files already extracted
    qint64 bufferBytes = 4 * 1024 * 1024;
    bool useHashCache = true;
#ifdef Q_OS_ANDROID
    // DEC-203: the game reads the ISO itself; a second copy of its files would
    // take 4 GB of the phone's storage. Nothing else uses them.
    bool copyDiscFiles = false;
#else
    bool copyDiscFiles = true;
#endif
    // Translation split (parallel compilation granularity). Measured on the
    // development PC (12 threads, gcc -O2): 16/6 -> 92 s, 16/12 -> 86 s,
    // 16/18 -> 85 s, 24/24 -> 88 s; one VU1 unit of 6 parts peaks at 0.94 GB
    // of RAM, 12 parts halve it.
    int moduleParts = 16;
    int vuParts = 12;
};

class SettingsManager;
// Options from the Settings page: threads (performance/threads), RAM limit
// (performance/memoryLimitMiB: at most one compilation per ~600 MiB),
// priority, cache, re-verification of extracted files on resume.
PipelineOptions pipelineOptionsFrom(const SettingsManager& s);

// DEC-218: the game was translated by an older launcher and lacks a code
// variant of the catalogue (60 pictures per second in the European versions).
// It still plays; decompile() translates it again.
bool translationOutdated(const Project& project, const GameCatalog& catalog);

class DecompilePipeline {
public:
    using ProgressFn = std::function<void(const PipelineProgress&)>;

    DecompilePipeline(GameManager& games, QString projectId, Toolchain tools, PipelineOptions options);

    // DÉCOMPILER: steps 1 to 7, resuming after the last finished step.
    PipelineResult decompile(const ProgressFn& progress, const std::atomic_bool* cancel);
    // Before JOUER: checks the ISO (optional), recompiles changed units, links and checks.
    PipelineResult rebuild(bool verifyIso, const ProgressFn& progress, const std::atomic_bool* cancel);

    static QStringList stepTitles();

private:
    struct Ctx;
    bool stepVerify(Ctx& c);
    bool stepFilesystem(Ctx& c);
    bool stepExtract(Ctx& c);
    bool stepAnalysis(Ctx& c);
    bool stepTranslate(Ctx& c);
    bool stepCompile(Ctx& c);
    bool stepFinal(Ctx& c);
    bool runSteps(Ctx& c, int first, int last);
    PipelineResult execute(bool full, bool verifyIso, const ProgressFn& progress, const std::atomic_bool* cancel);

    GameManager& games_;
    QString id_;
    Toolchain tools_;
    PipelineOptions opt_;
};

} // namespace dbzl
