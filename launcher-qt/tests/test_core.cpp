// FR : Tests du cœur du DBZ Launcher : catalogue, paramètres, détection de plateforme, vérification ISO, projets.
#include "core/DataLayout.hpp"
#include "core/Device.hpp"
#include "core/Quality.hpp"
#include "core/DetachedGame.hpp"
#include "core/DiscImage.hpp"
#include "core/GameCatalog.hpp"
#include "core/GameManager.hpp"
#include "core/GameRunner.hpp"
#include "core/Toolchain.hpp"
#include "core/DecompilePipeline.hpp"
#include "core/VersionInstall.hpp"
#include "core/AssetManager.hpp"
#include "core/TrophyManager.hpp"
#include "core/UpdateManager.hpp"
#include "core/IsoManager.hpp"
#include "core/JsonFile.hpp"
#include "core/PlatformDetector.hpp"
#include "core/SettingsManager.hpp"
#include "core/Sha256Stream.hpp"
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

// DEC-177: the built-in catalogue, these images being verified dumps of SLPS-25174
GameCatalog catalogKnowing(std::initializer_list<std::vector<std::uint8_t>> images) {
    GameCatalog c = GameCatalog::builtin();
    for (const auto& img : images) c.addKnownDump(QStringLiteral("SLPS-25174"), QString::fromStdString(ps2::sha256_hex(img)));
    return c;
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

QString writeFile(const QString& dir, const QString& name, const QByteArray& data) {
    const QString path = dir + QLatin1Char('/') + name;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return {};
    f.write(data);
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
    void deviceFit();
    void quality();
    // DEC-212: the Japanese opening needs the Japanese version of the same game, prepared, its disc still there
    void japaneseOpening() {
        QTemporaryDir tmp;
        const QString iso = tmp.path() + QStringLiteral("/jp.iso");
        QFile f(iso);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.close();
        auto project = [&](const char* serial, const char* game, ProjectState state) {
            Project p;
            p.serial = QLatin1String(serial);
            p.gameId = QLatin1String(game);
            p.platformId = QStringLiteral("ps2");
            p.isoPath = iso;
            p.state = state;
            return p;
        };
        const Project eu = project("SLES-51839", "budokai2", ProjectState::Decompiled);
        Project jp = project("SLPS-25330", "budokai2", ProjectState::Decompiled);
        const QString key = QStringLiteral("PS2_RUNNER_OPENING");
        auto opening = [&](const Project& of, const QList<Project>& all, bool on) {
            LaunchPlan plan;
            GameRunner::applyOpening(plan, of, all, on);
            return plan.environment.value(key);
        };
        QCOMPARE(opening(eu, {eu, jp}, true), iso);
        QCOMPARE(opening(eu, {eu, jp}, false), QString());
        QCOMPARE(opening(eu, {eu}, true), QString());
        QCOMPARE(opening(jp, {eu, jp}, true), QString());
        QCOMPARE(opening(eu, {eu, project("SLPS-25460", "budokai3", ProjectState::Decompiled)}, true), QString());
        jp.state = ProjectState::Registered;
        QCOMPARE(opening(eu, {eu, jp}, true), QString());
        jp.state = ProjectState::Decompiled;
        jp.isoPath += QStringLiteral(".gone");
        QCOMPARE(opening(eu, {eu, jp}, true), QString());
    }
    // DEC-194
    void trophies() {
        const TrophyManager m = TrophyManager::builtin();
        QCOMPARE(m.games(), QStringList({QStringLiteral("budokai1"), QStringLiteral("budokai2"), QStringLiteral("budokai3")}));
        for (const QString& g : m.games()) {
            int plat = 0;
            for (const Trophy& t : m.of(g)) plat += t.grade == TrophyGrade::Platinum;
            QCOMPARE(plat, 1);
        }
        QVERIFY(!TrophyManager::fromJson("[]"));
        QVERIFY(!TrophyManager::fromJson(R"({"trophies":[{"id":"a","game":"g","grade":"tin","name":"n","text":"t"}]})"));
        QTemporaryDir tmp;
        const DataLayout layout(tmp.path());
        const GameCatalog cat = GameCatalog::builtin();
        QVERIFY(m.obtained(QStringLiteral("budokai1"), cat, layout).isEmpty());
        auto put = [&](const QString& folder, const QByteArray& text) {
            QDir().mkpath(tmp.path() + QStringLiteral("/save/") + folder);
            QFile f(tmp.path() + QStringLiteral("/save/") + folder + QStringLiteral("/trophies.txt"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text);
        };
        // two versions of one game are added up, the first date kept; a foreign
        // id, a damaged line and a platinum written by hand count for nothing
        put(QStringLiteral("DBZ1/JAP"), "b1_cup_novice 2027-01-02T10:00:00\r\nb2_gohan 2027-01-02T10:00:00\nb1_platinum 2027-01-02T10:00:00\n\x01\xff b1\n");
        put(QStringLiteral("DBZ1/EUR"), "b1_cup_novice 2027-01-01T10:00:00\nb1_cup_adept 2027-01-03T10:00:00\nb1_cup_master hier\n");
        auto won = m.obtained(QStringLiteral("budokai1"), cat, layout);
        QCOMPARE(won.size(), 2);
        QCOMPARE(won.value(QStringLiteral("b1_cup_novice")).date(), QDate(2027, 1, 1));
        QVERIFY(m.obtained(QStringLiteral("budokai2"), cat, layout).isEmpty());
        // all the others: the platinum, with the last date
        QByteArray all;
        for (const Trophy& t : m.of(QStringLiteral("budokai1")))
            if (t.grade != TrophyGrade::Platinum) all += t.id.toLatin1() + " 2027-01-05T10:00:00\n";
        put(QStringLiteral("DBZ1/USA"), all);
        won = m.obtained(QStringLiteral("budokai1"), cat, layout);
        QCOMPARE(won.size(), m.of(QStringLiteral("budokai1")).size());
        QCOMPARE(won.value(QStringLiteral("b1_platinum")).date(), QDate(2027, 1, 5));
    }
    void logosByVersion() {
        QTemporaryDir tmp, img;
        const DataLayout layout(tmp.path());
        AssetManager a(layout);
        a.setImageDirs({img.path()});
        for (const char* n : {"/logo_budokai1_eu.png", "/logo_budokai1_jp.png", "/logo_budokai2.png"}) {
            QFile f(img.path() + QString::fromLatin1(n));
            QVERIFY(f.open(QIODevice::WriteOnly));
        }
        const QString b1 = QStringLiteral("budokai1");
        QVERIFY(a.logoFor(b1, QStringLiteral("SLPS-25174")).endsWith(QStringLiteral("_jp.png")));
        QVERIFY(a.logoFor(b1, QStringLiteral("SLES-51233")).endsWith(QStringLiteral("_eu.png")));
        QVERIFY(a.logoFor(b1).endsWith(QStringLiteral("_eu.png"))); // no ISO yet
        QVERIFY(a.logoFor(QStringLiteral("budokai2"), QStringLiteral("SLPS-25330")).endsWith(QStringLiteral("budokai2.png")));
        QVERIFY(a.trophyIcon(QStringLiteral("b1_cup_novice")).isEmpty());
        QDir().mkpath(layout.library() + QStringLiteral("/trophies"));
        QFile f(layout.library() + QStringLiteral("/trophies/b1_cup_novice.png"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(a.trophyIcon(QStringLiteral("b1_cup_novice")), f.fileName());
    }
    // DEC-195
    void updateVersions() {
        using V = std::array<int, 3>;
        QVERIFY(UpdateManager::parseVersion(QStringLiteral("v0.0.100")) == V({0, 0, 100}));
        QVERIFY(UpdateManager::parseVersion(QStringLiteral("0.0.100-3-gabc1234")) == V({0, 0, 100}));
        QVERIFY(!UpdateManager::parseVersion(QStringLiteral("dev")));
        QVERIFY(!UpdateManager::parseVersion(QStringLiteral("v1.2")));
        const QByteArray site = "https://github.com/Thomasdevweb/opendbzdc/releases/";
        auto rel = [&](const QByteArray& tag, const QByteArray& more, const QByteArray& url, const QByteArray& digest) {
            return "{\"tag_name\":\"" + tag + "\",\"html_url\":\"" + site + "tag/" + tag + "\"," + more + "\"prerelease\":true,\"assets\":[{\"name\":\"" +
                   UpdateManager::assetName().toLatin1() + "\",\"size\":5,\"browser_download_url\":\"" + url + "\",\"digest\":\"" + digest + "\"}]}";
        };
        const QByteArray sha = "sha256:" + QByteArray(64, 'a');
        QString err;
        // pre-releases count (this project publishes nothing else); numbers, not text: 100 > 99
        auto r = UpdateManager::newer("[" + rel("v0.0.99", {}, site + "download/v0.0.99/a.zip", sha) + "," + rel("v0.0.100", {}, site + "download/v0.0.100/a.zip", sha) + "]",
                                      QStringLiteral("v0.0.98"), &err);
        QVERIFY(r && err.isEmpty());
        QCOMPARE(r->version, QStringLiteral("v0.0.100"));
        QVERIFY(r->installable());
        QCOMPARE(r->size, qint64(5));
        // same version, draft: nothing, and no error
        QVERIFY(!UpdateManager::newer("[" + rel("v0.0.100", {}, site, sha) + "," + rel("v0.0.101", "\"draft\":true,", site, sha) + "]", QStringLiteral("v0.0.100"), &err));
        QVERIFY(err.isEmpty());
        // a package from elsewhere or without checksum is never installed: the page only
        for (const auto& a : {rel("v0.0.101", {}, "https://example.org/a.zip", sha), rel("v0.0.101", {}, site + "download/a.zip", "")}) {
            r = UpdateManager::newer("[" + a + "]", QStringLiteral("v0.0.100"), &err);
            QVERIFY(r && !r->installable());
        }
        QVERIFY(!UpdateManager::newer("{\"message\":\"Not Found\"}", QStringLiteral("v0.0.100"), &err) && !err.isEmpty());
        QVERIFY(!UpdateManager::newer("[]", QStringLiteral("dev"), &err) && !err.isEmpty());
    }
    void updateReplace() {
        QTemporaryDir tmp;
        const QString app = tmp.path() + QStringLiteral("/app"), neu = tmp.path() + QStringLiteral("/new"), old = tmp.path() + QStringLiteral("/old");
        auto put = [](const QString& p, const QByteArray& t) {
            QDir().mkpath(QFileInfo(p).absolutePath());
            QFile f(p);
            return f.open(QIODevice::WriteOnly) && f.write(t) == t.size();
        };
        auto get = [](const QString& p) {
            QFile f(p);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("-");
        };
        for (const char* n : {"/Opendbzdc.exe", "/bin/ps2-game.exe", "/platforms/q.dll", "/portable.txt", "/data/save/card0.ps2"}) {
            QVERIFY(put(app + QString::fromLatin1(n), "old"));
            QVERIFY(put(neu + QString::fromLatin1(n), "new"));
        }
        QVERIFY(put(neu + QStringLiteral("/tls/s.dll"), "new"));
        QString err;
        {
            // a file that cannot be renamed (opened by someone): everything stays as it was
            QFile held(app + QStringLiteral("/platforms/q.dll"));
            QVERIFY(held.open(QIODevice::ReadOnly));
#ifdef Q_OS_WIN
            QVERIFY(!UpdateManager::replace(neu, app, old, &err));
            QVERIFY(!err.isEmpty());
            for (const char* n : {"/Opendbzdc.exe", "/bin/ps2-game.exe", "/platforms/q.dll", "/data/save/card0.ps2"}) QCOMPARE(get(app + QString::fromLatin1(n)), QByteArray("old"));
            QVERIFY(!QFileInfo::exists(app + QStringLiteral("/tls/s.dll")));
            QCOMPARE(get(neu + QStringLiteral("/bin/ps2-game.exe")), QByteArray("new"));
#endif
        }
        err.clear();
        QVERIFY2(UpdateManager::replace(neu, app, old, &err), qPrintable(err));
        for (const char* n : {"/Opendbzdc.exe", "/bin/ps2-game.exe", "/platforms/q.dll", "/tls/s.dll"}) QCOMPARE(get(app + QString::fromLatin1(n)), QByteArray("new"));
        // the player's files are never touched; the old program is kept
        QCOMPARE(get(app + QStringLiteral("/data/save/card0.ps2")), QByteArray("old"));
        QCOMPARE(get(app + QStringLiteral("/portable.txt")), QByteArray("old"));
        QCOMPARE(get(old + QStringLiteral("/bin/ps2-game.exe")), QByteArray("old"));
        // a package that is not the published one is refused before being opened
        ReleaseInfo r;
        r.sha256 = QString(64, QLatin1Char('0'));
        QVERIFY(put(tmp.path() + QStringLiteral("/a.zip"), "12345"));
        err.clear();
        QVERIFY(UpdateManager::unpack(tmp.path() + QStringLiteral("/a.zip"), r, tmp.path() + QStringLiteral("/w"), &err).isEmpty());
        QVERIFY(err.contains(QStringLiteral("SHA-256")));
    }

    // ---- DEC-143: game started detached, launcher closed once it runs -----
    void detachedMarkerScan() {
        QByteArray carry;
        QVERIFY(!DetachedGame::scanForMarker(carry, "runner: renderer vulkan\nrunner: presen"));
        QVERIFY(DetachedGame::scanForMarker(carry, "tation vulkan\n")); // split across two reads
        carry.clear();
        QVERIFY(!DetachedGame::scanForMarker(carry, "runner: display: windowed\n"));
        QVERIFY(carry.size() < int(std::strlen(DetachedGame::kReadyMarker)));
    }
    static LaunchPlan shellPlan(const QString& script, const QString& log) {
        LaunchPlan plan;
#ifdef _WIN32
        // PowerShell reads its arguments by the usual rules (cmd does not
        // understand the \" quoting Qt writes)
        plan.program = QStringLiteral("powershell.exe");
        plan.arguments = {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-Command"), script};
#else
        plan.program = QStringLiteral("/bin/sh");
        plan.arguments = {QStringLiteral("-c"), script};
#endif
        plan.environment = QProcessEnvironment::systemEnvironment();
        plan.logFile = log;
        return plan;
    }
    static DetachedGame::State waitStart(DetachedGame& g) {
        QElapsedTimer t;
        t.start();
        DetachedGame::State st = DetachedGame::State::Starting;
        while (st == DetachedGame::State::Starting && t.elapsed() < 15000) {
            QTest::qWait(50);
            st = g.poll(t.elapsed());
        }
        return st;
    }
    void detachedGameFailedStart() {
        QTemporaryDir dir;
        const QString log = dir.path() + QStringLiteral("/game.log");
        { QFile old(log); QVERIFY(old.open(QIODevice::WriteOnly)); old.write("runner: presentation vulkan\n"); } // previous run
        DetachedGame g;
        QString err;
        QVERIFY2(g.start(shellPlan(QStringLiteral("exit 3"), log), dir.path(), &err), qPrintable(err));
        QCOMPARE(waitStart(g), DetachedGame::State::Exited); // the old journal's marker is not this start's
        QVERIFY(QFileInfo::exists(dir.path() + QStringLiteral("/game.prev.log")));
#ifdef _WIN32
        QCOMPARE(g.exitCode(), 3);
#else
        QCOMPARE(g.exitCode(), -1); // a detached process gives no exit status
#endif
    }
    void detachedGameReady() {
        QTemporaryDir dir;
        const QString log = dir.path() + QStringLiteral("/game.log");
#ifdef _WIN32
        const QString script = QStringLiteral("Add-Content -LiteralPath $env:PS2_RUNNER_LOG -Value 'runner: presentation vulkan'; Start-Sleep -Seconds 2");
#else
        const QString script = QStringLiteral("echo 'runner: presentation vulkan' >> \"$PS2_RUNNER_LOG\"; sleep 2");
#endif
        DetachedGame g;
        QString err;
        QVERIFY2(g.start(shellPlan(script, log), dir.path(), &err), qPrintable(err));
        QCOMPARE(waitStart(g), DetachedGame::State::Ready);
        QVERIFY(g.pid() > 0);
        QTest::qWait(3000); // the detached script ends (2 s) before its folder is removed
    }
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
        // DEC-191: Budokai 2 and 3, tried on Windows only: never counted as playable
        int experimental = 0;
        for (const auto& v : c.versions()) {
            if (v.support != SupportLevel::Experimental) continue;
            ++experimental;
            QVERIFY(GameCatalog::rebuilt(v.support));
            QVERIFY2(v.gameId == QStringLiteral("budokai2") || v.gameId == QStringLiteral("budokai3"), qPrintable(v.serial));
            QVERIFY2(!v.folder.isEmpty() && !v.windowTitle.isEmpty() && !v.knownSha256.isEmpty(), qPrintable(v.serial));
        }
        QCOMPARE(experimental, kExperimentalOffered ? 5 : 0);
        QVERIFY(!GameCatalog::rebuilt(c.find(QStringLiteral("SLUS-20998"))->support));
        QCOMPARE(playable, 3); // the versions the engine really rebuilds: Budokai 1 JAP, EUR, USA (DEC-128)
        QCOMPARE(c.find(QStringLiteral("SLKA-25046"))->support, SupportLevel::Recognized);
        // DEC-128: each rebuilt version has its own folder and window title
        QCOMPARE(jp->folder, QStringLiteral("DBZ1/JAP"));
        QCOMPARE(jp->windowTitle, QStringLiteral("ドラゴンボールZ PC RECOMP"));
        QVERIFY(jp->legacyData);
        const auto eu = c.find(QStringLiteral("SLES-51233")), us = c.find(QStringLiteral("SLUS-20591"));
        QVERIFY(eu && us);
        QCOMPARE(eu->support, SupportLevel::Playable);
        QCOMPARE(eu->folder, QStringLiteral("DBZ1/EUR"));
        QCOMPARE(us->folder, QStringLiteral("DBZ1/USA"));
        QCOMPARE(eu->windowTitle, QStringLiteral("DRAGON BALL Z BUDOKAI PC RECOMP"));
        QCOMPARE(us->windowTitle, QStringLiteral("DRAGON BALL Z BUDOKAI PC RECOMP"));
        QVERIFY(!eu->legacyData && !us->legacyData);
        QVERIFY(!c.find(QStringLiteral("SLUS-99999")));
    }
    void catalogRejectsBadData() {
        QVERIFY(!GameCatalog::fromJson("{"));
        QVERIFY(!GameCatalog::fromJson(R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"bad","game":"a","support":"playable"}]})"));
        QVERIFY(!GameCatalog::fromJson(R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"SLPS-00001","game":"zz","support":"playable"}]})"));
        QVERIFY(!GameCatalog::fromJson(
            R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"SLPS-00001","game":"a","support":"playable"},{"serial":"SLPS-00001","game":"a","support":"recognized"}]})"));
        QVERIFY(!GameCatalog::fromJson(R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"SLPS-00001","game":"a","support":"playable","sha256":["xyz"]}]})"));
        // DEC-128: a version folder stays below the data root and is not shared
        const QByteArray head = "{\"games\":[{\"id\":\"a\",\"title\":\"A\"}],\"versions\":[{\"serial\":\"SLPS-00001\",\"game\":\"a\",\"support\":\"playable\",\"folder\":\"";
        for (const char* bad : {"../x", "/abs", "a//b", "a/./b", "a b", "a/b/c/d/e", "C:"})
            QVERIFY2(!GameCatalog::fromJson(head + bad + "\"}]}"), bad);
        QVERIFY(!GameCatalog::fromJson(
            R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"SLPS-00001","game":"a","support":"playable","folder":"G/X"},{"serial":"SLPS-00002","game":"a","support":"playable","folder":"g/x"}]})"));
        QVERIFY(GameCatalog::fromJson(R"({"games":[{"id":"a","title":"A"}],"versions":[{"serial":"SLPS-00001","game":"a","support":"playable","folder":"G1/JAP"}]})"));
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
        QCOMPARE(s.stringValue(QStringLiteral("general/language")), QStringLiteral("auto"));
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
        QCOMPARE(s.stringValue(QStringLiteral("general/language")), QStringLiteral("auto"));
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
    // compat (DEC-139): GameCube header read by DiscImage from the bytes, whatever the file name
    void discImageGameCubeHeader() {
        QTemporaryDir dir;
        std::vector<std::uint8_t> gc(0x8000, 0);
        std::memcpy(gc.data(), "GD7E70", 6);
        gc[7] = 1;
        gc[0x1C] = 0xC2; gc[0x1D] = 0x33; gc[0x1E] = 0x9F; gc[0x1F] = 0x3D;
        std::memcpy(gc.data() + 0x20, "Dragon Ball Z Budokai", 21);
        gc[0x440 + 0x1B] = 1; // bi2.bin region: USA
        QString err;
        auto d = DiscImage::open(writeFile(dir.path(), QStringLiteral("budokai.bin"), gc), &err);
        QVERIFY(d && d->gameCube());
        QCOMPARE(d->format(), ContainerFormat::Unknown); // no ISO 9660 file system
        QCOMPARE(d->gameCube()->gameId, QStringLiteral("GD7E70"));
        QCOMPARE(d->gameCube()->maker, QStringLiteral("70"));
        QCOMPARE(d->gameCube()->version, 1);
        QCOMPARE(d->gameCube()->region, 1);
        QCOMPARE(d->gameCube()->title, QStringLiteral("Dragon Ball Z Budokai"));
        QCOMPARE(gameCubeRegionName(*d->gameCube()), QStringLiteral("États-Unis"));
        // region unknown in bi2: the 4th letter of the code decides
        GameCubeHeader h;
        h.gameCode = QStringLiteral("GZBJ");
        QCOMPARE(gameCubeRegionName(h), QStringLiteral("Japon"));
        // no magic, bad game id, too short: not a GameCube disc
        auto bad = gc;
        bad[0x1C] = 0;
        d = DiscImage::open(writeFile(dir.path(), QStringLiteral("a.iso"), bad), &err);
        QVERIFY(d && !d->gameCube());
        bad = gc;
        bad[2] = 'x';
        d = DiscImage::open(writeFile(dir.path(), QStringLiteral("b.iso"), bad), &err);
        QVERIFY(d && !d->gameCube());
        d = DiscImage::open(writeFile(dir.path(), QStringLiteral("c.iso"), std::vector<std::uint8_t>(gc.begin(), gc.begin() + 0x100)), &err);
        QVERIFY(d && !d->gameCube());
        // a PS2 image is not taken for a GameCube one
        d = DiscImage::open(writeFile(dir.path(), QStringLiteral("gc.iso"), ps2Image()), &err);
        QVERIFY(d && !d->gameCube());
        QCOMPARE(d->format(), ContainerFormat::Iso2048);
    }
    // DEC-139: a GameCube Budokai disc is named from the catalogue and shown not supported
    void inspectGameCubeRecognized() {
        QTemporaryDir dir;
        std::vector<std::uint8_t> gc(0x8000, 0);
        std::memcpy(gc.data(), "GD7E70", 6);
        gc[0x1C] = 0xC2; gc[0x1D] = 0x33; gc[0x1E] = 0x9F; gc[0x1F] = 0x3D;
        std::memcpy(gc.data() + 0x20, "Dragon Ball Z Budokai", 21);
        gc[0x440 + 0x1B] = 1;
        IsoManager m(GameCatalog::builtin(), dir.filePath(QStringLiteral("hashes.json")));
        const DiscReport r = m.inspect(writeFile(dir.path(), QStringLiteral("disc.img"), gc));
        QCOMPARE(r.platformId, QStringLiteral("gamecube"));
        QCOMPARE(r.serial, QStringLiteral("GD7E70"));
        QCOMPARE(r.title, QStringLiteral("Dragon Ball Z: Budokai"));
        QCOMPARE(r.region, QStringLiteral("États-Unis"));
        QCOMPARE(r.support, SupportLevel::Recognized);
        QCOMPARE(r.verdict, Verdict::Unsupported);
        QVERIFY(!r.canDecompile());
        const ValidationCheck* f = r.check(QStringLiteral("format"));
        QVERIFY(f && f->state == CheckState::Passed);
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
        IsoManager m(catalogKnowing({img}), dir.filePath(QStringLiteral("hashes.json")));
        qint64 last = -1;
        const DiscReport r = m.inspect(path, [&](qint64 done, qint64 total) {
            QVERIFY(done <= total);
            last = done;
        });
        QCOMPARE(r.verdict, Verdict::Ready);
        QVERIFY(r.canDecompile());
        QCOMPARE(last, qint64(img.size()));
        QCOMPARE(r.sha256, QString::fromStdString(ps2::sha256_hex(img))); // independent SHA-256
        QVERIFY(r.sha256Known);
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
    void inspectOtherCopyAccepted() { // DEC-220
        QTemporaryDir dir;
        const QString path = writeFile(dir.path(), QStringLiteral("g.iso"), ps2Image("SLPS_251.74", true, 8, "one byte changed"));
        // another program than the verified one: offered, and said
        const DiscReport r = IsoManager(catalogKnowing({ps2Image()}), {}).inspect(path);
        QVERIFY(r.canDecompile());
        QVERIFY(!r.sha256Known && !r.programKnown);
        QCOMPARE(r.check(QStringLiteral("support"))->state, CheckState::Warning);
        QVERIFY(r.verdictMessage.contains(QStringLiteral("différent")));
        // the same program in another image
        QFile games(QStringLiteral(":/dbzl/games.json"));
        QVERIFY(games.open(QIODevice::ReadOnly));
        const auto cat = GameCatalog::fromJson(QByteArray(games.readAll()).replace("fedbdb1a7257b98f7d9d13f7e7da002e3b4576fa521293b45ad83881444e65e0",
                                                                                   QByteArray::fromStdString(ps2::sha256_hex(mipsElf()))));
        QVERIFY(cat.has_value());
        const DiscReport same = IsoManager(*cat, {}).inspect(path);
        QVERIFY(same.canDecompile() && !same.sha256Known && same.programKnown);
        QCOMPARE(same.check(QStringLiteral("support"))->state, CheckState::Passed);
        QVERIFY(same.verdictMessage.contains(QStringLiteral("identique")));
        // cut short: still refused
        auto cut = ps2Image("SLPS_251.74", true, 8, "one byte changed");
        cut.resize(cut.size() - 2048);
        QVERIFY(!IsoManager(*cat, {}).inspect(writeFile(dir.path(), QStringLiteral("cut.iso"), cut)).canDecompile());
        // a playable version has at least one verified dump, or nobody could play it
        const GameCatalog all = GameCatalog::builtin(); // named: a temporary would be gone inside the loop
        for (const CatalogVersion& v : all.versions())
            if (GameCatalog::rebuilt(v.support)) QVERIFY2(!v.knownSha256.isEmpty() && v.program.size() == 64, qPrintable(v.serial));
    }
    void sha256Stream() { // known answers (FIPS 180-4), in one piece and cut
        QCOMPARE(Sha256Stream().finish().toHex(), QByteArray("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
        Sha256Stream a;
        QVERIFY(a.update("a", 1) && a.update("bc", 2));
        QCOMPARE(a.finish().toHex(), QByteArray("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        QVERIFY(a.ok());
    }
    void portableData() { // DEC-192: portable.txt next to the program keeps everything in data/
        QTemporaryDir dir;
        const QByteArray before = qgetenv("DBZ_LAUNCHER_DATA");
        qunsetenv("DBZ_LAUNCHER_DATA");
        const QString normal = DataLayout::fromEnvironment().root();
        QCOMPARE(DataLayout::fromEnvironment(dir.path()).root(), normal);
        writeFile(dir.path(), QStringLiteral("portable.txt"), QByteArray("x"));
        QCOMPARE(DataLayout::fromEnvironment(dir.path()).root(), QDir::cleanPath(dir.path() + QStringLiteral("/data")));
        qputenv("DBZ_LAUNCHER_DATA", "/elsewhere"); // the tests' own folder still wins
        QCOMPARE(DataLayout::fromEnvironment(dir.path()).root(), QDir::cleanPath(QStringLiteral("/elsewhere")));
        if (before.isNull()) qunsetenv("DBZ_LAUNCHER_DATA");
        else qputenv("DBZ_LAUNCHER_DATA", before);
    }
    void inspectExperimental() { // DEC-191
        QTemporaryDir dir;
        const auto img = ps2Image("SLES_527.30");
        const QString path = writeFile(dir.path(), QStringLiteral("b3.iso"), img);
        GameCatalog cat = GameCatalog::builtin();
        QVERIFY(cat.addKnownDump(QStringLiteral("SLES-52730"), QString::fromStdString(ps2::sha256_hex(img))));
        const DiscReport r = IsoManager(cat, {}).inspect(path);
        QCOMPARE(r.canDecompile(), kExperimentalOffered);
        QVERIFY(r.check(QStringLiteral("support"))->state != CheckState::Passed);
        if (kExperimentalOffered) QVERIFY(r.verdictMessage.contains(QStringLiteral("expérimentale")));
        QCOMPARE(IsoManager(GameCatalog::builtin(), {}).inspect(path).canDecompile(), kExperimentalOffered); // DEC-220: any copy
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
        const QString path = writeFile(dir.path(), QStringLiteral("kr.iso"), ps2Image("SLKA_250.46"));
        IsoManager m(GameCatalog::builtin(), {});
        const DiscReport r = m.inspect(path);
        QCOMPARE(r.verdict, Verdict::Unsupported);
        QCOMPARE(r.title, QStringLiteral("Dragon Ball Z: Budokai"));
        QCOMPARE(r.region, QStringLiteral("Corée"));
        QVERIFY(r.verdictMessage.contains(QStringLiteral("SLPS-25174")));
        QVERIFY(r.verdictMessage.contains(QStringLiteral("SLES-51233")));
        QVERIFY(r.verdictMessage.contains(QStringLiteral("SLUS-20591")));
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
        const QString empty = writeFile(dir.path(), QStringLiteral("empty.iso"), QByteArray());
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
        const DiscReport rep = IsoManager(catalogKnowing({ps2Image()}), {}).inspect(path);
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
        IsoManager m(catalogKnowing({ps2Image(), ps2Image("SLPS_251.74", true, 8, "other dump")}), {});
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
        const QString path = writeFile(isoDir.path(), QStringLiteral("kr.iso"), ps2Image("SLKA_250.46"));
        GameManager gm{DataLayout(dataDir.path())};
        QVERIFY(gm.load());
        const RegisterResult r = gm.registerDisc(IsoManager(GameCatalog::builtin(), {}).inspect(path));
        QVERIFY(!r.project);
        QVERIFY(!r.error.isEmpty());
        QVERIFY(QDir(dataDir.filePath(QStringLiteral("Library/Games"))).isEmpty());
    }
    // ---- versions side by side (DEC-128) --------------------------------
    static Project fakeProject(const QString& root, const QString& serial, const QByteArray& lib) {
        Project p;
        p.serial = serial;
        p.id = serial + QStringLiteral("_0123456789ab");
        p.dir = root + QStringLiteral("/Library/Games/") + p.id;
        p.gameId = QStringLiteral("budokai1");
        p.state = ProjectState::Decompiled;
        QDir().mkpath(p.dir + QStringLiteral("/build"));
        QDir().mkpath(p.dir + QStringLiteral("/source"));
        writeFile(p.dir + QStringLiteral("/build"), gameLibName(), lib);
        writeFile(p.dir + QStringLiteral("/source"), QStringLiteral("image.bin"), QByteArray("image of ") + serial.toUtf8());
        writeFile(p.dir + QStringLiteral("/source"), QStringLiteral("recomp.json"), QByteArray(R"({"format":"ps2-recomp-report/1","entry":"00100008"})"));
        p.isoPath = writeFile(root, serial + QStringLiteral(".iso"), QByteArray("iso"));
        return p;
    }
    static QByteArray readAll(const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    void oldTranslationSeen() { // DEC-218
        QTemporaryDir dir;
        const GameCatalog cat = GameCatalog::builtin();
        for (const char* s : {"SLES-51233", "SLES-51839", "SLES-52730", "SLES-53346"}) QCOMPARE(cat.find(QLatin1String(s))->variants, QStringList{QStringLiteral("pal60")});
        QVERIFY(cat.find(QStringLiteral("SLPS-25330"))->variants.isEmpty());
        Project p = fakeProject(dir.path(), QStringLiteral("SLES-51839"), "lib");
        p.sha256 = cat.find(p.serial)->knownSha256.first();
        const auto report = [&](const QByteArray& json) { writeFile(p.dir + QStringLiteral("/source"), QStringLiteral("recomp.json"), json); };
        QVERIFY(!translationOutdated(p, cat)); // the report does not say: never a false alarm
        report(R"({"code_variants":[]})");
        QVERIFY(translationOutdated(p, cat));
        Project other = p;
        other.sha256 = QString(64, QLatin1Char('0')); // DEC-220: another copy may never get the variant
        QVERIFY(!translationOutdated(other, cat));
        report(R"({"code_variants":[{"name":"pal60","bit":1,"words":9}]})");
        QVERIFY(!translationOutdated(p, cat));
        const Project jp = fakeProject(dir.path(), QStringLiteral("SLPS-25330"), "lib");
        writeFile(jp.dir + QStringLiteral("/source"), QStringLiteral("recomp.json"), R"({"code_variants":[]})");
        QVERIFY(!translationOutdated(jp, cat)); // nothing to gain in this version
        // the sources are found from a build folder only
        QVERIFY(developmentSource(dir.path()).isEmpty());
        writeFile(dir.path(), QStringLiteral("dbzl-source.txt"), "D:/src é\n");
        QCOMPARE(developmentSource(dir.path()), QStringLiteral("D:/src é"));
    }
    void versionInstallCopiesOnlyChanges() {
        QTemporaryDir dir;
        const DataLayout layout(dir.path());
        QVERIFY(versionPaths(layout, QStringLiteral("../x")).install.isEmpty());
        const VersionPaths vp = versionPaths(layout, QStringLiteral("DBZ1/EUR"));
        QCOMPARE(vp.install, dir.path() + QStringLiteral("/DBZ1/EUR"));
        QCOMPARE(vp.save, dir.path() + QStringLiteral("/save/DBZ1/EUR"));
        QCOMPARE(vp.display(), dir.path() + QStringLiteral("/config/DBZ1/EUR/display.ini"));
        Project p = fakeProject(dir.path(), QStringLiteral("SLES-51233"), "native game v1");
        InstallResult r = installVersion(p, vp);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.copied, 3);
        QCOMPARE(readAll(vp.install + QLatin1Char('/') + gameLibName()), QByteArray("native game v1"));
        QCOMPARE(readAll(vp.install + QStringLiteral("/image.bin")), QByteArray("image of SLES-51233"));
        QVERIFY(!QFileInfo::exists(vp.install + QLatin1Char('/') + gameLibName() + QStringLiteral(".part")));
        const auto v = readJsonObject(vp.install + QStringLiteral("/version.json"));
        QVERIFY(v);
        QCOMPARE(v->value(QStringLiteral("project")).toString(), p.id);
        QCOMPARE(v->value(QStringLiteral("serial")).toString(), QStringLiteral("SLES-51233"));
        r = installVersion(p, vp); // nothing changed
        QVERIFY(r.ok);
        QCOMPARE(r.copied, 0);
        // a rebuild: only the library is copied again
        const QString lib = p.dir + QStringLiteral("/build/") + gameLibName();
        writeFile(p.dir + QStringLiteral("/build"), gameLibName(), "native game v2, rebuilt");
        QFile f(lib);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.setFileTime(QDateTime::currentDateTime().addSecs(10), QFileDevice::FileModificationTime));
        f.close();
        r = installVersion(p, vp);
        QVERIFY(r.ok);
        QCOMPARE(r.copied, 1);
        QCOMPARE(readAll(vp.install + QLatin1Char('/') + gameLibName()), QByteArray("native game v2, rebuilt"));
        // a missing output is an error, the installed copy is kept
        QVERIFY(QFile::remove(p.dir + QStringLiteral("/source/image.bin")));
        r = installVersion(p, vp);
        QVERIFY(!r.ok);
        QVERIFY(r.error.contains(QStringLiteral("image.bin")));
        QCOMPARE(readAll(vp.install + QStringLiteral("/image.bin")), QByteArray("image of SLES-51233"));
    }
    void versionDataLegacyCopiedOnce() {
        QTemporaryDir dir;
        const DataLayout layout(dir.path());
        QDir().mkpath(dir.filePath(QStringLiteral("save")));
        writeFile(dir.filePath(QStringLiteral("save")), QStringLiteral("card0.ps2"), "old card");
        writeFile(dir.path(), QStringLiteral("display.ini"), "window = 1440x1080\n");
        const VersionPaths jp = versionPaths(layout, QStringLiteral("DBZ1/JAP"));
        const VersionPaths eu = versionPaths(layout, QStringLiteral("DBZ1/EUR"));
        QCOMPARE(prepareVersionData(layout, eu, false), 0); // a new version starts empty
        QVERIFY(QDir(eu.save).exists() && QDir(eu.config).exists());
        QVERIFY(QDir(eu.save).isEmpty());
        QCOMPARE(prepareVersionData(layout, jp, true), 2);
        QCOMPARE(readAll(jp.save + QStringLiteral("/card0.ps2")), QByteArray("old card"));
        QCOMPARE(readAll(jp.display()), QByteArray("window = 1440x1080\n"));
        // the originals stay (the SDL launcher still uses them)
        QCOMPARE(readAll(dir.filePath(QStringLiteral("save/card0.ps2"))), QByteArray("old card"));
        QVERIFY(QFileInfo::exists(dir.filePath(QStringLiteral("display.ini"))));
        // once only: the version's own files are never replaced
        writeFile(jp.save, QStringLiteral("card0.ps2"), "played in JAP");
        writeFile(dir.filePath(QStringLiteral("save")), QStringLiteral("card0.ps2"), "old card, changed");
        QCOMPARE(prepareVersionData(layout, jp, true), 0);
        QCOMPARE(readAll(jp.save + QStringLiteral("/card0.ps2")), QByteArray("played in JAP"));
    }
    void gameDiagnostics() { // DEC-147
        LaunchPlan plan;
        plan.logFile = QStringLiteral("/games/p/logs/game.log");
        GameRunner::applyDiagnostics(plan, QStringLiteral("off"));
        QVERIFY(!plan.environment.contains(QStringLiteral("PS2_DEBUG")));
        GameRunner::applyDiagnostics(plan, QStringLiteral("bogus"));
        QVERIFY(!plan.environment.contains(QStringLiteral("PS2_DEBUG")));
        GameRunner::applyDiagnostics(plan, QStringLiteral("full"));
        QCOMPARE(plan.environment.value(QStringLiteral("PS2_DEBUG")), QStringLiteral("full"));
        QCOMPARE(QDir::fromNativeSeparators(plan.environment.value(QStringLiteral("PS2_DEBUG_DIR"))).endsWith(QStringLiteral("/games/p/logs/diagnostic")), true);
        GameRunner::applyDiagnostics(plan, QStringLiteral("light")); // a value already set is kept
        QCOMPARE(plan.environment.value(QStringLiteral("PS2_DEBUG")), QStringLiteral("full"));
        SettingsManager s(QStringLiteral("unused.json"));
        QCOMPARE(s.stringValue(QStringLiteral("advanced/gameDiagnostics")), QStringLiteral("off"));
    }
    void lastRunOfTheJournal() { // DEC-174
        QTemporaryDir dir;
        QString warn;
        QCOMPARE(GameRunner::lastRun(dir.path(), &warn), QString()); // never started
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("logs")));
        writeFile(dir.filePath(QStringLiteral("logs")), QStringLiteral("game.log"),
                  "runner: status renderer=vulkan asked=auto software=0 profile=high device=RTX 5060\n");
        QCOMPARE(GameRunner::lastRun(dir.path(), &warn), QStringLiteral("Vulkan · RTX 5060, profil performant"));
        QVERIFY(warn.isEmpty());
        writeFile(dir.filePath(QStringLiteral("logs")), QStringLiteral("game.log"),
                  "runner: status renderer=cpu asked=auto software=1 profile=low device=\n");
        QCOMPARE(GameRunner::lastRun(dir.path(), &warn), QStringLiteral("processeur, profil modeste"));
        QVERIFY(warn.contains(QStringLiteral("carte graphique")));
    }
    void launchPlanPerVersion() {
        QTemporaryDir dir;
        const DataLayout layout(dir.path());
        Toolchain tools;
        tools.toolsDir = dir.path();
        const GameRunner runner(layout, tools);
        const struct {
            const char *serial, *folder, *title;
        } cases[] = {{"SLPS-25174", "DBZ1/JAP", "ドラゴンボールZ PC RECOMP"},
                     {"SLES-51233", "DBZ1/EUR", "DRAGON BALL Z BUDOKAI PC RECOMP"},
                     {"SLUS-20591", "DBZ1/USA", "DRAGON BALL Z BUDOKAI PC RECOMP"}};
        for (const auto& c : cases) {
            const QString serial = QString::fromLatin1(c.serial), folder = QString::fromLatin1(c.folder);
            const Project p = fakeProject(dir.path(), serial, QByteArray("game of ") + c.serial);
            const LaunchPlan plan = runner.plan(p);
            QVERIFY2(plan.ok(), qPrintable(plan.error));
            QCOMPARE(plan.versionFolder, folder);
            const QString root = dir.path() + QLatin1Char('/');
            QCOMPARE(plan.environment.value(QStringLiteral("PS2_RUNNER_GAMELIB")), root + folder + QLatin1Char('/') + gameLibName());
            QCOMPARE(plan.environment.value(QStringLiteral("PS2_RUNNER_MC_DIR")), root + QStringLiteral("save/") + folder);
            QCOMPARE(plan.environment.value(QStringLiteral("PS2_RUNNER_DISPLAY")), root + QStringLiteral("config/") + folder + QStringLiteral("/display.ini"));
            QCOMPARE(plan.environment.value(QStringLiteral("PS2_RUNNER_TEXTURE_USAGE")),
                     root + QStringLiteral("config/") + folder + QStringLiteral("/texture-usage.txt")); // DEC-132
            if (!qEnvironmentVariableIsSet("PS2_RUNNER_TITLE"))
                QCOMPARE(plan.environment.value(QStringLiteral("PS2_RUNNER_TITLE")), QString::fromUtf8(c.title));
            QCOMPARE(plan.arguments.value(0), root + folder + QStringLiteral("/image.bin"));
            QCOMPARE(plan.arguments.value(1), QStringLiteral("00100008"));
            QCOMPARE(readAll(root + folder + QLatin1Char('/') + gameLibName()), QByteArray("game of ") + c.serial);
            QVERIFY(QFileInfo::exists(root + QStringLiteral("config/") + folder + QStringLiteral("/display.ini")));
        }
        // the three installs are separate
        QCOMPARE(QDir(dir.filePath(QStringLiteral("DBZ1"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList({"EUR", "JAP", "USA"}));
    }
    void foreignFolderNeverOverwritten() {
        QTemporaryDir isoDir, dataDir;
        const QString path = writeFile(isoDir.path(), QStringLiteral("g.iso"), ps2Image());
        const DiscReport rep = IsoManager(catalogKnowing({ps2Image()}), {}).inspect(path);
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
            id = gm.registerDisc(IsoManager(catalogKnowing({ps2Image()}), {}).inspect(path)).project->id;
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
        const Project p = *gm.registerDisc(IsoManager(catalogKnowing({ps2Image()}), {}).inspect(path)).project;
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

// DEC-205: the interface and the game's first window for real screens
// DEC-208: the sizes chosen from measured figures
void CoreTests::quality() {
    const auto text = [](const char* kind, int vram, double low, double high) {
        return QStringLiteral("gpu = Test GPU\nkind = %1\nvram_mib = %2\nram_mib = 16000\nlow_w = 640\nlow_h = 480\ndraw_us_low = %3\n"
                              "high_w = 1920\nhigh_h = 1440\ndraw_us_high = %4\n").arg(QLatin1String(kind)).arg(vram).arg(low).arg(high);
    };
    const QSize fhd(1920, 1080);
    const auto lines = [&](const QString& t, bool android = false, QSize screen = QSize(1920, 1080)) {
        return bestQuality(MachineMeasure::parse(t), screen, android).lines;
    };
    const QString rtx5060 = text("discrete", 8110, 48.5, 223); // measured
    QCOMPARE(lines(rtx5060), 2160);
    // the game itself on that machine: 5.6 ms at 2160 lines, 14.2 at 3600
    const MachineMeasure m = MachineMeasure::parse(rtx5060);
    QVERIFY(std::abs(fightMs(m, 2160) - 5.6) < 0.6);
    QVERIFY(std::abs(fightMs(m, 3600) - 14.2) < 1.5);
    QCOMPARE(lines(text("discrete", 24000, 12, 45)), 4320);  // four to five times faster: 8K
    QCOMPARE(lines(text("discrete", 8110, 12, 45)), 2160);   // as fast, not the memory
    QCOMPARE(lines(text("discrete", 4000, 200, 1000)), 1080);
    QCOMPARE(lines(text("integrated", 0, 3000, 20000)), 448);
    QCOMPARE(lines(text("software", 0, 1, 2)), 448);         // whatever it says
    QCOMPARE(lines(text("discrete", 24000, 12, 45), true, QSize(3120, 1440)), 1440); // a phone: its screen
    // the same RTX 5060 while a compilation took the whole processor, measured
    QVERIFY(MachineMeasure::parse(text("discrete", 8110, 1427.5, 1642.1)).disturbed());
    QVERIFY(MachineMeasure::parse(text("discrete", 8110, 1913, 1645.9)).disturbed());
    QVERIFY(!m.disturbed());
    QVERIFY(!MachineMeasure::parse(text("integrated", 0, 3000, 20000)).disturbed());
    // Galaxy S24 Ultra, measured (no pixel interlock): 960x720 held 57 to 60 pictures/s, 1920x1440 did not
    const QString s24 = text("integrated", 15180, 527.84, 1023.79) + QStringLiteral("interlock = 0\n");
    QCOMPARE(lines(s24, true, QSize(3120, 1440)), 720);
    QVERIFY(fightMs(MachineMeasure::parse(s24), 1440) > 14.0);
    QVERIFY(!bestQuality(MachineMeasure::parse(QStringLiteral("gpu = X\ndraw_us_low = nan")), fhd, false).valid());
    QVERIFY(!bestQuality(MachineMeasure::parse(QString()), fhd, false).valid());
    QTemporaryDir dir;
    QVERIFY(!loadQuality(dir.path()).valid());
    const Quality q = bestQuality(m, fhd, false);
    QVERIFY(saveQuality(dir.path(), q));
    QCOMPARE(loadQuality(dir.path()).lines, 2160);
    QCOMPARE(loadQuality(dir.path()).name(), QStringLiteral("4K"));
    QCOMPARE(loadQuality(dir.path()).gpu, QStringLiteral("Test GPU"));
    Quality low = q; // measured while the machine was busy
    low.lines = 1080;
    QCOMPARE(keepBest(q, low, false).lines, 2160);
    QCOMPARE(keepBest(q, low, true).lines, 1080);
    QCOMPARE(keepBest(low, q, false).lines, 2160);
    low.gpu = QStringLiteral("Other GPU");
    QCOMPARE(keepBest(q, low, false).lines, 1080);
    QFile f(dir.filePath(QStringLiteral("quality.ini")));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("lines = 99999\n");
    f.close();
    QVERIFY(!loadQuality(dir.path()).valid()); // damaged: as if never measured
}

void CoreTests::deviceFit() {
    using namespace device;
    QCOMPARE(autoScalePercent({1920, 1040}, false), 100);
    QCOMPARE(autoScalePercent({1280, 800}, false), 100);  // Steam Deck
    QCOMPARE(autoScalePercent({2560, 1400}, false), 100);
    QCOMPARE(autoScalePercent({3840, 2160}, false), 200); // television left at 100 %
    QCOMPARE(autoScalePercent({1092, 574}, false), 89);   // small laptop at 125 %
    QCOMPARE(autoScalePercent({}, false), 100);
    QCOMPARE(autoScalePercent({780, 360}, true), 80);     // A20e, S24
    QCOMPARE(autoScalePercent({360, 780}, true), 80);     // held upright
    QCOMPARE(autoScalePercent({640, 360}, true), 71);
    QCOMPARE(autoScalePercent({1280, 800}, true), 100);   // tablet
    QCOMPARE(gameWindow({}), QSize(1440, 1080));
    QCOMPARE(gameWindow({1920, 1080}), QSize(1152, 864));
    QCOMPARE(gameWindow({1366, 768}), QSize(800, 600));
    QCOMPARE(gameWindow({3840, 2160}), QSize(2304, 1728));
}

QTEST_GUILESS_MAIN(CoreTests)
#include "test_core.moc"
