// FR : Sondes de plateformes (PS2 active ; PS1, PS3, GameCube/Wii, Xbox : détection seulement).
#include "core/PlatformDetector.hpp"

#include "formats/system_cnf.hpp"

#include <QRegularExpression>

#include <array>
#include <cstring>
#include <exception>
#include <vector>

namespace dbzl {

namespace {

std::optional<std::vector<std::uint8_t>> readIsoFile(const ps2::IsoImage& iso, const char* path, std::uint32_t maxSize) {
    const auto e = iso.find(path);
    if (!e || e->is_directory || e->size == 0 || e->size > maxSize) return std::nullopt;
    try {
        const ps2::IsoFileSource src = iso.open(*e);
        return src.read_vec(0, e->size);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

class Ps2Probe final : public PlatformProbe {
public:
    QString id() const override { return QStringLiteral("ps2"); }
    QString name() const override { return QStringLiteral("PlayStation 2"); }
    bool enabled() const override { return true; }
    PlatformMatch probe(const DiscImage& disc) const override {
        PlatformMatch m{id(), name(), Confidence::None, enabled(), {}, {}};
        const ps2::IsoImage* iso = disc.iso();
        if (!iso) return m;
        const auto cnf = readIsoFile(*iso, "/SYSTEM.CNF", 16384);
        if (!cnf) return m;
        ps2::SystemCnf sc;
        try {
            sc = ps2::parse_system_cnf(*cnf);
        } catch (const std::exception&) {
            return m;
        }
        if (sc.boot2.empty()) return m; // PS1 discs use BOOT
        m.facts.insert(QStringLiteral("serial"), QString::fromStdString(sc.serial));
        m.facts.insert(QStringLiteral("bootPath"), QString::fromStdString(sc.boot_path));
        m.facts.insert(QStringLiteral("version"), QString::fromStdString(sc.version));
        m.facts.insert(QStringLiteral("videoMode"), QString::fromStdString(sc.video_mode));
        const auto boot = sc.boot_path.empty() ? std::nullopt : iso->find(sc.boot_path);
        if (!boot || boot->is_directory || boot->size < 52) {
            m.confidence = Confidence::Possible;
            m.evidence = QStringLiteral("SYSTEM.CNF avec BOOT2, mais l'exécutable %1 est absent : disque incomplet ou endommagé")
                             .arg(QString::fromStdString(sc.boot_path));
            return m;
        }
        std::array<std::uint8_t, 20> h{};
        try {
            iso->open(*boot).read_at(0, h);
        } catch (const std::exception&) {
            m.confidence = Confidence::Possible;
            m.evidence = QStringLiteral("exécutable de démarrage illisible");
            return m;
        }
        const bool elf = std::memcmp(h.data(), "\x7f" "ELF", 4) == 0 && h[4] == 1 /* 32-bit */ && h[5] == 1 /* LE */;
        const unsigned machine = unsigned(h[18]) | (unsigned(h[19]) << 8);
        if (!elf || machine != 8 /* EM_MIPS */) {
            m.confidence = Confidence::Possible;
            m.evidence = QStringLiteral("SYSTEM.CNF avec BOOT2, mais l'exécutable n'est pas un ELF MIPS");
            return m;
        }
        m.confidence = Confidence::Certain;
        m.evidence = QStringLiteral("SYSTEM.CNF (BOOT2 = %1), exécutable ELF MIPS R5900 présent")
                         .arg(QString::fromStdString(sc.boot2));
        return m;
    }
};

class Ps1Probe final : public PlatformProbe {
public:
    QString id() const override { return QStringLiteral("ps1"); }
    QString name() const override { return QStringLiteral("PlayStation"); }
    bool enabled() const override { return false; }
    PlatformMatch probe(const DiscImage& disc) const override {
        PlatformMatch m{id(), name(), Confidence::None, enabled(), {}, {}};
        const ps2::IsoImage* iso = disc.iso();
        if (!iso) return m;
        if (const auto cnf = readIsoFile(*iso, "/SYSTEM.CNF", 16384)) {
            // parse_system_cnf requires BOOT2 (PS2): look for the keys here
            const QString text = QString::fromLatin1(reinterpret_cast<const char*>(cnf->data()), qsizetype(cnf->size()));
            bool boot = false, boot2 = false;
            for (const QString& line : text.split(QRegularExpression(QStringLiteral("[\\r\\n]")), Qt::SkipEmptyParts)) {
                const QString key = line.section(QLatin1Char('='), 0, 0).trimmed().toUpper();
                if (!line.contains(QLatin1Char('='))) continue;
                boot = boot || key == QStringLiteral("BOOT");
                boot2 = boot2 || key == QStringLiteral("BOOT2");
            }
            if (boot && !boot2) {
                m.confidence = Confidence::Certain;
                m.evidence = QStringLiteral("SYSTEM.CNF avec BOOT (et non BOOT2)");
            }
        } else if (iso->find("/PSX.EXE")) {
            m.confidence = Confidence::Possible;
            m.evidence = QStringLiteral("PSX.EXE à la racine");
        }
        return m;
    }
};

class Ps3Probe final : public PlatformProbe {
public:
    QString id() const override { return QStringLiteral("ps3"); }
    QString name() const override { return QStringLiteral("PlayStation 3"); }
    bool enabled() const override { return false; }
    PlatformMatch probe(const DiscImage& disc) const override {
        PlatformMatch m{id(), name(), Confidence::None, enabled(), {}, {}};
        const ps2::IsoImage* iso = disc.iso();
        if (!iso) return m;
        const auto sfb = iso->find("/PS3_DISC.SFB");
        if (!sfb || sfb->is_directory) return m;
        std::array<std::uint8_t, 4> magic{};
        bool ok = false;
        try {
            if (sfb->size >= 4) {
                iso->open(*sfb).read_at(0, magic);
                ok = std::memcmp(magic.data(), ".SFB", 4) == 0;
            }
        } catch (const std::exception&) {
        }
        m.confidence = ok ? Confidence::Certain : Confidence::Possible;
        m.evidence = ok ? QStringLiteral("PS3_DISC.SFB (signature .SFB)") : QStringLiteral("PS3_DISC.SFB sans signature");
        return m;
    }
};

class NintendoProbe final : public PlatformProbe {
public:
    QString id() const override { return QStringLiteral("gamecube"); }
    QString name() const override { return QStringLiteral("GameCube"); }
    bool enabled() const override { return false; }
    PlatformMatch probe(const DiscImage& disc) const override {
        PlatformMatch m{id(), name(), Confidence::None, enabled(), {}, {}};
        std::array<std::uint8_t, 0x20> h{};
        if (!disc.readRaw(0, h)) return m;
        const auto be32 = [&](std::size_t o) {
            return (std::uint32_t(h[o]) << 24) | (std::uint32_t(h[o + 1]) << 16) | (std::uint32_t(h[o + 2]) << 8) | h[o + 3];
        };
        if (be32(0x1C) == 0xC2339F3Du) {
            m.confidence = Confidence::Certain;
            m.evidence = QStringLiteral("en-tête de disque GameCube (0xC2339F3D à 0x1C), code jeu %1")
                             .arg(QString::fromLatin1(reinterpret_cast<const char*>(h.data()), 6));
            // DEC-139: the game code is the catalogue's serial for a GameCube disc
            if (const auto& g = disc.gameCube()) {
                m.facts.insert(QStringLiteral("serial"), g->gameId);
                m.facts.insert(QStringLiteral("version"), QString::number(g->version));
                m.facts.insert(QStringLiteral("region"), gameCubeRegionName(*g));
                m.facts.insert(QStringLiteral("title"), g->title);
            }
        } else if (be32(0x18) == 0x5D1C9EA3u) {
            m.id = QStringLiteral("wii");
            m.name = QStringLiteral("Wii");
            m.confidence = Confidence::Certain;
            m.evidence = QStringLiteral("en-tête de disque Wii (0x5D1C9EA3 à 0x18)");
        }
        return m;
    }
};

class XboxProbe final : public PlatformProbe {
public:
    QString id() const override { return QStringLiteral("xbox"); }
    QString name() const override { return QStringLiteral("Xbox"); }
    bool enabled() const override { return false; }
    PlatformMatch probe(const DiscImage& disc) const override {
        PlatformMatch m{id(), name(), Confidence::None, enabled(), {}, {}};
        static const char kMagic[] = "MICROSOFT*XBOX*MEDIA";
        for (std::uint64_t partition : {0ull, 0x18300000ull, 0xFD90000ull, 0x2080000ull}) {
            std::array<std::uint8_t, 20> b{};
            if (!disc.readRaw(partition + 0x10000ull, b)) continue;
            if (std::memcmp(b.data(), kMagic, 20) == 0) {
                m.confidence = Confidence::Certain;
                m.evidence = QStringLiteral("système de fichiers XDVDFS (MICROSOFT*XBOX*MEDIA à 0x%1)")
                                 .arg(partition + 0x10000ull, 0, 16);
                return m;
            }
        }
        return m;
    }
};

} // namespace

PlatformDetector::PlatformDetector() {
    probes_ << std::make_shared<Ps2Probe>() << std::make_shared<Ps1Probe>() << std::make_shared<Ps3Probe>()
            << std::make_shared<NintendoProbe>() << std::make_shared<XboxProbe>();
}

void PlatformDetector::addProbe(std::unique_ptr<PlatformProbe> p) { probes_ << std::shared_ptr<PlatformProbe>(std::move(p)); }

QList<const PlatformProbe*> PlatformDetector::probes() const {
    QList<const PlatformProbe*> out;
    for (const auto& p : probes_) out << p.get();
    return out;
}

DetectionResult PlatformDetector::detect(const DiscImage& disc) const {
    DetectionResult r;
    for (const auto& p : probes_) {
        PlatformMatch m = p->probe(disc);
        if (m.confidence != Confidence::None) r.matches << m;
    }
    for (const PlatformMatch& m : r.matches)
        if (!r.best || m.confidence > r.best->confidence) r.best = m;
    if (r.best) {
        for (const PlatformMatch& m : r.matches)
            if (m.id != r.best->id && m.confidence == r.best->confidence) r.ambiguous = true;
    }
    if (!r.best) {
        r.message = disc.format() == ContainerFormat::Unknown
                        ? QStringLiteral("Aucune signature de disque reconnue : ce fichier n'est pas une image de disque prise en charge.")
                        : QStringLiteral("Système de fichiers lu, mais aucune plateforme reconnue (pas de SYSTEM.CNF ni d'autre signature connue).");
    } else if (r.ambiguous) {
        r.best.reset();
        r.message = QStringLiteral("Signatures de plusieurs plateformes trouvées : plateforme incertaine, aucune action proposée.");
    } else if (r.best->confidence == Confidence::Possible) {
        r.message = QStringLiteral("Plateforme probable : %1 (%2). Détection non certaine.").arg(r.best->name, r.best->evidence);
    } else if (!r.best->enabled) {
        r.message = QStringLiteral("Disque %1 reconnu (%2). Cette plateforme n'est pas encore prise en charge par le lanceur.")
                        .arg(r.best->name, r.best->evidence);
    } else {
        r.message = QStringLiteral("Disque %1 : %2.").arg(r.best->name, r.best->evidence);
    }
    return r;
}

} // namespace dbzl
