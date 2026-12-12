// FR : Tests du gestionnaire de mods du launcher Qt : import dossier / .zip, activation écrite, ordre, conflits, compatibilité, restauration.
#include "core/GameCatalog.hpp"
#include "core/GameManager.hpp"
#include "core/ModManager.hpp"

#include "formats/ps2_inflate.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace dbzl;

namespace {

void writeFile(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

QByteArray readFile(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void le16(QByteArray& b, quint32 v) {
    b.append(char(v & 255));
    b.append(char(v >> 8 & 255));
}
void le32(QByteArray& b, quint32 v) {
    le16(b, v & 0xffff);
    le16(b, v >> 16);
}

// a .zip with stored entries
QByteArray makeZip(const QList<QPair<QByteArray, QByteArray>>& files) {
    QByteArray z, cd;
    for (const auto& [name, data] : files) {
        const quint32 crc = ps2_crc32(0, reinterpret_cast<const uint8_t*>(data.constData()), static_cast<size_t>(data.size()));
        const quint32 off = static_cast<quint32>(z.size());
        le32(z, 0x04034b50u); le16(z, 20); le16(z, 0); le16(z, 0); le16(z, 0); le16(z, 0);
        le32(z, crc); le32(z, static_cast<quint32>(data.size())); le32(z, static_cast<quint32>(data.size()));
        le16(z, static_cast<quint32>(name.size())); le16(z, 0);
        z.append(name);
        z.append(data);
        le32(cd, 0x02014b50u); le16(cd, 20); le16(cd, 20); le16(cd, 0); le16(cd, 0); le16(cd, 0); le16(cd, 0);
        le32(cd, crc); le32(cd, static_cast<quint32>(data.size())); le32(cd, static_cast<quint32>(data.size()));
        le16(cd, static_cast<quint32>(name.size())); le16(cd, 0); le16(cd, 0); le16(cd, 0); le16(cd, 0); le32(cd, 0); le32(cd, off);
        cd.append(name);
    }
    const quint32 cdOff = static_cast<quint32>(z.size());
    z.append(cd);
    le32(z, 0x06054b50u); le16(z, 0); le16(z, 0); le16(z, static_cast<quint32>(files.size())); le16(z, static_cast<quint32>(files.size()));
    le32(z, static_cast<quint32>(cd.size())); le32(z, cdOff); le16(z, 0);
    return z;
}

QByteArray manifest(const QString& id, const QString& extra = {}) {
    return QStringLiteral("{\"format\":1,\"id\":\"%1\",\"name\":\"Mod %1\"%2}").arg(id, extra).toUtf8();
}

QStringList stateLines(const QString& path) {
    QStringList out;
    for (const QByteArray& l : readFile(path).split('\n'))
        if (!l.isEmpty() && !l.startsWith('#')) out.append(QString::fromUtf8(l));
    return out;
}

QStringList ids(const QList<ModInfo>& l) {
    QStringList o;
    for (const ModInfo& m : l) o.append(m.id);
    return o;
}

} // namespace

class ModTests : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void scanToggleAndOrder() {
        QTemporaryDir t;
        const QString root = t.path();
        writeFile(root + "/mods/one/mod.json", manifest("one", ",\"enabled_by_default\":true,\"game\":\"SLPS-25174\",\"author\":\"X\""));
        writeFile(root + "/mods/two/mod.json", manifest("two"));
        writeFile(root + "/mods/three/mod.json", manifest("three"));
        writeFile(root + "/mods/bad/mod.json", "{\"format\":1,\"id\":\"Bad\",\"name\":\"x\"}");
        writeFile(root + "/mods/notamod/readme.txt", "x");
        ModManager mm(root, root + "/Library/backups");
        QStringList log;
        QList<ModInfo> l = mm.scan(&log);
        // no state file: by id, defaults from the manifests
        QCOMPARE(ids(l), QStringList({"one", "three", "two"}));
        QVERIFY(l[0].enabled && !l[1].enabled);
        QCOMPARE(l[0].author, QString("X"));
        QCOMPARE(l[0].game, QString("SLPS-25174"));
        QCOMPARE(log.size(), 1); // the bad manifest, reported
        // toggle: written for real, in the file the game reads
        QString err;
        QVERIFY(mm.setEnabled("two", true, &err));
        QCOMPARE(stateLines(mm.statePath()), QStringList({"one=1", "three=0", "two=1"}));
        QVERIFY(!mm.setEnabled("nope", true, &err));
        // order: "two" up twice -> first (highest priority)
        QVERIFY(mm.move("two", -1, &err));
        QVERIFY(mm.move("two", -1, &err));
        QVERIFY(mm.move("two", -1, &err)); // already first: unchanged
        QCOMPARE(stateLines(mm.statePath()), QStringList({"two=1", "one=1", "three=0"}));
        l = mm.scan();
        QCOMPARE(ids(l), QStringList({"two", "one", "three"}));
        QCOMPARE(l[2].priority, 2);
        QVERIFY(mm.setOrder({"three"}, &err));
        QCOMPARE(ids(mm.scan()), QStringList({"three", "two", "one"}));
        // a new mod (no line yet) comes last
        writeFile(root + "/mods/aaa/mod.json", manifest("aaa"));
        QCOMPARE(ids(mm.scan()), QStringList({"three", "two", "one", "aaa"}));
    }

    void importFolder() {
        QTemporaryDir t;
        const QString root = t.path() + "/data", src = t.path() + "/src/MyMod";
        writeFile(src + "/mod.json", manifest("my-mod", ",\"textures\":\"tex\""));
        writeFile(src + "/tex/DATA_JP/0123456789abcdef_face.png", "png");
        writeFile(src + "/tex/notes.txt", "n");
        ModManager mm(root, root + "/Library/backups");
        ModImportResult r = mm.importFolder(src);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.id, QString("my-mod"));
        QVERIFY(QFileInfo(root + "/mods/my-mod/tex/DATA_JP/0123456789abcdef_face.png").isFile());
        QCOMPARE(readFile(src + "/mod.json"), manifest("my-mod", ",\"textures\":\"tex\"")); // source untouched
        QCOMPARE(stateLines(mm.statePath()), QStringList({"my-mod=1"}));
        QVERIFY(!QFileInfo::exists(root + "/mods/.import-my-mod"));
        // the same id again: refused, nothing written over
        r = mm.importFolder(src);
        QVERIFY(!r.ok && r.error.contains("déjà installé"));
        // not a mod / a bad manifest / inside the mods folder
        writeFile(t.path() + "/plain/a.txt", "x");
        r = mm.importFolder(t.path() + "/plain");
        QVERIFY(!r.ok && r.error.contains("mod.json"));
        writeFile(t.path() + "/badm/mod.json", "{\"format\":2}");
        r = mm.importFolder(t.path() + "/badm");
        QVERIFY(!r.ok && r.error.contains("format"));
        r = mm.importFolder(root + "/mods/my-mod");
        QVERIFY(!r.ok);
        // missing files of the manifest: imported with a warning
        writeFile(t.path() + "/miss/mod.json",
                  manifest("miss", ",\"files\":[{\"archive\":\"/USR/DATA_JP.AFS\",\"entry\":3,\"file\":\"files/3.bin\"}]"));
        r = mm.importFolder(t.path() + "/miss");
        QVERIFY(r.ok && !r.warnings.isEmpty());
    }

    void importArchive() {
        QTemporaryDir t;
        const QString root = t.path() + "/data";
        ModManager mm(root, root + "/Library/backups");
        writeFile(t.path() + "/Cool Mod.zip", makeZip({{"mod.json", manifest("cool", ",\"textures\":\"t\"")}, {"t/fedcba9876543210.png", "p"}}));
        ModImportResult r = mm.importArchive(t.path() + "/Cool Mod.zip");
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(r.linked); // same disk: a hard link (DEC-104)
        QVERIFY(QFileInfo(root + "/mods/Cool Mod.zip").isFile());
        QCOMPARE(stateLines(mm.statePath()), QStringList({"cool=1"}));
        r = mm.importArchive(t.path() + "/Cool Mod.zip");
        QVERIFY(!r.ok);
        // an older texture pack: textures named as the export names them
        writeFile(t.path() + "/Old.zip", makeZip({{"1111111111111111.png", "p"}, {"sub/2222222222222222_hair.png", "p"}}));
        r = mm.importArchive(t.path() + "/Old.zip");
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.id, QString("pack-old"));
        // no mod.json and no texture: refused
        writeFile(t.path() + "/Empty.zip", makeZip({{"readme.txt", "x"}}));
        r = mm.importArchive(t.path() + "/Empty.zip");
        QVERIFY(!r.ok && r.error.contains("aucune texture"));
        // the content decides: not a zip despite its name
        writeFile(t.path() + "/fake.zip", "this is not a zip");
        r = mm.importArchive(t.path() + "/fake.zip");
        QVERIFY(!r.ok && r.error.contains("lisible"));
        QCOMPARE(mm.scan().size(), 2);
        // removal: the launcher's link only, the player's file stays; folders never
        QString err;
        QVERIFY(mm.removeArchive("cool", &err));
        QVERIFY(!QFileInfo::exists(root + "/mods/Cool Mod.zip") && QFileInfo(t.path() + "/Cool Mod.zip").isFile());
        QCOMPARE(stateLines(mm.statePath()), QStringList({"pack-old=1"}));
        writeFile(root + "/mods/dir/mod.json", manifest("dir"));
        QVERIFY(!mm.removeArchive("dir", &err) && err.contains("dossier"));
        QVERIFY(QFileInfo(root + "/mods/dir/mod.json").isFile());
    }

    void conflicts() {
        QTemporaryDir t;
        const QString root = t.path();
        const QString afsA = ",\"files\":[{\"archive\":\"/USR/DATA_JP.AFS\",\"entry\":7,\"file\":\"f.bin\"}]";
        const QString afsB = ",\"files\":[{\"archive\":\"/usr/data_jp.afs\",\"entry\":7,\"file\":\"f.bin\"}]";
        writeFile(root + "/mods/high/mod.json",
                  manifest("high", ",\"textures\":\"t\"" + afsA + ",\"patches\":[{\"address\":\"0x100\",\"type\":\"u32\",\"value\":1}]"));
        writeFile(root + "/mods/high/t/aaaaaaaaaaaaaaaa.png", "p");
        writeFile(root + "/mods/high/t/DATA_JP/e0006_0x10_t000.png", "p");
        writeFile(root + "/mods/high/t/bbbbbbbbbbbbbbbb.png", "p");
        writeFile(root + "/mods/high/f.bin", "AAAA");
        writeFile(root + "/mods/low/mod.json",
                  manifest("low", ",\"textures\":\"tx\"" + afsB + ",\"patches\":[{\"address\":\"0x102\",\"type\":\"u16\",\"value\":2}]"));
        writeFile(root + "/mods/low/tx/aaaaaaaaaaaaaaaa_x.png", "p");
        writeFile(root + "/mods/low/tx/sub/DATA_JP/e0006_0x10_t000_face.png", "p");
        writeFile(root + "/mods/low/f.bin", "BBBB");
        writeFile(root + "/mods/same/mod.json", manifest("same", afsA));
        writeFile(root + "/mods/same/f.bin", "AAAA");
        ModManager mm(root, root + "/b");
        QString err;
        QVERIFY(mm.setOrder({"high", "low", "same"}, &err));
        for (const char* id : {"high", "low"}) QVERIFY(mm.setEnabled(id, true, &err));
        ModAnalysis a = mm.analyse();
        QVERIFY(!a.cancelled);
        int tex = 0, afs = 0, patch = 0;
        for (const ModConflict& c : a.conflicts) {
            QCOMPARE(c.winner, QString("high"));
            QCOMPARE(c.mods, QStringList({"high", "low"}));
            if (c.kind == ModConflict::Kind::Texture) {
                ++tex;
                QCOMPARE(c.count, 2); // a hash and a place, not bbbb
                QVERIFY(!c.critical);
            } else if (c.kind == ModConflict::Kind::AfsEntry) {
                ++afs;
                QVERIFY(c.critical); // different contents
            } else {
                ++patch;
                QVERIFY(c.critical); // 0x100..0x103 and 0x102..0x103 overlap
            }
        }
        QCOMPARE(tex, 1);
        QCOMPARE(afs, 1);
        QCOMPARE(patch, 1);
        QCOMPARE(a.criticalLosers(), QStringList({"low"}));
        // the same bytes for the same entry: reported, not critical
        QVERIFY(mm.setEnabled("low", false, &err));
        QVERIFY(mm.setEnabled("same", true, &err));
        a = mm.analyse();
        QCOMPARE(a.conflicts.size(), 1);
        QVERIFY(a.conflicts[0].kind == ModConflict::Kind::AfsEntry && !a.conflicts[0].critical);
        QVERIFY(a.criticalLosers().isEmpty());
        // a disabled mod never conflicts
        QVERIFY(mm.setEnabled("same", false, &err));
        QVERIFY(mm.analyse().conflicts.isEmpty());
    }

    void compatibility() {
        const GameCatalog cat = GameCatalog::builtin();
        ModInfo m;
        QString text;
        QCOMPARE(ModManager::compatibility(m, "SLPS-25174", cat, &text), ModCompat::Unspecified);
        m.game = "SLPS-25174";
        QCOMPARE(ModManager::compatibility(m, "SLPS-25174", cat, &text), ModCompat::Compatible);
        QCOMPARE(ModManager::compatibility(m, "SLUS-20591", cat, &text), ModCompat::OtherVersion);
        QVERIFY(text.contains("Japon"));
        m.game = "SLES-51233";
        QCOMPARE(ModManager::compatibility(m, "SLPS-25174", cat, &text), ModCompat::OtherVersion);
        m.game = "slps-25174"; // the game compares exactly: skipped
        QCOMPARE(ModManager::compatibility(m, "SLPS-25174", cat, &text), ModCompat::UnknownGame);
    }

    void restore() {
        QTemporaryDir t;
        const QString root = t.path();
        writeFile(root + "/mods/a/mod.json", manifest("a"));
        writeFile(root + "/mods/b/mod.json", manifest("b"));
        ModManager mm(root, root + "/Library/backups");
        QString err;
        QVERIFY(mm.setOrder({"b", "a"}, &err));
        QVERIFY(mm.setEnabled("a", true, &err) && mm.setEnabled("b", true, &err));
        const QByteArray before = readFile(mm.statePath());
        writeFile(root + "/game.iso", "iso bytes");
        writeFile(root + "/other.iso", "changed");
        Project p1, p2, p3;
        p1.title = p2.title = p3.title = "DBZ";
        p1.serial = "SLPS-25174";
        p1.isoPath = root + "/game.iso";
        p1.sha256 = QString::fromLatin1(QCryptographicHash::hash("iso bytes", QCryptographicHash::Sha256).toHex());
        p2.isoPath = root + "/other.iso";
        p2.sha256 = p1.sha256;
        p3.isoPath = root + "/gone.iso";
        p3.sha256 = p1.sha256;
        const ModRestoreResult r = mm.restore({p1, p2, p3}, true);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.disabled, 2);
        QVERIFY(r.stateVerified);
        QCOMPARE(readFile(r.backup), before); // the previous state kept
        QCOMPARE(stateLines(mm.statePath()), QStringList({"b=0", "a=0"})); // order kept
        QCOMPARE(r.isoOk.size(), 1);
        QCOMPARE(r.isoChanged.size(), 1);
        QCOMPARE(r.isoMissing.size(), 1);
        QVERIFY(QFileInfo(root + "/mods/a/mod.json").isFile()); // nothing deleted
    }
};

QTEST_GUILESS_MAIN(ModTests)
#include "test_mods.moc"
