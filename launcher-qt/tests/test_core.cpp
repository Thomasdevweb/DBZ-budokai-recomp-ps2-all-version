// FR : Tests du cœur du DBZ Launcher : catalogue, paramètres, détection de plateforme, vérification ISO, projets.
#include "core/DataLayout.hpp"
#include "core/DiscImage.hpp"
#include "core/GameCatalog.hpp"
#include "core/GameManager.hpp"
#include "core/IsoManager.hpp"
#include "core/JsonFile.hpp"
#include "core/PlatformDetector.hpp"
#include "core/SettingsManager.hpp"
#include "core/sha256.hpp"

#include "../../tests/iso_builder.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QtTest>

#include <cstring>

using namespace dbzl;

namespace {

std::vector<std::uint8_t> mipsElf(std::uint16_t machine = 8) {
    std::vector<std::uint8_t> e(256, 0);
    const std::uint8_t ident[] = {0x7f, 'E', 'L', 'F', 1, 1, 1};
    std::memcpy(e.data(), ident, sizeof ident);
    e[16] = 2; // ET_EXEC
    e[18] = std::uint8_t(machine & 0xff);
    e[19] = std::uint8_t(machine >> 8);
    return e;
}

std::vector<std::uint8_t> ps2Image(const std::string& bootName = "SLPS_251.74", bool withExe = true,
                                   std::uint16_t machine = 8, const std::string& extra = "") {
    const std::string cnf = "BOOT2 = cdrom0:\\" + bootName + ";1\r\nVER = 1.00\r\nVMODE = NTSC\r\n";
    std::vector<testiso::File> files = {{"", "SYSTEM.CNF", testiso::bytes(cnf)}};
    if (withExe) files.push_back({"", bootName, mipsElf(machine)});
    if (!extra.empty()) files.push_back({"", "EXTRA.BIN", testiso::bytes(extra)});
    return testiso::build(files).image;
}

std::vector<std::uint8_t> toRaw2352(const std::vector<std::uint8_t>& iso) {
    const std::size_t sectors = iso.size() / 2048;
    std::vector<std::uint8_t> raw(sectors * 2352, 0);
    for (std::size_t s = 0; s < sectors; ++s) {
        std::uint8_t* p = raw.data() + s * 2352;
        p[0] = 0;
        std::memset(p + 1, 0xFF, 10);
        p[11] = 0;
        p[15] = 2; // mode 2
        std::memcpy(p + 24, iso.data() + s * 2048, 2048);
    }
    return raw;
}

QString writeFile(const QString& dir, const QString& name, const std::vector<std::uint8_t>& data) {
    const QString path = dir + QLatin1Char('/') + name;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return {};
    f.write(reinterpret_cast<const char*>(data.data()), qint64(data.size()));
    return path;
}

std::optional<DetectionResult> detectFile(const QString& path) {
    QString err;
    auto disc = DiscImage::open(path, &err);
    if (!disc) return std::nullopt;
    return PlatformDetector().detect(*disc);
}

} // namespace

class CoreTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // ---- catalogue ------------------------------------------------------
    void catalogBuiltin() {
        const GameCatalog c = GameCatalog::builtin();
        QVERIFY(c.versions().size() >= 19);
        const auto jp = c.find(QStringLiteral("SLPS-25174"));
        QVERIFY(jp);
        QCOMPARE(jp->support, SupportLevel::Playable);
        QVERIFY(jp->verified);
        QCOMPARE(jp->region, QStringLiteral("Japon"));
        QVERIFY(jp->knownSha256.contains(QStringLiteral("9ca06c05b30f98e9d97ead5c77b1ec85cc9e43b82aa44197a886b36ff5a8c025")));
        int playable = 0;
        for (const auto& v : c.versions()) playable += v.support == SupportLevel::Playable;
        QCOMPARE(playable, 1); // only the version the engine really rebuilds
        QCOMPARE(c.find(QStringLiteral("SLES-51233"))->support, SupportLevel::Recognized);
        QVERIFY(!c.find(QStringLiteral("SLUS-99999")));
    }
    void catalogRejectsBadData() {
        QVERIFY(!GameCatalog::fromJson("{"));
        QVERIFY(!GameCatalog::fromJson(R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"bad","game":"a","support":"playable"}]})"));
        QVERIFY(!GameCatalog::fromJson(R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"SLPS-00001","game":"zz","support":"playable"}]})"));
        QVERIFY(!GameCatalog::fromJson(
            R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"SLPS-00001","game":"a","support":"playable"},{"serial":"SLPS-00001","game":"a","support":"recognized"}]})"));
        QVERIFY(!GameCatalog::fromJson(R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"SLPS-00001","game":"a","support":"playable","sha256":["xyz"]}]})"));
    }
    void regions() {
        QCOMPARE(GameCatalog::regionFromSerial(QStringLiteral("SLPS-25174")), QStringLiteral("Japon"));
        QCOMPARE(GameCatalog::regionFromSerial(QStringLiteral("SLUS-20591")), QStringLiteral("États-Unis"));
        QCOMPARE(GameCatalog::regionFromSerial(QStringLiteral("SCES-50000")), QStringLiteral("Europe"));
        QCOMPARE(GameCatalog::regionFromSerial(QStringLiteral("SLKA-25046")), QStringLiteral("Corée"));
        QCOMPARE(GameCatalog::regionFromSerial(QStringLiteral("SCCS-40009")), QStringLiteral("Chine"));
        QVERIFY(GameCatalog::regionFromSerial(QStringLiteral("ABCD-12345")).isEmpty());
    }

    // ---- settings -------------------------------------------------------
    void settingsDefaultsAndTypes() {
        QTemporaryDir dir;
        SettingsManager s(dir.filePath(QStringLiteral("settings.json")));
        QVERIFY(s.load());
        QCOMPARE(s.stringValue(QStringLiteral("general/language")), QStringLiteral("fr"));
        QCOMPARE(s.boolValue(QStringLiteral("games/copyIsoIntoWorkspace")), false);
        QVERIFY(!s.setValue(QStringLiteral("performance/threads"), QStringLiteral("eight"))); // wrong type
        QVERIFY(!s.setValue(QStringLiteral("nope/key"), 1));
        QVERIFY(s.setValue(QStringLiteral("performance/threads"), 3));
        QCOMPARE(s.effectiveThreads(), 3);
        QVERIFY(s.setValue(QStringLiteral("performance/threads"), 0));
        QVERIFY(s.effectiveThreads() >= 1);
        QVERIFY(SettingsManager::keys().contains(QStringLiteral("advanced/legacyLauncherShortcut")));
    }
    void settingsRoundTripKeepsUnknownKeys() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("settings.json"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"general":{"language":"en","futureKey":42,"checkUpdates":"yes"}})");
        f.close();
        SettingsManager s(path);
        QVERIFY(s.load());
        QCOMPARE(s.stringValue(QStringLiteral("general/language")), QStringLiteral("en"));
        QCOMPARE(s.boolValue(QStringLiteral("general/checkUpdates")), true); // wrong type ignored, default kept
        QVERIFY(s.setValue(QStringLiteral("interface/animations"), false));
        QVERIFY(s.save());
        SettingsManager t(path);
        QVERIFY(t.load());
        QCOMPARE(t.boolValue(QStringLiteral("interface/animations")), false);
        QCOMPARE(t.value(QStringLiteral("general/futureKey")).toInt(), 42);
        t.resetToDefaults();
        QCOMPARE(t.boolValue(QStringLiteral("interface/animations")), true);
    }
    void settingsDamagedFileNotOverwritten() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("settings.json"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ damaged");
        f.close();
        SettingsManager s(path);
        QString err;
        QVERIFY(!s.load(&err));
        QVERIFY(!err.isEmpty());
        QCOMPARE(s.stringValue(QStringLiteral("general/language")), QStringLiteral("fr"));
        QFile g(path);
        QVERIFY(g.open(QIODevice::ReadOnly));
        QCOMPARE(g.readAll(), QByteArray("{ damaged"));
    }

    // ---- platform detection --------------------------------------------
    void detectPs2() {
        QTemporaryDir dir;
        // the extension says nothing: a PS2 disc named .txt is still a PS2 disc
        const auto r = detectFile(writeFile(dir.path(), QStringLiteral("disc.txt"), ps2Image()));
        QVERIFY(r && r->best);
        QCOMPARE(r->best->id, QStringLiteral("ps2"));
        QCOMPARE(r->best->confidence, Confidence::Certain);
        QVERIFY(r->best->enabled);
        QCOMPARE(r->best->facts.value(QStringLiteral("serial")), QStringLiteral("SLPS-25174"));
        QCOMPARE(r->best->facts.value(QStringLiteral("videoMode")), QStringLiteral("NTSC"));
    }
    void detectPs2Damaged() {
        QTemporaryDir dir;
        auto r = detectFile(writeFile(dir.path(), QStringLiteral("a.iso"), ps2Image("SLPS_251.74", false)));
        QVERIFY(r && r->best);
        QCOMPARE(r->best->confidence, Confidence::Possible);
        r = detectFile(writeFile(dir.path(), QStringLiteral("b.iso"), ps2Image("SLPS_251.74", true, 3 /* x86 */)));
        QVERIFY(r && r->best);
        QCOMPARE(r->best->confidence, Confidence::Possible);
    }
    void detectPs1() {
        QTemporaryDir dir;
        const auto img = testiso::build({{"", "SYSTEM.CNF", testiso::bytes("BOOT = cdrom:\\SLPS_000.01;1\r\n")}}).image;
        const auto r = detectFile(writeFile(dir.path(), QStringLiteral("ps1.iso"), img));
        QVERIFY(r && r->best);
        QCOMPARE(r->best->id, QStringLiteral("ps1"));
        QVERIFY(!r->best->enabled);
    }
    void detectPs3() {
        QTemporaryDir dir;
        const auto img = testiso::build({{"", "PS3_DISC.SFB", testiso::bytes(".SFB\0\0\0\1")}}).image;
        const auto r = detectFile(writeFile(dir.path(), QStringLiteral("ps3.iso"), img));
        QVERIFY(r && r->best);
        QCOMPARE(r->best->id, QStringLiteral("ps3"));
        QCOMPARE(r->best->confidence, Confidence::Certain);
        QVERIFY(!r->best->enabled);
    }
    void detectGameCubeAndWii() {
        QTemporaryDir dir;
        std::vector<std::uint8_t> gc(0x8000, 0);
        std::memcpy(gc.data(), "GZLE01", 6);
        gc[0x1C] = 0xC2; gc[0x1D] = 0x33; gc[0x1E] = 0x9F; gc[0x1F] = 0x3D;
        auto r = detectFile(writeFile(dir.path(), QStringLiteral("gc.iso"), gc));
        QVERIFY(r && r->best);
        QCOMPARE(r->best->id, QStringLiteral("gamecube"));
        QVERIFY(!r->best->enabled);
        std::vector<std::uint8_t> wii(0x8000, 0);
        wii[0x18] = 0x5D; wii[0x19] = 0x1C; wii[0x1A] = 0x9E; wii[0x1B] = 0xA3;
        r = detectFile(writeFile(dir.path(), QStringLiteral("wii.iso"), wii));
        QVERIFY(r && r->best);
        QCOMPARE(r->best->id, QStringLiteral("wii"));
    }
    void detectXbox() {
        QTemporaryDir dir;
        std::vector<std::uint8_t> x(0x10000 + 2048, 0);
        std::memcpy(x.data() + 0x10000, "MICROSOFT*XBOX*MEDIA", 20);
        const auto r = detectFile(writeFile(dir.path(), QStringLiteral("x.iso"), x));
        QVERIFY(r && r->best);
        QCOMPARE(r->best->id, QStringLiteral("xbox"));
        QVERIFY(!r->best->enabled);
    }
    void detectNothing() {
        QTemporaryDir dir;
        std::vector<std::uint8_t> junk(100000);
        for (std::size_t i = 0; i < junk.size(); ++i) junk[i] = std::uint8_t(i * 2654435761u >> 13);
        const auto r = detectFile(writeFile(dir.path(), QStringLiteral("game.iso"), junk)); // .iso name, not a disc
        QVERIFY(r);
        QVERIFY(!r->best);
        QVERIFY(!r->message.isEmpty());
        // a plain ISO 9660 volume without any console signature
        const auto plain = testiso::build({{"", "README.TXT", testiso::bytes("hello")}}).image;
        const auto p = detectFile(writeFile(dir.path(), QStringLiteral("plain.iso"), plain));
        QVERIFY(p && !p->best);
    }
    void rawCd2352() {
        QTemporaryDir dir;
        const QString path = writeFile(dir.path(), QStringLiteral("game.bin"), toRaw2352(ps2Image()));
        QString err;
        auto disc = DiscImage::open(path, &err);
        QVERIFY(disc);
        QCOMPARE(disc->format(), ContainerFormat::RawCd2352);
        QVERIFY(disc->iso());
        const auto r = PlatformDetector().detect(*disc);
        QVERIFY(r.best);
        QCOMPARE(r.best->id, QStringLiteral("ps2"));
        // recognised, but the runtime reads 2048-byte images only: not offered for decompilation
        IsoManager m(GameCatalog::builtin(), {});
        const DiscReport rep = m.inspect(path);
        QCOMPARE(rep.verdict, Verdict::Unsupported);
        QCOMPARE(rep.serial, QStringLiteral("SLPS-25174"));
    }

    // ---- ISO verification ----------------------------------------------
    void inspectReady() {
        QTemporaryDir dir;
        const auto img = ps2Image();
        const QString path = writeFile(dir.path(), QStringLiteral("Dragon Ball Z.iso"), img);
        IsoManager m(GameCatalog::builtin(), dir.filePath(QStringLiteral("hashes.json")));
        qint64 last = -1;
        const DiscReport r = m.inspect(path, [&](qint64 done, qint64 total) {
            QVERIFY(done <= total);
            last = done;
        });
        QCOMPARE(r.verdict, Verdict::Ready);
        QVERIFY(r.canDecompile());
        QCOMPARE(last, qint64(img.size()));
        QCOMPARE(r.sha256, QString::fromStdString(ps2::sha256_hex(img))); // independent SHA-256
        QVERIFY(!r.sha256Known); // a synthetic image is not the reference dump
        QCOMPARE(r.serial, QStringLiteral("SLPS-25174"));
        QCOMPARE(r.region, QStringLiteral("Japon"));
        QCOMPARE(r.platformId, QStringLiteral("ps2"));
        QCOMPARE(r.size, qint64(img.size()));
        for (const char* id : {"exists", "readable", "format", "filesystem", "sha256", "platform", "serial", "support"}) {
            const ValidationCheck* c = r.check(QString::fromLatin1(id));
            QVERIFY2(c, id);
            QVERIFY2(c->state == CheckState::Passed, id);
        }
        QVERIFY(!r.sha256FromCache);
        const DiscReport again = m.inspect(path);
        QVERIFY(again.sha256FromCache);
        QCOMPARE(again.sha256, r.sha256);
    }
    void inspectCacheInvalidatedByChange() {
        QTemporaryDir dir;
        const QString path = writeFile(dir.path(), QStringLiteral("g.iso"), ps2Image());
        IsoManager m(GameCatalog::builtin(), dir.filePath(QStringLiteral("hashes.json")));
        const QString first = m.inspect(path).sha256;
        writeFile(dir.path(), QStringLiteral("g.iso"), ps2Image("SLPS_251.74", true, 8, "changed"));
        QFile(path).setFileTime(QDateTime::currentDateTime().addSecs(10), QFileDevice::FileModificationTime);
        const DiscReport r = m.inspect(path);
        QVERIFY(!r.sha256FromCache);
        QVERIFY(r.sha256 != first);
    }
    void inspectUnsupportedVersion() {
        QTemporaryDir dir;
        const QString path = writeFile(dir.path(), QStringLiteral("eu.iso"), ps2Image("SLES_512.33"));
        IsoManager m(GameCatalog::builtin(), {});
        const DiscReport r = m.inspect(path);
        QCOMPARE(r.verdict, Verdict::Unsupported);
        QCOMPARE(r.title, QStringLiteral("Dragon Ball Z: Budokai"));
        QCOMPARE(r.region, QStringLiteral("Europe"));
        QVERIFY(r.verdictMessage.contains(QStringLiteral("SLPS-25174")));
        const QString other = writeFile(dir.path(), QStringLiteral("other.iso"), ps2Image("SLUS_999.99"));
        const DiscReport o = m.inspect(other);
        QCOMPARE(o.verdict, Verdict::Unsupported);
        QCOMPARE(o.region, QStringLiteral("États-Unis"));
        QCOMPARE(o.support, SupportLevel::Unknown);
    }
    void inspectInvalid() {
        QTemporaryDir dir;
        IsoManager m(GameCatalog::builtin(), {});
        QCOMPARE(m.inspect(dir.filePath(QStringLiteral("missing.iso"))).verdict, Verdict::Invalid);
        QCOMPARE(m.inspect(dir.path()).verdict, Verdict::Invalid); // a folder
        auto img = ps2Image();
        img.resize(img.size() - 2048); // truncated
        const DiscReport t = m.inspect(writeFile(dir.path(), QStringLiteral("cut.iso"), img));
        QCOMPARE(t.verdict, Verdict::Invalid);
        QCOMPARE(t.check(QStringLiteral("filesystem"))->state, CheckState::Failed);
        const QString empty = writeFile(dir.path(), QStringLiteral("empty.iso"), {});
        QCOMPARE(m.inspect(empty).verdict, Verdict::Invalid);
#ifndef _WIN32
        const QString locked = writeFile(dir.path(), QStringLiteral("locked.iso"), ps2Image());
        QFile::setPermissions(locked, QFileDevice::Permissions{});
        if (!QFileInfo(locked).isReadable()) { // root can read anything
            const DiscReport l = m.inspect(locked);
            QCOMPARE(l.verdict, Verdict::Invalid);
            QCOMPARE(l.check(QStringLiteral("readable"))->state, CheckState::Failed);
        }
#endif
    }
    void inspectCancel() {
        QTemporaryDir dir;
        const QString path = writeFile(dir.path(), QStringLiteral("g.iso"), ps2Image());
        IsoManager m(GameCatalog::builtin(), {});
        std::atomic_bool cancel{true};
        QCOMPARE(m.inspect(path, {}, &cancel).verdict, Verdict::Cancelled);
    }

    // ---- projects -------------------------------------------------------
    void workspaceIds() {
        const QString sha = QStringLiteral("9CA06C05B30F98E9D97EAD5C77B1EC85CC9E43B82AA44197A886B36FF5A8C025");
        QCOMPARE(GameManager::workspaceId(QStringLiteral("SLPS-25174"), sha), QStringLiteral("SLPS-25174_9ca06c05b30f"));
        QCOMPARE(GameManager::workspaceId(QStringLiteral("../../etc"), sha), QStringLiteral("UNKNOWN_9ca06c05b30f"));
    }
    void registerCreatesWorkspace() {
        QTemporaryDir isoDir, dataDir;
        const QString path = writeFile(isoDir.path(), QStringLiteral("game.iso"), ps2Image());
        const DiscReport rep = IsoManager(GameCatalog::builtin(), {}).inspect(path);
        GameManager gm{DataLayout(dataDir.path())};
        QVERIFY(gm.load());
        const RegisterResult r = gm.registerDisc(rep);
        QVERIFY2(r.project, qPrintable(r.error));
        QVERIFY(r.created);
        const QString ws = r.project->dir;
        QCOMPARE(QFileInfo(ws).fileName(), GameManager::workspaceId(rep.serial, rep.sha256));
        for (const char* sub : {"extracted", "source", "build", "reports", "logs"})
            QVERIFY2(QFileInfo(ws + QLatin1Char('/') + QString::fromLatin1(sub)).isDir(), sub);
        const auto meta = readJsonObject(ws + QStringLiteral("/metadata.json"));
        QVERIFY(meta);
        QCOMPARE(meta->value(QStringLiteral("sha256")).toString(), rep.sha256);
        QCOMPARE(meta->value(QStringLiteral("isoPath")).toString(), rep.path);
        QVERIFY(QFile::exists(ws + QStringLiteral("/manifest.json")));
        QVERIFY(!QFile::exists(ws + QStringLiteral("/original.iso"))); // DEC-093: referenced, not copied
        QVERIFY(QDir(dataDir.filePath(QStringLiteral("Library/Temporary"))).isEmpty());
        // same disc again: same project, nothing new
        const RegisterResult again = gm.registerDisc(rep);
        QVERIFY(again.project);
        QVERIFY(!again.created);
        QCOMPARE(gm.projects().size(), 1);
        // the index is read back
        GameManager gm2{DataLayout(dataDir.path())};
        QVERIFY(gm2.load());
        QCOMPARE(gm2.projects().size(), 1);
        QCOMPARE(gm2.projects().first().id, r.project->id);
    }
    void twoIsosSameName() {
        QTemporaryDir a, b, dataDir;
        const QString p1 = writeFile(a.path(), QStringLiteral("Budokai.iso"), ps2Image());
        const QString p2 = writeFile(b.path(), QStringLiteral("Budokai.iso"), ps2Image("SLPS_251.74", true, 8, "other dump"));
        IsoManager m(GameCatalog::builtin(), {});
        GameManager gm{DataLayout(dataDir.path())};
        QVERIFY(gm.load());
        const RegisterResult r1 = gm.registerDisc(m.inspect(p1));
        const RegisterResult r2 = gm.registerDisc(m.inspect(p2));
        QVERIFY(r1.project && r2.project && r1.created && r2.created);
        QVERIFY(r1.project->id != r2.project->id);
        QVERIFY(r1.project->dir != r2.project->dir);
        QCOMPARE(gm.projects().size(), 2);
        // the first project's state is untouched by the second registration
        QVERIFY(gm.setState(r1.project->id, ProjectState::Decompiled));
        QVERIFY(gm.registerDisc(m.inspect(p2)).project);
        QCOMPARE(gm.find(r1.project->id)->state, ProjectState::Decompiled);
    }
    void unsupportedNotRegistered() {
        QTemporaryDir isoDir, dataDir;
        const QString path = writeFile(isoDir.path(), QStringLiteral("eu.iso"), ps2Image("SLES_512.33"));
        GameManager gm{DataLayout(dataDir.path())};
        QVERIFY(gm.load());
        const RegisterResult r = gm.registerDisc(IsoManager(GameCatalog::builtin(), {}).inspect(path));
        QVERIFY(!r.project);
        QVERIFY(!r.error.isEmpty());
        QVERIFY(QDir(dataDir.filePath(QStringLiteral("Library/Games"))).isEmpty());
    }
    void foreignFolderNeverOverwritten() {
        QTemporaryDir isoDir, dataDir;
        const QString path = writeFile(isoDir.path(), QStringLiteral("g.iso"), ps2Image());
        const DiscReport rep = IsoManager(GameCatalog::builtin(), {}).inspect(path);
        const DataLayout layout(dataDir.path());
        QVERIFY(layout.ensure(nullptr));
        const QString ws = layout.games() + QLatin1Char('/') + GameManager::workspaceId(rep.serial, rep.sha256);
        QVERIFY(QDir().mkpath(ws));
        writeFile(ws, QStringLiteral("mine.txt"), testiso::bytes("player data"));
        GameManager gm{layout};
        QVERIFY(gm.load());
        const RegisterResult r = gm.registerDisc(rep);
        QVERIFY(!r.project);
        QVERIFY(r.error.contains(QStringLiteral("ni réutilisé ni écrasé")));
        QFile f(ws + QStringLiteral("/mine.txt"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("player data"));
    }
    void damagedIndexRebuilt() {
        QTemporaryDir isoDir, dataDir;
        const QString path = writeFile(isoDir.path(), QStringLiteral("g.iso"), ps2Image());
        QString id;
        {
            GameManager gm{DataLayout(dataDir.path())};
            QVERIFY(gm.load());
            id = gm.registerDisc(IsoManager(GameCatalog::builtin(), {}).inspect(path)).project->id;
        }
        const QString index = dataDir.filePath(QStringLiteral("Library/library.json"));
        QFile f(index);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{ broken");
        f.close();
        GameManager gm{DataLayout(dataDir.path())};
        QVERIFY(gm.load());
        QCOMPARE(gm.projects().size(), 1);
        QCOMPARE(gm.projects().first().id, id);
        QVERIFY(QFile::exists(index + QStringLiteral(".bad")));
    }
    void removeMovesToBackups() {
        QTemporaryDir isoDir, dataDir;
        const QString path = writeFile(isoDir.path(), QStringLiteral("g.iso"), ps2Image());
        GameManager gm{DataLayout(dataDir.path())};
        QVERIFY(gm.load());
        const Project p = *gm.registerDisc(IsoManager(GameCatalog::builtin(), {}).inspect(path)).project;
        writeFile(p.dir + QStringLiteral("/source"), QStringLiteral("edited.c"), testiso::bytes("int x;"));
        QVERIFY(gm.removeProject(p.id));
        QVERIFY(!QFileInfo::exists(p.dir));
        QVERIFY(gm.projects().isEmpty());
        const QStringList backups = QDir(gm.layout().backups()).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QCOMPARE(backups.size(), 1);
        QVERIFY(QFile::exists(gm.layout().backups() + QLatin1Char('/') + backups.first() + QStringLiteral("/source/edited.c")));
        QVERIFY(QFile::exists(path)); // the ISO is never touched
    }

    // ---- real disc (PS2_TEST_ISO_SLPS25174) -----------------------------
    void realIso() {
        const QString iso = qEnvironmentVariable("PS2_TEST_ISO_SLPS25174");
        if (iso.isEmpty()) QSKIP("PS2_TEST_ISO_SLPS25174 not set");
        QTemporaryDir dir;
        IsoManager m(GameCatalog::builtin(), dir.filePath(QStringLiteral("hashes.json")));
        QElapsedTimer t;
        t.start();
        const DiscReport r = m.inspect(iso);
        const double secs = double(t.elapsed()) / 1000.0;
        qInfo("real ISO inspected in %.2f s (%.0f MiB/s)", secs, double(r.size) / 1048576.0 / (secs > 0 ? secs : 1));
        QCOMPARE(r.verdict, Verdict::Ready);
        QCOMPARE(r.sha256, QStringLiteral("9ca06c05b30f98e9d97ead5c77b1ec85cc9e43b82aa44197a886b36ff5a8c025"));
        QVERIFY(r.sha256Known);
        QCOMPARE(r.serial, QStringLiteral("SLPS-25174"));
        QCOMPARE(r.region, QStringLiteral("Japon"));
        QCOMPARE(r.container, ContainerFormat::Iso2048);
        QElapsedTimer t2;
        t2.start();
        QVERIFY(m.inspect(iso).sha256FromCache);
        qInfo("second inspection (cache): %lld ms", static_cast<long long>(t2.elapsed()));
    }
};

QTEST_GUILESS_MAIN(CoreTests)
#include "test_core.moc"
