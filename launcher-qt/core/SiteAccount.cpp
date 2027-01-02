// FR : Compte du site (DEC-217).
#include "core/SiteAccount.hpp"

#include "core/JsonFile.hpp"
#include "core/Lang.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QSysInfo>

#ifdef Q_OS_WIN
#include <windows.h>

#include <dpapi.h>
#endif

namespace dbzl {

namespace {
constexpr qsizetype kMaxMods = 2000;

// Windows: readable by this Windows account only, so a copied portable folder
// does not carry the key. Elsewhere the file is readable by its owner only.
QByteArray protect(const QByteArray& plain) {
#ifdef Q_OS_WIN
    DATA_BLOB in{DWORD(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.constData()))}, out{};
    if (!CryptProtectData(&in, L"Opendbzdc", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    const QByteArray r(reinterpret_cast<const char*>(out.pbData), qsizetype(out.cbData));
    LocalFree(out.pbData);
    return r;
#else
    return plain;
#endif
}

QByteArray unprotect(const QByteArray& kept) {
#ifdef Q_OS_WIN
    DATA_BLOB in{DWORD(kept.size()), reinterpret_cast<BYTE*>(const_cast<char*>(kept.constData()))}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    const QByteArray r(reinterpret_cast<const char*>(out.pbData), qsizetype(out.cbData));
    LocalFree(out.pbData);
    return r;
#else
    return kept;
#endif
}

bool sha(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[0-9a-f]{64}$"));
    return re.match(s).hasMatch();
}
} // namespace

SiteAccount::SiteAccount(QString file) : file_(std::move(file)) {
    const auto o = readJsonObject(file_);
    if (!o) return;
    const QString t = QString::fromLatin1(unprotect(QByteArray::fromBase64(o->value(QStringLiteral("key")).toString().toLatin1())));
    if (validToken(t)) {
        token_ = t;
        user_ = o->value(QStringLiteral("user")).toString();
    }
    const QJsonObject mods = o->value(QStringLiteral("mods")).toObject();
    for (auto it = mods.begin(); it != mods.end(); ++it) {
        const QJsonObject m = it.value().toObject();
        SiteModState s;
        if (const QJsonValue a = m.value(QStringLiteral("active")); a.isBool()) s.active = a.toBool();
        s.sha256 = m.value(QStringLiteral("sha256")).toString();
        mods_.insert(it.key(), s);
    }
}

bool SiteAccount::save(QString* error) const {
    QJsonObject o, mods;
    if (!token_.isEmpty()) {
        const QByteArray kept = protect(token_.toLatin1());
        if (kept.isEmpty()) {
            if (error) *error = TR("la clé du compte n'a pas pu être protégée");
            return false;
        }
        o.insert(QStringLiteral("key"), QString::fromLatin1(kept.toBase64()));
        o.insert(QStringLiteral("user"), user_);
    }
    for (auto it = mods_.begin(); it != mods_.end(); ++it) {
        QJsonObject m;
        if (it->active) m.insert(QStringLiteral("active"), *it->active);
        if (!it->sha256.isEmpty()) m.insert(QStringLiteral("sha256"), it->sha256);
        mods.insert(it.key(), m);
    }
    o.insert(QStringLiteral("mods"), mods);
#ifndef Q_OS_WIN
    // the file must never be readable by others, even for a moment: an empty
    // one gets the rights first, and the atomic replacement keeps them
    if (QFile f(file_); !f.exists() && f.open(QIODevice::WriteOnly)) f.close();
    QFile::setPermissions(file_, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    return writeJsonAtomic(file_, o, error);
}

bool SiteAccount::connect(const QString& token, const QString& user, QString* error) {
    if (!validToken(token)) {
        if (error) *error = TR("réponse du site illisible");
        return false;
    }
    token_ = token;
    user_ = user;
    // another account has made other choices; what was installed from the site stays known
    for (SiteModState& s : mods_) s.active.reset();
    return save(error);
}

bool SiteAccount::disconnect(QString* error) {
    token_.clear();
    user_.clear();
    for (SiteModState& s : mods_) s.active.reset();
    return save(error);
}

bool SiteAccount::setMod(const QString& id, const SiteModState& s, QString* error) {
    mods_.insert(id, s);
    return save(error);
}

bool SiteAccount::validToken(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^odbz_[0-9a-f]{64}$"));
    return re.match(s).hasMatch();
}

std::optional<SiteLink> SiteAccount::parseLink(const QByteArray& json, const QString& site) {
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    static const QRegularExpression code(QStringLiteral("^[A-Z]{4}-[A-Z]{4}$"));
    SiteLink l;
    l.device = o.value(QStringLiteral("device_code")).toString();
    l.code = o.value(QStringLiteral("user_code")).toString();
    l.url = o.value(QStringLiteral("verification_url_complete")).toString();
    l.seconds = qBound(60, o.value(QStringLiteral("expires_in")).toInt(900), 3600);
    l.interval = qBound(1, o.value(QStringLiteral("interval")).toInt(3), 30);
    // the browser is only ever sent to the site itself
    if (!sha(l.device) || !code.match(l.code).hasMatch() || !l.url.startsWith(site + QLatin1Char('/'))) return std::nullopt;
    return l;
}

std::optional<QList<SiteMod>> SiteAccount::parseMods(const QByteArray& json, const QString& site) {
    const QJsonValue v = QJsonDocument::fromJson(json).object().value(QStringLiteral("mods"));
    if (!v.isArray() || v.toArray().size() > kMaxMods) return std::nullopt;
    static const QRegularExpression id(QStringLiteral("^[a-z0-9._-]{1,64}$"));
    QList<SiteMod> out;
    QSet<QString> seen;
    for (const QJsonValue& e : v.toArray()) {
        const QJsonObject o = e.toObject();
        auto text = [&o](const char* k) { return o.value(QLatin1String(k)).toString(); };
        SiteMod m{text("id"), text("name"), text("version"), text("author"), text("description"), text("game"), text("sha256"), text("url"),
                  qint64(o.value(QStringLiteral("size")).toDouble()), std::nullopt};
        if (const QJsonValue a = o.value(QStringLiteral("active")); a.isBool()) m.active = a.toBool();
        // the id becomes a file name; the archive comes from the site only
        if (!id.match(m.id).hasMatch() || m.id.startsWith(QLatin1Char('.')) || m.id.endsWith(QLatin1Char('.')) || seen.contains(m.id)) continue;
        if (m.name.isEmpty() || !sha(m.sha256) || m.size <= 0 || !m.url.startsWith(site + QLatin1Char('/'))) continue;
        seen.insert(m.id);
        out << m;
    }
    return out;
}

SiteModStep SiteAccount::step(const SiteMod& onSite, std::optional<bool> here, const SiteModState& known) {
    if (here && !known.sha256.isEmpty() && known.sha256 != onSite.sha256) return SiteModStep::Replace;
    const bool on = here.value_or(false);
    if (known.active && on != *known.active) return onSite.active == on ? SiteModStep::None : SiteModStep::Tell;
    if (!onSite.active || onSite.active == known.active || *onSite.active == on) return SiteModStep::None;
    if (!here) return SiteModStep::Install;
    return *onSite.active ? SiteModStep::SwitchOn : SiteModStep::SwitchOff;
}

bool SiteAccount::checkArchive(const QString& path, const SiteMod& m, QString* error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() != m.size) {
        if (error) *error = TR("téléchargement incomplet");
        return false;
    }
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f) || QString::fromLatin1(h.result().toHex()) != m.sha256) {
        if (error) *error = TR("l'empreinte SHA-256 ne correspond pas à celle du site : le mod n'est pas installé");
        return false;
    }
    return true;
}

QByteArray SiteAccount::trophiesBody(const QHash<QString, QDateTime>& earned) {
    QJsonObject e;
    for (auto it = earned.begin(); it != earned.end(); ++it)
        e.insert(it.key(), it.value().toUTC().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ssZ")));
    return QJsonDocument(QJsonObject{{QStringLiteral("earned"), e}}).toJson(QJsonDocument::Compact);
}

QString SiteAccount::deviceName() {
    if (qEnvironmentVariable("SteamDeck") == QStringLiteral("1")) return QStringLiteral("Steam Deck");
#ifdef Q_OS_WIN
    return QStringLiteral("PC Windows ") + QSysInfo::productVersion();
#else
    return QStringLiteral("PC ") + QSysInfo::prettyProductName();
#endif
}

} // namespace dbzl
