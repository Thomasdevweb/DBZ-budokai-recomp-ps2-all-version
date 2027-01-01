// FR : Trophées des trois jeux.
#include "core/TrophyManager.hpp"

#include "core/VersionInstall.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

static void dbzlInitCoreResources() { Q_INIT_RESOURCE(core); }

namespace dbzl {

namespace {
constexpr qint64 kMaxFile = 64 * 1024; // a few dozen short lines; anything bigger is not ours

std::optional<TrophyGrade> gradeFrom(const QString& s) {
    if (s == QLatin1String("bronze")) return TrophyGrade::Bronze;
    if (s == QLatin1String("silver")) return TrophyGrade::Silver;
    if (s == QLatin1String("gold")) return TrophyGrade::Gold;
    if (s == QLatin1String("platinum")) return TrophyGrade::Platinum;
    return std::nullopt;
}
} // namespace

TrophyManager TrophyManager::builtin() {
    dbzlInitCoreResources();
    QFile f(QStringLiteral(":/dbzl/trophies.json"));
    if (!f.open(QIODevice::ReadOnly)) return {};
    return fromJson(f.readAll()).value_or(TrophyManager{});
}

std::optional<TrophyManager> TrophyManager::fromJson(const QByteArray& json, QString* error) {
    auto fail = [error](const QString& m) {
        if (error) *error = m;
        return std::nullopt;
    };
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (!doc.isObject()) return fail(pe.errorString());
    TrophyManager m;
    QSet<QString> ids;
    for (const QJsonValue& v : doc.object().value(QStringLiteral("trophies")).toArray()) {
        const QJsonObject o = v.toObject();
        Trophy t;
        t.id = o.value(QStringLiteral("id")).toString();
        t.gameId = o.value(QStringLiteral("game")).toString();
        t.icon = o.value(QStringLiteral("icon")).toString();
        t.name = o.value(QStringLiteral("name")).toString();
        t.text = o.value(QStringLiteral("text")).toString();
        const auto grade = gradeFrom(o.value(QStringLiteral("grade")).toString());
        if (t.id.isEmpty() || t.gameId.isEmpty() || t.name.isEmpty() || t.text.isEmpty() || !grade)
            return fail(QStringLiteral("trophée incomplet : %1").arg(t.id));
        if (ids.contains(t.id)) return fail(QStringLiteral("trophée en double : %1").arg(t.id));
        ids.insert(t.id);
        t.grade = *grade;
        m.all_ << t;
    }
    if (m.all_.isEmpty()) return fail(QStringLiteral("aucun trophée"));
    return m;
}

QList<Trophy> TrophyManager::of(const QString& gameId) const {
    QList<Trophy> out;
    for (const Trophy& t : all_)
        if (t.gameId == gameId) out << t;
    return out;
}

QStringList TrophyManager::games() const {
    QStringList out;
    for (const Trophy& t : all_)
        if (!out.contains(t.gameId)) out << t.gameId;
    return out;
}

QHash<QString, QDateTime> TrophyManager::parse(const QByteArray& text) {
    QHash<QString, QDateTime> out;
    for (const QByteArray& raw : text.split('\n')) {
        const QList<QByteArray> w = raw.simplified().split(' ');
        if (w.size() != 2) continue;
        const QDateTime when = QDateTime::fromString(QString::fromLatin1(w[1]), Qt::ISODate);
        if (when.isValid() && !out.contains(QString::fromLatin1(w[0]))) out.insert(QString::fromLatin1(w[0]), when);
    }
    return out;
}

QHash<QString, QDateTime> TrophyManager::obtained(const QString& gameId, const GameCatalog& catalog, const DataLayout& layout) const {
    QHash<QString, QDateTime> found;
    for (const CatalogVersion& v : catalog.versions()) {
        if (v.gameId != gameId || v.folder.isEmpty()) continue;
        QFile f(versionPaths(layout, v.folder).save + QStringLiteral("/trophies.txt"));
        if (!f.open(QIODevice::ReadOnly) || f.size() > kMaxFile) continue;
        const auto one = parse(f.readAll());
        for (auto it = one.begin(); it != one.end(); ++it)
            if (!found.contains(it.key()) || it.value() < found.value(it.key())) found.insert(it.key(), it.value()); // won first
    }
    // only this game's trophies, and the platinum deduced, never read
    QHash<QString, QDateTime> out;
    QString platinum;
    QDateTime last;
    bool all = true;
    for (const Trophy& t : of(gameId)) {
        if (t.grade == TrophyGrade::Platinum) {
            platinum = t.id;
            continue;
        }
        const QDateTime when = found.value(t.id);
        if (!when.isValid()) {
            all = false;
            continue;
        }
        out.insert(t.id, when);
        if (!last.isValid() || when > last) last = when;
    }
    if (all && !platinum.isEmpty() && last.isValid()) out.insert(platinum, last);
    return out;
}

} // namespace dbzl
