// FR : Cœur du rendu GPU des primitives du GS, sans API graphique ; images gardées sur le GPU et relues seulement si besoin (DEC-086).
// See ps2_gpu.h. The core of the GPU renderer, without any graphics API
// (DEC-079): what to draw, where, with which textures; the backend
// (ps2_gpu_dev.hpp) holds the images and runs the shader. Register field
// positions: GS User's Manual.
#include "platform/ps2_hwconfig.h"
#include "graphics/ps2_gpu.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <memory>
#include <cstdint>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#endif

#include "graphics/ps2_gpu_dev.hpp"
#include "graphics/ps2_texcache.hpp"
#include "graphics/ps2_texpack.h"
#include "graphics/ps2_upscale.h"

using namespace ps2gpu;

namespace {

constexpr uint32_t kHdTex = 0x80000000u;

struct Rect {
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1; // inclusive
    bool empty() const { return x1 < x0 || y1 < y0; }
    bool overlaps(const Rect& o) const { return !(o.x0 > x1 || o.x1 < x0 || o.y0 > y1 || o.y1 < y0); }
    bool contains(const Rect& o) const { return !empty() && o.x0 >= x0 && o.x1 <= x1 && o.y0 >= y0 && o.y1 <= y1; }
    void add(const Rect& o) {
        if (o.empty()) return; // (DEC-160: an empty rectangle used to stretch it to the origin)
        if (empty()) { *this = o; return; }
        x0 = std::min(x0, o.x0); y0 = std::min(y0, o.y0); x1 = std::max(x1, o.x1); y1 = std::max(y1, o.y1);
    }
    uint32_t w() const { return static_cast<uint32_t>(x1 - x0 + 1); }
    uint32_t h() const { return static_cast<uint32_t>(y1 - y0 + 1); }
};

uint32_t field(uint64_t v, unsigned lo, unsigned n) { return static_cast<uint32_t>((v >> lo) & ((uint64_t{1} << n) - 1)); }

// Internal resolution (DEC-064): a frame or Z buffer drawn again sx x sy
// times larger. Local memory stays the reference: `mirror` holds, page by
// page (64 x 32 pixels, 2048 words), the local memory the image stands for.
// A page whose local memory no longer equals its mirror was written by
// something else (transfer, a draw without the larger image): it is enlarged
// again from local memory before use.
// Native resolution: n image pixels per d GS pixels on one axis (n >= d).
// Image pixel i samples at GS i * d / n; GS x starts at image pixel
// up(x) = ceil(x * n / d). d = 1: the integer scales of DEC-064, unchanged.
// FR : rapport pixels de l'image / pixels de la console, par axe.
struct Scale {
    uint32_t n = 1, d = 1;
    uint32_t up(uint32_t x) const { return static_cast<uint32_t>((uint64_t{x} * n + d - 1u) / d); }
    float f() const { return static_cast<float>(n) / static_cast<float>(d); }
    bool one() const { return n == d; }
    bool operator==(const Scale& o) const { return n == o.n && d == o.d; }
    bool operator!=(const Scale& o) const { return !(*this == o); }
};
Scale make_scale(uint32_t n, uint32_t d) {
    if (!d || n < d) return Scale{};
    uint32_t a = n, b = d;
    while (b) { uint32_t t = a % b; a = b; b = t; }
    return Scale{n / a, d / a};
}

constexpr uint32_t kHdLines = 512;  // GS lines held (16 page rows)
constexpr size_t kHdMax = 8;        // images kept (least recently used dropped)
struct HdTarget {
    uint32_t bp = 0, bw = 0;  // FBP / ZBP (2048-word pages), FBW
    bool z = false;           // Z buffer (PSMZ32 page layout), else frame (PSMCT32)
    bool display = false;     // shown by the PCRTC: drawn at the larger size
    uint32_t shown_rows = 0;  // page rows read by the last picture (DEC-069: the larger texture source)
    bool copy = false;        // DEC-160: holds a local copy of a shown buffer (the larger texture source)
    uint32_t copy_rows = 0;   // page rows from the buffer's start it may be read over
    // DEC-198: a frame buffer that is not shown but drawn over the whole shown
    // one as a texture (Budokai 2 and 3 draw every picture there): drawn at the
    // larger size like a shown buffer, and read there like a larger copy.
    // FR : image dessinee dans un tampon cache puis recopiee a l'ecran.
    bool scene = false;
    uint64_t scene_at = 0;    // picture it was last read at
    bool drawn_large() const { return display || scene; }
    bool read_apart() const { return (copy || scene) && !display; } // a texture source of its own image
    Scale sx, sy;
    uint32_t w1 = 0, h1 = 0;  // size in GS pixels
    Image* img = nullptr;
    std::vector<uint32_t> mirror;
    std::vector<uint8_t> valid;
    std::vector<uint64_t> seen; // DEC-179: written[] of each page when it last equalled mirror (0: not known)
    uint64_t used = 0;
    uint32_t cols() const { return bw; }
    uint32_t rows() const { return h1 / 32u; }
};

// DEC-086: a frame or Z buffer kept on the GPU between flushes. `valid`: the
// image holds the buffer's contents there (bounding box); `dirty` (inside
// valid): drawn since local memory last received it, so local memory is
// out of date there until resolve() copies it back. Local memory is read
// only when something needs it (display, textures, transfers, CLUT loads),
// instead of after every flush.
// FR : un tampon d'image ou de profondeur gardé sur la carte graphique entre
// deux lots de dessins ; il n'est recopié dans la mémoire locale du GS que
// lorsque quelque chose la lit (affichage, texture, transfert, CLUT).
// DEC-159: `behind` (inside valid): drawn only into the larger image of the
// shown buffer; this image and local memory get it from there (reduced) when
// something needs them (resolve).
struct Target {
    uint32_t bp = 0, bw = 0; // FBP / ZBP (2048-word pages) and width (64 pixels)
    bool z = false;
    Image* img = nullptr;
    Rect valid, dirty, behind;
    Rect caught; // DEC-160: behind brought to img on the GPU, local memory still out of date
    // DEC-160: blocks a host transfer wrote, one bit per block of each page
    // (row * bw + col): local memory holds them, img not (regain); resolve
    // leaves them as they are
    std::vector<uint32_t> gone;
    bool any_gone = false;
    // DEC-160: blocks (local memory block address) a host transfer wrote in
    // part while img held what local memory lacks: the bits it wrote, word by
    // word. A read back keeps those bits of local memory (the block is then gone)
    std::unordered_map<uint32_t, std::array<uint32_t, 64>> partial;
    Rect pending() const { Rect r = dirty; r.add(behind); r.add(caught); return r; } // local memory out of date there
    uint64_t used = 0;
};
constexpr size_t kTargetsMax = 6; // 16 MiB each
// DEC-123: the exact outline of a triangle (3 corners) or sprite (4), in
// 1/16 GS pixels as the device receives it, for the layers without the
// interlock; each edge's line kept as a x + b y + c (inside: > 0 after
// orienting by the outline's area). FR : contour exact d'un triangle ou
// d'un sprite, avec l'equation de chaque bord.
struct Shape {
    uint32_t n = 0; // 0: none (the box alone decides)
    int32_t x[4] = {}, y[4] = {};
    int64_t a[4] = {}, b[4] = {}, c[4] = {};
};
// corners set: the edges' equations, or n = 0 for a flat outline (no
// conclusion then: the box decides)
void shape_finish(Shape& s) {
    int64_t area = 0;
    for (uint32_t i = 0; i < s.n; ++i) {
        const uint32_t j = (i + 1u) % s.n;
        area += static_cast<int64_t>(s.x[i]) * s.y[j] - static_cast<int64_t>(s.x[j]) * s.y[i];
    }
    if (area == 0) { s.n = 0; return; }
    const int64_t o = area > 0 ? 1 : -1;
    for (uint32_t i = 0; i < s.n; ++i) {
        const uint32_t j = (i + 1u) % s.n;
        // side(q) = (xj - xi)(qy - yi) - (yj - yi)(qx - xi), times o: > 0 inside
        s.a[i] = -o * (static_cast<int64_t>(s.y[j]) - s.y[i]);
        s.b[i] = o * (static_cast<int64_t>(s.x[j]) - s.x[i]);
        s.c[i] = -(s.a[i] * s.x[i] + s.b[i] * s.y[i]);
    }
}
// DEC-123: two convex outlines whose interiors do not meet (one of their
// edges' lines has one outline on each side, touching allowed) share no
// sample: the device's top-left rule gives a sample on a common border to
// at most one of them (it acts as an infinitely small shift of the sample,
// which then lies in at most one interior). Exact integer arithmetic: the
// corners are the 12.4 values the device rasterises.
// FR : deux contours dont les interieurs ne se coupent pas ne partagent
// aucun echantillon (regle haut-gauche du GPU).
bool separated_by(const Shape& a, const Shape& b) {
    for (uint32_t i = 0; i < a.n; ++i) {
        uint32_t k = 0;
        while (k < b.n && a.a[i] * b.x[k] + a.b[i] * b.y[k] + a.c[i] <= 0) ++k;
        if (k == b.n) return true; // b entirely on the outer side of this edge
    }
    return false;
}
bool shapes_disjoint(const Shape& a, const Shape& b) { return separated_by(a, b) || separated_by(b, a); }

// DEC-126: tiles of the compute pass, 16 x 16 GS pixels (one workgroup each)
constexpr int kTileShift = 4;
constexpr int kTileGrid = 2048 >> kTileShift;
constexpr int kLayerShift = 4;                       // DEC-112, DEC-124: tiles of 16 x 16 GS pixels
constexpr int kLayerTiles = 2048 >> kLayerShift;     // per axis (GS coordinates < 2048)

} // namespace

struct Ps2Gpu {
    Dev* dev = nullptr;
    Ps2GpuApi api = PS2_GPU_VULKAN;
    // ordered pixel interlock: all pending primitives in one draw, ordered
    // per pixel by the device (DEC-042)
    bool interlock = false;
    // DEC-185: what the last triangle's drawing state gave, kept for the next
    // ones of the same state (Ps2GsPrim.state) in the same batch: the common
    // part of their record, and the texture surely not among the blocks drawn
    struct SameState {
        uint64_t state = 0; // 0: nothing kept
        uint64_t clut_loads = 0;
        PrimRec rec;
        bool nat = false; // DEC-146: native but for the Z values
    } same;
    bool same_on = true; // PS2_GPU_SAME_STATE=0: each triangle on its own (comparisons)
    size_t batch_prims = 0; // DEC-125: pending primitives sent to the GPU in parts of this many (0: whole lists)
    // DEC-126: without the interlock, at the GS resolution, the pending
    // triangles are listed per 16 x 16 tile and drawn by the compute pass
    // (each pixel walks its tile's list in order) instead of layers.
    // FR : sans interlock, triangles ranges par tuile, dessines en compute.
    bool tiles_mode = false;   // allowed (PS2_GPU_TILES=1 and the device has the pass)
    bool batch_tiled = false;  // the pending primitives are in tile lists
    // DEC-146: the pending primitives are all drawn by the native pass
    // (opaque, GEQUAL on Z24: native_ok) or all by the layered draw
    bool native_ok = false;     // the device offers it
    bool batch_native = false;
    // DEC-154: the larger image's blended primitives by the device's own
    // blending (Dev::draw_blend): mode of each pending primitive, -1 if not
    bool blend_factor = true;   // ISSUE-150: with a factor of Cd too
    bool blend_ok = false;      // the device offers it (and PS2_HD_BLEND is not 0)
    std::vector<int8_t> prim_hdmode;
    uint32_t hdmode_count = 0;  // pending primitives with a mode
    std::vector<std::vector<uint32_t>> tile_tris; // kTileGrid^2 lists of triangle indices
    std::vector<uint32_t> tiles_touched;
    std::vector<uint32_t> tile_heads; // scratch of the flush: x0, y0, first, count per tile
    std::vector<uint32_t> tile_list;
    // DEC-199: panels over the picture being captured
    struct PanelRect { const uint32_t* px = nullptr; uint32_t stride = 0, r[4] = {}; size_t at = 0; };
    PanelRect panel[PS2_GS_OVERLAYS];
    size_t panels = 0;
    Image* panel_save = nullptr; // what was under them (only while there is one)
    uint32_t panel_w = 0, panel_h = 0;
    bool scene_on = true;     // DEC-198 (PS2_GPU_SCENE=0: off, comparisons)
    bool hd_textures = false; // Ps2GpuOptions.hd_textures (DEC-069, off since DEC-084)
    bool lazy_lo = false;     // DEC-159: shown buffers drawn only at the larger size
    uint64_t hd_only_flushes = 0, lo_catch_ups = 0; // DEC-159 statistics
    bool pick_pass = true;    // DEC-173: catch_up_gpu in one pass (off: by copies)
    bool gpu_copies = true;                         // DEC-160: local copies on the GPU (PS2_GPU_COPY=0: off)
    struct { uint32_t bp = 0, bw = 0, rows = 0; Scale sx, sy; bool on = false; } promote; // DEC-198: scene buffer found by this flush
    uint64_t scenes = 0;      // DEC-198: buffers found so far
    uint64_t gpu_copy_count = 0, hd_copies = 0, host_pages = 0, gone_regained = 0, partial_blocks = 0;
    // DEC-160: buffers whose blocks textures read go into the GPU copy of
    // local memory on the GPU (Dev::image_to_vram) at this flush
    struct VramJob { Image* img; size_t first, n; };
    std::vector<Dev::VramPage> vram_pages;
    std::vector<uint32_t> vram_masks; // blocks written in part: their word masks (64 words each)
    std::vector<VramJob> vram_jobs;
    uint64_t vram_blocks = 0;
    bool gpu_vram = true; // PS2_GPU_VRAM=0: read back instead
    std::vector<uint32_t> gone_list;
    std::vector<float> uv_bounds; // DEC-160: texel bounds of each pending primitive (scratch)
    std::vector<uint32_t> mask_vram; // DEC-160: bits a host transfer writes (scratch, local memory layout)
    Image* pick = nullptr;                          // DEC-159: work image of resolve
    uint32_t pick_w = 0, pick_h = 0;
    std::vector<Dev::CopyRect> pick_rects;

    Image* zb = nullptr; // Z image of flushes without Z test (contents unused)
    std::vector<std::unique_ptr<Target>> targets; // DEC-086
    uint64_t target_tick = 0;
    uint64_t stats_resolves = 0;

    Ps2Gs* gs = nullptr;
    // pending work, all for one target (frame + Z buffer)
    std::vector<Vertex> verts;
    std::vector<PrimRec> prims;
    std::vector<Group> groups;
    // DEC-112, without the interlock: each primitive goes to the first
    // layer after every earlier pending primitive its box overlaps; one draw
    // per layer, in layer order. Two primitives of one layer never share a
    // pixel, and of two that do, the earlier is in a lower layer: the same
    // picture as one draw per run of non-overlapping primitives (DEC-042),
    // with far fewer draws. Boxes kept in tiles of kLayerTile pixels.
    // FR : sans l'interlock, chaque primitive va dans la première couche
    // après toutes celles qu'elle recouvre ; un dessin par couche.
    // DEC-134: each tile's entries in two arrays, in layer order: the boxes
    // packed (what the scan reads: 8 bytes an entry instead of 24) and their
    // layer and outline
    struct LayerBox { int16_t v[4]; }; // x0, y0, -x1, -y1 (GS pixels, < 2048)
    struct LayerRef { uint32_t layer; uint32_t shape; }; // shape: index in layer_shapes, or ~0u (DEC-123)
    struct LayerTile { std::vector<LayerBox> box; std::vector<LayerRef> ref; };
    std::vector<Shape> layer_shapes;                   // DEC-123: outlines of the pending primitives
    std::vector<uint32_t> shape_seen;                  // DEC-124: last query that found this outline apart
    std::vector<uint32_t> prim_layer;                  // layer of each pending primitive
    // DEC-171: programs per kind of primitive: the kinds of this flush (0: any), of each primitive
    bool variants = false;
    std::vector<uint8_t> prim_inside;  // drawn whole inside its scissor
    std::vector<uint64_t> kinds;
    std::vector<uint32_t> prim_kind;
    // DEC-172: the larger image by the device's depth test and blending:
    // the pending primitives it cannot draw, and the boxes for their layers
    // (computed only when the flush cannot go that way)
    bool hw_on = false;
    uint32_t hw_no = 0;
    std::vector<uint8_t> prim_hw; // 1: the device can
    struct Segment { uint32_t first, count; bool slow, z; }; // groups drawn alike (order_runs)
    std::vector<Segment> segs;
    std::vector<Rect> prim_obox;
    uint32_t layers = 0;
    LayerTile layer_tiles[kLayerTiles * kLayerTiles];
    std::vector<uint32_t> tiles_used;
    std::vector<Vertex> verts_layered;                 // scratch of the flush
    std::vector<uint32_t> layer_start;
    Rect area;                     // union of all boxes
    bool uses_z = false;
    bool writes_z = false; // DEC-189: one pending primitive at least has ZMSK = 0
    bool uses_tex = false;
    uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    // CLUT buffer as each pending textured primitive saw it: a CLUT load
    // between primitives adds a version instead of drawing what is pending
    std::vector<uint16_t> cluts;  // 512 halfwords per version
    uint64_t clut_seen = 0;       // Ps2Gs::clut_loads of the last version
    // DEC-156: largest alpha of 32-bit CLUT entries [first, first + n), for clut_loads
    struct { uint64_t loads = UINT64_MAX; uint32_t first = 0, n = 0, at = 0; } clut_amax;
    // local memory pages (8 KiB) pending textured primitives may read: only
    // those are copied to the GPU at the flush (DEC-042)
    uint8_t tex_page[PS2_GS_VRAM_BYTES / 8192u] = {};
    std::vector<uint32_t> tex_pages;

    Ps2RenderStats stats{};

    // internal resolution (DEC-064), used on the renderer's thread; the
    // wanted scale may be set from another thread
    // native resolution: nx | dx << 16 | ny << 32 | dy << 48 (dx = dy = 1:
    // integer scales); scale: the integer scale shown in stats (rounded)
    std::atomic<uint64_t> want_scale{0x0001000100010001ull};
    Scale scx, scy; // frame buffer pixels: image pixels per GS pixel
    // native resolution: size of the picture on the screen, w | h << 32 (0:
    // integer scales); the scale follows each displayed picture's size
    std::atomic<uint64_t> native_out{0};
    // DEC-151: pictures kept on the GPU (a slot per capture buffer)
    std::atomic<int> slots_on{0};  // the renderer presents (ps2_gpu_present_start)
    std::atomic<int> slots_allowed{1};
    struct SlotOf {
        const uint8_t* buf = nullptr;
        uint64_t used = 0;
    } slot_of[Dev::kSlots];
    uint64_t slot_tick = 0;
    std::vector<Dev::PicCopy> slot_copies;
    int scale = 1;
    bool hd_on() const { return !scx.one() || !scy.one(); }
    std::vector<std::unique_ptr<HdTarget>> hd;
    uint64_t hd_tick = 0;
    Image* hd_src = nullptr;   // copy of a larger image read as a texture by the larger pass (DEC-069)
    uint32_t hd_src_w = 0, hd_src_h = 0;
    uint32_t max_dim = 4096, max_viewport = 4096;
    size_t rep_max_words = 0; // ISSUE-120: room for replacements (kRepMaxWords or the device's limit)
    Ps2GpuHdStats hd_stats{};

    // texture packs (DEC-073), see ps2_gpu_set_texpack
    Ps2TexPack* pack = nullptr;
    // ISSUE-120: the pack's PNG files decoded by worker threads (preloaded)
    std::unique_ptr<TexCache> tcache;
    size_t tc_budget = 0; // 0: auto
    size_t tc_cap = 0;    // DEC-135: ceiling of the hardware scan for an auto budget (0: none)
    int tc_workers = 0;   // 0: auto
    // DEC-132: usage list of the pack's textures (empty path: none)
    std::string usage_path;
    std::vector<TexUsage> usage_old;  // read at set_texpack (names of the pack only)
    std::vector<TexUsage> usage_last; // last written
    // DEC-133 (development): one line per texture named by hashing
    std::FILE* naming_file = nullptr;
    uint64_t naming_lines = 0;
    std::string export_dir;
    // DEC-155: textures decoded once into textures of the device, read by
    // the light shader in the native pass of the larger image. An entry is
    // kept for its TEX0 / TEXA / CLUT contents while none of the local
    // memory pages it reads changes (lgen: always followed, unlike gen).
    struct LightTex {
        uint32_t t0 = 0, t1 = 0, texa = 0;
        uint64_t clut = 0;      // hash of the CLUT read (0: none)
        uint64_t stamp = 0;     // lgen when decoded or last found unchanged
        uint64_t content = 0;   // hash of the pages read (the game sends the same texels again and again)
        uint64_t used = 0;      // flush that last read it
        uint32_t lo = 0, n = 0; // pages read: lo .. lo + n - 1 (modulo kPages)
        uint32_t bytes = 0;
        uint32_t redecodes = 0; // contents changed again and again (render target): left to the native shader
        bool live = false;
    };
    bool light_on = false;
    uint64_t lgen = 0, light_flush = 0, light_unknown = 0;
    std::vector<uint64_t> lpage_gen;
    std::vector<uint64_t> lpage_hash, lpage_hashed; // hash of each page's words, valid while lpage_hashed == lpage_gen
    std::vector<LightTex> light;                     // index = slot of the device
    std::unordered_map<uint64_t, uint32_t> light_of; // key -> slot
    uint64_t light_bytes = 0;
    std::vector<uint64_t> light_clut_hash;           // per CLUT version of this flush (0: not yet)
    struct LightDecode { uint32_t slot, t0, t1, texa, clut; };
    std::vector<LightDecode> light_decode; // recorded after begin()
    // DEC-179: count of the writes to local memory, and the last one of each
    // 8 KiB page: a larger image's page is compared with its mirror only when
    // written since. PS2_GPU_PAGE_CHECK=1 compares them all and reports a
    // page changed without a count (page_missed).
    uint64_t writes = 0;
    std::vector<uint64_t> written = std::vector<uint64_t>(PS2_GS_VRAM_WORDS / 2048u, 0);
    bool page_check = false;
    uint64_t page_compared = 0, page_skipped = 0, page_missed = 0;
    // DEC-184: written[] of each page when the GPU's local memory (B_VRAM)
    // last received it (0: not known); PS2_GPU_PAGE_CHECK=1 keeps what was sent
    std::vector<uint64_t> vram_sent = std::vector<uint64_t>(PS2_GS_VRAM_WORDS / 2048u, 0);
    std::vector<uint32_t> vram_copy;
    bool keep_pages = true; // PS2_GPU_KEEP_PAGES=0: all of them sent each time, as before (comparisons)
    uint64_t vram_uploads = 0, vram_kept = 0;
    uint64_t gen = 0;                  // change counter of local memory pages
    std::vector<uint64_t> page_gen;    // last change of each 8 KiB page
    std::vector<uint8_t> page_rt;      // page last written by drawing (render target): not named
    std::vector<uint64_t> page_hash;   // hash of each page's words, valid while page_hashed == page_gen
    std::vector<uint64_t> page_hashed;
    // ISSUE-119: own: the name of what the primitive reads (export); name:
    // the pack's picture drawn, area: the part of the texture it covers
    // (0: the primitive's own zone)
    struct RawName {
        uint64_t own = 0, name = 0, area = 0;
        uint32_t tbp = 0; // DEC-133: TBP0 it was named at (counts the names found at another page)
    };
    std::unordered_map<uint64_t, RawName> raw_names; // TEX0/TEXA/CLUT + page words -> names (no decoding)
    // DEC-133: TEX0 (no TBP0)/TEXA/CLUT/zone + the stored texel values the
    // zone reads (128 bits) -> names, kept only when the name depends on
    // nothing else (the zone's own name is the pack's, or no pack)
    struct ZoneKey {
        uint64_t a, b;
        bool operator==(const ZoneKey& o) const { return a == o.a && b == o.b; }
    };
    struct ZoneKeyHash {
        size_t operator()(const ZoneKey& k) const { return static_cast<size_t>(k.a ^ (k.b >> 7)); }
    };
    std::unordered_map<ZoneKey, RawName, ZoneKeyHash> zone_names;
    std::vector<uint32_t> zone_row; // (texel values of one row, for the zone key)
    std::vector<Ps2TexRect> pack_rects;              // ISSUE-119: areas of the pack's pictures named by their place
    uint64_t pictures = 0;
    uint64_t clut_hash = 0, clut_hash_seen = UINT64_MAX;
    struct TexKey {
        uint64_t tex0, clut;
        uint32_t texa;
        uint64_t zone; // DEC-078: u0 | v0 << 16 | width << 32 | height << 48
        bool operator==(const TexKey& o) const { return tex0 == o.tex0 && clut == o.clut && texa == o.texa && zone == o.zone; }
    };
    struct TexKeyHash {
        size_t operator()(const TexKey& k) const {
            uint64_t h = k.tex0 * 0x9e3779b97f4a7c15ull ^ k.clut ^ (uint64_t{k.texa} << 17) ^ k.zone * 0xd6e8feb86659fd93ull;
            return static_cast<size_t>(h ^ (h >> 31));
        }
    };
    struct TexEntry {
        uint64_t stamp = 0, name = 0, last_picture = UINT64_MAX;
        uint64_t own = 0;  // ISSUE-119: name of what the primitive reads (export), name: the pack's picture
        uint64_t area = 0; // ISSUE-119: part of the texture the pack's picture covers (0: the primitive's zone)
        uint32_t pictures = 0;
        int32_t rep = -1;      // index in reps, -1: original
        bool exported = false;
        bool up_done = false;  // DEC-096: upscaling asked (or not wanted) for this name
        bool waiting = false;  // ISSUE-120: the pack's replacement was not decoded yet
        uint64_t wait_gen = 0; // TexCache::ready_gen() when it was looked at
        uint64_t retry_pic = 0; // DEC-133: deferred by the per-picture limit: tried again from this picture (0: none)
        uint64_t up_wait = UINT64_MAX; // DEC-180: picture it last found the upscaling queue full in
        uint64_t up_seen = 0;  // up_loaded when rep_of was last looked at
        // DEC-133: streamed slots (kept when the entry is made anew)
        uint64_t change_pic = UINT64_MAX; // picture of the last change of its texels
        uint32_t stream_run = 0;          // pictures in a row it changed in, never in the pack
        bool unnamed = false;             // left unnamed: changing every picture (no replacement drawn)
        uint64_t raw = 0;                 // its page-words key (named later, once unchanged)
        Ps2Gpu::ZoneKey zk{0, 0};         // its zone key (when computed: zk_valid)
        bool zk_valid = false;
    };
    std::unordered_map<TexKey, TexEntry, TexKeyHash> tex_names;
    struct LastRep { // ISSUE-120: answer of the last texture_rep
        bool valid = false;
        uint64_t gen = 0, pictures = 0, tex0 = 0, texa = 0, clut_loads = 0, zone = 0;
        uint32_t first = 0, last = 0;
        int32_t rep = -1;
        uint64_t area = 0;
    } last_rep;
    struct Rep {
        uint32_t off, w, h;
        uint32_t levels = 0;   // ISSUE-120: smaller levels after the picture
        uint64_t name = 0;     // DEC-096: for compact_reps
        uint64_t last_pic = 0; // last picture it was drawn in
    };
    std::vector<Rep> reps;
    std::unordered_map<uint64_t, int32_t> rep_of;  // name -> index in reps (-1: unreadable, -2: no room)
    std::unordered_set<uint64_t> exported;
    // pictures each texture (by name) was used in, for the export: counted
    // by content, as menus send the same picture again every frame
    struct Seen { uint64_t last_picture = UINT64_MAX; uint32_t pictures = 0; };
    std::unordered_map<uint64_t, Seen> seen;
    std::vector<uint32_t> rep_data;                // RGBA8 texels of all replacements
    size_t rep_uploaded = 0;                       // words of rep_data already in the replacement buffer
    bool rep_full_reported = false;
    std::vector<uint8_t> decode_buf, zone_buf;
    // the texture in decode_buf: key (zone 0) and gen when decoded (valid
    // while none of its pages changed since)
    TexKey decoded{};
    uint64_t decoded_gen = 0;
    Ps2GpuPackStats pack_stats{};

    // HD textures (DEC-096): textures upscaled on a worker thread, loaded
    // into reps like a pack's replacements when ready (the original is
    // drawn until then)
    int up_n = 0, up_style = 0;
    struct UpJob { uint64_t name; uint32_t w, h; std::vector<uint8_t> px; size_t cost; };
    struct UpDone { uint64_t name; uint32_t w, h, levels; uint8_t* px; size_t cost; };
    std::mutex up_m;
    std::condition_variable up_cv;
    std::deque<UpJob> up_jobs;
    size_t up_max = 0;   // kUpMaxBytes
    size_t up_bytes = 0; // DEC-180: asked and not taken yet, as RGBA once upscaled (renderer's thread)
    std::vector<UpDone> up_done;
    std::atomic<int> up_ready{0};
    bool up_stop = false;
    std::thread up_thread;
    std::unordered_set<uint64_t> up_asked; // names sent to the worker
    uint64_t up_loaded = 0;                // results taken (TexEntry::up_seen)
    bool rep_compact = false;              // replacements full: drop the unused ones at the next picture
    // DEC-133: bytes of new replacements loaded per picture, at most
    // rep_pic_limit (the first one of a picture always loads): a batch of
    // new HD textures copied at once held one picture up to 159 ms
    size_t rep_pic_limit = 0;              // 0: kRepPicBytes
    uint64_t rep_pic = UINT64_MAX;         // picture rep_pic_bytes counts for
    size_t rep_pic_bytes = 0;
    uint64_t rep_compact_after = 0;        // no new try before this picture
};

namespace {

// the graphics context of the calling thread (OpenGL), for one entry point
struct Ctx {
    Dev* d;
    explicit Ctx(Ps2Gpu* g) : d(g->dev) { d->acquire(); }
    ~Ctx() { d->release(); }
};

void on_prim(void* user, const Ps2GsPrim* p);
int on_picture(void* user, const Ps2GsPicture* pic, uint8_t* rgba, size_t max_pixels, uint32_t* w, uint32_t* h);
void on_flush(void* user) { ps2_gpu_flush(static_cast<Ps2Gpu*>(user)); }
void on_flush_blocks(void* user, uint32_t lo, uint32_t hi);
int on_writes(void* user, uint32_t lo, uint32_t hi);
int on_touches(void* user, uint32_t lo, uint32_t hi);
void on_changed(void* user, uint32_t lo, uint32_t hi);
void on_copy_dest(void* user, uint32_t lo, uint32_t hi);
bool targets_dirty_in(const Ps2Gpu* gp, uint32_t lo, uint32_t hi); // DEC-086
void draw_pending(Ps2Gpu* gp);
void reset_pending(Ps2Gpu* gp);
void targets_forget(Ps2Gpu* gp, uint32_t lo, uint32_t hi);

void push_vertex(Ps2Gpu* gp, float px, float py, const Ps2GsVertex& v, uint32_t pid, const float* stq) {
    Vertex o;
    // GS samples pixel (x, y) at integer window coordinates; Vulkan samples at
    // the pixel centre (x + 0.5). Shifting by +0.5 aligns both, with the same
    // top-left fill rule (to confirm). Exact in float for 12.4 values.
    o.x = px + 0.5f; // the vertex shader maps GS pixels to the target image
    o.y = py + 0.5f;
    o.r = static_cast<float>(v.rgbaq_lo & 255u);
    o.g = static_cast<float>(v.rgbaq_lo >> 8 & 255u);
    o.b = static_cast<float>(v.rgbaq_lo >> 16 & 255u);
    o.a = static_cast<float>(v.rgbaq_lo >> 24);
    o.z = static_cast<float>(v.z);
    o.pid = pid;
    o.s = stq[0];
    o.t = stq[1];
    o.q = stq[2];
    o.f = static_cast<float>(v.f & 255u);
    gp->verts.push_back(o);
}

// DEC-112: layer of a primitive with this ordering box (no interlock): one
// above the highest pending primitive whose box overlaps it, 0 if none.
// Never more layers than DEC-042's runs: a primitive of run g overlaps
// only primitives of runs below g, so by induction its layer is at most g.
// FR : couche d'une primitive : une de plus que la plus haute qu'elle recouvre.
// DEC-123: with an outline (triangle or sprite at the console's
// resolution), a pending primitive whose box overlaps but whose outline is
// apart does not raise the layer: the triangles of a model share edges, not
// pixels, and go into one draw.
// DEC-134: a box packed as x0, y0, -x1, -y1: it shares a pixel with box b
// iff no lane is above b's x1, y1, -x0, -y0 (one comparison for all four).
// GS coordinates are below 2048 (scissor); clamped to int16 anyway.
// FR : boite rangee en x0, y0, -x1, -y1 : recouvre b si aucune valeur ne
// depasse x1, y1, -x0, -y0 de b (quatre comparaisons d'un coup)
Ps2Gpu::LayerBox pack_box(int x0, int y0, int x1, int y1) {
    auto c = [](int v) { return static_cast<int16_t>(std::clamp(v, -32767, 32767)); };
    return Ps2Gpu::LayerBox{{c(x0), c(y0), c(-x1), c(-y1)}};
}

// DEC-134: bit j set when box e[j] overlaps b (q = pack_box of b's x1, y1,
// x0, y0, i.e. its limits), for n <= 32 boxes
uint32_t overlap_bits(const Ps2Gpu::LayerBox* e, size_t n, const Ps2Gpu::LayerBox& q) {
    uint32_t bits = 0;
    size_t j = 0;
#if defined(__SSE2__) || defined(_M_X64)
    __m128i qq;
    std::memcpy(&qq, &q, 8);
    qq = _mm_unpacklo_epi64(qq, qq);
    for (; j + 4 <= n; j += 4) { // two boxes per 16 bytes: 8 bytes of 0 for one that overlaps
        __m128i a, c;
        std::memcpy(&a, e + j, 16);
        std::memcpy(&c, e + j + 2, 16);
        const uint32_t ma = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpgt_epi16(a, qq)));
        const uint32_t mc = static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpgt_epi16(c, qq)));
        bits |= (static_cast<uint32_t>((ma & 0xffu) == 0) | static_cast<uint32_t>((ma >> 8) == 0) << 1 |
                 static_cast<uint32_t>((mc & 0xffu) == 0) << 2 | static_cast<uint32_t>((mc >> 8) == 0) << 3)
                << j;
    }
#elif defined(__aarch64__) || defined(_M_ARM64)
    const int16x4_t q4 = vld1_s16(q.v);
    const int16x8_t qq = vcombine_s16(q4, q4);
    for (; j + 4 <= n; j += 4) { // (the same with NEON: phones)
        const uint64x2_t a = vreinterpretq_u64_u16(vcgtq_s16(vld1q_s16(e[j].v), qq));
        const uint64x2_t c = vreinterpretq_u64_u16(vcgtq_s16(vld1q_s16(e[j + 2].v), qq));
        bits |= (static_cast<uint32_t>(vgetq_lane_u64(a, 0) == 0) | static_cast<uint32_t>(vgetq_lane_u64(a, 1) == 0) << 1 |
                 static_cast<uint32_t>(vgetq_lane_u64(c, 0) == 0) << 2 | static_cast<uint32_t>(vgetq_lane_u64(c, 1) == 0) << 3)
                << j;
    }
#endif
    for (; j < n; ++j) { // (no branch: & of the four)
        const int16_t* v = e[j].v;
        bits |= static_cast<uint32_t>((v[0] <= q.v[0]) & (v[1] <= q.v[1]) & (v[2] <= q.v[2]) & (v[3] <= q.v[3])) << j;
    }
    return bits;
}

uint32_t layer_for(Ps2Gpu* gp, const Rect& b, const Shape& sh) {
    uint32_t si = ~0u;
    if (sh.n) {
        si = static_cast<uint32_t>(gp->layer_shapes.size());
        gp->layer_shapes.push_back(sh);
        gp->shape_seen.push_back(~0u);
    }
    const int last = kLayerTiles - 1;
    const int tx0 = std::clamp(b.x0 >> kLayerShift, 0, last), tx1 = std::clamp(b.x1 >> kLayerShift, 0, last);
    const int ty0 = std::clamp(b.y0 >> kLayerShift, 0, last), ty1 = std::clamp(b.y1 >> kLayerShift, 0, last);
    // the query: an entry overlaps when none of its x0, y0, -x1, -y1 is
    // above b's x1, y1, -x0, -y0
    const Ps2Gpu::LayerBox q = pack_box(b.x1, b.y1, b.x0, b.y0);
    uint32_t l = 0;
    // each tile's entries are kept by layer, looked at from the highest:
    // the first one whose outline overlaps gives the tile's answer; only
    // the entries of layer >= l can raise it (DEC-124). DEC-134: looked at
    // 32 at a time from the packed boxes (no branch per entry)
    for (int ty = ty0; ty <= ty1; ++ty)
        for (int tx = tx0; tx <= tx1; ++tx) {
            const auto& tb = gp->layer_tiles[ty * kLayerTiles + tx];
            const auto& ref = tb.ref;
            if (ref.empty() || ref.back().layer < l) continue;
            const size_t lo = l == 0 ? 0 : static_cast<size_t>(std::lower_bound(ref.begin(), ref.end(), l, [](const Ps2Gpu::LayerRef& r, uint32_t v) {
                                                                return r.layer < v;
                                                            }) - ref.begin());
            bool hit = false;
            for (size_t end = ref.size(); end > lo && !hit;) {
                const size_t n = std::min<size_t>(32, end - lo), base = end - n;
                for (uint32_t bits = overlap_bits(tb.box.data() + base, n, q); bits;) {
                    const uint32_t j = static_cast<uint32_t>(std::bit_width(bits)) - 1u; // highest first
                    bits &= ~(1u << j);
                    const auto& e = ref[base + j];
                    if (si != ~0u && e.shape != ~0u) {
                        // an outline spanning several tiles is met again in
                        // each: tested once per query (found apart: it would
                        // otherwise have raised l above its layer)
                        if (gp->shape_seen[e.shape] == si) continue;
                        if (shapes_disjoint(gp->layer_shapes[e.shape], gp->layer_shapes[si])) {
                            gp->shape_seen[e.shape] = si;
                            continue;
                        }
                    }
                    l = e.layer + 1u;
                    hit = true;
                    break;
                }
                end = base;
            }
        }
    const Ps2Gpu::LayerBox pb = pack_box(b.x0, b.y0, b.x1, b.y1);
    for (int ty = ty0; ty <= ty1; ++ty)
        for (int tx = tx0; tx <= tx1; ++tx) {
            const int t = ty * kLayerTiles + tx;
            auto& tb = gp->layer_tiles[t];
            if (tb.ref.empty()) gp->tiles_used.push_back(static_cast<uint32_t>(t));
            // lowest layer first: a primitive of the highest layer (the usual
            // case) goes at the end, without moving the others
            if (tb.ref.empty() || tb.ref.back().layer <= l) {
                tb.box.push_back(pb);
                tb.ref.push_back({l, si});
            } else {
                const auto at = std::upper_bound(tb.ref.begin(), tb.ref.end(), l, [](uint32_t v, const Ps2Gpu::LayerRef& e) { return v < e.layer; }) -
                                tb.ref.begin();
                tb.box.insert(tb.box.begin() + at, pb);
                tb.ref.insert(tb.ref.begin() + at, {l, si});
            }
        }
    return l;
}

// DEC-171: the kind of a primitive for the device's programs: what the pixel
// shader decides on, the choices without effect left out so that few kinds
// remain. 0: drawn by the program for any primitive (texture not decoded or
// replaced by a pack).
uint64_t variant_key(const PrimRec& p, bool inside) {
    VariantKey k{};
    if (p.flags & F_TEX) {
        // read from a larger image: a 32-bit texture only (no TEXA)
        k.hd = !p.rep_wh && (p.hd & 0x80000000u) && (p.t0 >> 20 & 63u) == PS2_PSMCT32;
        if (!k.hd && (p.ltex == UINT32_MAX || p.rep_wh || (p.hd & 0x80000000u))) return 0;
    }
    k.flags = p.flags & (F_GOURAUD | F_FBA | F_COLCLAMP | F_FB24 | F_FOG | F_FOG_INTERP);
    if (p.flags & F_ABE) {
        k.flags |= p.flags & (F_ABE | F_PABE);
        k.alpha = p.alpha & 255u;
    }
    if ((p.test & 1u) && (p.test >> 1 & 7u) != 1u) k.test |= p.test & 0x300fu; // ATE, ATST, AFAIL (ALWAYS: no test)
    if (p.test & 1u << 14) k.test |= p.test & 3u << 14;                        // DATE, DATM
    if ((p.test & 1u << 16) && !((p.test >> 17 & 3u) == 1u && (p.flags & F_ZMSK))) { // ZTE, ZTST (ALWAYS and not written: no Z)
        k.test |= p.test & 7u << 16;
        k.flags |= p.flags & (F_ZINTERP | F_Z24 | F_ZMSK);
    }
    if (p.flags & F_TEX) {
        k.flags |= p.flags & (F_TEX | F_FST | F_SPRITE_UV);
        k.wrap = p.c0 & 15u;
        const uint32_t mmin = p.t1 >> 17 & 7u;
        const bool mag = p.t1 >> 16 & 1u, min = mmin == 1u || mmin == 4u || mmin == 5u;
        const bool fixed = (p.t1 >> 20 & 1u) || (p.flags & F_FST); // the level of detail is K
        k.filter = mag == min ? (mag ? 1u : 0u) : fixed ? ((p.k <= 0 ? mag : min) ? 1u : 0u) : 2u;
        k.t1 = p.t1 & (k.filter == 2u ? 0x7f0070u : 0x70u);
    }
    k.scissor = !inside;
    k.mask = p.fbmsk != 0;
    return k.pack();
}

// DEC-172: the pending vertices as runs of one kind, in the game's order, in
// segments: what the device draws by itself, and the few primitives it
// cannot (slow: a blend by the destination's alpha, a texture read from a
// larger image), each a group of its own, drawn as before between the others.
// false: too many of those.
// FR : les rares dessins que la puce ne sait pas faire seule sont faits a part,
// sans ralentir tous les autres.
bool order_runs(Ps2Gpu* gp) {
    constexpr uint32_t kSlow = 64, kSegments = 12;
    if (gp->hw_no > kSlow) return false;
    gp->groups.clear();
    gp->segs.clear();
    uint32_t pid = UINT32_MAX, nslow = 0;
    uint64_t last = 0;
    for (size_t v = 0; v < gp->verts.size(); v += 3) {
        if (gp->verts[v].pid != pid) {
            pid = gp->verts[v].pid;
            const PrimRec& p = gp->prims[pid];
            const uint64_t key = variant_key(p, gp->prim_inside[pid] != 0);
            const bool slow = !key || !gp->prim_hw[pid];
            if (slow && ++nslow > kSlow) return false;
            if (gp->segs.empty() || gp->segs.back().slow != slow) {
                if (gp->segs.size() == kSegments) return false;
                gp->segs.push_back({static_cast<uint32_t>(gp->groups.size()), 0, slow, false});
                last = 0;
            }
            if (slow || key != last) {
                gp->groups.push_back({static_cast<uint32_t>(v), 0, key, false});
                ++gp->segs.back().count;
                last = key;
            }
            // its Z buffer has an effect (not ALWAYS without writing)
            gp->segs.back().z |= (p.test >> 16 & 1u) && !((p.test >> 17 & 3u) == 1u && (p.flags & F_ZMSK));
        }
        gp->groups.back().count += 3;
    }
    return !gp->groups.empty();
}

// DEC-112: vertices sorted by layer (stable: a primitive keeps its vertex
// order), one group per layer. DEC-171: within a layer, by kind of primitive
// (they do not overlap: any order gives the same picture).
void order_layers(Ps2Gpu* gp) {
    uint32_t kinds = 1;
    if (gp->variants) {
        gp->kinds.assign(1, 0);
        gp->prim_kind.resize(gp->prims.size());
        uint32_t at = 0; // that of the previous primitive: most often the same
        for (size_t i = 0; i < gp->prims.size(); ++i) {
            const uint64_t k = variant_key(gp->prims[i], gp->prim_inside[i] != 0);
            if (gp->kinds[at] != k) {
                at = static_cast<uint32_t>(std::find(gp->kinds.begin(), gp->kinds.end(), k) - gp->kinds.begin());
                if (at == gp->kinds.size()) {
                    if (at < 64u) gp->kinds.push_back(k);
                    else at = 0;
                }
            }
            gp->prim_kind[i] = at;
        }
        kinds = static_cast<uint32_t>(gp->kinds.size());
    }
    const uint32_t n = gp->layers * kinds;
    auto bucket = [&](uint32_t pid) { return gp->variants ? gp->prim_layer[pid] * kinds + gp->prim_kind[pid] : gp->prim_layer[pid]; };
    gp->layer_start.assign(n + 1u, 0);
    for (const Vertex& v : gp->verts) ++gp->layer_start[bucket(v.pid) + 1u];
    for (uint32_t l = 0; l < n; ++l) gp->layer_start[l + 1u] += gp->layer_start[l];
    gp->groups.clear();
    uint32_t layer = UINT32_MAX;
    for (uint32_t l = 0; l < n; ++l)
        if (gp->layer_start[l + 1u] > gp->layer_start[l]) {
            gp->groups.push_back({gp->layer_start[l], gp->layer_start[l + 1u] - gp->layer_start[l], gp->variants ? gp->kinds[l % kinds] : 0, l / kinds == layer});
            layer = l / kinds;
        }
    gp->verts_layered.resize(gp->verts.size());
    for (const Vertex& v : gp->verts) gp->verts_layered[gp->layer_start[bucket(v.pid)]++] = v;
    gp->verts.swap(gp->verts_layered);
}

float as_float(uint32_t bits) { float f; std::memcpy(&f, &bits, sizeof f); return f; }

// Texture coordinates of a vertex as the shader expects them: UV mode in
// texels (U, V are 10.4 fixed point), STQ mode as S, T, Q.
void tex_coords(const Ps2GsVertex& v, bool fst, float* stq) {
    if (fst) {
        stq[0] = static_cast<float>(v.uv & 0x3fffu) / 16.0f;
        stq[1] = static_cast<float>(v.uv >> 16 & 0x3fffu) / 16.0f;
        stq[2] = 1.0f;
    } else {
        stq[0] = as_float(v.s);
        stq[1] = as_float(v.t);
        stq[2] = as_float(v.q);
    }
}

// Local memory blocks [lo, hi) that a buffer may occupy (conservative,
// whole page rows). hi may pass the end of local memory (16384 blocks):
// addresses wrap there, which overlaps() takes into account.
struct BlockRange { uint32_t lo, hi; };
constexpr uint32_t kBlocks = PS2_GS_VRAM_WORDS / 64u, kPages = kBlocks / 32u;
bool overlaps(BlockRange a, BlockRange b) {
    if (a.hi - a.lo >= kBlocks || b.hi - b.lo >= kBlocks) return a.hi > a.lo && b.hi > b.lo;
    auto plain = [](uint32_t l0, uint32_t h0, uint32_t l1, uint32_t h1) { return l0 < h1 && l1 < h0; };
    uint32_t al = a.lo % kBlocks, ah = al + (a.hi - a.lo), bl = b.lo % kBlocks, bh = bl + (b.hi - b.lo);
    // each range is [l, h) with h <= 2 * kBlocks: compare it and its copy one turn later
    return plain(al, ah, bl, bh) || plain(al + kBlocks, ah + kBlocks, bl, bh) || plain(al, ah, bl + kBlocks, bh + kBlocks);
}
// Texels a primitive can read: u <= umax, v <= vmax. REPEAT and CLAMP stay
// inside the 2^TW x 2^TH texture; REGION_CLAMP and REGION_REPEAT can reach
// MINU/MAXU (up to 1023) whatever TW is (the shader's wrap()).
uint32_t texel_max(uint32_t mode, uint32_t size_log2, uint32_t mn, uint32_t mx) {
    uint32_t m = (1u << size_log2) - 1u;
    if (mode == 2) return std::max({m, mn, mx});
    if (mode == 3) return std::max(m, mn | mx);
    return m;
}
// DEC-188: the last texel really read by a primitive: a region ends at its
// bounds, whatever the declared size (the shader's wrap()). texel_max also
// counts the declared size, which the decoded copies (light_slot) cover.
// FR : dernier texel vraiment lu ; une region s'arrete a ses bornes.
uint32_t texel_last(uint32_t mode, uint32_t size_log2, uint32_t mn, uint32_t mx) {
    return mode == 2 ? std::max(mn, mx) : mode == 3 ? mn | mx : (1u << size_log2) - 1u;
}
constexpr uint32_t kNoLight = UINT32_MAX - 1u; // PrimRec.ltex until the flush: never a decoded copy (light_prepare)
BlockRange texture_blocks(uint32_t psm, uint32_t tbp, uint32_t tbw, uint32_t umax, uint32_t vmax) {
    // page geometry of the storage layout (as locate in ps2_gs.c): T8H, T4HL
    // and T4HH live in the 32-bit layout
    bool t8 = psm == PS2_PSMT8, t4 = psm == PS2_PSMT4;
    uint32_t bits = ps2_gs_psm_bits(psm);
    bool l16 = bits == 16;
    uint32_t pw = t8 || t4 ? 128u : 64u, ph = t4 ? 128u : (t8 || l16) ? 64u : 32u;
    uint32_t per_row = std::max(t8 || t4 ? tbw >> 1 : tbw, umax / pw + 1u);
    uint32_t rows = vmax / ph + 1u;
    return {tbp, tbp + per_row * rows * 32u};
}
BlockRange target_blocks(uint32_t bp_blocks, uint32_t bw, const Rect& r) {
    uint32_t y0 = static_cast<uint32_t>(r.y0) / 32u, y1 = static_cast<uint32_t>(r.y1) / 32u + 1u;
    return {bp_blocks + y0 * bw * 32u, bp_blocks + y1 * bw * 32u};
}

// Pending primitives write the frame (and Z) buffer rows of their area.
// DEC-086: or drawn primitives whose result is still only on the GPU
int on_writes(void* user, uint32_t lo, uint32_t hi) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    if (targets_dirty_in(gp, lo, hi)) return 1;
    if (gp->prims.empty()) return 0;
    return overlaps(target_blocks(gp->fbp * 32u, gp->fbw, gp->area), {lo, hi}) ||
           (gp->uses_z && overlaps(target_blocks(gp->zbp * 32u, gp->fbw, gp->area), {lo, hi}));
}
// DEC-160: pending primitives write a word of blocks [lo, hi) or read it
// as a texture (what the buffers kept on the GPU drew is not counted)
int prims_touch(Ps2Gpu* gp, uint32_t lo, uint32_t hi) {
    if (gp->prims.empty()) return 0;
    if (overlaps(target_blocks(gp->fbp * 32u, gp->fbw, gp->area), {lo, hi}) ||
        (gp->uses_z && overlaps(target_blocks(gp->zbp * 32u, gp->fbw, gp->area), {lo, hi})))
        return 1;
    if (hi - lo >= kBlocks) return !gp->tex_pages.empty();
    for (uint32_t pg = lo / 32u; pg <= (hi - 1u) / 32u; ++pg)
        if (gp->tex_page[pg % kPages]) return 1;
    return 0;
}
// ... or read them as a texture: the pages copied to the GPU at the flush
// (DEC-059). A transfer that touches neither may write local memory with
// primitives still pending.
int on_touches(void* user, uint32_t lo, uint32_t hi) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    if (on_writes(user, lo, hi)) return 1;
    if (gp->prims.empty()) return 0;
    if (hi - lo >= kBlocks) return !gp->tex_pages.empty();
    for (uint32_t pg = lo / 32u; pg <= (hi - 1u) / 32u; ++pg)
        if (gp->tex_page[pg % kPages]) return 1;
    return 0;
}

// ---- texture packs (DEC-073) ----------------------------------------------
// A texture is named (decoded, hashed) once and its name kept for its
// TEX0 / TEXA / CLUT contents while none of the local memory pages it reads
// changes (transfer from the host or local copy: Ps2Gs.changed; drawing:
// the flush). Textures read from pages the renderer drew (render targets:
// effects, copies of the picture) change every frame and are never named.

// DEC-179: local memory blocks [lo, hi) are written (transfer, local copy, resolve)
void mark_written(Ps2Gpu* gp, uint32_t lo, uint32_t hi) {
    if (hi <= lo) return;
    if (hi - lo >= kBlocks) { lo = 0; hi = kBlocks; }
    ++gp->writes;
    for (uint32_t pg = lo / 32u; pg <= (hi - 1u) / 32u; ++pg) gp->written[pg % kPages] = gp->writes;
}

void mark_pages(Ps2Gpu* gp, uint32_t lo, uint32_t hi, int rt) {
    if (!gp->lpage_gen.empty()) { // DEC-155
        ++gp->lgen;
        uint32_t a = lo, b = hi;
        if (b - a >= kBlocks) { a = 0; b = kBlocks; }
        for (uint32_t pg = a / 32u; pg <= (b - 1u) / 32u; ++pg) gp->lpage_gen[pg % kPages] = gp->lgen;
    }
    if (gp->page_gen.empty()) return;
    ++gp->gen;
    if (hi - lo >= kBlocks) { lo = 0; hi = kBlocks; }
    for (uint32_t pg = lo / 32u; pg <= (hi - 1u) / 32u; ++pg) {
        gp->page_gen[pg % kPages] = gp->gen;
        if (rt >= 0) gp->page_rt[pg % kPages] = static_cast<uint8_t>(rt);
    }
}

void on_changed(void* user, uint32_t lo, uint32_t hi) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    // from the host: a texture now (no longer a render target); local copy
    // (all memory announced): what it copies is unknown, flags kept
    mark_written(gp, lo, hi);
    mark_pages(gp, lo, hi, hi - lo >= kBlocks ? -1 : 0);
    targets_forget(gp, lo, hi); // DEC-086: local memory changes there
}

// DEC-094: a local copy writes blocks [lo, hi). Texture pages: as before
// (whole memory announced, flags kept); only the GPU buffers over the
// destination go back to local memory and are forgotten.
// FR : copie locale : seuls les tampons GPU sous la destination sont recopiés.
void on_copy_dest(void* user, uint32_t lo, uint32_t hi) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    mark_written(gp, lo, hi);
    mark_pages(gp, 0, kBlocks, -1);
    targets_forget(gp, lo, hi);
}

uint64_t fnv(const void* d, size_t n, uint64_t x = 14695981039346656037ull) {
    const auto* b = static_cast<const uint8_t*>(d);
    for (size_t i = 0; i < n; ++i) x = (x ^ b[i]) * 1099511628211ull;
    return x;
}

// 256 MiB of replacements at most, less where the device's storage buffers
// are smaller (gp->rep_max_words: lavapipe, Mesa OpenGL and Direct3D 11 read 128 MiB)
constexpr size_t kRepMaxWords = size_t{64} << 20;
static_assert(kRepMaxWords * 4u == size_t{PS2_TEXTURE_GPU_MAX_MIB} << 20, "ps2_hwconfig.h: the RAM budget counts this buffer");
// DEC-133: new replacement bytes per picture (a few ms of copies)
constexpr size_t kRepPicBytes = size_t{32} << 20;

size_t rep_pic_limit(const Ps2Gpu* gp) { return gp->rep_pic_limit ? gp->rep_pic_limit : kRepPicBytes; }

// DEC-133: room left in this picture for n bytes of new replacements
bool rep_pic_room(Ps2Gpu* gp, size_t bytes) {
    if (gp->rep_pic != gp->pictures) {
        gp->rep_pic = gp->pictures;
        gp->rep_pic_bytes = 0;
    }
    return gp->rep_pic_bytes == 0 || gp->rep_pic_bytes + bytes <= rep_pic_limit(gp);
}

// replacement texels px (RGBA, w x h, then `levels` smaller levels:
// mip_chain) of texture `name` appended to rep_data; its index in reps, -1
// if none or no room left
int32_t add_rep(Ps2Gpu* gp, uint64_t name, const uint8_t* px, uint32_t w, uint32_t h, uint32_t levels) {
    int32_t idx = -1;
    const size_t kMaxWords = gp->rep_max_words;
    if (px && w <= 0xffffu && h <= 0xffffu && levels < 32u) {
        size_t n = mip_texels(w, h, levels);
        if (gp->rep_data.size() + n <= kMaxWords) {
            uint32_t off = static_cast<uint32_t>(gp->rep_data.size());
#if defined(_MSC_VER) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
            // R G B A bytes = the word on little-endian hosts; DEC-133: one
            // copy (resize zero-filled the room first), px from malloc
            // (aligned for words)
            const auto* words = reinterpret_cast<const uint32_t*>(px);
            gp->rep_data.insert(gp->rep_data.end(), words, words + n);
#else
            gp->rep_data.resize(gp->rep_data.size() + n);
            for (size_t i = 0; i < n; ++i)
                gp->rep_data[off + i] = uint32_t{px[i * 4]} | uint32_t{px[i * 4 + 1]} << 8 | uint32_t{px[i * 4 + 2]} << 16 |
                                        uint32_t{px[i * 4 + 3]} << 24;
#endif
            idx = static_cast<int32_t>(gp->reps.size());
            gp->reps.push_back({off, w, h, levels, name, gp->pictures});
            rep_pic_room(gp, 0); // (counts for this picture)
            gp->rep_pic_bytes += n * 4u;
            gp->pack_stats.rep_pic_max_bytes = std::max<uint64_t>(gp->pack_stats.rep_pic_max_bytes, gp->rep_pic_bytes);
        } else {
            // DEC-096, DEC-102: room made at the next picture (pack and mod
            // textures too: an 8K pack fills 256 MiB with a few dozen
            // textures); the ones dropped are loaded again when drawn again
            gp->rep_compact = true;
            if (!gp->up_n && !gp->rep_full_reported) {
                gp->rep_full_reported = true;
                std::fprintf(stderr, "texture pack: %zu MiB of replacements reached (GPU budget), the unused ones are dropped\n",
                             gp->rep_max_words >> 18);
            }
        }
    }
    return idx;
}

constexpr int32_t kRepPending = -3;
constexpr int32_t kRepDeferred = -4; // DEC-133: ready, but this picture's limit is reached

// replacement texels loaded into rep_data (once per name); -1: none;
// kRepPending: still being decoded by the texture cache (ISSUE-120: never
// decoded here, the original is drawn meanwhile)
int32_t load_rep(Ps2Gpu* gp, uint64_t name) {
    auto it = gp->rep_of.find(name);
    if (it != gp->rep_of.end()) return it->second;
    std::shared_ptr<const TexCache::Tex> t;
    TexCache::State st = gp->tcache ? gp->tcache->get(name, &t) : TexCache::NONE;
    if (st == TexCache::PENDING) return kRepPending;
    if (t && !rep_pic_room(gp, mip_texels(t->w, t->h, t->levels) * 4u)) {
        ++gp->pack_stats.rep_deferred;
        return kRepDeferred; // (rep_of not set: looked up again)
    }
    int32_t idx = t ? add_rep(gp, name, t->px, t->w, t->h, t->levels) : -1;
    if (idx < 0 && t) idx = -2; // no room: tried again after the next compaction (DEC-102)
    if (idx >= 0) ++gp->pack_stats.loaded;
    gp->rep_of[name] = idx;
    return idx;
}

// DEC-180: memory the textures waiting for the worker or for up_drain may
// take together (reached: no new one; the last one accepted may go over)
// PS2_GPU_UPSCALE_MIB=N: another limit (tests)
constexpr size_t kUpMaxBytes = size_t{128} << 20;
size_t up_cost(const Ps2Gpu* gp, uint32_t w, uint32_t h) {
    const size_t n = static_cast<size_t>(ps2_upscale_factor(w, h, gp->up_n));
    return size_t{w} * h * 4u * (n * n + 1u); // the original and its upscaled copy
}

// DEC-096: the upscaling worker (one thread: the game already keeps three busy)
void up_worker(Ps2Gpu* gp) {
    for (;;) {
        Ps2Gpu::UpJob job;
        {
            std::unique_lock<std::mutex> lk(gp->up_m);
            gp->up_cv.wait(lk, [gp] { return gp->up_stop || !gp->up_jobs.empty(); });
            if (gp->up_stop) return;
            job = std::move(gp->up_jobs.front());
            gp->up_jobs.pop_front();
        }
        int n = ps2_upscale_factor(job.w, job.h, gp->up_n);
        uint8_t* out = n ? ps2_upscale(job.px.data(), job.w, job.h, n, gp->up_style) : nullptr;
        uint32_t ow = job.w * static_cast<uint32_t>(n), oh = job.h * static_cast<uint32_t>(n), levels = 0;
        out = mip_chain(out, ow, oh, &levels); // ISSUE-120: smaller levels for when it is drawn small
        std::lock_guard<std::mutex> lk(gp->up_m);
        gp->up_done.push_back({job.name, ow, oh, levels, out, job.cost});
        gp->up_ready.store(1, std::memory_order_release);
    }
}

// upscaled textures finished by the worker, into reps (renderer's thread);
// DEC-133: beyond this picture's limit, left for the next pictures
void up_drain(Ps2Gpu* gp) {
    rep_pic_room(gp, 0); // (counts from 0 at a new picture)
    if (gp->rep_pic_bytes >= rep_pic_limit(gp)) return; // limit reached: nothing more in this picture
    std::vector<Ps2Gpu::UpDone> done, later;
    {
        std::lock_guard<std::mutex> lk(gp->up_m);
        done.swap(gp->up_done);
        gp->up_ready.store(0, std::memory_order_relaxed);
    }
    for (auto& d : done) {
        if (d.px && !rep_pic_room(gp, mip_texels(d.w, d.h, d.levels) * 4u)) {
            later.push_back(d);
            ++gp->pack_stats.rep_deferred;
            continue;
        }
        int32_t idx = d.px ? add_rep(gp, d.name, d.px, d.w, d.h, d.levels) : -1;
        std::free(d.px);
        gp->up_bytes -= std::min(gp->up_bytes, d.cost);
        if (idx < 0 && d.px) {
            gp->up_asked.erase(d.name); // no room now: asked again when drawn again
            ++gp->pack_stats.upscale_dropped;
            continue;
        }
        gp->rep_of[d.name] = idx;
        if (idx >= 0) ++gp->pack_stats.upscaled;
    }
    if (done.size() > later.size()) ++gp->up_loaded;
    if (!later.empty()) {
        std::lock_guard<std::mutex> lk(gp->up_m);
        gp->up_done.insert(gp->up_done.begin(), later.begin(), later.end());
        gp->up_ready.store(1, std::memory_order_release);
    }
}

// DEC-096: the replacements not drawn in the last 2 seconds are dropped to
// make room (called between pictures: nothing pending refers to them).
// Indices change: every texture is looked up again. Skipped when it would
// free less than a quarter (then tried again 10 s later).
void compact_reps(Ps2Gpu* gp) {
    gp->rep_compact = false;
    if (gp->pictures < gp->rep_compact_after) return;
    constexpr uint64_t kKeep = 120;
    size_t kept = 0;
    for (const auto& r : gp->reps)
        if (gp->pictures - r.last_pic <= kKeep) kept += mip_texels(r.w, r.h, r.levels);
    if (kept > gp->rep_max_words / 4u * 3u) {
        gp->rep_compact_after = gp->pictures + 600;
        return;
    }
    // DEC-133: moved down in place (reps are in rising offsets): rep_data
    // keeps its reserved room, no second copy
    size_t used = 0, same = SIZE_MAX; // same: words before the first move (still right in the GPU's copy)
    std::vector<Ps2Gpu::Rep> reps;
    std::unordered_map<uint64_t, int32_t> rep_of;
    for (const auto& r : gp->reps) {
        if (gp->pictures - r.last_pic > kKeep) {
            gp->up_asked.erase(r.name); // upscaled again (or loaded from the pack again) when drawn again
            continue;
        }
        Ps2Gpu::Rep k = r;
        k.off = static_cast<uint32_t>(used);
        const size_t n = mip_texels(r.w, r.h, r.levels);
        if (k.off != r.off) {
            std::memmove(gp->rep_data.data() + used, gp->rep_data.data() + r.off, n * 4u);
            same = std::min(same, used);
        }
        used += n;
        rep_of[r.name] = static_cast<int32_t>(reps.size());
        reps.push_back(k);
    }
    for (const auto& [name, idx] : gp->rep_of)
        if (idx == -1) rep_of.emplace(name, -1); // unreadable pack entries stay so (-2, no room: loaded again)
    gp->pack_stats.compacted_out += gp->reps.size() - reps.size();
    gp->reps.swap(reps);
    gp->rep_of.swap(rep_of);
    gp->rep_data.resize(used);
    gp->rep_uploaded = std::min({gp->rep_uploaded, same, used}); // only from the first moved one on is sent again
    gp->tex_names.clear();
    gp->last_rep.valid = false;
    ++gp->up_loaded;
    ++gp->pack_stats.compactions;
}

void up_stop(Ps2Gpu* gp) {
    if (!gp->up_thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(gp->up_m);
        gp->up_stop = true;
    }
    gp->up_cv.notify_all();
    gp->up_thread.join();
    for (auto& d : gp->up_done) std::free(d.px);
    gp->up_done.clear();
    gp->up_jobs.clear();
    gp->up_bytes = 0;
}

// DEC-078: texel area a sprite reads, u0 | v0 << 16 | w << 32 | h << 48;
// 0 for the whole texture (triangles: a model reads its texture all over,
// one file per triangle would make no sense; areas past the texture with
// REPEAT; areas that are the whole texture).
uint64_t prim_zone(const Ps2GsPrim* p) {
    if (p->type != 6) return 0;
    uint32_t tw = field(p->tex0, 26, 4), th = field(p->tex0, 30, 4);
    int size[2] = {1 << tw, 1 << th};
    double lo[2], hi[2];
    for (int i = 0; i < 2; ++i) {
        double c[2];
        if ((p->attr >> 8) & 1u) {
            c[0] = static_cast<double>(p->v[i].uv & 0x3fffu) / 16.0;
            c[1] = static_cast<double>(p->v[i].uv >> 16 & 0x3fffu) / 16.0;
        } else {
            float s, t, q;
            std::memcpy(&s, &p->v[i].s, 4);
            std::memcpy(&t, &p->v[i].t, 4);
            std::memcpy(&q, &p->v[i].q, 4);
            if (!(q != 0.0f) || !std::isfinite(s / q) || !std::isfinite(t / q)) return 0;
            c[0] = static_cast<double>(s / q) * size[0];
            c[1] = static_cast<double>(t / q) * size[1];
        }
        for (int a = 0; a < 2; ++a) {
            lo[a] = i ? std::min(lo[a], c[a]) : c[a];
            hi[a] = i ? std::max(hi[a], c[a]) : c[a];
        }
    }
    int z0[2], z1[2];
    for (int a = 0; a < 2; ++a) {
        if (hi[a] - lo[a] > 4096.0) return 0;
        int mode = static_cast<int>(field(p->clamp, static_cast<unsigned>(a) * 2u, 2));
        int mn = a ? static_cast<int>(field(p->clamp, 24, 10)) : static_cast<int>(field(p->clamp, 4, 10));
        int mx = a ? static_cast<int>(field(p->clamp, 34, 10)) : static_cast<int>(field(p->clamp, 14, 10));
        z0[a] = static_cast<int>(std::floor(lo[a]));
        z1[a] = static_cast<int>(std::ceil(hi[a]));
        if (z1[a] <= z0[a]) z1[a] = z0[a] + 1;
        int l = 0, h = size[a];
        if (mode == 2) { l = std::max(l, mn); h = std::min(h, mx + 1); }
        if (mode == 0 && (z0[a] < 0 || z1[a] > size[a])) return 0;
        z0[a] = std::clamp(z0[a], l, h - 1);
        z1[a] = std::clamp(z1[a], z0[a] + 1, h);
    }
    if (z0[0] == 0 && z0[1] == 0 && z1[0] == size[0] && z1[1] == size[1]) return 0;
    return static_cast<uint64_t>(z0[0]) | static_cast<uint64_t>(z0[1]) << 16 | static_cast<uint64_t>(z1[0] - z0[0]) << 32 |
           static_cast<uint64_t>(z1[1] - z0[1]) << 48;
}

// The primitive's texture decoded (whole, 2^TW x 2^TH) into decode_buf;
// kept while none of its pages changes (sprites of one atlas decode it once)
const uint8_t* decode_texture(Ps2Gpu* gp, const Ps2GsPrim* p, Ps2Gpu::TexKey key, uint32_t first, uint32_t last) {
    key.zone = 0;
    bool valid = gp->decoded_gen != 0 && gp->decoded == key;
    for (uint32_t pg = first; valid && pg <= last; ++pg) valid = gp->page_gen[pg % kPages] <= gp->decoded_gen;
    if (valid) return gp->decode_buf.data();
    uint32_t w = 1u << field(p->tex0, 26, 4), h = 1u << field(p->tex0, 30, 4);
    gp->decode_buf.resize(size_t{w} * h * 4);
    gp->decoded_gen = 0;
    if (!ps2_texpack_decode(gp->gs, p->tex0, p->texa, nullptr, gp->decode_buf.data())) return nullptr;
    gp->decoded = key;
    gp->decoded_gen = gp->gen;
    return gp->decode_buf.data();
}

// The texels a primitive reads (its zone, or the whole texture), and
// their size; nullptr if it cannot be decoded
const uint8_t* texture_texels(Ps2Gpu* gp, const Ps2GsPrim* p, const Ps2Gpu::TexKey& key, uint32_t first, uint32_t last,
                              uint32_t* w, uint32_t* h) {
    const uint8_t* px = decode_texture(gp, p, key, first, last);
    uint32_t tw = 1u << field(p->tex0, 26, 4);
    *w = tw;
    *h = 1u << field(p->tex0, 30, 4);
    if (!px || !key.zone) return px;
    uint32_t u0 = key.zone & 0xffffu, v0 = key.zone >> 16 & 0xffffu;
    *w = key.zone >> 32 & 0xffffu;
    *h = static_cast<uint32_t>(key.zone >> 48);
    gp->zone_buf.resize(size_t{*w} * *h * 4);
    for (uint32_t y = 0; y < *h; ++y)
        std::memcpy(gp->zone_buf.data() + size_t{y} * *w * 4, px + (size_t{v0 + y} * tw + u0) * 4, size_t{*w} * 4);
    return gp->zone_buf.data();
}

// ISSUE-119: a texture not named in the pack by the zone it reads may be
// there whole (packs made from the disc, DEC-102: a sprite reads part of
// an atlas) or by the pixels stored at its top left (DBZ Studio's places:
// the GS size is larger than the picture, the rest of the texture is
// whatever memory follows). 1 and the pack's name and the area it covers
// (zone format) when found.
bool pack_area(Ps2Gpu* gp, const Ps2GsPrim* p, Ps2Gpu::TexKey key, uint32_t first, uint32_t last, uint64_t* name, uint64_t* area) {
    uint32_t tw = field(p->tex0, 26, 4), th = field(p->tex0, 30, 4), tex_w = 1u << tw, tex_h = 1u << th;
    auto lo = std::lower_bound(gp->pack_rects.begin(), gp->pack_rects.end(), Ps2TexRect{tw, th, 0, 0},
                               [](const Ps2TexRect& a, const Ps2TexRect& b) { return a.tw != b.tw ? a.tw < b.tw : a.th < b.th; });
    bool rects = lo != gp->pack_rects.end() && lo->tw == tw && lo->th == th;
    if (!key.zone && !rects) return false;
    const uint8_t* px = decode_texture(gp, p, key, first, last);
    if (!px) return false;
    if (key.zone) {
        uint64_t n = ps2_texpack_hash(px, tex_w, tex_h);
        if (ps2_texpack_has(gp->pack, n)) {
            *name = n;
            *area = uint64_t{tex_w} << 32 | uint64_t{tex_h} << 48;
            return true;
        }
    }
    // the zone read must lie in the stored pixels (a triangle, zone 0, reads
    // where its UVs say: assumed in them)
    uint32_t zu = static_cast<uint32_t>(key.zone & 0xffffu) + static_cast<uint32_t>(key.zone >> 32 & 0xffffu);
    uint32_t zv = static_cast<uint32_t>(key.zone >> 16 & 0xffffu) + static_cast<uint32_t>(key.zone >> 48);
    for (auto it = lo; rects && it != gp->pack_rects.end() && it->tw == tw && it->th == th; ++it) {
        if (it->w > tex_w || it->h > tex_h || (key.zone && (zu > it->w || zv > it->h))) continue;
        uint64_t n = ps2_texpack_hash_rect(px, tex_w, it->w, it->h);
        if (ps2_texpack_has(gp->pack, n)) {
            *name = n;
            *area = uint64_t{it->w} << 32 | uint64_t{it->h} << 48;
            return true;
        }
    }
    return false;
}

// DEC-133 (development, PS2_RUNNER_TEXTURE_NAMING_LOG): what is named by
// hashing (decoded + FNV), to see what the game renames so often; at most
// 2 million lines
void naming_log(Ps2Gpu* gp, const Ps2GsPrim* p, const Ps2Gpu::TexKey& key, const Ps2Gpu::TexEntry& e) {
    if (!gp->naming_file || gp->naming_lines >= 2000000u) return;
    ++gp->naming_lines;
    const int match = gp->pack && ps2_texpack_has(gp->pack, e.name) ? 1 : 0;
    std::fprintf(gp->naming_file,
                 "pic=%llu tbp=%u tbw=%u psm=%u tw=%u th=%u zone=%ux%u@%u,%u clut_loads=%llu clut=%016llx texa=%06x own=%016llx name=%016llx "
                 "match=%d area=%ux%u\n",
                 static_cast<unsigned long long>(gp->pictures), static_cast<unsigned>(field(p->tex0, 0, 14)), static_cast<unsigned>(field(p->tex0, 14, 6)),
                 static_cast<unsigned>(field(p->tex0, 20, 6)), static_cast<unsigned>(field(p->tex0, 26, 4)), static_cast<unsigned>(field(p->tex0, 30, 4)),
                 static_cast<unsigned>(key.zone >> 32 & 0xffffu), static_cast<unsigned>(key.zone >> 48), static_cast<unsigned>(key.zone & 0xffffu),
                 static_cast<unsigned>(key.zone >> 16 & 0xffffu), static_cast<unsigned long long>(gp->gs->clut_loads),
                 static_cast<unsigned long long>(key.clut), key.texa, static_cast<unsigned long long>(e.own), static_cast<unsigned long long>(e.name), match,
                 static_cast<unsigned>(e.area >> 32 & 0xffffu), static_cast<unsigned>(e.area >> 48));
}

// DEC-133: pictures in a row a slot changes in (never as a pack picture)
// before it is taken as streamed
constexpr uint32_t kStreamRun = 8;

// DEC-133: key of what a zone's name depends on: TEX0 without TBP0 (the
// values are read where they are), CLUT, TEXA, the zone, and the stored
// texel values the zone reads (indices for the paletted formats), hashed
// on 2 x 64 bits. Not the page words: a zone whose pages share blocks with
// a picture rewritten every frame keeps its key while its own texels stay.
// FR : clé de la zone lue : ses valeurs stockées (pas les pages entières)
Ps2Gpu::ZoneKey zone_key(Ps2Gpu* gp, const Ps2GsPrim* p, const Ps2Gpu::TexKey& key) {
    const uint32_t tbp = field(p->tex0, 0, 14), tbw = field(p->tex0, 14, 6), psm = field(p->tex0, 20, 6);
    uint32_t u0 = 0, v0 = 0, w = 1u << field(p->tex0, 26, 4), h = 1u << field(p->tex0, 30, 4);
    if (key.zone) {
        u0 = key.zone & 0xffffu;
        v0 = key.zone >> 16 & 0xffffu;
        w = key.zone >> 32 & 0xffffu;
        h = static_cast<uint32_t>(key.zone >> 48);
    }
    Ps2Gpu::TexKey k = key;
    k.tex0 &= ~uint64_t{0x3fff};
    uint64_t a = Ps2Gpu::TexKeyHash{}(k) ^ k.clut * 0x9e3779b97f4a7c15ull ^ k.zone;
    uint64_t b = k.tex0 ^ (uint64_t{k.texa} << 34) ^ k.clut * 0xc2b2ae3d27d4eb4full ^ k.zone * 0x165667b19e3779f9ull;
    gp->zone_row.resize(w + 1u);
    uint32_t* row = gp->zone_row.data();
    for (uint32_t y = 0; y < h; ++y) {
        ps2_gs_read_row(gp->gs->vram, psm, tbp, tbw, u0, v0 + y, w, row);
        row[w] = 0; // (an odd width: the last pair padded)
        for (uint32_t x = 0; x < w; x += 2) {
            const uint64_t v = uint64_t{row[x]} | uint64_t{row[x + 1]} << 32;
            a = (a ^ v) * 0xff51afd7ed558ccdull;
            a ^= a >> 32;
            b = (b ^ v) * 0xc4ceb9fe1a85ec53ull;
            b ^= b >> 29;
        }
        a = (a ^ y) * 0x9e3779b97f4a7c15ull; // (rows apart, with odd widths)
    }
    a ^= a >> 33;
    b ^= b >> 31;
    return Ps2Gpu::ZoneKey{a, b};
}

// Names a texture: by the values its zone reads if seen before (DEC-133),
// else decoded and hashed (and looked for whole or by place in the pack);
// 0 if it cannot be decoded
bool name_texture(Ps2Gpu* gp, const Ps2GsPrim* p, const Ps2Gpu::TexKey& key, uint32_t first, uint32_t last, Ps2Gpu::TexEntry& e,
                  uint64_t raw) {
    const uint32_t tbp = static_cast<uint32_t>(key.tex0 & 0x3fffu);
    if (!e.zk_valid) {
        e.zk = zone_key(gp, p, key);
        e.zk_valid = true;
    }
    const Ps2Gpu::ZoneKey zk = e.zk;
    auto zn = gp->zone_names.find(zk);
    if (zn != gp->zone_names.end()) {
        e.own = zn->second.own;
        e.name = zn->second.name;
        e.area = zn->second.area;
        ++gp->pack_stats.zone_hits;
    } else {
        uint32_t w, h;
        const uint8_t* px = texture_texels(gp, p, key, first, last, &w, &h);
        if (!px) return false;
        e.own = e.name = ps2_texpack_hash(px, w, h);
        const bool own_in_pack = gp->pack && ps2_texpack_has(gp->pack, e.own);
        if (gp->pack && !own_in_pack) pack_area(gp, p, key, first, last, &e.name, &e.area);
        ++gp->pack_stats.named;
        naming_log(gp, p, key, e);
        // exact only when the name is the zone's own (else it depends on
        // the texels around it: pack_area)
        if (!gp->pack || own_in_pack) {
            if (gp->zone_names.size() > 262144) gp->zone_names.clear();
            gp->zone_names[zk] = Ps2Gpu::RawName{e.own, e.name, e.area, tbp};
        }
    }
    if (gp->raw_names.size() > 262144) gp->raw_names.clear();
    gp->raw_names[raw] = Ps2Gpu::RawName{e.own, e.name, e.area, tbp};
    return true;
}

// DEC-133: one more picture in a row of changes when its texels changed
// and the name is not a pack picture; a pack picture ends the run
void stream_count(Ps2Gpu* gp, Ps2Gpu::TexEntry& e, uint64_t prev_change, bool changed) {
    if (gp->pack && ps2_texpack_has(gp->pack, e.name)) {
        e.stream_run = 0;
    } else if (changed) {
        if (prev_change != gp->pictures) ++e.stream_run;
        e.change_pic = gp->pictures;
    }
}

// the pack's replacement for a named entry (asked to the texture cache)
void pack_lookup(Ps2Gpu* gp, Ps2Gpu::TexEntry& e) {
    if (gp->pack && ps2_texpack_has(gp->pack, e.name)) {
        e.rep = load_rep(gp, e.name);
        if (e.rep == kRepPending || e.rep == kRepDeferred) {
            e.retry_pic = e.rep == kRepDeferred ? gp->pictures + 1u : 0u; // DEC-133: tried again next picture
            e.rep = -1;
            e.waiting = true;
            e.wait_gen = gp->tcache->ready_gen();
        }
    }
    e.exported = gp->export_dir.empty() || gp->exported.count(e.own);
}

// Name of the texture of a primitive (pack and export), replacement index
// into reps or -1. first..last: the 8 KiB pages it reads (wrapped).
// zone: the area named (prim_zone), 0 for the whole texture.
int32_t texture_rep(Ps2Gpu* gp, const Ps2GsPrim* p, uint32_t first, uint32_t last, uint64_t zone, uint64_t* area) {
    // ISSUE-120: the primitives of a model come one after the other with the
    // same texture (9 500 look-ups per picture in a fight, 3 ms): the last
    // answer stands while no page changed (gen), in the same picture
    Ps2Gpu::LastRep& lr = gp->last_rep;
    if (lr.valid && lr.gen == gp->gen && lr.pictures == gp->pictures && lr.tex0 == p->tex0 && lr.texa == p->texa &&
        lr.clut_loads == gp->gs->clut_loads && lr.zone == zone && lr.first == first && lr.last == last) {
        if (lr.rep >= 0) ++gp->pack_stats.replaced_prims;
        *area = lr.area;
        return lr.rep;
    }
    lr.valid = false;
    for (uint32_t pg = first; pg <= last; ++pg)
        if (gp->page_rt[pg % kPages]) { ++gp->pack_stats.render_targets; return -1; }
    uint32_t psm = field(p->tex0, 20, 6);
    bool pal = psm == PS2_PSMT8 || psm == PS2_PSMT4 || psm == PS2_PSMT8H || psm == PS2_PSMT4HL || psm == PS2_PSMT4HH;
    if (pal && gp->gs->clut_loads != gp->clut_hash_seen) {
        gp->clut_hash = fnv(gp->gs->clut, 512 * sizeof(uint16_t));
        gp->clut_hash_seen = gp->gs->clut_loads;
    }
    constexpr uint64_t kTex0 = ((uint64_t{1} << 34) - 1u) | uint64_t{15} << 51 | uint64_t{31} << 56;
    Ps2Gpu::TexKey key{p->tex0 & kTex0, pal ? gp->clut_hash : 0,
                      static_cast<uint32_t>(field(p->texa, 0, 8) | field(p->texa, 15, 1) << 15 | field(p->texa, 32, 8) << 16),
                      zone};
    if (gp->tex_names.size() > 65536) gp->tex_names.clear(); // (last_rep: not valid here)
    Ps2Gpu::TexEntry& e = gp->tex_names[key];
    bool stale = e.stamp == 0;
    for (uint32_t pg = first; !stale && pg <= last; ++pg) stale = gp->page_gen[pg % kPages] > e.stamp;
    if (stale) {
        // the game often sends a texture again unchanged: the words of its
        // pages (hashed once per change of a page) find its name without
        // decoding it
        // DEC-132: a texture starting on a page (TBP0 a multiple of 32
        // blocks) decodes the same from the same page words wherever it is:
        // TBP0 left out of that key, so a texture moved finds its name
        Ps2Gpu::TexKey rk = key;
        if ((rk.tex0 & 31u) == 0 && last - first < kPages - 1u) rk.tex0 &= ~uint64_t{0x3fff};
        uint64_t raw = Ps2Gpu::TexKeyHash{}(rk) * 0x100000001b3ull ^ key.clut;
        for (uint32_t pg = first; pg <= last; ++pg) {
            uint32_t q = pg % kPages;
            if (gp->page_hashed[q] != gp->page_gen[q]) {
                const uint64_t* w64 = reinterpret_cast<const uint64_t*>(gp->gs->vram) + size_t{q} * 1024u;
                uint64_t h = 0x9e3779b97f4a7c15ull;
                for (uint32_t i = 0; i < 1024; ++i) { h ^= w64[i]; h *= 0xff51afd7ed558ccdull; h ^= h >> 32; }
                gp->page_hash[q] = h;
                gp->page_hashed[q] = gp->page_gen[q];
            }
            raw = (raw ^ gp->page_hash[q]) * 0xc4ceb9fe1a85ec53ull;
            raw ^= raw >> 29;
        }
        // DEC-133: a slot whose zone texels changed in each of its last
        // kStreamRun pictures, never as one of the pack's pictures, is a
        // picture streamed every frame (a film, a screen effect): it is not
        // named while its texels keep changing every picture, and named
        // once as soon as they stay the same for a picture. Heuristic, as
        // the export rule (DEC-073): a replacement for a picture streamed
        // every frame would flicker anyway. A change is seen by the zone
        // key (its texel values), not by the pages.
        // FR : texture changée à chaque image (film, effet) : pas nommée
        // tant que ses texels changent à chaque image, nommée une fois dès
        // qu'ils restent identiques une image (heuristique, comme DEC-073)
        const Ps2Gpu::TexEntry prev = e;
        const bool every = prev.change_pic != UINT64_MAX && prev.change_pic + 1u >= gp->pictures;
        e = Ps2Gpu::TexEntry{};
        e.stamp = ++gp->gen;
        e.change_pic = prev.change_pic;
        e.stream_run = every ? prev.stream_run : 0;
        e.raw = raw;
        auto rn = gp->raw_names.find(raw);
        const uint32_t tbp = static_cast<uint32_t>(key.tex0 & 0x3fffu);
        if (rn != gp->raw_names.end()) {
            e.own = rn->second.own;
            e.name = rn->second.name;
            e.area = rn->second.area;
            if (rn->second.tbp != tbp) ++gp->pack_stats.moved_hits; // only found because TBP0 is left out
            stream_count(gp, e, prev.change_pic, prev.stamp == 0 || e.own != prev.own);
        } else {
            e.zk = zone_key(gp, p, key);
            e.zk_valid = true;
            // (unknown before: not a change, so never skipped on it)
            const bool changed = prev.zk_valid && !(e.zk == prev.zk);
            if ((changed && every && prev.stream_run >= kStreamRun) ||
                (!changed && prev.unnamed && prev.change_pic == gp->pictures)) {
                if (changed && prev.change_pic != gp->pictures) ++e.stream_run;
                if (changed) e.change_pic = gp->pictures;
                e.unnamed = true;
                ++gp->pack_stats.streamed_skips;
            } else {
                if (!name_texture(gp, p, key, first, last, e, raw)) return -1;
                stream_count(gp, e, prev.change_pic, !prev.zk_valid || changed);
            }
        }
        if (!e.unnamed) {
            ++gp->pack_stats.lookups;
            pack_lookup(gp, e);
        }
    } else if (e.unnamed && gp->pictures > e.change_pic) {
        // DEC-133: a streamed slot unchanged for a picture: named now (once)
        e.unnamed = false;
        e.stream_run = 0;
        if (!name_texture(gp, p, key, first, last, e, e.raw)) return -1;
        e.change_pic = gp->pictures; // (named: a new run if it changes again)
        ++gp->pack_stats.lookups;
        pack_lookup(gp, e);
    } else if (e.waiting && (gp->tcache->ready_gen() != e.wait_gen || (e.retry_pic && gp->pictures >= e.retry_pic))) {
        // ISSUE-120: a texture became ready since: this one perhaps;
        // DEC-133: or a new picture, after the limit deferred it
        e.wait_gen = gp->tcache->ready_gen();
        int32_t r = load_rep(gp, e.name);
        e.retry_pic = r == kRepDeferred ? gp->pictures + 1u : 0u;
        if (r != kRepPending && r != kRepDeferred) {
            e.waiting = false;
            e.rep = r;
        }
    }
    if (e.unnamed) { // DEC-133: nothing to replace, export or upscale (FR : rien à remplacer)
        lr = Ps2Gpu::LastRep{true, gp->gen, gp->pictures, p->tex0, p->texa, gp->gs->clut_loads, zone, first, last, -1, 0};
        *area = 0;
        return -1;
    }
    if (e.last_picture != gp->pictures) { e.last_picture = gp->pictures; ++e.pictures; }
    // HD textures (DEC-096): an upscaled copy once the worker has made it
    if (e.rep >= 0) gp->reps[static_cast<size_t>(e.rep)].last_pic = gp->pictures;
    if (gp->up_n && e.rep < 0) {
        if (gp->up_ready.load(std::memory_order_acquire)) up_drain(gp);
        if (e.up_seen != gp->up_loaded) {
            e.up_seen = gp->up_loaded;
            auto it = gp->rep_of.find(e.name);
            if (it != gp->rep_of.end()) { e.rep = it->second; e.up_done = true; }
        }
    }
    const bool up_want = gp->up_n && e.rep < 0 && !e.up_done;
    // export: a texture used in 3 pictures or more (a picture streamed into
    // a texture every frame, a film, is not written: heuristic, DEC-073).
    // Counted by name: a menu sends the same picture again every frame, so
    // its entry is made anew each time (DEC-078). The same rule picks the
    // textures to upscale (DEC-096).
    if (!e.exported || up_want) {
        if (gp->seen.size() > 262144) gp->seen.clear();
        Ps2Gpu::Seen& sn = gp->seen[e.own]; // (own == name when not replaced)
        if (sn.last_picture != gp->pictures) { sn.last_picture = gp->pictures; ++sn.pictures; }
    }
    // DEC-180: enough waiting already: asked again when drawn again
    if (up_want && gp->seen[e.own].pictures >= 3 && gp->up_bytes >= gp->up_max) {
        if (e.up_wait != gp->pictures) ++gp->pack_stats.upscale_waits;
        e.up_wait = gp->pictures;
    } else if (up_want && gp->seen[e.own].pictures >= 3) {
        e.up_done = true;
        if (gp->up_asked.size() < (size_t{1} << 20) && gp->up_asked.insert(e.name).second) {
            uint32_t w, h;
            const uint8_t* px = texture_texels(gp, p, key, first, last, &w, &h);
            if (px && ps2_upscale_factor(w, h, gp->up_n)) {
                Ps2Gpu::UpJob job{e.name, w, h, std::vector<uint8_t>(px, px + size_t{w} * h * 4), up_cost(gp, w, h)};
                gp->up_bytes += job.cost;
                gp->pack_stats.upscale_max_bytes = std::max<uint64_t>(gp->pack_stats.upscale_max_bytes, gp->up_bytes);
                {
                    std::lock_guard<std::mutex> lk(gp->up_m);
                    gp->up_jobs.push_back(std::move(job));
                }
                gp->up_cv.notify_one();
                ++gp->pack_stats.upscale_asked;
            }
        }
    }
    if (!e.exported && gp->seen[e.own].pictures >= 3) {
        e.exported = true;
        gp->exported.insert(e.own);
        uint32_t w, h;
        const uint8_t* px = texture_texels(gp, p, key, first, last, &w, &h);
        if (px && ps2_texpack_export(gp->export_dir.c_str(), e.own, px, w, h)) ++gp->pack_stats.exported;
    }
    if (e.rep >= 0) ++gp->pack_stats.replaced_prims;
    if (!e.waiting && !up_want && e.exported && !gp->up_n) // nothing left to do for it in this picture
        lr = Ps2Gpu::LastRep{true, gp->gen, gp->pictures, p->tex0, p->texa, gp->gs->clut_loads, zone, first, last, e.rep, e.area};
    *area = e.area;
    return e.rep;
}

// DEC-154: BlendRun mode (Dev::draw_blend) of a primitive of the larger
// image, -1 when the device's blending cannot give its colour: the GS's
// (A - B) * C >> 7 + D written as  Cs * s (op) Cd * k  with k one of 0, 1,
// C, 1 - C (C = As or FIX, / 128), on a 32-bit frame without frame mask nor
// destination alpha test, Z not written (only tested, by the shader), colours
// clamped, no PABE, an alpha test whose failure writes nothing or FB_ONLY.
// Largest source alpha As the primitive can give, 255 when not known: the
// vertex alphas (interpolated between them), through the texture function
// with the texture's largest alpha where TEXA gives it (24 and 16-bit
// texels, 16-bit CLUTs) or the CLUT holds it (32-bit CLUTs: the largest alpha
// of the entries the texture can index, DEC-156); 32-bit texels: unknown.
uint32_t max_source_alpha(Ps2Gpu* gp, const Ps2GsPrim* p, uint32_t attr) {
    uint32_t af = 0;
    for (uint32_t i = 0; i < p->nverts; ++i) af = std::max(af, p->v[i].rgbaq_lo >> 24);
    if (!((attr >> 4) & 1u)) return af;
    if (!field(p->tex0, 34, 1)) return af; // TCC 0: the vertex alpha
    const uint32_t psm = field(p->tex0, 20, 6), cpsm = field(p->tex0, 51, 4), tfx = field(p->tex0, 35, 2);
    const uint32_t ta0 = field(p->texa, 0, 8), ta1 = field(p->texa, 32, 8);
    uint32_t at;
    if (psm == PS2_PSMCT24) at = ta0;
    else if (psm == PS2_PSMCT16 || psm == PS2_PSMCT16S) at = std::max(ta0, ta1);
    else if ((psm == 0x13u || psm == 0x14u || psm == 0x1bu || psm == 0x24u || psm == 0x2cu) && cpsm != PS2_PSMCT32) at = std::max(ta0, ta1); // 16-bit CLUT
    else if (psm == 0x13u || psm == 0x14u || psm == 0x1bu || psm == 0x24u || psm == 0x2cu) {
        // DEC-156: 32-bit CLUT as the primitive reads it (gs->clut, loaded
        // before it): entry (CSA * 16 + index) & 255, alpha in the high byte of
        // its high half; 8-bit indexes reach all 256 entries, 4-bit ones 16
        const bool four = psm == 0x14u || psm == 0x24u || psm == 0x2cu;
        const uint32_t first = four ? (field(p->tex0, 56, 5) * 16u) & 255u : 0u, n = four ? 16u : 256u;
        auto& m = gp->clut_amax;
        if (m.loads != gp->gs->clut_loads || m.first != first || m.n != n) {
            m.at = 0;
            for (uint32_t i = 0; i < n; ++i) m.at = std::max<uint32_t>(m.at, gp->gs->clut[256u + ((first + i) & 255u)] >> 8);
            m.loads = gp->gs->clut_loads;
            m.first = first;
            m.n = n;
        }
        at = m.at;
    } else return 255;
    switch (tfx) {
    case 0: return std::min(at * af >> 7, 255u); // MODULATE
    case 2: return std::min(at + af, 255u);      // HIGHLIGHT
    default: return at;                          // DECAL, HIGHLIGHT2
    }
}

// The device clamps the factor C to 1: where it multiplies Cd, C must stay
// at most 0x80 (1.0) whatever the pixel. m: blend_terms()
bool blend_factor_fits(Ps2Gpu* gp, const Ps2GsPrim* p, uint32_t attr, int m) {
    if (m < 0) return false;
    if (m != kBrighten && (m & 3) < 2) return true;
    return (field(p->alpha, 4, 2) == 2 ? field(p->alpha, 32, 8) : max_source_alpha(gp, p, attr)) <= 0x80u;
}
int hd_blend_mode(Ps2Gpu* gp, const Ps2GsPrim* p, uint32_t attr, uint32_t fpsm, bool zte) {
    if (p->type != 3 && p->type != 6) return -1;
    if (fpsm != PS2_PSMCT32 || field(p->frame, 32, 32) != 0) return -1;
    if (field(p->test, 14, 1)) return -1;                          // DATE
    if (zte && !field(p->zbuf, 32, 1)) return -1;                  // Z written
    if ((p->test & 1) && field(p->test, 12, 2) == 3) return -1;    // RGB_ONLY
    if (!(attr & (1u << 6))) return 0;                             // no blending: Cs, op add, factor zero
    if ((p->pabe & 1) || !(p->colclamp & 1)) return -1;
    const int m = blend_terms(field(p->alpha, 0, 8));
    if (m == kBrighten || !blend_factor_fits(gp, p, attr, m)) return -1;
    if (!gp->blend_factor && (m & 3) >= 2) return -1; // ISSUE-150: drawn exactly, in layers
    return m;
}

// DEC-172: drawn into the larger image by the device's depth test and
// blending: 1, or why not: a frame not of 32 bits or with a mask, the
// destination alpha test, a Z buffer not of 24 bits, an alpha test that
// writes a part, a blend the device does not have, a factor above 1.
enum { HW_NO = 0, HW_YES = 1, HW_FRAME, HW_DATE, HW_Z, HW_ATEST, HW_BLEND, HW_FACTOR, HW_WHY };
int hw_prim(Ps2Gpu* gp, const Ps2GsPrim* p, uint32_t attr, uint32_t fpsm, uint32_t zpsm, bool zte) {
    if (p->type != 3 && p->type != 6) return HW_NO;
    if (fpsm != PS2_PSMCT32 || field(p->frame, 32, 32) != 0) return HW_FRAME;
    if (field(p->test, 14, 1)) return HW_DATE;
    if (zte && (zpsm != 1 || field(p->test, 17, 2) == 0)) return HW_Z;
    if ((p->test & 1) && field(p->test, 1, 3) != 1) { // can fail
        const uint32_t afail = field(p->test, 12, 2);
        const bool zw = zte && !field(p->zbuf, 32, 1);
        if (afail == 3 || (afail != 0 && zw)) return HW_ATEST;
    }
    if (attr & (1u << 6)) {
        if ((p->pabe & 1) || !(p->colclamp & 1)) return HW_BLEND;
        const int m = blend_terms(field(p->alpha, 0, 8));
        if (m < 0) return HW_BLEND;
        if (!blend_factor_fits(gp, p, attr, m)) return HW_FACTOR;
    }
    return HW_YES;
}

void on_prim(void* user, const Ps2GsPrim* p) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    uint32_t attr = p->attr;
    if (p->type == 0) { ++gp->stats.unsupported[PS2_RU_POINT]; return; }
    if (p->type == 1) { // DEC-089: a line is drawn as two triangles (FR : ligne = deux triangles)
        Ps2GsPrim tri[2];
        if (ps2_gs_line_triangles(p, tri)) {
            ++gp->stats.lines;
            tri[0].state = tri[1].state = 0; // (its own attributes)
            on_prim(user, &tri[0]);
            on_prim(user, &tri[1]);
        }
        return;
    }
    bool tme = (attr >> 4) & 1u, fst = (attr >> 8) & 1u;
    uint32_t tpsm = field(p->tex0, 20, 6), tw = field(p->tex0, 26, 4), th = field(p->tex0, 30, 4);
    if (tme && (!ps2_gs_psm_valid(tpsm) || tw > 10 || th > 10)) { ++gp->stats.unsupported[PS2_RU_TEXTURE]; return; }
    if (tme && field(p->tex1, 2, 3) > 0 && field(p->tex1, 6, 3) >= 2) ++gp->stats.unsupported[PS2_RU_MIPMAP];
    if (attr & (1u << 7)) ++gp->stats.unsupported[PS2_RU_AA1];
    if (p->dthe & 1) ++gp->stats.unsupported[PS2_RU_DITHER];

    uint32_t fbp = field(p->frame, 0, 9), fbw = field(p->frame, 16, 6), fpsm = field(p->frame, 24, 6);
    if ((fpsm != PS2_PSMCT32 && fpsm != PS2_PSMCT24) || fbw == 0) { ++gp->stats.unsupported[PS2_RU_FRAME]; return; }
    // DEC-189: a depth test that always passes, without writing (ZTST ALWAYS,
    // ZMSK), has nothing to do with the Z buffer. Counted as using it, the
    // last copy of the picture of Budokai 3 (Europe, 512 lines) took the lines
    // after the game's 448 line Z buffer, where it keeps textures, for depths.
    // FR : test toujours vrai et ecriture interdite : pas de tampon de profondeur.
    const bool zte = ((p->test >> 16) & 1) && !(field(p->test, 17, 2) == 1 && field(p->zbuf, 32, 1));
    uint32_t zbp = field(p->zbuf, 0, 9), zpsm = field(p->zbuf, 24, 4);
    if (zte && zpsm > 1) { ++gp->stats.unsupported[PS2_RU_ZBUF]; return; }

    // DEC-146: drawn by the native pass when its result is the same: no
    // blending, frame mask nor destination alpha test, a 32-bit frame,
    // Z24 tested GEQUAL with Z written and every Z below 2^24 (the device's
    // depth holds Z / 2^24 exactly), alpha test failures kept (KEEP).
    bool nat = false;
    auto z24 = [&] {
        bool ok = true;
        for (uint32_t i = 0; i < p->nverts; ++i) ok = ok && p->v[i].z <= 0xffffffu;
        return ok;
    };
    // DEC-185: the state of the triangle before, its batch still pending
    Ps2Gpu::SameState& kept = gp->same;
    const bool same = p->state && p->state == kept.state && p->type == 3 && !(gp->batch_prims && gp->prims.size() >= gp->batch_prims) &&
                      kept.clut_loads == gp->gs->clut_loads && (kept.nat && z24()) == gp->batch_native;
    bool nat_state = false, target_apart = true, region_only = false;
    BlockRange t{};
    if (same) nat = gp->batch_native;
    else {
        if (gp->native_ok && (p->type == 3 || p->type == 6) && !(attr & (1u << 6)) && fpsm == PS2_PSMCT32 && field(p->frame, 32, 32) == 0 &&
            zte && zpsm == 1 && field(p->test, 17, 2) == 2 && !field(p->zbuf, 32, 1) && !field(p->test, 14, 1) &&
            (!(p->test & 1) || field(p->test, 12, 2) == 0)) {
            nat_state = true;
            nat = z24();
        }
        // one target per flush: a new frame or Z buffer draws what is pending first
        if (!gp->prims.empty() &&
            (fbp != gp->fbp || fbw != gp->fbw || fpsm != gp->fpsm || (zte && gp->uses_z && (zbp != gp->zbp || zpsm != gp->zpsm)) ||
             nat != gp->batch_native))
        {
            Ctx ctx(gp); // DEC-124: drawn, the buffers stay on the GPU
            draw_pending(gp);
        } else if (gp->batch_prims && gp->prims.size() >= gp->batch_prims) {
            // DEC-125: a long list goes in parts, in order: the GPU draws one
            // while the next is built (otherwise it waits for the whole picture,
            // and the picture waits for it). FR : envoi par parties.
            Ctx ctx(gp);
            draw_pending(gp);
        }
        gp->fbp = fbp;
        gp->fbw = fbw;
        gp->fpsm = fpsm;
        // render to texture: a texture read from blocks that pending primitives
        // write must see their result, so those are drawn first
        if (tme) {
            t = texture_blocks(tpsm, field(p->tex0, 0, 14), field(p->tex0, 14, 6),
                               texel_max(field(p->clamp, 0, 2), tw, field(p->clamp, 4, 10), field(p->clamp, 14, 10)),
                               texel_max(field(p->clamp, 2, 2), th, field(p->clamp, 24, 10), field(p->clamp, 34, 10)));
            // DEC-188: a region of a texture declared larger, over a buffer
            // being drawn or kept on the GPU (Budokai 3: a 512 x 448 region
            // of 1024 x 1024, the Z buffer right after it, read back for each
            // strip of the picture): only the region counts, and no decoded
            // copy is made, it would hold what is out of date past the region
            if (field(p->clamp, 0, 2) >= 2u || field(p->clamp, 2, 2) >= 2u) {
                const BlockRange in = texture_blocks(tpsm, field(p->tex0, 0, 14), field(p->tex0, 14, 6),
                                                     texel_last(field(p->clamp, 0, 2), tw, field(p->clamp, 4, 10), field(p->clamp, 14, 10)),
                                                     texel_last(field(p->clamp, 2, 2), th, field(p->clamp, 24, 10), field(p->clamp, 34, 10)));
                auto drawn = [&](const BlockRange& b) {
                    return targets_dirty_in(gp, b.lo, b.hi) ||
                           (!gp->prims.empty() && (overlaps(b, target_blocks(gp->fbp * 32u, gp->fbw, gp->area)) ||
                                                   (gp->uses_z && overlaps(b, target_blocks(gp->zbp * 32u, gp->fbw, gp->area)))));
                };
                if (in.hi < t.hi && drawn({in.hi, t.hi})) {
                    t = in;
                    region_only = true;
                }
            }
        }
        if (tme && !gp->prims.empty()) {
            // DEC-124: drawn only; the next draw reads back the buffers its
            // textures overlap (draw_pending), the others stay on the GPU
            if (overlaps(t, target_blocks(gp->fbp * 32u, gp->fbw, gp->area)) ||
                (gp->uses_z && overlaps(t, target_blocks(gp->zbp * 32u, gp->fbw, gp->area))))
            {
                Ctx ctx(gp);
                draw_pending(gp);
            }
        }
        if (zte) {
            gp->uses_z = true;
            if (!field(p->zbuf, 32, 1)) gp->writes_z = true;
            gp->zbp = zbp;
            gp->zpsm = zpsm;
        }
    }

    int ofx = static_cast<int>(field(p->xyoffset, 0, 16)), ofy = static_cast<int>(field(p->xyoffset, 32, 16));
    float px[3], py[3];
    for (uint32_t i = 0; i < p->nverts; ++i) {
        px[i] = static_cast<float>(static_cast<int>(p->v[i].x) - ofx) / 16.0f;
        py[i] = static_cast<float>(static_cast<int>(p->v[i].y) - ofy) / 16.0f;
    }
    uint32_t n = p->type == 6 ? 2u : 3u;
    float minx = *std::min_element(px, px + n), maxx = *std::max_element(px, px + n);
    float miny = *std::min_element(py, py + n), maxy = *std::max_element(py, py + n);
    Rect sc{static_cast<int>(field(p->scissor, 0, 11)), static_cast<int>(field(p->scissor, 32, 11)),
            static_cast<int>(field(p->scissor, 16, 11)), static_cast<int>(field(p->scissor, 48, 11))};
    // Pixels a primitive can cover with the top-left rule: samples p with
    // ceil(min) <= p <= ceil(max) - 1 (a sample on the right or bottom
    // extremity lies on a right/bottom edge and is excluded).
    Rect box{std::max({static_cast<int>(std::ceil(minx)), sc.x0, 0}), std::max({static_cast<int>(std::ceil(miny)), sc.y0, 0}),
             std::min({static_cast<int>(std::ceil(maxx)) - 1, sc.x1, static_cast<int>(kDim) - 1}),
             std::min({static_cast<int>(std::ceil(maxy)) - 1, sc.y1, static_cast<int>(kDim) - 1})};
    // DEC-105: a primitive thinner than a GS pixel can cover no GS pixel but
    // still cover samples of the larger pass (DEC-064), which lie at
    // i * d / n (DEC-108), between two GS pixels: it is kept for that pass
    // (the native pass draws nothing of it). Dropping it left a row or
    // column without colour inside the shapes the game draws as fans of
    // triangles (the line across the dragon ball's highlight). Its box
    // starts at the GS pixel before it (DEC-174: one in the middle between
    // two was still dropped), the frame buffer's width at most.
    // FR : une primitive plus fine qu'un pixel de la console ne couvre aucun
    // de ses pixels mais couvre des points du dessin agrandi : elle est
    // gardée pour lui (sinon une ligne sans couleur dans les formes faites
    // de triangles en éventail, comme le reflet de la boule de cristal).
    if (box.empty()) {
        if (!gp->hd_on()) return; // nothing can be covered
        const int bx = static_cast<int>(std::floor(minx)), by = static_cast<int>(std::floor(miny));
        box = Rect{std::max({bx, sc.x0, 0}), std::max({by, sc.y0, 0}),
                   std::min({std::max(static_cast<int>(std::ceil(maxx)) - 1, bx), sc.x1, static_cast<int>(fbw * 64u) - 1, static_cast<int>(kDim) - 1}),
                   std::min({std::max(static_cast<int>(std::ceil(maxy)) - 1, by), sc.y1, static_cast<int>(kDim) - 1})};
        if (box.empty()) return;
    }

    PrimRec r = same ? kept.rec : PrimRec{};
    r.ltex = region_only && gp->light_on ? kNoLight : UINT32_MAX; // DEC-155: set at the flush (light_prepare)
    const Ps2GsVertex& last = p->v[n - 1]; // flat colour / sprite attributes: last vertex (to confirm)
    bool gouraud = p->type == 3 && (attr & (1u << 3));
    bool zinterp = p->type == 3 && !(p->v[0].z == p->v[1].z && p->v[1].z == p->v[2].z);
    r.flags = (gouraud ? F_GOURAUD : 0) | (zinterp ? F_ZINTERP : 0) | ((attr & (1u << 6)) ? F_ABE : 0) |
              ((p->pabe & 1) ? F_PABE : 0) | ((p->fba & 1) ? F_FBA : 0) | ((p->colclamp & 1) ? F_COLCLAMP : 0) |
              (fpsm == PS2_PSMCT24 ? F_FB24 : 0) | (zpsm == 1 ? F_Z24 : 0) | (field(p->zbuf, 32, 1) ? F_ZMSK : 0);
    if (same) r.flags |= kept.rec.flags & (F_TEX | F_FST);
    r.rgba = last.rgbaq_lo;
    r.z = last.z;
    // DEC-098: fog, after the texture function: F of each vertex
    // interpolated over a triangle, of the last vertex for a sprite (to confirm)
    if (attr & (1u << 5)) {
        r.flags |= F_FOG | (p->type == 3 ? F_FOG_INTERP : 0);
        r.fog = static_cast<uint32_t>(p->fogcol & 0xffffffu) | (last.f & 255u) << 24;
    }
    r.fbmsk = field(p->frame, 32, 32);
    r.test = static_cast<uint32_t>(p->test);
    r.alpha = static_cast<uint32_t>(p->alpha);
    r.fix = field(p->alpha, 32, 8);
    r.sx = field(p->scissor, 0, 11) | field(p->scissor, 16, 11) << 16;
    r.sy = field(p->scissor, 32, 11) | field(p->scissor, 48, 11) << 16;
    if (tme && !same) {
        // local memory pages the shader may read, uploaded at the flush
        uint32_t first = t.lo / 32u, lastp = (t.hi - 1u) / 32u;
        if (lastp - first >= kPages - 1u) { first = 0; lastp = kPages - 1u; }
        for (uint32_t pg = first; pg <= lastp; ++pg) {
            uint32_t q = pg % kPages;
            if (!gp->tex_page[q]) { gp->tex_page[q] = 1; gp->tex_pages.push_back(q); }
        }
        // texture pack (DEC-073); REGION_REPEAT keeps the original
        // (DEC-188: region_only has a drawn buffer among its pages: never replaced)
        if (!region_only && !gp->page_gen.empty() && field(p->clamp, 0, 2) != 3 && field(p->clamp, 2, 2) != 3) {
            uint64_t zone = prim_zone(p);
            uint64_t area = 0;
            int32_t ri = texture_rep(gp, p, first, lastp, zone, &area);
            if (area) zone = area; // ISSUE-119: the pack's picture covers another part of the texture
            if (ri >= 0) {
                r.rep_off = gp->reps[static_cast<size_t>(ri)].off | gp->reps[static_cast<size_t>(ri)].levels << 27; // ISSUE-120
                r.rep_wh = gp->reps[static_cast<size_t>(ri)].w | gp->reps[static_cast<size_t>(ri)].h << 16;
                if (zone) {
                    r.rep_zo = static_cast<uint32_t>(zone);
                    r.rep_zs = static_cast<uint32_t>(zone >> 32);
                } else {
                    r.rep_zs = 1u << tw | 1u << th << 16;
                }
            }
        }
        if (gp->cluts.empty() || gp->gs->clut_loads != gp->clut_seen) {
            gp->cluts.insert(gp->cluts.end(), gp->gs->clut, gp->gs->clut + 512);
            gp->clut_seen = gp->gs->clut_loads;
        }
        r.clut = static_cast<uint32_t>(gp->cluts.size() / 512 - 1);
        gp->uses_tex = true;
        r.flags |= F_TEX | (fst ? F_FST : 0) | (fst && p->type == 6 ? F_SPRITE_UV : 0);
        r.t0 = field(p->tex0, 0, 26) | tw << 26;
        r.t1 = th | field(p->tex0, 34, 1) << 4 | field(p->tex0, 35, 2) << 5 | field(p->tex0, 51, 4) << 7 |
               field(p->tex0, 56, 5) << 11 | field(p->tex1, 5, 1) << 16 | field(p->tex1, 6, 3) << 17 |
               field(p->tex1, 0, 1) << 20 | field(p->tex1, 19, 2) << 21;
        r.k = static_cast<int32_t>(field(p->tex1, 32, 12) << 20) >> 20; // signed 7.4
        r.c0 = field(p->clamp, 0, 24);
        r.c1 = field(p->clamp, 24, 20);
        r.texa = field(p->texa, 0, 8) | field(p->texa, 15, 1) << 15 | field(p->texa, 32, 8) << 16;
        if (p->type == 6) {
            r.spx0 = static_cast<int>(p->v[0].x) - ofx;
            r.spx1 = static_cast<int>(p->v[1].x) - ofx;
            r.spy0 = static_cast<int>(p->v[0].y) - ofy;
            r.spy1 = static_cast<int>(p->v[1].y) - ofy;
            r.spu0 = static_cast<int>(p->v[0].uv & 0x3fffu);
            r.spu1 = static_cast<int>(p->v[1].uv & 0x3fffu);
            r.spv0 = static_cast<int>(p->v[0].uv >> 16 & 0x3fffu);
            r.spv1 = static_cast<int>(p->v[1].uv >> 16 & 0x3fffu);
        }
    }
    uint32_t pid = static_cast<uint32_t>(gp->prims.size());
    gp->prims.push_back(r);
    if (!same) {
        // kept for the next ones: not with a texture pack (a name for the part
        // each triangle reads), nor a texture the batch may draw over as it
        // grows (within this scissor)
        if (tme) {
            Rect most = gp->area;
            most.add(Rect{0, 0, static_cast<int>(kDim) - 1, std::min(sc.y1, static_cast<int>(kDim) - 1)});
            target_apart = !overlaps(t, target_blocks(gp->fbp * 32u, gp->fbw, most)) &&
                           !(gp->uses_z && overlaps(t, target_blocks(gp->zbp * 32u, gp->fbw, most)));
        }
        const bool keep = gp->same_on && p->type == 3 && target_apart && !region_only && (!tme || gp->page_gen.empty());
        kept.state = keep ? p->state : 0;
        kept.clut_loads = gp->gs->clut_loads;
        kept.rec = r;
        kept.nat = nat_state;
    }
    if (gp->variants) // DEC-171: GS pixels of its samples, at any scale
        gp->prim_inside.push_back(static_cast<int>(std::floor(minx)) >= sc.x0 && static_cast<int>(std::ceil(maxx)) - 1 <= sc.x1 &&
                                  static_cast<int>(std::floor(miny)) >= sc.y0 && static_cast<int>(std::ceil(maxy)) - 1 <= sc.y1);
    { // DEC-154
        const int m = !nat && gp->blend_ok && gp->hd_on() ? hd_blend_mode(gp, p, attr, fpsm, zte) : -1;
        gp->prim_hdmode.push_back(static_cast<int8_t>(m));
        if (m >= 0) ++gp->hdmode_count;
    }

    // ordering: a primitive overlapping the current group starts a new one
    // (with the interlock the device orders overlapping fragments itself)
    // The larger pass (DEC-064) samples at x / N: a primitive also covers
    // samples between floor(min) and its first GS pixel ceil(min), so the
    // ordering box starts at floor(min) when the scale is above 1 (DEC-072:
    // two primitives sharing an edge were drawn unordered there).
    Rect obox = box;
    if (gp->hd_on()) {
        obox.x0 = std::max({static_cast<int>(std::floor(minx)), sc.x0, 0});
        obox.y0 = std::max({static_cast<int>(std::floor(miny)), sc.y0, 0});
    }
    if (gp->prims.size() == 1u) { // first of the batch
        gp->batch_native = nat;
        gp->batch_tiled = !nat && gp->tiles_mode && !gp->interlock && !gp->hd_on();
    }
    if (nat) {
        ++gp->stats.native_prims; // DEC-146: the device orders them (no layer)
    } else if (gp->interlock) {
        if (gp->groups.empty()) gp->groups.push_back({0, 0});
    } else if (gp->batch_tiled) {
        // DEC-126: its triangles (1, or 2 for a sprite) listed in the tiles of its box
        const uint32_t first_tri = static_cast<uint32_t>(gp->verts.size() / 3u), ntri = p->type == 6 ? 2u : 1u;
        for (int ty = box.y0 >> kTileShift; ty <= box.y1 >> kTileShift; ++ty)
            for (int tx = box.x0 >> kTileShift; tx <= box.x1 >> kTileShift; ++tx) {
                const uint32_t ti = static_cast<uint32_t>(ty * kTileGrid + tx);
                auto& l = gp->tile_tris[ti];
                if (l.empty()) gp->tiles_touched.push_back(ti);
                for (uint32_t k = 0; k < ntri; ++k) l.push_back(first_tri + k);
            }
    } else {
        // DEC-123: the exact outline at the console's resolution (the
        // larger pass also covers samples around thin primitives: boxes only)
        Shape sh;
        if (!gp->hd_on() && (p->type == 3 || p->type == 6)) {
            if (p->type == 3) {
                sh.n = 3;
                for (uint32_t i = 0; i < 3; ++i) {
                    sh.x[i] = static_cast<int32_t>(p->v[i].x) - ofx;
                    sh.y[i] = static_cast<int32_t>(p->v[i].y) - ofy;
                }
            } else {
                const int32_t x0 = static_cast<int32_t>(p->v[0].x) - ofx, x1 = static_cast<int32_t>(p->v[1].x) - ofx;
                const int32_t y0 = static_cast<int32_t>(p->v[0].y) - ofy, y1 = static_cast<int32_t>(p->v[1].y) - ofy;
                sh.n = 4;
                sh.x[0] = x0; sh.y[0] = y0; sh.x[1] = x1; sh.y[1] = y0;
                sh.x[2] = x1; sh.y[2] = y1; sh.x[3] = x0; sh.y[3] = y1;
            }
        }
        shape_finish(sh);
        if (gp->hw_on && (gp->prims.size() == 1u ? gp->hd_on() : !gp->prim_obox.empty())) gp->prim_obox.push_back(obox); // DEC-172: layers only if needed
        else {
            const uint32_t l = layer_for(gp, obox, sh); // DEC-112, DEC-123
            gp->prim_layer.push_back(l);
            gp->layers = std::max(gp->layers, l + 1u);
        }
        if (gp->hw_on) {
            const int why = hw_prim(gp, p, attr, fpsm, zpsm, zte);
            if (why != HW_YES) ++gp->hw_no;
            gp->prim_hw.push_back(why == HW_YES);
            ++gp->stats.hw_why[why];
        }
    }
    gp->area.add(box);
    uint32_t before = static_cast<uint32_t>(gp->verts.size());
    if (p->type == 6) {
        Ps2GsVertex a = last; // sprite: one colour / Z for the whole rectangle
        float x0 = px[0], y0 = py[0], x1 = px[1], y1 = py[1];
        // corner texture coordinates: S/U from the vertex of that x, T/V from
        // the vertex of that y; Q of the last vertex (to confirm)
        float c0[3], c1[3];
        tex_coords(p->v[0], fst, c0);
        tex_coords(p->v[1], fst, c1);
        c0[2] = c1[2];
        float c01[3] = {c0[0], c1[1], c1[2]}, c10[3] = {c1[0], c0[1], c1[2]};
        push_vertex(gp, x0, y0, a, pid, c0); push_vertex(gp, x1, y0, a, pid, c10); push_vertex(gp, x0, y1, a, pid, c01);
        push_vertex(gp, x1, y0, a, pid, c10); push_vertex(gp, x1, y1, a, pid, c1); push_vertex(gp, x0, y1, a, pid, c01);
    } else {
        for (uint32_t i = 0; i < 3; ++i) {
            float c[3];
            tex_coords(p->v[i], fst, c);
            push_vertex(gp, px[i], py[i], p->v[i], pid, c);
        }
    }
    if (gp->interlock && !nat) gp->groups.back().count += static_cast<uint32_t>(gp->verts.size()) - before;
    (void)before;
    ++gp->stats.prims_drawn;
}

// Linear rectangle <-> GS local memory, in the PSMCT32 layout (frame) or
// the PSMZ32 layout (Z buffer, Z32 and Z24: the whole word is moved, the
// shader keeps bits 24..31 for Z24). Word of pixel (x, y), as ps2_gs_word:
// ((bp + page * 32) * 64 + offset in the page) modulo local memory, page =
// (y / 32) * bw + x / 64; the offsets of one 64x32 page are taken from
// ps2_gs_word itself (DEC-042: same addresses, without the per-pixel switch).
struct PageTable { uint16_t off[32][64]; };
const PageTable& page_table(uint32_t psm) {
    static PageTable t32, tz32;
    static bool init = false;
    if (!init) {
        for (uint32_t y = 0; y < 32; ++y)
            for (uint32_t x = 0; x < 64; ++x) {
                t32.off[y][x] = static_cast<uint16_t>(ps2_gs_word(PS2_PSMCT32, 0, 1, x, y));
                tz32.off[y][x] = static_cast<uint16_t>(ps2_gs_word(PS2_PSMZ32, 0, 1, x, y));
            }
        init = true;
    }
    return psm == PS2_PSMZ32 ? tz32 : t32;
}
template <bool kToVram>
void move_rect(uint32_t* vram, uint32_t psm, uint32_t bp, uint32_t bw, const Rect& r, uint32_t* lin) {
    const PageTable& t = page_table(psm);
    constexpr uint32_t kMask = PS2_GS_VRAM_WORDS - 1u;
    uint32_t w = static_cast<uint32_t>(r.x1 - r.x0 + 1);
    for (int y = r.y0; y <= r.y1; ++y) {
        uint32_t yy = static_cast<uint32_t>(y) & 2047u;
        uint32_t row = (bp + (yy >> 5) * bw * 32u) * 64u;
        const uint16_t* off = t.off[yy & 31u];
        uint32_t* line = lin + static_cast<uint32_t>(y - r.y0) * w;
        for (int x = r.x0; x <= r.x1; ++x) {
            uint32_t xx = static_cast<uint32_t>(x) & 2047u;
            uint32_t word = (row + (xx >> 6) * 2048u + off[xx & 63u]) & kMask;
            if (kToVram) vram[word] = line[x - r.x0];
            else line[x - r.x0] = vram[word];
        }
    }
}
void gather(const Ps2Gs* gs, uint32_t psm, uint32_t bp, uint32_t bw, const Rect& r, uint32_t* dst) {
    move_rect<false>(gs->vram, psm, bp, bw, r, dst);
}
void scatter(Ps2Gs* gs, uint32_t psm, uint32_t bp, uint32_t bw, const Rect& r, const uint32_t* src) {
    move_rect<true>(gs->vram, psm, bp, bw, r, const_cast<uint32_t*>(src));
}

// ---- internal resolution (DEC-064) ----------------------------------------

uint32_t pow2_at_least(uint32_t v) { uint32_t p = 1; while (p < v) p <<= 1; return p; }

void before_hd_drop(Ps2Gpu* gp, const HdTarget& h);
void drop_hd(Ps2Gpu* gp) {
    for (auto& h : gp->hd) before_hd_drop(gp, *h);
    for (auto& h : gp->hd) gp->dev->free_image(h->img);
    gp->hd.clear();
}

int native_scale(Ps2Gpu* gp, uint32_t out_w, uint32_t out_h, uint32_t src_w, uint32_t src_h); // native resolution, below

// the scale asked for (any thread) takes effect here, on the renderer's thread
void apply_scale(Ps2Gpu* gp) {
    uint64_t w = gp->want_scale.load(std::memory_order_relaxed);
    Scale x = make_scale(static_cast<uint32_t>(w & 0xffffu), static_cast<uint32_t>(w >> 16 & 0xffffu));
    Scale y = make_scale(static_cast<uint32_t>(w >> 32 & 0xffffu), static_cast<uint32_t>(w >> 48));
    if (x == gp->scx && y == gp->scy) return;
    drop_hd(gp);
    // the work images follow the scale too: kept, a visit to 400 % would hold
    // its device memory until the game ends
    gp->dev->free_image(gp->hd_src);
    gp->dev->free_image(gp->pick);
    gp->hd_src = gp->pick = nullptr;
    gp->hd_src_w = gp->hd_src_h = gp->pick_w = gp->pick_h = 0;
    gp->scx = x;
    gp->scy = y;
    gp->scale = static_cast<int>(std::lround(std::max(x.f(), y.f())));
}

HdTarget* hd_find(Ps2Gpu* gp, uint32_t bp, uint32_t bw, bool z) {
    for (auto& h : gp->hd)
        if (h->bp == bp && h->bw == bw && h->z == z) { h->used = ++gp->hd_tick; return h.get(); }
    return nullptr;
}

// the larger image of (bp, bw, z) at sx x sy, made (or remade) if needed
HdTarget* hd_get(Ps2Gpu* gp, uint32_t bp, uint32_t bw, bool z, Scale sx, Scale sy) {
    HdTarget* h = hd_find(gp, bp, bw, z);
    if (h && h->sx == sx && h->sy == sy) return h;
    uint32_t w1 = bw * 64u;
    if (bw == 0 || w1 > kDim || sx.up(w1) > gp->max_dim || sy.up(kHdLines) > gp->max_dim ||
        pow2_at_least(sx.up(w1)) > gp->max_viewport || pow2_at_least(sy.up(kHdLines)) > gp->max_viewport)
        return nullptr;
    if (h) {
        before_hd_drop(gp, *h);
        gp->dev->free_image(h->img);
        h->img = nullptr;
    } else {
        if (gp->hd.size() >= kHdMax) { // drop the least recently used
            auto old = std::min_element(gp->hd.begin(), gp->hd.end(), [](const auto& a, const auto& b) { return a->used < b->used; });
            before_hd_drop(gp, **old);
            gp->dev->free_image((*old)->img);
            gp->hd.erase(old);
        }
        gp->hd.push_back(std::make_unique<HdTarget>());
        h = gp->hd.back().get();
    }
    h->bp = bp;
    h->bw = bw;
    h->z = z;
    h->sx = sx;
    h->sy = sy;
    h->w1 = w1;
    h->h1 = kHdLines;
    h->mirror.assign(size_t{h->cols()} * h->rows() * 2048u, 0);
    h->valid.assign(size_t{h->cols()} * h->rows(), 0);
    h->seen.assign(size_t{h->cols()} * h->rows(), 0);
    h->used = ++gp->hd_tick;
    h->img = gp->dev->make_image(sx.up(w1), sy.up(kHdLines));
    if (!h->img) {
        for (auto it = gp->hd.begin(); it != gp->hd.end(); ++it)
            if (it->get() == h) { gp->hd.erase(it); break; }
        return nullptr;
    }
    return h;
}

const uint32_t* vram_page(const Ps2Gpu* gp, const HdTarget& t, uint32_t col, uint32_t row) {
    return gp->gs->vram + size_t{(t.bp + row * t.bw + col) % kPages} * 2048u;
}

// DEC-179: page i (col, row) of t equals its mirror as local memory is now.
// A transfer from the host counts when it starts and writes until it ends:
// meanwhile nothing is known.
void mirror_seen(const Ps2Gpu* gp, HdTarget& t, size_t i, uint32_t col, uint32_t row) {
    t.seen[i] = gp->gs->trx_active ? 0u : gp->written[(t.bp + row * t.bw + col) % kPages];
}

// ... and it still does: not written since (0: never known)
bool mirror_current(Ps2Gpu* gp, const HdTarget& t, size_t i, uint32_t col, uint32_t row) {
    if (!t.seen[i] || t.seen[i] != gp->written[(t.bp + row * t.bw + col) % kPages]) return false;
    if (gp->page_check && std::memcmp(t.mirror.data() + i * 2048u, vram_page(gp, t, col, row), 8192u) != 0) {
        if (gp->page_missed++ == 0)
            std::fprintf(stderr, "ps2_gpu: page %u of buffer %x changed without a count (DEC-179)\n", row * t.bw + col, t.bp);
        return false;
    }
    ++gp->page_skipped;
    return true;
}

// DEC-184: page q of local memory for the GPU's textures, sent only when
// written since the last time (a texture read by many flushes was sent for
// each). Same rule as above for a transfer not finished.
void send_vram_page(Ps2Gpu* gp, uint32_t q) {
    const uint32_t* page = gp->gs->vram + size_t{q} * 2048u;
    uint64_t& sent = gp->vram_sent[q];
    if (gp->keep_pages && sent && sent == gp->written[q]) {
        if (!gp->page_check || std::memcmp(gp->vram_copy.data() + size_t{q} * 2048u, page, 8192u) == 0) {
            ++gp->vram_kept;
            return;
        }
        if (gp->page_missed++ == 0) std::fprintf(stderr, "ps2_gpu: page %u of local memory changed without a count (DEC-184)\n", q);
    }
    gp->dev->upload(B_VRAM, size_t{q} * 8192u, page, 8192u);
    ++gp->vram_uploads;
    sent = gp->gs->trx_active ? 0u : gp->written[q];
    if (gp->page_check) {
        gp->vram_copy.resize(PS2_GS_VRAM_WORDS);
        std::memcpy(gp->vram_copy.data() + size_t{q} * 2048u, page, 8192u);
    }
}

// Records the enlargement of the pages of t covering GS rectangle r whose
// local memory changed since t last matched it. staged: pages of the
// refresh stage already used in this submission.
void record_refresh(Ps2Gpu* gp, HdTarget& t, const Rect& r, uint32_t& staged) {
    uint32_t* stage = gp->dev->stage(ST_REFRESH, size_t{kPages} * 2048u);
    if (!stage) return;
    uint32_t c0 = static_cast<uint32_t>(r.x0) / 64u, c1 = static_cast<uint32_t>(r.x1) / 64u;
    uint32_t r0 = static_cast<uint32_t>(r.y0) / 32u, r1 = static_cast<uint32_t>(r.y1) / 32u;
    const uint32_t psm = t.z ? PS2_PSMZ32 : PS2_PSMCT32;
    for (uint32_t row = r0; row <= r1 && row < t.rows(); ++row)
        for (uint32_t col = c0; col <= c1 && col < t.cols(); ++col) {
            size_t i = size_t{row} * t.cols() + col;
            const uint32_t* src = vram_page(gp, t, col, row);
            uint32_t* mir = t.mirror.data() + i * 2048u;
            if (t.valid[i]) {
                if (mirror_current(gp, t, i, col, row)) continue;
                ++gp->page_compared;
                if (std::memcmp(mir, src, 8192u) == 0) {
                    mirror_seen(gp, t, i, col, row);
                    continue;
                }
            }
            if (staged >= kPages) return; // cannot happen: at most cols x rows <= kPages pages per submission
            Rect pr{static_cast<int>(col * 64u), static_cast<int>(row * 32u), static_cast<int>(col * 64u + 63u), static_cast<int>(row * 32u + 31u)};
            gather(gp->gs, psm, t.bp * 32u, t.bw, pr, stage + size_t{staged} * 2048u);
            std::memcpy(mir, src, 8192u);
            t.valid[i] = 1;
            mirror_seen(gp, t, i, col, row);
            const uint32_t ix = t.sx.up(col * 64u), iy = t.sy.up(row * 32u);
            gp->dev->stage_to_image_scaled(ST_REFRESH, size_t{staged} * 2048u, t.img, static_cast<int>(ix), static_cast<int>(iy),
                                           t.sx.up(col * 64u + 64u) - ix, t.sy.up(row * 32u + 32u) - iy);
            ++gp->hd_stats.pages_refreshed;
            ++staged;
        }
}

// after drawing: t matches the local memory of the pages of r again. A
// page t does not hold yet (made or remade since, DEC-098) stays to be read
// from local memory: the larger image has only the new drawing there.
void mirror_pages(Ps2Gpu* gp, HdTarget& t, const Rect& r) {
    for (uint32_t row = static_cast<uint32_t>(r.y0) / 32u; row <= static_cast<uint32_t>(r.y1) / 32u && row < t.rows(); ++row)
        for (uint32_t col = static_cast<uint32_t>(r.x0) / 64u; col <= static_cast<uint32_t>(r.x1) / 64u && col < t.cols(); ++col) {
            size_t i = size_t{row} * t.cols() + col;
            if (!t.valid[i]) continue;
            std::memcpy(t.mirror.data() + i * 2048u, vram_page(gp, t, col, row), 8192u);
            mirror_seen(gp, t, i, col, row);
        }
}

// some page of t over GS rectangle r is not held by the larger image yet
bool hd_missing(const HdTarget& t, const Rect& r) {
    for (uint32_t row = static_cast<uint32_t>(r.y0) / 32u; row <= static_cast<uint32_t>(r.y1) / 32u && row < t.rows(); ++row)
        for (uint32_t col = static_cast<uint32_t>(r.x0) / 64u; col <= static_cast<uint32_t>(r.x1) / 64u && col < t.cols(); ++col)
            if (!t.valid[size_t{row} * t.cols() + col]) return true;
    return false;
}

// ---- buffers kept on the GPU (DEC-086) -----------------------------------

BlockRange target_range(const Target& t, const Rect& r) { return target_blocks(t.bp * 32u, t.bw, r); }

HdTarget* hd_find(Ps2Gpu* gp, uint32_t bp, uint32_t bw, bool z);

// DEC-160: GS rectangle of page rel (row * bw + col) of t, inside the image
Rect page_rect(const Target& t, uint32_t rel) {
    const uint32_t col = rel % t.bw, row = rel / t.bw;
    Rect p{static_cast<int>(col * 64u), static_cast<int>(row * 32u), static_cast<int>(col * 64u + 63u), static_cast<int>(row * 32u + 31u)};
    if (p.x1 >= static_cast<int>(kDim) || p.y1 >= static_cast<int>(kDim)) return Rect{};
    return p;
}
// ISSUE-156: the blocks (8 x 8) r touches, whole: a buffer kept on the GPU
// goes back to its texture's memory there by blocks (to_vram), so its image
// must hold all of each (the pixels beside what was drawn were lost)
Rect whole_blocks(Rect r) {
    r.x0 &= ~7;
    r.y0 &= ~7;
    r.x1 = std::min(r.x1 | 7, static_cast<int>(kDim) - 1);
    r.y1 = std::min(r.y1 | 7, static_cast<int>(kDim) - 1);
    return r;
}
Rect intersect(const Rect& a, const Rect& b) {
    Rect r{std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
    return r.empty() ? Rect{} : r;
}

// DEC-160: GS rectangle (8 x 8) of block blk (0-31, in memory order) of
// page rel of t (PSMCT32 layout), inside the image
Rect block_rect(const Target& t, uint32_t rel, uint32_t blk) {
    struct Pos { uint8_t x[32], y[32]; };
    static const Pos pos = [] {
        Pos q{};
        for (uint32_t by = 0; by < 4; ++by)
            for (uint32_t bx = 0; bx < 8; ++bx) {
                const uint32_t k = (ps2_gs_word(PS2_PSMCT32, 0, 1, bx * 8u, by * 8u) >> 6) & 31u;
                q.x[k] = static_cast<uint8_t>(bx);
                q.y[k] = static_cast<uint8_t>(by);
            }
        return q;
    }();
    const Rect p = page_rect(t, rel);
    if (p.empty()) return p;
    const int x = p.x0 + pos.x[blk] * 8, y = p.y0 + pos.y[blk] * 8;
    return Rect{x, y, x + 7, y + 7};
}
// block q of local memory: t's page (rel) and block in it; false if not t's
bool block_of(const Target& t, uint32_t q, uint32_t& rel, uint32_t& blk) {
    rel = (q / 32u + kPages - t.bp) % kPages;
    blk = q % 32u;
    return rel < size_t{t.bw} * 64u;
}
bool gone_block(const Target& t, uint32_t rel, uint32_t blk) { return rel < t.gone.size() && (t.gone[rel] >> blk & 1u); }

// local memory of block q is out of date in t (DEC-160: not where local
// memory took over)
bool block_stale(const Target& t, uint32_t q, const Rect& pend) {
    uint32_t rel, blk;
    if (!block_of(t, q % kBlocks, rel, blk) || gone_block(t, rel, blk)) return false;
    return pend.overlaps(block_rect(t, rel, blk));
}

// local memory of blocks [lo, hi) is out of date in t
bool pending_in(const Target& t, uint32_t lo, uint32_t hi) {
    const Rect pend = t.pending();
    if (pend.empty() || !overlaps(target_range(t, pend), {lo, hi})) return false;
    if (!t.any_gone || hi - lo >= kBlocks) return true;
    for (uint32_t q = lo; q < hi; ++q)
        if (block_stale(t, q, pend)) return true;
    return false;
}

// DEC-160: rectangle r of t read back into stage (row length r.w()): the
// blocks local memory holds itself (gone) keep its words
void keep_gone(Ps2Gpu* gp, const Target& t, const Rect& r, uint32_t* stage) {
    uint32_t tmp[64];
    for (uint32_t rel = 0; rel < t.gone.size(); ++rel)
        for (uint32_t blk = 0; blk < 32u; ++blk) {
            if (!(t.gone[rel] >> blk & 1u)) continue;
            const Rect i = intersect(block_rect(t, rel, blk), r);
            if (i.empty()) continue;
            gather(gp->gs, t.z ? PS2_PSMZ32 : PS2_PSMCT32, t.bp * 32u, t.bw, i, tmp);
            for (uint32_t y = 0; y < i.h(); ++y)
                std::memcpy(stage + size_t{static_cast<uint32_t>(i.y0 - r.y0) + y} * r.w() + static_cast<uint32_t>(i.x0 - r.x0), tmp + y * i.w(),
                            size_t{i.w()} * 4u);
        }
}

void resolve(Ps2Gpu* gp, Target& t, bool catch_up = true);
// DEC-160: block blk of page rel of t: local memory holds it from now on
void set_gone(Target& t, uint32_t rel, uint32_t blk) {
    if (t.gone.size() != size_t{t.bw} * 64u) t.gone.assign(size_t{t.bw} * 64u, 0u);
    t.gone[rel] |= 1u << blk;
    t.any_gone = true;
}

// DEC-160: rectangle r of t read back into stage, r holding all that local
// memory lacks: in the blocks a host transfer wrote in part (partial), the
// bits it wrote come from local memory. Local memory is then right in those
// blocks, img not (gone).
void merge_partial(Ps2Gpu* gp, Target& t, const Rect& r, uint32_t* stage) {
    const uint32_t* vram = gp->gs->vram;
    for (auto it = t.partial.begin(); it != t.partial.end(); it = t.partial.erase(it)) {
        uint32_t rel, blk;
        if (!block_of(t, it->first, rel, blk)) continue;
        set_gone(t, rel, blk);
        const Rect i = intersect(block_rect(t, rel, blk), r);
        for (int y = i.y0; y <= i.y1 && !i.empty(); ++y)
            for (int x = i.x0; x <= i.x1; ++x) {
                const uint32_t w = ps2_gs_word(PS2_PSMCT32, t.bp * 32u, t.bw, static_cast<uint32_t>(x), static_cast<uint32_t>(y));
                const uint32_t m = it->second[w & 63u];
                uint32_t& o = stage[size_t{static_cast<uint32_t>(y - r.y0)} * r.w() + static_cast<uint32_t>(x - r.x0)];
                o = (o & ~m) | (vram[w] & m);
            }
    }
}

// DEC-160: the blocks of t local memory took over (gone) back into t's
// image, from local memory; blocks inside *skip (about to be overwritten)
// left out
void regain(Ps2Gpu* gp, Target& t, const Rect* skip = nullptr) {
    if (!t.partial.empty()) { // local memory right there first (then gone)
        resolve(gp, t);
        for (auto& [q, m] : t.partial) {
            uint32_t rel, blk;
            if (block_of(t, q, rel, blk)) set_gone(t, rel, blk); // (nothing was out of date: resolve read nothing)
        }
        t.partial.clear();
    }
    if (!t.any_gone) return;
    std::vector<uint32_t>& list = gp->gone_list; // rel * 32 + blk
    list.clear();
    for (uint32_t rel = 0; rel < t.gone.size(); ++rel)
        for (uint32_t blk = 0; blk < 32u; ++blk) {
            if (!(t.gone[rel] >> blk & 1u)) continue;
            const Rect b = block_rect(t, rel, blk);
            if (!b.empty() && t.valid.overlaps(b) && !(skip && skip->contains(b))) list.push_back(rel * 32u + blk);
        }
    std::fill(t.gone.begin(), t.gone.end(), 0u);
    t.any_gone = false;
    if (list.empty()) return;
    Dev* d = gp->dev;
    uint32_t* st = d->stage(ST_READ, list.size() * 64u);
    if (!st) { t.valid = t.dirty = t.caught = Rect{}; return; }
    for (size_t i = 0; i < list.size(); ++i)
        gather(gp->gs, t.z ? PS2_PSMZ32 : PS2_PSMCT32, t.bp * 32u, t.bw, block_rect(t, list[i] / 32u, list[i] % 32u), st + i * 64u);
    d->begin();
    for (size_t i = 0; i < list.size(); ++i) {
        const Rect b = block_rect(t, list[i] / 32u, list[i] % 32u);
        d->stage_to_image(ST_READ, i * 64u, 8u, t.img, b.x0, b.y0, 8u, 8u);
    }
    if (!d->run_async()) t.valid = t.dirty = t.caught = Rect{};
    gp->gone_regained += list.size();
}

// DEC-159: what only the larger image of t holds (behind) goes to t's
// console-resolution image, on the GPU (no wait); local memory stays out of
// date there (caught) until resolve. The GS samples pixel (x, y) at its
// corner; the larger image at x * n / d rounded up: GS pixel (x, y) takes
// larger pixel (sx.up(x), sy.up(y)), sampled within one larger pixel right
// and below of the console's own (the same value inside primitives; along
// their edges it may differ when the scale is not whole). Its rows into a
// work image, then its columns into t's image. false: contents lost (t's
// image and local memory read again from local memory).
bool catch_up_gpu(Ps2Gpu* gp, Target& t) {
    if (t.behind.empty()) return true;
    const Rect b = t.behind;
    t.behind = Rect{};
    HdTarget* h = hd_find(gp, t.bp, t.bw, t.z);
    Dev* d = gp->dev;
    if (h && gp->pick_pass) { // DEC-173
        d->begin();
        if (d->pick_image(h->img, t.img, {static_cast<uint32_t>(b.x0), static_cast<uint32_t>(b.y0), b.w(), b.h(), h->sx.n, h->sy.n, h->sx.d, h->sy.d})) {
            if (!d->run_async()) {
                t.valid = t.dirty = t.caught = Rect{};
                return false;
            }
            t.caught.add(b);
            ++gp->lo_catch_ups;
            return true;
        }
        if (!d->run()) return false; // (nothing recorded) by copies, below
    }
    const uint32_t hx0 = h ? h->sx.up(static_cast<uint32_t>(b.x0)) : 0u;
    const uint32_t hw = h ? h->sx.up(static_cast<uint32_t>(b.x1)) + 1u - hx0 : 0u;
    if (h && (gp->pick_w < hw || gp->pick_h < b.h())) { // the work image: one larger row per GS row
        d->free_image(gp->pick);
        gp->pick_w = std::max(gp->pick_w, hw);
        gp->pick_h = std::max(gp->pick_h, b.h());
        gp->pick = d->make_image(gp->pick_w, gp->pick_h);
        if (!gp->pick) gp->pick_w = gp->pick_h = 0;
    }
    if (!h || !gp->pick) { // cannot happen: the larger image is never dropped first
        t.valid = t.dirty = t.caught = Rect{};
        return false;
    }
    d->begin();
    std::vector<Dev::CopyRect>& c = gp->pick_rects;
    c.clear();
    for (uint32_t y = 0; y < b.h(); ++y)
        c.push_back({static_cast<int>(hx0), static_cast<int>(h->sy.up(static_cast<uint32_t>(b.y0) + y)), 0, static_cast<int>(y), hw, 1u});
    d->copy_rects(h->img, gp->pick, c.data(), c.size());
    c.clear();
    for (uint32_t x = 0; x < b.w(); ++x)
        c.push_back({static_cast<int>(h->sx.up(static_cast<uint32_t>(b.x0) + x) - hx0), 0, b.x0 + static_cast<int>(x), b.y0, 1u, b.h()});
    d->copy_rects(gp->pick, t.img, c.data(), c.size());
    if (!d->run_async()) {
        t.valid = t.dirty = t.caught = Rect{};
        return false;
    }
    t.caught.add(b);
    ++gp->lo_catch_ups;
    return true;
}

// local memory receives what t drew since its last resolve (waits for the
// GPU). DEC-159: what only its larger image holds is first taken from it
// (catch_up_gpu), unless catch_up is false (the shown picture: the larger
// image is what is shown, local memory may stay behind; only what the
// console-resolution pass drew, dirty, goes back).
void resolve(Ps2Gpu* gp, Target& t, bool catch_up) {
    if (catch_up && !catch_up_gpu(gp, t)) return;
    Rect r = t.dirty;
    if (catch_up) r.add(t.caught);
    if (r.empty()) return;
    Dev* d = gp->dev;
    const Stage st = t.z ? ST_ZB : ST_FB;
    uint32_t* stage = d->stage(st, size_t{kDim} * kDim);
    t.dirty = Rect{};
    if (catch_up) t.caught = Rect{};
    if (!stage) { t.valid = Rect{}; return; }
    d->begin();
    d->image_to_stage(t.img, r.x0, r.y0, r.w(), r.h(), st, 0, r.w());
    if (!d->run()) { // contents unknown: read again from local memory
        t.valid = Rect{};
        return;
    }
    if (t.any_gone) keep_gone(gp, t, r, stage);
    if (!t.partial.empty() && catch_up) merge_partial(gp, t, r, stage);
    ++gp->stats_resolves;
    ++gp->stats.resolves; // DEC-124
    gp->stats.readback_kib += size_t{r.w()} * r.h() * 4u / 1024u;
    scatter(gp->gs, t.z ? PS2_PSMZ32 : PS2_PSMCT32, t.bp * 32u, t.bw, r, stage);
    const BlockRange w = target_range(t, r);
    mark_written(gp, w.lo, w.hi);
    // the larger image of this buffer (DEC-064) matches local memory again
    if (HdTarget* h = hd_find(gp, t.bp, t.bw, t.z)) mirror_pages(gp, *h, r);
}

void resolve_all(Ps2Gpu* gp) {
    for (auto& t : gp->targets) resolve(gp, *t);
}

// DEC-094: the pending primitives drawn, and local memory up to date in
// blocks [lo, hi) only (the shown buffer): the other buffers, the Z buffer
// above all, stay on the GPU until something reads them (DEC-086).
// FR : seuls les tampons qui recouvrent la zone demandée sont recopiés.
void on_flush_blocks(void* user, uint32_t lo, uint32_t hi) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    if (!gp->gs) { reset_pending(gp); return; }
    Ctx ctx(gp);
    draw_pending(gp);
    for (auto& t : gp->targets)
        if (pending_in(*t, lo, hi)) resolve(gp, *t);
}

// DEC-159: the shown buffer before a picture: what the console-resolution
// image drew goes to local memory; what only the larger image holds stays
// there (the picture is read from it)
void flush_shown(Ps2Gpu* gp, uint32_t lo, uint32_t hi) {
    draw_pending(gp);
    for (auto& t : gp->targets)
        if (!t->dirty.empty() && overlaps(target_range(*t, t->dirty), {lo, hi})) resolve(gp, *t, false);
}

// DEC-159: before the larger image of (bp, bw, z) goes away, what only it
// held goes to its console-resolution image and local memory
void before_hd_drop(Ps2Gpu* gp, const HdTarget& h) {
    for (auto& t : gp->targets)
        if (!t->behind.empty() && t->bp == h.bp && t->bw == h.bw && t->z == h.z) catch_up_gpu(gp, *t);
}

bool targets_dirty_in(const Ps2Gpu* gp, uint32_t lo, uint32_t hi) {
    for (const auto& t : gp->targets)
        if (pending_in(*t, lo, hi)) return true;
    return false;
}

// local memory of blocks [lo, hi) changes (transfer): the GPU copies of it
// are forgotten (their drawing reached local memory first: the GS flushes
// before a transfer that touches them)
void targets_forget(Ps2Gpu* gp, uint32_t lo, uint32_t hi) {
    for (auto& t : gp->targets)
        if (!t->valid.empty() && overlaps(target_range(*t, t->valid), {lo, hi})) {
            Ctx ctx(gp); // ISSUE-152: called from GS transfers, outside any entry point (OpenGL)
            resolve(gp, *t);
            t->valid = Rect{};
        }
}

// the GPU image of buffer (bp, bw, z), made if needed; the least recently
// used other buffer (not keep) goes back to local memory when there are too many
Target* get_target(Ps2Gpu* gp, uint32_t bp, uint32_t bw, bool z, const Target* keep) {
    for (auto& t : gp->targets)
        if (t->bp == bp && t->bw == bw && t->z == z) { t->used = ++gp->target_tick; return t.get(); }
    if (gp->targets.size() >= kTargetsMax) {
        auto old = gp->targets.end();
        for (auto it = gp->targets.begin(); it != gp->targets.end(); ++it)
            if (it->get() != keep && (old == gp->targets.end() || (*it)->used < (*old)->used)) old = it;
        if (old != gp->targets.end()) {
            resolve(gp, **old);
            gp->dev->free_image((*old)->img);
            gp->targets.erase(old);
        }
    }
    auto t = std::make_unique<Target>();
    t->bp = bp;
    t->bw = bw;
    t->z = z;
    t->img = gp->dev->make_image(kDim, kDim);
    if (!t->img) return nullptr;
    t->used = ++gp->target_tick;
    gp->targets.push_back(std::move(t));
    return gp->targets.back().get();
}

// DEC-166: a few pixels the game reads back (the lens flare's depth test,
// once per picture), taken from the buffer kept on the GPU: only they are
// copied, instead of all that was drawn since the last read back, and the
// buffer stays as it was. 0 when the buffer is not surely all there is to
// know about them (the usual path then brings local memory up to date).
// FR : lecture de quelques pixels directement sur la carte graphique.
int on_read_rect(void* user, uint32_t psm, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t* out) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    if (!gp->gs || bp % 32u || !bw) return 0;
    // past the buffer's width: the same words as the next row of pages (the
    // sun beside the screen: x = 712 of a 640 wide buffer)
    while (x >= bw * 64u) { x -= bw * 64u; y += 32u; }
    if (x + w > bw * 64u || x + w > kDim || y + h > kDim) return 0;
    const Rect r{static_cast<int>(x), static_cast<int>(y), static_cast<int>(x + w - 1u), static_cast<int>(y + h - 1u)};
    Ctx ctx(gp);
    draw_pending(gp);
    Target* t = nullptr;
    for (auto& u : gp->targets)
        if (u->bp == bp / 32u && u->bw == bw && u->z == (psm == PS2_PSMZ32)) t = u.get();
    if (!t || t->any_gone || !t->partial.empty()) return 0;
    const BlockRange blocks = target_blocks(bp, bw, r);
    for (auto& u : gp->targets)
        if (u.get() != t && pending_in(*u, blocks.lo, blocks.hi)) return 0;
    if (!catch_up_gpu(gp, *t)) return 0;
    if (!t->valid.overlaps(r)) { // never held by the buffer: local memory has them
        for (uint32_t j = 0; j < h; ++j)
            for (uint32_t i = 0; i < w; ++i) out[j * w + i] = static_cast<uint32_t>(ps2_gs_read_pixel(gp->gs->vram, psm, bp, bw, x + i, y + j));
        ++gp->stats.peeks;
        return 1;
    }
    if (!t->valid.contains(r)) return 0;
    Dev* d = gp->dev;
    const uint32_t* st = d->stage(ST_PEEK, 64u);
    if (!st) return 0;
    d->begin();
    d->image_to_stage(t->img, r.x0, r.y0, w, h, ST_PEEK, 0, w);
    if (!d->run()) return 0;
    std::memcpy(out, st, size_t{w} * h * 4u);
    ++gp->stats.peeks;
    return 1;
}

// DEC-160: a local copy of PSMCT32 pixels (Ps2GsCopy) made on the GPU, when
// its source rectangle is held by a buffer kept there (Target): into the
// console-resolution image of the destination (made a Target too; local
// memory gets it when something reads it, resolve), and, when the source
// is a shown buffer whose larger image holds those pages, into a larger
// image of the destination at the same scale (HdTarget.copy): primitives
// reading the copy as a texture read it there (pick_hd_source). The source
// is not read back. 0: not made (the GS copies local memory as before).
int on_local_copy(void* user, const Ps2GsCopy* c) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    if (!gp->gs || !gp->gpu_copies || c->sbp % 32u || c->dbp % 32u || !c->sbw || !c->dbw) return 0;
    const Rect sr{static_cast<int>(c->sx), static_cast<int>(c->sy), static_cast<int>(c->sx + c->w - 1u), static_cast<int>(c->sy + c->h - 1u)};
    const Rect dr{static_cast<int>(c->dx), static_cast<int>(c->dy), static_cast<int>(c->dx + c->w - 1u), static_cast<int>(c->dy + c->h - 1u)};
    if (c->sx + c->w > c->sbw * 64u || c->dx + c->w > c->dbw * 64u) return 0; // rows wrapping into the next ones
    const BlockRange sblk = target_blocks(c->sbp, c->sbw, sr), dblk = target_blocks(c->dbp, c->dbw, dr);
    if (overlaps(sblk, dblk)) return 0;
    if (const HdTarget* k = hd_find(gp, c->dbp / 32u, c->dbw, false); k && k->scene) return 0; // DEC-198: its larger image follows local memory
    Ctx ctx(gp);
    draw_pending(gp); // pending primitives may draw the source or read the destination
    Target* st = nullptr;
    for (auto& t : gp->targets)
        if (t->bp == c->sbp / 32u && t->bw == c->sbw && !t->z) st = t.get();
    if (!st || !st->valid.contains(sr)) return 0;
    // other buffers kept on the GPU over the destination: back to local memory, forgotten
    for (auto& u : gp->targets) {
        if (u.get() == st || (u->bp == c->dbp / 32u && u->bw == c->dbw && !u->z) || u->valid.empty()) continue;
        if (overlaps(target_range(*u, u->valid), dblk)) {
            resolve(gp, *u);
            u->valid = Rect{};
        }
    }
    Target* dt = get_target(gp, c->dbp / 32u, c->dbw, false, st);
    if (!dt) return 0;
    Dev* d = gp->dev;
    for (auto it = dt->partial.begin(); it != dt->partial.end();) { // overwritten by the copy
        uint32_t rel, blk;
        if (block_of(*dt, it->first, rel, blk) && dr.contains(block_rect(*dt, rel, blk))) it = dt->partial.erase(it);
        else ++it;
    }
    regain(gp, *st);
    regain(gp, *dt, &dr);
    if (!catch_up_gpu(gp, *st) || !st->valid.contains(sr)) return 0; // the source's console-resolution image complete
    Rect g; // what the destination's image does not hold yet, from local memory
    if (!dt->valid.contains(dr)) {
        resolve(gp, *dt);
        g = dr;
        if (!dt->valid.empty()) g.add(dt->valid);
        g = whole_blocks(g);
        uint32_t* stage = d->stage(ST_FB, size_t{kDim} * kDim);
        if (!stage) return 0;
        gather(gp->gs, PS2_PSMCT32, dt->bp * 32u, dt->bw, g, stage);
    }
    // the larger copy: whole pages of a shown source the larger image holds, same scale
    HdTarget* hs = hd_find(gp, st->bp, st->bw, false);
    HdTarget* hd = nullptr;
    bool hd_ok = hs && hs->drawn_large() && c->sx % 64u == 0 && c->dx % 64u == 0 && c->w % 64u == 0 && c->sy % 32u == 0 && c->dy % 32u == 0 &&
                 c->h % 32u == 0 && static_cast<uint32_t>(sr.y1) < hs->h1 && static_cast<uint32_t>(dr.y1) < kHdLines &&
                 hs->sx.up(c->sx + c->w) - hs->sx.up(c->sx) == hs->sx.up(c->dx + c->w) - hs->sx.up(c->dx) &&
                 hs->sy.up(c->sy + c->h) - hs->sy.up(c->sy) == hs->sy.up(c->dy + c->h) - hs->sy.up(c->dy);
    if (hd_ok)
        for (uint32_t row = c->sy / 32u; row < (c->sy + c->h) / 32u && hd_ok; ++row)
            for (uint32_t col = c->sx / 64u; col < (c->sx + c->w) / 64u; ++col)
                if (!hs->valid[size_t{row} * hs->cols() + col]) { hd_ok = false; break; }
    if (hd_ok) {
        const Scale sx = hs->sx, sy = hs->sy;
        hd = hd_get(gp, dt->bp, dt->bw, false, sx, sy);
        if (hd && hd->drawn_large()) hd = nullptr; // (shown itself: drawn there, not a copy)
        hs = hd_find(gp, st->bp, st->bw, false); // (hd_get may have dropped others)
        if (!hs || !hd || static_cast<uint32_t>(dr.x1) >= hd->w1) hd = nullptr;
    }
    if (HdTarget* old = hd_find(gp, dt->bp, dt->bw, false); old && !old->drawn_large() && old != hd) old->copy = false; // stale there
    d->begin();
    if (!g.empty()) d->stage_to_image(ST_FB, 0, g.w(), dt->img, g.x0, g.y0, g.w(), g.h());
    const Dev::CopyRect lo{sr.x0, sr.y0, dr.x0, dr.y0, c->w, c->h};
    d->copy_rects(st->img, dt->img, &lo, 1);
    if (hd) {
        uint32_t staged = 0;
        record_refresh(gp, *hs, sr, staged); // the source as local memory has it now (pages changed by transfers)
        const uint32_t sx0 = hs->sx.up(c->sx), sy0 = hs->sy.up(c->sy), dx0 = hd->sx.up(c->dx), dy0 = hd->sy.up(c->dy);
        const Dev::CopyRect hi{static_cast<int>(sx0), static_cast<int>(sy0), static_cast<int>(dx0), static_cast<int>(dy0),
                               hs->sx.up(c->sx + c->w) - sx0, hs->sy.up(c->sy + c->h) - sy0};
        d->copy_rects(hs->img, hd->img, &hi, 1);
    }
    mark_pages(gp, dblk.lo, dblk.hi, 1); // a render target now: textures there change
    if (!d->run_async()) {
        dt->valid = dt->dirty = dt->caught = Rect{};
        if (hd) {
            std::fill(hd->valid.begin(), hd->valid.end(), 0);
            hd->copy = false;
        }
        return 1; // (local memory: read again from it, the copy made below)
    }
    if (!g.empty()) dt->valid = g;
    dt->dirty.add(dr);
    if (hd) {
        // its pages match local memory as it is now (out of date until the
        // destination is resolved, which then updates them: mirror_pages)
        for (uint32_t row = c->dy / 32u; row < (c->dy + c->h) / 32u; ++row)
            for (uint32_t col = c->dx / 64u; col < (c->dx + c->w) / 64u; ++col) {
                const size_t i = size_t{row} * hd->cols() + col;
                std::memcpy(hd->mirror.data() + i * 2048u, vram_page(gp, *hd, col, row), 8192u);
                hd->valid[i] = 1;
                mirror_seen(gp, *hd, i, col, row);
            }
        hd->copy = true;
        hd->copy_rows = std::max(hd->copy_rows, (c->dy + c->h) / 32u);
        ++gp->hd_copies;
    }
    ++gp->gpu_copy_count;
    return 1;
}

// DEC-160: a host transfer writes blocks [lo, hi) (full: the blocks it
// replaces whole, all it writes). The buffers kept on the GPU over them are
// not read back when local memory is already right there for what the
// transfer leaves: blocks it replaces whole, blocks local memory already
// holds (gone), blocks with nothing drawn since their last read back. Local
// memory takes those blocks over (Target.gone: a later read back leaves
// them, a draw into the buffer takes them from local memory first, regain);
// their larger images enlarge those pages again (valid). Shown buffers, Z
// buffers, other cases: read back and forgotten as before.
int on_host_pages(void* user, uint32_t lo, uint32_t hi, const uint32_t* full, uint32_t n) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    if (!gp->gs || !gp->gpu_copies || hi - lo >= kBlocks) return 0;
    Ctx ctx(gp);
    if (prims_touch(gp, lo, hi)) draw_pending(gp); // pending primitives write those blocks or read them
    bool masks = false; // mask_vram holds the bits this transfer writes
    for (auto& t : gp->targets) {
        if (t->valid.empty() || !overlaps(target_range(*t, t->valid), {lo, hi})) continue;
        HdTarget* h = hd_find(gp, t->bp, t->bw, t->z);
        if (t->z || (h && h->drawn_large()) || !t->behind.empty()) {
            resolve(gp, *t);
            t->valid = Rect{};
            continue;
        }
        const Rect pend = t->pending();
        auto mark = [&](uint32_t q) { // local memory right in block q after the transfer
            uint32_t rel, blk;
            if (!block_of(*t, q % kBlocks, rel, blk)) return;
            set_gone(*t, rel, blk);
            t->partial.erase(q % kBlocks);
            if (h && rel < h->valid.size()) h->valid[rel] = 0;
        };
        if (full) {
            for (uint32_t i = 0; i < n; ++i) mark(full[i]);
            continue;
        }
        bool stale = false;
        for (uint32_t q = lo; q < hi && !stale; ++q) stale = block_stale(*t, q, pend);
        if (!stale) {
            for (uint32_t q = lo; q < hi; ++q) mark(q);
            continue;
        }
        // blocks local memory lacks, written in part: the bits written kept (partial)
        if (!masks) {
            if (gp->mask_vram.size() != PS2_GS_VRAM_WORDS) gp->mask_vram.assign(PS2_GS_VRAM_WORDS, 0u);
            const uint64_t bb = gp->gs->reg[PS2_GS_BITBLTBUF], pos = gp->gs->reg[PS2_GS_TRXPOS], rr = gp->gs->reg[PS2_GS_TRXREG];
            const uint32_t psm = field(bb, 56, 6), dbp = field(bb, 32, 14), dbw = field(bb, 48, 6);
            const uint32_t dx = field(pos, 32, 11), dy = field(pos, 48, 11), w = field(rr, 0, 12), hh = field(rr, 32, 12);
            for (uint32_t y = 0; y < hh; ++y)
                for (uint32_t x = 0; x < w; ++x) ps2_gs_write_pixel(gp->mask_vram.data(), psm, dbp, dbw, dx + x, dy + y, 0xffffffffu);
            masks = true;
        }
        for (uint32_t q = lo; q < hi; ++q) {
            const uint32_t* m = gp->mask_vram.data() + size_t{q % kBlocks} * 64u;
            uint32_t any = 0, all = 0xffffffffu;
            for (uint32_t i = 0; i < 64u; ++i) { any |= m[i]; all &= m[i]; }
            if (!any) continue; // not written
            if (all == 0xffffffffu || !block_stale(*t, q, pend)) { mark(q); continue; }
            auto [it, fresh] = t->partial.try_emplace(q % kBlocks);
            if (fresh) it->second.fill(0u);
            for (uint32_t i = 0; i < 64u; ++i) it->second[i] |= m[i];
            uint32_t rel, blk;
            if (h && block_of(*t, q % kBlocks, rel, blk) && rel < h->valid.size()) h->valid[rel] = 0;
            ++gp->partial_blocks;
        }
    }
    if (masks)
        for (uint32_t q = lo; q < hi; ++q) std::memset(gp->mask_vram.data() + size_t{q % kBlocks} * 64u, 0, 256u);
    mark_written(gp, lo, hi);
    mark_pages(gp, lo, hi, 0); // a texture now (as on_changed)
    ++gp->host_pages;
    return 1;
}

// Internal resolution (DEC-069): primitives of the larger pass whose texture
// is a shown frame buffer (the game reading back what it drew: glow, blur,
// copies) read the larger image of that buffer instead of local memory, as
// it was before this flush (copied to hd_src). Only a 32 / 24-bit texture
// starting on a page of the buffer, with the buffer's width, at the scale of
// this pass, and without REGION_REPEAT; one source buffer per flush. The
// texture may be larger than the buffer (power-of-two sizes: the game's
// 1024 x 256 texture over its 640-pixel buffer): texels outside the buffer
// are read from local memory by the shader. Only the lines the PCRTC shows
// count as the buffer (shown_rows): the image holds kHdLines, and below the
// shown field lie other data (the other frame buffer, the Z buffer, effect
// textures) that the larger pass never draws. Returns the source (nullptr:
// none), the GS rectangle read and the source's height in GS lines.
// DEC-160: a pending primitive not reading the larger image (PrimRec.hd)
// reads, from local memory, a page of u that is out of date there
// DEC-160: texels [lo, hi] along one axis a primitive reads, from the
// coordinates of its vertices [cmin, cmax] (interpolated coordinates stay
// between them; nearest reads floor(c), bilinear floor(c - 0.5) and the
// next: within floor(cmin) - 1 .. ceil(cmax)), by the wrap mode: CLAMP
// clamps, REPEAT inside the texture keeps them; otherwise all the mode can reach
void texel_span(uint32_t mode, uint32_t size_log2, uint32_t mn, uint32_t mx, float cmin, float cmax, uint32_t& lo, uint32_t& hi) {
    const uint32_t m = (1u << size_log2) - 1u;
    lo = 0;
    hi = texel_max(mode, size_log2, mn, mx);
    if (!(cmin <= cmax) || mode > 1) return; // NaN, regions
    const float a = std::floor(cmin) - 1.0f, b = std::ceil(cmax);
    if (mode == 0 && (a < 0.0f || b > static_cast<float>(m))) return; // wraps
    lo = a <= 0.0f ? 0u : a >= static_cast<float>(m) ? m : static_cast<uint32_t>(a);
    hi = b <= 0.0f ? 0u : b >= static_cast<float>(m) ? m : static_cast<uint32_t>(b);
}

// DEC-160: the texels primitive p can read (uv: its coordinates' bounds,
// u0, u1, v0, v1) lie in a block of local memory u lacks (block by block:
// a texture loaded over part of a page still holding a drawn buffer reads
// only its own blocks)
bool tex_reads_stale(const Target& u, const PrimRec& p, const float* uv, const Rect& pend) {
    const uint32_t tbp = p.t0 & 0x3fffu, tbw = (p.t0 >> 14) & 63u, psm = (p.t0 >> 20) & 63u;
    const uint32_t tw = (p.t0 >> 26) & 15u, th = p.t1 & 15u;
    uint32_t u0, u1, v0, v1;
    texel_span(p.c0 & 3u, tw, (p.c0 >> 4) & 1023u, (p.c0 >> 14) & 1023u, uv[0], uv[1], u0, u1);
    texel_span((p.c0 >> 2) & 3u, th, p.c1 & 1023u, (p.c1 >> 10) & 1023u, uv[2], uv[3], v0, v1);
    const BlockRange tb = texture_blocks(psm, tbp, tbw, u1, v1);
    if (!overlaps(tb, target_range(u, pend))) return false;
    uint32_t bw = 8, bh = 8; // block of the format (T8H, T4HL, T4HH, 24-bit: the 32-bit layout)
    switch (psm) {
    case PS2_PSMCT16: case PS2_PSMCT16S: case PS2_PSMZ16: case PS2_PSMZ16S: bw = 16; break;
    case PS2_PSMT8: bw = 16; bh = 16; break;
    case PS2_PSMT4: bw = 32; bh = 16; break;
    default: break;
    }
    for (uint32_t y = v0 / bh * bh; y <= v1; y += bh)
        for (uint32_t x = u0 / bw * bw; x <= u1; x += bw)
            if (block_stale(u, ps2_gs_word(psm, tbp, tbw, x, y) >> 6, pend)) return true;
    return false;
}

// DEC-160: pending textured primitives read local memory u lacks; all
// (larger) or only those reading local memory (not the larger copy, kHdTex)
bool prims_read_stale(Ps2Gpu* gp, const Target& u, bool all) {
    const Rect pend = u.pending();
    std::vector<float>& b = gp->uv_bounds; // per primitive: u0, u1, v0, v1 (texels)
    b.assign(gp->prims.size() * 4u, 0.0f);
    for (size_t i = 0; i < gp->prims.size(); ++i) {
        b[i * 4] = b[i * 4 + 2] = 1e30f;
        b[i * 4 + 1] = b[i * 4 + 3] = -1e30f;
    }
    for (const Vertex& v : gp->verts) {
        if (v.pid >= gp->prims.size()) continue;
        const PrimRec& p = gp->prims[v.pid];
        if (!(p.flags & F_TEX)) continue;
        float* o = &b[size_t{v.pid} * 4u];
        float x = v.s, y = v.t;
        if (!(p.flags & F_FST)) {
            if (!(v.q > 0.0f)) { o[0] = o[2] = 1.0f; o[1] = o[3] = 0.0f; continue; } // unknown: NaN-like (all)
            x = v.s / v.q * static_cast<float>(1u << ((p.t0 >> 26) & 15u));
            y = v.t / v.q * static_cast<float>(1u << (p.t1 & 15u));
        }
        if (o[0] > o[1] && o[0] == 1.0f && o[1] == 0.0f) continue;
        o[0] = std::min(o[0], x); o[1] = std::max(o[1], x);
        o[2] = std::min(o[2], y); o[3] = std::max(o[3], y);
    }
    for (size_t i = 0; i < gp->prims.size(); ++i) {
        const PrimRec& p = gp->prims[i];
        if (!(p.flags & F_TEX) || (!all && (p.hd & kHdTex))) continue;
        float* o = &b[i * 4u];
        if (o[0] == 1.0f && o[1] == 0.0f) o[0] = o[2] = NAN; // whole texture
        if (tex_reads_stale(u, p, o, pend)) return true;
    }
    return false;
}
bool lo_reads(Ps2Gpu* gp, const Target& u) { return prims_read_stale(gp, u, false); }

// DEC-160: textures of this flush read blocks of u that local memory lacks:
// those blocks of the pages read go from u's image into the GPU copy of
// local memory, as the GS stores them, after this flush's uploads (no read
// back: local memory itself still lacks them, u keeps them pending). 32-bit
// colour buffers; blocks written in part by the host keep the bits it wrote
// (their masks go with them). false: read back instead.
constexpr size_t kVramTargets = 8; // per flush (descriptor sets of the backend)
bool to_vram(Ps2Gpu* gp, Target& u) {
    if (!gp->gpu_vram || !gp->dev->to_vram() || u.z || gp->vram_jobs.size() >= kVramTargets) return false;
    const Rect pend = u.pending();
    const size_t first = gp->vram_pages.size(), mfirst = gp->vram_masks.size();
    uint64_t blocks = 0;
    auto undo = [&] {
        gp->vram_pages.resize(first);
        gp->vram_masks.resize(mfirst);
        return false;
    };
    for (uint32_t q : gp->tex_pages) {
        const uint32_t rel = (q + kPages - u.bp) % kPages;
        if (rel >= size_t{u.bw} * 64u) continue;
        const Rect pr = page_rect(u, rel);
        if (pr.empty()) continue;
        uint32_t mask = 0, pmask = 0;
        const uint32_t pbase = static_cast<uint32_t>(gp->vram_masks.size() / 64u);
        for (uint32_t b = 0; b < 32u; ++b)
            if (block_stale(u, q * 32u + b, pend)) {
                mask |= 1u << b;
                const auto it = u.partial.find(q * 32u + b);
                if (it == u.partial.end()) continue;
                if (gp->vram_masks.size() / 64u >= Dev::kVramMaskBlocks) return undo();
                pmask |= 1u << b;
                gp->vram_masks.insert(gp->vram_masks.end(), it->second.begin(), it->second.end());
            }
        if (!mask) continue;
        gp->vram_pages.push_back(Dev::VramPage{pr.x0, pr.y0, mask, q * 2048u, pmask, pbase});
        blocks += static_cast<uint64_t>(std::popcount(mask));
    }
    if (!u.behind.empty() && !catch_up_gpu(gp, u)) return undo(); // what only the larger image holds, into u's image
    if (gp->vram_pages.size() > first) gp->vram_jobs.push_back(Ps2Gpu::VramJob{u.img, first, gp->vram_pages.size() - first});
    gp->vram_blocks += blocks;
    return true;
}

// DEC-160: or a larger copy of a shown buffer (HdTarget.copy, copy_rows).
uint32_t src_rows(const HdTarget& h) { return h.display ? h.shown_rows : h.copy_rows; }
HdTarget* pick_hd_source(Ps2Gpu* gp, const HdTarget& hf, Rect& read, uint32_t& src_h) {
    HdTarget* src = nullptr;
    read = Rect{};
    src_h = 0;
    for (PrimRec& p : gp->prims) {
        if (!(p.flags & F_TEX)) continue;
        const uint32_t tbp = p.t0 & 0x3fffu, tbw = (p.t0 >> 14) & 63u, psm = (p.t0 >> 20) & 63u;
        const uint32_t tw = (p.t0 >> 26) & 15u, th = p.t1 & 15u;
        if ((psm != PS2_PSMCT32 && psm != PS2_PSMCT24) || (p.c0 & 3u) == 3u || ((p.c0 >> 2) & 3u) == 3u) continue;
        HdTarget* t = nullptr;
        uint32_t col = 0, row = 0;
        for (auto& h : gp->hd) {
            if (!((h->display && gp->hd_textures) || h->copy || (h->scene && h.get() != &hf)) || h->z || h->bw != tbw || h->sx != hf.sx || h->sy != hf.sy) continue;
            uint32_t rel = (tbp + kBlocks - h->bp * 32u) % kBlocks;
            if (rel % 32u) continue;
            uint32_t pg = rel / 32u;
            if (pg >= h->cols() * src_rows(*h)) continue;
            t = h.get();
            col = pg % h->cols();
            row = pg / h->cols();
            break;
        }
        if (!t || (src && t != src)) continue;
        Rect r{static_cast<int>(col * 64u), static_cast<int>(row * 32u), static_cast<int>(col * 64u + (1u << tw) - 1u),
               static_cast<int>(row * 32u + (1u << th) - 1u)};
        r.x1 = std::min(r.x1, static_cast<int>(t->w1) - 1);
        r.y1 = std::min(r.y1, static_cast<int>(src_rows(*t) * 32u) - 1);
        if (r.empty()) continue;
        src = t;
        src_h = src_rows(*t) * 32u;
        read.add(r);
        p.hd = kHdTex | (col * 64u) | (row * 32u) << 12;
    }
    return src;
}

// DEC-125: at GS resolution, the shown picture read straight from the GPU
// copy of its buffer when that copy holds all of it: local memory is neither
// written (scatter) nor read (ps2_gs_display_field) for it; the buffer stays
// on the GPU until something else reads it (DEC-086). 0: not held (the
// caller reads local memory). FR : image lue directement sur la carte.
// ---- DEC-151: the picture copied into a GPU slot, not read back ----
bool use_slots(Ps2Gpu* gp, const uint8_t* rgba) {
    return rgba && gp->slots_on.load(std::memory_order_acquire) && gp->slots_allowed.load(std::memory_order_relaxed) && gp->dev->slots();
}

// the slot of a capture buffer (the runner turns a few buffers round): the
// least recently used slot goes to a new buffer
int slot_for(Ps2Gpu* gp, const uint8_t* buf) {
    ++gp->slot_tick;
    int pick = 0;
    for (int i = 0; i < Dev::kSlots; ++i) {
        if (gp->slot_of[i].buf == buf) {
            gp->slot_of[i].used = gp->slot_tick;
            return i;
        }
        if (gp->slot_of[i].used < gp->slot_of[pick].used) pick = i;
    }
    gp->slot_of[pick].buf = buf;
    gp->slot_of[pick].used = gp->slot_tick;
    return pick;
}

void mark_slot(uint8_t* rgba, int slot) {
    const uint32_t m = PS2_GPU_SLOT_MAGIC, s = static_cast<uint32_t>(slot);
    std::memcpy(rgba, &m, 4);
    std::memcpy(rgba + 4, &s, 4);
}

// copies giving picture line y (of oh) the image line line_of(y) from
// (sx, sy): consecutive lines in one copy; columns [0, cw) copied, the
// columns up to ow repeat column cw - 1 (the CPU loops' placement)
template <class F>
void slot_copies(std::vector<Dev::PicCopy>& out, int sx, int sy, uint32_t ow, uint32_t oh, uint32_t cw, F line_of) {
    out.clear();
    for (uint32_t y = 0; y < oh;) {
        const uint32_t l0 = line_of(y);
        uint32_t n = 1;
        while (y + n < oh && line_of(y + n) == l0 + n) ++n;
        out.push_back({sx, sy + static_cast<int>(l0), 0, static_cast<int>(y), cw, n});
        for (uint32_t x = cw; x < ow; ++x)
            out.push_back({sx + static_cast<int>(cw) - 1, sy + static_cast<int>(l0), static_cast<int>(x), static_cast<int>(y), 1u, n});
        y += n;
    }
}

// ---- DEC-199: panels laid over the picture (Ps2Gs.overlay) ----
// Put into the image the picture is read from, and that image as it was put
// back in the same submission: the game's buffer never holds them.
void overlay_ask(Ps2Gpu* gp, uint32_t w, uint32_t h, uint32_t img_w, uint32_t img_h) {
    gp->panels = 0;
    const Ps2Gs* gs = gp->gs;
    if (!gs || !gs->overlay) return;
    size_t words = 0;
    for (int i = 0; i < PS2_GS_OVERLAYS; ++i) {
        Ps2Gpu::PanelRect& p = gp->panel[gp->panels];
        if (!gs->overlay(gs->overlay_user, i, w, h, &p.px, &p.stride, p.r) || !p.r[2] || !p.r[3]) continue;
        p.at = words;
        words += size_t{p.r[2]} * p.r[3];
        ++gp->panels;
    }
    if (!gp->panels) {
        if (gp->panel_save) { // the last one is gone: its image too
            gp->dev->free_image(gp->panel_save);
            gp->panel_save = nullptr;
        }
        return;
    }
    if (gp->panel_save && (gp->panel_w != img_w || gp->panel_h != img_h)) {
        gp->dev->free_image(gp->panel_save);
        gp->panel_save = nullptr;
    }
    if (!gp->panel_save) gp->panel_save = gp->dev->make_image(img_w, img_h);
    gp->panel_w = img_w;
    gp->panel_h = img_h;
    uint32_t* st = gp->panel_save && words <= size_t{kDim} * kDim ? gp->dev->stage(ST_FB, size_t{kDim} * kDim) : nullptr;
    if (!st) { gp->panels = 0; return; }
    for (size_t i = 0; i < gp->panels; ++i) {
        const Ps2Gpu::PanelRect& p = gp->panel[i];
        for (uint32_t y = 0; y < p.r[3]; ++y) std::memcpy(st + p.at + size_t{y} * p.r[2], p.px + size_t{y} * p.stride, size_t{p.r[2]} * 4u);
    }
}
// recorded between begin and run; (x0, y0): the picture in the image
void overlay_put(Ps2Gpu* gp, Image* img, uint32_t x0, uint32_t y0) {
    for (size_t i = 0; i < gp->panels; ++i) {
        const Ps2Gpu::PanelRect& p = gp->panel[i];
        const int x = static_cast<int>(x0 + p.r[0]), y = static_cast<int>(y0 + p.r[1]);
        gp->dev->copy_image(img, gp->panel_save, x, y, p.r[2], p.r[3]);
    }
    for (size_t i = 0; i < gp->panels; ++i) {
        const Ps2Gpu::PanelRect& p = gp->panel[i];
        gp->dev->stage_to_image(ST_FB, p.at, p.r[2], img, static_cast<int>(x0 + p.r[0]), static_cast<int>(y0 + p.r[1]), p.r[2], p.r[3]);
    }
}
void overlay_take(Ps2Gpu* gp, Image* img, uint32_t x0, uint32_t y0) {
    for (size_t i = 0; i < gp->panels; ++i) {
        const Ps2Gpu::PanelRect& p = gp->panel[i];
        gp->dev->copy_image(gp->panel_save, img, static_cast<int>(x0 + p.r[0]), static_cast<int>(y0 + p.r[1]), p.r[2], p.r[3]);
    }
}

int native_picture(Ps2Gpu* gp, const Ps2GsPicture* pic, uint32_t rows, uint8_t* rgba, size_t max_pixels, uint32_t* w, uint32_t* h) {
    draw_pending(gp);
    if (gp->rep_compact) compact_reps(gp); // DEC-096 (nothing pending now)
    if (!pic->fbw || pic->dbx + pic->w > pic->fbw * 64u || pic->dby + rows > kDim) return 0;
    const Rect r{static_cast<int>(pic->dbx), static_cast<int>(pic->dby), static_cast<int>(pic->dbx + pic->w - 1u),
                 static_cast<int>(pic->dby + rows - 1u)};
    Target* t = nullptr;
    for (auto& u : gp->targets)
        if (!u->z && u->bp == pic->fbp && u->bw == pic->fbw) t = u.get();
    if (!t || !t->valid.contains(r)) return 0;
    regain(gp, *t); // DEC-160
    *w = pic->w;
    *h = pic->h;
    if (!rgba) return 1;
    if (size_t{pic->w} * pic->h > max_pixels) return 0;
    Dev* d = gp->dev;
    const uint32_t px0 = pic->dbx, py0 = pic->dby;
    overlay_ask(gp, pic->w, rows, kDim, kDim); // DEC-199
    if (use_slots(gp, rgba)) { // DEC-151
        const int slot = slot_for(gp, rgba);
        slot_copies(gp->slot_copies, r.x0, r.y0, pic->w, pic->h, pic->w,
                    [pic](uint32_t y) { return pic->halve ? (y < pic->low ? 0u : (y - pic->low) / 2u) : y; });
        d->begin();
        overlay_put(gp, t->img, px0, py0);
        const bool made = d->picture_slot(slot, t->img, pic->w, pic->h, gp->slot_copies.data(), gp->slot_copies.size());
        overlay_take(gp, t->img, px0, py0);
        if (made) {
            if (!d->run_async()) return 0;
            ++gp->stats.direct_pictures;
            mark_slot(rgba, slot);
            return 1;
        }
        if (!d->run()) return 0; // (nothing recorded) read back as before
    }
    if (!d->stage(ST_READ, size_t{pic->w} * rows)) return 0;
    d->begin();
    overlay_put(gp, t->img, px0, py0);
    d->image_to_stage(t->img, r.x0, r.y0, pic->w, rows, ST_READ, 0, pic->w);
    overlay_take(gp, t->img, px0, py0);
    if (!d->run()) return 0;
    ++gp->stats.direct_pictures;
    const uint32_t* src = d->stage(ST_READ, size_t{pic->w} * rows);
    // same lines as ps2_gs_display_field: halve mode shows buffer line
    // (y - low) / 2 on picture line y (the top line repeats line 0); bytes
    // R, G, B and A = 255 in memory order (PSMCT24: the 4th byte replaced)
    for (uint32_t y = 0; y < pic->h; ++y) {
        const uint32_t row = pic->halve ? (y < pic->low ? 0u : (y - pic->low) / 2u) : y;
        const uint32_t* s = src + size_t{row} * pic->w;
        uint8_t* o = rgba + size_t{y} * pic->w * 4u;
        for (uint32_t x = 0; x < pic->w; ++x) {
            const uint32_t p = s[x];
            o[4 * x] = static_cast<uint8_t>(p);
            o[4 * x + 1] = static_cast<uint8_t>(p >> 8);
            o[4 * x + 2] = static_cast<uint8_t>(p >> 16);
            o[4 * x + 3] = 255;
        }
    }
    return 1;
}

void end_scenes(Ps2Gpu* gp); // DEC-198, below
int on_picture(void* user, const Ps2GsPicture* pic, uint8_t* rgba, size_t max_pixels, uint32_t* w, uint32_t* h) {
    auto* gp = static_cast<Ps2Gpu*>(user);
    Ctx ctx(gp);
    if (rgba) ++gp->pictures;
    // native resolution: the scale that draws this picture at its size on
    // the screen (the game's own picture size: 512 or 640 wide, 448 lines)
    if (uint64_t no = gp->native_out.load(std::memory_order_relaxed); no && pic->w && pic->h)
        native_scale(gp, static_cast<uint32_t>(no), static_cast<uint32_t>(no >> 32), pic->w, pic->h);
    apply_scale(gp);
    if ((pic->psm != PS2_PSMCT32 && pic->psm != PS2_PSMCT24) || !pic->w || !pic->h) return 0;
    const uint32_t rows = pic->halve ? (pic->h + 1u) / 2u : pic->h; // buffer lines shown
    if (!gp->hd_on()) return native_picture(gp, pic, rows, rgba, max_pixels, w, h);
    // DEC-094 (before DEC-125 the caller did it): the pending primitives
    // drawn and the blocks of the shown buffer in local memory
    if (pic->fbw && pic->dbx + pic->w <= pic->fbw * 64u && pic->dby + rows <= 2048u) {
        const uint32_t bp = pic->fbp * 32u;
        flush_shown(gp, bp + pic->dby / 32u * pic->fbw * 32u, bp + ((pic->dby + rows - 1u) / 32u + 1u) * pic->fbw * 32u);
    } else {
        draw_pending(gp);
        resolve_all(gp);
    }
    if (gp->rep_compact) compact_reps(gp); // DEC-096 (the display's flush left nothing pending)
    // field pictures: a buffer line is two picture lines
    const Scale sx = gp->scx, sy = pic->halve ? make_scale(2u * gp->scy.n, gp->scy.d) : gp->scy;
    if (pic->dbx + pic->w > pic->fbw * 64u || pic->dby + rows > kHdLines) return 0;
    HdTarget* t = hd_get(gp, pic->fbp, pic->fbw, false, sx, sy);
    if (!t) return 0;
    if (gp->scenes) end_scenes(gp);
    t->display = true;
    t->shown_rows = std::min(t->rows(), (pic->dby + rows + 31u) / 32u);
    const uint32_t ow = gp->scx.up(pic->w), oh = gp->scy.up(pic->h);
    *w = ow;
    *h = oh;
    if (!rgba) return 1;
    if (size_t{ow} * oh > max_pixels) return 0;
    const uint32_t ix = sx.up(pic->dbx), iy = sy.up(pic->dby);
    const uint32_t iw = sx.up(pic->dbx + pic->w) - ix, ih = sy.up(pic->dby + rows) - iy; // region of the larger image read
    const bool slots = use_slots(gp, rgba);
    overlay_ask(gp, ow, ih, sx.up(t->w1), sy.up(t->h1)); // DEC-199 (ih: an image line per picture line, but in rounding)
    if (!slots && !gp->dev->stage(ST_READ, size_t{iw} * ih)) return 0;
    gp->dev->begin();
    uint32_t staged = 0;
    Rect r{static_cast<int>(pic->dbx), static_cast<int>(pic->dby), static_cast<int>(pic->dbx + pic->w - 1u), static_cast<int>(pic->dby + rows - 1u)};
    uint64_t before = gp->hd_stats.pages_refreshed;
    record_refresh(gp, *t, r, staged);
    gp->hd_stats.pages_at_picture += gp->hd_stats.pages_refreshed - before;
    if (slots) { // DEC-151: same placement as the loop below, on the GPU
        const int slot = slot_for(gp, rgba);
        const uint32_t shift = pic->halve ? gp->scy.up(pic->low) : 0u;
        slot_copies(gp->slot_copies, static_cast<int>(ix), static_cast<int>(iy), ow, oh, std::min(ow, iw), [shift, ih](uint32_t y) {
            const uint32_t line = y < shift ? 0u : y - shift;
            return line < ih ? line : ih - 1u;
        });
        overlay_put(gp, t->img, ix, iy);
        const bool made = gp->dev->picture_slot(slot, t->img, ow, oh, gp->slot_copies.data(), gp->slot_copies.size());
        overlay_take(gp, t->img, ix, iy);
        if (made) {
            if (!gp->dev->run_async()) {
                std::fill(t->valid.begin(), t->valid.end(), 0);
                return 0;
            }
            ++gp->hd_stats.pictures;
            mark_slot(rgba, slot);
            return 1;
        }
        if (!gp->dev->run()) { // the refresh recorded; read back as before
            std::fill(t->valid.begin(), t->valid.end(), 0);
            return 0;
        }
        if (!gp->dev->stage(ST_READ, size_t{iw} * ih)) return 0;
        gp->dev->begin();
    }
    overlay_put(gp, t->img, ix, iy);
    gp->dev->image_to_stage(t->img, static_cast<int>(ix), static_cast<int>(iy), iw, ih, ST_READ, 0, iw);
    overlay_take(gp, t->img, ix, iy);
    if (!gp->dev->run()) {
        std::fill(t->valid.begin(), t->valid.end(), 0);
        return 0;
    }
    ++gp->hd_stats.pictures;
    // same placement as ps2_gs_display_field, n output lines per picture line:
    // halve mode shows buffer line (y - low) / 2 on picture line y, so output
    // line Y shows image line Y - low * n (the top lines repeat line 0)
    const uint32_t* src = gp->dev->stage(ST_READ, size_t{iw} * ih);
    const uint32_t shift = pic->halve ? gp->scy.up(pic->low) : 0u;
    for (uint32_t y = 0; y < oh; ++y) {
        uint32_t line = y < shift ? 0u : y - shift;
        if (line >= ih) line = ih - 1u;
        const uint32_t* s = src + size_t{line} * iw;
        uint8_t* o = rgba + size_t{y} * ow * 4u;
        const uint32_t cw = std::min(ow, iw); // native resolution: the last column may repeat (rounding)
        // R G B A bytes in memory order: the stored word with A = 255, a
        // word at a time (little-endian hosts; byte by byte otherwise)
        if constexpr (std::endian::native == std::endian::little) {
            for (uint32_t x = 0; x < ow; ++x) {
                uint32_t p = s[x < cw ? x : cw - 1u] | 0xff000000u;
                std::memcpy(o + 4u * x, &p, 4);
            }
        } else {
            for (uint32_t x = 0; x < ow; ++x) {
                uint32_t p = s[x < cw ? x : cw - 1u];
                o[4 * x] = static_cast<uint8_t>(p);
                o[4 * x + 1] = static_cast<uint8_t>(p >> 8);
                o[4 * x + 2] = static_cast<uint8_t>(p >> 16);
                o[4 * x + 3] = 255;
            }
        }
    }
    return 1;
}

void reset_pending(Ps2Gpu* gp) {
    gp->same.state = 0;
    for (uint32_t q : gp->tex_pages) gp->tex_page[q] = 0;
    gp->tex_pages.clear();
    gp->cluts.clear();
    gp->verts.clear();
    gp->prims.clear();
    gp->groups.clear();
    for (uint32_t t : gp->tiles_used) {
        gp->layer_tiles[t].box.clear();
        gp->layer_tiles[t].ref.clear();
    }
    gp->tiles_used.clear();
    gp->prim_layer.clear();
    gp->prim_inside.clear();
    gp->prim_obox.clear();
    gp->hw_no = 0;
    gp->prim_hw.clear();
    gp->prim_hdmode.clear();
    gp->hdmode_count = 0;
    for (uint32_t t : gp->tiles_touched) gp->tile_tris[t].clear(); // DEC-126
    gp->tiles_touched.clear();
    gp->batch_tiled = false;
    gp->batch_native = false;
    gp->layer_shapes.clear(); // DEC-123
    gp->shape_seen.clear();
    gp->layers = 0;
    gp->area = Rect{};
    gp->uses_z = gp->writes_z = false;
    gp->uses_tex = false;
}

} // namespace

extern "C" {

const char* ps2_gpu_api_name(Ps2GpuApi api) {
    switch (api) {
    case PS2_GPU_VULKAN: return "vulkan";
    case PS2_GPU_OPENGL: return "opengl";
    case PS2_GPU_D3D11: return "direct3d11";
    default: return "?";
    }
}

int ps2_gpu_api_built(Ps2GpuApi api) {
    switch (api) {
#ifdef PS2_GPU_HAVE_VULKAN
    case PS2_GPU_VULKAN: return 1;
#endif
#ifdef PS2_GPU_HAVE_OPENGL
    case PS2_GPU_OPENGL: return 1;
#endif
#ifdef PS2_GPU_HAVE_D3D11
    case PS2_GPU_D3D11: return 1;
#endif
    default: return 0;
    }
}

Ps2Gpu* ps2_gpu_create(const Ps2GpuOptions* opt, char* err, size_t err_size) {
    auto set_err = [&](const char* m) { if (err && err_size) std::snprintf(err, err_size, "%s", m); };
    DevOptions o{opt ? opt->prefer_software : 0, opt ? opt->validation : 0, opt ? opt->no_interlock : 0};
    const Ps2GpuApi api = opt ? opt->api : PS2_GPU_VULKAN;
    if (!ps2_gpu_api_built(api)) { set_err("renderer not built in this version"); return nullptr; }
    Dev* d = nullptr;
    switch (api) {
#ifdef PS2_GPU_HAVE_VULKAN
    case PS2_GPU_VULKAN: d = make_vulkan(o, err, err_size); break;
#endif
#ifdef PS2_GPU_HAVE_OPENGL
    case PS2_GPU_OPENGL: d = make_opengl(o, err, err_size); break;
#endif
#ifdef PS2_GPU_HAVE_D3D11
    case PS2_GPU_D3D11: d = make_d3d11(o, err, err_size); break;
#endif
    default: break;
    }
    if (!d) return nullptr;
    if (opt && opt->no_software) { // DEC-174
        // PS2_GPU_AS_SOFTWARE=<renderer>: its device counted as a software one (tests of the order)
        const char* as = std::getenv("PS2_GPU_AS_SOFTWARE");
        if (d->kind() == 1 || (as && std::strcmp(as, ps2_gpu_api_name(api)) == 0)) {
            const std::string m = std::string(d->name()) + " is a software device";
            set_err(m.c_str());
            delete d;
            return nullptr;
        }
    }
    auto* gp = new Ps2Gpu();
    gp->dev = d;
    gp->api = api;
    gp->hd_textures = opt && opt->hd_textures;
    gp->scene_on = !(std::getenv("PS2_GPU_SCENE") && std::strcmp(std::getenv("PS2_GPU_SCENE"), "0") == 0);
    Ctx ctx(gp);
    gp->interlock = d->interlock();
    gp->native_ok = d->native(); // DEC-146
    gp->blend_ok = d->blend();   // DEC-154
    gp->blend_factor = d->blend_factor(); // ISSUE-150
    gp->variants = d->variants() && !gp->interlock; // DEC-171
    gp->hw_on = gp->variants && d->hw(); // DEC-172
    if (d->one_pass() || gp->variants) gp->native_ok = gp->blend_ok = false; // DEC-170, DEC-171: no batch cut for them
    // DEC-159: PS2_GPU_LAZY_LO=0 draws the shown buffers at the console's resolution too (comparisons)
    gp->lazy_lo = d->lazy_lo() && !(std::getenv("PS2_GPU_LAZY_LO") && std::strcmp(std::getenv("PS2_GPU_LAZY_LO"), "0") == 0);
    // DEC-173: PS2_GPU_PICK=0: larger images taken back by copies (comparisons)
    gp->pick_pass = !(std::getenv("PS2_GPU_PICK") && std::strcmp(std::getenv("PS2_GPU_PICK"), "0") == 0);
    // DEC-160: PS2_GPU_COPY=0 leaves local copies to the GS (local memory, after a read back)
    gp->gpu_copies = d->lazy_lo() && !(std::getenv("PS2_GPU_COPY") && std::strcmp(std::getenv("PS2_GPU_COPY"), "0") == 0);
    if (const char* k = std::getenv("PS2_GPU_SAME_STATE")) gp->same_on = std::strcmp(k, "0") != 0; // DEC-185
    if (const char* k = std::getenv("PS2_GPU_KEEP_PAGES")) gp->keep_pages = std::strcmp(k, "0") != 0; // DEC-184
    gp->page_check = std::getenv("PS2_GPU_PAGE_CHECK") && std::strcmp(std::getenv("PS2_GPU_PAGE_CHECK"), "0") != 0; // DEC-179
    gp->gpu_vram = !(std::getenv("PS2_GPU_VRAM") && std::strcmp(std::getenv("PS2_GPU_VRAM"), "0") == 0);
    if (const char* bp = std::getenv("PS2_GPU_BATCH")) gp->batch_prims = static_cast<size_t>(std::strtoul(bp, nullptr, 10));
    if (const char* tv = std::getenv("PS2_GPU_TILES"); tv && std::strcmp(tv, "1") == 0) { // DEC-126 (test)
        // said in the journal: a measurement without it cannot tell whether the mode ran
        if (!gp->interlock && d->tiles()) {
            gp->tiles_mode = true;
            gp->tile_tris.resize(size_t{kTileGrid} * kTileGrid);
            std::fprintf(stderr, "ps2_gpu: PS2_GPU_TILES=1: tiled compute rendering on (DEC-126)\n");
            // the tile pass keeps its own copy of the Z buffer: the native
            // draw (DEC-146) is not mixed with this test mode
            gp->native_ok = false;
        } else {
            std::fprintf(stderr, "ps2_gpu: PS2_GPU_TILES=1 ignored: %s\n",
                         gp->interlock ? "pixel interlock present (not needed)" : "this API has no tile pass (Vulkan only)");
        }
    }
    gp->light_on = d->light() && !gp->tiles_mode; // DEC-155 (the tile pass decodes local memory itself)
    if (gp->light_on) {
        gp->lpage_gen.assign(kPages, 0);
        gp->lpage_hash.assign(kPages, 0);
        gp->lpage_hashed.assign(kPages, UINT64_MAX);
    }
    gp->max_dim = d->max_dim();
    gp->max_viewport = d->max_viewport();
    gp->rep_max_words = std::min(kRepMaxWords, d->max_storage() / 4u);
    gp->zb = d->make_image(kDim, kDim);
    // every binding holds a buffer from the start
    bool ok = gp->zb && d->ensure(B_VERT, 64 * 1024) && d->ensure(B_PRIM, 64 * 1024) &&
              d->ensure(B_VRAM, PS2_GS_VRAM_BYTES + Dev::kVramMaskBlocks * 256u) && // DEC-160: word masks after local memory
              d->ensure(B_CLUT, sizeof(uint16_t) * 512) && d->ensure(B_REP, 16) &&
              d->stage(ST_FB, size_t{kDim} * kDim) && d->stage(ST_ZB, size_t{kDim} * kDim) &&
              d->stage(ST_REFRESH, size_t{kPages} * 2048u);
    if (!ok) { set_err("renderer resource creation failed"); ps2_gpu_destroy(gp); return nullptr; }
    return gp;
}

void ps2_gpu_destroy(Ps2Gpu* gp) {
    if (!gp) return;
    if (gp->naming_file) std::fclose(gp->naming_file);
    up_stop(gp);
    gp->tcache.reset(); // its workers read the pack, which the caller closes after this
    if (gp->dev) {
        gp->dev->acquire();
        for (auto& h : gp->hd) gp->dev->free_image(h->img);
        gp->dev->free_image(gp->hd_src);
        gp->dev->free_image(gp->pick); // DEC-159
        if (gp->panel_save) gp->dev->free_image(gp->panel_save); // DEC-199
        for (auto& t : gp->targets) gp->dev->free_image(t->img);
        gp->dev->free_image(gp->zb);
        gp->dev->release();
        delete gp->dev;
    }
    delete gp;
}

void ps2_gpu_attach(Ps2Gpu* gp, Ps2Gs* gs) {
    gp->gs = gs;
    mark_written(gp, 0, kBlocks); // another local memory (DEC-179)
    gs->prim = on_prim;
    gs->flush = on_flush;
    gs->flush_blocks = on_flush_blocks;
    gs->writes = on_writes;
    gs->touches = on_touches;
    gs->picture = on_picture;
    gs->changed = on_changed;
    gs->copy_dest = on_copy_dest;
    gs->local_copy = on_local_copy; // DEC-160
    gs->host_pages = on_host_pages;
    gs->read_rect = on_read_rect; // DEC-166
    gs->user = gp;
}

} // extern "C"

namespace {

// DEC-154: the layers of the larger image. A layer whose primitives all have
// a blend mode goes to the device's blending, with the next such layers, in
// one rendering: the layer order is a valid primitive order (two primitives
// that share a sample are in two layers, the earlier one lower) and the
// device blends the primitives of one rendering in that order. The other
// layers keep the layered draw. A layer with both kinds: its primitives do
// not overlap, so each part is drawn apart.
void draw_hd_blend(Ps2Gpu* gp, const Pass& p) {
    Dev* d = gp->dev;
    std::vector<BlendRun> runs;
    std::vector<Group> layers;
    auto put_runs = [&] {
        if (runs.empty()) return;
        d->draw_blend(p, runs.data(), runs.size());
        ++gp->stats.hd_blend_draws;
        runs.clear();
    };
    auto put_layers = [&] {
        if (layers.empty()) return;
        d->draw(p, layers.data(), layers.size());
        layers.clear();
    };
    auto add_run = [&](uint32_t first, uint32_t count, uint32_t mode) {
        if (!runs.empty() && runs.back().mode == mode && runs.back().first + runs.back().count == first) runs.back().count += count;
        else runs.push_back({first, count, mode});
    };
    for (const Group& g : gp->groups) {
        const uint32_t end = g.first + g.count;
        uint32_t with = 0, without = 0;
        for (uint32_t v = g.first; v < end; ++v) (gp->prim_hdmode[gp->verts[v].pid] >= 0 ? with : without) += 1;
        if (!with) {
            put_runs();
            layers.push_back(g);
            continue;
        }
        put_layers(); // the layers before this one first
        for (uint32_t v = g.first; v < end; ++v) {
            const int m = gp->prim_hdmode[gp->verts[v].pid];
            if (m >= 0) add_run(v, 1, static_cast<uint32_t>(m));
        }
        if (!without) continue;
        put_runs();
        for (uint32_t v = g.first; v < end;) { // the other primitives of this layer, by runs of vertices
            if (gp->prim_hdmode[gp->verts[v].pid] >= 0) { ++v; continue; }
            uint32_t e = v;
            while (e < end && gp->prim_hdmode[gp->verts[e].pid] < 0) ++e;
            layers.push_back({v, e - v});
            put_layers();
            v = e;
        }
    }
    put_runs();
    put_layers();
    gp->stats.hd_blend_prims += gp->hdmode_count;
}

// Draws the pending primitives into the GPU images of their buffers
// (DEC-086: local memory is not updated here, see resolve).
// ---- DEC-155: decoded textures --------------------------------------------
// Primitives that read a decoded copy of their texture (both passes, every
// kind of draw): textured from local memory (not a pack replacement nor the
// larger copy of a shown buffer), texel coordinates inside the texture
// (REGION modes only when their bounds are). The copy is decoded by the
// device once, then again only when the contents of a page it reads change.
constexpr uint32_t kLightSlots = 1024;
constexpr uint64_t kLightBudget = 96ull << 20; // device memory of the decoded textures

bool light_eligible(const PrimRec& p) {
    if (!(p.flags & F_TEX) || (p.hd & 0x80000000u) || p.rep_wh) return false;
    const uint32_t tw = (p.t0 >> 26) & 15u, th = p.t1 & 15u;
    if (tw > 10u || th > 10u) return false;
    const uint32_t wms = p.c0 & 3u, wmt = (p.c0 >> 2) & 3u;
    const uint32_t minu = (p.c0 >> 4) & 1023u, maxu = (p.c0 >> 14) & 1023u, minv = p.c1 & 1023u, maxv = (p.c1 >> 10) & 1023u;
    // REGION_CLAMP: inside [min, max]; REGION_REPEAT: (c & min) | max
    if (wms >= 2u && ((wms == 2u ? std::max(minu, maxu) : (minu | maxu)) >> tw)) return false;
    if (wmt >= 2u && ((wmt == 2u ? std::max(minv, maxv) : (minv | maxv)) >> th)) return false;
    return true;
}

uint64_t light_key(uint32_t t0, uint32_t t1, uint32_t texa, uint64_t clut) {
    return fnv(&clut, 8, fnv(&texa, 4, fnv(&t1, 4, fnv(&t0, 4))));
}

// ISSUE-155: this flush takes page q from what the GPU drew (to_vram): local
// memory is out of date there, its contents say nothing about the texture
bool light_gpu_page(const Ps2Gpu* gp, uint32_t q) {
    for (const auto& p : gp->vram_pages)
        if (p.word / 2048u == q) return true;
    return false;
}

// Hash of the pages a texture reads, each page hashed once per change.
uint64_t light_content(Ps2Gpu* gp, uint32_t lo, uint32_t n) {
    uint64_t h = 0x9e3779b97f4a7c15ull ^ n;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t q = (lo + i) % kPages;
        if (light_gpu_page(gp, q)) return ++gp->light_unknown; // equal to no other
        if (gp->lpage_hashed[q] != gp->lpage_gen[q]) {
            const uint64_t* w = reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(gp->gs->vram) + size_t{q} * 8192u);
            uint64_t a = 0x243f6a8885a308d3ull, b = 0x13198a2e03707344ull;
            for (uint32_t k = 0; k < 1024; k += 2) {
                a = (a ^ w[k]) * 0x9fb21c651e98df25ull;
                b = (b ^ w[k + 1]) * 0xc2b2ae3d27d4eb4full;
                a ^= a >> 29;
                b ^= b >> 31;
            }
            gp->lpage_hash[q] = a ^ (b * 0x165667b19e3779f9ull);
            gp->lpage_hashed[q] = gp->gs->trx_active ? UINT64_MAX : gp->lpage_gen[q]; // ISSUE-155
        }
        h = (h ^ gp->lpage_hash[q]) * 0x100000001b3ull;
        h ^= h >> 32;
    }
    return h;
}

uint32_t light_slot(Ps2Gpu* gp, const PrimRec& p) {
    Dev* d = gp->dev;
    const uint32_t psm = (p.t0 >> 20) & 63u, tw = (p.t0 >> 26) & 15u, th = p.t1 & 15u;
    const bool pal = psm == PS2_PSMT8 || psm == PS2_PSMT4 || psm == PS2_PSMT8H || psm == PS2_PSMT4HL || psm == PS2_PSMT4HH;
    const uint32_t t1 = p.t1 & 0xff9fu; // TH, TCC, CPSM, CSA (not TFX nor the filter)
    uint64_t ch = 0;
    if (pal) {
        if (gp->light_clut_hash.size() <= p.clut) gp->light_clut_hash.resize(p.clut + 1u, 0);
        uint64_t& h = gp->light_clut_hash[p.clut];
        if (!h) h = fnv(gp->cluts.data() + size_t{p.clut} * 512u, 1024) | 1u;
        ch = h;
    }
    const uint64_t key = light_key(p.t0, t1, p.texa, ch);
    BlockRange br = texture_blocks(psm, p.t0 & 0x3fffu, (p.t0 >> 14) & 63u, (1u << tw) - 1u, (1u << th) - 1u);
    uint32_t lo = br.lo / 32u, n = (br.hi - 1u) / 32u - lo + 1u;
    if (n >= kPages) { lo = 0; n = kPages; }
    // ISSUE-155: a transfer counts when it starts and writes until it ends:
    // meanwhile what is decoded holds for this flush only
    const uint64_t seen = gp->gs->trx_active ? 0u : gp->lgen;
    auto it = gp->light_of.find(key);
    uint32_t slot = UINT32_MAX;
    if (it != gp->light_of.end()) {
        Ps2Gpu::LightTex& e = gp->light[it->second];
        if (e.t0 == p.t0 && e.t1 == t1 && e.texa == p.texa && e.clut == ch) slot = it->second;
    }
    if (slot != UINT32_MAX) {
        Ps2Gpu::LightTex& e = gp->light[slot];
        if (e.redecodes > 3 && !gp->hw_on) return UINT32_MAX; // (DEC-172: decoding costs less than the slower program)
        bool stale = false;
        for (uint32_t i = 0; i < e.n && !stale; ++i) stale = gp->lpage_gen[(e.lo + i) % kPages] > e.stamp;
        // pages written again: decoded again only if their contents changed
        if (stale && light_content(gp, e.lo, e.n) == e.content) {
            e.stamp = seen;
            stale = false;
        }
        if (!stale) { e.used = gp->light_flush; return slot; }
        if (e.used == gp->light_flush) return UINT32_MAX; // already read this flush as it was
        ++e.redecodes;
    } else {
        // a free slot, else the one read least recently (not this flush)
        const uint32_t bytes = (4u << tw) << th;
        auto take = [&]() -> uint32_t {
            if (gp->light.size() < kLightSlots && gp->light_bytes + bytes <= kLightBudget) {
                gp->light.emplace_back();
                return static_cast<uint32_t>(gp->light.size() - 1u);
            }
            uint32_t best = UINT32_MAX;
            for (uint32_t i = 0; i < gp->light.size(); ++i) {
                const auto& e = gp->light[i];
                if (e.used == gp->light_flush && e.live) continue;
                if (!e.live) { best = i; break; }
                if (best == UINT32_MAX || e.used < gp->light[best].used) best = i;
            }
            return best;
        };
        // light_bytes counts the images made, also those of slots no longer
        // live: it is what the device holds
        auto forget = [&](Ps2Gpu::LightTex& e) {
            if (e.live) gp->light_of.erase(light_key(e.t0, e.t1, e.texa, e.clut));
            e.live = false;
        };
        slot = take();
        if (slot == UINT32_MAX) return UINT32_MAX;
        // a slot taken back is remade at the new size, maybe larger: the
        // least recently read ones are given back until it fits the budget
        while (gp->light_bytes - gp->light[slot].bytes + bytes > kLightBudget) {
            uint32_t old = UINT32_MAX;
            for (uint32_t i = 0; i < gp->light.size(); ++i) {
                const auto& e = gp->light[i];
                if (i == slot || e.bytes <= 4u || (e.live && e.used == gp->light_flush)) continue;
                if (old == UINT32_MAX || e.used < gp->light[old].used) old = i;
            }
            if (old == UINT32_MAX) return UINT32_MAX; // all read by this flush: this one stays undecoded
            Ps2Gpu::LightTex& o = gp->light[old];
            forget(o);
            if (!d->tex_make(old, 1, 1)) return UINT32_MAX;
            gp->light_bytes -= o.bytes - 4u;
            o.bytes = 4u;
        }
        Ps2Gpu::LightTex& e = gp->light[slot];
        forget(e);
        gp->light_bytes -= e.bytes;
        e.bytes = 0;
        if (!d->tex_make(slot, 1u << tw, 1u << th)) return UINT32_MAX;
        e = Ps2Gpu::LightTex{};
        e.t0 = p.t0;
        e.t1 = t1;
        e.texa = p.texa;
        e.clut = ch;
        e.bytes = bytes;
        e.live = true;
        gp->light_bytes += bytes;
        gp->light_of[key] = slot;
    }
    Ps2Gpu::LightTex& e = gp->light[slot];
    e.lo = lo;
    e.n = n;
    e.stamp = seen;
    e.content = light_content(gp, lo, n);
    e.used = gp->light_flush;
    gp->light_decode.push_back({slot, p.t0, p.t1, p.texa, p.clut});
    ++gp->stats.light_decodes;
    return slot;
}

// Before the primitives are sent (and before begin(): slots made then).
void light_prepare(Ps2Gpu* gp) {
    gp->light_decode.clear();
    if (!gp->light_on || !gp->uses_tex) return;
    ++gp->light_flush;
    gp->light_clut_hash.clear();
    uint64_t n = 0;
    // DEC-184: neighbouring primitives nearly always read the same texture: a
    // slot found this flush stays right until its end (nothing writes local
    // memory meanwhile, and a slot in use is not taken back)
    const PrimRec* last = nullptr;
    for (PrimRec& p : gp->prims) {
        if (p.ltex == kNoLight || !light_eligible(p)) p.ltex = UINT32_MAX;
        else if (last && last->t0 == p.t0 && !((last->t1 ^ p.t1) & 0xff9fu) && last->texa == p.texa && last->clut == p.clut) p.ltex = last->ltex;
        else {
            p.ltex = light_slot(gp, p);
            last = p.ltex != UINT32_MAX ? &p : nullptr;
        }
        n += p.ltex != UINT32_MAX;
    }
    gp->stats.light_prims += n;
}

// DEC-198: this flush covers at least half of the shown picture (hf) with a
// texture that is another buffer kept on the GPU, as large as the area drawn:
// the picture was drawn there. That buffer is drawn at the larger size from
// now on (start_scene, once this flush is submitted). A local copy of a
// shown buffer (HdTarget.copy, DEC-160) is not one.
void find_scene(Ps2Gpu* gp, const HdTarget& hf, const Target& ft, const Rect& r) {
    if (!gp->scene_on || size_t{r.w()} * r.h() * 2u < size_t{hf.w1} * hf.shown_rows * 32u) return;
    for (const PrimRec& p : gp->prims) {
        if (!(p.flags & F_TEX)) continue;
        const uint32_t tbp = p.t0 & 0x3fffu, tbw = (p.t0 >> 14) & 63u, psm = (p.t0 >> 20) & 63u;
        if ((psm != PS2_PSMCT32 && psm != PS2_PSMCT24) || tbp % 32u) continue;
        for (const auto& u : gp->targets) {
            if (u.get() == &ft || u->z || u->bp * 32u != tbp || u->bw != tbw || u->pending().empty()) continue;
            const Rect have = u->pending();
            if (have.w() * 4u < r.w() * 3u || have.h() * 4u < r.h() * 3u) continue;
            const HdTarget* k = hd_find(gp, u->bp, u->bw, false);
            if (k && (k->copy || k->display)) continue;
            gp->promote.bp = u->bp;
            gp->promote.bw = u->bw;
            gp->promote.rows = static_cast<uint32_t>(have.y1) / 32u + 1u;
            gp->promote.sx = hf.sx;
            gp->promote.sy = hf.sy;
            gp->promote.on = true;
            return;
        }
    }
}
void start_scene(Ps2Gpu* gp) {
    gp->promote.on = false;
    HdTarget* h = hd_get(gp, gp->promote.bp, gp->promote.bw, false, gp->promote.sx, gp->promote.sy);
    if (!h || h->display) return;
    h->scene = true;
    h->copy = false;
    h->copy_rows = std::min(h->rows(), gp->promote.rows);
    h->scene_at = gp->pictures;
    std::fill(h->valid.begin(), h->valid.end(), 0); // filled from local memory by the next draw there
    if (gp->scenes++ == 0) std::fprintf(stderr, "ps2_gpu: pictures drawn in buffer %x then copied: drawn at the larger size there too (DEC-198)\n", h->bp);
}
// a scene buffer not read any more: back to the console's resolution only
void end_scenes(Ps2Gpu* gp) {
    for (auto& h : gp->hd)
        if (h->scene && gp->pictures - h->scene_at > 120u) {
            before_hd_drop(gp, *h);
            h->scene = false;
            std::fill(h->valid.begin(), h->valid.end(), 0);
        }
}

void draw_pending(Ps2Gpu* gp) {
    if (gp->prims.empty() || !gp->gs) { reset_pending(gp); return; }
    const bool tiled = gp->batch_tiled, native = gp->batch_native;
    if (!gp->interlock && !tiled && !native && !gp->variants) order_layers(gp);
    // DEC-126: the scale changed within a tiled batch (no larger pass for it):
    // the larger images are remade from local memory later
    if (tiled && gp->hd_on()) drop_hd(gp);
    Dev* d = gp->dev;
    ++gp->stats.flushes;
    const Rect r = gp->area;
    const uint32_t fbp = gp->fbp * 32u, zbp = gp->zbp * 32u; // FBP/ZBP count 2048-word pages = 32 blocks
    Target* ft = get_target(gp, gp->fbp, gp->fbw, false, nullptr);
    Target* zt = gp->uses_z ? get_target(gp, gp->zbp, gp->fbw, true, ft) : nullptr;
    if (!ft || (gp->uses_z && !zt)) { reset_pending(gp); return; }
    regain(gp, *ft); // DEC-160
    if (zt) regain(gp, *zt);
    // another buffer kept on the GPU over the same local memory (aliasing):
    // back to local memory and forgotten, then read again from there
    const BlockRange fblk = target_blocks(fbp, gp->fbw, r), zblk = target_blocks(zbp, gp->fbw, r);
    for (auto& u : gp->targets) {
        if (u.get() == ft || u.get() == zt || u->valid.empty()) continue;
        BlockRange ur = target_range(*u, u->valid);
        if (overlaps(ur, fblk) || (zt && overlaps(ur, zblk))) {
            resolve(gp, *u);
            u->valid = Rect{};
        }
    }
    // the area must be in the images: what they do not hold yet comes from
    // local memory (after their own drawing went back there)
    Rect fg, zg;
    auto prepare = [&](Target* tg, Rect& g) {
        if (tg->valid.contains(r)) return;
        resolve(gp, *tg);
        g = r;
        if (!tg->valid.empty()) g.add(tg->valid);
        g = whole_blocks(g);
        tg->valid = g; // (its pixels: fetch, below)
    };
    prepare(ft, fg);
    if (zt) prepare(zt, zg); // Z width = FBW (to confirm)

    if (gp->rep_uploaded < gp->rep_data.size()) { // replacements loaded since the last flush (DEC-073)
        bool rep_grown = false;
        // ISSUE-120: the whole room at once, so the buffer never grows
        // (each growth sent every replacement again: a hitch)
        if (!d->ensure(B_REP, gp->rep_max_words * 4, &rep_grown)) {
            if (!fg.empty()) ft->valid = Rect{}; // not sent to its image
            if (!zg.empty()) zt->valid = Rect{};
            reset_pending(gp);
            return;
        }
        if (rep_grown) gp->rep_uploaded = 0;
        d->upload(B_REP, gp->rep_uploaded * 4, gp->rep_data.data() + gp->rep_uploaded, (gp->rep_data.size() - gp->rep_uploaded) * 4);
        gp->rep_uploaded = gp->rep_data.size();
    }
    // internal resolution: drawn a second time into the larger images of a
    // shown frame buffer and its Z buffer, when the area fits in them
    apply_scale(gp);
    HdTarget *hf = nullptr, *hz = nullptr;
    if (gp->hd_on()) {
        hf = hd_find(gp, gp->fbp, gp->fbw, false);
        if (hf && !hf->drawn_large()) {
            hf->copy = false; // DEC-160: drawn at the console's resolution, the larger copy no longer matches
            hf = nullptr;
        }
        bool fits = hf && r.x1 < static_cast<int>(hf->w1) && r.y1 < static_cast<int>(hf->h1);
        if (fits && gp->uses_z) {
            hz = hd_get(gp, gp->zbp, gp->fbw, true, hf->sx, hf->sy);
            fits = hz != nullptr;
        }
        if (hf && !fits) { ++gp->hd_stats.hd_skipped; hf = hz = nullptr; }
        if (!hd_find(gp, gp->fbp, gp->fbw, false) || !hd_find(gp, gp->fbp, gp->fbw, false)->drawn_large()) {
            ++gp->hd_stats.lo_flushes;
            gp->hd_stats.lo_prims += gp->prims.size();
        }
        if (hf && gp->uses_tex) {
            bool shown = false;
            for (uint32_t q : gp->tex_pages)
                for (auto& t : gp->hd)
                    if (t->display && !t->z && (q + kPages - t->bp) % kPages < t->cols() * t->shown_rows) shown = true;
            gp->hd_stats.hd_tex_shown += shown;
        }
    }
    HdTarget* hs = nullptr; // larger texture source (DEC-069)
    bool hs_direct = false;
    Rect hs_read;
    uint32_t hs_h = 0;
    if (hf && gp->uses_tex && (gp->hd_textures || gp->hd_copies || gp->scenes)) { // DEC-160: larger copies even without DEC-069
        hs = pick_hd_source(gp, *hf, hs_read, hs_h);
        // DEC-160: a larger copy is not drawn by this flush: read where it is
        hs_direct = hs && hs->read_apart() && hs != hf;
        if (hs && hs->scene) hs->scene_at = gp->pictures;
        const uint32_t need_w = hs ? hs->sx.up(hs->w1) : 0, need_h = hs ? hs->sy.up(hs->h1) : 0;
        if (hs && !hs_direct && (gp->hd_src_w < need_w || gp->hd_src_h < need_h)) {
            d->free_image(gp->hd_src);
            gp->hd_src_w = gp->hd_src_h = 0;
            gp->hd_src = d->make_image(need_w, need_h);
            if (gp->hd_src) { gp->hd_src_w = need_w; gp->hd_src_h = need_h; }
        }
        if (hs && !hs_direct && !gp->hd_src) { // no copy possible: GS-resolution textures
            for (PrimRec& p : gp->prims) p.hd = 0;
            hs = nullptr;
        }
        if (hs) ++gp->hd_stats.hd_tex_flushes;
    }
    if (hf) ++gp->hd_stats.hd_flushes;
    if (hf && hf->scene) hf->copy_rows = std::max(hf->copy_rows, std::min(hf->rows(), static_cast<uint32_t>(r.y1) / 32u + 1u));
    if (hf && hf->display && gp->uses_tex && !hs) find_scene(gp, *hf, *ft, r);
    // DEC-159: a flush into the shown buffer's larger image (with its Z) is
    // not drawn at the console's resolution: nothing reads that image but
    // the picture, which comes from the larger one. It is reduced from the
    // larger image when something needs it (resolve). A flush drawn at the
    // console's resolution over such an area gets it first.
    const bool hd_only = gp->lazy_lo && hf && (!hs || hs->read_apart()) && (!gp->uses_z || hz); // DEC-160: or reading a larger copy
    if (hd_only) ++gp->hd_only_flushes;
    else { // DEC-160: the console-resolution image only (no read back)
        catch_up_gpu(gp, *ft);
        if (zt) catch_up_gpu(gp, *zt);
    }
    // textures read local memory: what was drawn there must be in it first.
    // DEC-160: not the larger copy read by a pass at the larger size only
    // (its texels come from that image; local memory outside it is current)
    gp->vram_pages.clear();
    gp->vram_jobs.clear();
    gp->vram_masks.clear();
    if (gp->uses_tex)
        for (auto& u : gp->targets) {
            if (u->pending().empty()) continue;
            if (hd_only && hs && hs->read_apart() && u->bp == hs->bp && u->bw == hs->bw && !u->z && !lo_reads(gp, *u)) continue;
            for (uint32_t q : gp->tex_pages)
                if (pending_in(*u, q * 32u, q * 32u + 32u)) { // (DEC-160: by page, then by block of each texture)
                    if ((!u->any_gone || prims_read_stale(gp, *u, true)) && !to_vram(gp, *u)) resolve(gp, *u);
                    break;
                }
        }
    // DEC-098: a larger image made or remade (scale changed, first use,
    // least recently used dropped) is filled from local memory: what the
    // GPU copy of the buffer drew must be there first. The Z buffer above
    // all stays on the GPU (DEC-086, DEC-094), so without this the new
    // larger Z image got old depths (parts of the picture no longer drawn).
    // (fg / zg not empty: prepare() already resolved that buffer.)
    if (hf && fg.empty() && !ft->dirty.empty() && hd_missing(*hf, r)) resolve(gp, *ft);
    if (hz && zg.empty() && zt && !zt->dirty.empty() && hd_missing(*hz, r)) resolve(gp, *zt);
    // ISSUE-154: the pixels the images lack put in the stages only now: the
    // read backs above (a texture just drawn) use the same stages, and part
    // of that texture was drawn at the top of the area instead.
    // FR : zones de travail remplies apres les relectures, qui les ecrasaient.
    // (DEC-163: the stage asked for only when used: it waits for the GPU)
    auto fetch = [&](Target* tg, uint32_t psm, Stage st, const Rect& g) {
        if (g.empty()) return true;
        uint32_t* stage = d->stage(st, size_t{kDim} * kDim);
        if (stage) gather(gp->gs, psm, tg->bp * 32u, tg->bw, g, stage);
        return stage != nullptr;
    };
    if (!fetch(ft, PS2_PSMCT32, ST_FB, fg) || (zt && !fetch(zt, PS2_PSMZ32, ST_ZB, zg))) {
        if (!fg.empty()) ft->valid = Rect{};
        if (!zg.empty()) zt->valid = Rect{};
        reset_pending(gp);
        return;
    }
    // DEC-163: sized here and not before: what precedes may submit work
    // (catch_up_gpu, resolve), and the buffers written below are then the
    // next frame's
    bool ok = d->ensure(B_VERT, gp->verts.size() * sizeof(Vertex)) && d->ensure(B_PRIM, gp->prims.size() * sizeof(PrimRec)) &&
              d->ensure(B_CLUT, std::max<size_t>(gp->cluts.size(), 512) * sizeof(uint16_t));
    if (ok && tiled) { // DEC-126: headers and lists, tiles in any order (each pixel belongs to one tile)
        gp->tile_heads.clear();
        gp->tile_list.clear();
        for (uint32_t ti : gp->tiles_touched) {
            const auto& l = gp->tile_tris[ti];
            gp->tile_heads.insert(gp->tile_heads.end(), {(ti % kTileGrid) << kTileShift, (ti / kTileGrid) << kTileShift,
                                                         static_cast<uint32_t>(gp->tile_list.size()), static_cast<uint32_t>(l.size())});
            gp->tile_list.insert(gp->tile_list.end(), l.begin(), l.end());
        }
        ok = d->ensure(B_TILES, std::max<size_t>(gp->tile_heads.size(), 4) * 4) && d->ensure(B_TLIST, std::max<size_t>(gp->tile_list.size(), 1) * 4);
    }
    if (!ok) {
        if (!fg.empty()) ft->valid = Rect{};
        if (!zg.empty()) zt->valid = Rect{};
        reset_pending(gp);
        return;
    }
    light_prepare(gp); // DEC-155: PrimRec.ltex
    // DEC-172: the larger image, every primitive within what the device does
    // by itself: in the game's order, or in that of the layers when the
    // console's resolution is drawn too (both give the same picture)
    bool hw = gp->hw_on && hf && (hd_only || !gp->hw_no) && !tiled && !native && (!gp->uses_z || hz);
    auto ready = [&](size_t first, size_t n) { return d->hw_ready(gp->groups.data() + first, n, gp->uses_z, hf->sx.one() && hf->sy.one()); };
    if (hw && hd_only) {
        hw = order_runs(gp);
        for (const auto& q : gp->segs)
            if (hw && !q.slow) hw = ready(q.first, q.count);
    }
    if (gp->variants && !(hw && hd_only) && !tiled && !native) { // DEC-171: the kinds depend on ltex
        for (const Rect& b : gp->prim_obox) {
            Shape sh; // the larger pass: boxes only
            shape_finish(sh);
            const uint32_t l = layer_for(gp, b, sh);
            gp->prim_layer.push_back(l);
            gp->layers = std::max(gp->layers, l + 1u);
        }
        order_layers(gp);
        for (const Group& g : gp->groups) hw = hw && g.key; // (not hd_only)
        if (hw) hw = ready(0, gp->groups.size());
        if (hw) gp->segs.assign(1, {0, static_cast<uint32_t>(gp->groups.size()), false, gp->uses_z});
    }
    if (gp->hw_on && hf) { // diagnostics (DEC-168): how the larger image was drawn, and why not by the device alone
        int why = PS2_DD_DEVICE;
        if (!hw) {
            why = gp->hw_no ? PS2_DD_STATE : PS2_DD_PROGRAM;
            for (size_t i = 0; why == PS2_DD_PROGRAM && i < gp->prims.size(); ++i) {
                const PrimRec& q = gp->prims[i];
                if (!(q.flags & F_TEX)) continue;
                if (q.hd & 0x80000000u) why = PS2_DD_LARGER_TEXTURE;
                else if (q.rep_wh) why = PS2_DD_PACK_TEXTURE;
                else if (q.ltex == UINT32_MAX) why = PS2_DD_TEXTURE;
            }
        }
        size_t slow = 0;
        if (hw && hd_only)
            for (const auto& q : gp->segs) slow += q.slow ? q.count : 0u; // (a group each)
        ++gp->stats.dd_flushes[why];
        gp->stats.dd_prims[why] += gp->prims.size() - slow;
        gp->stats.dd_prims[PS2_DD_APART] += slow;
    }
    d->upload(B_VERT, 0, gp->verts.data(), gp->verts.size() * sizeof(Vertex));
    if (tiled) {
        d->upload(B_TILES, 0, gp->tile_heads.data(), gp->tile_heads.size() * 4);
        d->upload(B_TLIST, 0, gp->tile_list.data(), gp->tile_list.size() * 4);
    }
    d->upload(B_PRIM, 0, gp->prims.data(), gp->prims.size() * sizeof(PrimRec));
    if (gp->uses_tex) { // textures read local memory as it is before this flush's primitives
        for (uint32_t q : gp->tex_pages) send_vram_page(gp, q);
        for (const auto& j : gp->vram_jobs) // DEC-184: these pages become what the GPU drew, not local memory
            for (size_t i = 0; i < j.n; ++i) gp->vram_sent[gp->vram_pages[j.first + i].word / 2048u % kPages] = 0;
        d->upload(B_CLUT, 0, gp->cluts.data(), gp->cluts.size() * sizeof(uint16_t));
        if (!gp->vram_masks.empty()) d->upload(B_VRAM, PS2_GS_VRAM_BYTES, gp->vram_masks.data(), gp->vram_masks.size() * 4u); // DEC-160
    }

    d->begin();
    for (const auto& j : gp->vram_jobs) d->image_to_vram(j.img, gp->vram_pages.data() + j.first, j.n); // DEC-160: after the uploads
    gp->vram_jobs.clear();
    for (const auto& q : gp->light_decode) d->tex_decode(q.slot, q.t0, q.t1, q.texa, q.clut); // DEC-155: after the uploads
    if (hf) {
        uint32_t staged = 0;
        if (hs) {
            // the source as local memory has it now, then its copy
            record_refresh(gp, *hs, hs_read, staged);
        }
        if (hs && !hs_direct) {
            const uint32_t cx = hs->sx.up(static_cast<uint32_t>(hs_read.x0)), cy = hs->sy.up(static_cast<uint32_t>(hs_read.y0));
            d->copy_image(hs->img, gp->hd_src, static_cast<int>(cx), static_cast<int>(cy), hs->sx.up(static_cast<uint32_t>(hs_read.x1) + 1u) - cx,
                          hs->sy.up(static_cast<uint32_t>(hs_read.y1) + 1u) - cy);
        }
        record_refresh(gp, *hf, r, staged);
        if (hz) record_refresh(gp, *hz, r, staged);
    }
    if (!fg.empty()) d->stage_to_image(ST_FB, 0, fg.w(), ft->img, fg.x0, fg.y0, fg.w(), fg.h());
    if (!zg.empty()) d->stage_to_image(ST_ZB, 0, zg.w(), zt->img, zg.x0, zg.y0, zg.w(), zg.h());
    Image* zimg = zt ? zt->img : gp->zb;
    // DEC-174: first pixel of the larger image past GS pixel x - 1: a
    // primitive that starts between two GS pixels covers larger pixels
    // before the one of GS pixel x (the area is in whole GS pixels), cut off
    // at the edge of the area before. Scale 1: x itself.
    // FR : premiere colonne ou ligne agrandie d'une forme, coupee auparavant.
    auto from = [](Scale s, int x) { return x > 0 ? static_cast<uint32_t>((static_cast<uint64_t>(x) - 1u) * s.n / s.d) + 1u : 0u; };
    // vertices are in GS pixels + 0.5; the viewport is a power of two in
    // pixels of the target image, so in_pos * ndc - 1 then the viewport
    // transform give in_pos * scale exactly
    auto draw_pass = [&](Image* fbi, Image* zbi, Image* src, Scale sx, Scale sy, uint32_t img_w, uint32_t img_h, const HdTarget* hsrc) {
        Pass p{};
        p.fb = fbi;
        p.zb = zbi;
        p.src = src;
        p.vw = pow2_at_least(img_w);
        p.vh = pow2_at_least(img_h);
        p.pc = PushConstants{{2.0f * sx.f() / static_cast<float>(p.vw), 2.0f * sy.f() / static_cast<float>(p.vh)},
                             {sx.n, sy.n}, {hsrc ? hsrc->w1 : 0u, hsrc ? hs_h : 0u}, {sx.d, sy.d}};
        // only the pixels of the pending area (all of the image at GS resolution, as before)
        p.uses_z = gp->uses_z;
        if (sx.one() && sy.one() && !d->one_pass()) { p.sc_x = 0; p.sc_y = 0; p.sc_w = img_w; p.sc_h = img_h; }
        else {
            const uint32_t x0 = from(sx, r.x0), y0 = from(sy, r.y0);
            p.sc_x = static_cast<int>(x0);
            p.sc_y = static_cast<int>(y0);
            p.sc_w = sx.up(static_cast<uint32_t>(r.x1) + 1u) - x0;
            p.sc_h = sy.up(static_cast<uint32_t>(r.y1) + 1u) - y0;
        }
        if (native) { // DEC-146: the Z over the pending area goes to the device's depth and back
            const uint32_t x0 = from(sx, r.x0), y0 = from(sy, r.y0);
            d->draw_native(p, static_cast<uint32_t>(gp->verts.size()), static_cast<int>(x0), static_cast<int>(y0),
                           sx.up(static_cast<uint32_t>(r.x1) + 1u) - x0, sy.up(static_cast<uint32_t>(r.y1) + 1u) - y0);
            ++gp->stats.native_draws;
        } else if (hw && fbi == hf->img) {
            for (const auto& q : gp->segs) {
                if (!q.slow) { d->draw_hw(p, gp->groups.data() + q.first, q.count); continue; }
                Pass s = p;
                s.uses_z = q.z;
                if (!q.z) s.zb = gp->zb; // its Z stays where it is
                d->draw(s, gp->groups.data() + q.first, q.count);
            }
            ++gp->stats.native_draws;
            gp->stats.native_prims += gp->prims.size();
        } else if (tiled && sx.one() && sy.one()) d->draw_tiles(p, static_cast<uint32_t>(gp->tile_heads.size() / 4u)); // DEC-126
        // DEC-154 (layers: not with the interlock); DEC-160: also reading a larger copy (another image)
        else if (gp->hdmode_count && !gp->interlock && (!hsrc || hsrc->read_apart()) && !(sx.one() && sy.one())) draw_hd_blend(gp, p);
        else d->draw(p, gp->groups.data(), gp->groups.size());
    };
    if (!hd_only) draw_pass(ft->img, zimg, nullptr, Scale{}, Scale{}, kDim, kDim, nullptr);
    if (hf) draw_pass(hf->img, hz ? hz->img : zimg, hs ? (hs_direct ? hs->img : gp->hd_src) : nullptr, hf->sx, hf->sy, hf->sx.up(hf->w1), hf->sy.up(hf->h1), hs);
    if (tiled || native || (hw && hd_only)) ++gp->stats.groups;
    else for (const Group& g : gp->groups) gp->stats.groups += !g.join;
    if (!gp->page_gen.empty() || !gp->lpage_gen.empty()) { // drawn pages: render targets (DEC-073, DEC-155)
        BlockRange fr = target_blocks(fbp, gp->fbw, r);
        mark_pages(gp, fr.lo, fr.hi, 1);
        if (gp->writes_z) { BlockRange zr = target_blocks(zbp, gp->fbw, r); mark_pages(gp, zr.lo, zr.hi, 1); }
    }
    if (d->run_async()) { // DEC-124: the GPU draws while the next primitives arrive
        // local memory receives it later (resolve), the larger images match
        // it from then on
        if (hd_only) { // DEC-159
            ft->behind.add(r);
            if (zt && gp->writes_z) zt->behind.add(r); // DEC-189: only read, it is as it was
        } else {
            ft->dirty.add(r);
            if (zt && gp->writes_z) zt->dirty.add(r);
        }
    } else {
        if (hd_only) { // DEC-159: submission failed, contents unknown as below
            ft->behind = Rect{};
            if (zt) zt->behind = Rect{};
        }
        // contents unknown: read again from local memory, enlarged again
        std::fill(gp->vram_sent.begin(), gp->vram_sent.end(), 0);
        ft->valid = ft->dirty = ft->caught = Rect{};
        if (zt) zt->valid = zt->dirty = zt->caught = Rect{};
        for (HdTarget* t : {hf, hz})
            if (t) std::fill(t->valid.begin(), t->valid.end(), 0);
    }
    reset_pending(gp);
    if (gp->promote.on) start_scene(gp); // DEC-198
}

} // namespace

extern "C" {

void ps2_gpu_forget(Ps2Gpu* gp) {
    Ctx ctx(gp);
    draw_pending(gp);
    for (auto& t : gp->targets) {
        resolve(gp, *t);
        t->valid = Rect{};
    }
    mark_written(gp, 0, kBlocks);
    if (!gp->lpage_gen.empty()) { // DEC-155: decoded textures read again
        ++gp->lgen;
        std::fill(gp->lpage_gen.begin(), gp->lpage_gen.end(), gp->lgen);
    }
}

// the pending primitives drawn, and local memory up to date (DEC-086)
void ps2_gpu_flush(Ps2Gpu* gp) {
    if (!gp->gs) { reset_pending(gp); return; }
    Ctx ctx(gp);
    draw_pending(gp);
    resolve_all(gp);
}

const char* ps2_gpu_device_name(const Ps2Gpu* gp) { return gp->dev->name(); }
int ps2_gpu_kind(const Ps2Gpu* gp) { return gp->dev->kind(); }
uint64_t ps2_gpu_vram_mib(const Ps2Gpu* gp) { return gp->dev->vram_mib(); }
Ps2GpuApi ps2_gpu_api(const Ps2Gpu* gp) { return gp->api; }
int ps2_gpu_interlock(const Ps2Gpu* gp) { return gp->interlock ? 1 : 0; }
int ps2_gpu_tiles(const Ps2Gpu* gp) { return gp->tiles_mode ? 1 : 0; }
int ps2_gpu_native_draw(const Ps2Gpu* gp) { return gp->native_ok ? 1 : 0; }
int ps2_gpu_hd_blend(const Ps2Gpu* gp) { return gp->blend_ok ? 1 : 0; }
int ps2_gpu_hw(const Ps2Gpu* gp) { return gp->hw_on ? 1 : 0; }
int ps2_gpu_light(const Ps2Gpu* gp) { return gp->light_on ? 1 : 0; }
uint64_t ps2_gpu_submit_ns(const Ps2Gpu* gp) { return gp->dev->submit_ns.load(std::memory_order_relaxed); }

Ps2RenderStats ps2_gpu_stats(const Ps2Gpu* gp) {
    Ps2RenderStats s = gp->stats;
    s.api_errors = gp->dev->api_errors;
    s.validation_messages = gp->dev->validation_messages;
    return s;
}

// a 640-wide, 512-line buffer at this scale fits the device (twice
// vertically for field buffers)
static bool scale_fits(const Ps2Gpu* gp, Scale x, Scale y) {
    Scale y2 = make_scale(2u * y.n, y.d);
    return x.up(640u) <= gp->max_dim && y2.up(kHdLines) <= gp->max_dim && pow2_at_least(y2.up(kHdLines)) <= gp->max_viewport &&
           pow2_at_least(x.up(640u)) <= gp->max_viewport;
}

int ps2_gpu_set_scale(Ps2Gpu* gp, int scale) {
    gp->native_out.store(0, std::memory_order_relaxed);
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    while (scale > 1 && !scale_fits(gp, Scale{static_cast<uint32_t>(scale), 1}, Scale{static_cast<uint32_t>(scale), 1})) --scale;
    const uint64_t s = static_cast<uint64_t>(scale);
    gp->want_scale.store(s | uint64_t{1} << 16 | s << 32 | uint64_t{1} << 48, std::memory_order_relaxed);
    return scale;
}

void ps2_gpu_set_native(Ps2Gpu* gp, uint32_t out_w, uint32_t out_h) {
    gp->native_out.store(out_w && out_h ? uint64_t{out_w} | uint64_t{out_h} << 32 : 0, std::memory_order_relaxed);
}

int ps2_gpu_set_lazy_lo(Ps2Gpu* gp, int on) {
    Ctx ctx(gp);
    if (!on) // what only the larger images hold goes to local memory first
        for (auto& t : gp->targets)
            if (!t->behind.empty()) resolve(gp, *t);
    gp->lazy_lo = on && gp->dev->lazy_lo();
    return gp->lazy_lo ? 1 : 0;
}

void ps2_gpu_set_pick_pass(Ps2Gpu* gp, int on) {
    Ctx ctx(gp);
    gp->pick_pass = on != 0;
}

int ps2_gpu_set_gpu_vram(Ps2Gpu* gp, int on) {
    Ctx ctx(gp);
    gp->gpu_vram = on != 0;
    return gp->gpu_vram && gp->dev->to_vram() ? 1 : 0;
}

int ps2_gpu_set_gpu_copies(Ps2Gpu* gp, int on) {
    Ctx ctx(gp);
    gp->gpu_copies = on && gp->dev->lazy_lo();
    return gp->gpu_copies ? 1 : 0;
}

int ps2_gpu_present_kind(Ps2Gpu* gp) { return gp && gp->dev->slots() ? gp->dev->present_kind() : 0; }

void* ps2_gpu_present_instance(Ps2Gpu* gp) { return gp && gp->dev->slots() ? gp->dev->present_instance() : nullptr; }

int ps2_gpu_present_start(Ps2Gpu* gp, uint64_t surface) {
    if (!gp || !gp->dev->present_start(surface)) return 0;
    gp->slots_on.store(1, std::memory_order_release);
    return 1;
}

void ps2_gpu_present_stop(Ps2Gpu* gp) {
    if (!gp) return;
    gp->slots_on.store(0, std::memory_order_release);
    gp->dev->present_stop();
}

int ps2_gpu_present(Ps2Gpu* gp, const Ps2GpuPresent* v) {
    Dev::PresentView d;
    d.slot = v->slot;
    d.pixels = v->pixels;
    d.pw = v->pw;
    d.ph = v->ph;
    d.ow = v->ow;
    d.oh = v->oh;
    d.dx = v->dx;
    d.dy = v->dy;
    d.dw = v->dw;
    d.dh = v->dh;
    d.mw = v->mw;
    d.mh = v->mh;
    d.linear = v->linear != 0;
    d.vsync = v->vsync;
    d.shot = v->shot;
    return gp->dev->present(d);
}

int ps2_gpu_present_vsync(Ps2Gpu* gp) { return gp->dev->present_vsync(); }

void ps2_gpu_set_slots(Ps2Gpu* gp, int allowed) { gp->slots_allowed.store(allowed ? 1 : 0, std::memory_order_relaxed); }

int ps2_gpu_slot_of(const uint8_t* rgba, uint32_t w, uint32_t h) {
    if (!rgba || size_t{w} * h < 2u) return -1;
    uint32_t m, s;
    std::memcpy(&m, rgba, 4);
    std::memcpy(&s, rgba + 4, 4);
    return m == PS2_GPU_SLOT_MAGIC && s < static_cast<uint32_t>(Dev::kSlots) ? static_cast<int>(s) : -1;
}

} // extern "C"
namespace {
// the scale that draws a src_w x src_h picture at out_w x out_h
int native_scale(Ps2Gpu* gp, uint32_t out_w, uint32_t out_h, uint32_t src_w, uint32_t src_h) {
    // n / d per axis, at least 1 (smaller: drawn at the console's resolution,
    // the window scales it down); numbers kept below 2^16
    if (!src_w || !src_h) return 0;
    uint32_t nx = std::max(out_w, src_w), ny = std::max(out_h, src_h), dx = src_w, dy = src_h;
    while (nx > 0xffffu || dx > 0xffffu) { nx = (nx + 1u) / 2u; dx = (dx + 1u) / 2u; }
    while (ny > 0xffffu || dy > 0xffffu) { ny = (ny + 1u) / 2u; dy = (dy + 1u) / 2u; }
    Scale x = make_scale(nx, dx), y = make_scale(ny, dy);
    // too large for the device: scaled down by 7/8 until it fits
    for (int k = 0; k < 32 && !scale_fits(gp, x, y); ++k) {
        x = make_scale(std::max(x.n * 7u / 8u, x.d), x.d);
        y = make_scale(std::max(y.n * 7u / 8u, y.d), y.d);
    }
    if (!scale_fits(gp, x, y)) x = y = Scale{};
    gp->want_scale.store(uint64_t{x.n} | uint64_t{x.d} << 16 | uint64_t{y.n} << 32 | uint64_t{y.d} << 48, std::memory_order_relaxed);
    return !x.one() || !y.one();
}
} // namespace
extern "C" {

// DEC-133: the replacement buffer at its full room when replacements are
// turned on, not at the first one drawn (making 256 MiB of device memory
// held that picture ~100 ms)
static void make_rep_room(Ps2Gpu* gp) {
    // the room of rep_data reserved once too (add_rep never copies it to
    // grow); only with replacements: nothing more held without a pack
    gp->rep_data.reserve(gp->rep_max_words);
    Ctx ctx(gp);
    bool grown = false;
    if (gp->dev->ensure(B_REP, gp->rep_max_words * 4, &grown) && grown) gp->rep_uploaded = 0;
}

void ps2_gpu_set_texpack(Ps2Gpu* gp, Ps2TexPack* pack, const char* export_dir) {
    ps2_gpu_flush(gp);
    gp->tcache.reset(); // workers stopped before the old pack is closed
    gp->pack = pack;
    gp->usage_old.clear();
    gp->usage_last.clear();
    gp->pack_stats.usage_listed = 0;
    if (pack) {
        // DEC-132: textures drawn in earlier sessions decoded first; the
        // budget then sized from them (unless set), RAM/4 without a list
        // FR : liste d'usage : decodees d'abord, budget a leur mesure
        std::vector<uint64_t> first;
        size_t budget = gp->tc_budget;
        if (!gp->usage_path.empty()) {
            std::vector<TexUsage> l;
            texusage_read(gp->usage_path.c_str(), ps2_texpack_count(pack), &l);
            uint64_t bytes = 0;
            for (const TexUsage& u : l)
                if (ps2_texpack_has(pack, u.name)) {
                    gp->usage_old.push_back(u);
                    first.push_back(u.name);
                    bytes += u.bytes;
                }
            gp->usage_last = gp->usage_old;
            gp->pack_stats.usage_listed = first.size();
            if (!budget && !first.empty()) budget = texusage_budget(bytes);
        }
        // DEC-135: an automatic budget stays within the hardware scan's
        // ceiling (one set by ps2_gpu_set_texpack_cache is kept as is)
        // FR : budget automatique plafonne par l'analyse du materiel
        if (!gp->tc_budget && gp->tc_cap) budget = std::min(budget ? budget : TexCache::auto_budget(), gp->tc_cap);
        gp->tcache = std::make_unique<TexCache>(pack, budget, gp->tc_workers, true, &first);
    }
    gp->pack_rects.clear();
    if (pack) {
        uint32_t nr = 0;
        const Ps2TexRect* r = ps2_texpack_rects(pack, &nr);
        gp->pack_rects.assign(r, r + nr); // sorted by tw, th
    }
    gp->export_dir = export_dir ? export_dir : "";
    gp->tex_names.clear();
    gp->last_rep.valid = false;
    gp->rep_of.clear();
    gp->reps.clear();
    gp->decoded_gen = 0; // pages were not followed until now
    gp->rep_data.clear();
    gp->rep_uploaded = 0;
    gp->up_asked.clear();
    if (pack || !gp->export_dir.empty() || gp->up_n) {
        gp->page_gen.assign(kPages, 0);
        gp->page_rt.assign(kPages, 0);
        gp->page_hash.assign(kPages, 0);
        gp->page_hashed.assign(kPages, UINT64_MAX);
        if (pack || gp->up_n) make_rep_room(gp);
    } else {
        gp->page_gen.clear();
        gp->page_rt.clear();
        gp->page_hash.clear();
        gp->page_hashed.clear();
    }
    gp->raw_names.clear();
    gp->zone_names.clear();
}

void ps2_gpu_set_upscale(Ps2Gpu* gp, int factor, int style) {
    ps2_gpu_flush(gp);
    up_stop(gp);
    gp->up_stop = false;
    const char* mib = std::getenv("PS2_GPU_UPSCALE_MIB");
    gp->up_max = mib && std::atoi(mib) > 0 ? static_cast<size_t>(std::atoi(mib)) << 20 : kUpMaxBytes;
    gp->up_n = factor >= PS2_UPSCALE_MIN && factor <= PS2_UPSCALE_MAX ? factor : 0;
    gp->up_style = style == PS2_UPSCALE_DIGITAL ? PS2_UPSCALE_DIGITAL : PS2_UPSCALE_STANDARD;
    gp->tex_names.clear();
    gp->last_rep.valid = false;
    gp->up_asked.clear();
    if (gp->up_n && gp->page_gen.empty()) {
        gp->page_gen.assign(kPages, 0);
        gp->page_rt.assign(kPages, 0);
        gp->page_hash.assign(kPages, 0);
        gp->page_hashed.assign(kPages, UINT64_MAX);
        gp->decoded_gen = 0;
    }
    if (gp->up_n) {
        make_rep_room(gp);
        gp->up_thread = std::thread(up_worker, gp);
    }
}

Ps2GpuPackStats ps2_gpu_pack_stats(const Ps2Gpu* gp) {
    Ps2GpuPackStats s = gp->pack_stats;
    if (gp->tcache) {
        TexCache::Stats c = gp->tcache->stats();
        s.preloaded = c.preloaded;
        s.on_demand = c.on_demand;
        s.not_ready = c.waits;
        s.cache_evicted = c.evicted;
        s.cache_bytes = c.bytes;
        s.preload_left = c.preload_left;
        s.preload_full = c.preload_full;
        s.extra_started = c.extra_started;
        s.extra_decoded = c.extra_decoded;
        s.demand_peak = c.demand_peak;
    }
    return s;
}

void ps2_gpu_set_texpack_cache(Ps2Gpu* gp, size_t budget, int workers) {
    gp->tc_budget = budget;
    gp->tc_workers = workers;
}

void ps2_gpu_set_texture_budgets(Ps2Gpu* gp, size_t ram_bytes, size_t vram_bytes) {
    gp->tc_cap = ram_bytes;
    // DEC-135: the replacements' GPU buffer within the ceiling too; when it
    // is full, the replacements not drawn lately make room (compact_reps)
    // and are loaded again when drawn again
    gp->rep_max_words = std::min(kRepMaxWords, gp->dev->max_storage() / 4u);
    if (vram_bytes) gp->rep_max_words = std::min(gp->rep_max_words, vram_bytes / 4u);
}

void ps2_gpu_info(const Ps2Gpu* gp, Ps2GpuInfo* out) { gp->dev->info(out); }

void ps2_gpu_set_texpack_limit(Ps2Gpu* gp, size_t bytes_per_picture) { gp->rep_pic_limit = bytes_per_picture; }

void ps2_gpu_set_texpack_usage(Ps2Gpu* gp, const char* path) { gp->usage_path = path ? path : ""; }

int ps2_gpu_set_naming_log(Ps2Gpu* gp, const char* path) {
    ps2_gpu_flush(gp);
    if (gp->naming_file) std::fclose(gp->naming_file);
    gp->naming_file = path && *path ? std::fopen(path, "w") : nullptr;
    gp->naming_lines = 0;
    return gp->naming_file != nullptr;
}

int ps2_gpu_texpack_usage_save(Ps2Gpu* gp) {
    if (gp->usage_path.empty() || !gp->tcache || !gp->pack) return 0;
    std::vector<TexUsage> now = gp->tcache->usage(), keep;
    const size_t maxn = ps2_texpack_count(gp->pack);
    for (const TexUsage& u : texusage_merge(gp->usage_old, now, maxn))
        if (ps2_texpack_has(gp->pack, u.name)) keep.push_back(u);
    bool same = keep.size() == gp->usage_last.size();
    for (size_t i = 0; same && i < keep.size(); ++i) same = keep[i].name == gp->usage_last[i].name && keep[i].bytes == gp->usage_last[i].bytes;
    if (same || keep.empty()) return 0; // (nothing new: not written again)
    if (!texusage_write(gp->usage_path.c_str(), keep)) return 0;
    gp->usage_last.swap(keep);
    return 1;
}

void ps2_gpu_texpack_wait(Ps2Gpu* gp) {
    if (gp->tcache) gp->tcache->wait();
}

Ps2GpuHdStats ps2_gpu_hd_stats(const Ps2Gpu* gp) {
    Ps2GpuHdStats s = gp->hd_stats;
    s.scale = gp->scale;
    s.targets = static_cast<uint32_t>(gp->hd.size());
    s.hd_only = gp->hd_only_flushes;
    s.lo_catch_ups = gp->lo_catch_ups;
    s.gpu_copies = gp->gpu_copy_count;
    s.hd_copies = gp->hd_copies;
    s.pages_compared = gp->page_compared;
    s.pages_unwritten = gp->page_skipped;
    s.pages_missed = gp->page_missed;
    s.vram_uploads = gp->vram_uploads;
    s.vram_kept = gp->vram_kept;
    s.host_pages = gp->host_pages;
    s.gone_regained = gp->gone_regained;
    s.partial_blocks = gp->partial_blocks;
    s.vram_blocks = gp->vram_blocks;
    return s;
}

} // extern "C"
