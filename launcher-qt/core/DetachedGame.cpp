// FR : Jeu lancé indépendamment du lanceur (DEC-143).
#include "core/DetachedGame.hpp"

#include "core/Lang.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

#ifdef Q_OS_ANDROID
#include "core/AndroidHost.hpp"
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#endif

namespace dbzl {

DetachedGame::~DetachedGame() {
#ifdef _WIN32
    if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
#endif
}

bool DetachedGame::scanForMarker(QByteArray& carry, const QByteArray& chunk) {
    const QByteArray marker(kReadyMarker);
    const QByteArray all = carry + chunk;
    const bool found = all.contains(marker);
    carry = all.right(marker.size() - 1);
    return found;
}

bool DetachedGame::start(const LaunchPlan& plan, const QString& workingDir, QString* error) {
    log_ = plan.logFile;
    QDir().mkpath(QFileInfo(log_).absolutePath());
    // the previous journal is kept; the new one starts empty so an old
    // "ready" line is never read as this start's
    const QString prev = QFileInfo(log_).absolutePath() + QLatin1Char('/') + QFileInfo(log_).completeBaseName() + QStringLiteral(".prev.log");
    QFile::remove(prev);
    if (QFileInfo::exists(log_) && !QFile::rename(log_, prev)) QFile::remove(log_);
    {
        QFile f(log_);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (error) *error = TR("journal du jeu impossible à créer : %1 (%2)").arg(log_, f.errorString());
            state_ = State::Exited;
            return false;
        }
    }

#ifdef Q_OS_ANDROID
    // DEC-203: the game is another activity, in its own process; it opens the
    // launcher again when the player leaves it (DEC-167)
    Q_UNUSED(workingDir);
    QProcessEnvironment genv = plan.environment;
    genv.insert(QStringLiteral("PS2_ANDROID_LOG"), log_);
    if (!android::startGame(plan.arguments, genv, error)) {
        state_ = State::Exited;
        return false;
    }
    state_ = State::Starting;
    return true;
#else
    QProcess p;
    p.setProgram(plan.program);
    p.setArguments(plan.arguments); // separate arguments, never a shell
    QProcessEnvironment env = plan.environment;
    env.insert(QStringLiteral("PS2_RUNNER_LOG"), log_);
    p.setProcessEnvironment(env);
    p.setWorkingDirectory(workingDir);
    // no pipe to the launcher: the game's output goes to its own journal
    p.setStandardInputFile(QProcess::nullDevice());
    p.setStandardOutputFile(QProcess::nullDevice());
    p.setStandardErrorFile(QProcess::nullDevice());
#ifdef _WIN32
    // ps2-game.exe is a console program: no console window
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) {
        a->flags &= ~DWORD(CREATE_NEW_CONSOLE | DETACHED_PROCESS);
        a->flags |= CREATE_NO_WINDOW;
    });
#endif
    qint64 pid = 0;
    if (!p.startDetached(&pid) || pid <= 0) {
        if (error) *error = TR("impossible de démarrer %1 (%2)").arg(plan.program, p.errorString());
        state_ = State::Exited;
        return false;
    }
    pid_ = pid;
#ifdef _WIN32
    handle_ = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
#endif
    state_ = State::Starting;
    return true;
#endif
}

bool DetachedGame::alive() {
#ifdef _WIN32
    if (!handle_) return true; // cannot watch it: never reported as failed
    if (WaitForSingleObject(static_cast<HANDLE>(handle_), 0) != WAIT_OBJECT_0) return true;
    DWORD code = 0;
    exitCode_ = GetExitCodeProcess(static_cast<HANDLE>(handle_), &code) ? int(code) : -1;
    return false;
#else
    // the detached game is not our child (Qt starts it through a second
    // fork): no exit status, only whether it still exists
    if (::kill(pid_t(pid_), 0) == 0 || errno == EPERM) return true;
    exitCode_ = -1;
    return false;
#endif
}

DetachedGame::State DetachedGame::poll(qint64 elapsedMs) {
    if (state_ != State::Starting) return state_;
#ifdef Q_OS_ANDROID
    // the memory is for the game: the launcher leaves as soon as Android has the request
    return elapsedMs < 400 ? state_ : state_ = State::Ready;
#endif
    QFile f(log_);
    if (f.open(QIODevice::ReadOnly)) {
        if (f.size() < logPos_) logPos_ = 0; // truncated by the game when it opened it
        if (f.seek(logPos_)) {
            const QByteArray chunk = f.read(1 << 20);
            logPos_ += chunk.size();
            if (scanForMarker(carry_, chunk)) return state_ = State::Ready;
        }
    }
    if (!alive()) return state_ = State::Exited;
    if (elapsedMs >= kAssumeReadyMs) return state_ = State::Ready;
    return state_;
}

QString DetachedGame::logTail(int maxBytes) const {
    QFile f(log_);
    if (!f.open(QIODevice::ReadOnly)) return {};
    if (f.size() > maxBytes) f.seek(f.size() - maxBytes);
    return QString::fromUtf8(f.readAll()).trimmed();
}

} // namespace dbzl
