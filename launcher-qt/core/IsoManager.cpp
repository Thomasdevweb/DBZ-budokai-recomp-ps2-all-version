// FR : Vérification d'une ISO.
#include "core/IsoManager.hpp"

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
        add("exists", QStringLiteral("Fichier présent"), CheckState::Failed, QStringLiteral("le fichier n'existe pas"));
        return finish(Verdict::Invalid, QStringLiteral("Fichier introuvable."));
    }
    if (!fi.isFile()) {
        add("exists", QStringLiteral("Fichier présent"), CheckState::Failed, QStringLiteral("ce chemin n'est pas un fichier"));
        return finish(Verdict::Invalid, QStringLiteral("Ce chemin n'est pas un fichier."));
    }
    add("exists", QStringLiteral("Fichier présent"), CheckState::Passed, {});
    r.size = fi.size();
    r.modified = fi.lastModified();
    QString openError;
    std::unique_ptr<DiscImage> disc = fi.isReadable() ? DiscImage::open(r.path, &openError) : nullptr;
    if (!disc) {
        add("readable", QStringLiteral("Lecture autorisée"), CheckState::Failed,
            openError.isEmpty() ? QStringLiteral("permissions insuffisantes") : openError);
        return finish(Verdict::Invalid, QStringLiteral("Le fichier ne peut pas être lu (permissions insuffisantes ?)."));
    }
    add("readable", QStringLiteral("Lecture autorisée"), CheckState::Passed, {});

    // 3. container and file system
    r.container = disc->format();
    if (r.container == ContainerFormat::Unknown && disc->gameCube()) {
        add("format", QStringLiteral("Format de l'image"), CheckState::Passed, QStringLiteral("disque GameCube (GCM)")); // DEC-139
    } else if (r.container == ContainerFormat::Unknown) {
        add("format", QStringLiteral("Format de l'image"), CheckState::Warning, containerName(r.container));
    } else {
        add("format", QStringLiteral("Format de l'image"), CheckState::Passed, containerName(r.container));
        if (const ps2::IsoImage* iso = disc->iso()) {
            r.volumeId = QString::fromStdString(iso->volume().volume_id).trimmed();
            const std::uint64_t logicalSize = disc->logical()->size();
            if (logicalSize < iso->volume_bytes()) {
                add("filesystem", QStringLiteral("Système de fichiers ISO 9660"), CheckState::Failed,
                    QStringLiteral("image tronquée : %1 octets lus, le volume en déclare %2").arg(logicalSize).arg(iso->volume_bytes()));
                return finish(Verdict::Invalid, QStringLiteral("Image incomplète ou endommagée (fichier plus court que le volume)."));
            }
            add("filesystem", QStringLiteral("Système de fichiers ISO 9660"), CheckState::Passed,
                (r.volumeId.isEmpty() ? QString() : QStringLiteral("volume « %1 », ").arg(r.volumeId)) +
                    QStringLiteral("%1 fichiers et dossiers").arg(iso->entries().size()));
        } else {
            add("filesystem", QStringLiteral("Système de fichiers ISO 9660"), CheckState::Failed, disc->isoError());
            return finish(Verdict::Invalid,
                          QStringLiteral("Image endommagée : système de fichiers illisible (%1).").arg(disc->isoError()));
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
            add("sha256", QStringLiteral("Empreinte SHA-256"), CheckState::Skipped, QStringLiteral("annulé"));
            return finish(Verdict::Cancelled, QStringLiteral("Vérification annulée."));
        }
        if (h.status != HashResult::Status::Ok) {
            add("sha256", QStringLiteral("Empreinte SHA-256"), CheckState::Failed, h.error);
            return finish(Verdict::Invalid, QStringLiteral("Lecture complète impossible : %1").arg(h.error));
        }
        r.sha256 = h.sha256;
        storeHash(r.path, r.size, mtimeMs, r.sha256);
    }

    // 5-6. platform from the disc's own structures
    PlatformDetector detector;
    const DetectionResult det = detector.detect(*disc);
    r.platformMessage = det.message;
    if (!det.best) {
        add("sha256", QStringLiteral("Empreinte SHA-256"), CheckState::Passed, r.sha256);
        add("platform", QStringLiteral("Plateforme"), CheckState::Failed, det.message);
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
    } else {
        r.region = GameCatalog::regionFromSerial(r.serial);
        r.support = SupportLevel::Unknown;
    }
    // DEC-139: other platforms tell their region themselves (GameCube header)
    if (r.region.isEmpty()) r.region = det.best->facts.value(QStringLiteral("region"));
    add("sha256", QStringLiteral("Empreinte SHA-256"), CheckState::Passed,
        r.sha256Known ? QStringLiteral("%1 (copie de référence connue)").arg(r.sha256)
                      : QStringLiteral("%1 (copie non répertoriée)").arg(r.sha256));
    add("platform", QStringLiteral("Plateforme"),
        det.best->confidence == Confidence::Certain ? CheckState::Passed : CheckState::Warning, det.message);
    add("serial", QStringLiteral("Serial et région"), r.serial.isEmpty() ? CheckState::Warning : CheckState::Passed,
        r.serial.isEmpty() ? (r.platformId == QStringLiteral("ps2") ? QStringLiteral("serial introuvable dans SYSTEM.CNF")
                                                                    : QStringLiteral("code du jeu introuvable"))
                           : QStringLiteral("%1 — %2").arg(r.serial, r.region.isEmpty() ? QStringLiteral("région inconnue") : r.region));

    // 9. supported?
    if (det.best->confidence != Confidence::Certain) {
        add("support", QStringLiteral("Prise en charge"), CheckState::Failed, det.message);
        return finish(Verdict::Invalid, det.message);
    }
    if (!r.platformEnabled) {
        // DEC-139: a game of the catalogue on another platform (GameCube) is
        // named, and shown not supported: only PS2 code is rebuilt
        const QString m = r.title.isEmpty()
                              ? det.message
                              : QStringLiteral("%1 (%2, %3, %4) est reconnu, mais ce moteur ne reconstruit que des jeux PlayStation 2 : "
                                               "non pris en charge (DBZ Studio peut lire ses fichiers).")
                                    .arg(r.title, r.platformName, r.region.isEmpty() ? QStringLiteral("région inconnue") : r.region, r.serial);
        add("support", QStringLiteral("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    if (r.support == SupportLevel::Unknown) {
        const QString m = QStringLiteral("Jeu PlayStation 2 %1 : il ne fait pas partie des jeux reconstruits par ce moteur.")
                              .arg(r.serial.isEmpty() ? QStringLiteral("inconnu") : r.serial);
        add("support", QStringLiteral("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    if (r.support == SupportLevel::Recognized) {
        // the versions of the same game the engine rebuilds (DEC-128: JAP, EUR, USA for Budokai 1)
        QStringList rebuilt;
        for (const CatalogVersion& v : catalog_.versions())
            if (GameCatalog::rebuilt(v.support) && (v.gameId == r.gameId || r.gameId.isEmpty())) rebuilt << v.serial;
        const QString m = QStringLiteral("%1 (%2, %3) est reconnu, mais le moteur ne reconstruit pour l'instant que %4 : "
                                         "le code de cette version est différent et n'a jamais été traduit ni testé.")
                              .arg(r.title, r.region, r.serial,
                                   rebuilt.isEmpty() ? QStringLiteral("d'autres jeux") : QStringLiteral("les versions ") + rebuilt.join(QStringLiteral(", ")));
        add("support", QStringLiteral("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    if (r.container != ContainerFormat::Iso2048) {
        const QString m = QStringLiteral("Format %1 reconnu, mais la reconstruction n'accepte pour l'instant que les ISO à "
                                         "secteurs de 2048 octets (le runtime lit ce format seulement).")
                              .arg(containerName(r.container));
        add("support", QStringLiteral("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    // DEC-177: the right game, but not one of the verified dumps (modified, translated, badly copied)
    // FR : le bon jeu, mais pas une copie vérifiée : refusée, avec son empreinte
    if (!r.sha256Known) {
        const QString m = QStringLiteral("%1 (%2, %3) est pris en charge, mais cette ISO n'est pas une copie vérifiée : elle est modifiée, "
                                         "traduite, abîmée ou jamais répertoriée. Refaites une copie de votre disque original. Empreinte SHA-256 : %4")
                              .arg(r.title, r.region, r.serial, r.sha256);
        add("support", QStringLiteral("Prise en charge"), CheckState::Failed, m);
        return finish(Verdict::Unsupported, m);
    }
    if (r.support == SupportLevel::Experimental) { // DEC-191: offered, never presented as tested
        add("support", QStringLiteral("Prise en charge"), CheckState::Warning, QStringLiteral("version expérimentale"));
        return finish(Verdict::Ready, QStringLiteral("%1 (%2) : prêt pour la décompilation. Version expérimentale : essayée jusqu'aux combats, pas "
                                                     "sur tout le jeu. Un arrêt ou un défaut d'image ou de son est possible.")
                                          .arg(r.title, r.region));
    }
    add("support", QStringLiteral("Prise en charge"), CheckState::Passed, QStringLiteral("version reconstruite par ce moteur"));
    return finish(Verdict::Ready, QStringLiteral("%1 (%2) : prêt pour la décompilation.").arg(r.title, r.region));
}

} // namespace dbzl
