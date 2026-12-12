// FR : Construction du maillage d'un modèle #AMO (parties #AMG, pose de repos, textures).
#include "amo_mesh.h"

#include "../game_data.h"

extern "C" {
#include "dbz_budokai/assets/dbz_amg.h"
#include "dbz_budokai/assets/dbz_amo.h"
}

#include <algorithm>

QString AmoMesh::describe() const {
    uint32_t okParts = 0;
    for (const auto& p : parts) okParts += p.error.isEmpty();
    QString s = QStringLiteral("%1 partie(s) décodée(s) sur %2, %3 sommets, %4 triangles, %5 matériau(x), %6 texture(s)\n")
                    .arg(okParts)
                    .arg(parts.size())
                    .arg(mesh.pos.size() / 3)
                    .arg(mesh.tri.size() / 3)
                    .arg(materials.size())
                    .arg(mesh.textures.size());
    s += QStringLiteral("Os : %1, sommets animés par des poids : %2 (%3 poids)\n").arg(bones).arg(skinnedVertices).arg(weightEntries);
    s += QStringLiteral("Taille : %1 × %2 × %3")
             .arg(mesh.bmax[0] - mesh.bmin[0], 0, 'g', 4)
             .arg(mesh.bmax[1] - mesh.bmin[1], 0, 'g', 4)
             .arg(mesh.bmax[2] - mesh.bmin[2], 0, 'g', 4);
    if (textureMisses) s += QStringLiteral("\n⚠ %1 groupe(s) désignent une texture absente du paquet du modèle (affichés sans texture)").arg(textureMisses);
    return s;
}

bool buildAmoMeshFromBytes(const QByteArray& bytes, const std::vector<QImage>& textures, AmoMesh* out, QString* err) {
    *out = AmoMesh{};
    const auto* d = reinterpret_cast<const uint8_t*>(bytes.constData());
    const size_t n = static_cast<size_t>(bytes.size());
    DbzAmo amo{};
    if (!dbz_amo_read(d, n, &amo)) {
        if (err) *err = QStringLiteral("structure #AMO illisible");
        return false;
    }
    out->bones = amo.bones;
    out->mesh.textures = textures;
    for (size_t t = 0; t < textures.size(); ++t) out->textureNames << QStringLiteral("tex%1").arg(t, 3, 10, QLatin1Char('0'));
    Mesh3D& m = out->mesh;
    for (uint32_t p = 0; p < amo.parts; ++p) {
        if (!amo.part[p]) continue;
        MeshPart mp;
        mp.amgOffset = amo.part[p];
        mp.amgSize = dbz_amo_part_size(n, &amo, p);
        mp.firstVertex = static_cast<uint32_t>(m.pos.size() / 3);
        mp.firstTri = static_cast<uint32_t>(m.tri.size() / 3);
        DbzAmg a{};
        char e[160] = {0};
        if (mp.amgOffset >= n || !dbz_amg_decode(d + mp.amgOffset, mp.amgSize, &a, e, sizeof e)) {
            mp.error = QString::fromUtf8(e[0] ? e : "bloc hors du fichier");
            out->parts.push_back(mp);
            continue;
        }
        mp.groups = a.group_count;
        mp.strips = a.strip_count;
        mp.bones = a.bone_count;
        mp.weights = a.weight_count;
        if (a.bone_count) mp.name = QString::fromLatin1(a.bones[0].name);
        std::vector<float> pos(static_cast<size_t>(a.vertex_count) * 3), nrm(static_cast<size_t>(a.vertex_count) * 3);
        dbz_amg_bind_pose(&a, pos.data(), nrm.data());
        const uint32_t vbase = mp.firstVertex;
        const int partIndex = static_cast<int>(out->parts.size());
        for (uint32_t i = 0; i < a.vertex_count; ++i) {
            const DbzAmgVertex& v = a.vertices[i];
            m.pos.insert(m.pos.end(), {pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]});
            m.nrm.insert(m.nrm.end(), {nrm[3 * i], nrm[3 * i + 1], nrm[3 * i + 2]});
            m.uv.insert(m.uv.end(), {v.uv[0], v.uv[1]});
            out->rgba.insert(out->rgba.end(), {v.rgba[0], v.rgba[1], v.rgba[2], v.rgba[3]});
            out->vertexPart.push_back(static_cast<uint32_t>(partIndex));
            out->vertexIndex.push_back(i);
            out->skinnedVertices += v.skinned ? 1 : 0;
        }
        out->weightEntries += a.weight_count;
        const int matBase = static_cast<int>(out->materials.size());
        for (uint32_t g = 0; g < a.group_count; ++g) {
            const DbzAmgGroup& gr = a.groups[g];
            MeshMaterial mat;
            mat.gameTexture = gr.texture;
            if (gr.texture != DBZ_AMG_NO_TEXTURE) {
                if (gr.texture < textures.size()) mat.texture = static_cast<int>(gr.texture);
                else ++out->textureMisses;
            }
            std::copy(gr.diffuse, gr.diffuse + 4, mat.diffuse);
            mat.hasUv = gr.flags & DBZ_AMG_HAS_UV;
            mat.hasNormal = gr.flags & DBZ_AMG_HAS_NORMAL;
            mat.hasColor = gr.flags & DBZ_AMG_HAS_COLOR;
            out->materials.push_back(mat);
        }
        for (uint32_t s = 0; s < a.strip_count; ++s) {
            const DbzAmgStrip& st = a.strips[s];
            const int mat = matBase + static_cast<int>(st.group);
            for (uint32_t k = 0; k < dbz_amg_strip_triangles(&st); ++k) {
                uint32_t v[3];
                if (!dbz_amg_strip_triangle(&a, &st, k, v)) continue;
                m.tri.insert(m.tri.end(), {vbase + v[0], vbase + v[1], vbase + v[2]});
                m.triTex.push_back(out->materials[static_cast<size_t>(mat)].texture);
                m.triPart.push_back(partIndex);
                out->triMaterial.push_back(mat);
            }
        }
        mp.vertexCount = a.vertex_count;
        mp.triCount = static_cast<uint32_t>(m.tri.size() / 3) - mp.firstTri;
        out->parts.push_back(mp);
        dbz_amg_free(&a);
    }
    m.computeBounds();
    if (m.tri.empty()) {
        if (err) *err = out->parts.empty() ? QStringLiteral("aucune partie #AMG") : QStringLiteral("aucune partie décodée : %1").arg(out->parts.front().error);
        return false;
    }
    return true;
}

bool buildAmoMesh(const GameData& g, const ModelRef& r, AmoMesh* out, QString* err) {
    const QByteArray entry = g.entry(r.arch, r.entry);
    if (entry.size() < static_cast<qsizetype>(r.off) + static_cast<qsizetype>(r.size)) {
        if (err) *err = QStringLiteral("entrée illisible");
        return false;
    }
    // textures of the model (DEC-141, checked by rendering real models):
    // in a bundle, the first #AMT after the model in the bundle; otherwise
    // the #AMT of the same entry, else the next entry's (characters: #AMO
    // then #AMT in the following entry)
    std::vector<const TexRef*> refs;
    auto collect = [&](int which, quint32 onlyOff, bool anyOff) {
        for (const TexRef& t : g.textures())
            if (t.arch == r.arch && t.entry == which && (anyOff || t.arcOff == onlyOff)) refs.push_back(&t);
    };
    if (r.bundleFile >= 0) {
        quint32 next = 0xffffffffu;
        for (const TexRef& t : g.textures())
            if (t.arch == r.arch && t.entry == r.entry && t.arcOff >= r.off + r.size && t.arcOff < next) next = t.arcOff;
        if (next != 0xffffffffu) collect(r.entry, next, false);
    } else {
        collect(r.entry, 0, true);
        if (refs.empty()) collect(r.entry + 1, 0, true);
    }
    std::stable_sort(refs.begin(), refs.end(), [](const TexRef* a, const TexRef* b) { return a->arcOff != b->arcOff ? a->arcOff < b->arcOff : a->index < b->index; });
    std::vector<QImage> tex;
    for (const TexRef* t : refs) tex.push_back(g.textureImage(*t).convertToFormat(QImage::Format_RGBA8888));
    return buildAmoMeshFromBytes(entry.mid(static_cast<qsizetype>(r.off), static_cast<qsizetype>(r.size)), tex, out, err);
}
