// FR : Lecture de l'ISO (lecture seule), des archives AFS et catalogue des textures et modèles pour DBZ Studio (DEC-102).
#include "game_data.h"

#include "core/error.hpp"
#include "formats/afs.hpp"
#include "formats/system_cnf.hpp"
#include "iso/iso9660.hpp"
#include "platform/file.hpp"

#include <QDir>
#include <QFile>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QTextStream>

#include <exception>

QString TexRef::label() const {
    const char* fmt = t.psm == DBZ_PSMT8 ? "8 bits" : t.psm == DBZ_PSMT4 ? "4 bits" : "32 bits";
    return QStringLiteral("%1 x %2, %3").arg(t.w).arg(t.h).arg(QLatin1String(fmt));
}

QString TexRef::fileStem() const {
    QString where = QStringLiteral("e%1_0x%2_t%3").arg(entry, 4, 10, QChar('0')).arg(arcOff, 0, 16).arg(index, 3, 10, QChar('0'));
    return name ? QStringLiteral("%1_%2").arg(name, 16, 16, QChar('0')).arg(where) : where;
}

QString ModelRef::label() const {
    QString s = bundleFile >= 0 ? QStringLiteral("Entrée %1, fichier %2 du paquet").arg(entry).arg(bundleFile)
                                : QStringLiteral("Entrée %1").arg(entry);
    return s;
}

GameData::GameData() : cache_(256 * 1024) {} // KiB: 256 MiB of entries kept
GameData::~GameData() = default;

bool GameData::open(const QString& isoPath, QString* err) {
    try {
        auto file = std::make_unique<ps2::ReadOnlyFile>(std::filesystem::path(isoPath.toStdU16String()));
        auto iso = std::make_unique<ps2::IsoImage>(*file);
        std::vector<AfsInfo> archives;
        for (const auto& e : iso->entries()) {
            if (e.is_directory || !QString::fromStdString(e.path).endsWith(QLatin1String(".AFS"), Qt::CaseInsensitive)) continue;
            ps2::IsoFileSource src = iso->open(e);
            if (!ps2::is_afs(src)) continue;
            ps2::AfsArchive a = ps2::parse_afs(src);
            AfsInfo info;
            info.path = QString::fromStdString(e.path);
            info.lba = e.lba;
            info.size = e.size;
            for (const auto& x : a.entries)
                info.entries.push_back({x.offset, x.size, QString::fromStdString(ps2::signature_of(src, x.offset, x.size))});
            archives.push_back(std::move(info));
        }
        QString boot, volume = QString::fromStdString(iso->volume().volume_id).trimmed();
        if (auto cnf = iso->find("/SYSTEM.CNF"); cnf && cnf->size <= 64 * 1024) {
            ps2::IsoFileSource src = iso->open(*cnf);
            auto text = src.read_vec(0, cnf->size);
            ps2::SystemCnf c = ps2::parse_system_cnf(text);
            boot = QString::fromStdString(c.serial.empty() ? c.boot_path : c.serial);
        }
        QMutexLocker lock(&mutex_);
        cache_.clear();
        textures_.clear();
        models_.clear();
        catalogued_ = false;
        iso_ = std::move(iso);
        file_ = std::move(file);
        archives_ = std::move(archives);
        isoPath_ = isoPath;
        boot_ = boot;
        volume_ = volume;
        return true;
    } catch (const std::exception& e) {
        if (err) *err = QString::fromUtf8(e.what());
        return false;
    }
}

int GameData::archiveIndex(const QString& path) const {
    for (size_t i = 0; i < archives_.size(); ++i)
        if (archives_[i].path.compare(path, Qt::CaseInsensitive) == 0) return static_cast<int>(i);
    return -1;
}

// FR : lecture sous verrou : le fichier ISO partagé n'est pas sûr entre threads.
QByteArray GameData::readRaw(int arch, int entry) const {
    if (!iso_ || arch < 0 || arch >= static_cast<int>(archives_.size())) return {};
    const AfsInfo& a = archives_[static_cast<size_t>(arch)];
    if (entry < 0 || entry >= static_cast<int>(a.entries.size())) return {};
    const AfsEntryInfo& e = a.entries[static_cast<size_t>(entry)];
    QByteArray out(static_cast<qsizetype>(e.size), Qt::Uninitialized);
    try {
        ps2::IsoEntry ie;
        ie.path = a.path.toStdString();
        ie.lba = a.lba;
        ie.size = a.size;
        ps2::IsoFileSource src = iso_->open(ie);
        src.read_at(e.offset, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(out.data()), out.size()));
    } catch (const std::exception&) {
        return {};
    }
    return out;
}

QByteArray GameData::entry(int arch, int entry) const {
    const qint64 key = static_cast<qint64>(arch) << 32 | static_cast<quint32>(entry);
    QMutexLocker lock(&mutex_);
    if (QByteArray* b = cache_.object(key)) return *b;
    QByteArray b = readRaw(arch, entry);
    if (!b.isEmpty()) cache_.insert(key, new QByteArray(b), std::max<qsizetype>(1, b.size() / 1024));
    return b;
}

void GameData::buildCatalogue(const std::function<void(int, int)>& progress, const std::atomic<bool>* cancel) {
    std::vector<TexRef> texs;
    std::vector<ModelRef> mods;
    int total = 0, done = 0;
    for (const auto& a : archives_) total += static_cast<int>(a.entries.size());
    std::vector<uint32_t> offs(4096);
    std::vector<DbzAmbFile> files(DBZ_AMB_MAX_FILES);
    for (int ai = 0; ai < static_cast<int>(archives_.size()); ++ai) {
        const AfsInfo& a = archives_[static_cast<size_t>(ai)];
        for (int ei = 0; ei < static_cast<int>(a.entries.size()); ++ei, ++done) {
            if (cancel && cancel->load()) return;
            if (progress && (done & 31) == 0) progress(done, total);
            const AfsEntryInfo& e = a.entries[static_cast<size_t>(ei)];
            // ADX sound streams (0x80 0x00 ...) and empty entries hold no picture
            if (e.size < 16 || e.sig.startsWith(QLatin1String("8000"))) continue;
            QByteArray b;
            {
                QMutexLocker lock(&mutex_);
                b = readRaw(ai, ei);
            }
            if (b.isEmpty()) continue;
            const auto* d = reinterpret_cast<const uint8_t*>(b.constData());
            const size_t size = static_cast<size_t>(b.size());
            uint32_t k = dbz_amt_find(d, size, offs.data(), static_cast<uint32_t>(offs.size()));
            for (uint32_t x = 0; x < k && x < offs.size(); ++x) {
                uint32_t cnt = 0;
                const uint8_t* arc = d + offs[x];
                const size_t asz = size - offs[x];
                if (!dbz_amt_check(arc, asz, &cnt)) continue;
                for (uint32_t t = 0; t < cnt; ++t) {
                    TexRef r;
                    if (!dbz_amt_texture(arc, asz, t, &r.t)) continue;
                    r.arch = ai;
                    r.entry = ei;
                    r.arcOff = offs[x];
                    r.index = t;
                    r.name = dbz_amt_pack_name(arc, asz, &r.t);
                    texs.push_back(r);
                }
            }
            auto addModel = [&](uint32_t off, uint32_t sz, int bf) {
                ModelRef m;
                m.arch = ai;
                m.entry = ei;
                m.off = off;
                m.size = sz;
                m.bundleFile = bf;
                m.valid = dbz_amo_read(d + off, sz, &m.amo) != 0;
                mods.push_back(m);
            };
            if (memcmp(d, "#AMO", 4) == 0) addModel(0, static_cast<uint32_t>(size), -1);
            else if (memcmp(d, "#AMB", 4) == 0) {
                uint32_t n = dbz_amb_read(d, size, files.data(), static_cast<uint32_t>(files.size()));
                for (uint32_t f = 0; f < n && f < files.size(); ++f)
                    if (files[f].size >= 4 && memcmp(d + files[f].offset, "#AMO", 4) == 0)
                        addModel(files[f].offset, files[f].size, static_cast<int>(f));
            }
        }
    }
    if (progress) progress(total, total);
    QMutexLocker lock(&mutex_);
    textures_ = std::move(texs);
    models_ = std::move(mods);
    catalogued_ = true;
}

QImage GameData::textureImage(const TexRef& r) const {
    QByteArray b = entry(r.arch, r.entry);
    if (b.size() < static_cast<qsizetype>(r.arcOff)) return {};
    QImage img(static_cast<int>(r.t.w), static_cast<int>(r.t.h), QImage::Format_RGBA8888);
    if (img.isNull()) return {};
    const auto* d = reinterpret_cast<const uint8_t*>(b.constData()) + r.arcOff;
    const size_t size = static_cast<size_t>(b.size()) - r.arcOff;
    // decoded into a packed buffer, then row by row (QImage rows may be padded)
    std::vector<uint8_t> px(static_cast<size_t>(r.t.w) * r.t.h * 4);
    if (!dbz_amt_decode(d, size, &r.t, px.data(), 0)) return {};
    for (uint32_t y = 0; y < r.t.h; ++y) memcpy(img.scanLine(static_cast<int>(y)), px.data() + static_cast<size_t>(y) * r.t.w * 4, r.t.w * 4);
    return img;
}

QString studioDataDir() {
#ifdef Q_OS_WIN
    QString base = qEnvironmentVariable("APPDATA");
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/AppData/Roaming");
#else
    QString base = qEnvironmentVariable("XDG_DATA_HOME");
    if (base.isEmpty()) base = QDir::homePath() + QStringLiteral("/.local/share");
#endif
    return QDir::cleanPath(base + QStringLiteral("/dbz-budokai-recomp"));
}

QString studioModsDir() { return studioDataDir() + QStringLiteral("/mods"); }
QString studioExportDir() { return studioDataDir() + QStringLiteral("/textures"); }

QString launcherIso() {
    QFile f(studioDataDir() + QStringLiteral("/launcher.ini"));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    QTextStream in(&f);
    while (!in.atEnd()) {
        QString line = in.readLine();
        if (line.startsWith(QLatin1String("iso="))) return line.mid(4).trimmed();
    }
    return {};
}
