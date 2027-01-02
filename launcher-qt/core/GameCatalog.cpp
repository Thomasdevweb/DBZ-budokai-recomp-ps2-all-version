// FR : Catalogue des jeux connus.
#include "core/GameCatalog.hpp"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

// the resources live in a static library: register them explicitly (outside any namespace)
static void dbzlInitCoreResources() { Q_INIT_RESOURCE(core); }

namespace dbzl {

namespace {
const QRegularExpression& serialPattern() {
    static const QRegularExpression re(QStringLiteral("^[A-Z]{4}-[0-9]{5}$"));
    return re;
}
// DEC-139: GameCube discs are named by their game code (4) + maker (2), e.g. GD7E70
const QRegularExpression& gameCubePattern() {
    static const QRegularExpression re(QStringLiteral("^[A-Z0-9]{6}$"));
    return re;
}
} // namespace

std::optional<GameCatalog> GameCatalog::fromJson(const QByteArray& json, QString* error) {
    auto fail = [error](const QString& m) {
        if (error) *error = m;
        return std::nullopt;
    };
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) return fail(QStringLiteral("catalogue : JSON invalide"));
    const QJsonObject root = doc.object();
    QHash<QString, QString> titles;
    for (const QJsonValue& g : root.value(QStringLiteral("games")).toArray()) {
        const QString id = g.toObject().value(QStringLiteral("id")).toString();
        const QString title = g.toObject().value(QStringLiteral("title")).toString();
        if (id.isEmpty() || title.isEmpty()) return fail(QStringLiteral("catalogue : jeu sans id ou titre"));
        titles.insert(id, title);
    }
    GameCatalog cat;
    for (const QJsonValue& v : root.value(QStringLiteral("versions")).toArray()) {
        const QJsonObject o = v.toObject();
        CatalogVersion cv;
        cv.serial = o.value(QStringLiteral("serial")).toString();
        cv.gameId = o.value(QStringLiteral("game")).toString();
        const bool gameCube = o.value(QStringLiteral("platform")).toString() == QStringLiteral("gamecube");
        if (!(gameCube ? gameCubePattern() : serialPattern()).match(cv.serial).hasMatch()) return fail(QStringLiteral("catalogue : serial invalide « %1 »").arg(cv.serial));
        if (!titles.contains(cv.gameId)) return fail(QStringLiteral("catalogue : jeu inconnu « %1 »").arg(cv.gameId));
        for (const CatalogVersion& other : cat.versions_)
            if (other.serial == cv.serial) return fail(QStringLiteral("catalogue : serial en double %1").arg(cv.serial));
        cv.title = titles.value(cv.gameId);
        cv.localTitle = o.value(QStringLiteral("localTitle")).toString();
        cv.platform = o.value(QStringLiteral("platform")).toString();
        cv.region = o.value(QStringLiteral("region")).toString();
        cv.edition = o.value(QStringLiteral("edition")).toString();
        cv.verified = o.value(QStringLiteral("verified")).toBool();
        cv.folder = o.value(QStringLiteral("folder")).toString();
        cv.windowTitle = o.value(QStringLiteral("windowTitle")).toString();
        for (const QJsonValue& n : o.value(QStringLiteral("variants")).toArray()) cv.variants << n.toString();
        cv.legacyData = o.value(QStringLiteral("legacyData")).toBool();
        if (!cv.folder.isEmpty() && !validFolder(cv.folder)) return fail(QStringLiteral("catalogue : dossier invalide pour %1").arg(cv.serial));
        for (const CatalogVersion& other : cat.versions_)
            if (!cv.folder.isEmpty() && other.folder.compare(cv.folder, Qt::CaseInsensitive) == 0)
                return fail(QStringLiteral("catalogue : dossier en double %1").arg(cv.folder));
        const QString support = o.value(QStringLiteral("support")).toString();
        if (support == QStringLiteral("playable")) cv.support = SupportLevel::Playable;
        else if (support == QStringLiteral("experimental")) cv.support = kExperimentalOffered ? SupportLevel::Experimental : SupportLevel::Recognized;
        else if (support == QStringLiteral("recognized")) cv.support = SupportLevel::Recognized;
        else return fail(QStringLiteral("catalogue : prise en charge inconnue pour %1").arg(cv.serial));
        for (const QJsonValue& h : o.value(QStringLiteral("sha256")).toArray()) {
            const QString hex = h.toString().toLower();
            if (hex.size() != 64 || hex.contains(QRegularExpression(QStringLiteral("[^0-9a-f]"))))
                return fail(QStringLiteral("catalogue : SHA-256 invalide pour %1").arg(cv.serial));
            cv.knownSha256 << hex;
        }
        cv.program = o.value(QStringLiteral("program")).toString().toLower();
        cat.versions_ << cv;
    }
    return cat;
}

GameCatalog GameCatalog::builtin() {
    dbzlInitCoreResources();
    QFile f(QStringLiteral(":/dbzl/games.json"));
    if (!f.open(QIODevice::ReadOnly)) return {};
    auto cat = fromJson(f.readAll());
    return cat ? *cat : GameCatalog{};
}

std::optional<CatalogVersion> GameCatalog::find(const QString& serial) const {
    for (const CatalogVersion& v : versions_)
        if (v.serial.compare(serial, Qt::CaseInsensitive) == 0) return v;
    return std::nullopt;
}

bool GameCatalog::addKnownDump(const QString& serial, const QString& sha256) {
    for (CatalogVersion& v : versions_)
        if (v.serial.compare(serial, Qt::CaseInsensitive) == 0) {
            v.knownSha256 << sha256;
            return true;
        }
    return false;
}

bool GameCatalog::validFolder(const QString& folder) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]+(/[A-Za-z0-9_-]+){0,3}$"));
    return re.match(folder).hasMatch();
}

QString GameCatalog::regionFromSerial(const QString& serial) {
    const QString p = serial.left(4).toUpper();
    static const QHash<QString, QString> regions = {
        {QStringLiteral("SLPS"), QStringLiteral("Japon")},      {QStringLiteral("SLPM"), QStringLiteral("Japon")},
        {QStringLiteral("SCPS"), QStringLiteral("Japon")},      {QStringLiteral("SCPM"), QStringLiteral("Japon")},
        {QStringLiteral("SLAJ"), QStringLiteral("Asie")},       {QStringLiteral("SCAJ"), QStringLiteral("Asie")},
        {QStringLiteral("SLUS"), QStringLiteral("États-Unis")}, {QStringLiteral("SCUS"), QStringLiteral("États-Unis")},
        {QStringLiteral("SLES"), QStringLiteral("Europe")},     {QStringLiteral("SCES"), QStringLiteral("Europe")},
        {QStringLiteral("SLED"), QStringLiteral("Europe")},     {QStringLiteral("SCED"), QStringLiteral("Europe")},
        {QStringLiteral("SLKA"), QStringLiteral("Corée")},      {QStringLiteral("SCKA"), QStringLiteral("Corée")},
        {QStringLiteral("SCCS"), QStringLiteral("Chine")},
    };
    return regions.value(p);
}

QString GameCatalog::regionCode(const QString& serial) {
    static const QHash<QString, QString> codes = {
        {QStringLiteral("Japon"), QStringLiteral("jp")},  {QStringLiteral("Asie"), QStringLiteral("asia")},
        {QStringLiteral("États-Unis"), QStringLiteral("us")}, {QStringLiteral("Europe"), QStringLiteral("eu")},
        {QStringLiteral("Corée"), QStringLiteral("kr")},  {QStringLiteral("Chine"), QStringLiteral("cn")},
    };
    return codes.value(regionFromSerial(serial));
}

QString GameCatalog::supportName(SupportLevel s) {
    switch (s) {
    case SupportLevel::Playable: return QStringLiteral("playable");
    case SupportLevel::Experimental: return QStringLiteral("experimental");
    case SupportLevel::Recognized: return QStringLiteral("recognized");
    case SupportLevel::Unknown: return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}

} // namespace dbzl
