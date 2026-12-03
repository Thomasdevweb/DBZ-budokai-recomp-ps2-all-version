// FR : Paramètres du lanceur (settings.json), valeurs par défaut, sauvegarde atomique.
// Settings are grouped by the categories of the Settings page (general,
// games, performance, interface, advanced). Every key has a default and a
// type; values of the wrong type read from the file are ignored (the default
// is kept), unknown keys are kept as they are so a newer version's settings
// survive a downgrade.
#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace dbzl {

class SettingsManager {
public:
    static constexpr int kSchemaVersion = 1;

    explicit SettingsManager(QString path);

    // Reads the file; missing file = defaults (true). False + error if it
    // exists but is unreadable: defaults are used and the file is NOT
    // overwritten until save() is called explicitly.
    bool load(QString* error = nullptr);
    bool save(QString* error = nullptr) const;
    void resetToDefaults();

    // "section/key", e.g. "performance/threads". Unknown keys return an undefined value.
    QJsonValue value(const QString& key) const;
    // False if the key is unknown or the type differs from its default's.
    bool setValue(const QString& key, const QJsonValue& v);

    bool boolValue(const QString& key) const { return value(key).toBool(); }
    int intValue(const QString& key) const { return value(key).toInt(); }
    QString stringValue(const QString& key) const { return value(key).toString(); }

    static QJsonObject defaults();
    static QStringList keys();
    // Worker threads for heavy jobs: performance/threads, 0 = logical CPUs
    // minus one (at least 1), clamped to [1, 64].
    int effectiveThreads() const;

private:
    QString path_;
    QJsonObject data_; // {section: {key: value}}
};

} // namespace dbzl
