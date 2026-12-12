// FR : Lancement du jeu détaché du lanceur (DEC-143) : le jeu démarre, on vérifie qu'il tourne, puis le lanceur se ferme.
// The game (ps2-game) is started as an independent process: it writes its own
// journal (PS2_RUNNER_LOG), loads its own resources and is never killed when
// the launcher quits. The launcher only watches the start: the journal line
// written once the game window is open (kReadyMarker), or the process ending
// first (failed start: exit code and end of the journal are shown).
// No Qt Widgets here (DEC-093: core/ stays without interface).
#pragma once

#include "core/GameRunner.hpp"

#include <QByteArray>
#include <QString>

namespace dbzl {

class DetachedGame {
public:
    enum class State { NotStarted, Starting, Ready, Exited };

    // written by ps2_runner.c right after the game window is created
    // ("runner: presentation vulkan"), whatever the display settings
    static constexpr const char* kReadyMarker = "runner: presentation ";
    // still running after this long without the marker: considered started
    // (an old ps2-game without PS2_RUNNER_LOG writes no journal)
    static constexpr int kAssumeReadyMs = 45000;

    DetachedGame() = default;
    ~DetachedGame(); // closes the process handle; never stops the game
    DetachedGame(const DetachedGame&) = delete;
    DetachedGame& operator=(const DetachedGame&) = delete;

    // Starts plan.program detached in workingDir; the journal goes to
    // plan.logFile through PS2_RUNNER_LOG (the previous one is kept as
    // <name>.prev.log). false + *error if it could not be started.
    bool start(const LaunchPlan& plan, const QString& workingDir, QString* error);

    // Non-blocking; call regularly (a few times per second).
    State poll(qint64 elapsedMs);

    qint64 pid() const { return pid_; }
    int exitCode() const { return exitCode_; } // -1: unknown (Linux: a detached process gives none)
    QString logFile() const { return log_; }
    QString logTail(int maxBytes = 4000) const;

    // Pure (tests): looks for the marker in `chunk`, also across the end of
    // the previous chunk (`carry`, updated: last bytes kept for the next call).
    static bool scanForMarker(QByteArray& carry, const QByteArray& chunk);

private:
    bool alive(); // updates exitCode_ when the process has ended
    State state_ = State::NotStarted;
    qint64 pid_ = 0;
    int exitCode_ = -1;
    QString log_;
    qint64 logPos_ = 0;
    QByteArray carry_;
    void* handle_ = nullptr; // Windows: process handle (exit code, no PID reuse)
};

} // namespace dbzl
