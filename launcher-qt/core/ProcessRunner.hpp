// FR : Lancement des outils externes (arguments séparés, jamais de shell), en parallèle, avec annulation.
// Used from a worker thread without an event loop: everything relies on
// QProcess::waitFor*, polled in small slices so cancellation stays quick.
#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

class QFile;
class QProcess;

namespace dbzl {

struct Job {
    QString label;      // for logs and errors ("compilation de module.3.c")
    QStringList argv;   // argv[0] = program; never passed to a shell
    QString workingDir; // empty = inherit
};

struct JobOutcome {
    bool ok = false;
    bool cancelled = false;
    QString error;     // first failure, with the end of the tool's output
    int finished = 0;  // jobs that ended successfully
};

class ProcessRunner {
public:
    ProcessRunner(QProcessEnvironment env, QFile* log, bool lowPriority);

    // Runs the jobs with at most `parallel` at once; stops at the first
    // failure (the others are killed). onDone(index, milliseconds) after each success.
    JobOutcome run(const std::vector<Job>& jobs, int parallel, const std::atomic_bool* cancel,
                   const std::function<void(std::size_t, qint64)>& onDone = {});

    // Memory guard (2026-12-12 audit): a second, third... job starts only while
    // the system still has reserveMiB + perJobMiB available (lc_memory_allows_job);
    // the first job always starts. 0 = no guard.
    void setMemoryGuard(quint64 perJobMiB, quint64 reserveMiB) {
        perJobMiB_ = perJobMiB;
        reserveMiB_ = reserveMiB;
    }
    int memoryWaits() const { return memoryWaits_; } // times a job was held back

private:
    void logLine(const QString& s);
    QProcessEnvironment env_;
    QFile* log_;
    bool lowPriority_;
    quint64 perJobMiB_ = 0, reserveMiB_ = 0;
    int memoryWaits_ = 0;
};

} // namespace dbzl
