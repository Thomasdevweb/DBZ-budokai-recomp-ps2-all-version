// FR : Rendu logiciel des modèles 3D du studio (tampon de profondeur, textures avec correction de perspective, fil de fer, normales) (DEC-141).
// Software renderer for the studio's 3D viewer (DEC-141): the studio's Qt is
// built without OpenGL on some systems, so models are drawn on the CPU into
// a QImage: depth buffer, perspective-correct texturing (nearest, as the
// game's textures are drawn), simple lighting from the normals, wireframe
// and normal overlays. Meant for previews (a few hundred thousand triangles
// per frame), not for the game.
#pragma once

#include <QImage>
#include <QString>

#include <cstdint>
#include <vector>

struct Mesh3D {
    std::vector<float> pos;          // 3 per vertex
    std::vector<float> nrm;          // 3 per vertex (zero: none)
    std::vector<float> uv;           // 2 per vertex
    std::vector<uint32_t> tri;       // 3 per triangle
    std::vector<int32_t> triTex;     // per triangle: index in textures, -1 none
    std::vector<int32_t> triPart;    // per triangle: part (for hiding / highlighting)
    std::vector<QImage> textures;    // RGBA8888
    float bmin[3] = {0, 0, 0}, bmax[3] = {0, 0, 0};
    void computeBounds();
};

struct RenderView {
    float yaw = 0.6f, pitch = 0.25f;  // radians
    float distance = 0;               // 0: framed from the bounds
    float pan[3] = {0, 0, 0};         // added to the bounds' centre
    float fovY = 0.8f;                // radians
    bool textured = true;
    bool lighting = true;
    bool wireframe = false;
    bool normals = false;
    bool flipV = false;               // texture t axis
    int highlightPart = -1;           // drawn tinted
    std::vector<uint8_t> hiddenParts; // 1 = hidden (index = part)
    uint32_t background = 0xff16181d; // ARGB
};

struct RenderStats {
    uint32_t drawn = 0, culled = 0;
};

// Draws mesh into a w x h image.
QImage renderMesh(const Mesh3D& mesh, const RenderView& view, int w, int h, RenderStats* stats = nullptr);
