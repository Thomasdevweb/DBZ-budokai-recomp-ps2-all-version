// FR : Processus externes en parallèle.
#include "core/ProcessRunner.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QProcess>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace dbzl {

ProcessRunner::ProcessRunner(QProcessEnvironment env, QFile* log, bool lowPriority)
    : env_(std::move(env)), log_(log), lowPriority_(lowPriority) {}

void ProcessRunner::logLine(const QString& s) {
    if (!log_ || !log_->isOpen()) return;
    log_->write(s.toUtf8());
    if (!s.endsWith(QLatin1Char('\n'))) log_->write("\n");
    log_->flush();
}

JobOutcome ProcessRunner::run(const std::vector<Job>& jobs, int parallel, const std::atomic_bool* cancel,
                              const std::function<void(std::size_t, qint64)>& onDone) {
    struct Slot {
        std::unique_ptr<QProcess> proc;
        std::size_t index = 0;
        QByteArray tail; // end of the output, for the error message
        QElapsedTimer timer;
    };
    JobOutcome out;
    std::vector<Slot> running;
    std::size_t next = 0;
    if (parallel < 1) parallel = 1;

    auto drain = [this](Slot& s) {
        const QByteArray b = s.proc->readAll();
        if (b.isEmpty()) return;
        if (log_ && log_->isOpen()) {
            log_->write(b);
            log_->flush();
        }
        s.tail += b;
        if (s.tail.size() > 4000) s.tail = s.tail.right(4000);
    };
    auto killAll = [&] {
        for (Slot& s : running) {
            s.proc->kill();
            s.proc->waitForFinished(5000);
        }
        running.clear();
    };

    while (next < jobs.size() || !running.empty()) {
        if (cancel && cancel->load()) {
            killAll();
            out.cancelled = true;
            out.error = QStringLiteral("annulé");
            logLine(QStringLiteral("-- annulé par l'utilisateur"));
            return out;
        }
        while (next < jobs.size() && int(running.size()) < parallel) {
            const Job& j = jobs[next];
            Slot s;
            s.index = next++;
            s.proc = std::make_unique<QProcess>();
            s.proc->setProcessChannelMode(QProcess::MergedChannels);
            s.proc->setProcessEnvironment(env_);
            if (!j.workingDir.isEmpty()) s.proc->setWorkingDirectory(j.workingDir);
#ifndef _WIN32
            if (lowPriority_) s.proc->setChildProcessModifier([] { (void)::nice(10); });
#endif
            s.proc->setProgram(j.argv.value(0));
            s.proc->setArguments(j.argv.mid(1));
            logLine(QStringLiteral("$ ") + j.argv.join(QLatin1Char(' ')));
            s.proc->start();
            s.timer.start();
            if (!s.proc->waitForStarted(30000)) {
                out.error = QStringLiteral("%1 : impossible de démarrer %2 (%3)").arg(j.label, j.argv.value(0), s.proc->errorString());
                logLine(out.error);
                killAll();
                return out;
            }
            running.push_back(std::move(s));
        }
        for (std::size_t i = 0; i < running.size();) {
            Slot& s = running[i];
            s.proc->waitForFinished(running.size() > 1 ? 10 : 50);
            drain(s);
            if (s.proc->state() != QProcess::NotRunning) {
                ++i;
                continue;
            }
            const Job& j = jobs[s.index];
            if (s.proc->exitStatus() != QProcess::NormalExit || s.proc->exitCode() != 0) {
                out.error = QStringLiteral("%1 : échec (code %2)\n%3")
                                .arg(j.label)
                                .arg(s.proc->exitStatus() == QProcess::NormalExit ? s.proc->exitCode() : -1)
                                .arg(QString::fromUtf8(s.tail).trimmed().right(1500));
                logLine(out.error);
                running.erase(running.begin() + std::ptrdiff_t(i));
                killAll();
                return out;
            }
            ++out.finished;
            const std::size_t done = s.index;
            const qint64 ms = s.timer.elapsed();
            running.erase(running.begin() + std::ptrdiff_t(i));
            if (onDone) onDone(done, ms);
        }
    }
    out.ok = true;
    return out;
}

} // namespace dbzl
