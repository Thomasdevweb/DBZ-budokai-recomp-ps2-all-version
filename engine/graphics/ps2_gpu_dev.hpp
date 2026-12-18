// What the GPU renderer of GS primitives (ps2_gpu.cpp, DEC-079) asks of a
// graphics API. The core keeps all the GS logic: primitives, groups,
// texture packs, local memory layouts, larger images (DEC-064). A backend
// only holds images and buffers, moves data and draws. Backends: Vulkan
// (ps2_gpu_vk.cpp), OpenGL 4.3 (ps2_gpu_gl.cpp), Direct3D 11 (Windows,
// ps2_gpu_d3d11.cpp). They run the same shader (gs_draw.vert / .frag).
//
// Work is recorded between begin() and submit(), in order; submit() runs
// it and waits (submit_async(): runs it, the wait comes later, DEC-124). Each operation sees the results of the previous ones (the
// backend places the barriers it needs). image_to_stage() data may be read
// through stage() only after submit().
#ifndef PS2_GPU_DEV_HPP
#define PS2_GPU_DEV_HPP

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

#include "graphics/ps2_gpu.h" // Ps2GpuInfo (DEC-135)

namespace ps2gpu {

constexpr uint32_t kDim = 2048; // GS coordinate space and size of the GS-resolution images

// keep in sync with gs_draw.frag
constexpr uint32_t F_GOURAUD = 1, F_ZINTERP = 2, F_ABE = 4, F_PABE = 8, F_FBA = 16, F_COLCLAMP = 32, F_FB24 = 64,
                   F_Z24 = 128, F_ZMSK = 256, F_TEX = 512, F_FST = 1024, F_SPRITE_UV = 2048,
                   F_FOG = 4096, F_FOG_INTERP = 8192; // DEC-098
struct PrimRec {
    uint32_t flags, rgba, z, fbmsk, test, alpha, fix, sx, sy;
    uint32_t t0, t1;
    int32_t k;
    uint32_t c0, c1, texa;
    int32_t spx0, spx1, spu0, spu1, spy0, spy1, spv0, spv1;
    uint32_t clut; // CLUT version of this primitive (core: cluts)
    // internal resolution (DEC-069): texture read from the larger image of a
    // shown buffer, at GS pixel (bits 0-11, 12-23) of it; bit 31 = used.
    // Read by the larger pass only.
    uint32_t hd;
    // texture pack (DEC-073): replacement of rep_w x rep_h texels at word
    // rep_off of the replacement buffer (binding 6); rep_wh = 0: none
    uint32_t rep_off, rep_wh;
    // DEC-078: texel area of the original texture the replacement covers,
    // u0 | v0 << 16 and width | height << 16
    uint32_t rep_zo, rep_zs;
    // DEC-098: fog (PRIM.FGE): FOGCOL (bits 0-23) | F of the last vertex << 24
    uint32_t fog;
    // DEC-155: decoded copy of the texture (slot of the device), UINT32_MAX:
    // none (read from local memory)
    uint32_t ltex;
};
static_assert(sizeof(PrimRec) == 124, "std430 layout of struct Prim");
struct Vertex {
    float x, y, r, g, b, a, z;
    uint32_t pid;
    float s, t, q;
    float f; // DEC-098: fog coefficient F (0..255)
};
static_assert(sizeof(Vertex) == 48, "vertex layout");

// keep in sync with the push constant / uniform blocks of the shaders
struct PushConstants {
    float ndc[2];      // 2 * scale / viewport size
    uint32_t scale[2]; // image pixels per den GS pixels
    uint32_t src[2];   // DEC-069: GS size of the larger texture source (0: none)
    uint32_t den[2];   // native resolution: GS pixels of the ratio (1: integer scales)
};
static_assert(sizeof(PushConstants) == 32, "push constants");

// r32ui image; each backend derives its own
struct Image {
    uint32_t w = 0, h = 0;
    virtual ~Image() = default;
};

// host memory the backend can copy from / to (mapped staging memory)
enum Stage { ST_FB, ST_ZB, ST_REFRESH, ST_READ, ST_COUNT };
// buffers read by the shaders: vertices, then bindings 2, 3, 4, 6
// DEC-126: B_TILES (tile headers, binding 8) and B_TLIST (their triangles,
// binding 9) for draw_tiles; B_VERT is then also read as binding 7
enum Buf { B_VERT, B_PRIM, B_VRAM, B_CLUT, B_REP, B_TILES, B_TLIST, B_COUNT };

struct Group { uint32_t first, count; }; // vertices of one draw
struct BlendRun { uint32_t first, count, mode; }; // DEC-154: vertices of one blend mode

struct Pass {
    Image* fb;       // binding 0
    Image* zb;       // binding 1
    Image* src;      // binding 5 (DEC-069), nullptr: any image (not read)
    PushConstants pc;
    uint32_t vw, vh; // viewport, a power of two: in_pos * ndc - 1 then the viewport give in_pos * scale exactly
    int sc_x, sc_y;  // scissor (pixels of the target image)
    uint32_t sc_w, sc_h;
};

class Dev {
public:
    virtual ~Dev() = default;
    virtual const char* name() const = 0;     // device / driver name
    virtual bool interlock() const = 0;       // ordered pixel interlock: groups may overlap
    // DEC-122: 0 unknown, 1 software (runs on the CPU), 2 integrated, 3 discrete
    virtual int kind() const { return 0; }
    virtual uint64_t vram_mib() const { return 0; } // device-local memory (0: unknown)
    // DEC-135: ids, driver and free device-local memory (hardware scan)
    virtual void info(Ps2GpuInfo* out) const { (void)out; }
    virtual uint32_t max_dim() const = 0;     // largest image side
    virtual uint32_t max_viewport() const = 0;
    virtual size_t max_storage() const = 0;   // ISSUE-120: largest storage buffer a shader may read
    // OpenGL: makes the context current on the calling thread (every entry
    // point of the core brackets its work with these); others: nothing
    virtual void acquire() {}
    virtual void release() {}

    virtual Image* make_image(uint32_t w, uint32_t h) = 0; // contents undefined; nullptr on failure
    virtual void free_image(Image* im) = 0;                // waits for the device if needed
    // host memory of stage s, at least `words` 32-bit words (contents kept
    // only if not grown); nullptr on failure. Valid until the next call for s.
    // Grows only outside begin / submit.
    virtual uint32_t* stage(Stage s, size_t words) = 0;
    // buffer b holds at least `bytes` (contents not kept when it grows:
    // *grown set)
    virtual bool ensure(Buf b, size_t bytes, bool* grown = nullptr) = 0;
    // copy into buffer b (outside begin / submit, before the draws that read it)
    virtual void upload(Buf b, size_t offset, const void* data, size_t bytes) = 0;

    virtual void begin() = 0;
    // stage words [off, off + row_len * h) -> rectangle (x, y, w, h) of im
    virtual void stage_to_image(Stage s, size_t off, uint32_t row_len, Image* im, int x, int y, uint32_t w, uint32_t h) = 0;
    // rectangle of im -> stage words (readable after submit)
    virtual void image_to_stage(Image* im, int x, int y, uint32_t w, uint32_t h, Stage s, size_t off, uint32_t row_len) = 0;
    // 64 x 32 GS pixels at stage words off (row length 64), stretched over
    // the w x h rectangle of dst at (x, y) (nearest: image pixel i reads GS
    // pixel i * 64 / w; integer scales: each word repeated)
    virtual void stage_to_image_scaled(Stage s, size_t off, Image* dst, int x, int y, uint32_t w, uint32_t h) = 0;
    // same rectangle of src into dst
    virtual void copy_image(Image* src, Image* dst, int x, int y, uint32_t w, uint32_t h) = 0;
    // DEC-159: shown buffers may be drawn at the larger size only (tested
    // backends; the others keep the console-resolution pass), with
    // copy_rects: rectangles of src copied 1:1 into dst, in one call
    struct CopyRect { int sx, sy, dx, dy; uint32_t w, h; };
    virtual bool lazy_lo() const { return false; }
    virtual void copy_rects(Image* src, Image* dst, const CopyRect* r, size_t n) { (void)src; (void)dst; (void)r; (void)n; }
    // DEC-160: blocks of a 32-bit buffer image (PSMCT32) written into B_VRAM
    // as the GS stores them: for each page, the blocks of mask of the 64 x 32
    // pixels at (x, y) of im, the page starting at local memory word `word`.
    // Blocks of pmask (written in part by the host) keep the bits of their
    // word masks, uploaded to B_VRAM after the 4 MiB of local memory
    // (kVramMaskBlocks blocks of 64 words), from mask block pbase on, in
    // block order. After begin() and the uploads it follows, before the
    // draws (and tex_decode) that read them. false: not offered (read back).
    struct VramPage { int x, y; uint32_t mask, word, pmask, pbase; };
    static constexpr uint32_t kVramMaskBlocks = 256;
    virtual bool to_vram() const { return false; }
    virtual void image_to_vram(Image* im, const VramPage* p, size_t n) { (void)im; (void)p; (void)n; }
    // the groups in order (vertices of B_VERT); without interlock, each group
    // sees the writes of the previous ones
    virtual void draw(const Pass& p, const Group* groups, size_t n) = 0;
    // DEC-126: GS-resolution pass as tiles (compute): ntiles headers of
    // B_TILES, each pixel walking its tile's triangles of B_TLIST in order
    // (no interlock needed). Backends without it: tiles() false.
    virtual bool tiles() const { return false; }
    virtual void draw_tiles(const Pass& p, uint32_t ntiles) { (void)p; (void)ntiles; }
    // DEC-146: native drawing. Every vertex in one draw, in order, with the
    // device's depth test (GEQUAL on 24-bit Z) and colour writes in place of
    // the shader's read-modify-write: only for opaque primitives without
    // frame mask (ps2_gpu.cpp native_ok). The Z image's values over
    // (ax, ay, aw, ah), pixels of the target images, go to a depth buffer
    // first and come back after. false: not offered (the layered draw()).
    virtual bool native() const { return false; }
    virtual void draw_native(const Pass& p, uint32_t nverts, int ax, int ay, uint32_t aw, uint32_t ah) {
        (void)p; (void)nverts; (void)ax; (void)ay; (void)aw; (void)ah;
    }
    // DEC-154: blended primitives of the larger image by the device's own
    // blending (an RGBA8 view of p.fb as colour attachment), runs of B_VERT
    // in order in one rendering: run.mode = op * 4 + destination factor
    // (op 0 add, 1 subtract, 2 reverse subtract; factor 0 zero, 1 one,
    // 2 second source alpha, 3 one minus it), source factor one; alpha
    // replaced. The Z image (p.zb) is only read. false: not offered.
    // DEC-155: textures of local memory decoded once into textures of the
    // device (slots), read by the draw shaders through PrimRec.ltex.
    // tex_make (before begin()): (re)makes slot as a w x h texture;
    // tex_decode (after begin()): decodes into it the texture t0 / t1 / texa /
    // clut version of this flush (B_VRAM, B_CLUT, after their uploads).
    virtual bool light() const { return false; }
    virtual bool tex_make(uint32_t slot, uint32_t w, uint32_t h) { (void)slot; (void)w; (void)h; return false; }
    virtual void tex_decode(uint32_t slot, uint32_t t0, uint32_t t1, uint32_t texa, uint32_t clut) { (void)slot; (void)t0; (void)t1; (void)texa; (void)clut; }
    virtual bool blend() const { return false; }
    virtual void draw_blend(const Pass& p, const BlendRun* runs, size_t n) { (void)p; (void)runs; (void)n; }
    virtual bool submit() = 0; // runs the recorded work and waits; false on failure
    // submit() timed (DEC-115): submit_ns = time spent running and waiting
    // for the GPU, read by the periodic report from another thread
    // FR : submit() chronometre (DEC-115) : temps passe a attendre le GPU
    bool run() {
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = submit();
        submit_ns.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                            std::memory_order_relaxed);
        return ok;
    }

    // DEC-124: submit_async() starts the recorded work and returns at once;
    // the backend waits for it before the host next touches its memory
    // (stage, ensure, upload, begin) or the device. Only the draws use it:
    // the GS thread prepares the next draws while the GPU runs these.
    // Backends that cannot: submit() (default).
    // FR : envoi sans attendre ; l'attente se fait avant de reutiliser la memoire
    virtual bool submit_async() { return submit(); }
    bool run_async() {
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = submit_async();
        submit_ns.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                            std::memory_order_relaxed);
        return ok;
    }

    // ---- DEC-151: pictures kept on the GPU and shown by the renderer ----
    // A picture slot is an RGBA8 image holding one shown picture (bytes R, G,
    // B in the order of a CPU picture; the 4th byte is the GS alpha, not
    // shown). The GS thread fills slots (picture_slot between begin() and
    // submit()); the thread that presents shows them (present_*), with its
    // own command buffers: both may run at once. A slot is filled only while
    // no present still reads it: one slot per capture buffer, and the
    // runner hands the buffers over between threads (ps2_runner.c).
    struct PicCopy { int sx, sy, dx, dy; uint32_t w, h; }; // rectangle of src -> slot
    struct PresentView {
        int slot = -1;             // picture slot; -1: `pixels` (or black when null)
        const uint8_t* pixels = nullptr; // CPU picture, R G B A bytes, pw x ph
        uint32_t pw = 0, ph = 0;   // picture size
        uint32_t ow = 0, oh = 0;   // window size in pixels
        int dx = 0, dy = 0;        // picture rectangle in the window
        uint32_t dw = 0, dh = 0;
        uint32_t mw = 0, mh = 0;   // SHARP: picture enlarged first to mw x mh by whole multiples (nearest); 0: no
        bool linear = false;       // filter of the step onto the window
        int vsync = 1;             // 0 off, 1 on, 2 adaptive
        uint8_t* shot = nullptr;   // not null: the window's picture read back, ow * oh R G B A bytes
    };
    static constexpr int kSlots = 16;
    virtual bool slots() const { return false; }
    virtual bool picture_slot(int slot, Image* src, uint32_t w, uint32_t h, const PicCopy* c, size_t n) {
        (void)slot; (void)src; (void)w; (void)h; (void)c; (void)n;
        return false;
    }
    // what present_start() takes: 0 nothing (no presentation), 1 a
    // VkSurfaceKHR made on present_instance() (Vulkan), 2 the SDL_Window*
    // made with SDL_WINDOW_OPENGL (OpenGL), 3 the window's HWND (Direct3D 11, Windows)
    virtual int present_kind() const { return 0; }
    virtual void* present_instance() { return nullptr; } // VkInstance for the window's surface
    virtual bool present_start(uint64_t surface) { (void)surface; return false; }
    virtual void present_stop() {}
    // 1 shown, 0 nothing shown (window minimised), -1 failure (the caller goes back to its own presentation)
    virtual int present(const PresentView& v) { (void)v; return -1; }
    virtual int present_vsync() const { return 0; } // vsync in effect (0, 1, 2)

    std::atomic<uint64_t> submit_ns{0};
    uint64_t api_errors = 0;
    uint64_t validation_messages = 0;
};

struct DevOptions {
    int prefer_software; // a CPU implementation (lavapipe, llvmpipe, WARP) for reproducible tests
    int validation;      // API validation / debug output if available
    int no_interlock;    // never use the ordered pixel interlock
};

// nullptr (and a message in err) if the API or a suitable device is absent
Dev* make_vulkan(const DevOptions& o, char* err, size_t err_size);
Dev* make_opengl(const DevOptions& o, char* err, size_t err_size);
Dev* make_d3d11(const DevOptions& o, char* err, size_t err_size);

} // namespace ps2gpu

#endif
