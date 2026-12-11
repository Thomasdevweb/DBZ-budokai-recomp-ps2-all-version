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
    // DEC-139: texture decoded at word tc - 1 of B_TEXC (0: read from B_VRAM)
    uint32_t tc;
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
// buffers read by the shaders: vertices, then bindings 2, 3, 4, 6; B_TEXC:
// binding 7, written by decode() (DEC-139, never uploaded)
enum Buf { B_VERT, B_PRIM, B_VRAM, B_CLUT, B_REP, B_TEXC, B_COUNT };

// DEC-139: texture of primitive `prim` (B_PRIM), as the shader's texel()
// reads it, decoded to words [off, off + w * h) of B_TEXC (RGBA8, row by row)
struct Decode { uint32_t prim, off, w, h; };

struct Group { uint32_t first, count; }; // vertices of one draw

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
    // the groups in order (vertices of B_VERT); without interlock, each group
    // sees the writes of the previous ones
    virtual void draw(const Pass& p, const Group* groups, size_t n) = 0;
    // DEC-133: two passes over the same groups into different images (the
    // GS-resolution pass and the larger one, DEC-064), interleaved: group g
    // of both, then the ordering barrier, so without interlock one barrier
    // per group instead of two. Same picture as draw(a) then draw(b): each
    // pass keeps its order, and neither reads what the other writes.
    virtual void draw2(const Pass& a, const Pass& b, const Group* groups, size_t n) {
        draw(a, groups, n);
        draw(b, groups, n);
    }
    // DEC-139: decode() supported (the shader reads PrimRec::tc)
    virtual bool texcache() const { return false; }
    // records the decodes, before the draws of this submission that read them
    virtual void decode(const Decode* jobs, size_t n) { (void)jobs; (void)n; }
    virtual bool submit() = 0; // runs the recorded work and waits; false on failure
    // submit() timed (DEC-115): submit_ns = time spent running and waiting
    // for the GPU, read by the periodic report from another thread
    // FR : submit() chronometre (DEC-115) : temps passe a attendre le GPU
    bool run() {
        ++submissions;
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
        ++submissions;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = submit_async();
        submit_ns.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                            std::memory_order_relaxed);
        return ok;
    }

    // DEC-136: number of the last submission (run / run_async), and stage
    // s as the submission `ticket` left it: waits only if that submission
    // may still be running, unlike stage(), which waits for the last one.
    // The stage is not grown: stage(s, words) asked for its size before.
    // FR : lire un résultat déjà fini sans attendre le dernier envoi.
    uint64_t submissions = 0;
    virtual uint32_t* stage_done(Stage s, uint64_t ticket) {
        (void)ticket;
        return stage(s, 0);
    }
    std::atomic<uint64_t> submit_ns{0};
    // DEC-135: time the device itself spent on the submissions (its own
    // clock: timestamps), all of it and in the draws; 0 where not measured
    // FR : temps de travail mesuré par la carte graphique elle-même
    std::atomic<uint64_t> device_ns{0}, device_draw_ns{0};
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
