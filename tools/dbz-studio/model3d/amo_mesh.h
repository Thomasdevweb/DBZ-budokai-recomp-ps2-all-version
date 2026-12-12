// FR : Modèle #AMO du jeu en maillage affichable et exportable (parties #AMG décodées, pose de repos, textures du même paquet) (DEC-141).
// A game model (#AMO) turned into a mesh for the viewer and the exporters
// (DEC-141): every #AMG part decoded by dbz_amg.c, vertices in the bind
// pose (model space), triangles from the strips, each group's texture
// taken from the textures stored with the model (same AFS entry). Keeps,
// per vertex, where it came from (part, index in the part) so that an OBJ
// written by objWrite can be read back onto the same model (obj_io.h).
#pragma once

#include "soft_raster.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <vector>

class GameData;
struct ModelRef;

struct MeshPart {
    uint32_t amgOffset = 0, amgSize = 0; // in the #AMO
    uint32_t firstVertex = 0, vertexCount = 0;
    uint32_t firstTri = 0, triCount = 0;
    uint32_t groups = 0, strips = 0, bones = 0, weights = 0;
    QString name;    // first bone name of the part
    QString error;   // not empty: part not decoded
};

struct MeshMaterial {
    int texture = -1;            // index in Mesh3D::textures
    uint32_t gameTexture = 0;    // group's index in the model's textures
    float diffuse[4] = {1, 1, 1, 1};
    bool hasUv = false, hasNormal = false, hasColor = false;
};

struct AmoMesh {
    Mesh3D mesh;
    std::vector<MeshPart> parts;
    std::vector<MeshMaterial> materials; // one per decoded group, in order
    std::vector<int32_t> triMaterial;    // per triangle
    std::vector<uint32_t> vertexPart, vertexIndex; // origin of each vertex
    std::vector<float> rgba;              // 4 per vertex (vertex colour, 1 without)
    QStringList textureNames;             // for the exporters ("tex000" ...)
    uint32_t textureMisses = 0;           // groups whose texture index is past the textures found
    uint32_t skinnedVertices = 0, weightEntries = 0, bones = 0;
    QString describe() const;             // French
};

// Builds the mesh of model r (entry bytes from g). False if no part decodes.
bool buildAmoMesh(const GameData& g, const ModelRef& r, AmoMesh* out, QString* err);
// Same from raw #AMO bytes and textures given by the caller.
bool buildAmoMeshFromBytes(const QByteArray& amo, const std::vector<QImage>& textures, AmoMesh* out, QString* err);
