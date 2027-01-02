// FR : Paramètres du lanceur.
#include "core/SettingsManager.hpp"

#include "core/JsonFile.hpp"

#include <QFile>
#include <QThread>

#include <algorithm>

namespace dbzl {

namespace {
QJsonObject section(std::initializer_list<std::pair<const char*, QJsonValue>> items) {
    QJsonObject o;
    for (const auto& [k, v] : items) o.insert(QString::fromLatin1(k), v);
    return o;
}
} // namespace

QJsonObject SettingsManager::defaults() {
    QJsonObject d;
    d.insert(QStringLiteral("general"), section({{"language", QStringLiteral("auto")},
                                                 {"theme", QStringLiteral("dark")},
                                                 {"startWithSystem", false},
                                                 {"notifications", true},
                                                 {"checkUpdates", true}}));
    d.insert(QStringLiteral("games"), section({{"isoFolder", QString()},
                                               {"copyIsoIntoWorkspace", false}, // DEC-093: ISO referenced by path + SHA-256
                                               {"verifyBeforePlay", true},
                                               {"closeLauncherOnPlay", true}, // DEC-143: the launcher quits once the game runs
                                               {"japaneseOpening", true}, // DEC-212: in the European games, when both versions are decompiled
                                               {"reverifyExtracted", false}}));
    d.insert(QStringLiteral("performance"), section({{"threads", 0}, // 0 = automatic
                                                     {"memoryLimitMiB", 0}, // 0 = automatic
                                                     {"lowPriority", true},
                                                     {"cacheEnabled", true}}));
    d.insert(QStringLiteral("interface"), section({{"animations", true},
                                                   {"scalePercent", 100},
                                                   {"showTechnicalInfo", false},
                                                   {"lastProject", QString()}}));
    d.insert(QStringLiteral("advanced"), section({{"logLevel", QStringLiteral("info")},
                                                  {"developerMode", false},
                                                  {"gameDiagnostics", QStringLiteral("off")},
                                                  {"legacyLauncherShortcut", QStringLiteral("Ctrl+Shift+Alt+D+B")}}));
    return d;
}

QStringList SettingsManager::keys() {
    QStringList out;
    const QJsonObject d = defaults();
    for (auto s = d.begin(); s != d.end(); ++s) {
        const QJsonObject o = s.value().toObject();
        for (auto k = o.begin(); k != o.end(); ++k) out << s.key() + QLatin1Char('/') + k.key();
    }
    return out;
}

SettingsManager::SettingsManager(QString path) : path_(std::move(path)) { resetToDefaults(); }

void SettingsManager::resetToDefaults() {
    data_ = defaults();
    data_.insert(QStringLiteral("version"), kSchemaVersion);
}

bool SettingsManager::load(QString* error) {
    resetToDefaults();
    if (!QFile::exists(path_)) return true;
    const auto read = readJsonObject(path_, error);
    if (!read) return false;
    for (auto s = read->begin(); s != read->end(); ++s) {
        if (!s.value().isObject()) continue;
        QJsonObject target = data_.value(s.key()).toObject();
        const QJsonObject src = s.value().toObject();
        const QJsonObject def = defaults().value(s.key()).toObject();
        for (auto k = src.begin(); k != src.end(); ++k) {
            const QJsonValue dv = def.value(k.key());
            // known key: keep only a value of the expected type; unknown key: keep as is
            if (dv.isUndefined() || dv.type() == k.value().type()) target.insert(k.key(), k.value());
        }
        data_.insert(s.key(), target);
    }
    return true;
}

bool SettingsManager::save(QString* error) const { return writeJsonAtomic(path_, data_, error); }

QJsonValue SettingsManager::value(const QString& key) const {
    const qsizetype slash = key.indexOf(QLatin1Char('/'));
    if (slash <= 0) return QJsonValue(QJsonValue::Undefined);
    return data_.value(key.left(slash)).toObject().value(key.mid(slash + 1));
}

bool SettingsManager::setValue(const QString& key, const QJsonValue& v) {
    const qsizetype slash = key.indexOf(QLatin1Char('/'));
    if (slash <= 0) return false;
    const QString sec = key.left(slash), name = key.mid(slash + 1);
    const QJsonValue def = defaults().value(sec).toObject().value(name);
    if (def.isUndefined() || def.type() != v.type()) return false;
    QJsonObject o = data_.value(sec).toObject();
    o.insert(name, v);
    data_.insert(sec, o);
    return true;
}

int SettingsManager::effectiveThreads() const {
    int n = intValue(QStringLiteral("performance/threads"));
    if (n <= 0) n = std::max(1, QThread::idealThreadCount() - 1);
    return std::clamp(n, 1, 64);
}

} // namespace dbzl
