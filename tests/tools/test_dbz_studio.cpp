// FR : Tests de DBZ Studio sans fenêtre : mod.json écrit / relu / validé par l'analyseur du jeu, état mods.ini, catalogue du disque réel (DEC-102).
// DBZ Studio's data layer (DEC-102), no window: mod drafts written, read
// back and checked by the game's own parser, mods.ini state, ids; with
// PS2_TEST_ISO_SLPS25174 set, the disc's catalogue is compared with the
// reference counts of the dbz-assets test and a texture is decoded, saved
// as a mod texture and found under its texture pack name.
#include "game_data.h"
#include "mod_store.h"
#include "model3d/amo_mesh.h"
#include "model3d/obj_io.h"
#include "modkit/hd_check.h"

extern "C" {
#include "dbz_budokai/assets/dbz_amg.h"
}

#include <cmath>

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


// DEC-141: every #AMG part of every model read: geometry decoded, indices in
// range, finite values, unit normals, bones before their children.
static void amgCheck(GameData& g) {
    size_t parts = 0, ok = 0, verts = 0, tris = 0, badNormals = 0, normals = 0, unmatched = 0, weights = 0;
    QStringList firstErrors;
    for (const auto& m : g.models()) {
        if (!m.valid) continue;
        const QByteArray b = g.entry(m.arch, m.entry);
        if (b.size() < static_cast<qsizetype>(m.off + m.size)) continue;
        const auto* base = reinterpret_cast<const uint8_t*>(b.constData()) + m.off;
        for (uint32_t p = 0; p < m.amo.parts; ++p) {
            if (!m.amo.part[p]) continue;
            ++parts;
            DbzAmg a{};
            char err[160] = {0};
            const uint32_t psz = dbz_amo_part_size(m.size, &m.amo, p);
            if (!dbz_amg_decode(base + m.amo.part[p], psz, &a, err, sizeof err)) {
                if (firstErrors.size() < 8) firstErrors << QStringLiteral("e%1 p%2: %3").arg(m.entry).arg(p).arg(QString::fromUtf8(err));
                continue;
            }
            ++ok;
            bool good = true;
            for (uint32_t i = 0; i < a.bone_count; ++i) good = good && a.bones[i].parent < static_cast<int32_t>(i);
            for (uint32_t s = 0; s < a.strip_count; ++s) good = good && a.strips[s].first + a.strips[s].count <= a.vertex_count;
            for (uint32_t i = 0; i < a.vertex_count; ++i) {
                const DbzAmgVertex& v = a.vertices[i];
                for (float f : v.pos) good = good && std::isfinite(f) && std::fabs(f) < 1e5f;
                for (float f : v.uv) good = good && std::isfinite(f);
                const float l = v.nrm[0] * v.nrm[0] + v.nrm[1] * v.nrm[1] + v.nrm[2] * v.nrm[2];
                if (l > 0) {
                    ++normals;
                    badNormals += std::fabs(l - 1.0f) > 0.05f;
                }
            }
            for (uint32_t s = 0; s < a.strip_count; ++s) tris += dbz_amg_strip_triangles(&a.strips[s]);
            verts += a.vertex_count;
            weights += a.weight_count;
            unmatched += a.weights_unmatched;
            CHECK(good);
            dbz_amg_free(&a);
        }
    }
    std::printf("amg: %zu parts, %zu decoded, %zu vertices, %zu triangles, %zu/%zu normals not unit, %zu weights (%zu unmatched)\n", parts, ok, verts,
                tris, badNormals, normals, weights, unmatched);
    for (const auto& e : firstErrors) std::printf("  amg refused %s\n", qPrintable(e));
    CHECK(parts > 0 && ok * 100 >= parts * 95);
}


// DEC-141: meshes of real models; with DBZ_AMG_RENDER_DIR, pictures of some
// of them (textured and not) for a visual check.
static void meshCheck(GameData& g) {
    const QString dir = qEnvironmentVariable("DBZ_AMG_RENDER_DIR");
    int built = 0, failed = 0, rendered = 0;
    uint32_t misses = 0, groupsWithTex = 0;
    for (const auto& m : g.models()) {
        if (!m.valid) continue;
        AmoMesh mesh;
        QString err;
        if (!buildAmoMesh(g, m, &mesh, &err)) {
            ++failed;
            continue;
        }
        ++built;
        misses += mesh.textureMisses;
        for (const auto& mt : mesh.materials) groupsWithTex += mt.gameTexture != 0xffffffffu;
        CHECK(mesh.mesh.triTex.size() * 3 == mesh.mesh.tri.size() && mesh.vertexPart.size() * 3 == mesh.mesh.pos.size());
        if (!dir.isEmpty() && rendered < 16 && mesh.mesh.tri.size() / 3 > 1500 && built % 7 == 0) {
            ++rendered;
            RenderView v;
            const QString stem = QStringLiteral("%1/e%2_%3").arg(dir).arg(m.entry, 4, 10, QLatin1Char('0')).arg(m.bundleFile);
            renderMesh(mesh.mesh, v, 480, 480).save(stem + QStringLiteral("_tex.png"));
            v.textured = false;
            v.wireframe = true;
            renderMesh(mesh.mesh, v, 480, 480).save(stem + QStringLiteral("_wire.png"));
            std::printf("  rendered %s: %s\n", qPrintable(stem), qPrintable(mesh.describe().replace(QLatin1Char('\n'), QStringLiteral(" | "))));
        }
    }
    std::printf("meshes: %d built, %d without geometry, %u of %u textured groups point past the model's textures\n", built, failed, misses, groupsWithTex);
    CHECK(built >= 398);
}


// Probe (DBZ_AMG_PROBE=<entry>): the model of that entry rendered with the
// textures of each nearby entry.
static void meshProbe(GameData& g) {
    bool okn = false;
    const int e = qEnvironmentVariable("DBZ_AMG_PROBE").toInt(&okn);
    const QString dir = qEnvironmentVariable("DBZ_AMG_RENDER_DIR");
    if (!okn || dir.isEmpty()) return;
    const ModelRef* mr = nullptr;
    for (const auto& m : g.models())
        if (m.entry == e && m.valid) { mr = &m; break; }
    if (!mr) return;
    const QByteArray entry = g.entry(mr->arch, mr->entry);
    const QByteArray amo = entry.mid(mr->off, mr->size);
    for (int k = e - 3; k <= e + 3; ++k) {
        std::vector<const TexRef*> refs;
        for (const TexRef& t : g.textures())
            if (t.arch == mr->arch && t.entry == k) refs.push_back(&t);
        std::printf("  entry %d: %zu textures, sig %s\n", k, refs.size(), k >= 0 && k < (int)g.archives()[mr->arch].entries.size() ? qPrintable(g.archives()[mr->arch].entries[k].sig) : "-");
        if (refs.empty()) continue;
        std::vector<QImage> tex;
        for (const TexRef* t : refs) tex.push_back(g.textureImage(*t).convertToFormat(QImage::Format_RGBA8888));
        AmoMesh mesh;
        QString err;
        if (!buildAmoMeshFromBytes(amo, tex, &mesh, &err)) continue;
        uint32_t mx = 0;
        for (auto& mt : mesh.materials) if (mt.gameTexture != 0xffffffffu) mx = std::max(mx, mt.gameTexture);
        std::printf("     max texture index %u, misses %u\n", mx, mesh.textureMisses);
        RenderView v;
        v.yaw = 0;
        v.pitch = 0;
        renderMesh(mesh.mesh, v, 400, 400).save(QStringLiteral("%1/probe_e%2_t%3.png").arg(dir).arg(e).arg(k));
        v.flipV = true;
        renderMesh(mesh.mesh, v, 400, 400).save(QStringLiteral("%1/probe_e%2_t%3_flip.png").arg(dir).arg(e).arg(k));
    }
}


// DEC-141: OBJ export of real models and write-back onto the same model.
static void objCheck(GameData& g, const QString& root) {
    int tested = 0;
    for (const auto& m : g.models()) {
        if (!m.valid || tested >= 3) continue;
        AmoMesh mesh;
        QString err;
        if (!buildAmoMesh(g, m, &mesh, &err) || mesh.skinnedVertices == 0 || mesh.mesh.textures.empty()) continue; // a textured, skinned character
        ++tested;
        ObjExport ex;
        CHECK(objWrite(mesh, root + QStringLiteral("/obj"), QStringLiteral("m%1").arg(m.entry), &ex, &err));
        CHECK(ex.losses.size() >= 5 && ex.written.size() >= 3);
        QFile f(ex.objPath);
        CHECK(f.open(QIODevice::ReadOnly));
        ObjData od;
        CHECK(objRead(f.readAll(), &od, &err));
        CHECK(od.pos.size() == mesh.mesh.pos.size() && od.faces * 3 == mesh.mesh.tri.size() && od.faceIndicesMatch);
        const QByteArray amo = g.entry(m.arch, m.entry).mid(m.off, m.size);
        // unchanged file: nothing written, bytes identical
        QByteArray same = amo;
        ObjApply ap;
        CHECK(objApplyToAmo(same, mesh, od, &ap, &err));
        CHECK(ap.moved == 0 && same == amo);
        // every vertex raised by 0.5 (skinned ones included): read back raised
        ObjData up = od;
        for (size_t i = 1; i < up.pos.size(); i += 3) up.pos[i] += 0.5f;
        QByteArray moved = amo;
        CHECK(objApplyToAmo(moved, mesh, up, &ap, &err));
        CHECK(ap.moved == mesh.mesh.pos.size() / 3 && moved.size() == amo.size() && moved != amo);
        AmoMesh again;
        CHECK(buildAmoMeshFromBytes(moved, mesh.mesh.textures, &again, &err));
        float worst = 0;
        for (size_t i = 0; i < mesh.mesh.pos.size() && i < again.mesh.pos.size(); ++i)
            worst = std::max(worst, std::fabs(again.mesh.pos[i] - mesh.mesh.pos[i] - (i % 3 == 1 ? 0.5f : 0.0f)));
        std::printf("obj: entry %d, %zu vertices (%u skinned), written back raised by 0.5, worst error %g\n", m.entry, mesh.mesh.pos.size() / 3,
                    mesh.skinnedVertices, static_cast<double>(worst));
        CHECK(again.mesh.pos.size() == mesh.mesh.pos.size() && worst < 1e-3f);
        // another topology: refused
        ObjData fewer = od;
        fewer.pos.resize(fewer.pos.size() - 3);
        QByteArray x = amo;
        CHECK(!objApplyToAmo(x, mesh, fewer, &ap, &err) && x == amo);
    }
    CHECK(tested == 3);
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
    amgCheck(g);
    if (qEnvironmentVariableIsSet("DBZ_AMG_PROBE")) { meshProbe(g); return; }
    meshCheck(g);
    objCheck(g, root);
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
