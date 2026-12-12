// FR : Export OBJ (+ MTL, textures PNG, rapport des pertes) et réimport des sommets d'un OBJ sur le même modèle #AMO (DEC-141).
// OBJ conversion of the game's models (DEC-141).
//
// Export: the model's bind pose as an OBJ with its MTL and textures (PNG),
// one object per #AMG part and one material per group; every vertex is
// written once, in the game's order, so that the file can be read back.
// What OBJ cannot hold is listed (bones and skinning weights, vertex
// colours, GS drawing registers, triangle strips, animations).
//
// Import: OBJ -> #AMO only onto the model it was exported from: the vertex
// count must be the same and the order kept (moving, scaling or reshaping
// vertices, changing normals and texture coordinates). New vertices, new
// triangles or another topology cannot be written into the game's packets
// (their VU1 batches have fixed sizes): such files are refused with the
// reason. The #AMO keeps its size; each vertex's weight-list entries are
// rewritten so that the bones still place it where the OBJ says
// (dbz_amg_set_vertex).
#pragma once

#include "amo_mesh.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <vector>

struct ObjExport {
    QString objPath, mtlPath;
    QStringList written;  // every file written
    QStringList losses;   // French, what the OBJ does not keep
};
// Writes <dir>/<base>.obj, .mtl and <base>_texNNN.png. False and err on failure.
bool objWrite(const AmoMesh& m, const QString& dir, const QString& base, ObjExport* out, QString* err);

struct ObjData {
    std::vector<float> pos, nrm, uv; // per "v" / "vn" / "vt" line, in file order
    size_t faces = 0;
    bool faceIndicesMatch = true;    // every face uses v == vt == vn indices (as written by objWrite)
};
bool objRead(const QByteArray& text, ObjData* out, QString* err);

struct ObjApply {
    uint32_t moved = 0, unchanged = 0;
    QStringList notes;
};
// Writes the OBJ's vertices into amo (bytes of the model m was built from).
// Refused (false, err) if the OBJ does not have m's vertex order.
bool objApplyToAmo(QByteArray& amo, const AmoMesh& m, const ObjData& obj, ObjApply* out, QString* err);
