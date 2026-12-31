// FR : Rendu OpenGL 4.3.
// OpenGL 4.3 core backend of the GPU renderer (ps2_gpu_dev.hpp, DEC-079).
// The context lives in a hidden SDL window of its own; functions are taken
// from SDL_GL_GetProcAddress (no link to libGL / opengl32; the types of the
// GL 1.x ones from SDL_opengl.h's declarations). The shader is
// the GLSL source of the Vulkan one, compiled by the driver with #version
// 430 (no VULKAN macro: uniform block instead of push constants). Images are
// GL_R32UI textures bound as image units, drawn through a framebuffer
// without attachments. GL runs the commands in order; transfers from and to
// host memory happen when called (glTexSubImage2D / glReadPixels), with a
// glMemoryBarrier after the shader's image stores. Window coordinates: GL's
// y = 0 is the first row of an image, as Vulkan's, so the same viewport,
// scissor and gl_FragCoord values address the same pixels.
#include "graphics/ps2_gpu_dev.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "gs_draw_frag_glsl.h"
#include "gs_draw_vert_glsl.h"
#include "gs_zconv_frag_glsl.h"
#include "gs_zconv_vert_glsl.h"

namespace ps2gpu {
namespace {

#define PS2_GL_FUNCS(X)                                                                                         \
    X(decltype(&glGetString), GetString) X(PFNGLGETSTRINGIPROC, GetStringi) X(decltype(&glGetIntegerv), GetIntegerv)    \
    X(decltype(&glGetError), GetError) X(decltype(&glEnable), Enable) X(decltype(&glDisable), Disable)                      \
    X(decltype(&glViewport), Viewport) X(decltype(&glScissor), Scissor) X(decltype(&glPixelStorei), PixelStorei)            \
    X(decltype(&glReadPixels), ReadPixels) X(decltype(&glFinish), Finish) X(decltype(&glGenTextures), GenTextures)          \
    X(decltype(&glDeleteTextures), DeleteTextures) X(decltype(&glBindTexture), BindTexture)                             \
    X(decltype(&glTexSubImage2D), TexSubImage2D) X(decltype(&glTexParameteri), TexParameteri)                           \
    X(decltype(&glDrawArrays), DrawArrays) X(PFNGLTEXSTORAGE2DPROC, TexStorage2D)                                   \
    X(PFNGLBINDIMAGETEXTUREPROC, BindImageTexture) X(PFNGLMEMORYBARRIERPROC, MemoryBarrier)                     \
    X(PFNGLCOPYIMAGESUBDATAPROC, CopyImageSubData) X(PFNGLGENBUFFERSPROC, GenBuffers)                           \
    X(PFNGLDELETEBUFFERSPROC, DeleteBuffers) X(PFNGLBINDBUFFERPROC, BindBuffer)                                 \
    X(PFNGLBUFFERDATAPROC, BufferData) X(PFNGLBUFFERSUBDATAPROC, BufferSubData)                                 \
    X(PFNGLBINDBUFFERBASEPROC, BindBufferBase) X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays)                     \
    X(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray)             \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray)                                                \
    X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) X(PFNGLVERTEXATTRIBIPOINTERPROC, VertexAttribIPointer) \
    X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers)             \
    X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D)         \
    X(PFNGLFRAMEBUFFERPARAMETERIPROC, FramebufferParameteri) X(decltype(&glReadBuffer), ReadBuffer)                 \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) X(PFNGLCREATESHADERPROC, CreateShader)           \
    X(PFNGLSHADERSOURCEPROC, ShaderSource) X(PFNGLCOMPILESHADERPROC, CompileShader)                             \
    X(PFNGLGETSHADERIVPROC, GetShaderiv) X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog)                         \
    X(PFNGLDELETESHADERPROC, DeleteShader) X(PFNGLCREATEPROGRAMPROC, CreateProgram)                             \
    X(PFNGLATTACHSHADERPROC, AttachShader) X(PFNGLLINKPROGRAMPROC, LinkProgram)                                 \
    X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog)                     \
    X(PFNGLDELETEPROGRAMPROC, DeleteProgram) X(PFNGLUSEPROGRAMPROC, UseProgram)                                 \
    X(decltype(&glDepthFunc), DepthFunc) X(decltype(&glDepthMask), DepthMask) X(decltype(&glColorMask), ColorMask) \
    X(PFNGLACTIVETEXTUREPROC, ActiveTexture) X(PFNGLDEBUGMESSAGECALLBACKPROC, DebugMessageCallback)                 \
    X(PFNGLFENCESYNCPROC, FenceSync) X(PFNGLWAITSYNCPROC, WaitSync) X(PFNGLDELETESYNCPROC, DeleteSync)           \
    X(PFNGLBLITFRAMEBUFFERPROC, BlitFramebuffer) X(decltype(&glClear), Clear) X(decltype(&glClearColor), ClearColor) \
    X(decltype(&glFlush), Flush)

struct Gl {
#define PS2_GL_FIELD(type, name) type name = nullptr;
    PS2_GL_FUNCS(PS2_GL_FIELD)
#undef PS2_GL_FIELD
};

struct GImage final : Image {
    GLuint tex = 0;
    GLuint depth = 0; // DEC-146: depth buffer of a Z image (native drawing), made at its first use
};
GImage* G(Image* i) { return static_cast<GImage*>(i); }

void APIENTRY on_debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg, const void* user) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || type == GL_DEBUG_TYPE_PERFORMANCE || type == GL_DEBUG_TYPE_OTHER) return;
    ++static_cast<Dev*>(const_cast<void*>(user))->validation_messages;
    std::fprintf(stderr, "ps2_gpu OpenGL debug: %s\n", msg);
}

class GlDev final : public Dev {
public:
    ~GlDev() override;
    bool init(const DevOptions& o, char* err, size_t err_size);

    const char* name() const override { return name_.c_str(); }
    bool interlock() const override { return interlock_; }
    // DEC-122: OpenGL does not say integrated or discrete; Mesa's software
    // drivers are known by name
    int kind() const override {
        return name_.find("llvmpipe") != std::string::npos || name_.find("softpipe") != std::string::npos ||
                       name_.find("SwiftShader") != std::string::npos
                   ? 1
                   : 0;
    }
    uint32_t max_dim() const override { return max_dim_; }
    uint32_t max_viewport() const override { return max_viewport_; }
    size_t max_storage() const override { return max_storage_; }
    void acquire() override;
    void release() override;

    Image* make_image(uint32_t w, uint32_t h) override;
    void free_image(Image* im) override;
    uint32_t* stage(Stage s, size_t words) override;
    bool ensure(Buf b, size_t bytes, bool* grown) override;
    void upload(Buf b, size_t offset, const void* data, size_t bytes) override;

    void begin() override { check("before begin"); }
    void stage_to_image(Stage s, size_t off, uint32_t row_len, Image* im, int x, int y, uint32_t w, uint32_t h) override;
    void image_to_stage(Image* im, int x, int y, uint32_t w, uint32_t h, Stage s, size_t off, uint32_t row_len) override;
    void stage_to_image_scaled(Stage s, size_t off, Image* dst, int x, int y, uint32_t w, uint32_t h) override;
    void copy_image(Image* src, Image* dst, int x, int y, uint32_t w, uint32_t h) override;
    void draw(const Pass& p, const Group* groups, size_t n) override;
    bool native() const override { return prog_n_ != 0; } // DEC-146
    void draw_native(const Pass& p, uint32_t nverts, int ax, int ay, uint32_t aw, uint32_t ah) override;
    bool submit() override;
    // DEC-152: picture slots and the presentation
    bool slots() const override { return true; }
    bool picture_slot(int slot, Image* src, uint32_t w, uint32_t h, const PicCopy* c, size_t n) override;
    int present_kind() const override { return 2; }
    bool present_start(uint64_t surface) override;
    void present_stop() override;
    int present(const PresentView& v) override;
    int present_vsync() const override { return vsync_now_; }

private:
    void bind_draw(const Pass& p, GLuint prog); // the program's uniform block, images and buffers
    GLuint program(const char* vs_src, const char* vs_defs, const char* fs_src, const char* fs_defs, std::string& log);
    bool check(const char* what);
    void sync();  // the shader's image stores before a transfer
    GLuint compile(GLenum type, const char* src, const char* defines, std::string& log);

    SDL_Window* win_ = nullptr;
    SDL_GLContext ctx_ = nullptr;
    bool video_ = false;
    int depth_ = 0;
    Gl gl_;
    std::string name_;
    bool interlock_ = false;
    uint32_t max_dim_ = 4096, max_viewport_ = 4096;
    size_t max_storage_ = size_t{16} << 20; // GL 4.3 minimum
    GLuint prog_ = 0, vao_ = 0, draw_fbo_ = 0, read_fbo_ = 0, ubo_ = 0;
    GLuint prog_n_ = 0, prog_zd_ = 0, prog_zb_ = 0, native_fbo_ = 0, empty_vao_ = 0; // DEC-146
    GLuint bufs_[B_COUNT] = {};
    size_t buf_size_[B_COUNT] = {};
    std::vector<uint32_t> stages_[ST_COUNT];
    std::vector<uint32_t> scaled_;
    bool drawn_ = false; // image stores since the last barrier
    // DEC-152: picture slots (renderer's context) and the presentation
    // (presenting thread's context, sharing the objects)
    struct GSlot {
        GLuint tex = 0;
        uint32_t w = 0, h = 0;
        GLsync written = nullptr; // the copy into it (waited for by the presentation)
        GLsync read = nullptr;    // the blit from it (waited for by the next copy)
    };
    GSlot slots_[kSlots];
    std::mutex sync_m_;           // the fences, handed between the threads
    std::recursive_mutex ctx_m_;  // the renderer's context: current on one thread at a time
    SDL_Window* pwin_ = nullptr;
    SDL_GLContext pctx_ = nullptr;
    Gl pgl_;
    GLuint pread_ = 0, pmid_fbo_ = 0, pcpu_ = 0, pmid_ = 0;
    uint32_t pcpu_w_ = 0, pcpu_h_ = 0, pmid_w_ = 0, pmid_h_ = 0;
    int pvsync_ = -1, vsync_now_ = 0;
    bool ok_ = true;     // no error in this submission
};

bool GlDev::check(const char* what) {
    bool ok = true;
    // bounded: without a current context glGetError answers an error for ever
    // (ISSUE-152)
    int left = 16;
    for (GLenum e; left > 0 && (e = gl_.GetError()) != GL_NO_ERROR; --left) {
        ++api_errors;
        ok = false;
        std::fprintf(stderr, "ps2_gpu (OpenGL): error 0x%x %s%s\n", e, what, SDL_GL_GetCurrentContext() == ctx_ ? "" : " (context not current)");
    }
    ok_ = ok_ && ok;
    return ok;
}

void GlDev::acquire() {
    ctx_m_.lock(); // DEC-152: the presenting thread takes it once (present_start)
    if (depth_++ == 0 && SDL_GL_GetCurrentContext() != ctx_ && !SDL_GL_MakeCurrent(win_, ctx_)) {
        ++api_errors;
        std::fprintf(stderr, "ps2_gpu (OpenGL): context not made current: %s\n", SDL_GetError());
    }
}

// A context is current on one thread at a time: free it after each entry
// point, as the renderer may be called from the game thread and from the
// thread that shows the pictures.
void GlDev::release() {
    if (--depth_ == 0) SDL_GL_MakeCurrent(win_, nullptr);
    ctx_m_.unlock();
}

Image* GlDev::make_image(uint32_t w, uint32_t h) {
    auto* im = new GImage();
    im->w = w;
    im->h = h;
    gl_.GenTextures(1, &im->tex);
    gl_.BindTexture(GL_TEXTURE_2D, im->tex);
    gl_.TexStorage2D(GL_TEXTURE_2D, 1, GL_R32UI, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    if (!check("making an image")) { free_image(im); return nullptr; }
    return im;
}

void GlDev::free_image(Image* im) {
    if (!im) return;
    gl_.DeleteTextures(1, &G(im)->tex);
    if (G(im)->depth) gl_.DeleteTextures(1, &G(im)->depth);
    delete im;
}

uint32_t* GlDev::stage(Stage s, size_t words) {
    if (stages_[s].size() < words) stages_[s].resize(words);
    return stages_[s].data();
}

bool GlDev::ensure(Buf b, size_t bytes, bool* grown) {
    if (buf_size_[b] >= bytes) return true;
    size_t size = std::max(bytes, buf_size_[b] * 2);
    const GLenum target = b == B_VERT ? GL_ARRAY_BUFFER : GL_SHADER_STORAGE_BUFFER;
    gl_.BindBuffer(target, bufs_[b]);
    gl_.BufferData(target, static_cast<GLsizeiptr>(size), nullptr, GL_DYNAMIC_DRAW);
    gl_.BindBuffer(target, 0);
    if (grown) *grown = true;
    if (!check("growing a buffer")) return false;
    buf_size_[b] = size;
    return true;
}

void GlDev::upload(Buf b, size_t offset, const void* data, size_t bytes) {
    if (!bytes || offset + bytes > buf_size_[b]) return;
    const GLenum target = b == B_VERT ? GL_ARRAY_BUFFER : GL_SHADER_STORAGE_BUFFER;
    gl_.BindBuffer(target, bufs_[b]);
    gl_.BufferSubData(target, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(bytes), data);
    gl_.BindBuffer(target, 0);
}

void GlDev::sync() {
    if (drawn_) gl_.MemoryBarrier(GL_ALL_BARRIER_BITS);
    drawn_ = false;
}

void GlDev::stage_to_image(Stage s, size_t off, uint32_t row_len, Image* im, int x, int y, uint32_t w, uint32_t h) {
    sync();
    gl_.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl_.PixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(row_len));
    gl_.BindTexture(GL_TEXTURE_2D, G(im)->tex);
    gl_.TexSubImage2D(GL_TEXTURE_2D, 0, x, y, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RED_INTEGER, GL_UNSIGNED_INT,
                      stages_[s].data() + off);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

void GlDev::image_to_stage(Image* im, int x, int y, uint32_t w, uint32_t h, Stage s, size_t off, uint32_t row_len) {
    sync();
    gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo_);
    gl_.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, G(im)->tex, 0);
    gl_.ReadBuffer(GL_COLOR_ATTACHMENT0);
    gl_.PixelStorei(GL_PACK_ALIGNMENT, 4);
    gl_.PixelStorei(GL_PACK_ROW_LENGTH, static_cast<GLint>(row_len));
    gl_.ReadPixels(x, y, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RED_INTEGER, GL_UNSIGNED_INT, stages_[s].data() + off);
    gl_.PixelStorei(GL_PACK_ROW_LENGTH, 0);
    gl_.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    gl_.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
}

// enlarged on the CPU (each word repeated sx x sy times), then uploaded:
// exact, and a 64 x 32 page is at most 256 x 128 words
void GlDev::stage_to_image_scaled(Stage s, size_t off, Image* dst, int x, int y, uint32_t w, uint32_t h) {
    const uint32_t* src = stages_[s].data() + off;
    if (!w || !h) return;
    scaled_.resize(size_t{w} * h);
    for (uint32_t row = 0; row < h; ++row) {
        const uint32_t* line = src + size_t{row * 32u / h} * 64u;
        uint32_t* o = scaled_.data() + size_t{row} * w;
        for (uint32_t col = 0; col < w; ++col) o[col] = line[col * 64u / w];
    }
    sync();
    gl_.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl_.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    gl_.BindTexture(GL_TEXTURE_2D, G(dst)->tex);
    gl_.TexSubImage2D(GL_TEXTURE_2D, 0, x, y, static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                      GL_RED_INTEGER, GL_UNSIGNED_INT, scaled_.data());
    gl_.BindTexture(GL_TEXTURE_2D, 0);
}

void GlDev::copy_image(Image* src, Image* dst, int x, int y, uint32_t w, uint32_t h) {
    sync();
    gl_.CopyImageSubData(G(src)->tex, GL_TEXTURE_2D, 0, x, y, 0, G(dst)->tex, GL_TEXTURE_2D, 0, x, y, 0, static_cast<GLsizei>(w),
                         static_cast<GLsizei>(h), 1);
}

void GlDev::bind_draw(const Pass& p, GLuint prog) {
    gl_.UseProgram(prog);
    gl_.BindVertexArray(vao_);
    gl_.BindBufferBase(GL_UNIFORM_BUFFER, 0, ubo_);
    gl_.BindBuffer(GL_UNIFORM_BUFFER, ubo_);
    gl_.BufferSubData(GL_UNIFORM_BUFFER, 0, sizeof p.pc, &p.pc);
    gl_.BindBuffer(GL_UNIFORM_BUFFER, 0);
    gl_.BindImageTexture(0, G(p.fb)->tex, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    gl_.BindImageTexture(1, G(p.zb)->tex, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    gl_.BindImageTexture(5, G(p.src ? p.src : p.zb)->tex, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    gl_.BindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, bufs_[B_PRIM]);
    gl_.BindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, bufs_[B_VRAM]);
    gl_.BindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, bufs_[B_CLUT]);
    gl_.BindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, bufs_[B_REP]);
}

void GlDev::draw(const Pass& p, const Group* groups, size_t n) {
    // transfers into the images before the shader reads them
    gl_.MemoryBarrier(GL_ALL_BARRIER_BITS);
    bind_draw(p, prog_);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, draw_fbo_);
    gl_.FramebufferParameteri(GL_DRAW_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, static_cast<GLint>(p.vw));
    gl_.FramebufferParameteri(GL_DRAW_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_HEIGHT, static_cast<GLint>(p.vh));
    gl_.Viewport(0, 0, static_cast<GLsizei>(p.vw), static_cast<GLsizei>(p.vh));
    gl_.Enable(GL_SCISSOR_TEST);
    gl_.Scissor(p.sc_x, p.sc_y, static_cast<GLsizei>(p.sc_w), static_cast<GLsizei>(p.sc_h));
    for (size_t g = 0; g < n; ++g) {
        if (g) gl_.MemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        gl_.DrawArrays(GL_TRIANGLES, static_cast<GLint>(groups[g].first), static_cast<GLsizei>(groups[g].count));
    }
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    gl_.BindVertexArray(0);
    gl_.UseProgram(0);
    drawn_ = true;
}

// DEC-146: the Z image's values over the area to the depth texture, the
// primitives drawn in order with the depth test into the frame image as a
// colour attachment, then the depth back to the Z image (bits 24..31 kept).
void GlDev::draw_native(const Pass& p, uint32_t nverts, int ax, int ay, uint32_t aw, uint32_t ah) {
    if (!nverts || !aw || !ah) return;
    GImage* z = G(p.zb);
    if (!z->depth) {
        gl_.GenTextures(1, &z->depth);
        gl_.BindTexture(GL_TEXTURE_2D, z->depth);
        gl_.TexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, static_cast<GLsizei>(z->w), static_cast<GLsizei>(z->h));
        gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl_.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
        gl_.BindTexture(GL_TEXTURE_2D, 0);
        if (!check("making a depth texture")) return;
    }
    const int x1 = std::min({ax + static_cast<int>(aw), static_cast<int>(p.fb->w), static_cast<int>(z->w)});
    const int y1 = std::min({ay + static_cast<int>(ah), static_cast<int>(p.fb->h), static_cast<int>(z->h)});
    if (x1 <= ax || y1 <= ay) return;
    gl_.MemoryBarrier(GL_ALL_BARRIER_BITS);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, native_fbo_);
    gl_.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, G(p.fb)->tex, 0);
    gl_.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, z->depth, 0);
    gl_.Viewport(0, 0, static_cast<GLsizei>(p.vw), static_cast<GLsizei>(p.vh));
    gl_.Enable(GL_SCISSOR_TEST);
    gl_.Scissor(ax, ay, x1 - ax, y1 - ay);
    gl_.Enable(GL_DEPTH_TEST);
    gl_.DepthMask(GL_TRUE);
    // Z image -> depth
    gl_.UseProgram(prog_zd_);
    gl_.BindVertexArray(empty_vao_);
    gl_.BindImageTexture(1, z->tex, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    gl_.DepthFunc(GL_ALWAYS);
    gl_.ColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    gl_.DrawArrays(GL_TRIANGLES, 0, 3);
    // the primitives, in order
    bind_draw(p, prog_n_);
    gl_.DepthFunc(GL_GEQUAL);
    gl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_.DrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(nverts));
    gl_.Disable(GL_DEPTH_TEST);
    gl_.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
    gl_.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    // depth -> Z image (the depth texture is no longer attached: read as a texture)
    gl_.MemoryBarrier(GL_ALL_BARRIER_BITS);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, draw_fbo_);
    gl_.FramebufferParameteri(GL_DRAW_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_WIDTH, static_cast<GLint>(p.vw));
    gl_.FramebufferParameteri(GL_DRAW_FRAMEBUFFER, GL_FRAMEBUFFER_DEFAULT_HEIGHT, static_cast<GLint>(p.vh));
    gl_.UseProgram(prog_zb_);
    gl_.BindVertexArray(empty_vao_);
    gl_.BindImageTexture(1, z->tex, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    gl_.ActiveTexture(GL_TEXTURE0);
    gl_.BindTexture(GL_TEXTURE_2D, z->depth);
    gl_.DrawArrays(GL_TRIANGLES, 0, 3);
    gl_.BindTexture(GL_TEXTURE_2D, 0);
    gl_.Disable(GL_SCISSOR_TEST);
    gl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    gl_.BindVertexArray(0);
    gl_.UseProgram(0);
    drawn_ = true;
}

bool GlDev::submit() {
    sync();
    bool ok = check("in a submission") && ok_;
    ok_ = true;
    return ok;
}

GLuint GlDev::compile(GLenum type, const char* src, const char* defines, std::string& log) {
    // #version 450 of the Vulkan source -> 430 core, then the defines
    std::string s = src;
    const std::string v = "#version 450";
    size_t at = s.find(v);
    if (at == std::string::npos) { log = "no #version line"; return 0; }
    s.replace(at, v.size(), std::string("#version 430 core\n") + defines);
    GLuint sh = gl_.CreateShader(type);
    const char* p = s.c_str();
    gl_.ShaderSource(sh, 1, &p, nullptr);
    gl_.CompileShader(sh);
    GLint ok = 0;
    gl_.GetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[2048] = "";
        gl_.GetShaderInfoLog(sh, sizeof buf, nullptr, buf);
        log = buf;
        gl_.DeleteShader(sh);
        return 0;
    }
    return sh;
}

GLuint GlDev::program(const char* vs_src, const char* vs_defs, const char* fs_src, const char* fs_defs, std::string& log) {
    GLuint vs = compile(GL_VERTEX_SHADER, vs_src, vs_defs, log);
    if (!vs) { log = "vertex shader: " + log; return 0; }
    GLuint fs = compile(GL_FRAGMENT_SHADER, fs_src, fs_defs, log);
    if (!fs) { gl_.DeleteShader(vs); log = "fragment shader: " + log; return 0; }
    GLuint prog = gl_.CreateProgram();
    gl_.AttachShader(prog, vs);
    gl_.AttachShader(prog, fs);
    gl_.LinkProgram(prog);
    gl_.DeleteShader(vs);
    gl_.DeleteShader(fs);
    GLint linked = 0;
    gl_.GetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char buf[2048] = "";
        gl_.GetProgramInfoLog(prog, sizeof buf, nullptr, buf);
        log = std::string("shader link: ") + buf;
        gl_.DeleteProgram(prog);
        return 0;
    }
    return prog;
}

bool GlDev::init(const DevOptions& opt, char* err, size_t err_size) {
    auto set_err = [&](const std::string& m) { if (err && err_size) std::snprintf(err, err_size, "%s", m.c_str()); return false; };
#if !defined(_WIN32)
    // Mesa's software rasterizer (llvmpipe) for reproducible tests: with
    // GLVND, Mesa's vendor library must be chosen too (else the GPU driver
    // answers). The drivers of other systems have none. Before the first
    // OpenGL use of the process: the presentation then uses it too.
    if (opt.prefer_software) {
        SDL_setenv_unsafe("LIBGL_ALWAYS_SOFTWARE", "1", 1);
        SDL_setenv_unsafe("__GLX_VENDOR_LIBRARY_NAME", "mesa", 0);
        const char* mesa_egl = "/usr/share/glvnd/egl_vendor.d/50_mesa.json";
        if (FILE* f = std::fopen(mesa_egl, "rb")) {
            std::fclose(f);
            SDL_setenv_unsafe("__EGL_VENDOR_LIBRARY_FILENAMES", mesa_egl, 0);
        }
    }
#endif
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return set_err(std::string("SDL video: ") + SDL_GetError());
    video_ = true;
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    if (opt.validation) SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
    win_ = SDL_CreateWindow("ps2-native renderer", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win_) { SDL_GL_ResetAttributes(); return set_err(std::string("window: ") + SDL_GetError()); }
    ctx_ = SDL_GL_CreateContext(win_);
    SDL_GL_ResetAttributes(); // the presentation's renderer sets its own
    if (!ctx_) return set_err(std::string("no OpenGL 4.3 core context: ") + SDL_GetError());
    SDL_GL_MakeCurrent(win_, ctx_);
    ctx_m_.lock();
    ++depth_; // released at the end of ps2_gpu_create (core)
#define PS2_GL_LOAD(type, name)                                                                     \
    gl_.name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name));                           \
    if (!gl_.name && std::strcmp(#name, "DebugMessageCallback") != 0) return set_err("OpenGL function gl" #name " missing");
    PS2_GL_FUNCS(PS2_GL_LOAD)
#undef PS2_GL_LOAD
    GLint major = 0, minor = 0;
    gl_.GetIntegerv(GL_MAJOR_VERSION, &major);
    gl_.GetIntegerv(GL_MINOR_VERSION, &minor);
    if (major * 10 + minor < 43) return set_err("OpenGL " + std::to_string(major) + "." + std::to_string(minor) + " < 4.3");
    const char* rend = reinterpret_cast<const char*>(gl_.GetString(GL_RENDERER));
    name_ = rend ? rend : "OpenGL";
    GLint n = 0;
    gl_.GetIntegerv(GL_NUM_EXTENSIONS, &n);
    bool has_il = false, has_debug = false;
    for (GLint i = 0; i < n; ++i) {
        const char* e = reinterpret_cast<const char*>(gl_.GetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (!e) continue;
        has_il |= std::strcmp(e, "GL_ARB_fragment_shader_interlock") == 0;
        has_debug |= std::strcmp(e, "GL_KHR_debug") == 0;
    }
    interlock_ = has_il && !opt.no_interlock;
    if (opt.validation && has_debug && gl_.DebugMessageCallback) {
        gl_.Enable(GL_DEBUG_OUTPUT);
        gl_.Enable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        gl_.DebugMessageCallback(on_debug, static_cast<Dev*>(this));
    }
    GLint tex = 0, fw = 0, fh = 0, vp[2] = {0, 0};
    gl_.GetIntegerv(GL_MAX_TEXTURE_SIZE, &tex);
    gl_.GetIntegerv(GL_MAX_FRAMEBUFFER_WIDTH, &fw);
    gl_.GetIntegerv(GL_MAX_FRAMEBUFFER_HEIGHT, &fh);
    gl_.GetIntegerv(GL_MAX_VIEWPORT_DIMS, vp);
    max_dim_ = static_cast<uint32_t>(std::max(0, std::min({tex, fw, fh})));
    max_viewport_ = static_cast<uint32_t>(std::max(0, std::min({vp[0], vp[1], fw, fh})));
    GLint ssbo = 0; // ISSUE-120 (Mesa: 128 MiB; a value past 2 GiB may read negative)
    gl_.GetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &ssbo);
    max_storage_ = ssbo < 0 ? size_t{1} << 31 : std::max<size_t>(static_cast<size_t>(ssbo), size_t{16} << 20);
    if (max_dim_ < kDim || max_viewport_ < kDim) return set_err("OpenGL limits below 2048");

    std::string log;
    prog_ = program(gs_draw_vert_glsl, "", gs_draw_frag_glsl, interlock_ ? "#define PS2_INTERLOCK 1\n" : "", log);
    if (!prog_) return set_err(log);
    // DEC-146: native drawing; without it (or PS2_NATIVE_DRAW=0) the layered draw only
    const char* nd = std::getenv("PS2_NATIVE_DRAW");
    if (!(nd && nd[0] == '0')) {
        prog_zd_ = program(gs_zconv_vert_glsl, "", gs_zconv_frag_glsl, "#define TO_DEPTH 1\n", log);
        prog_zb_ = prog_zd_ ? program(gs_zconv_vert_glsl, "", gs_zconv_frag_glsl, "", log) : 0;
        prog_n_ = prog_zb_ ? program(gs_draw_vert_glsl, "#define PS2_NATIVE 1\n", gs_draw_frag_glsl, "#define PS2_NATIVE 1\n", log) : 0;
        if (!prog_n_) std::fprintf(stderr, "ps2_gpu (OpenGL): native drawing unavailable: %s\n", log.c_str());
        else {
            gl_.GenFramebuffers(1, &native_fbo_);
            gl_.GenVertexArrays(1, &empty_vao_);
        }
    }

    gl_.GenBuffers(B_COUNT, bufs_);
    gl_.GenBuffers(1, &ubo_);
    gl_.BindBuffer(GL_UNIFORM_BUFFER, ubo_);
    gl_.BufferData(GL_UNIFORM_BUFFER, sizeof(PushConstants), nullptr, GL_DYNAMIC_DRAW);
    gl_.BindBuffer(GL_UNIFORM_BUFFER, 0);
    gl_.GenFramebuffers(1, &draw_fbo_);
    gl_.GenFramebuffers(1, &read_fbo_);
    gl_.GenVertexArrays(1, &vao_);
    gl_.BindVertexArray(vao_);
    gl_.BindBuffer(GL_ARRAY_BUFFER, bufs_[B_VERT]);
    gl_.BufferData(GL_ARRAY_BUFFER, 64 * 1024, nullptr, GL_DYNAMIC_DRAW);
    buf_size_[B_VERT] = 64 * 1024;
    const auto at = [](size_t o) { return reinterpret_cast<const void*>(o); };
    for (GLuint i = 0; i < 5; ++i) gl_.EnableVertexAttribArray(i);
    gl_.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), at(offsetof(Vertex, x)));
    gl_.VertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), at(offsetof(Vertex, r)));
    gl_.VertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(Vertex), at(offsetof(Vertex, z)));
    gl_.VertexAttribIPointer(3, 1, GL_UNSIGNED_INT, sizeof(Vertex), at(offsetof(Vertex, pid)));
    gl_.VertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), at(offsetof(Vertex, s)));
    gl_.BindVertexArray(0);
    gl_.BindBuffer(GL_ARRAY_BUFFER, 0);
    if (!check("at creation")) return set_err("OpenGL errors at creation");
    return true;
}

// ---- DEC-152: picture slots and the presentation (OpenGL) ----------------
// The slots are RGBA8 textures of the renderer's context, filled with
// glCopyImageSubData from the GS images (R32UI and RGBA8: the same 32-bit
// view class, the bits copied as they are: bytes R, G, B, A). The
// presenting thread has its own context on the game window, sharing the
// renderer's objects; it blits the slot onto the window (y flipped: the
// default framebuffer's first row is the bottom one). Fences order the two
// contexts: written (the copy before the blit), read (the blit before the
// next copy into the slot).
bool GlDev::picture_slot(int slot, Image* src, uint32_t w, uint32_t h, const PicCopy* c, size_t n) {
    if (slot < 0 || slot >= kSlots || !w || !h || !n) return false;
    sync();
    GSlot& s = slots_[slot];
    GLsync r = nullptr;
    {
        std::lock_guard<std::mutex> g(sync_m_);
        std::swap(r, s.read);
    }
    if (r) {
        gl_.WaitSync(r, 0, GL_TIMEOUT_IGNORED);
        gl_.DeleteSync(r);
    }
    if (!s.tex || s.w != w || s.h != h) {
        if (s.tex) gl_.DeleteTextures(1, &s.tex);
        s.tex = 0;
        s.w = s.h = 0;
        gl_.GenTextures(1, &s.tex);
        gl_.BindTexture(GL_TEXTURE_2D, s.tex);
        gl_.TexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
        gl_.BindTexture(GL_TEXTURE_2D, 0);
        if (!check("making a picture slot")) return false;
        s.w = w;
        s.h = h;
    }
    for (size_t i = 0; i < n; ++i)
        gl_.CopyImageSubData(G(src)->tex, GL_TEXTURE_2D, 0, c[i].sx, c[i].sy, 0, s.tex, GL_TEXTURE_2D, 0, c[i].dx, c[i].dy, 0,
                             static_cast<GLsizei>(c[i].w), static_cast<GLsizei>(c[i].h), 1);
    GLsync done = gl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    gl_.Flush(); // the fence seen by the other context
    {
        std::lock_guard<std::mutex> g(sync_m_);
        std::swap(done, s.written);
    }
    if (done) gl_.DeleteSync(done); // never waited for (the picture was not shown)
    return check("copying a picture slot");
}

bool GlDev::present_start(uint64_t surface) {
    present_stop();
    if (!surface) return false;
    auto* w = reinterpret_cast<SDL_Window*>(static_cast<uintptr_t>(surface));
    acquire(); // the renderer's context current here: the new one shares its objects
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    SDL_GLContext p = SDL_GL_CreateContext(w);
    SDL_GL_ResetAttributes();
    release(); // (makes no context current on this thread)
    if (!p) {
        std::fprintf(stderr, "ps2_gpu (OpenGL): no presentation context: %s\n", SDL_GetError());
        return false;
    }
    if (!SDL_GL_MakeCurrent(w, p)) {
        SDL_GL_DestroyContext(p);
        return false;
    }
    pctx_ = p;
    pwin_ = w;
#define PS2_GL_LOAD_P(type, name) pgl_.name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name));
    PS2_GL_FUNCS(PS2_GL_LOAD_P)
#undef PS2_GL_LOAD_P
    pgl_.GenFramebuffers(1, &pread_);
    pgl_.GenFramebuffers(1, &pmid_fbo_);
    pvsync_ = -1;
    while (pgl_.GetError() != GL_NO_ERROR) {}
    return true;
}

void GlDev::present_stop() {
    if (!pctx_) return;
    if (SDL_GL_GetCurrentContext() != pctx_) SDL_GL_MakeCurrent(pwin_, pctx_);
    pgl_.Finish();
    pgl_.DeleteFramebuffers(1, &pread_);
    pgl_.DeleteFramebuffers(1, &pmid_fbo_);
    if (pcpu_) pgl_.DeleteTextures(1, &pcpu_);
    if (pmid_) pgl_.DeleteTextures(1, &pmid_);
    pread_ = pmid_fbo_ = pcpu_ = pmid_ = 0;
    pcpu_w_ = pcpu_h_ = pmid_w_ = pmid_h_ = 0;
    {
        std::lock_guard<std::mutex> g(sync_m_);
        for (GSlot& s : slots_)
            if (s.read) {
                pgl_.DeleteSync(s.read);
                s.read = nullptr;
            }
    }
    SDL_GL_MakeCurrent(pwin_, nullptr);
    SDL_GL_DestroyContext(pctx_);
    pctx_ = nullptr;
    pwin_ = nullptr;
    vsync_now_ = 0;
}

int GlDev::present(const PresentView& v) {
    if (!pctx_) return -1;
    if (!v.ow || !v.oh) return 0;
    if (SDL_GL_GetCurrentContext() != pctx_ && !SDL_GL_MakeCurrent(pwin_, pctx_)) return -1;
    if (v.vsync != pvsync_) {
        int iv = v.vsync == 2 ? -1 : v.vsync ? 1 : 0;
        if (!SDL_GL_SetSwapInterval(iv) && iv < 0) iv = SDL_GL_SetSwapInterval(1) ? 1 : 0;
        vsync_now_ = iv < 0 ? 2 : iv;
        pvsync_ = v.vsync;
    }
    GLuint src = 0;
    GSlot* slot = nullptr;
    if (v.slot >= 0 && v.slot < kSlots && slots_[v.slot].tex && slots_[v.slot].w == v.pw && slots_[v.slot].h == v.ph) {
        slot = &slots_[v.slot];
        GLsync wr = nullptr;
        {
            std::lock_guard<std::mutex> g(sync_m_);
            std::swap(wr, slot->written);
        }
        if (wr) {
            pgl_.WaitSync(wr, 0, GL_TIMEOUT_IGNORED);
            pgl_.DeleteSync(wr);
        }
        src = slot->tex;
    } else if (v.pixels && v.pw && v.ph) {
        if (!pcpu_ || pcpu_w_ != v.pw || pcpu_h_ != v.ph) {
            if (pcpu_) pgl_.DeleteTextures(1, &pcpu_);
            pgl_.GenTextures(1, &pcpu_);
            pgl_.BindTexture(GL_TEXTURE_2D, pcpu_);
            pgl_.TexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, static_cast<GLsizei>(v.pw), static_cast<GLsizei>(v.ph));
            pcpu_w_ = v.pw;
            pcpu_h_ = v.ph;
        }
        pgl_.BindTexture(GL_TEXTURE_2D, pcpu_);
        pgl_.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
        pgl_.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(v.pw), static_cast<GLsizei>(v.ph), GL_RGBA, GL_UNSIGNED_BYTE, v.pixels);
        pgl_.BindTexture(GL_TEXTURE_2D, 0);
        src = pcpu_;
    }
    const bool sharp = src && v.mw && v.mh;
    if (sharp && (!pmid_ || pmid_w_ != v.mw || pmid_h_ != v.mh)) {
        if (pmid_) pgl_.DeleteTextures(1, &pmid_);
        pgl_.GenTextures(1, &pmid_);
        pgl_.BindTexture(GL_TEXTURE_2D, pmid_);
        pgl_.TexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, static_cast<GLsizei>(v.mw), static_cast<GLsizei>(v.mh));
        pgl_.BindTexture(GL_TEXTURE_2D, 0);
        pgl_.BindFramebuffer(GL_FRAMEBUFFER, pmid_fbo_);
        pgl_.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, pmid_, 0);
        pgl_.BindFramebuffer(GL_FRAMEBUFFER, 0);
        pmid_w_ = v.mw;
        pmid_h_ = v.mh;
    }
    pgl_.Disable(GL_SCISSOR_TEST);
    pgl_.ColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    pgl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    pgl_.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    pgl_.Clear(GL_COLOR_BUFFER_BIT);
    if (src && v.dw && v.dh) {
        pgl_.BindFramebuffer(GL_READ_FRAMEBUFFER, pread_);
        pgl_.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src, 0);
        pgl_.ReadBuffer(GL_COLOR_ATTACHMENT0);
        GLint sw = static_cast<GLint>(v.pw), sh = static_cast<GLint>(v.ph);
        if (sharp) { // whole multiples first (nearest), then bilinear
            pgl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, pmid_fbo_);
            pgl_.BlitFramebuffer(0, 0, sw, sh, 0, 0, static_cast<GLint>(v.mw), static_cast<GLint>(v.mh), GL_COLOR_BUFFER_BIT, GL_NEAREST);
            pgl_.BindFramebuffer(GL_READ_FRAMEBUFFER, pmid_fbo_);
            pgl_.ReadBuffer(GL_COLOR_ATTACHMENT0);
            sw = static_cast<GLint>(v.mw);
            sh = static_cast<GLint>(v.mh);
            pgl_.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        }
        const GLint oh = static_cast<GLint>(v.oh);
        pgl_.BlitFramebuffer(0, 0, sw, sh, v.dx, oh - v.dy, v.dx + static_cast<GLint>(v.dw), oh - v.dy - static_cast<GLint>(v.dh), GL_COLOR_BUFFER_BIT,
                             sharp || v.linear ? GL_LINEAR : GL_NEAREST);
        pgl_.BindFramebuffer(GL_READ_FRAMEBUFFER, pread_);
        pgl_.FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        pgl_.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    }
    if (slot) { // the next copy into the slot waits for this blit
        GLsync rd = pgl_.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        pgl_.Flush();
        {
            std::lock_guard<std::mutex> g(sync_m_);
            std::swap(rd, slot->read);
        }
        if (rd) pgl_.DeleteSync(rd);
    }
    if (v.shot) {
        std::vector<uint8_t> rows(size_t{v.ow} * v.oh * 4u);
        pgl_.BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        pgl_.ReadBuffer(GL_BACK);
        pgl_.PixelStorei(GL_PACK_ALIGNMENT, 4);
        pgl_.PixelStorei(GL_PACK_ROW_LENGTH, 0);
        pgl_.ReadPixels(0, 0, static_cast<GLsizei>(v.ow), static_cast<GLsizei>(v.oh), GL_RGBA, GL_UNSIGNED_BYTE, rows.data());
        for (uint32_t y = 0; y < v.oh; ++y) { // bottom row first
            std::memcpy(v.shot + size_t{y} * v.ow * 4u, rows.data() + size_t{v.oh - 1u - y} * v.ow * 4u, size_t{v.ow} * 4u);
            for (uint32_t x = 0; x < v.ow; ++x) v.shot[(size_t{y} * v.ow + x) * 4u + 3u] = 255;
        }
    }
    bool ok = true;
    for (GLenum e; (e = pgl_.GetError()) != GL_NO_ERROR;) {
        ++api_errors;
        ok = false;
        std::fprintf(stderr, "ps2_gpu (OpenGL): error 0x%x presenting\n", e);
    }
    if (!SDL_GL_SwapWindow(pwin_)) ok = false;
    return ok ? 1 : -1;
}

GlDev::~GlDev() {
    present_stop();
    if (ctx_) {
        if (SDL_GL_GetCurrentContext() != ctx_) SDL_GL_MakeCurrent(win_, ctx_);
        for (GSlot& sl : slots_) {
            if (sl.tex && gl_.DeleteTextures) gl_.DeleteTextures(1, &sl.tex);
            if (sl.written && gl_.DeleteSync) gl_.DeleteSync(sl.written);
            if (sl.read && gl_.DeleteSync) gl_.DeleteSync(sl.read);
        }
        if (gl_.DeleteProgram) {
            gl_.DeleteProgram(prog_);
            for (GLuint q : {prog_n_, prog_zd_, prog_zb_})
                if (q) gl_.DeleteProgram(q);
            if (native_fbo_) gl_.DeleteFramebuffers(1, &native_fbo_);
            if (empty_vao_) gl_.DeleteVertexArrays(1, &empty_vao_);
            gl_.DeleteBuffers(B_COUNT, bufs_);
            gl_.DeleteBuffers(1, &ubo_);
            gl_.DeleteFramebuffers(1, &draw_fbo_);
            gl_.DeleteFramebuffers(1, &read_fbo_);
            gl_.DeleteVertexArrays(1, &vao_);
        }
        SDL_GL_MakeCurrent(win_, nullptr);
        SDL_GL_DestroyContext(ctx_);
    }
    if (win_) SDL_DestroyWindow(win_);
    if (video_) SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

} // namespace

Dev* make_opengl(const DevOptions& o, char* err, size_t err_size) {
    auto* d = new GlDev();
    if (!d->init(o, err, err_size)) { delete d; return nullptr; }
    d->release();
    return d;
}

} // namespace ps2gpu
