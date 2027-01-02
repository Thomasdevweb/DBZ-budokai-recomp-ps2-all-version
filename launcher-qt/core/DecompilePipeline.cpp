// FR : Chaîne DÉCOMPILER / reconstruction avant JOUER.
#include "core/DecompilePipeline.hpp"

#include "core/Lang.hpp"
#include "core/Sha256Stream.hpp"
#ifdef Q_OS_ANDROID
#include "core/AndroidHost.hpp"
#endif

#include "core/DiscImage.hpp"
#include "core/FileHasher.hpp"
#include "core/IsoManager.hpp"
#include "core/JsonFile.hpp"
#include "core/Logger.hpp"
#include "core/ProcessRunner.hpp"
#include "core/SettingsManager.hpp"
#include "launcher_core.h" // lc_jobs_for_memory (memory audit 2026-12-12)

#include "analyzer/report.hpp"
#include "extractor/extract.hpp"
#include "platform/file.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QSaveFile>
#include <QStorageInfo>
#include <QTextStream>


#include <algorithm>
#include <memory>

namespace dbzl {

namespace {

const char* const kStepIds[] = {"verify", "filesystem", "extract", "analysis", "translate", "compile", "final"};
// Share of the total time of each step, measured on the development PC
// (Ryzen 5 5600, NVMe, SLPS-25174): hash ~5 s, extraction ~15 s, analysis
// ~1 s, translation ~1 s, compilation ~100 s. Used only to combine the real
// per-step fractions into one global bar.
const double kStepWeights[] = {4, 1, 12, 1, 1, 79, 2};
constexpr qint64 kSpaceMargin = 512ll * 1024 * 1024; // sources, objects and the library

QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODate); }

QString fileSha(const QString& path) {
    const HashResult h = sha256File(path);
    return h.status == HashResult::Status::Ok ? h.sha256 : QString();
}

QString fileStamp(const QString& path) {
    const QFileInfo fi(path);
    return QStringLiteral("%1:%2").arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch());
}

bool writeText(const QString& path, const QByteArray& bytes, QString* err) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
        if (err) *err = QStringLiteral("%1 : %2").arg(path, f.errorString());
        return false;
    }
    return true;
}

} // namespace

struct DecompilePipeline::Ctx {
    Project project;
    QString ws, extracted, source, build, reports, logs;
    QJsonObject manifest;
    ProgressFn progress;
    const std::atomic_bool* cancel = nullptr;
    QElapsedTimer total, stepTimer;
    PipelineResult result;
    PipelineProgress p;
    std::unique_ptr<QFile> log;
    QProcessEnvironment env;
    std::vector<ps2::IsoEntry> files; // step 2 -> step 3, sorted by LBA
    bool linkNeeded = true;

    bool cancelled() const { return cancel && cancel->load(); }
    bool stepDone(int i) const {
        return manifest.value(QStringLiteral("steps")).toObject().value(QString::fromLatin1(kStepIds[i])).toObject().value(QStringLiteral("done")).toBool();
    }
    QJsonObject stepData(int i) const {
        return manifest.value(QStringLiteral("steps")).toObject().value(QString::fromLatin1(kStepIds[i])).toObject();
    }
    bool markDone(int i, QJsonObject data, QString* err) {
        data.insert(QStringLiteral("done"), true);
        data.insert(QStringLiteral("finished"), now());
        data.insert(QStringLiteral("seconds"), double(stepTimer.elapsed()) / 1000.0);
        QJsonObject steps = manifest.value(QStringLiteral("steps")).toObject();
        steps.insert(QString::fromLatin1(kStepIds[i]), data);
        manifest.insert(QStringLiteral("steps"), steps);
        return writeJsonAtomic(ws + QStringLiteral("/manifest.json"), manifest, err);
    }
    void say(const QString& s) {
        Logger::instance().info(QStringLiteral("pipeline"), project.id + QStringLiteral(": ") + s);
        if (log && log->isOpen()) {
            log->write((now() + QLatin1Char(' ') + s + QLatin1Char('\n')).toUtf8());
            log->flush();
        }
    }
    void warn(const QString& s) {
        result.warnings << s;
        ++p.warnings;
        Logger::instance().warning(QStringLiteral("pipeline"), project.id + QStringLiteral(": ") + s);
        if (log && log->isOpen()) {
            log->write((now() + QStringLiteral(" AVERTISSEMENT ") + s + QLatin1Char('\n')).toUtf8());
            log->flush();
        }
    }
    bool fail(const QString& s) {
        result.status = PipelineResult::Status::Failed;
        result.message = s;
        say(QStringLiteral("ÉCHEC : ") + s);
        return false;
    }
    bool cancelNow() {
        result.status = PipelineResult::Status::Cancelled;
        result.message = TR("Opération annulée. Le travail déjà fait est conservé et sera repris.");
        say(TR("annulé"));
        return false;
    }
    void begin(int step) {
        p.step = step + 1;
        p.stepTitle = stepTitles().value(step);
        p.stepFraction = 0;
        p.bytesDone = p.bytesTotal = 0;
        p.itemsDone = p.itemsTotal = 0;
        p.bytesPerSecond = 0;
        p.detail.clear();
        p.skipped = false;
        stepTimer.restart();
        say(QStringLiteral("étape %1/7 : %2").arg(step + 1).arg(p.stepTitle));
        emitNow();
    }
    void update(double fraction, const QString& detail = {}) {
        p.stepFraction = std::clamp(fraction, 0.0, 1.0);
        if (!detail.isNull()) p.detail = detail;
        emitNow();
    }
    void emitNow() {
        double sum = 0, before = 0;
        for (int i = 0; i < 7; ++i) {
            sum += kStepWeights[i];
            if (i < p.step - 1) before += kStepWeights[i];
        }
        p.globalFraction = (before + kStepWeights[p.step - 1 < 0 ? 0 : p.step - 1] * p.stepFraction) / sum;
        p.elapsedMs = total.elapsed();
        const qint64 ms = stepTimer.elapsed();
        p.bytesPerSecond = (p.bytesDone > 0 && ms > 200) ? double(p.bytesDone) * 1000.0 / double(ms) : 0.0;
        if (progress) progress(p);
    }
};

PipelineOptions pipelineOptionsFrom(const SettingsManager& s) {
    PipelineOptions o;
    o.threads = s.effectiveThreads();
    const int mem = s.intValue(QStringLiteral("performance/memoryLimitMiB"));
    if (mem > 0) {
        o.threads = std::max(1, std::min(o.threads, mem / 600));
        o.bufferBytes = std::clamp<qint64>(qint64(mem) * 1024 * 1024 / 16, 1 << 20, 4 << 20);
    } else if (s.intValue(QStringLiteral("performance/threads")) <= 0) {
        // automatic: as many compilations as the available memory holds
        // (measured ~450 MiB each on the 8 GB laptop), not one per thread
        o.threads = lc_jobs_for_memory(o.threads, lc_ram_avail_mib(), LC_COMPILE_JOB_MIB, LC_RAM_RESERVE_MIB);
    }
    o.lowPriority = s.boolValue(QStringLiteral("performance/lowPriority"));
    o.useHashCache = s.boolValue(QStringLiteral("performance/cacheEnabled"));
    o.reverifyExtracted = s.boolValue(QStringLiteral("games/reverifyExtracted"));
    return o;
}

QStringList DecompilePipeline::stepTitles() {
    return {TR("Vérification de l'ISO"),       TR("Analyse du système de fichiers"),
            TR("Extraction des données"),      TR("Analyse des exécutables et des formats"),
            TR("Traduction statique du code"), TR("Compilation native"),
            TR("Vérification finale")};
}

DecompilePipeline::DecompilePipeline(GameManager& games, QString projectId, Toolchain tools, PipelineOptions options)
    : games_(games), id_(std::move(projectId)), tools_(std::move(tools)), opt_(options) {}

// ---------------------------------------------------------------- 1. ISO --
bool DecompilePipeline::stepVerify(Ctx& c) {
    c.begin(0);
    if (!QFileInfo::exists(c.project.isoPath))
        return c.fail(TR("ISO introuvable : %1\nRebranchez le disque qui la contient, ou ajoutez-la à nouveau "
                                     "(AJOUTER / REMPLACER) si elle a été déplacée.")
                          .arg(c.project.isoPath));
    IsoManager im(GameCatalog::builtin(), opt_.useHashCache ? games_.layout().cache() + QStringLiteral("/sha256.json") : QString());
    const DiscReport r = im.inspect(c.project.isoPath, [&](qint64 done, qint64 total) {
        c.p.bytesDone = done;
        c.p.bytesTotal = total;
        c.update(total > 0 ? double(done) / double(total) : 1.0, TR("Empreinte SHA-256 de %1").arg(c.project.isoFileName));
    }, c.cancel);
    if (r.verdict == Verdict::Cancelled) return c.cancelNow();
    if (r.sha256 != c.project.sha256)
        return c.fail(TR("L'ISO %1 a changé depuis son ajout (SHA-256 %2 au lieu de %3). Elle n'est pas utilisée : "
                                     "ajoutez-la comme nouveau projet si c'est voulu.")
                          .arg(c.project.isoPath, r.sha256, c.project.sha256));
    if (!r.canDecompile()) return c.fail(r.verdictMessage);
    c.update(1.0, r.sha256FromCache ? TR("empreinte connue (fichier inchangé)") : TR("empreinte vérifiée"));
    return true;
}

// ---------------------------------------------------- 2. file system ---
bool DecompilePipeline::stepFilesystem(Ctx& c) {
    c.begin(1);
    QString err;
    auto disc = DiscImage::open(c.project.isoPath, &err);
    if (!disc || !disc->iso()) return c.fail(TR("système de fichiers illisible : %1").arg(disc ? disc->isoError() : err));
    const ps2::IsoImage& iso = *disc->iso();
    QJsonArray arr;
    c.files.clear();
    qint64 bytes = 0;
    for (const ps2::IsoEntry& e : iso.entries()) {
        QJsonObject o;
        o.insert(QStringLiteral("path"), QString::fromStdString(e.path));
        o.insert(QStringLiteral("lba"), qint64(e.lba));
        o.insert(QStringLiteral("size"), qint64(e.size));
        o.insert(QStringLiteral("directory"), e.is_directory);
        arr.append(o);
        if (!e.is_directory) {
            c.files.push_back(e);
            bytes += e.size;
        }
    }
    std::sort(c.files.begin(), c.files.end(), [](const ps2::IsoEntry& a, const ps2::IsoEntry& b) { return a.lba < b.lba; });
    QJsonObject root;
    root.insert(QStringLiteral("volume"), QString::fromStdString(iso.volume().volume_id).trimmed());
    root.insert(QStringLiteral("blocks"), qint64(iso.volume().volume_space_blocks));
    root.insert(QStringLiteral("entries"), arr);
    QJsonArray warn;
    for (const auto& w : iso.warnings()) warn.append(QString::fromStdString(w));
    root.insert(QStringLiteral("warnings"), warn);
    if (!writeJsonAtomic(c.reports + QStringLiteral("/filesystem.json"), root, &err)) return c.fail(err);

    // free space for what is not extracted yet
    qint64 already = 0;
    if (c.stepDone(2) || !opt_.copyDiscFiles) already = bytes;
    const QStorageInfo st(c.ws);
    const qint64 need = (bytes - already) + kSpaceMargin;
    if (st.isValid() && st.bytesAvailable() < need)
        return c.fail(TR("Espace disque insuffisant sur %1 : %2 Go nécessaires, %3 Go disponibles.")
                          .arg(st.rootPath())
                          .arg(double(need) / 1e9, 0, 'f', 1)
                          .arg(double(st.bytesAvailable()) / 1e9, 0, 'f', 1));
    c.p.itemsDone = c.p.itemsTotal = int(c.files.size());
    c.update(1.0, TR("%1 fichiers, %2 Mo").arg(c.files.size()).arg(bytes / 1048576));
    QJsonObject d;
    d.insert(QStringLiteral("files"), qint64(c.files.size()));
    d.insert(QStringLiteral("bytes"), bytes);
    return c.markDone(1, d, &err) || c.fail(err);
}

// ------------------------------------------------------- 3. extraction ---
bool DecompilePipeline::stepExtract(Ctx& c) {
    c.begin(2);
    if (!opt_.copyDiscFiles) {
        c.p.skipped = true;
        c.update(1.0, TR("les fichiers restent dans l'ISO (pas de copie sur cet appareil)"));
        return true; // not recorded: another device may copy them
    }
    const QString root = c.extracted + QStringLiteral("/files");
    const QString journalPath = c.extracted + QStringLiteral("/.journal");
    QDir().mkpath(root);
    struct Done {
        QString sha;
        qint64 size;
    };
    QHash<QString, Done> journal;
    {
        QFile j(journalPath);
        if (j.open(QIODevice::ReadOnly | QIODevice::Text)) {
            while (!j.atEnd()) {
                const QStringList f = QString::fromUtf8(j.readLine()).trimmed().split(QLatin1Char('\t'));
                if (f.size() == 3) journal.insert(f[2], {f[0], f[1].toLongLong()});
            }
        }
    }
    QFile journalOut(journalPath);
    if (!journalOut.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return c.fail(QStringLiteral("%1 : %2").arg(journalPath, journalOut.errorString()));

    QString err;
    auto disc = DiscImage::open(c.project.isoPath, &err);
    if (!disc || !disc->logical()) return c.fail(err);
    const ps2::Source& src = *disc->logical();

    qint64 total = 0;
    for (const auto& e : c.files) total += e.size;
    c.p.bytesTotal = total;
    c.p.itemsTotal = int(c.files.size());
    QByteArray buf(qsizetype(opt_.bufferBytes), Qt::Uninitialized);
    QJsonArray manifestFiles;
    int conflicts = 0;

    for (const ps2::IsoEntry& e : c.files) {
        if (c.cancelled()) return c.cancelNow();
        const QString isoPath = QString::fromStdString(e.path);
        std::filesystem::path hostFs;
        try {
            hostFs = ps2::safe_output_path(std::filesystem::path(root.toStdU16String()), e.path);
        } catch (const std::exception& ex) {
            c.warn(TR("chemin refusé (%1) : %2").arg(isoPath, QString::fromUtf8(ex.what())));
            continue;
        }
        const QString host = QString::fromStdU16String(hostFs.u16string());
        const QString rel = QDir(c.extracted).relativeFilePath(host);
        auto record = [&](const QString& sha) {
            QJsonObject o;
            o.insert(QStringLiteral("iso_path"), isoPath);
            o.insert(QStringLiteral("host_path"), rel);
            o.insert(QStringLiteral("lba"), qint64(e.lba));
            o.insert(QStringLiteral("size"), qint64(e.size));
            o.insert(QStringLiteral("sha256"), sha);
            manifestFiles.append(o);
        };
        const auto j = journal.constFind(isoPath);
        if (j != journal.cend() && QFileInfo(host).size() == j->size && QFileInfo(host).isFile() &&
            (!opt_.reverifyExtracted || fileSha(host) == j->sha)) {
            record(j->sha);
            c.p.bytesDone += e.size;
            ++c.p.itemsDone;
            c.update(total ? double(c.p.bytesDone) / double(total) : 1.0, isoPath);
            continue;
        }
        QDir().mkpath(QFileInfo(host).absolutePath());
        // copy through a .part file, hashed on the way
        const QString part = host + QStringLiteral(".part");
        QFile::remove(part); // only our own leftover
        QFile out(part);
        if (!out.open(QIODevice::WriteOnly)) return c.fail(QStringLiteral("%1 : %2").arg(part, out.errorString()));
        Sha256Stream md;
        std::uint64_t off = 0;
        while (off < e.size) {
            if (c.cancelled()) {
                out.close();
                QFile::remove(part);
                return c.cancelNow();
            }
            const std::size_t n = std::size_t(std::min<std::uint64_t>(std::uint64_t(buf.size()), e.size - off));
            try {
                src.read_at(e.byte_offset() + off, std::span(reinterpret_cast<std::uint8_t*>(buf.data()), n));
            } catch (const std::exception& ex) {
                return c.fail(TR("lecture de %1 dans l'ISO impossible : %2").arg(isoPath, QString::fromUtf8(ex.what())));
            }
            md.update(buf.constData(), n);
            if (out.write(buf.constData(), qint64(n)) != qint64(n))
                return c.fail(TR("écriture de %1 impossible : %2 (disque plein ?)").arg(part, out.errorString()));
            off += n;
            c.p.bytesDone += qint64(n);
            c.update(total ? double(c.p.bytesDone) / double(total) : 1.0, isoPath);
        }
        if (!out.flush()) return c.fail(QStringLiteral("%1 : %2").arg(part, out.errorString()));
        out.close();
        const QString sha = QString::fromLatin1(md.finish().toHex());
        if (!md.ok()) return c.fail(TR("SHA-256 indisponible sur ce système"));
        if (QFileInfo::exists(host)) {
            // a file we did not record (crash between rename and journal, or put there by someone else)
            if (fileSha(host) == sha) {
                QFile::remove(part);
            } else {
                const QString keep = host + QStringLiteral(".conflit-") + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
                if (!QFile::rename(host, keep)) return c.fail(TR("impossible de mettre de côté %1").arg(host));
                c.warn(TR("%1 existait avec un autre contenu : conservé sous %2").arg(rel, QFileInfo(keep).fileName()));
                ++conflicts;
            }
        }
        if (QFileInfo::exists(part) && !QFile::rename(part, host)) return c.fail(TR("renommage de %1 impossible").arg(part));
        journalOut.write(QStringLiteral("%1\t%2\t%3\n").arg(sha).arg(e.size).arg(isoPath).toUtf8());
        journalOut.flush();
        record(sha);
        ++c.p.itemsDone;
    }
    journalOut.close();
    QJsonObject m;
    m.insert(QStringLiteral("format"), QStringLiteral("dbzl-extract/1"));
    m.insert(QStringLiteral("iso_sha256"), c.project.sha256);
    m.insert(QStringLiteral("files"), manifestFiles);
    if (!writeJsonAtomic(c.extracted + QStringLiteral("/manifest.json"), m, &err)) return c.fail(err);
    QFile::remove(journalPath);
    QJsonObject d;
    d.insert(QStringLiteral("files"), manifestFiles.size());
    d.insert(QStringLiteral("bytes"), total);
    d.insert(QStringLiteral("conflicts"), conflicts);
    return c.markDone(2, d, &err) || c.fail(err);
}

// --------------------------------------------------------- 4. analysis ---
bool DecompilePipeline::stepAnalysis(Ctx& c) {
    c.begin(3);
    QString err;
    try {
        const ps2::ReadOnlyFile img(std::filesystem::path(c.project.isoPath.toStdU16String()));
        c.update(0.1, TR("ELF, modules IOP, archives AFS"));
        const ps2::GameReport rep = ps2::analyze_image(img, c.project.isoPath.toStdString(), {});
        const std::string json = ps2::report_to_json(rep);
        if (!writeText(c.reports + QStringLiteral("/analysis.json"), QByteArray::fromStdString(json), &err)) return c.fail(err);
        QJsonArray unknown;
        QJsonObject kinds;
        for (const ps2::FileReport& f : rep.files) {
            const QString k = QString::fromStdString(f.kind);
            kinds.insert(k, kinds.value(k).toInt() + 1);
            if (f.kind == "unknown" && !f.entry.is_directory) {
                QJsonObject o;
                o.insert(QStringLiteral("path"), QString::fromStdString(f.entry.path));
                o.insert(QStringLiteral("size"), qint64(f.entry.size));
                o.insert(QStringLiteral("signature"), QString::fromStdString(f.signature));
                unknown.append(o);
            }
        }
        QJsonObject u;
        u.insert(QStringLiteral("note"), TR("Formats non reconnus par l'analyseur : fichiers conservés tels quels dans extracted/, "
                                                        "ni convertis ni remplacés."));
        u.insert(QStringLiteral("files"), unknown);
        if (!writeJsonAtomic(c.reports + QStringLiteral("/unknown_formats.json"), u, &err)) return c.fail(err);
        QJsonObject d;
        d.insert(QStringLiteral("kinds"), kinds);
        d.insert(QStringLiteral("unknown"), unknown.size());
        d.insert(QStringLiteral("afsArchives"), qint64(rep.archives.size()));
        d.insert(QStringLiteral("iopModules"), qint64(rep.iop_modules.size()));
        c.update(1.0, TR("%1 format(s) non reconnu(s), conservé(s) tel(s) quel(s)").arg(unknown.size()));
        return c.markDone(3, d, &err) || c.fail(err);
    } catch (const std::exception& e) {
        return c.fail(TR("analyse impossible : %1").arg(QString::fromUtf8(e.what())));
    }
}

// ------------------------------------------------------ 5. translation ---
bool DecompilePipeline::stepTranslate(Ctx& c) {
    c.begin(4);
    QString err;
    const QString tmp = games_.layout().temporary() + QStringLiteral("/translate-") + c.project.id;
    QDir(tmp).removeRecursively(); // only our own leftover
    if (!QDir().mkpath(tmp)) return c.fail(TR("impossible de créer %1").arg(tmp));
    const QString P = QString::number(opt_.moduleParts), V = QString::number(opt_.vuParts);
    std::vector<Job> jobs = {
        {TR("traduction du code EE (ps2-recomp)"),
         {tools_.recomp(), c.project.isoPath, QStringLiteral("--select"), QStringLiteral("all"), QStringLiteral("--out"),
          tmp + QStringLiteral("/module.c"), QStringLiteral("--split"), P, QStringLiteral("--image-out"), tmp + QStringLiteral("/image.bin"),
          QStringLiteral("--report"), tmp + QStringLiteral("/recomp.json")},
         {}},
        {TR("traduction des microprogrammes VU1 (ps2-vurecomp)"),
         {tools_.vurecomp(), c.project.isoPath, QStringLiteral("--out"), tmp + QStringLiteral("/vu1.c"), QStringLiteral("--split"), V,
          QStringLiteral("--report"), tmp + QStringLiteral("/vu1.json")},
         {}},
    };
    c.p.itemsTotal = 2;
    ProcessRunner runner(c.env, c.log.get(), opt_.lowPriority);
    const JobOutcome o = runner.run(jobs, 2, c.cancel, [&](std::size_t i, qint64) {
        ++c.p.itemsDone;
        c.update(double(c.p.itemsDone) / 2.0, jobs[i].label + TR(" : terminé"));
    });
    if (o.cancelled) {
        QDir(tmp).removeRecursively();
        return c.cancelNow();
    }
    if (!o.ok) return c.fail(o.error);

    const QStringList produced = QDir(tmp).entryList(QDir::Files, QDir::Name);
    if (!produced.contains(QStringLiteral("image.bin")) || !produced.contains(QStringLiteral("recomp.json")))
        return c.fail(TR("la traduction n'a pas produit image.bin / recomp.json"));
    // a source/ left by an unfinished earlier run is kept aside, never overwritten
    if (!QDir(c.source).isEmpty()) {
        const QString keep = games_.layout().backups() + QLatin1Char('/') + c.project.id + QStringLiteral("-source-") +
                             QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        if (!QDir().rename(c.source, keep)) return c.fail(TR("impossible de mettre de côté %1").arg(c.source));
        c.warn(QStringLiteral("ancien dossier source/ conservé dans %1").arg(keep));
        QDir().mkpath(c.source);
    }
    QJsonObject sources;
    for (const QString& f : produced) {
        const QString sha = fileSha(tmp + QLatin1Char('/') + f);
        if (!QFile::rename(tmp + QLatin1Char('/') + f, c.source + QLatin1Char('/') + f))
            return c.fail(TR("impossible de placer %1 dans source/").arg(f));
        sources.insert(f, sha);
    }
    QDir(tmp).removeRecursively();
    QJsonObject d;
    d.insert(QStringLiteral("sources"), sources);
    d.insert(QStringLiteral("moduleParts"), opt_.moduleParts);
    d.insert(QStringLiteral("vuParts"), opt_.vuParts);
    return c.markDone(4, d, &err) || c.fail(err);
}

// ------------------------------------------------------ 6. compilation ---
bool DecompilePipeline::stepCompile(Ctx& c) {
    c.begin(5);
    QString err;
    const QJsonObject generated = c.stepData(4).value(QStringLiteral("sources")).toObject();
    QStringList units;
    for (auto it = generated.begin(); it != generated.end(); ++it)
        if (it.key().endsWith(QStringLiteral(".c"))) units << it.key();
    units.sort();
    if (units.isEmpty()) return c.fail(TR("aucune source C : la traduction (étape 5) n'est pas faite"));
    const QString objDir = c.build + QStringLiteral("/obj");
    QDir().mkpath(objDir);
    const QString unitsPath = c.build + QStringLiteral("/units.json");
    QJsonObject known = readJsonObject(unitsPath).value_or(QJsonObject{});
    if (!tools_.prepare(&err)) return c.fail(err); // Android: headers and Zig's library out of the APK
    // what an object depends on besides its source: compiler, processor, engine
    // headers. Their content, not the version or ps2-game's date (DEC-203): an
    // update that does not touch them keeps the objects (20 minutes on a phone)
    QCryptographicHash headers(QCryptographicHash::Sha256);
    const QDir hd(tools_.includeDir + QStringLiteral("/runtime"));
    for (const QString& h : hd.entryList({QStringLiteral("*.h")}, QDir::Files, QDir::Name)) headers.addData((h + fileSha(hd.filePath(h))).toUtf8());
    const QString common = QStringLiteral("%1|%2|%3|%4").arg(tools_.compilerLabel, tools_.cpu, QString::fromLatin1(headers.result().toHex()))
                               .arg(tools_.zig.isEmpty() ? 0 : QFileInfo(tools_.zig).size());

    std::vector<Job> jobs;
    QStringList jobUnits, keys;
    c.result.modifiedSources.clear();
    for (const QString& u : units) {
        const QString src = c.source + QLatin1Char('/') + u;
        if (!QFileInfo::exists(src)) return c.fail(TR("source manquante : %1").arg(src));
        const QString sha = fileSha(src);
        if (sha != generated.value(u).toString()) c.result.modifiedSources << u;
        const QString key = QString::fromLatin1(QCryptographicHash::hash((sha + QLatin1Char('|') + common).toUtf8(), QCryptographicHash::Sha256).toHex());
        keys << key;
        const QString obj = objDir + QLatin1Char('/') + u + QStringLiteral(".o");
        if (known.value(u).toObject().value(QStringLiteral("key")).toString() == key && QFileInfo::exists(obj)) {
            ++c.result.unitsReused;
            continue;
        }
        jobs.push_back({TR("compilation de %1").arg(u), tools_.compileArgs(src, obj + QStringLiteral(".new")), {}});
        if (jobs.back().argv.isEmpty()) return c.fail(QStringLiteral("arguments du compilateur trop longs pour %1").arg(u));
        jobUnits << u;
    }
    // longest units first (time of the previous compilation; never compiled: VU1
    // units first, they take 2-3 times longer than EE parts of the same size)
    {
        std::vector<std::size_t> order(jobs.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        auto cost = [&](std::size_t i) {
            const QString& u = jobUnits[qsizetype(i)];
            const double s = known.value(u).toObject().value(QStringLiteral("seconds")).toDouble(-1);
            if (s >= 0) return s;
            return (u.startsWith(QStringLiteral("vu1.")) ? 3.0 : 1.0) * double(QFileInfo(c.source + QLatin1Char('/') + u).size()) / 1e5;
        };
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return cost(a) > cost(b); });
        std::vector<Job> sortedJobs;
        QStringList sortedUnits;
        for (std::size_t i : order) {
            sortedJobs.push_back(jobs[i]);
            sortedUnits << jobUnits[qsizetype(i)];
        }
        jobs = std::move(sortedJobs);
        jobUnits = sortedUnits;
    }
    if (!c.result.modifiedSources.isEmpty())
        c.say(TR("sources modifiées depuis la traduction : %1").arg(c.result.modifiedSources.join(QStringLiteral(", "))));
    c.p.itemsTotal = int(jobs.size());
    c.update(jobs.empty() ? 1.0 : 0.0, jobs.empty() ? TR("aucune unité à recompiler")
                                                    : TR("%1 unité(s) à compiler avec %2 tâche(s) (%3)")
                                                          .arg(jobs.size())
                                                          .arg(opt_.threads)
                                                          .arg(tools_.compilerLabel));
    ProcessRunner runner(c.env, c.log.get(), opt_.lowPriority);
    runner.setMemoryGuard(LC_COMPILE_JOB_MIB, LC_RAM_RESERVE_MIB); // never start one more when memory runs low
    const auto finished = [&](std::size_t i, qint64 ms) {
        const QString u = jobUnits[qsizetype(i)];
        const QString obj = objDir + QLatin1Char('/') + u + QStringLiteral(".o");
        QFile::remove(obj); // our own previous object
        QFile::rename(obj + QStringLiteral(".new"), obj);
        QJsonObject e;
        e.insert(QStringLiteral("key"), keys[units.indexOf(u)]);
        e.insert(QStringLiteral("seconds"), double(ms) / 1000.0);
        known.insert(u, e);
        writeJsonAtomic(unitsPath, known); // progress survives a crash
        ++c.result.unitsCompiled;
        ++c.p.itemsDone;
        c.update(double(c.p.itemsDone) / double(jobs.size()), TR("%1 compilé").arg(u));
    };
    JobOutcome o = runner.run(jobs, opt_.threads, c.cancel, finished);
    if (!o.ok && !o.cancelled && !lc_generic_cpu() && c.result.modifiedSources.isEmpty()) {
        // DEC-180, as the SDL launcher (DEC-119): once more for a generic
        // processor, the units still to do. Not with sources the player
        // edited: the error is then most likely theirs.
        c.warn(TR("compilation impossible pour ce processeur précis, nouvel essai pour un processeur générique (%1)").arg(o.error));
        lc_use_generic_cpu();
        std::vector<Job> left;
        QStringList leftUnits;
        for (const QString& u : jobUnits) {
            const QString obj = objDir + QLatin1Char('/') + u + QStringLiteral(".o");
            if (known.value(u).toObject().value(QStringLiteral("key")).toString() == keys[units.indexOf(u)] && QFileInfo::exists(obj)) continue;
            left.push_back({TR("compilation de %1").arg(u),
                            tools_.compileArgs(c.source + QLatin1Char('/') + u, obj + QStringLiteral(".new")), {}});
            leftUnits << u;
        }
        jobs = std::move(left);
        jobUnits = leftUnits;
        c.p.itemsTotal = int(jobs.size());
        c.p.itemsDone = 0;
        o = runner.run(jobs, opt_.threads, c.cancel, finished);
    }
    if (o.cancelled) return c.cancelNow();
    if (!o.ok) return c.fail(o.error);
    // the library is relinked only if something changed or it is missing
    const QString unitsKey = QString::fromLatin1(QCryptographicHash::hash(keys.join(QLatin1Char(',')).toUtf8(), QCryptographicHash::Sha256).toHex());
    const auto stamp = readJsonObject(c.build + QStringLiteral("/build.json"));
    // a new ps2-game: linked and checked again (a few seconds), not compiled
    c.linkNeeded = !(stamp && stamp->value(QStringLiteral("units")).toString() == unitsKey &&
                     stamp->value(QStringLiteral("host")).toString() == fileStamp(tools_.game()) &&
                     QFileInfo::exists(c.build + QLatin1Char('/') + gameLibName()));
    c.manifest.insert(QStringLiteral("unitsKey"), unitsKey);
    QJsonObject d;
    d.insert(QStringLiteral("units"), units.size());
    d.insert(QStringLiteral("compiled"), c.result.unitsCompiled);
    d.insert(QStringLiteral("reused"), c.result.unitsReused);
    return c.markDone(5, d, &err) || c.fail(err);
}

// ------------------------------------------------------- 7. final check ---
bool DecompilePipeline::stepFinal(Ctx& c) {
    c.begin(6);
    QString err;
    const QString lib = c.build + QLatin1Char('/') + gameLibName();
    if (opt_.copyDiscFiles && !QFileInfo::exists(c.extracted + QStringLiteral("/manifest.json")))
        return c.fail(TR("extraction incomplète : extracted/manifest.json absent"));
    for (const char* f : {"image.bin", "recomp.json"})
        if (!QFileInfo::exists(c.source + QLatin1Char('/') + QString::fromLatin1(f)))
            return c.fail(TR("fichier nécessaire au jeu absent : source/%1").arg(QString::fromLatin1(f)));
    if (!c.linkNeeded) {
        c.update(1.0, TR("bibliothèque du jeu à jour"));
        return c.markDone(6, {}, &err) || c.fail(err);
    }
    const QJsonObject generated = c.stepData(4).value(QStringLiteral("sources")).toObject();
    QStringList objs;
    for (auto it = generated.begin(); it != generated.end(); ++it)
        if (it.key().endsWith(QStringLiteral(".c"))) objs << c.build + QStringLiteral("/obj/") + it.key() + QStringLiteral(".o");
    objs.sort();
    const QString fresh = lib + QStringLiteral(".new");
    QFile::remove(fresh);
    QProcessEnvironment env = c.env;
    env.insert(QStringLiteral("PS2_RUNNER_GAMELIB"), fresh);
    std::vector<Job> jobs = {{TR("édition de liens de %1").arg(gameLibName()), tools_.linkArgs(objs, fresh), {}}};
    ProcessRunner link(c.env, c.log.get(), opt_.lowPriority);
    c.p.itemsTotal = 2;
    c.update(0.1, TR("édition de liens"));
    JobOutcome o = link.run(jobs, 1, c.cancel);
    if (o.cancelled) return c.cancelNow();
    if (!o.ok) return c.fail(o.error);
    c.p.itemsDone = 1;
    c.update(0.6, QStringLiteral("ps2-game --check-lib : chaque symbole du jeu doit être résolu"));
#ifdef Q_OS_ANDROID
    if (!android::checkGameLibrary(fresh, &err)) return c.fail(err);
#else
    ProcessRunner check(env, c.log.get(), false);
    o = check.run({{TR("vérification de %1").arg(gameLibName()), {tools_.game(), QStringLiteral("--check-lib")}, {}}}, 1, c.cancel);
    if (o.cancelled) return c.cancelNow();
    if (!o.ok) return c.fail(o.error);
#endif
    // keep the previous library until the new one is in place
    const QString prev = lib + QStringLiteral(".prev");
    QFile::remove(prev);
    if (QFileInfo::exists(lib) && !QFile::rename(lib, prev)) return c.fail(TR("impossible de remplacer %1").arg(lib));
    if (!QFile::rename(fresh, lib)) {
        QFile::rename(prev, lib);
        return c.fail(TR("impossible de placer %1").arg(lib));
    }
    QJsonObject stamp;
    stamp.insert(QStringLiteral("units"), c.manifest.value(QStringLiteral("unitsKey")).toString());
    stamp.insert(QStringLiteral("compiler"), tools_.compilerLabel);
    stamp.insert(QStringLiteral("cpu"), tools_.cpu);
    stamp.insert(QStringLiteral("host"), fileStamp(tools_.game()));
    stamp.insert(QStringLiteral("version"), QStringLiteral(DBZL_VERSION));
    stamp.insert(QStringLiteral("isoSha256"), c.project.sha256);
    stamp.insert(QStringLiteral("built"), now());
    if (!writeJsonAtomic(c.build + QStringLiteral("/build.json"), stamp, &err)) return c.fail(err);
    c.p.itemsDone = 2;
    c.update(1.0, TR("%1 vérifiée").arg(gameLibName()));
    return c.markDone(6, {}, &err) || c.fail(err);
}

// ------------------------------------------------------------- driver ----
bool DecompilePipeline::runSteps(Ctx& c, int first, int last) {
    using StepFn = bool (DecompilePipeline::*)(Ctx&);
    static const StepFn steps[] = {&DecompilePipeline::stepVerify,    &DecompilePipeline::stepFilesystem, &DecompilePipeline::stepExtract,
                                   &DecompilePipeline::stepAnalysis,  &DecompilePipeline::stepTranslate,  &DecompilePipeline::stepCompile,
                                   &DecompilePipeline::stepFinal};
    for (int i = first; i <= last; ++i) {
        if (c.cancelled()) return c.cancelNow();
        // finished data steps are not redone (resume); verification, compilation and the
        // final check are always run (cheap or incremental)
        const bool resumable = i == 2 || i == 3 || i == 4;
        if (resumable && c.stepDone(i)) {
            c.begin(i);
            c.p.skipped = true;
            c.update(1.0, TR("déjà fait"));
            continue;
        }
        if (!(this->*steps[i])(c)) return false;
    }
    return true;
}

bool translationOutdated(const Project& project, const GameCatalog& catalog) {
    const auto cv = catalog.find(project.serial);
    // another copy may hold a program that never gets the variant (DEC-220): no endless question
    if (!cv || cv->variants.isEmpty() || !cv->knownSha256.contains(project.sha256)) return false;
    const auto report = readJsonObject(project.dir + QStringLiteral("/source/recomp.json"));
    if (!report || !report->value(QStringLiteral("code_variants")).isArray()) return false;
    QStringList has;
    for (const QJsonValue& v : report->value(QStringLiteral("code_variants")).toArray()) has << v.toObject().value(QStringLiteral("name")).toString();
    for (const QString& want : cv->variants)
        if (!has.contains(want)) return true;
    return false;
}

PipelineResult DecompilePipeline::execute(bool full, bool verifyIso, const ProgressFn& progress, const std::atomic_bool* cancel) {
    Ctx c;
    const auto pr = games_.find(id_);
    if (!pr) {
        c.result.message = TR("projet inconnu : %1").arg(id_);
        return c.result;
    }
    c.project = *pr;
    c.progress = progress;
    c.cancel = cancel;
    c.ws = pr->dir;
    c.extracted = pr->dir + QStringLiteral("/extracted");
    c.source = pr->dir + QStringLiteral("/source");
    c.build = pr->dir + QStringLiteral("/build");
    c.reports = pr->dir + QStringLiteral("/reports");
    c.logs = pr->dir + QStringLiteral("/logs");
    for (const QString& d : {c.extracted, c.source, c.build, c.reports, c.logs}) QDir().mkpath(d);
    c.manifest = readJsonObject(pr->dir + QStringLiteral("/manifest.json")).value_or(QJsonObject{});
    if (c.manifest.value(QStringLiteral("sha256")).toString() != pr->sha256) {
        c.result.message = TR("manifest.json absent ou d'un autre disque : rien n'est fait");
        return c.result;
    }
    c.log = std::make_unique<QFile>(c.logs + (full ? QStringLiteral("/decompile.log") : QStringLiteral("/build.log")));
    (void)c.log->open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
    c.env = QProcessEnvironment::systemEnvironment();
    const QString zc = games_.layout().cache() + QStringLiteral("/zig");
    c.env.insert(QStringLiteral("ZIG_GLOBAL_CACHE_DIR"), zc);
    c.env.insert(QStringLiteral("ZIG_LOCAL_CACHE_DIR"), zc);
    if (!tools_.zigLib.isEmpty()) c.env.insert(QStringLiteral("ZIG_LIB_DIR"), tools_.zigLib); // Android
    c.total.start();
    c.stepTimer.start();
    QString err;
    bool ok = true;
    if (full) {
        games_.setState(pr->id, ProjectState::Decompiling, &err);
        // saved with the next finished step; the old source/ goes to the backups
        if (c.stepDone(4) && translationOutdated(*pr, GameCatalog::builtin())) {
            QJsonObject steps = c.manifest.value(QStringLiteral("steps")).toObject();
            steps.remove(QString::fromLatin1(kStepIds[4]));
            c.manifest.insert(QStringLiteral("steps"), steps);
        }
        ok = runSteps(c, 0, 6);
    } else {
        for (int i = opt_.copyDiscFiles ? 2 : 3; i <= 4 && ok; ++i)
            if (!c.stepDone(i))
                ok = c.fail(TR("La décompilation n'est pas terminée (étape %1/7) : relancez DÉCOMPILER.").arg(i + 1));
        if (ok && verifyIso) ok = runSteps(c, 0, 0);
        if (ok) ok = runSteps(c, 5, 6);
    }
    if (ok) {
        c.result.status = PipelineResult::Status::Succeeded;
        c.result.message = full ? TR("Décompilation terminée et vérifiée en %1 s.").arg(double(c.total.elapsed()) / 1000.0, 0, 'f', 1)
                                : TR("Jeu prêt : %1 unité(s) recompilée(s), %2 réutilisée(s).")
                                      .arg(c.result.unitsCompiled)
                                      .arg(c.result.unitsReused);
        c.say(c.result.message);
        if (!games_.setState(pr->id, ProjectState::Decompiled, &err)) c.warn(err);
    } else if (c.result.status == PipelineResult::Status::Failed && full) {
        games_.setState(pr->id, ProjectState::Failed, &err);
    }
    return c.result;
}

PipelineResult DecompilePipeline::decompile(const ProgressFn& progress, const std::atomic_bool* cancel) {
    return execute(true, true, progress, cancel);
}

PipelineResult DecompilePipeline::rebuild(bool verifyIso, const ProgressFn& progress, const std::atomic_bool* cancel) {
    return execute(false, verifyIso, progress, cancel);
}

} // namespace dbzl
