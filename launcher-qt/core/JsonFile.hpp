// FR : Lecture et écriture atomique des fichiers JSON (library.json, manifest.json…).
// Important files are written atomically: QSaveFile writes a temporary file
// in the same folder and renames it over the old one only after a successful
// flush, so a crash never leaves a half-written index.
#pragma once

#include <QJsonObject>
#include <QString>

#include <optional>

namespace dbzl {

// Object read from path; nullopt (and a message) if missing, unreadable or not a JSON object.
std::optional<QJsonObject> readJsonObject(const QString& path, QString* error = nullptr);
bool writeJsonAtomic(const QString& path, const QJsonObject& object, QString* error = nullptr);

} // namespace dbzl
