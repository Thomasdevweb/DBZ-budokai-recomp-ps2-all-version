// FR : Mods dans DBZ Studio : même analyse que le jeu (ps2_mod_parse, ps2_mods_scan), écriture de mod.json et mods.ini (DEC-101).
#include "mod_store.h"

extern "C" {
#include "platform/ps2_mods_scan.h"
#include "runtime/ps2_mods.h"
}

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

namespace {

QJsonValue numberOrText(const QString& s) {
    // addresses and values are written as text ("0x..." or decimal): the
    // game's parser reads both; an f32 value must be a JSON number
    bool ok = false;
    double d = s.toDouble(&ok);
    if (ok && (s.contains(QLatin1Char('.')) || s.contains(QLatin1Char('e')) || s.contains(QLatin1Char('E')))) return d;
    return s.trimmed();
}

QString text(const QJsonValue& v) {
    if (v.isString()) return v.toString();
    if (v.isDouble()) {
        double d = v.toDouble();
        if (d == static_cast<double>(static_cast<qint64>(d)) && d >= 0) return QString::number(static_cast<qint64>(d));
        return QString::number(d, 'g', 9);
    }
    if (v.isBool()) return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    return {};
}

struct ModList {
    std::vector<Ps2Mod> mods = std::vector<Ps2Mod>(PS2_MODS_MAX);
    uint32_t n = 0;
    ~ModList() {
        for (uint32_t i = 0; i < n; ++i) ps2_mod_free(&mods[i]);
    }
};

void scan(const QString& dir, const QString& statePath, ModList* out, QString* log) {
    QByteArray d = QFile::encodeName(dir), sp = QFile::encodeName(statePath);
    char* state = ps2_mods_read_text(sp.constData(), 1 << 20);
    FILE* lf = log ? std::tmpfile() : nullptr;
    out->n = ps2_mods_scan(d.constData(), out->mods.data(), PS2_MODS_MAX, state, lf);
    std::free(state);
    if (lf) {
        std::rewind(lf);
        char buf[512];
        while (std::fgets(buf, sizeof buf, lf)) *log += QString::fromUtf8(buf);
        std::fclose(lf);
    }
}

} // namespace

QByteArray ModDraft::toJson() const {
    QJsonObject o;
    o[QStringLiteral("format")] = 1;
    o[QStringLiteral("id")] = id;
    o[QStringLiteral("name")] = name;
    if (!version.isEmpty()) o[QStringLiteral("version")] = version;
    if (!author.isEmpty()) o[QStringLiteral("author")] = author;
    if (!description.isEmpty()) o[QStringLiteral("description")] = description;
    if (!game.isEmpty()) o[QStringLiteral("game")] = game;
    o[QStringLiteral("scope")] = scope;
    o[QStringLiteral("enabled_by_default")] = enabledByDefault;
    if (!textures.isEmpty()) o[QStringLiteral("textures")] = textures;
    if (!files.isEmpty()) {
        QJsonArray a;
        for (const auto& f : files)
            a.append(QJsonObject{{QStringLiteral("archive"), f.archive},
                                 {QStringLiteral("entry"), static_cast<qint64>(f.entry)},
                                 {QStringLiteral("file"), f.file}});
        o[QStringLiteral("files")] = a;
    }
    if (!patches.isEmpty()) {
        QJsonArray a;
        for (const auto& p : patches) {
            QJsonObject x{{QStringLiteral("address"), p.address.trimmed()},
                          {QStringLiteral("type"), p.type},
                          {QStringLiteral("value"), p.type == QLatin1String("f32") ? QJsonValue(p.value.toDouble()) : numberOrText(p.value)},
                          {QStringLiteral("when"), p.when}};
            if (!p.ifAddress.trimmed().isEmpty())
                x[QStringLiteral("if")] = QJsonObject{{QStringLiteral("address"), p.ifAddress.trimmed()},
                                                      {QStringLiteral("type"), p.ifType.isEmpty() ? QStringLiteral("u32") : p.ifType},
                                                      {QStringLiteral("equals"), numberOrText(p.ifEquals)}};
            if (!p.comment.isEmpty()) x[QStringLiteral("comment")] = p.comment;
            a.append(x);
        }
        o[QStringLiteral("patches")] = a;
    }
    return QJsonDocument(o).toJson(QJsonDocument::Indented);
}

bool ModDraft::fromJson(const QByteArray& textIn, QString* err) {
    if (!ModStore::validate(textIn, err)) return false;
    QJsonObject o = QJsonDocument::fromJson(textIn).object();
    *this = ModDraft();
    id = o.value(QStringLiteral("id")).toString();
    name = o.value(QStringLiteral("name")).toString();
    version = o.value(QStringLiteral("version")).toString();
    author = o.value(QStringLiteral("author")).toString();
    description = o.value(QStringLiteral("description")).toString();
    game = o.value(QStringLiteral("game")).toString();
    scope = o.value(QStringLiteral("scope")).toString(QStringLiteral("launcher"));
    enabledByDefault = o.value(QStringLiteral("enabled_by_default")).toBool();
    textures = o.value(QStringLiteral("textures")).toString();
    for (const auto& v : o.value(QStringLiteral("files")).toArray()) {
        QJsonObject f = v.toObject();
        files.append({f.value(QStringLiteral("archive")).toString(), text(f.value(QStringLiteral("entry"))).toUInt(nullptr, 0),
                      f.value(QStringLiteral("file")).toString()});
    }
    for (const auto& v : o.value(QStringLiteral("patches")).toArray()) {
        QJsonObject p = v.toObject();
        ModPatchRow r;
        r.address = text(p.value(QStringLiteral("address")));
        r.type = p.value(QStringLiteral("type")).toString(QStringLiteral("u32"));
        r.value = text(p.value(QStringLiteral("value")));
        r.when = p.value(QStringLiteral("when")).toString(QStringLiteral("always"));
        QJsonObject c = p.value(QStringLiteral("if")).toObject();
        r.ifAddress = text(c.value(QStringLiteral("address")));
        r.ifType = c.value(QStringLiteral("type")).toString();
        r.ifEquals = text(c.value(QStringLiteral("equals")));
        r.comment = p.value(QStringLiteral("comment")).toString();
        patches.append(r);
    }
    return true;
}

ModStore::ModStore(QString modsDir) : dir_(std::move(modsDir)) {}

QString ModStore::statePath() const { return QDir::cleanPath(dir_ + QStringLiteral("/../mods.ini")); }

QList<ModEntry> ModStore::list(QString* log) const {
    ModList l;
    scan(dir_, statePath(), &l, log);
    QList<ModEntry> out;
    for (uint32_t i = 0; i < l.n; ++i) {
        const Ps2Mod& m = l.mods[i];
        ModEntry e;
        e.id = QString::fromUtf8(m.id);
        e.name = QString::fromUtf8(m.name);
        e.version = QString::fromUtf8(m.version);
        e.description = QString::fromUtf8(m.description);
        e.scope = m.scope == PS2_MOD_SCOPE_GAME ? QStringLiteral("game") : QStringLiteral("launcher");
        e.root = QFile::decodeName(m.root);
        e.zipped = m.zipped != 0;
        e.legacy = m.legacy_pack != 0;
        e.enabled = m.enabled != 0;
        e.patches = static_cast<int>(m.patches);
        e.files = static_cast<int>(m.files);
        e.hasTextures = m.textures[0] != 0 || m.legacy_pack;
        out.append(e);
    }
    return out;
}

bool ModStore::setEnabled(const QString& id, bool on, QString* err) const {
    ModList l;
    scan(dir_, statePath(), &l, nullptr);
    QByteArray want = id.toUtf8();
    for (uint32_t i = 0; i < l.n; ++i)
        if (want == l.mods[i].id) l.mods[i].enabled = on ? 1 : 0;
    std::vector<char> buf(64 * (PS2_MOD_ID_MAX + 8) + 256);
    size_t k = ps2_mods_state_write(l.mods.data(), l.n, buf.data(), buf.size());
    QSaveFile f(statePath());
    if (!k || !f.open(QIODevice::WriteOnly) || f.write(buf.data(), static_cast<qint64>(k)) != static_cast<qint64>(k) || !f.commit()) {
        if (err) *err = QStringLiteral("Écriture impossible : %1").arg(statePath());
        return false;
    }
    return true;
}

bool ModStore::validate(const QByteArray& json, QString* err) {
    Ps2Mod m{};
    char e[256] = {0};
    int ok = ps2_mod_parse(&m, json.constData(), static_cast<size_t>(json.size()), e, sizeof e);
    ps2_mod_free(&m);
    if (!ok && err) *err = QString::fromUtf8(e);
    return ok != 0;
}

bool ModStore::save(const ModDraft& d, QString* err) const {
    QByteArray json = d.toJson();
    if (!validate(json, err)) return false;
    QDir root(modPath(d.id));
    if (!root.mkpath(QStringLiteral(".")) || (!d.textures.isEmpty() && !root.mkpath(d.textures))) {
        if (err) *err = QStringLiteral("Dossier impossible à créer : %1").arg(root.path());
        return false;
    }
    QSaveFile f(root.filePath(QStringLiteral("mod.json")));
    if (!f.open(QIODevice::WriteOnly) || f.write(json) != json.size() || !f.commit()) {
        if (err) *err = QStringLiteral("Écriture impossible : %1").arg(f.fileName());
        return false;
    }
    return true;
}

bool ModStore::load(const QString& id, ModDraft* d, QString* err) const {
    QFile f(modPath(id) + QStringLiteral("/mod.json"));
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = QStringLiteral("Mod introuvable (ou en .zip, lecture seule) : %1").arg(f.fileName());
        return false;
    }
    return d->fromJson(f.read(16 << 20), err);
}

QString ModStore::makeId(const QString& from) {
    QString s;
    for (QChar c : from.toLower()) {
        if ((c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('.') ||
            c == QLatin1Char('_') || c == QLatin1Char('-'))
            s += c;
        else if (!s.endsWith(QLatin1Char('-')))
            s += QLatin1Char('-');
    }
    while (s.startsWith(QLatin1Char('-')) || s.startsWith(QLatin1Char('.'))) s.remove(0, 1);
    while (s.endsWith(QLatin1Char('-'))) s.chop(1);
    return s.left(PS2_MOD_ID_MAX);
}
