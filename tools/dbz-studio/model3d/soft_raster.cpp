// FR : Rendu logiciel (tampon de profondeur, textures, éclairage simple, fil de fer, normales).
#include "soft_raster.h"

#include <algorithm>
#include <cmath>

void Mesh3D::computeBounds() {
    if (pos.size() < 3) {
        for (int k = 0; k < 3; ++k) bmin[k] = bmax[k] = 0;
        return;
    }
    for (int k = 0; k < 3; ++k) bmin[k] = bmax[k] = pos[static_cast<size_t>(k)];
    for (size_t i = 0; i + 2 < pos.size(); i += 3)
        for (int k = 0; k < 3; ++k) {
            bmin[k] = std::min(bmin[k], pos[i + static_cast<size_t>(k)]);
            bmax[k] = std::max(bmax[k], pos[i + static_cast<size_t>(k)]);
        }
}

namespace {

struct V3 {
    float x, y, z;
};
V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 norm(V3 a) {
    const float l = std::sqrt(dot(a, a));
    return l > 0 ? V3{a.x / l, a.y / l, a.z / l} : V3{0, 0, 0};
}

struct Camera {
    V3 eye, right, up, fwd;
    float f, cx, cy, near;
};

struct Proj {
    float x, y, iz; // screen position, 1 / depth
    bool ok;
};

Proj project(const Camera& c, V3 p) {
    const V3 d = sub(p, c.eye);
    const float z = dot(d, c.fwd);
    if (z <= c.near) return {0, 0, 0, false};
    const float iz = 1.0f / z;
    return {c.cx + dot(d, c.right) * iz * c.f, c.cy - dot(d, c.up) * iz * c.f, iz, true};
}

uint32_t shade(uint32_t argb, float k) {
    const auto ch = [k](uint32_t v) { return static_cast<uint32_t>(std::min(255.0f, static_cast<float>(v) * k)); };
    return 0xff000000u | ch((argb >> 16) & 255) << 16 | ch((argb >> 8) & 255) << 8 | ch(argb & 255);
}

void line(QImage& img, std::vector<float>& depth, float x0, float y0, float z0, float x1, float y1, float z1, uint32_t color, bool test) {
    const int w = img.width(), h = img.height();
    const float dx = x1 - x0, dy = y1 - y0;
    const int n = static_cast<int>(std::max(std::fabs(dx), std::fabs(dy))) + 1;
    if (n > 4 * (w + h)) return;
    auto* px = reinterpret_cast<uint32_t*>(img.bits());
    const qsizetype stride = img.bytesPerLine() / 4;
    for (int i = 0; i <= n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n);
        const int x = static_cast<int>(x0 + dx * t), y = static_cast<int>(y0 + dy * t);
        if (x < 0 || y < 0 || x >= w || y >= h) continue;
        const float z = z0 + (z1 - z0) * t;
        float& d = depth[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        if (test && z < d * 0.998f) continue;
        px[y * stride + x] = color;
    }
}

} // namespace

QImage renderMesh(const Mesh3D& m, const RenderView& v, int w, int h, RenderStats* stats) {
    QImage img(std::max(1, w), std::max(1, h), QImage::Format_ARGB32);
    img.fill(v.background);
    w = img.width();
    h = img.height();
    std::vector<float> depth(static_cast<size_t>(w) * static_cast<size_t>(h), 0.0f);
    if (m.tri.empty() || m.pos.empty()) return img;
    const V3 c0{(m.bmin[0] + m.bmax[0]) / 2 + v.pan[0], (m.bmin[1] + m.bmax[1]) / 2 + v.pan[1], (m.bmin[2] + m.bmax[2]) / 2 + v.pan[2]};
    const float radius = std::max(1e-3f, std::sqrt(dot(sub({m.bmax[0], m.bmax[1], m.bmax[2]}, {m.bmin[0], m.bmin[1], m.bmin[2]}),
                                                        sub({m.bmax[0], m.bmax[1], m.bmax[2]}, {m.bmin[0], m.bmin[1], m.bmin[2]}))) /
                                                2);
    const float dist = v.distance > 0 ? v.distance : radius / std::sin(v.fovY / 2) * 1.05f;
    Camera cam;
    cam.eye = {c0.x + dist * std::cos(v.pitch) * std::sin(v.yaw), c0.y + dist * std::sin(v.pitch), c0.z + dist * std::cos(v.pitch) * std::cos(v.yaw)};
    cam.fwd = norm(sub(c0, cam.eye));
    cam.right = norm(cross(cam.fwd, {0, 1, 0}));
    if (dot(cam.right, cam.right) == 0) cam.right = {1, 0, 0};
    cam.up = cross(cam.right, cam.fwd);
    cam.f = (static_cast<float>(h) / 2) / std::tan(v.fovY / 2);
    cam.cx = static_cast<float>(w) / 2;
    cam.cy = static_cast<float>(h) / 2;
    cam.near = std::max(1e-4f, dist * 1e-3f);
    const V3 light = norm({cam.fwd.x - cam.up.x * 0.4f + cam.right.x * 0.3f, cam.fwd.y - cam.up.y * 0.4f + cam.right.y * 0.3f,
                           cam.fwd.z - cam.up.z * 0.4f + cam.right.z * 0.3f});

    const size_t nv = m.pos.size() / 3;
    std::vector<Proj> pr(nv);
    std::vector<float> lit(nv, 1.0f);
    const bool haveN = m.nrm.size() == m.pos.size();
    for (size_t i = 0; i < nv; ++i) {
        pr[i] = project(cam, {m.pos[3 * i], m.pos[3 * i + 1], m.pos[3 * i + 2]});
        if (haveN && v.lighting) {
            const V3 n{m.nrm[3 * i], m.nrm[3 * i + 1], m.nrm[3 * i + 2]};
            lit[i] = dot(n, n) > 0 ? 0.35f + 0.75f * std::fabs(dot(n, light)) : -1.0f; // -1: use the face normal
        }
    }
    auto* px = reinterpret_cast<uint32_t*>(img.bits());
    const qsizetype stride = img.bytesPerLine() / 4;
    RenderStats st;
    const size_t nt = m.tri.size() / 3;
    for (size_t t = 0; t < nt; ++t) {
        const int part = t < m.triPart.size() ? m.triPart[t] : 0;
        if (part >= 0 && static_cast<size_t>(part) < v.hiddenParts.size() && v.hiddenParts[static_cast<size_t>(part)]) continue;
        const uint32_t i0 = m.tri[3 * t], i1 = m.tri[3 * t + 1], i2 = m.tri[3 * t + 2];
        if (i0 >= nv || i1 >= nv || i2 >= nv) continue;
        const Proj a = pr[i0], b = pr[i1], c = pr[i2];
        if (!a.ok || !b.ok || !c.ok) {
            ++st.culled;
            continue;
        }
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::fabs(area) < 1e-6f) continue;
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
        const int x1 = std::min(w - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
        const int y1 = std::min(h - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
        if (x0 > x1 || y0 > y1) {
            ++st.culled;
            continue;
        }
        ++st.drawn;
        // lighting per vertex, the face normal where a vertex has none
        float l0 = lit[i0], l1 = lit[i1], l2 = lit[i2];
        if (l0 < 0 || l1 < 0 || l2 < 0 || !haveN) {
            const V3 pa{m.pos[3 * i0], m.pos[3 * i0 + 1], m.pos[3 * i0 + 2]}, pb{m.pos[3 * i1], m.pos[3 * i1 + 1], m.pos[3 * i1 + 2]},
                pc{m.pos[3 * i2], m.pos[3 * i2 + 1], m.pos[3 * i2 + 2]};
            const float lf = v.lighting ? 0.35f + 0.75f * std::fabs(dot(norm(cross(sub(pb, pa), sub(pc, pa))), light)) : 1.0f;
            if (l0 < 0 || !haveN) l0 = lf;
            if (l1 < 0 || !haveN) l1 = lf;
            if (l2 < 0 || !haveN) l2 = lf;
        }
        const int ti = t < m.triTex.size() ? m.triTex[t] : -1;
        const QImage* tex = (v.textured && ti >= 0 && static_cast<size_t>(ti) < m.textures.size() && !m.textures[static_cast<size_t>(ti)].isNull())
                                ? &m.textures[static_cast<size_t>(ti)]
                                : nullptr;
        const bool hasUv = m.uv.size() / 2 == nv;
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0, u2 = 0, v2 = 0;
        if (tex && hasUv) {
            u0 = m.uv[2 * i0] * a.iz;
            v0 = m.uv[2 * i0 + 1] * a.iz;
            u1 = m.uv[2 * i1] * b.iz;
            v1 = m.uv[2 * i1 + 1] * b.iz;
            u2 = m.uv[2 * i2] * c.iz;
            v2 = m.uv[2 * i2 + 1] * c.iz;
        }
        const uint32_t base = part == v.highlightPart ? 0xffffb060u : 0xffb8c0cc;
        const float inv = 1.0f / area;
        for (int y = y0; y <= y1; ++y) {
            const float py = static_cast<float>(y) + 0.5f;
            for (int x = x0; x <= x1; ++x) {
                const float pxf = static_cast<float>(x) + 0.5f;
                float wa = ((b.x - pxf) * (c.y - py) - (b.y - py) * (c.x - pxf)) * inv;
                float wb = ((c.x - pxf) * (a.y - py) - (c.y - py) * (a.x - pxf)) * inv;
                float wc = 1.0f - wa - wb;
                if (wa < 0 || wb < 0 || wc < 0) continue;
                const float iz = wa * a.iz + wb * b.iz + wc * c.iz;
                float& d = depth[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
                if (iz <= d) continue;
                uint32_t col = base;
                if (tex && hasUv) {
                    float s = (wa * u0 + wb * u1 + wc * u2) / iz, q = (wa * v0 + wb * v1 + wc * v2) / iz;
                    if (v.flipV) q = 1.0f - q;
                    const int tw = tex->width(), th = tex->height();
                    int sx = static_cast<int>(std::floor(s * static_cast<float>(tw))) % tw, sy = static_cast<int>(std::floor(q * static_cast<float>(th))) % th;
                    if (sx < 0) sx += tw;
                    if (sy < 0) sy += th;
                    const uchar* tp = tex->constScanLine(sy) + 4 * sx; // RGBA8888
                    if (tp[3] < 64) continue;                           // alpha test (cut-out hair, eyes)
                    col = 0xff000000u | static_cast<uint32_t>(tp[0]) << 16 | static_cast<uint32_t>(tp[1]) << 8 | tp[2];
                    if (part == v.highlightPart) col = (col >> 1 & 0x7f7f7f) + 0xff804000u;
                }
                d = iz;
                px[y * stride + x] = v.lighting ? shade(col, wa * l0 + wb * l1 + wc * l2) : col;
            }
        }
    }
    if (v.wireframe) {
        for (size_t t = 0; t < nt; ++t) {
            const int part = t < m.triPart.size() ? m.triPart[t] : 0;
            if (part >= 0 && static_cast<size_t>(part) < v.hiddenParts.size() && v.hiddenParts[static_cast<size_t>(part)]) continue;
            const uint32_t id[3] = {m.tri[3 * t], m.tri[3 * t + 1], m.tri[3 * t + 2]};
            if (id[0] >= nv || id[1] >= nv || id[2] >= nv) continue;
            for (int e = 0; e < 3; ++e) {
                const Proj p = pr[id[e]], q = pr[id[(e + 1) % 3]];
                if (p.ok && q.ok) line(img, depth, p.x, p.y, p.iz, q.x, q.y, q.iz, 0xff3ea0ff, true);
            }
        }
    }
    if (v.normals && haveN) {
        const float len = radius * 0.03f;
        const size_t step = std::max<size_t>(1, nv / 20000);
        for (size_t i = 0; i < nv; i += step) {
            const V3 n{m.nrm[3 * i], m.nrm[3 * i + 1], m.nrm[3 * i + 2]};
            if (dot(n, n) == 0 || !pr[i].ok) continue;
            const Proj q = project(cam, {m.pos[3 * i] + n.x * len, m.pos[3 * i + 1] + n.y * len, m.pos[3 * i + 2] + n.z * len});
            if (q.ok) line(img, depth, pr[i].x, pr[i].y, pr[i].iz, q.x, q.y, q.iz, 0xff40e0c0, false);
        }
    }
    if (stats) *stats = st;
    return img;
}
