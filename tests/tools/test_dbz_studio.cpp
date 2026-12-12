// FR : Tests de DBZ Studio sans fenêtre : mod.json écrit / relu / validé par l'analyseur du jeu, état mods.ini, catalogue du disque réel (DEC-102).
// DBZ Studio's data layer (DEC-102), no window: mod drafts written, read
// back and checked by the game's own parser, mods.ini state, ids; with
// PS2_TEST_ISO_SLPS25174 set, the disc's catalogue is compared with the
// reference counts of the dbz-assets test and a texture is decoded, saved
// as a mod texture and found under its texture pack name.
#include "game_data.h"
#include "mod_store.h"
#include "modkit/hd_check.h"

extern "C" {
#include "graphics/ps2_texpack.h"
}

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>

static int checks, failures;
#define CHECK(c)                                                                                                                                     \
    do {                                                                                                                                             \
        ++checks;                                                                                                                                    \
        if (!(c)) {                                                                                                                                  \
            ++failures;                                                                                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                                                 \
        }                                                                                                                                            \
    } while (0)

static void mods(const QString& root) {
    ModStore store(root + QStringLiteral("/mods"));
    CHECK(ModStore::makeId(QStringLiteral("Textures HD Full HD (x3)")) == QStringLiteral("textures-hd-full-hd-x3"));
    CHECK(ModStore::makeId(QStringLiteral("..Goku")) == QStringLiteral("goku"));
    ModDraft d;
    d.id = QStringLiteral("test-mod");
    d.name = QStringLiteral("Mod d'essai é");
    d.scope = QStringLiteral("game");
    d.textures = QStringLiteral("textures");
    d.patches.append({QStringLiteral("0x00100000"), QStringLiteral("u16"), QStringLiteral("0x1234"), QStringLiteral("once"),
                      QStringLiteral("0x00100004"), QStringLiteral("u8"), QStringLiteral("7"), QStringLiteral("note")});
    d.patches.append({QStringLiteral("0x00100008"), QStringLiteral("f32"), QStringLiteral("1.5"), QStringLiteral("always"), {}, {}, {}, {}});
    d.files.append({QStringLiteral("/USR/DATA_JP.AFS"), 12, QStringLiteral("files/DATA_JP_12.bin")});
    QString err;
    CHECK(store.save(d, &err));
    CHECK(QFile::exists(root + QStringLiteral("/mods/test-mod/mod.json")));
    CHECK(QDir(root + QStringLiteral("/mods/test-mod/textures")).exists());
    ModDraft back;
    CHECK(store.load(QStringLiteral("test-mod"), &back, &err));
    CHECK(back.name == d.name && back.scope == QStringLiteral("game") && back.textures == QStringLiteral("textures"));
    CHECK(back.patches.size() == 2 && back.patches[0].when == QStringLiteral("once") && back.patches[0].ifType == QStringLiteral("u8"));
    CHECK(back.patches[0].ifEquals == QStringLiteral("7") && back.patches[1].type == QStringLiteral("f32") && back.patches[1].value == QStringLiteral("1.5"));
    CHECK(back.files.size() == 1 && back.files[0].entry == 12 && back.files[0].file == QStringLiteral("files/DATA_JP_12.bin"));
    // refused by the game's parser: never written
    ModDraft bad = d;
    bad.id = QStringLiteral("Bad Id");
    CHECK(!store.save(bad, &err) && !err.isEmpty());
    bad = d;
    bad.id = QStringLiteral("bad2");
    bad.files[0].file = QStringLiteral("../outside.bin");
    CHECK(!store.save(bad, &err));
    CHECK(!QFile::exists(root + QStringLiteral("/mods/bad2/mod.json")));
    bad = d;
    bad.id = QStringLiteral("bad3");
    bad.patches[0].type = QStringLiteral("u64");
    CHECK(!store.save(bad, &err));
    // listed as the launcher and the game list it, switched on in mods.ini
    QList<ModEntry> l = store.list();
    CHECK(l.size() == 1 && l[0].id == QStringLiteral("test-mod") && !l[0].enabled && l[0].patches == 2 && l[0].files == 1);
    CHECK(store.setEnabled(QStringLiteral("test-mod"), true, &err));
    QFile st(store.statePath());
    CHECK(st.open(QIODevice::ReadOnly) && st.readAll().contains("test-mod=1"));
    l = store.list();
    CHECK(l.size() == 1 && l[0].enabled);
}

static void disc(const QString& root) {
    QString iso = qEnvironmentVariable("PS2_TEST_ISO_SLPS25174");
    if (iso.isEmpty()) return;
    GameData g;
    QString err;
    CHECK(g.open(iso, &err));
    CHECK(g.bootName() == QStringLiteral("SLPS-25174"));
    int data = g.archiveIndex(QStringLiteral("/usr/data_jp.afs"));
    CHECK(data >= 0 && g.archives()[static_cast<size_t>(data)].entries.size() == 2572);
    g.buildCatalogue({}, nullptr);
    CHECK(g.catalogued());
    // the dbz-assets test's reference: 8472 textures in DATA_JP.AFS, 4165 named
    size_t inData = 0, named = 0, amo = 0, amoValid = 0;
    for (const auto& t : g.textures())
        if (t.arch == data) {
            ++inData;
            named += t.name != 0;
        }
    for (const auto& m : g.models())
        if (m.arch == data) {
            ++amo;
            amoValid += m.valid;
        }
    std::printf("disc: %zu textures in DATA_JP.AFS (%zu named), %zu models (%zu read), %zu textures in all\n", inData, named, amo, amoValid,
                g.textures().size());
    CHECK(inData == 8472 && named == 4165);
    CHECK(amoValid >= 398);
    // a named texture: decoded, written as a mod texture, found by its name
    const TexRef* r = nullptr;
    for (const auto& t : g.textures())
        if (t.name && t.t.w >= 64) {
            r = &t;
            break;
        }
    CHECK(r != nullptr);
    if (!r) return;
    QImage img = g.textureImage(*r);
    CHECK(!img.isNull() && img.width() == static_cast<int>(r->t.w));
    QString dir = root + QStringLiteral("/pack");
    QDir().mkpath(dir);
    QString png = dir + QStringLiteral("/%1.png").arg(r->name, 16, 16, QChar('0'));
    CHECK(img.save(png, "PNG"));
    // the engine's pack reads it back: same name, same picture (alpha 255 -> 0x80)
    Ps2TexPack* p = ps2_texpack_new();
    const QByteArray name = QStringLiteral("%1.png").arg(r->name, 16, 16, QChar('0')).toUtf8();
    const char* files[] = {name.constData()};
    char e[256];
    CHECK(ps2_texpack_add_dir(p, QFile::encodeName(dir).constData(), files, 1, e, sizeof e) == 1);
    uint32_t w = 0, h = 0;
    uint8_t* px = ps2_texpack_load(p, r->name, &w, &h);
    CHECK(px && w == r->t.w && h == r->t.h);
    if (px) {
        QImage gs = img.convertToFormat(QImage::Format_RGBA8888);
        const uint8_t* s = gs.constScanLine(0);
        CHECK(px[0] == s[0] && px[1] == s[1] && px[2] == s[2] && px[3] == (s[3] + 1) / 2);
    }
    std::free(px);
    ps2_texpack_close(p);
}


// DEC-140: HD mod kit checks (names, sizes, proportions, factor, alpha, targets).
static void hdkit() {
    quint64 n = 0;
    CHECK(hdParseName(QStringLiteral("0123456789abcdef.png"), &n) && n == 0x0123456789abcdefull);
    CHECK(hdParseName(QStringLiteral("dir/0123456789ABCDEF_goku face.PNG"), &n) && n == 0x0123456789abcdefull);
    CHECK(hdParseName(QStringLiteral("0123456789abcdef-x4.png"), nullptr));
    CHECK(!hdParseName(QStringLiteral("0123456789abcdeg.png"), nullptr));
    CHECK(!hdParseName(QStringLiteral("0123456789abcdefx.png"), nullptr));
    CHECK(!hdParseName(QStringLiteral("0123456789abcde.png"), nullptr));
    CHECK(!hdParseName(QStringLiteral("0123456789abcdef.jpg"), nullptr));
    CHECK(hdNameText(0xabcull) == QStringLiteral("0000000000000abc"));
    QImage orig(32, 16, QImage::Format_RGBA8888);
    orig.fill(QColor(10, 20, 30, 128));
    QImage x4(128, 64, QImage::Format_RGBA8888);
    x4.fill(Qt::red);
    const QString name = QStringLiteral("0123456789abcdef.png");
    HdCheck c = hdCheck(name, x4, orig);
    CHECK(c.level == HdLevel::Ok && c.factor == 4.0 && c.original == QSize(32, 16));
    c = hdCheck(name, x4.scaled(64, 32), orig);
    CHECK(c.level == HdLevel::Warning && c.factor == 2.0);
    c = hdCheck(name, x4.scaled(128, 128), orig);
    CHECK(c.level == HdLevel::Error);
    c = hdCheck(name, x4.convertToFormat(QImage::Format_RGB888), orig);
    CHECK(c.level == HdLevel::Warning); // original has transparency
    c = hdCheck(name, x4, QImage());
    CHECK(c.level == HdLevel::Warning && c.original.isEmpty());
    c = hdCheck(QStringLiteral("goku.png"), x4, orig);
    CHECK(c.level == HdLevel::Error);
    c = hdCheck(name, QImage(), orig);
    CHECK(c.level == HdLevel::Error);
    c = hdCheck(name, QImage(kHdMaxSide * 2, 4, QImage::Format_RGBA8888), QImage(kHdMaxSide / 2, 1, QImage::Format_RGBA8888));
    CHECK(c.level == HdLevel::Error);
    // targets: unique serials, ids valid for the game's loader
    QStringList seen;
    int playable = 0;
    for (const HdTarget& t : hdTargets()) {
        CHECK(!seen.contains(QString::fromLatin1(t.serial)));
        seen << QString::fromLatin1(t.serial);
        playable += t.playable && *t.serial;
        const QString id = hdModId(t, QStringLiteral("Textures HD x4 !"));
        CHECK(!id.isEmpty() && id.size() <= 64 && id == ModStore::makeId(id));
    }
    CHECK(playable == 3);
    CHECK(hdModId(hdTargets()[0], QStringLiteral("Textures HD")) == QStringLiteral("budokai1-slps25174-textures-hd"));
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    mods(tmp.path());
    disc(tmp.path());
    hdkit();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
