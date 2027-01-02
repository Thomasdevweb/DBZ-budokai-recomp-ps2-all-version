// FR : Vérification d'une ISO.
#include "core/IsoManager.hpp"

#include "core/Lang.hpp"
#include "core/sha256.hpp"

#include "core/JsonFile.hpp"
#include "core/Logger.hpp"
#include "core/PlatformDetector.hpp"

#include <QFileInfo>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>

namespace dbzl {

namespace {
QMutex& cacheMutex() {
    static QMutex m;
    return m;
}
} // namespace

const ValidationCheck* DiscReport::check(const QString& id) const {
    for (const ValidationCheck& c : checks)
        if (c.id == id) return &c;
    return nullptr;
}

QString verdictName(Verdict v) {
    switch (v) {
    case Verdict::Ready: return QStringLiteral("ready");
    case Verdict::Unsupported: return QStringLiteral("unsupported");
    case Verdict::Invalid: return QStringLiteral("invalid");
    case Verdict::Cancelled: return QStringLiteral("cancelled");
    }
    return QStringLiteral("invalid");
}

QString checkStateName(CheckState s) {
    switch (s) {
    case CheckState::Passed: return QStringLiteral("passed");
    case CheckState::Warning: return QStringLiteral("warning");
    case CheckState::Failed: return QStringLiteral("failed");
    case CheckState::Skipped: return QStringLiteral("skipped");
    }
    return QStringLiteral("skipped");
}

IsoManager::IsoManager(GameCatalog catalog, QString hashCachePath)
    : catalog_(std::move(catalog)), cachePath_(std::move(hashCachePath)) {}

QString IsoManager::cachedHash(const QString& path, qint64 size, qint64 mtimeMs) const {
    if (cachePath_.isEmpty()) return {};
    QMutexLocker lock(&cacheMutex());
    const auto root = readJsonObject(cachePath_);
    if (!root) return {};
    const QJsonObject e = root->value(QStringLiteral("entries")).toObject().value(path).toObject();
    if (e.value(QStringLiteral("size")).toInteger(-1) != size || e.value(QStringLiteral("mtimeMs")).toInteger(-1) != mtimeMs)
        return {};
    const QString sha = e.value(QStringLiteral("sha256")).toString();
    return sha.size() == 64 ? sha : QString();
}

void IsoManager::storeHash(const QString& path, qint64 size, qint64 mtimeMs, const QString& sha) const {
    if (cachePath_.isEmpty()) return;
    QMutexLocker lock(&cacheMutex());
    QJsonObject root = readJsonObject(cachePath_).value_or(QJsonObject{});
    QJsonObject entries = root.value(QStringLiteral("entries")).toObject();
    QJsonObject e;
    e.insert(QStringLiteral("size"), size);
    e.insert(QStringLiteral("mtimeMs"), mtimeMs);
    e.insert(QStringLiteral("sha256"), sha);
    entries.insert(path, e);
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("entries"), entries);
    QString err;
    if (!writeJsonAtomic(cachePath_, root, &err)) Logger::instance().warning(QStringLiteral("iso"), err);
}

DiscReport IsoManager::inspect(const QString& path, const ProgressFn& progress, const std::atomic_bool* cancel) const {
    DiscReport r;
    auto add = [&r](const char* id, const QString& label, CheckState s, const QString& detail) {
        r.checks << ValidationCheck{QString::fromLatin1(id), label, s, detail};
    };
    auto finish = [&r](Verdict v, const QString& msg) {
        r.verdict = v;
        r.verdictMessage = msg;
        Logger::instance().info(QStringLiteral("iso"),
                                QStringLiteral("%1 : %2 (%3)").arg(r.path, verdictName(v), msg));
        return r;
    };

    // 1-2. existence and access
    const QFileInfo fi(path);
    r.path = fi.exists() ? fi.canonicalFilePath() : fi.absoluteFilePath();
    r.fileName = fi.fileName();
    if (!fi.exists()) {
        add("exists", TR("Fichier présent"), CheckState::Failed, TR("le fichier n'existe pas"));
        return finish(Verdict::Invalid, TR("Fichier introuvable."));
    }
    if (!fi.isFile()) {
        add("exists", TR("Fichier présent"), CheckState::Failed, TR("ce chemin n'est pas un fichier"));
        return finish(Verdict::Invalid, TR("Ce chemin n'est pas un fichier."));
    }
    add("exists", TR("Fichier présent"), CheckState::Passed, {});
    r.size = fi.size();
    r.modified = fi.lastModified();
    QString openError;
    std::unique_ptr<DiscImage> disc = fi.isReadable() ? DiscImage::open(r.path, &openError) : nullptr;
    if (!disc) {
        add("readable", TR("Lecture autorisée"), CheckState::Failed,
            openError.isEmpty() ? TR("permissions insuffisantes") : openError);
        return finish(Verdict::Invalid, TR("Le fichier ne peut pas être lu (permissions insuffisantes ?)."));
    }
    add("readable", TR("Lecture autorisée"), CheckState::Passed, {});

    // 3. container and file system
    r.container = disc->format();
    if (r.container == ContainerFormat::Unknown && disc->gameCube()) {
        add("format", TR("Format de l'image"), CheckState::Passed, TR("disque GameCube (GCM)")); // DEC-139
    } else if (r.container == ContainerFormat::Unknown) {
        add("format", TR("Format de l'image"), CheckState::Warning, containerName(r.container));
    } else {
        add("format", TR("Format de l'image"), CheckState::Passed, containerName(r.container));
        if (const ps2::IsoImage* iso = disc->iso()) {
            r.volumeId = QString::fromStdString(iso->volume().volume_id).trimmed();
            const std::uint64_t logicalSize = disc->logical()->size();
            if (logicalSize < iso->volume_bytes()) {
                add("filesystem", TR("Système de fichiers ISO 9660"), CheckState::Failed,
                    TR("image tronquée : %1 octets lus, le volume en déclare %2").arg(logicalSize).arg(iso->volume_bytes()));
                return finish(Verdict::Invalid, TR("Image incomplète ou endommagée (fichier plus court que le volume)."));
            }
            add("filesystem", TR("Système de fichiers ISO 9660"), CheckState::Passed,
                (r.volumeId.isEmpty() ? QString() : TR("volume « %1 », ").arg(r.volumeId)) +
                    TR("%1 fichiers et dossiers").arg(iso->entries().size()));
        } else {
            add("filesystem", TR("Système de fichiers ISO 9660"), CheckState::Failed, disc->isoError());
            return finish(Verdict::Invalid,
                          TR("Image endommagée : système de fichiers illisible (%1).").arg(disc->isoError()));
        }
    }

    // 4. SHA-256 (cached by path, size and date)
    const qint64 mtimeMs = r.modified.toMSecsSinceEpoch();
    r.sha256 = cachedHash(r.path, r.size, mtimeMs);
    if (!r.sha256.isEmpty()) {
        r.sha256FromCache = true;
        if (progress) progress(r.size, r.size);
    } else {
        const HashResult h = sha256File(r.path, progress, cancel);
        if (h.status == HashResult::Status::Cancelled) {
            add("sha256", TR("Empreinte SHA-256"), CheckState::Skipped, TR("annulé"));
            return finish(Verdict::Cancelled, TR("Vérification annulée."));
        }
        if (h.status != HashResult::Status::Ok) {
            add("sha256", TR("Empreinte SHA-256"), CheckState::Failed, h.error);
            return finish(Verdict::Invalid, TR("Lecture complète impossible : %1").arg(h.error));
        }
        r.sha256 = h.sha256;
        storeHash(r.path, r.size, mtimeMs, r.sha256);
    }

    // 5-6. platform from the disc's own structures
    PlatformDetector detector;
    const DetectionResult det = detector.detect(*disc);
    r.platformMessage = det.message;
    if (!det.best) {
        add("sha256", TR("Empreinte SHA-256"), CheckState::Passed, r.sha256);
        add("platform", TR("Plateforme"), CheckState::Failed, det.message);
        return finish(r.container == ContainerFormat::Unknown ? Verdict::Invalid : Verdict::Unsupported, det.message);
    }
    r.platformId = det.best->id;
    r.platformName = det.best->name;
    r.platformEnabled = det.best->enabled;

    // 7-8. game, serial, region
    r.serial = det.best->facts.value(QStringLiteral("serial"));
    r.videoMode = det.best->facts.value(QStringLiteral("videoMode"));
    r.discVersion = det.best->facts.value(QStringLiteral("version"));
    if (const auto v = catalog_.find(r.serial); v && v->platform == r.platformId) {
        r.title = v->title;
        r.localTitle = v->localTitle;
        r.edition = v->edition;
        r.gameId = v->gameId;
        r.region = v->region;
        r.support = v->support;
        r.serialVerified = v->verified;
        r.sha256Known = v->knownSha256.contains(r.sha256);
        if (!r.sha256Known && !v->program.isEmpty() && disc->iso()) try {
            const auto e = disc->iso()->find(det.best->facts.value(QStringLiteral("bootPath")).toStdString());
            if (e && !e->is_directory && e->size <= (32u << 20))
                r.programKnown = QString::fromStdString(ps2::sha256_hex(disc->iso()->open(*e).read_vec(0, e->size))) == v->program;
        } catch (const std::exception&) {} // unreadable: told as different
    } else {
        r.region = GameCatalog::regionFromSerial(r.serial);
        r.support = SupportLevel::Unknown;
    }
    // DEC-139: other platforms tell their region themselves (GameCube header)
    if (r.region.isEmpty()) r.region = det.best->facts.value(QStringLiteral("region"));
    add("sha256", TR("Empreinte SHA-256"), CheckState::Passed,
        r.sha256Known ? TR("%1 (copie de référence connue)").arg(r.sha256)
                      : TR("%1 (copie non répertoriée)").arg(r.sha256));
    add("platform", TR("Plateforme"),
        det.best->confidence == Confidence::Certain ? CheckState::Passed : CheckState::Warning, det.message);
    add("serial", TR("Serial et région"), r.serial.isEmpty() ? CheckState::Warning : CheckState::Passed,
        r.serial.isEmpty() ? (r.platformId == QStringLiteral("ps2") ? TR("serial introuvable dans SYSTEM.CNF")
                                                                    : TR("code du jeu introuvable"))
                           : QStringLiteral("%1 — %2").arg(r.serial, r.region.isEmpty() ? TR("région inconnue") : translated(r.region)));

    // 9. supported?
    if (det.best->confidence != Confidence::Certain) {
        add("support", TR("Prise en charge"), CheckState::Failed, det.message);
        return finish(Verdict::Invalid, det.message);
    }
    if (!r.platformEnabled) {
        // DEC-139: a game of the catalogue on another platform (GameCube) is
        // named, and shown not supported: only PS2 code is rebuilt
        const QString m = r.title.isEmpty()
                              ? det.message
                              : TR("%1 (%2, %3, %4) est reconnu, mais ce moteur ne reconstruit que des jeux PlayStation 2 : "
                                               "non pris en charge (DBZ Studio peut lire ses fichiers).")
                                    .arg(r.title, r.platformName, r.region.isEmpty() ? TR("région inconnue") : translated(r.region), r.serial);
        add("support", TR("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    if (r.support == SupportLevel::Unknown) {
        const QString m = TR("Jeu PlayStation 2 %1 : il ne fait pas partie des jeux reconstruits par ce moteur.")
                              .arg(r.serial.isEmpty() ? TR("inconnu") : r.serial);
        add("support", TR("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    if (r.support == SupportLevel::Recognized) {
        // the versions of the same game the engine rebuilds (DEC-128: JAP, EUR, USA for Budokai 1)
        QStringList rebuilt;
        for (const CatalogVersion& v : catalog_.versions())
            if (GameCatalog::rebuilt(v.support) && (v.gameId == r.gameId || r.gameId.isEmpty())) rebuilt << v.serial;
        const QString m = TR("%1 (%2, %3) est reconnu, mais le moteur ne reconstruit pour l'instant que %4 : "
                                         "le code de cette version est différent et n'a jamais été traduit ni testé.")
                              .arg(r.title, translated(r.region), r.serial,
                                   rebuilt.isEmpty() ? TR("d'autres jeux") : TR("les versions ") + rebuilt.join(QStringLiteral(", ")));
        add("support", TR("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    if (r.container != ContainerFormat::Iso2048) {
        const QString m = TR("Format %1 reconnu, mais la reconstruction n'accepte pour l'instant que les ISO à "
                                         "secteurs de 2048 octets (le runtime lit ce format seulement).")
                              .arg(containerName(r.container));
        add("support", TR("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    // DEC-220: another copy of the right game is accepted, and the player told how far it is the verified one
    // FR : une autre copie du bon jeu est acceptée, en disant si son programme est celui qui a été vérifié
    QString copy, copyNote;
    if (!r.sha256Known) {
        copy = QLatin1Char(' ') + (r.programKnown ? TR("Cette copie n'est pas celle que nous avons vérifiée, mais le programme du jeu est identique.")
                                                  : TR("Le programme de cette copie est différent de celui que nous avons vérifié (autre édition, traduction ou "
                                                       "modification) : il n'a jamais été essayé, et nos ajouts (page Vidéo, 60 images/s) peuvent manquer."));
        copyNote = r.programKnown ? TR("autre copie, même programme de jeu") : TR("autre copie, programme de jeu différent, jamais essayé");
    }
    if (r.support == SupportLevel::Experimental) { // DEC-191: offered, never presented as tested
        add("support", TR("Prise en charge"), CheckState::Warning,
            copyNote.isEmpty() ? TR("version expérimentale") : TR("version expérimentale") + QStringLiteral(" · ") + copyNote);
        return finish(Verdict::Ready, TR("%1 (%2) : prêt pour la décompilation. Version expérimentale : essayée jusqu'aux combats, pas "
                                                     "sur tout le jeu. Un arrêt ou un défaut d'image ou de son est possible.")
                                          .arg(r.title, translated(r.region)) + copy);
    }
    add("support", TR("Prise en charge"), r.sha256Known || r.programKnown ? CheckState::Passed : CheckState::Warning,
        copyNote.isEmpty() ? TR("version reconstruite par ce moteur") : copyNote);
    return finish(Verdict::Ready, TR("%1 (%2) : prêt pour la décompilation.").arg(r.title, translated(r.region)) + copy);
}

} // namespace dbzl
