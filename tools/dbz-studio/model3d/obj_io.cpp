// FR : Écriture et lecture OBJ, application des sommets sur le modèle #AMO d'origine.
#include "obj_io.h"

extern "C" {
#include "dbz_budokai/assets/dbz_amg.h"
}

#include <QDir>
#include <QFile>
#include <QSaveFile>

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

QByteArray num(float f) { return QByteArray::number(static_cast<double>(f), 'g', 9); }

} // namespace

bool objWrite(const AmoMesh& m, const QString& dir, const QString& base, ObjExport* out, QString* err) {
    *out = ObjExport{};
    QDir().mkpath(dir);
    const size_t nv = m.mesh.pos.size() / 3;
    out->objPath = QDir(dir).filePath(base + QStringLiteral(".obj"));
    out->mtlPath = QDir(dir).filePath(base + QStringLiteral(".mtl"));
    // textures
    std::vector<QString> texFile(m.mesh.textures.size());
    for (size_t t = 0; t < m.mesh.textures.size(); ++t) {
        if (m.mesh.textures[t].isNull()) continue;
        texFile[t] = QStringLiteral("%1_tex%2.png").arg(base).arg(t, 3, 10, QLatin1Char('0'));
        const QString p = QDir(dir).filePath(texFile[t]);
        if (!m.mesh.textures[t].save(p, "PNG")) {
            if (err) *err = QStringLiteral("écriture impossible : %1").arg(p);
            return false;
        }
        out->written << p;
    }
    QByteArray mtl = "# DBZ Studio\n";
    for (size_t i = 0; i < m.materials.size(); ++i) {
        const MeshMaterial& mt = m.materials[i];
        mtl += "newmtl mat" + QByteArray::number(static_cast<qulonglong>(i)) + "\n";
        mtl += "Kd " + num(mt.diffuse[0]) + " " + num(mt.diffuse[1]) + " " + num(mt.diffuse[2]) + "\n";
        if (mt.diffuse[3] < 1.0f) mtl += "d " + num(mt.diffuse[3]) + "\n";
        if (mt.texture >= 0 && !texFile[static_cast<size_t>(mt.texture)].isEmpty()) mtl += "map_Kd " + texFile[static_cast<size_t>(mt.texture)].toUtf8() + "\n";
        mtl += "\n";
    }
    QByteArray obj;
    obj.reserve(static_cast<qsizetype>(nv * 96 + m.mesh.tri.size() * 12));
    obj += "# DBZ Studio: game model (#AMO) in its bind pose\n";
    obj += "# Vertices are in the game's order, one per game vertex. To write the file back onto the model,\n";
    obj += "# keep their number and order (move them, change normals or texture coordinates; no new vertices).\n";
    obj += "mtllib " + QFileInfo(out->mtlPath).fileName().toUtf8() + "\n";
    for (size_t i = 0; i < nv; ++i) obj += "v " + num(m.mesh.pos[3 * i]) + " " + num(m.mesh.pos[3 * i + 1]) + " " + num(m.mesh.pos[3 * i + 2]) + "\n";
    // OBJ texture coordinates go up: t is stored as 1 - t
    for (size_t i = 0; i < nv; ++i) obj += "vt " + num(m.mesh.uv[2 * i]) + " " + num(1.0f - m.mesh.uv[2 * i + 1]) + "\n";
    for (size_t i = 0; i < nv; ++i) obj += "vn " + num(m.mesh.nrm[3 * i]) + " " + num(m.mesh.nrm[3 * i + 1]) + " " + num(m.mesh.nrm[3 * i + 2]) + "\n";
    int curPart = -1, curMat = -1;
    const size_t nt = m.mesh.tri.size() / 3;
    for (size_t t = 0; t < nt; ++t) {
        const int part = m.mesh.triPart[t];
        if (part != curPart) {
            curPart = part;
            const QString name = m.parts[static_cast<size_t>(part)].name;
            obj += "o part" + QByteArray::number(part) + (name.isEmpty() ? QByteArray() : "_" + name.toLatin1().replace(' ', '_')) + "\n";
            curMat = -1;
        }
        if (m.triMaterial[t] != curMat) {
            curMat = m.triMaterial[t];
            obj += "usemtl mat" + QByteArray::number(curMat) + "\n";
        }
        obj += "f";
        for (int k = 0; k < 3; ++k) {
            const QByteArray i = QByteArray::number(m.mesh.tri[3 * t + static_cast<size_t>(k)] + 1);
            obj += " " + i + "/" + i + "/" + i;
        }
        obj += "\n";
    }
    for (const auto& [path, data] : {std::pair<QString, const QByteArray*>{out->objPath, &obj}, {out->mtlPath, &mtl}}) {
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(*data) != data->size() || !f.commit()) {
            if (err) *err = QStringLiteral("écriture impossible : %1").arg(path);
            return false;
        }
        out->written << path;
    }
    out->losses << QStringLiteral("Os et poids d'animation (%1 os, %2 poids) : non gardés par OBJ, le modèle est exporté dans sa pose de repos").arg(m.bones).arg(m.weightEntries);
    out->losses << QStringLiteral("Couleurs des sommets : pas de champ standard en OBJ, non exportées");
    out->losses << QStringLiteral("Registres de dessin GS (transparence, répétition des textures) : non exportés");
    out->losses << QStringLiteral("Bandes de triangles du jeu : écrites en triangles séparés");
    out->losses << QStringLiteral("Animations : non exportées (elles sont dans d'autres fichiers)");
    if (m.textureMisses) out->losses << QStringLiteral("%1 groupe(s) sans leur texture (introuvable avec le modèle)").arg(m.textureMisses);
    return true;
}

bool objRead(const QByteArray& text, ObjData* out, QString* err) {
    *out = ObjData{};
    const char* p = text.constData();
    const char* end = p + text.size();
    while (p < end) {
        const char* eol = static_cast<const char*>(std::memchr(p, '\n', static_cast<size_t>(end - p)));
        if (!eol) eol = end;
        QByteArray line(p, static_cast<qsizetype>(eol - p));
        p = eol + 1;
        line = line.trimmed();
        if (line.startsWith("v ") || line.startsWith("vn ") || line.startsWith("vt ")) {
            const QList<QByteArray> f = line.simplified().split(' ');
            const int need = line.startsWith("vt ") ? 2 : 3;
            if (f.size() < need + 1) {
                if (err) *err = QStringLiteral("ligne incomplète : %1").arg(QString::fromLatin1(line.left(60)));
                return false;
            }
            std::vector<float>& dst = line.startsWith("v ") ? out->pos : line.startsWith("vn ") ? out->nrm : out->uv;
            for (int k = 1; k <= need; ++k) {
                bool ok = false;
                const float v = f[k].toFloat(&ok);
                if (!ok || !std::isfinite(v)) {
                    if (err) *err = QStringLiteral("nombre invalide : %1").arg(QString::fromLatin1(line.left(60)));
                    return false;
                }
                dst.push_back(v);
            }
            if (dst.size() > (1u << 26)) {
                if (err) *err = QStringLiteral("fichier trop grand");
                return false;
            }
        } else if (line.startsWith("f ")) {
            ++out->faces;
            const QList<QByteArray> f = line.simplified().split(' ');
            for (int k = 1; k < f.size(); ++k) {
                const QList<QByteArray> idx = f[k].split('/');
                if (idx.size() != 3 || idx[0] != idx[1] || idx[0] != idx[2]) out->faceIndicesMatch = false;
            }
        }
    }
    return true;
}

bool objApplyToAmo(QByteArray& amo, const AmoMesh& m, const ObjData& obj, ObjApply* out, QString* err) {
    *out = ObjApply{};
    const size_t nv = m.mesh.pos.size() / 3;
    if (obj.pos.size() / 3 != nv) {
        if (err)
            *err = QStringLiteral("l'OBJ a %1 sommets, le modèle %2 : seul un OBJ exporté de ce modèle, avec ses sommets dans le même ordre, peut "
                                  "être réécrit (ajouter des sommets ou des triangles est impossible dans les paquets du jeu)")
                       .arg(obj.pos.size() / 3)
                       .arg(nv);
        return false;
    }
    const bool useN = obj.nrm.size() == obj.pos.size(), useT = obj.uv.size() / 2 == nv;
    if (!useN) out->notes << QStringLiteral("normales absentes ou en nombre différent : normales du jeu gardées");
    if (!useT) out->notes << QStringLiteral("coordonnées de texture absentes ou en nombre différent : celles du jeu gardées");
    if (!obj.faceIndicesMatch) out->notes << QStringLiteral("⚠ faces réindexées par le logiciel 3D : seuls les sommets sont réécrits, les triangles du jeu ne changent pas");
    auto* d = reinterpret_cast<uint8_t*>(amo.data());
    for (size_t p = 0; p < m.parts.size(); ++p) {
        const MeshPart& part = m.parts[p];
        if (!part.error.isEmpty() || !part.vertexCount) continue;
        if (static_cast<qsizetype>(part.amgOffset) + part.amgSize > amo.size()) {
            if (err) *err = QStringLiteral("partie %1 hors du fichier").arg(p);
            return false;
        }
        uint8_t* blk = d + part.amgOffset;
        DbzAmg a{};
        char e[160] = {0};
        if (!dbz_amg_decode(blk, part.amgSize, &a, e, sizeof e) || a.vertex_count != part.vertexCount) {
            if (err) *err = QStringLiteral("partie %1 : %2").arg(p).arg(QString::fromUtf8(e[0] ? e : "ne correspond plus au modèle"));
            dbz_amg_free(&a);
            return false;
        }
        for (uint32_t i = 0; i < a.vertex_count; ++i) {
            const size_t g = part.firstVertex + i;
            const float* np = &obj.pos[3 * g];
            const float* op = &m.mesh.pos[3 * g];
            float uv[2] = {0, 0};
            if (useT) {
                uv[0] = obj.uv[2 * g];
                uv[1] = 1.0f - obj.uv[2 * g + 1];
            }
            const float* nn = useN ? &obj.nrm[3 * g] : nullptr;
            const bool same = std::fabs(np[0] - op[0]) < 1e-5f && std::fabs(np[1] - op[1]) < 1e-5f && std::fabs(np[2] - op[2]) < 1e-5f &&
                              (!useT || (std::fabs(uv[0] - m.mesh.uv[2 * g]) < 1e-6f && std::fabs(uv[1] - m.mesh.uv[2 * g + 1]) < 1e-6f)) &&
                              (!nn || (std::fabs(nn[0] - m.mesh.nrm[3 * g]) < 1e-5f && std::fabs(nn[1] - m.mesh.nrm[3 * g + 1]) < 1e-5f &&
                                       std::fabs(nn[2] - m.mesh.nrm[3 * g + 2]) < 1e-5f));
            if (same) {
                ++out->unchanged;
                continue;
            }
            if (!dbz_amg_set_vertex(blk, part.amgSize, &a, i, np, nn, useT ? uv : nullptr)) {
                if (err) *err = QStringLiteral("partie %1, sommet %2 : écriture refusée").arg(p).arg(i);
                dbz_amg_free(&a);
                return false;
            }
            ++out->moved;
        }
        dbz_amg_free(&a);
    }
    return true;
}
