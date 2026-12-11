// FR : JSON lu en entier, écrit par fichier temporaire puis renommage.
#include "core/JsonFile.hpp"

#include <QFile>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>

namespace dbzl {

namespace {
constexpr qint64 kMaxJsonBytes = 64ll * 1024 * 1024; // an index or manifest never gets near this
}

std::optional<QJsonObject> readJsonObject(const QString& path, QString* error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("%1 : %2").arg(path, f.errorString());
        return std::nullopt;
    }
    if (f.size() > kMaxJsonBytes) {
        if (error) *error = QStringLiteral("%1 : fichier trop grand").arg(path);
        return std::nullopt;
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("%1 : JSON invalide (%2)").arg(path, pe.errorString());
        return std::nullopt;
    }
    return doc.object();
}

bool writeJsonAtomic(const QString& path, const QJsonObject& object, QString* error) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("%1 : %2").arg(path, f.errorString());
        return false;
    }
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (f.write(bytes) != bytes.size() || !f.commit()) {
        if (error) *error = QStringLiteral("%1 : écriture impossible (%2)").arg(path, f.errorString());
        f.cancelWriting();
        return false;
    }
    return true;
}

} // namespace dbzl
