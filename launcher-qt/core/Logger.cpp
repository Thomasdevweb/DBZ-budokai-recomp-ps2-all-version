// FR : Journal du lanceur.
#include "core/Logger.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMutexLocker>

#include <cstdio>

namespace dbzl {

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

bool Logger::open(const QString& dir, qint64 maxBytes) {
    QMutexLocker lock(&mutex_);
    if (file_.isOpen()) file_.close();
    if (!QDir().mkpath(dir)) return false;
    const QString path = dir + QStringLiteral("/launcher.log");
    if (QFileInfo(path).size() > maxBytes) {
        const QString old = dir + QStringLiteral("/launcher.1.log");
        QFile::remove(old);
        QFile::rename(path, old);
    }
    file_.setFileName(path);
    return file_.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
}

void Logger::close() {
    QMutexLocker lock(&mutex_);
    file_.close();
}

void Logger::setLevel(LogLevel level) {
    QMutexLocker lock(&mutex_);
    level_ = level;
}

LogLevel Logger::level() const {
    QMutexLocker lock(&mutex_);
    return level_;
}

QString Logger::filePath() const {
    QMutexLocker lock(&mutex_);
    return file_.isOpen() ? file_.fileName() : QString();
}

QString Logger::levelName(LogLevel level) {
    switch (level) {
    case LogLevel::Debug: return QStringLiteral("debug");
    case LogLevel::Info: return QStringLiteral("info");
    case LogLevel::Warning: return QStringLiteral("warning");
    case LogLevel::Error: return QStringLiteral("error");
    }
    return QStringLiteral("info");
}

LogLevel Logger::levelFromName(const QString& name, LogLevel fallback) {
    for (LogLevel l : {LogLevel::Debug, LogLevel::Info, LogLevel::Warning, LogLevel::Error})
        if (name.compare(levelName(l), Qt::CaseInsensitive) == 0) return l;
    return fallback;
}

void Logger::log(LogLevel level, const QString& category, const QString& message) {
    QMutexLocker lock(&mutex_);
    if (static_cast<int>(level) < static_cast<int>(level_)) return;
    const QString line = QStringLiteral("%1 [%2] %3: %4\n")
                             .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs), levelName(level),
                                  category, message);
    const QByteArray utf8 = line.toUtf8();
    if (file_.isOpen()) {
        file_.write(utf8);
        file_.flush();
    }
    if (level >= LogLevel::Warning || !file_.isOpen()) {
        std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stderr);
        std::fflush(stderr);
    }
}

} // namespace dbzl
