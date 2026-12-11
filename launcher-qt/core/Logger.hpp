// FR : Journal du lanceur (fichier + console), utilisable depuis plusieurs threads.
#pragma once

#include <QFile>
#include <QMutex>
#include <QString>

namespace dbzl {

enum class LogLevel { Debug = 0, Info = 1, Warning = 2, Error = 3 };

class Logger {
public:
    static Logger& instance();

    // Opens <dir>/launcher.log in append mode; when it exceeds maxBytes it is
    // renamed launcher.1.log (one previous file kept). False if not writable:
    // messages then only go to stderr.
    bool open(const QString& dir, qint64 maxBytes = 5ll * 1024 * 1024);
    void close();
    void setLevel(LogLevel level);
    LogLevel level() const;
    QString filePath() const;

    void log(LogLevel level, const QString& category, const QString& message);
    void debug(const QString& c, const QString& m) { log(LogLevel::Debug, c, m); }
    void info(const QString& c, const QString& m) { log(LogLevel::Info, c, m); }
    void warning(const QString& c, const QString& m) { log(LogLevel::Warning, c, m); }
    void error(const QString& c, const QString& m) { log(LogLevel::Error, c, m); }

    static QString levelName(LogLevel level);
    static LogLevel levelFromName(const QString& name, LogLevel fallback = LogLevel::Info);

private:
    Logger() = default;
    mutable QMutex mutex_;
    QFile file_;
    LogLevel level_ = LogLevel::Info;
};

} // namespace dbzl
