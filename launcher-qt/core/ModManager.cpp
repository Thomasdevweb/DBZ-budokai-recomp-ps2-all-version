// FR : Gestion des mods du launcher Qt : lecture par l'analyseur du jeu, import, ordre, conflits, restauration (DEC-101, DEC-104).
#include "core/ModManager.hpp"

#include "formats/ps2_zip.h"
#include "graphics/ps2_texpack.h"
#include "runtime/ps2_mods.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace dbzl {

namespace {

constexpr qint64 kMaxState = 1 << 20;
constexpr size_t kMaxModFile = size_t(512) << 20; // same limit as the game (ps2_runner.c)

// Ps2Mod values owned here, freed once.
struct ModSet {
    std::vector<Ps2Mod> v;
    ModSet() = default;
    ModSet(const ModSet&) = delete;
    ModSet& operator=(const ModSet&) = delete;
    ~ModSet() {
        for (Ps2Mod& m : v) ps2_mod_free(&m);
    }
};

bool isZipName(const QString& n) { return n.size() > 4 && n.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive); }

QByteArray readState(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > kMaxState) return {};
    return f.readAll();
}

// The mods folder read as ps2_mods_scan reads it (names in byte order, an id
// met twice: the first kept), then sorted by priority (ps2_mods_sort).
void openAll(const QString& dir, const QByteArray& state, ModSet* out, QStringList* log) {
    QDir d(dir);
    QStringList names = d.entryList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Unsorted);
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) { return a.toUtf8() < b.toUtf8(); });
    out->v.reserve(PS2_MODS_MAX);
    for (const QString& nm : names) {
        if (out->v.size() >= PS2_MODS_MAX) {
            if (log) log->append(QStringLiteral("Plus de %1 mods : les suivants sont ignorés (limite du jeu).").arg(PS2_MODS_MAX));
            break;
        }
        if (nm.startsWith(QLatin1Char('.'))) continue;
        const QFileInfo fi(d.filePath(nm));
        const bool zipped = fi.isFile() && isZipName(nm);
        if (!zipped && !fi.isDir()) continue;
        Ps2Mod m;
        char err[300];
        const QByteArray root = QFile::encodeName(fi.filePath()), name = nm.toUtf8();
        if (!ps2_mod_open(&m, root.constData(), name.constData(), zipped ? 1 : 0, err, sizeof err)) {
            if (err[0] && log) log->append(QStringLiteral("%1 : %2 (ignoré)").arg(nm, QString::fromUtf8(err)));
            continue;
        }
        bool dup = false;
        for (const Ps2Mod& o : out->v) dup |= std::strcmp(o.id, m.id) == 0;
        if (dup) {
            if (log) log->append(QStringLiteral("%1 : l'identifiant « %2 » est déjà utilisé par un autre mod (ignoré)").arg(nm, QString::fromUtf8(m.id)));
            ps2_mod_free(&m);
            continue;
        }
        if (!state.isEmpty()) m.enabled = ps2_mods_state(state.constData(), m.id, m.enabled_by_default);
        out->v.push_back(m);
    }
    ps2_mods_sort(out->v.data(), static_cast<uint32_t>(out->v.size()), state.isEmpty() ? nullptr : state.constData());
}

ModInfo infoOf(const Ps2Mod& m, int priority) {
    ModInfo i;
    i.id = QString::fromUtf8(m.id);
    i.name = QString::fromUtf8(m.name);
    i.version = QString::fromUtf8(m.version);
    i.author = QString::fromUtf8(m.author);
    i.description = QString::fromUtf8(m.description);
    i.game = QString::fromUtf8(m.game);
    i.root = QFile::decodeName(m.root);
    i.fileName = QFileInfo(i.root).fileName();
    i.zipped = m.zipped;
    i.legacyPack = m.legacy_pack;
    i.enabled = m.enabled;
    i.enabledByDefault = m.enabled_by_default;
    i.gameScope = m.scope == PS2_MOD_SCOPE_GAME;
    i.patches = static_cast<int>(m.patches);
    i.files = static_cast<int>(m.files);
    i.textures = QString::fromUtf8(m.textures);
    i.priority = priority;
    return i;
}

QString hex16(quint64 h) { return QStringLiteral("%1").arg(h, 16, 16, QLatin1Char('0')); }

// Texture names of a mod, as the game's texture pack names them: hashes
// ("<16 hex>") and places ("<ARCHIVE>/e<entry>_0x<offset>_t<texture>").
QSet<QString> textureNames(const Ps2Mod& m, QString* err) {
    QSet<QString> out;
    if (!m.legacy_pack && !m.textures[0]) return out;
    Ps2TexPack* p = ps2_texpack_new();
    if (!p) return out;
    char e[400] = "";
    if (m.zipped) {
        ps2_texpack_add_zip(p, m.root, m.legacy_pack ? nullptr : m.textures, e, sizeof e);
    } else {
        // the same files as ps2_mods_add_textures: every PNG, and textures.txt, below the folder
        const QString dir = QFile::decodeName(m.root) + QLatin1Char('/') + QString::fromUtf8(m.textures);
        QList<QByteArray> files;
        QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString f = it.next();
            const QString rel = QDir(dir).relativeFilePath(f);
            if (rel.endsWith(QLatin1String(".png"), Qt::CaseInsensitive) || rel == QLatin1String("textures.txt")) files.append(rel.toUtf8());
        }
        std::vector<const char*> ptrs;
        for (const QByteArray& f : files) ptrs.push_back(f.constData());
        const QByteArray d = QFile::encodeName(dir);
        ps2_texpack_add_dir(p, d.constData(), ptrs.data(), static_cast<uint32_t>(ptrs.size()), e, sizeof e);
    }
    for (uint32_t i = 0; i < ps2_texpack_count(p); ++i) out.insert(hex16(ps2_texpack_name(p, i)));
    for (uint32_t i = 0; i < ps2_texpack_places(p); ++i) {
        Ps2TexPlace w;
        if (ps2_texpack_place(p, i, &w))
            out.insert(QStringLiteral("%1/e%2_0x%3_t%4")
                           .arg(QString::fromUtf8(w.archive).toUpper())
                           .arg(w.entry, 4, 10, QLatin1Char('0'))
                           .arg(w.offset, 0, 16)
                           .arg(w.texture, 3, 10, QLatin1Char('0')));
    }
    if (out.isEmpty() && err) *err = QString::fromUtf8(e);
    ps2_texpack_close(p);
    return out;
}

QByteArray fileDigest(const Ps2Mod& m, const char* rel) {
    size_t sz = 0;
    uint8_t* d = ps2_mod_read(&m, rel, kMaxModFile, &sz);
    if (!d) return {};
    QByteArray h = QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(d), static_cast<qsizetype>(sz)), QCryptographicHash::Sha256);
    std::free(d);
    return h;
}

QString patchText(const Ps2ModPatch& p) {
    const char* t = p.size == 1 ? "u8" : p.size == 2 ? "u16" : "u32/f32";
    return QStringLiteral("0x%1 (%2) = 0x%3").arg(p.addr, 8, 16, QLatin1Char('0')).arg(QLatin1String(t)).arg(p.value, 0, 16);
}

// DEC-104: the same file under a second name, no copy (same disk only).
bool hardLink(const QString& src, const QString& dst) {
#ifdef Q_OS_WIN
    return CreateHardLinkW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(dst).utf16()),
                           reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(src).utf16()), nullptr) != 0;
#else
    return ::link(QFile::encodeName(src).constData(), QFile::encodeName(dst).constData()) == 0;
#endif
}

// A file name the mods folder accepts (as lc_pack_file_name: no control or
// reserved character, not hidden, at most 200 bytes).
bool safeFileName(const QString& n) {
    if (n.isEmpty() || n.startsWith(QLatin1Char('.')) || n.toUtf8().size() > 200) return false;
    for (const QChar c : n)
        if (c.unicode() < 0x20 || QStringLiteral("\\/:*?\"<>|").contains(c)) return false;
    return true;
}

bool inside(const QString& path, const QString& dir) {
    const QString p = QFileInfo(path).canonicalFilePath(), d = QFileInfo(dir).canonicalFilePath();
    return !p.isEmpty() && !d.isEmpty() && (p == d || p.startsWith(d + QLatin1Char('/')));
}

} // namespace

QStringList ModAnalysis::criticalLosers() const {
    QStringList out;
    for (const ModConflict& c : conflicts) {
        if (!c.critical) continue;
        for (int i = 1; i < c.mods.size(); ++i)
            if (!out.contains(c.mods[i])) out.append(c.mods[i]);
    }
    return out;
}

ModManager::ModManager(QString dataRoot, QString backupsDir)
    : root_(std::move(dataRoot)), modsDir_(root_ + QStringLiteral("/mods")), statePath_(root_ + QStringLiteral("/mods.ini")),
      backups_(std::move(backupsDir)) {}

QList<ModInfo> ModManager::scan(QStringList* log) const {
    ModSet s;
    openAll(modsDir_, readState(statePath_), &s, log);
    QList<ModInfo> out;
    for (size_t i = 0; i < s.v.size(); ++i) out.append(infoOf(s.v[i], static_cast<int>(i)));
    return out;
}

bool ModManager::writeState(const QList<ModInfo>& mods, QString* err) const {
    std::vector<Ps2Mod> m(static_cast<size_t>(mods.size()));
    for (int i = 0; i < mods.size(); ++i) {
        std::memset(&m[static_cast<size_t>(i)], 0, sizeof(Ps2Mod));
        const QByteArray id = mods[i].id.toUtf8();
        if (id.isEmpty() || id.size() > PS2_MOD_ID_MAX) {
            if (err) *err = QStringLiteral("Identifiant de mod invalide : %1").arg(mods[i].id);
            return false;
        }
        std::memcpy(m[static_cast<size_t>(i)].id, id.constData(), static_cast<size_t>(id.size()));
        m[static_cast<size_t>(i)].enabled = mods[i].enabled;
    }
    QByteArray buf(static_cast<qsizetype>(mods.size()) * (PS2_MOD_ID_MAX + 8) + 256, '\0');
    const size_t n = ps2_mods_state_write(m.data(), static_cast<uint32_t>(m.size()), buf.data(), static_cast<size_t>(buf.size()));
    if (!n) {
        if (err) *err = QStringLiteral("État des mods trop long.");
        return false;
    }
    QDir().mkpath(root_);
    QSaveFile f(statePath_);
    if (!f.open(QIODevice::WriteOnly) || f.write(buf.constData(), static_cast<qint64>(n)) != static_cast<qint64>(n) || !f.commit()) {
        if (err) *err = QStringLiteral("Écriture impossible : %1").arg(statePath_);
        return false;
    }
    return true;
}

bool ModManager::setEnabled(const QString& id, bool on, QString* err) const {
    QList<ModInfo> l = scan();
    bool found = false;
    for (ModInfo& m : l)
        if (m.id == id) {
            m.enabled = on;
            found = true;
        }
    if (!found) {
        if (err) *err = QStringLiteral("Mod introuvable : %1").arg(id);
        return false;
    }
    return writeState(l, err);
}

bool ModManager::move(const QString& id, int delta, QString* err) const {
    QList<ModInfo> l = scan();
    int i = -1;
    for (int k = 0; k < l.size(); ++k)
        if (l[k].id == id) i = k;
    if (i < 0) {
        if (err) *err = QStringLiteral("Mod introuvable : %1").arg(id);
        return false;
    }
    const int j = std::clamp(i + delta, 0, static_cast<int>(l.size()) - 1);
    if (j == i) return true;
    l.move(i, j);
    return writeState(l, err);
}

bool ModManager::setOrder(const QStringList& ids, QString* err) const {
    const QList<ModInfo> l = scan();
    QList<ModInfo> out;
    for (const QString& id : ids)
        for (const ModInfo& m : l)
            if (m.id == id && std::none_of(out.begin(), out.end(), [&](const ModInfo& o) { return o.id == id; })) out.append(m);
    for (const ModInfo& m : l)
        if (!ids.contains(m.id)) out.append(m);
    return writeState(out, err);
}

ModCompat ModManager::compatibility(const ModInfo& m, const QString& serial, const GameCatalog& catalog, QString* text) {
    auto say = [text](const QString& s) {
        if (text) *text = s;
    };
    if (m.game.isEmpty()) {
        say(m.legacyPack ? QStringLiteral("Pack de textures sans version : chargé par toutes les versions ; une texture ne change que si la version affiche la même image (non vérifié).")
                         : QStringLiteral("Le mod ne précise pas sa version : chargé par toutes les versions (non vérifié)."));
        return ModCompat::Unspecified;
    }
    const auto v = catalog.find(m.game);
    if (!serial.isEmpty() && m.game == serial) { // the game compares the same way (strcmp, ps2_runner.c)
        say(v ? QStringLiteral("Fait pour cette version : %1, %2 (%3).").arg(v->title, v->region, m.game)
              : QStringLiteral("Fait pour cette version (%1).").arg(m.game));
        return ModCompat::Compatible;
    }
    if (v && v->serial != m.game) { // the catalogue's lookup is looser than the game's strcmp
        say(QStringLiteral("Version écrite « %1 » : le jeu compare exactement et ignore ce mod (attendu « %2 »).").arg(m.game, v->serial));
        return ModCompat::UnknownGame;
    }
    if (v) {
        say(QStringLiteral("Fait pour %1, %2 (%3) : ignoré par %4.")
                .arg(v->title, v->region, m.game, serial.isEmpty() ? QStringLiteral("les autres versions") : serial));
        return ModCompat::OtherVersion;
    }
    say(QStringLiteral("Version inconnue « %1 » : le jeu ignore ce mod.").arg(m.game));
    return ModCompat::UnknownGame;
}

ModAnalysis ModManager::analyse(const ProgressFn& progress, const std::atomic_bool* cancel) const {
    ModAnalysis a;
    ModSet s;
    openAll(modsDir_, readState(statePath_), &s, nullptr);
    std::vector<const Ps2Mod*> on; // priority order, highest first
    for (const Ps2Mod& m : s.v)
        if (m.enabled) on.push_back(&m);
    const qint64 total = static_cast<qint64>(on.size()) + 1;
    auto stop = [&] { return cancel && cancel->load(); };
    auto idOf = [](const Ps2Mod* m) { return QString::fromUtf8(m->id); };

    // textures: per pair (higher, lower), the names both give
    std::vector<QSet<QString>> tex(on.size());
    for (size_t i = 0; i < on.size(); ++i) {
        if (stop()) { a.cancelled = true; return a; }
        QString err;
        tex[i] = textureNames(*on[i], &err);
        if (tex[i].isEmpty() && (on[i]->legacy_pack || on[i]->textures[0]))
            a.notes.append(QStringLiteral("%1 : aucune texture lisible (%2)").arg(idOf(on[i]), err));
        if (progress) progress(static_cast<qint64>(i) + 1, total);
    }
    for (size_t i = 0; i < on.size(); ++i)
        for (size_t j = i + 1; j < on.size(); ++j) {
            QStringList shared;
            for (const QString& n : tex[j])
                if (tex[i].contains(n)) shared.append(n);
            if (shared.isEmpty()) continue;
            std::sort(shared.begin(), shared.end());
            ModConflict c;
            c.kind = ModConflict::Kind::Texture;
            c.mods = {idOf(on[i]), idOf(on[j])};
            c.winner = c.mods.first();
            c.count = static_cast<int>(shared.size());
            c.what = QStringLiteral("%1 texture(s) en commun (%2%3)")
                         .arg(shared.size())
                         .arg(shared.mid(0, 3).join(QStringLiteral(", ")), shared.size() > 3 ? QStringLiteral(", …") : QString());
            a.conflicts.append(c);
        }

    // AFS entries: the same (archive, entry) in several mods
    std::map<std::pair<QString, uint32_t>, std::vector<std::pair<size_t, uint32_t>>> afs; // -> (mod, file)
    for (size_t i = 0; i < on.size(); ++i)
        for (uint32_t k = 0; k < on[i]->files; ++k)
            afs[{QString::fromUtf8(on[i]->file[k].archive).toUpper(), on[i]->file[k].entry}].push_back({i, k});
    for (const auto& [key, users] : afs) {
        std::vector<size_t> mods;
        for (const auto& u : users)
            if (std::find(mods.begin(), mods.end(), u.first) == mods.end()) mods.push_back(u.first);
        if (mods.size() < 2) continue;
        if (stop()) { a.cancelled = true; return a; }
        // contents compared: the same bytes are harmless
        QSet<QByteArray> digests;
        bool unreadable = false;
        for (const auto& u : users) {
            const QByteArray d = fileDigest(*on[u.first], on[u.first]->file[u.second].file);
            if (d.isEmpty()) unreadable = true;
            digests.insert(d);
        }
        ModConflict c;
        c.kind = ModConflict::Kind::AfsEntry;
        for (size_t m : mods) c.mods.append(idOf(on[m]));
        c.winner = c.mods.first();
        c.count = 1;
        c.critical = unreadable || digests.size() > 1;
        c.what = QStringLiteral("%1 entrée %2 %3")
                     .arg(key.first)
                     .arg(key.second)
                     .arg(c.critical ? QStringLiteral("remplacée par des contenus différents") : QStringLiteral("remplacée par le même contenu"));
        a.conflicts.append(c);
    }

    // memory patches: overlapping bytes written by several mods
    std::map<uint32_t, std::vector<std::pair<size_t, uint32_t>>> bytes;
    for (size_t i = 0; i < on.size(); ++i)
        for (uint32_t k = 0; k < on[i]->patches; ++k)
            for (uint32_t b = 0; b < on[i]->patch[k].size; ++b) bytes[on[i]->patch[k].addr + b].push_back({i, k});
    QSet<QString> seen;
    for (const auto& [addr, users] : bytes) {
        (void)addr;
        for (size_t x = 0; x < users.size(); ++x)
            for (size_t y = x + 1; y < users.size(); ++y) {
                auto hi = users[x], lo = users[y];
                if (hi.first == lo.first) continue;
                if (hi.first > lo.first) std::swap(hi, lo);
                const QString key = QStringLiteral("%1:%2:%3:%4").arg(hi.first).arg(hi.second).arg(lo.first).arg(lo.second);
                if (seen.contains(key)) continue;
                seen.insert(key);
                const Ps2ModPatch &ph = on[hi.first]->patch[hi.second], &pl = on[lo.first]->patch[lo.second];
                const bool same = ph.addr == pl.addr && ph.size == pl.size && ph.value == pl.value && ph.has_if == pl.has_if &&
                                  (!ph.has_if || (ph.if_addr == pl.if_addr && ph.if_size == pl.if_size && ph.if_value == pl.if_value));
                ModConflict c;
                c.kind = ModConflict::Kind::Patch;
                c.mods = {idOf(on[hi.first]), idOf(on[lo.first])};
                c.winner = c.mods.first();
                c.count = 1;
                c.critical = !same;
                c.what = same ? QStringLiteral("même valeur écrite : %1").arg(patchText(ph))
                              : QStringLiteral("mémoire commune : %1 contre %2").arg(patchText(ph), patchText(pl));
                a.conflicts.append(c);
            }
    }
    if (progress) progress(total, total);
    return a;
}

ModImportResult ModManager::importFolder(const QString& folder, const ProgressFn& progress, const std::atomic_bool* cancel) const {
    ModImportResult r;
    const QFileInfo src(folder);
    if (!src.isDir()) {
        r.error = QStringLiteral("Ce n'est pas un dossier : %1").arg(folder);
        return r;
    }
    if (inside(folder, modsDir_)) {
        r.error = QStringLiteral("Ce dossier est déjà dans le dossier des mods.");
        return r;
    }
    Ps2Mod m;
    char err[300];
    const QByteArray root = QFile::encodeName(src.absoluteFilePath()), nm = src.fileName().toUtf8();
    if (!ps2_mod_open(&m, root.constData(), nm.constData(), 0, err, sizeof err)) {
        r.error = err[0] ? QStringLiteral("Mod refusé : %1").arg(QString::fromUtf8(err))
                         : QStringLiteral("Ce dossier n'est pas un mod : pas de mod.json à sa racine.");
        return r;
    }
    r.id = QString::fromUtf8(m.id);
    r.name = QString::fromUtf8(m.name);
    // the files the manifest names must be there (the game would skip them)
    for (uint32_t k = 0; k < m.files; ++k)
        if (!QFileInfo(src.absoluteFilePath() + QLatin1Char('/') + QString::fromUtf8(m.file[k].file)).isFile())
            r.warnings.append(QStringLiteral("Fichier absent du mod : %1 (entrée %2 non remplacée)").arg(QString::fromUtf8(m.file[k].file)).arg(m.file[k].entry));
    if (m.textures[0] && !QFileInfo(src.absoluteFilePath() + QLatin1Char('/') + QString::fromUtf8(m.textures)).isDir())
        r.warnings.append(QStringLiteral("Dossier de textures absent : %1").arg(QString::fromUtf8(m.textures)));
    ps2_mod_free(&m);
    for (const ModInfo& o : scan())
        if (o.id == r.id) {
            r.error = QStringLiteral("Un mod avec l'identifiant « %1 » est déjà installé (%2). Retirez-le d'abord.").arg(r.id, o.fileName);
            return r;
        }
    const QString dest = modsDir_ + QLatin1Char('/') + r.id;
    if (QFileInfo::exists(dest)) {
        r.error = QStringLiteral("%1 existe déjà dans le dossier des mods : rien n'est écrasé.").arg(r.id);
        return r;
    }
    // copied into a hidden folder (ignored by the game), renamed when complete
    const QString tmp = modsDir_ + QStringLiteral("/.import-") + r.id;
    QDir(tmp).removeRecursively(); // a hidden leftover of an interrupted import of ours
    if (!QDir().mkpath(tmp)) {
        r.error = QStringLiteral("Création impossible : %1").arg(tmp);
        return r;
    }
    QStringList files;
    int skipped = 0;
    QDirIterator it(src.absoluteFilePath(), QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo f(it.next());
        if (f.isSymLink()) { // never followed: a link could point outside the mod
            ++skipped;
            continue;
        }
        if (f.isFile()) files.append(f.absoluteFilePath());
    }
    const QDir sdir(src.absoluteFilePath());
    for (int i = 0; i < files.size(); ++i) {
        if (cancel && cancel->load()) {
            QDir(tmp).removeRecursively();
            r.error = QStringLiteral("Import annulé : rien n'a été ajouté.");
            return r;
        }
        const QString rel = sdir.relativeFilePath(files[i]);
        if (rel.startsWith(QLatin1String("../"))) { // symlinked parent: not copied
            ++skipped;
            continue;
        }
        const QString out = tmp + QLatin1Char('/') + rel;
        QDir().mkpath(QFileInfo(out).absolutePath());
        if (!QFile::copy(files[i], out)) {
            QDir(tmp).removeRecursively();
            r.error = QStringLiteral("Copie impossible : %1").arg(rel);
            return r;
        }
        if (progress) progress(i + 1, files.size());
    }
    if (!QDir().rename(tmp, dest)) {
        QDir(tmp).removeRecursively();
        r.error = QStringLiteral("Impossible de placer le mod dans %1").arg(dest);
        return r;
    }
    if (skipped) r.warnings.append(QStringLiteral("%1 lien(s) symbolique(s) non copié(s).").arg(skipped));
    r.dest = dest;
    QString e;
    if (!setEnabled(r.id, true, &e)) r.warnings.append(e);
    r.ok = true;
    return r;
}

ModImportResult ModManager::importArchive(const QString& zipPath, const ProgressFn& progress, const std::atomic_bool* cancel) const {
    ModImportResult r;
    const QFileInfo src(zipPath);
    const QString name = src.fileName();
    if (!src.isFile()) {
        r.error = QStringLiteral("Fichier introuvable : %1").arg(zipPath);
        return r;
    }
    // the game only lists .zip files of the mods folder: the copy needs that name
    if (!isZipName(name) || !safeFileName(name)) {
        r.error = QStringLiteral("Nom de fichier refusé (un nom en .zip sans caractère réservé est attendu) : %1").arg(name);
        return r;
    }
    // the content decides, not the name: a readable .zip directory first
    Ps2Zip z;
    const QByteArray path = QFile::encodeName(src.absoluteFilePath());
    if (!ps2_zip_open_file(&z, path.constData())) {
        r.error = QStringLiteral("Ce fichier n'est pas une archive .zip lisible.");
        return r;
    }
    QSet<QString> entries;
    for (uint32_t i = 0; i < z.count; ++i)
        if (!z.entries[i].is_dir) entries.insert(QString::fromUtf8(z.entries[i].name));
    ps2_zip_close(&z);
    Ps2Mod m;
    char err[300];
    const QByteArray nm = name.toUtf8();
    if (!ps2_mod_open(&m, path.constData(), nm.constData(), 1, err, sizeof err)) {
        r.error = QStringLiteral("Mod refusé : %1").arg(QString::fromUtf8(err));
        return r;
    }
    r.id = QString::fromUtf8(m.id);
    r.name = QString::fromUtf8(m.name);
    for (uint32_t k = 0; k < m.files; ++k)
        if (!entries.contains(QString::fromUtf8(m.file[k].file)))
            r.warnings.append(QStringLiteral("Fichier absent de l'archive : %1 (entrée %2 non remplacée)").arg(QString::fromUtf8(m.file[k].file)).arg(m.file[k].entry));
    QString terr;
    const int textures = static_cast<int>(textureNames(m, &terr).size());
    const bool legacy = m.legacy_pack;
    ps2_mod_free(&m);
    if (legacy && textures == 0) {
        r.error = QStringLiteral("Ce .zip n'est pas un mod (pas de mod.json) et ne contient aucune texture du jeu. Noms attendus : ceux de l'export "
                                 "(16 chiffres hexadécimaux) ou de DBZ Studio (eNNNN_0x…_tNNN.png), ou un textures.txt.");
        return r;
    }
    if (legacy) r.warnings.append(QStringLiteral("Pack de textures (sans mod.json) : %1 texture(s).").arg(textures));
    for (const ModInfo& o : scan())
        if (o.id == r.id) {
            r.error = QStringLiteral("Un mod avec l'identifiant « %1 » est déjà installé (%2). Retirez-le d'abord.").arg(r.id, o.fileName);
            return r;
        }
    QDir().mkpath(modsDir_);
    const QString dest = modsDir_ + QLatin1Char('/') + name;
    if (QFileInfo::exists(dest)) {
        r.error = QStringLiteral("%1 existe déjà dans le dossier des mods : rien n'est écrasé.").arg(name);
        return r;
    }
    if (cancel && cancel->load()) {
        r.error = QStringLiteral("Import annulé : rien n'a été ajouté.");
        return r;
    }
    if (hardLink(src.absoluteFilePath(), dest)) {
        r.linked = true;
    } else {
        const QString tmp = modsDir_ + QStringLiteral("/.import-") + name;
        QFile::remove(tmp);
        if (!QFile::copy(src.absoluteFilePath(), tmp) || !QFile::rename(tmp, dest)) {
            QFile::remove(tmp);
            r.error = QStringLiteral("Copie impossible vers %1").arg(dest);
            return r;
        }
    }
    if (progress) progress(1, 1);
    r.dest = dest;
    QString e;
    if (!setEnabled(r.id, true, &e)) r.warnings.append(e);
    r.ok = true;
    return r;
}

bool ModManager::removeArchive(const QString& id, QString* err) const {
    QList<ModInfo> l = scan();
    for (int i = 0; i < l.size(); ++i) {
        if (l[i].id != id) continue;
        if (!l[i].zipped || !inside(l[i].root, modsDir_)) {
            if (err) *err = QStringLiteral("Ce mod est un dossier : le lanceur ne le supprime pas. Désactivez-le, ou supprimez vous-même %1").arg(l[i].root);
            return false;
        }
        if (!QFile::remove(l[i].root)) {
            if (err) *err = QStringLiteral("Suppression impossible : %1").arg(l[i].root);
            return false;
        }
        l.removeAt(i);
        return writeState(l, err);
    }
    if (err) *err = QStringLiteral("Mod introuvable : %1").arg(id);
    return false;
}

ModRestoreResult ModManager::restore(const QList<Project>& projects, bool verifyIsos, const ProgressFn& progress,
                                     const std::atomic_bool* cancel) const {
    ModRestoreResult r;
    QList<ModInfo> l = scan();
    r.mods = static_cast<int>(l.size());
    // 1. the state file kept as it was
    if (QFileInfo::exists(statePath_)) {
        QDir().mkpath(backups_);
        const QString b = backups_ + QStringLiteral("/mods.ini.") + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
        if (!QFile::copy(statePath_, b)) {
            r.error = QStringLiteral("Copie de sauvegarde impossible : %1. Rien n'a été changé.").arg(b);
            return r;
        }
        r.backup = b;
        r.report.append(QStringLiteral("Copie de l'ancien mods.ini : %1").arg(b));
    } else {
        r.report.append(QStringLiteral("Pas de mods.ini : aucun mod n'avait été activé par un lanceur."));
    }
    // 2. every mod off, order kept
    for (ModInfo& m : l) {
        r.disabled += m.enabled ? 1 : 0;
        m.enabled = false;
    }
    QString err;
    if (!l.isEmpty() && !writeState(l, &err)) {
        r.error = err;
        return r;
    }
    r.report.append(QStringLiteral("%1 mod(s) désactivé(s) sur %2 ; les mods restent dans %3 (rien n'est supprimé).").arg(r.disabled).arg(r.mods).arg(modsDir_));
    // 3. read back as the game reads it
    {
        const QList<ModInfo> back = scan();
        r.stateVerified = std::none_of(back.begin(), back.end(), [](const ModInfo& m) { return m.enabled; });
    }
    r.report.append(r.stateVerified ? QStringLiteral("Vérifié : relu comme le jeu le lit, aucun mod n'est actif.")
                                    : QStringLiteral("⚠ Relecture : un mod est encore actif (mods.ini non pris en compte ?)."));
    r.report.append(QStringLiteral("Les mods n'agissent qu'en mémoire au lancement du jeu (couche de lecture du disque, textures, valeurs) : "
                                   "l'ISO n'est jamais écrite."));
    // 4. the ISOs compared with the hash recorded when they were added
    if (verifyIsos) {
        qint64 total = 0, base = 0;
        for (const Project& p : projects) total += QFileInfo(p.isoPath).size();
        for (const Project& p : projects) {
            const QString label = QStringLiteral("%1 %2 : %3").arg(p.title, p.serial, p.isoPath);
            if (p.sha256.isEmpty()) {
                r.isoUnchecked.append(label);
                continue;
            }
            if (!QFileInfo(p.isoPath).isFile()) {
                r.isoMissing.append(label);
                continue;
            }
            const HashResult h = sha256File(p.isoPath, [&](qint64 d, qint64) {
                if (progress) progress(base + d, total);
            }, cancel);
            base += QFileInfo(p.isoPath).size();
            if (h.status == HashResult::Status::Cancelled) {
                r.report.append(QStringLiteral("Vérification des ISO annulée."));
                break;
            }
            if (h.status != HashResult::Status::Ok) r.isoUnchecked.append(label + QStringLiteral(" (%1)").arg(h.error));
            else if (h.sha256.compare(p.sha256, Qt::CaseInsensitive) == 0) r.isoOk.append(label);
            else r.isoChanged.append(label);
        }
        r.report.append(QStringLiteral("ISO identiques à leur ajout (SHA-256) : %1 ; différentes : %2 ; absentes : %3 ; non vérifiées : %4.")
                            .arg(r.isoOk.size())
                            .arg(r.isoChanged.size())
                            .arg(r.isoMissing.size())
                            .arg(r.isoUnchecked.size()));
    }
    r.ok = r.stateVerified;
    if (!r.ok) r.error = QStringLiteral("La relecture de mods.ini montre encore un mod actif.");
    return r;
}

} // namespace dbzl
