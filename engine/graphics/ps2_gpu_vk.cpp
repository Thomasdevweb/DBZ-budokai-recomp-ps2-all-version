// FR : Rendu Vulkan 1.3, ou 1.1 (telephones plus anciens, DEC-162).
// Vulkan backend of the GPU renderer (ps2_gpu_dev.hpp). Storage images
// in the GENERAL layout, one command buffer recorded between begin() and
// submit(), a memory barrier between two operations, dynamic rendering
// without attachments. DEC-162: a Vulkan 1.1 device (or one without dynamic
// rendering) draws in render pass objects with cached framebuffers instead.
#include "graphics/ps2_gpu_dev.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "gs_draw_frag.h"
#include "gs_draw_frag_il.h"
#include "gs_draw_tile.h"
#include "gs_draw_vert.h"
#include "gs_draw_frag_native.h"
#include "gs_draw_frag_blend.h"
#include "gs_draw_frag_dtex.h"
#include "gs_draw_frag_il_dtex.h"
#include "gs_draw_frag_native_dtex.h"
#include "gs_draw_frag_blend_dtex.h"
#include "gs_draw_frag_one.h"
#include "gs_draw_frag_one_dtex.h"
#include "gs_draw_frag_onez.h"
#include "gs_draw_frag_onez_dtex.h"
#include "gs_draw_frag_spec.h"
#include "gs_draw_frag_spec_one.h"
#include "gs_draw_frag_spec_onez.h"
#include "gs_draw_vert_spec.h"
#include "gs_draw_vert_hw.h"
#include "gs_draw_frag_hw.h"
#include "gs_draw_frag_hwz.h"
#include "gs_tex_decode.h"
#include "gs_to_vram.h"
#include "gs_pick.h"
#include "gs_draw_vert_native.h"
#include "gs_zconv_frag_depth.h"
#include "gs_zconv_frag_zb.h"
#include "gs_zconv_vert.h"

namespace ps2gpu {

namespace {

struct VImage final : Image {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    bool init = false; // layout GENERAL set
    // DEC-146: the depth buffer of a Z image (native drawing), made at its first use
    VkImage depth = VK_NULL_HANDLE;
    VkDeviceMemory depth_mem = VK_NULL_HANDLE;
    VkImageView depth_view = VK_NULL_HANDLE;
    // DEC-172: where the Z words are now
    enum { Z_WORDS, Z_BOTH, Z_DEPTH } zat = Z_WORDS; // the image, both, the depth buffer only (bits 0..23)
    VkImageView cview = VK_NULL_HANDLE; // DEC-154: RGBA8 view, the colour attachment of draw_blend()
};
VImage* V(Image* i) { return static_cast<VImage*>(i); }

struct Buffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void* map = nullptr; // nullptr: device-local memory, filled through up_stage_ (DEC-132)
    VkDeviceSize size = 0;
};

// DEC-132: a copy from up_stage_ into a device-local buffer, recorded at begin()
struct PendingCopy {
    Buf dst;
    VkBufferCopy region;
};

// DEC-133: the staging buffer of the uploads into device-local buffers: a
// picture's new replacements (at most 32 MiB, ps2_gpu.cpp) and dirty pages
constexpr VkDeviceSize kUpStage = VkDeviceSize{64} << 20;
constexpr VkDeviceSize kUpStageSmall = VkDeviceSize{4} << 20; // without replacements: local memory pages (4 MiB at most per flush)

constexpr uint32_t kTmpW = kDim, kTmpH = 1024; // scratch of the enlargements: 32 x 32 pages of 64 x 32

// DEC-172: the fixed state of a kind of primitive
struct HwState { bool blended, ztest, zwrite; VkCompareOp op; };

class VkDev final : public Dev {
public:
    ~VkDev() override;
    bool init(const DevOptions& o, char* err, size_t err_size);
    void save_cache(); // DEC-169

    const char* name() const override { return name_.c_str(); }
    bool interlock() const override { return interlock_; }
    int kind() const override { return kind_; }
    uint64_t vram_mib() const override { return vram_mib_; }
    void info(Ps2GpuInfo* out) const override; // DEC-135
    uint32_t max_dim() const override { return max_dim_; }
    uint32_t max_viewport() const override { return max_viewport_; }
    size_t max_storage() const override { return max_storage_; }

    Image* make_image(uint32_t w, uint32_t h) override;
    void free_image(Image* im) override;
    uint32_t* stage(Stage s, size_t words) override;
    bool ensure(Buf b, size_t bytes, bool* grown) override;
    void upload(Buf b, size_t offset, const void* data, size_t bytes) override;

    void begin() override;
    void stage_to_image(Stage s, size_t off, uint32_t row_len, Image* im, int x, int y, uint32_t w, uint32_t h) override;
    void image_to_stage(Image* im, int x, int y, uint32_t w, uint32_t h, Stage s, size_t off, uint32_t row_len) override;
    void stage_to_image_scaled(Stage s, size_t off, Image* dst, int x, int y, uint32_t w, uint32_t h) override;
    void copy_image(Image* src, Image* dst, int x, int y, uint32_t w, uint32_t h) override;
    bool lazy_lo() const override { return true; } // DEC-159
    void copy_rects(Image* src, Image* dst, const CopyRect* r, size_t n) override;
    bool to_vram() const override { return pipeline_v_ != VK_NULL_HANDLE; } // DEC-160
    void image_to_vram(Image* im, const VramPage* p, size_t n) override;
    bool make_to_vram();
    bool pick_image(Image* src, Image* dst, const Pick& p) override; // DEC-173
    bool make_pick();
    void draw(const Pass& p, const Group* groups, size_t n) override;
    bool tiles() const override { return pipeline_c_ != VK_NULL_HANDLE; } // DEC-126
    void draw_tiles(const Pass& p, uint32_t ntiles) override;
    bool native() const override { return pipeline_n_ != VK_NULL_HANDLE; } // DEC-146
    bool blend() const override { return pipeline_b_[0] != VK_NULL_HANDLE; } // DEC-154
    // ISSUE-150: NVIDIA rounds the factor to 8 bits on an 8-bit image (measured, RTX 5060); PS2_HD_BLEND=1: used all the same
    bool blend_factor() const override {
        const char* hb = std::getenv("PS2_HD_BLEND");
        return vendor_id_ != 0x10deu || (hb && hb[0] == '1');
    }
    bool one_pass() const override { return pipeline_f_[0] != VK_NULL_HANDLE; } // DEC-170
    bool variants() const override { return variants_on_; }                     // DEC-171
    bool hw() const override { return hw_on_; }                                 // DEC-172
    bool hw_ready(const Group* groups, size_t n, bool z, bool lo) override;
    void draw_hw(const Pass& p, const Group* groups, size_t n) override;
    void draw_blend(const Pass& p, const BlendRun* runs, size_t n) override;
    void draw_native(const Pass& p, uint32_t nverts, int ax, int ay, uint32_t aw, uint32_t ah) override;
    // DEC-155: decoded textures, read by every draw shader (PS2_DTEX variants)
    bool light() const override { return lset_ != VK_NULL_HANDLE && pipeline_d_ != VK_NULL_HANDLE; }
    bool tex_make(uint32_t slot, uint32_t w, uint32_t h) override;
    void tex_decode(uint32_t slot, uint32_t t0, uint32_t t1, uint32_t texa, uint32_t clut) override;
    bool make_dtex_layout();   // before layout_ (its set 1)
    bool make_dtex_decode();
    void bind_draw_sets(VkDescriptorSet set) { // set 0, and set 1 (decoded textures) when there is one
        const VkDescriptorSet sets[2] = {set, lset_};
        vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, lset_ ? 2u : 1u, sets, 0, nullptr);
    }
    bool submit() override;
    bool submit_async() override; // DEC-124
    // DEC-151: picture slots and the presentation
    bool slots() const override { return timeline_ != VK_NULL_HANDLE; }
    bool picture_slot(int slot, Image* src, uint32_t w, uint32_t h, const PicCopy* c, size_t n) override;
    int present_kind() const override { return can_present_ && timeline_ ? 1 : 0; }
    void* present_instance() override { return can_present_ ? static_cast<void*>(instance_) : nullptr; }
    bool present_start(uint64_t surface) override;
    void present_stop() override;
    int present(const PresentView& v) override;
    int present_vsync() const override { return vsync_now_; }

    void fail(const char* what, VkResult r) {
        ++api_errors;
        std::fprintf(stderr, "ps2_gpu (Vulkan): %s failed (VkResult %d)\n", what, static_cast<int>(r));
    }

private:
    uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want) const;
    bool make_buffer(Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, bool readback, bool device_local = false);
    void record_copies(); // DEC-132: pending uploads into device-local buffers
    void free_buffer(Buffer& b);
    bool make_pipeline();
    bool make_tile_pipeline(); // DEC-126
    bool make_native_pipelines(); // DEC-146
    bool make_blend_pipelines();  // DEC-154
    bool make_one_pass();         // DEC-170
    void draw_one(const Pass& p, const Group* groups, size_t n);
    VkPipeline graphics_pipeline(const uint32_t* vs_code, size_t vs_bytes, const uint32_t* fs_code, size_t fs_bytes, VkPipelineLayout layout,
                                 bool verts, bool color, int depth, int blend = -1, int one = 0,
                                 const VkSpecializationInfo* spec = nullptr, const HwState* hw = nullptr); // depth: 0 none, 1 written always, 2 GEQUAL test and write;
                                                                      // blend >= 0 (DEC-154): RGBA8 attachment, BlendRun mode
    VkDescriptorSet draw_set(const Pass& p); // the set of draw() / draw_native()
    void write_draw_set(VkDescriptorSet set, Image* fb, Image* zb, Image* src, VkDescriptorType target);
    bool make_depth(Image* im);              // DEC-146
    void use(Image* im, bool write = true); // first use: layout GENERAL; DEC-172: its Z words, if in its depth buffer
    void sync();          // the previous operation's writes before the next one
    void end_scaled();    // records the pending enlargements
    void wait_gpu();      // DEC-124: the work of every submit_async() finished
    void wait_frame();    // DEC-163: the work last recorded in the current frame finished
    void next_frame();    // DEC-163: the next one becomes the current one
    static bool per_frame(Buf b) { return b != B_VRAM && b != B_REP; }
    // DEC-151
    bool make_rgba(uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImage& img, VkDeviceMemory& mem);
    void free_rgba(VkImage& img, VkDeviceMemory& mem);
    void wait_read(uint64_t value); // presents up to timeline value `value` finished
    bool make_swapchain(uint32_t w, uint32_t h, int vsync);
    void free_swapchain();
    bool queue_submit(const VkSubmitInfo& si, VkFence f) {
        std::lock_guard<std::mutex> g(qm_);
        const VkResult r = vkQueueSubmit(queue_, 1, &si, f);
        if (r != VK_SUCCESS) fail("vkQueueSubmit", r);
        return r == VK_SUCCESS;
    }
    void device_idle() {
        std::lock_guard<std::mutex> g(qm_);
        vkDeviceWaitIdle(dev_);
    }

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkDevice dev_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    // Vulkan 1.3 commands taken from the device, not linked: the program then
    // loads with an older Vulkan loader (libvulkan.so.1 < 1.3, older Linux
    // distributions); the device itself must still offer Vulkan 1.3.
    PFN_vkCmdBeginRendering begin_rendering_ = nullptr;
    PFN_vkCmdEndRendering end_rendering_ = nullptr;
    PFN_vkWaitSemaphores wait_semaphores_ = nullptr; // core 1.2 or VK_KHR_timeline_semaphore
    // DEC-162: Vulkan 1.1 devices: render passes, one framebuffer per
    // attachments and size (dropped with their images, free_image())
    // no attachment; R32UI + depth; RGBA8; DEC-170 (render passes on every
    // device: dynamic rendering has no attachment to read back): the frame,
    // the frame and Z
    enum PassKind { P_NONE, P_NATIVE, P_BLEND, P_HW, P_DEPTH, P_ONE, P_ONEZ, P_COUNT };
    struct FrameBuf {
        PassKind kind;
        VkImageView color, depth; // (P_ONEZ: depth is the Z words' view)
        uint32_t w, h;
        VkFramebuffer fb;
    };
    bool legacy_ = false;
    VkRenderPass rpass_[P_COUNT]{};
    std::vector<FrameBuf> fbufs_;
    void load_cache(); // DEC-169
    VkPipelineCache pcache_ = VK_NULL_HANDLE;
    std::string cache_path_;
    uint64_t cache_sum_ = 0; // of the file read, 0: none
    bool make_render_passes(int first, int end);
    bool rp_open_ = false; // the pass begun is a render pass object
    bool begin_pass(PassKind kind, const VkRect2D& area, uint32_t w, uint32_t h, VkImageView color, VkImageView depth);
    void end_pass() {
        if (rp_open_) vkCmdEndRenderPass(cmd_);
        else end_rendering_(cmd_);
    }
    uint32_t family_ = 0;
    VkPhysicalDeviceMemoryProperties memprops_{};
    std::string name_;
    bool interlock_ = false;
    int kind_ = 0;          // DEC-122
    uint64_t vram_mib_ = 0; // DEC-122
    uint32_t vendor_id_ = 0, device_id_ = 0; // DEC-135
    std::string driver_;                      // DEC-135: VkPhysicalDeviceDriverProperties::driverName
    bool mem_budget_ = false;                 // DEC-135: VK_EXT_memory_budget offered
    uint32_t max_dim_ = 4096, max_viewport_ = 4096;
    size_t max_storage_ = size_t{128} << 20;

    Buffer stages_[ST_COUNT];
    Buffer bufs_[B_COUNT];
    // DEC-132: the texture buffers (local memory, replacements) live in the
    // GPU's own memory where it has some apart from the host's: the shader
    // reads them for every textured pixel, across the bus when in host memory
    Buffer up_stage_;                  // host-visible: bytes waiting to be copied
    VkDeviceSize up_used_ = 0;         // bytes of up_stage_ in use
    std::vector<PendingCopy> pending_; // copies not recorded yet
    bool staged_uploads_ = false;      // PS2_VK_STAGED_UPLOADS=1 (tests): also a 64 KiB stage
    VkDescriptorSetLayout dsl_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_; // one per draw of a submission
    size_t sets_used_ = 0;
    // DEC-154: the last set of this submission and its images (draw_hd_blend
    // draws one buffer pair many times: the same set again)
    VkDescriptorSet last_set_ = VK_NULL_HANDLE;
    const Image* last_img_[3]{};
    // DEC-170: one pass per draw: its layout (the frame and Z words as input
    // attachments), sets, and pipelines without and with Z
    bool one_wanted_ = false;
    VkDescriptorSetLayout dsl_f_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_f_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_f_;
    size_t sets_f_used_ = 0;
    VkPipelineLayout layout_f_ = VK_NULL_HANDLE;
    VkPipeline pipeline_f_[2]{};
    // DEC-171: one pipeline per kind of primitive (Group::key, scale and
    // target), compiled by a thread while the pipeline for any primitive
    // draws in its place: the first picture that needs one never waits.
    // variants_ belongs to the drawing thread (null: not ready); the rest is
    // under vlock_. PS2_VK_VARIANTS=0 off, 1 on, sync: waits (tests, benches).
    // FR : programmes compiles en arriere-plan, sans jamais arreter l'image.
    bool variants_on_ = false, variants_sync_ = false;
    std::unordered_map<uint64_t, VkPipeline> variants_;
    std::vector<uint64_t> vqueue_;
    std::vector<std::pair<uint64_t, VkPipeline>> vdone_;
    std::atomic<bool> vfresh_{false}; // vdone_ holds something
    bool vstop_ = false;
    std::mutex vlock_;
    std::condition_variable vwake_;
    std::thread vthread_;
    // DEC-172: PS2_VK_HW=0 off. The Z of an image drawn that way stays in its
    // depth buffer until something else needs the words (use()).
    bool hw_on_ = false;
    VkPipeline pipeline_zo_ = VK_NULL_HANDLE; // Z image -> depth, alone in its rendering
    VkDescriptorSet z_set(Image* im);
    bool to_depth(Image* im);
    void from_depth(Image* im);
    VkPipeline make_variant(uint64_t key);
    VkPipeline variant(uint64_t key, bool one_scale, int target);
    void variant_loop();
    static constexpr size_t kVariants = 512;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    // DEC-126: the tile pass (compute), its own layout, pool and sets
    VkDescriptorSetLayout dsl_c_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_c_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_c_;
    size_t sets_c_used_ = 0;
    VkPipelineLayout layout_c_ = VK_NULL_HANDLE;
    VkPipeline pipeline_c_ = VK_NULL_HANDLE;
    // DEC-146: native drawing and the Z <-> depth conversions, their layout and sets
    VkPipeline pipeline_n_ = VK_NULL_HANDLE, pipeline_zd_ = VK_NULL_HANDLE, pipeline_zb_ = VK_NULL_HANDLE;
    // DEC-154: one pipeline per blend mode (BlendRun), with dual-source blending
    static constexpr int kBlendModes = 12;
    VkPipeline pipeline_b_[kBlendModes]{};
    bool dual_src_ = false;
    VkDescriptorSetLayout dsl_z_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_z_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_z_;
    size_t sets_z_used_ = 0;
    VkPipelineLayout layout_z_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    // DEC-155: decoded textures (slots): one array of the draw shaders (set
    // 1, lset_, element = slot) and one set per slot for its decoding
    struct LTex {
        VkImage img = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        uint32_t w = 0, h = 0;
        bool fresh = true; // layout UNDEFINED
        VkDescriptorSet dset[8]{}; // one per frame (DEC-163: kFrames)
    };
    static constexpr uint32_t kLSlots = 1024; // gs_draw.frag: dtexs[1024]
    bool dtex_ = false; // descriptor indexing offered (device creation)
    std::vector<LTex> ltex_;
    VkSampler lsmp_[2]{}; // REPEAT, CLAMP_TO_EDGE (gathers of the packed texels)
    VkDescriptorSetLayout dsl_l_ = VK_NULL_HANDLE, dsl_d_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_l_ = VK_NULL_HANDLE;
    VkDescriptorSet lset_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_d_ = VK_NULL_HANDLE;
    VkPipeline pipeline_d_ = VK_NULL_HANDLE;
    // DEC-160: buffer images into the GPU copy of local memory (gs_to_vram.comp)
    static constexpr uint32_t kVSets = 32; // per command buffer
    VkDescriptorSetLayout dsl_v_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_v_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_v_[kVSets]{};
    uint32_t sets_v_used_ = 0;
    VkPipelineLayout layout_v_ = VK_NULL_HANDLE;
    VkPipeline pipeline_v_ = VK_NULL_HANDLE;
    // DEC-173: buffer images taken back from their larger image (gs_pick.comp)
    static constexpr uint32_t kKSets = 4; // per command buffer (the core asks for one)
    VkDescriptorSetLayout dsl_k_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_k_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_k_[kKSets]{};
    uint32_t sets_k_used_ = 0;
    VkPipelineLayout layout_k_ = VK_NULL_HANDLE;
    VkPipeline pipeline_k_ = VK_NULL_HANDLE;
    VkCommandPool cpool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    // PS2_VK_GPU_TIMES=1 (development): GPU time of each kind of operation,
    // from a timestamp after each one (the operations are ordered by barriers)
    enum TimeCat { T_START, T_UPLOAD, T_STAGE_IN, T_READBACK, T_SCALED, T_COPY, T_DRAW_LO, T_DRAW_HD, T_NAT_LO, T_NAT_HD,
                   T_ZBACK_LO, T_ZBACK_HD, T_TILES, T_BLEND_HD, T_TEXDEC, T_PICK, T_END, T_COUNT };
    static constexpr uint32_t kTimes = 4096;
    VkQueryPool tq_ = VK_NULL_HANDLE;
    uint32_t tq_n_ = 0;
    std::vector<uint8_t> tq_cat_ = std::vector<uint8_t>(kTimes);
    double tq_ns_[T_COUNT]{}, tq_period_ = 1.0;
    uint64_t tq_cnt_[T_COUNT]{}, tq_subs_ = 0;
    void tq_mark(int cat) {
        if (!tq_ || !recording_ || tq_n_ >= kTimes) return;
        vkCmdWriteTimestamp(cmd_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, tq_, tq_n_);
        tq_cat_[tq_n_++] = static_cast<uint8_t>(cat);
    }
    void tq_collect();
    void tq_print();
    bool recording_ = false, dirty_ = false;
    bool in_flight_ = false; // DEC-124: submit_async() not waited for yet
    // DEC-163: submissions in flight. What one submission records in and what
    // the host writes for it (command buffer, sets, vertices, uploads...) is
    // a frame; submit_async() goes on to the next one, waited for only when
    // it is still running. The members above are the current frame's; the
    // others rest in frames_ (its own entry there is empty). Local memory and
    // the replacements are shared: written by copies recorded in order. The
    // read back stages are shared too: stage() waits for everything.
    // PS2_VK_FRAMES=1..8; 1: as before (one submission at a time).
    // FR : plusieurs envois en vol ; chacun a ses propres tampons
    static constexpr uint32_t kFrames = 8; // LTex::dset too
    // sets of a kind of pass in one submission. DEC-172 is the most: 12 runs
    // (ps2_gpu.cpp kSegments), each with its own, and the Z image to and from
    // its depth buffer around each
    static constexpr uint32_t kPassSets = 40;
    struct Frame {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> sets, sets_c, sets_z, sets_f;
        VkDescriptorSet sets_v[kVSets]{};
        VkDescriptorSet sets_k[kKSets]{};
        Buffer bufs[B_COUNT], refresh, up_stage;
        VkDeviceSize up_used = 0;
        VkQueryPool tq = VK_NULL_HANDLE;
        uint32_t tq_n = 0;
        std::vector<uint8_t> tq_cat = std::vector<uint8_t>(kTimes);
        bool in_flight = false, waited = false; // waited: finished, its fence not reset yet
    };
    std::array<Frame, kFrames> frames_;
    uint32_t nframes_ = 1, cur_ = 0;
    VkDeviceSize up_want_ = 0, refresh_want_ = 0; // sizes of each frame's up_stage_ and refresh stage
    void swap_frame(Frame& f);

    // enlargements recorded together: page k staged at (k % 32, k / 32) of tmp_
    Image* tmp_ = nullptr;
    Stage scaled_stage_ = ST_REFRESH;
    std::vector<VkBufferImageCopy> scaled_copies_;
    std::vector<std::pair<Image*, VkImageBlit>> scaled_blits_;

    // DEC-151: picture slots (filled by the GS thread) and the presentation
    // (presenting thread). One queue for both: qm_ guards its use.
    struct Slot {
        VkImage img = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        uint32_t w = 0, h = 0;
        bool fresh = false;             // made: layout UNDEFINED
        std::atomic<uint64_t> read{0};  // timeline value of the last present reading it
    };
    Slot slots_[kSlots];
    std::mutex qm_;
    bool can_present_ = false;          // surface and swapchain extensions enabled
    VkSemaphore timeline_ = VK_NULL_HANDLE; // signalled by each present (value pvalue_)
    uint64_t pvalue_ = 0;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swap_ = VK_NULL_HANDLE;
    VkFormat swap_fmt_ = VK_FORMAT_UNDEFINED;
    uint32_t swap_w_ = 0, swap_h_ = 0;
    int swap_vsync_ = -1, vsync_now_ = 0;
    bool swap_src_ = false;             // swapchain images readable (shots)
    std::vector<VkImage> swap_imgs_;
    std::vector<VkSemaphore> done_;     // per swapchain image: drawn, may be presented
    VkCommandPool ppool_ = VK_NULL_HANDLE;
    VkCommandBuffer pcmd_[2]{};
    VkFence pfence_[2]{};
    VkSemaphore acq_[2]{};
    uint32_t pframe_ = 0;
    Buffer pup_[2];                     // CPU pictures shown
    Buffer pshot_;                      // shots
    VkImage cpu_img_ = VK_NULL_HANDLE;  // the CPU picture's image
    VkDeviceMemory cpu_mem_ = VK_NULL_HANDLE;
    uint32_t cpu_w_ = 0, cpu_h_ = 0;
    VkImage mid_ = VK_NULL_HANDLE;      // SHARP's enlargement
    VkDeviceMemory mid_mem_ = VK_NULL_HANDLE;
    uint32_t mid_w_ = 0, mid_h_ = 0;
    bool cpu_fresh_ = false, mid_fresh_ = false; // made: layout UNDEFINED
    uint32_t ext_w_ = 0, ext_h_ = 0;    // the swapchain images' size
    // DEC-158: a picture more than twice its rectangle is halved first
    // (each step averages 2 x 2 pixels: a box filter), so no pixel is
    // skipped by the last bilinear blit; made again only when sizes change
    struct Half {
        VkImage img = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        uint32_t w = 0, h = 0;
        bool fresh = false;
    };
    static constexpr int kHalves = 6;
    Half half_[kHalves];
};

VKAPI_ATTR VkBool32 VKAPI_CALL on_debug(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT,
                                        const VkDebugUtilsMessengerCallbackDataEXT* d, void* user) {
    if (sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        ++static_cast<Dev*>(user)->validation_messages;
        std::fprintf(stderr, "ps2_gpu Vulkan validation: %s\n", d->pMessage);
    }
    return VK_FALSE;
}

#define VKCHECK(call) ([&] { VkResult r_ = (call); if (r_ != VK_SUCCESS) { fail(#call, r_); return false; } return true; }())

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = sa;
    mb.dstAccessMask = da;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

constexpr VkPipelineStageFlags kWork = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr VkAccessFlags kAccess = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT |
                                  VK_ACCESS_SHADER_WRITE_BIT;

// DEC-162: the render passes of the three kinds of drawing, layouts GENERAL
// throughout (the barriers around them are recorded by the callers)
bool VkDev::make_render_passes(int first, int end) {
    for (int k = first; k < end; ++k) {
        VkAttachmentDescription at[2]{};
        at[0].format = k == P_BLEND || k == P_HW ? VK_FORMAT_R8G8B8A8_UNORM : k == P_DEPTH ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_R32_UINT;
        at[0].loadOp = k == P_DEPTH ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
        at[1].format = k == P_ONEZ ? VK_FORMAT_R32_UINT : VK_FORMAT_D32_SFLOAT;
        at[1].loadOp = k == P_ONEZ || k == P_HW ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE; // (depth: written over the area before use)
        for (auto& a : at) {
            a.samples = VK_SAMPLE_COUNT_1_BIT;
            a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
        }
        const VkAttachmentReference cr[2] = {{0, VK_IMAGE_LAYOUT_GENERAL}, {1, VK_IMAGE_LAYOUT_GENERAL}},
                                    dr{k == P_DEPTH ? 0u : 1u, VK_IMAGE_LAYOUT_GENERAL};
        VkSubpassDescription sp{};
        sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        if (k != P_NONE && k != P_DEPTH) {
            sp.colorAttachmentCount = k == P_ONEZ ? 2u : 1u;
            sp.pColorAttachments = cr;
        }
        // DEC-170: a group reads the words the previous ones wrote, pixel by pixel
        VkSubpassDependency self{0, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT};
        if (k == P_NATIVE || k == P_HW || k == P_DEPTH) sp.pDepthStencilAttachment = &dr;
        VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        if (k >= P_ONE) {
            sp.inputAttachmentCount = sp.colorAttachmentCount;
            sp.pInputAttachments = cr;
            ri.dependencyCount = 1;
            ri.pDependencies = &self;
        }
        ri.attachmentCount = k == P_NONE ? 0u : k == P_NATIVE || k == P_HW || k == P_ONEZ ? 2u : 1u;
        ri.pAttachments = at;
        ri.subpassCount = 1;
        ri.pSubpasses = &sp;
        if (!VKCHECK(vkCreateRenderPass(dev_, &ri, nullptr, &rpass_[k]))) return false;
    }
    return true;
}

// starts drawing over `area` of a w x h target; false: nothing was started
bool VkDev::begin_pass(PassKind kind, const VkRect2D& area, uint32_t w, uint32_t h, VkImageView color, VkImageView depth) {
    rp_open_ = legacy_ || kind >= P_ONE;
    if (!rp_open_) {
        VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        ca.imageView = color;
        ca.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        da.imageView = depth;
        da.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        da.loadOp = kind == P_HW ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE; // (not P_HW: written over the area before use)
        da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = area;
        ri.layerCount = 1;
        ri.colorAttachmentCount = color ? 1u : 0u;
        ri.pColorAttachments = color ? &ca : nullptr;
        ri.pDepthAttachment = depth ? &da : nullptr;
        begin_rendering_(cmd_, &ri);
        return true;
    }
    if (kind == P_NONE) { // no attachment to match: at least the area
        w = std::max(w, static_cast<uint32_t>(area.offset.x) + area.extent.width);
        h = std::max(h, static_cast<uint32_t>(area.offset.y) + area.extent.height);
    }
    VkFramebuffer fb = VK_NULL_HANDLE;
    for (const FrameBuf& f : fbufs_)
        if (f.kind == kind && f.color == color && f.depth == depth && f.w == w && f.h == h) { fb = f.fb; break; }
    if (!fb) {
        const VkImageView views[2] = {kind == P_DEPTH ? depth : color, depth};
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = rpass_[kind];
        fi.attachmentCount = kind == P_NONE ? 0u : kind == P_NATIVE || kind == P_HW || kind == P_ONEZ ? 2u : 1u;
        fi.pAttachments = views;
        fi.width = w;
        fi.height = h;
        fi.layers = 1;
        if (!VKCHECK(vkCreateFramebuffer(dev_, &fi, nullptr, &fb))) return false;
        fbufs_.push_back({kind, color, depth, w, h, fb});
    }
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = rpass_[kind];
    bi.framebuffer = fb;
    bi.renderArea = area;
    vkCmdBeginRenderPass(cmd_, &bi, VK_SUBPASS_CONTENTS_INLINE);
    return true;
}

uint32_t VkDev::memory_type(uint32_t bits, VkMemoryPropertyFlags want) const {
    for (uint32_t i = 0; i < memprops_.memoryTypeCount; ++i)
        if ((bits >> i & 1u) && (memprops_.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

// readback: the CPU reads the buffer after the GPU wrote it. Such buffers are
// taken in host-cached memory when the device has it: a host-visible,
// device-local, uncached type (resizable BAR) is read across the bus word by
// word (measured: 58 s of a 66 s run of SLPS-25174 on an RTX 5060, ISSUE-068).
bool VkDev::make_buffer(Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, bool readback, bool device_local) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = device_local ? usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT : usage;
    if (!VKCHECK(vkCreateBuffer(dev_, &bi, nullptr, &b.buf))) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev_, b.buf, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    ai.memoryTypeIndex = readback ? memory_type(mr.memoryTypeBits, host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) : UINT32_MAX;
    // DEC-132: the first device-local type (a GPU with its own memory: not
    // host-visible; an integrated GPU: host-visible too, then mapped as before)
    if (device_local && ai.memoryTypeIndex == UINT32_MAX) {
        ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        // FR : memoire de la carte pleine : memoire de l'hote, comme avant
        if (ai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(dev_, &ai, nullptr, &b.mem) != VK_SUCCESS) {
            b.mem = VK_NULL_HANDLE;
            ai.memoryTypeIndex = UINT32_MAX;
        }
    }
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, host);
    if (ai.memoryTypeIndex == UINT32_MAX) return false;
    if (!b.mem && !VKCHECK(vkAllocateMemory(dev_, &ai, nullptr, &b.mem))) return false;
    if (!VKCHECK(vkBindBufferMemory(dev_, b.buf, b.mem, 0))) return false;
    // (PS2_VK_STAGED_UPLOADS=1, tests: device-local buffers go through
    // up_stage_ even when host-visible, so lavapipe runs that path too)
    if ((memprops_.memoryTypes[ai.memoryTypeIndex].propertyFlags & host) == host && !(device_local && (staged_uploads_ || nframes_ > 1u))) {
        if (!VKCHECK(vkMapMemory(dev_, b.mem, 0, size, 0, &b.map))) return false;
    }
    b.size = size;
    return true;
}

void VkDev::free_buffer(Buffer& b) {
    if (b.buf) vkDestroyBuffer(dev_, b.buf, nullptr);
    if (b.mem) vkFreeMemory(dev_, b.mem, nullptr);
    b = Buffer{};
}

Image* VkDev::make_image(uint32_t w, uint32_t h) {
    auto* im = new VImage();
    im->w = w;
    im->h = h;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R32_UINT;
    ii.extent = {w, h, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; // DEC-146: native drawing writes it as a colour attachment
    if (one_wanted_) ii.usage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT; // DEC-170
    if (dual_src_) ii.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT; // DEC-154: also seen as RGBA8 (same 32-bit texel)
    bool ok = VKCHECK(vkCreateImage(dev_, &ii, nullptr, &V(im)->img));
    if (ok) {
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(dev_, V(im)->img, &mr);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, 0);
        ok = VKCHECK(vkAllocateMemory(dev_, &ai, nullptr, &V(im)->mem)) && VKCHECK(vkBindImageMemory(dev_, V(im)->img, V(im)->mem, 0));
    }
    if (ok) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = V(im)->img;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = VK_FORMAT_R32_UINT;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        ok = VKCHECK(vkCreateImageView(dev_, &vi, nullptr, &V(im)->view));
        if (ok && dual_src_) { // DEC-154: bytes R, G, B, A of each word, as the shaders pack them
            VkImageViewUsageCreateInfo vu{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
            vu.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            vi.pNext = &vu;
            vi.format = VK_FORMAT_R8G8B8A8_UNORM;
            ok = VKCHECK(vkCreateImageView(dev_, &vi, nullptr, &V(im)->cview));
        }
    }
    if (!ok) { free_image(im); return nullptr; }
    return im;
}

void VkDev::free_image(Image* im) {
    if (!im) return;
    wait_gpu();
    device_idle();
    last_set_ = VK_NULL_HANDLE; // DEC-154: its views may go
    for (size_t i = 0; i < fbufs_.size();) { // DEC-162
        const FrameBuf& f = fbufs_[i];
        const bool uses = (f.color && (f.color == V(im)->view || f.color == V(im)->cview)) || (f.depth && (f.depth == V(im)->depth_view || f.depth == V(im)->view));
        if (!uses) { ++i; continue; }
        vkDestroyFramebuffer(dev_, f.fb, nullptr);
        fbufs_.erase(fbufs_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (V(im)->view) vkDestroyImageView(dev_, V(im)->view, nullptr);
    if (V(im)->cview) vkDestroyImageView(dev_, V(im)->cview, nullptr);
    if (V(im)->img) vkDestroyImage(dev_, V(im)->img, nullptr);
    if (V(im)->depth_view) vkDestroyImageView(dev_, V(im)->depth_view, nullptr);
    if (V(im)->depth) vkDestroyImage(dev_, V(im)->depth, nullptr);
    if (V(im)->depth_mem) vkFreeMemory(dev_, V(im)->depth_mem, nullptr);
    if (V(im)->mem) vkFreeMemory(dev_, V(im)->mem, nullptr);
    delete im;
}

uint32_t* VkDev::stage(Stage s, size_t words) {
    if (s == ST_REFRESH) { // DEC-163: the frame's own
        refresh_want_ = std::max<VkDeviceSize>(refresh_want_, words * 4u);
        wait_frame();
    }
    else if (s == ST_PEEK) wait_frame(); // DEC-166: the work in flight never uses it (run() waited for the last that did)
    else wait_gpu(); // the caller writes or reads it
    Buffer& b = stages_[s];
    if (b.size < words * 4) {
        if (recording_) return nullptr;
        free_buffer(b);
        // the frame / Z stages and the picture are read back by the CPU
        if (!make_buffer(b, words * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, s != ST_REFRESH)) {
            free_buffer(b);
            return nullptr;
        }
    }
    return static_cast<uint32_t*>(b.map);
}

// DEC-135: for the hardware scan; the free memory is read now (it changes)
// FR : identifiants, pilote et memoire libre du GPU (analyse du materiel)
void VkDev::info(Ps2GpuInfo* out) const {
    *out = Ps2GpuInfo{};
    out->vendor_id = vendor_id_;
    out->device_id = device_id_;
    std::snprintf(out->driver, sizeof out->driver, "%s", driver_.c_str());
    if (!mem_budget_ || !phys_) return;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT b{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 m{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    m.pNext = &b;
    vkGetPhysicalDeviceMemoryProperties2(phys_, &m);
    uint64_t avail = 0;
    for (uint32_t h = 0; h < m.memoryProperties.memoryHeapCount; ++h)
        if (m.memoryProperties.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
            avail += b.heapBudget[h] > b.heapUsage[h] ? b.heapBudget[h] - b.heapUsage[h] : 0;
    out->vram_avail_mib = avail >> 20;
    out->has_budget = 1;
}

bool VkDev::ensure(Buf which, size_t bytes, bool* grown) {
    wait_frame();
    Buffer& b = bufs_[which];
    if (b.size >= bytes) return true;
    if (!per_frame(which)) wait_gpu();
    VkDeviceSize size = std::max<VkDeviceSize>(bytes, b.size * 2);
    if (nframes_ > 1u && per_frame(which)) size = std::max<VkDeviceSize>(size, VkDeviceSize{64} << 10);
    // DEC-132: copies not recorded yet into the old buffer are dropped with
    // its contents (the caller uploads again after a growth). While recording
    // (not reached by ps2_gpu.cpp: it grows buffers before begin()), the work
    // recorded so far may read the old buffer: run it first.
    for (size_t i = 0; i < pending_.size();)
        if (pending_[i].dst == which) pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    if (recording_) {
        submit();
        begin();
    }
    free_buffer(b);
    if (grown) *grown = true;
    // B_VERT: also read by the tile pass (DEC-126)
    VkBufferUsageFlags usage = which == B_VERT ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (!make_buffer(b, size, usage, false, which == B_VRAM || which == B_REP)) return false;
    // DEC-133: the staging buffer made with the device-local buffers, not
    // during play: kUpStageSmall with local memory alone (B_VRAM at
    // creation), kUpStage once the replacements' room is made (a texture
    // pack or upscaling on: ps2_gpu.cpp make_rep_room)
    // FR : petite zone de transfert sans pack, 64 Mio avec
    if (b.map) return true;
    VkDeviceSize want = which == B_REP && size > kUpStageSmall ? (nframes_ > 1u ? kUpStage / 4u : kUpStage) : kUpStageSmall;
    if (staged_uploads_) want = VkDeviceSize{64} << 10; // tests: uploads go in parts too
    up_want_ = std::max(up_want_, want); // the other frames': wait_frame()
    if (up_stage_.size >= want) return true;
    if (!pending_.empty()) { // the queued copies read the old stage: run them first
        if (recording_) {
            submit();
            begin();
        } else {
            begin();
            submit();
        }
    }
    free_buffer(up_stage_);
    up_used_ = 0;
    if (!make_buffer(up_stage_, want, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false)) {
        free_buffer(up_stage_);
        return false;
    }
    return true;
}

void VkDev::upload(Buf b, size_t offset, const void* data, size_t bytes) {
    wait_frame();
    Buffer& d = bufs_[b];
    if (!bytes) return;
    if (offset + bytes > d.size) { // the caller did not size this frame's buffer: a fault, never silent
        if (!api_errors++) std::fprintf(stderr, "ps2_gpu (Vulkan): upload of %zu bytes into buffer %d of %llu\n", offset + bytes, static_cast<int>(b), static_cast<unsigned long long>(d.size));
        return;
    }
    if (d.map) {
        std::memcpy(static_cast<uint8_t*>(d.map) + offset, data, bytes);
        return;
    }
    // DEC-132: through up_stage_ (sized by ensure(), never grown here: DEC-133);
    // free again once its copies ran (nothing
    // recorded or in flight reads it then). While recording, pending_ stays
    // empty: each upload is recorded at once.
    // (made by ensure(); tests, PS2_VK_STAGED_UPLOADS=1: 64 KiB, so uploads go in parts too)
    if (!up_stage_.buf) {
        ++api_errors;
        return;
    }
    if (pending_.empty() && !recording_) up_used_ = 0;
    const auto* src = static_cast<const uint8_t*>(data);
    while (bytes) {
        VkDeviceSize at = (up_used_ + 15u) & ~VkDeviceSize{15};
        if (at >= up_stage_.size) {
            // full: the copies so far run now (a large upload, e.g. after a
            // compaction, goes in several parts), then it is used again
            // FR : zone pleine : les copies en attente sont executees, puis on reprend au debut
            if (recording_) {
                submit();
                begin();
            } else {
                begin(); // records pending_
                submit();
            }
            up_used_ = at = 0;
        }
        const size_t part = static_cast<size_t>(std::min<VkDeviceSize>(bytes, up_stage_.size - at));
        std::memcpy(static_cast<uint8_t*>(up_stage_.map) + at, src, part);
        up_used_ = at + part;
        if (!pending_.empty() && pending_.back().dst == b && pending_.back().region.srcOffset + pending_.back().region.size == at &&
            pending_.back().region.dstOffset + pending_.back().region.size == offset)
            pending_.back().region.size += part; // neighbouring pages: one copy
        else
            pending_.push_back({b, {at, offset, part}});
        if (recording_) record_copies();
        src += part;
        offset += part;
        bytes -= part;
    }
}

void VkDev::record_copies() {
    if (pending_.empty()) return;
    sync(); // after the work recorded before
    for (size_t i = 0; i < pending_.size();) {
        size_t j = i;
        std::vector<VkBufferCopy> regions;
        while (j < pending_.size() && pending_[j].dst == pending_[i].dst) regions.push_back(pending_[j++].region);
        vkCmdCopyBuffer(cmd_, up_stage_.buf, bufs_[pending_[i].dst].buf, static_cast<uint32_t>(regions.size()), regions.data());
        i = j;
    }
    pending_.clear();
    barrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kWork, kAccess);
    dirty_ = false;
    tq_mark(T_UPLOAD);
}

void VkDev::begin() {
    wait_frame(); // its command buffer, its descriptor sets rewritten
    vkResetCommandBuffer(cmd_, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_, &bi);
    recording_ = true;
    dirty_ = false;
    sets_used_ = 0;
    last_set_ = VK_NULL_HANDLE;
    sets_c_used_ = 0;
    sets_z_used_ = 0;
    sets_f_used_ = 0;
    sets_v_used_ = 0;
    sets_k_used_ = 0;
    if (tq_) {
        vkCmdResetQueryPool(cmd_, tq_, 0, kTimes);
        tq_n_ = 0;
        tq_mark(T_START);
    }
    // DEC-163: after the submissions still running
    if (nframes_ > 1u) {
        constexpr VkPipelineStageFlags att = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        barrier(cmd_, kWork | att, kAccess | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, kWork, kAccess);
    }
    record_copies(); // DEC-132: the uploads made before this work
}

void VkDev::use(Image* im, bool write) {
    if (V(im)->zat == VImage::Z_DEPTH) from_depth(im);
    if (write) V(im)->zat = VImage::Z_WORDS;
    if (V(im)->init) return;
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = V(im)->img;
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ib.dstAccessMask = kAccess;
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, kWork, 0, 0, nullptr, 0, nullptr, 1, &ib);
    V(im)->init = true;
}

void VkDev::sync() {
    end_scaled();
    if (dirty_) barrier(cmd_, kWork, kAccess, kWork, kAccess);
    dirty_ = true;
}

void VkDev::stage_to_image(Stage s, size_t off, uint32_t row_len, Image* im, int x, int y, uint32_t w, uint32_t h) {
    sync();
    use(im);
    VkBufferImageCopy c{};
    c.bufferOffset = VkDeviceSize{off} * 4u;
    c.bufferRowLength = row_len;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {x, y, 0};
    c.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd_, stages_[s].buf, V(im)->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    tq_mark(T_STAGE_IN);
}

void VkDev::image_to_stage(Image* im, int x, int y, uint32_t w, uint32_t h, Stage s, size_t off, uint32_t row_len) {
    sync();
    use(im, false);
    VkBufferImageCopy c{};
    c.bufferOffset = VkDeviceSize{off} * 4u;
    c.bufferRowLength = row_len;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {x, y, 0};
    c.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cmd_, V(im)->img, VK_IMAGE_LAYOUT_GENERAL, stages_[s].buf, 1, &c);
    tq_mark(T_READBACK);
}

// Pages to enlarge are collected and recorded at once (the next operation or
// submit): copies into tmp_, a barrier, then nearest blits
void VkDev::stage_to_image_scaled(Stage s, size_t off, Image* dst, int x, int y, uint32_t w, uint32_t h) {
    if (scaled_copies_.size() >= (kTmpW / 64u) * (kTmpH / 32u) || (!scaled_copies_.empty() && s != scaled_stage_)) end_scaled();
    scaled_stage_ = s;
    const uint32_t k = static_cast<uint32_t>(scaled_copies_.size());
    const int tx = static_cast<int>(k % (kTmpW / 64u) * 64u), ty = static_cast<int>(k / (kTmpW / 64u) * 32u);
    VkBufferImageCopy c{};
    c.bufferOffset = VkDeviceSize{off} * 4u;
    c.bufferRowLength = 64;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {tx, ty, 0};
    c.imageExtent = {64, 32, 1};
    scaled_copies_.push_back(c);
    VkImageBlit b{};
    b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    b.srcOffsets[0] = {tx, ty, 0};
    b.srcOffsets[1] = {tx + 64, ty + 32, 1};
    b.dstOffsets[0] = {x, y, 0};
    b.dstOffsets[1] = {x + static_cast<int>(w), y + static_cast<int>(h), 1};
    scaled_blits_.push_back({dst, b});
}

void VkDev::end_scaled() {
    if (scaled_copies_.empty()) return;
    // earlier uses of tmp_ / the targets before these writes
    if (dirty_) barrier(cmd_, kWork, kAccess, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT);
    use(tmp_);
    for (auto& b : scaled_blits_) use(b.first);
    vkCmdCopyBufferToImage(cmd_, stages_[scaled_stage_].buf, V(tmp_)->img, VK_IMAGE_LAYOUT_GENERAL,
                           static_cast<uint32_t>(scaled_copies_.size()), scaled_copies_.data());
    barrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    for (size_t i = 0; i < scaled_blits_.size();) { // one call per destination run
        size_t j = i;
        std::vector<VkImageBlit> run;
        while (j < scaled_blits_.size() && scaled_blits_[j].first == scaled_blits_[i].first) run.push_back(scaled_blits_[j++].second);
        vkCmdBlitImage(cmd_, V(tmp_)->img, VK_IMAGE_LAYOUT_GENERAL, V(scaled_blits_[i].first)->img, VK_IMAGE_LAYOUT_GENERAL,
                       static_cast<uint32_t>(run.size()), run.data(), VK_FILTER_NEAREST);
        i = j;
    }
    scaled_copies_.clear();
    scaled_blits_.clear();
    dirty_ = true;
    tq_mark(T_SCALED);
}

void VkDev::copy_image(Image* src, Image* dst, int x, int y, uint32_t w, uint32_t h) {
    sync();
    use(src, false);
    use(dst);
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.srcOffset = c.dstOffset = {x, y, 0};
    c.extent = {w, h, 1};
    vkCmdCopyImage(cmd_, V(src)->img, VK_IMAGE_LAYOUT_GENERAL, V(dst)->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    tq_mark(T_COPY);
}

bool VkDev::make_to_vram() {
    VkDescriptorSetLayoutBinding b[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 2;
    dl.pBindings = b;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_v_))) return false;
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kVSets * nframes_}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kVSets * nframes_}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kVSets * nframes_;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = ps;
    if (!VKCHECK(vkCreateDescriptorPool(dev_, &dp, nullptr, &dpool_v_))) return false;
    for (uint32_t i = 0; i < kVSets; ++i) {
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_v_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_v_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &sets_v_[i]))) return false;
        for (uint32_t f = 1; f < nframes_; ++f)
            if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &frames_[f].sets_v[i]))) return false;
    }
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 24};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &dsl_v_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    if (!VKCHECK(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_v_))) return false;
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = sizeof gs_to_vram;
    si.pCode = gs_to_vram;
    VkShaderModule m = VK_NULL_HANDLE;
    if (!VKCHECK(vkCreateShaderModule(dev_, &si, nullptr, &m))) return false;
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp.stage.module = m;
    cp.stage.pName = "main";
    cp.layout = layout_v_;
    VkPipeline v = VK_NULL_HANDLE;
    const bool ok = VKCHECK(vkCreateComputePipelines(dev_, pcache_, 1, &cp, nullptr, &v));
    vkDestroyShaderModule(dev_, m, nullptr);
    if (ok) pipeline_v_ = v; // last: to_vram() true only with all of it
    return ok;
}

void VkDev::image_to_vram(Image* im, const VramPage* p, size_t n) {
    if (!n || !pipeline_v_) return;
    if (sets_v_used_ == kVSets) { // the core asks for a few per flush (ps2_gpu.cpp kVramTargets)
        ++api_errors;
        return;
    }
    sync(); // the uploads (record_copies) and the draws into im first
    use(im, false);
    VkDescriptorSet set = sets_v_[sets_v_used_++];
    VkDescriptorImageInfo ii{VK_NULL_HANDLE, V(im)->view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo bi{bufs_[B_VRAM].buf, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        if (i) w[i].pBufferInfo = &bi;
        else w[i].pImageInfo = &ii;
    }
    vkUpdateDescriptorSets(dev_, 2, w, 0, nullptr);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_v_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, layout_v_, 0, 1, &set, 0, nullptr);
    for (size_t i = 0; i < n; ++i) {
        const uint32_t pc[6] = {static_cast<uint32_t>(p[i].x), static_cast<uint32_t>(p[i].y), p[i].mask, p[i].word, p[i].pmask, p[i].pbase};
        vkCmdPushConstants(cmd_, layout_v_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cmd_, 8, 4, 1);
    }
    // read by the draws and the texture decoding (compute) that follow
    barrier(cmd_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, kWork, kAccess);
    tq_mark(T_COPY);
}

bool VkDev::make_pick() {
    VkDescriptorSetLayoutBinding b[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        b[i].binding = i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 2;
    dl.pBindings = b;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_k_))) return false;
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2u * kKSets * nframes_};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kKSets * nframes_;
    dp.poolSizeCount = 1;
    dp.pPoolSizes = &ps;
    if (!VKCHECK(vkCreateDescriptorPool(dev_, &dp, nullptr, &dpool_k_))) return false;
    for (uint32_t i = 0; i < kKSets; ++i) {
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_k_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_k_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &sets_k_[i]))) return false;
        for (uint32_t f = 1; f < nframes_; ++f)
            if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &frames_[f].sets_k[i]))) return false;
    }
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Pick)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &dsl_k_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    if (!VKCHECK(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_k_))) return false;
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = sizeof gs_pick;
    si.pCode = gs_pick;
    VkShaderModule m = VK_NULL_HANDLE;
    if (!VKCHECK(vkCreateShaderModule(dev_, &si, nullptr, &m))) return false;
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp.stage.module = m;
    cp.stage.pName = "main";
    cp.layout = layout_k_;
    VkPipeline v = VK_NULL_HANDLE;
    const bool ok = VKCHECK(vkCreateComputePipelines(dev_, pcache_, 1, &cp, nullptr, &v));
    vkDestroyShaderModule(dev_, m, nullptr);
    if (ok) pipeline_k_ = v;
    return ok;
}

bool VkDev::pick_image(Image* src, Image* dst, const Pick& p) {
    static_assert(sizeof(Pick) == 32, "push constants of gs_pick.comp");
    if (!pipeline_k_ || sets_k_used_ == kKSets) return false;
    sync(); // the draws into src first
    use(src, false);
    use(dst);
    VkDescriptorSet set = sets_k_[sets_k_used_++];
    const VkDescriptorImageInfo ii[2] = {{VK_NULL_HANDLE, V(src)->view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, V(dst)->view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.descriptorCount = 2; // bindings 0 and 1 (consecutive, same type)
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w.pImageInfo = ii;
    vkUpdateDescriptorSets(dev_, 1, &w, 0, nullptr);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_k_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, layout_k_, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd_, layout_k_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p, &p);
    vkCmdDispatch(cmd_, (p.w + 7u) / 8u, (p.h + 7u) / 8u, 1);
    barrier(cmd_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, kWork, kAccess);
    tq_mark(T_PICK);
    return true;
}

void VkDev::copy_rects(Image* src, Image* dst, const CopyRect* r, size_t n) {
    if (!n) return;
    sync();
    use(src, false);
    use(dst);
    std::vector<VkImageCopy> c(n);
    for (size_t i = 0; i < n; ++i) {
        c[i] = VkImageCopy{};
        c[i].srcSubresource = c[i].dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c[i].srcOffset = {r[i].sx, r[i].sy, 0};
        c[i].dstOffset = {r[i].dx, r[i].dy, 0};
        c[i].extent = {r[i].w, r[i].h, 1};
    }
    vkCmdCopyImage(cmd_, V(src)->img, VK_IMAGE_LAYOUT_GENERAL, V(dst)->img, VK_IMAGE_LAYOUT_GENERAL, static_cast<uint32_t>(n), c.data());
    tq_mark(T_COPY);
}

VkDescriptorSet VkDev::draw_set(const Pass& p) {
    Image* src = p.src ? p.src : p.zb;
    use(p.fb);
    use(p.zb);
    use(src);
    if (last_set_ && last_img_[0] == p.fb && last_img_[1] == p.zb && last_img_[2] == src) return last_set_;
    if (sets_used_ == sets_.size()) {
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &set))) return VK_NULL_HANDLE;
        sets_.push_back(set);
    }
    VkDescriptorSet set = sets_[sets_used_++];
    write_draw_set(set, p.fb, p.zb, src, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    last_set_ = set;
    last_img_[0] = p.fb;
    last_img_[1] = p.zb;
    last_img_[2] = src;
    return set;
}

// target: how the shader reads the frame and Z words (bindings 0 and 1)
void VkDev::write_draw_set(VkDescriptorSet set, Image* fb, Image* zb, Image* src, VkDescriptorType target) {
    // binding 5: the larger texture source (DEC-069); any storage image where
    // it is not read (GS-resolution pass). Binding 6: texture pack
    // replacements (DEC-073).
    VkDescriptorImageInfo ii[3] = {{VK_NULL_HANDLE, V(fb)->view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, V(zb)->view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, V(src)->view, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi[4] = {{bufs_[B_PRIM].buf, 0, VK_WHOLE_SIZE}, {bufs_[B_VRAM].buf, 0, VK_WHOLE_SIZE},
                                    {bufs_[B_CLUT].buf, 0, VK_WHOLE_SIZE}, {bufs_[B_REP].buf, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet w[7]{};
    for (uint32_t i = 0; i < 7; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        bool img = i < 2 || i == 5;
        w[i].descriptorType = i < 2 ? target : img ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (img) w[i].pImageInfo = &ii[i == 5 ? 2 : i];
        else w[i].pBufferInfo = &bi[i == 6 ? 3 : i - 2];
    }
    vkUpdateDescriptorSets(dev_, 7, w, 0, nullptr);
}

// key: Group::key | GS resolution << 52 | target << 53 (0 storage images,
// 1 one pass, 2 one pass with Z; DEC-172: 3 the device's blending, 4 and its depth)
VkPipeline VkDev::make_variant(uint64_t key) {
    const VariantKey k = VariantKey::unpack(key);
    const uint32_t v[10] = {k.flags, k.test, k.alpha, k.t1, k.wrap, k.filter, k.scissor, static_cast<uint32_t>(key >> 52 & 1u), k.mask, k.hd};
    VkSpecializationMapEntry e[10];
    for (uint32_t i = 0; i < 10; ++i) e[i] = {i, i * 4u, 4u};
    const VkSpecializationInfo si{10, e, sizeof v, v};
    const int target = static_cast<int>(key >> 53 & 7u);
    if (target >= 3) {
        HwState h{};
        h.blended = (k.flags & F_ABE) != 0;
        h.ztest = target == 4 && (k.test >> 16 & 1u);
        h.zwrite = h.ztest && !(k.flags & F_ZMSK);
        h.op = (k.test >> 17 & 3u) == 1u ? VK_COMPARE_OP_ALWAYS : (k.test >> 17 & 3u) == 2u ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_GREATER;
        const int m = h.blended ? blend_terms(k.alpha) : 0;
        if (m < 0) return VK_NULL_HANDLE;
        const bool zi = h.ztest && (k.flags & F_ZINTERP);
        return graphics_pipeline(gs_draw_vert_hw, sizeof gs_draw_vert_hw, zi ? gs_draw_frag_hwz : gs_draw_frag_hw, zi ? sizeof gs_draw_frag_hwz : sizeof gs_draw_frag_hw,
                                 layout_, true, true, target == 4 ? 2 : 0, m, 0, &si, &h);
    }
    switch (target) {
    case 0: return graphics_pipeline(gs_draw_vert_spec, sizeof gs_draw_vert_spec, gs_draw_frag_spec, sizeof gs_draw_frag_spec, layout_, true, false, 0, -1, 0, &si);
    case 1: return graphics_pipeline(gs_draw_vert_spec, sizeof gs_draw_vert_spec, gs_draw_frag_spec_one, sizeof gs_draw_frag_spec_one, layout_f_, true, true, 0, -1, 1, &si);
    default: return graphics_pipeline(gs_draw_vert_spec, sizeof gs_draw_vert_spec, gs_draw_frag_spec_onez, sizeof gs_draw_frag_spec_onez, layout_f_, true, true, 0, -1, 2, &si);
    }
}

// the program of a kind, or null: draw with the one for any primitive
VkPipeline VkDev::variant(uint64_t key, bool one_scale, int target) {
    if (!key || !variants_on_ || (one_scale && VariantKey::unpack(key).hd)) return VK_NULL_HANDLE; // (GS resolution: local memory is read)
    key = (key & ~(uint64_t{15} << 52)) | uint64_t{one_scale} << 52 | static_cast<uint64_t>(target) << 53;
    if (vfresh_.exchange(false, std::memory_order_acquire)) {
        std::lock_guard<std::mutex> g(vlock_);
        for (const auto& d : vdone_) variants_[d.first] = d.second;
        vdone_.clear();
    }
    const auto it = variants_.find(key);
    if (it != variants_.end()) return it->second;
    if (variants_.size() >= kVariants) return VK_NULL_HANDLE;
    if (variants_sync_) return variants_[key] = make_variant(key);
    variants_[key] = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> g(vlock_);
        if (target >= 3) vqueue_.insert(vqueue_.begin(), key); // DEC-172: its whole flush waits for it
        else vqueue_.push_back(key);
    }
    vwake_.notify_one();
    return VK_NULL_HANDLE;
}

void VkDev::variant_loop() {
    std::unique_lock<std::mutex> g(vlock_);
    bool unsaved = false;
    for (;;) {
        if (vqueue_.empty() && !vstop_) {
            // DEC-169: on disk once the game has not asked for two seconds
            // (Android ends the process without a word)
            if (!unsaved) vwake_.wait(g);
            else if (vwake_.wait_for(g, std::chrono::seconds(2)) == std::cv_status::timeout && vqueue_.empty()) {
                g.unlock();
                save_cache();
                g.lock();
                unsaved = false;
            }
            continue;
        }
        if (vstop_) return;
        const uint64_t key = vqueue_.front();
        vqueue_.erase(vqueue_.begin());
        g.unlock();
        const auto t0 = std::chrono::steady_clock::now();
        VkPipeline p = make_variant(key);
        std::fprintf(stderr, "ps2_gpu (Vulkan): program %016llx %s in %.1f ms\n", static_cast<unsigned long long>(key), p ? "ready" : "failed",
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        g.lock();
        unsaved = true;
        if (p) {
            vdone_.push_back({key, p});
            vfresh_.store(true, std::memory_order_release);
        }
    }
}

// ---- DEC-172: the device's own depth test and blending -----------------------
bool VkDev::hw_ready(const Group* groups, size_t n, bool z, bool lo) {
    bool all = true;
    uint64_t last = 0;
    for (size_t g = 0; g < n; ++g) {
        if (groups[g].key == last) continue;
        last = groups[g].key;
        all = variant(last, lo, z ? 4 : 3) != VK_NULL_HANDLE && all; // every missing one asked for
    }
    return all;
}

VkDescriptorSet VkDev::z_set(Image* im) {
    if (sets_z_used_ + 1u > sets_z_.size()) {
        VkDescriptorSet z = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_z_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_z_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &z))) return VK_NULL_HANDLE;
        sets_z_.push_back(z);
    }
    VkDescriptorSet zset = sets_z_[sets_z_used_++];
    VkDescriptorImageInfo zi[2] = {{sampler_, V(im)->depth_view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, V(im)->view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet zw[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        zw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        zw[i].dstSet = zset;
        zw[i].dstBinding = i;
        zw[i].descriptorCount = 1;
        zw[i].descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        zw[i].pImageInfo = &zi[i];
    }
    vkUpdateDescriptorSets(dev_, 2, zw, 0, nullptr);
    return zset;
}

constexpr VkPipelineStageFlags kHwStages = kWork | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
constexpr VkAccessFlags kHwAccess = kAccess | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

// the whole Z image into its depth buffer, unless that already has it
bool VkDev::to_depth(Image* im) {
    if (V(im)->zat != VImage::Z_WORDS) return true;
    use(im, false);
    if (!make_depth(im)) return false;
    const VkDescriptorSet zset = z_set(im);
    if (!zset) return false;
    barrier(cmd_, kHwStages, kHwAccess, kHwStages, kHwAccess);
    const VkRect2D all{{0, 0}, {im->w, im->h}};
    const VkViewport vp{0, 0, static_cast<float>(im->w), static_cast<float>(im->h), 0, 1};
    if (!begin_pass(P_DEPTH, all, im->w, im->h, VK_NULL_HANDLE, V(im)->depth_view)) return false;
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &all);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_zo_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_z_, 0, 1, &zset, 0, nullptr);
    vkCmdDraw(cmd_, 3, 1, 0, 0);
    end_pass();
    V(im)->zat = VImage::Z_BOTH;
    tq_mark(T_ZBACK_LO);
    return true;
}

// back into the words (bits 24..31 kept)
void VkDev::from_depth(Image* im) {
    V(im)->zat = VImage::Z_BOTH; // first: nothing below asks for them again
    const VkDescriptorSet zset = z_set(im);
    if (!zset) return;
    barrier(cmd_, kHwStages, kHwAccess, kHwStages, kHwAccess);
    const VkRect2D all{{0, 0}, {im->w, im->h}};
    const VkViewport vp{0, 0, static_cast<float>(im->w), static_cast<float>(im->h), 0, 1};
    if (!begin_pass(P_NONE, all, im->w, im->h, VK_NULL_HANDLE, VK_NULL_HANDLE)) return;
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &all);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_zb_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_z_, 0, 1, &zset, 0, nullptr);
    vkCmdDraw(cmd_, 3, 1, 0, 0);
    end_pass();
    barrier(cmd_, kHwStages, kHwAccess, kHwStages, kHwAccess);
    tq_mark(T_ZBACK_HD);
}

// The runs in the game's order in one rendering: the device orders what
// overlaps, tests the depth and blends. The programs exist (hw_ready()).
void VkDev::draw_hw(const Pass& p, const Group* groups, size_t n) {
    end_scaled();
    use(p.fb);
    if (!n || !V(p.fb)->cview || (p.uses_z && !to_depth(p.zb))) return;
    Pass q = p; // the storage images of the set: only the larger texture is read by these programs
    q.zb = q.fb;
    const VkDescriptorSet set = draw_set(q);
    if (!set) return;
    const uint32_t w = p.uses_z ? std::min(p.fb->w, p.zb->w) : p.fb->w, h = p.uses_z ? std::min(p.fb->h, p.zb->h) : p.fb->h;
    const int x1 = std::min(p.sc_x + static_cast<int>(p.sc_w), static_cast<int>(w)), y1 = std::min(p.sc_y + static_cast<int>(p.sc_h), static_cast<int>(h));
    if (x1 <= p.sc_x || y1 <= p.sc_y) return;
    barrier(cmd_, kHwStages, kHwAccess, kHwStages, kHwAccess);
    const VkRect2D area{{p.sc_x, p.sc_y}, {static_cast<uint32_t>(x1 - p.sc_x), static_cast<uint32_t>(y1 - p.sc_y)}};
    const VkViewport vp{0, 0, static_cast<float>(p.vw), static_cast<float>(p.vh), 0, 1};
    if (!begin_pass(p.uses_z ? P_HW : P_BLEND, area, w, h, V(p.fb)->cview, p.uses_z ? V(p.zb)->depth_view : VK_NULL_HANDLE)) return;
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &area);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd_, 0, 1, &bufs_[B_VERT].buf, &zero);
    bind_draw_sets(set);
    vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p.pc, &p.pc);
    VkPipeline bound = VK_NULL_HANDLE;
    const bool lo = p.pc.scale[0] == p.pc.den[0] && p.pc.scale[1] == p.pc.den[1];
    for (size_t g = 0; g < n; ++g) {
        const VkPipeline pipe = variant(groups[g].key, lo, p.uses_z ? 4 : 3);
        if (!pipe) continue; // (not reached: hw_ready())
        if (pipe != bound) vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = pipe);
        vkCmdDraw(cmd_, groups[g].count, 1, groups[g].first, 0);
    }
    end_pass();
    if (p.uses_z) V(p.zb)->zat = VImage::Z_DEPTH;
    barrier(cmd_, kHwStages, kHwAccess, kHwStages, kHwAccess);
    dirty_ = false; // the barrier above orders the next operation
    tq_mark(lo ? T_NAT_LO : T_NAT_HD);
}

// DEC-170: the groups in one pass. A group overlaps itself nowhere; the
// barrier between two groups orders the reads of the frame and Z words after
// the previous group's writes, pixel by pixel (BY_REGION): a tile GPU keeps
// them in its own memory, loaded once before the first group and stored once
// after the last, where draw() below made a pass (and a trip to RAM) of each.
// FR : tous les groupes dans une seule passe, image et Z gardes par la puce.
void VkDev::draw_one(const Pass& p, const Group* groups, size_t n) {
    constexpr VkPipelineStageFlags kAll = kWork | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    constexpr VkAccessFlags kAllAccess = kAccess | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                         VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
    end_scaled();
    Image* src = p.src ? p.src : p.zb;
    use(p.fb);
    use(p.zb);
    use(src);
    const uint32_t w = p.uses_z ? std::min(p.fb->w, p.zb->w) : p.fb->w, h = p.uses_z ? std::min(p.fb->h, p.zb->h) : p.fb->h;
    const int x1 = std::min(p.sc_x + static_cast<int>(p.sc_w), static_cast<int>(w)), y1 = std::min(p.sc_y + static_cast<int>(p.sc_h), static_cast<int>(h));
    if (!n || x1 <= p.sc_x || y1 <= p.sc_y) return;
    if (sets_f_used_ == sets_f_.size()) {
        VkDescriptorSet s = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_f_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_f_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &s))) return;
        sets_f_.push_back(s);
    }
    const VkDescriptorSet set = sets_f_[sets_f_used_++];
    write_draw_set(set, p.fb, p.zb, src, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT);
    barrier(cmd_, kAll, kAllAccess, kAll, kAllAccess);
    const VkRect2D area{{p.sc_x, p.sc_y}, {static_cast<uint32_t>(x1 - p.sc_x), static_cast<uint32_t>(y1 - p.sc_y)}};
    const VkViewport vp{0, 0, static_cast<float>(p.vw), static_cast<float>(p.vh), 0, 1};
    if (!begin_pass(p.uses_z ? P_ONEZ : P_ONE, area, w, h, V(p.fb)->view, p.uses_z ? V(p.zb)->view : VK_NULL_HANDLE)) return;
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &area);
    VkPipeline bound = VK_NULL_HANDLE;
    const bool lo = p.pc.scale[0] == p.pc.den[0] && p.pc.scale[1] == p.pc.den[1];
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd_, 0, 1, &bufs_[B_VERT].buf, &zero);
    const VkDescriptorSet both[2] = {set, lset_};
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_f_, 0, lset_ ? 2u : 1u, both, 0, nullptr);
    vkCmdPushConstants(cmd_, layout_f_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p.pc, &p.pc);
    const VkMemoryBarrier own{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT};
    for (size_t g = 0; g < n; ++g) {
        VkPipeline pipe = variant(groups[g].key, lo, p.uses_z ? 2 : 1);
        if (!pipe) pipe = pipeline_f_[p.uses_z ? 1 : 0];
        if (pipe != bound) vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = pipe);
        if (g && !groups[g].join) vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT,
                                    1, &own, 0, nullptr, 0, nullptr);
        vkCmdDraw(cmd_, groups[g].count, 1, groups[g].first, 0);
    }
    end_pass();
    barrier(cmd_, kAll, kAllAccess, kAll, kAllAccess);
    dirty_ = false; // the barrier above orders the next operation
    tq_mark(lo ? T_DRAW_LO : T_DRAW_HD);
}

void VkDev::draw(const Pass& p, const Group* groups, size_t n) {
    if (one_pass()) { draw_one(p, groups, n); return; }
    sync();
    VkDescriptorSet set = draw_set(p);
    if (!set) return;
    VkPipeline bound = VK_NULL_HANDLE;
    const bool lo = p.pc.scale[0] == p.pc.den[0] && p.pc.scale[1] == p.pc.den[1];
    bool open = false;
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd_, 0, 1, &bufs_[B_VERT].buf, &zero);
    bind_draw_sets(set);
    vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p.pc, &p.pc);
    VkViewport vp{0, 0, static_cast<float>(p.vw), static_cast<float>(p.vh), 0, 1};
    VkRect2D sc{{p.sc_x, p.sc_y}, {p.sc_w, p.sc_h}};
    for (size_t g = 0; g < n; ++g) {
        VkPipeline pipe = variant(groups[g].key, lo, 0);
        if (!pipe) pipe = pipeline_;
        if (pipe != bound) vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = pipe);
        if (!open || !groups[g].join) {
            if (open) end_pass();
            open = false;
            if (g) barrier(cmd_, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                           VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
            if (!begin_pass(P_NONE, sc, p.vw, p.vh, VK_NULL_HANDLE, VK_NULL_HANDLE)) return;
            open = true;
            vkCmdSetViewport(cmd_, 0, 1, &vp);
            vkCmdSetScissor(cmd_, 0, 1, &sc);
        }
        vkCmdDraw(cmd_, groups[g].count, 1, groups[g].first, 0);
    }
    if (open) end_pass();
    tq_mark(lo ? T_DRAW_LO : T_DRAW_HD);
}

// DEC-146: depth buffer of a Z image, D32_SFLOAT (Z / 2^24 exact), layout GENERAL
bool VkDev::make_depth(Image* im) {
    if (V(im)->depth) return true;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_D32_SFLOAT;
    ii.extent = {im->w, im->h, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    bool ok = VKCHECK(vkCreateImage(dev_, &ii, nullptr, &V(im)->depth));
    if (ok) {
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(dev_, V(im)->depth, &mr);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, 0);
        ok = VKCHECK(vkAllocateMemory(dev_, &ai, nullptr, &V(im)->depth_mem)) && VKCHECK(vkBindImageMemory(dev_, V(im)->depth, V(im)->depth_mem, 0));
    }
    if (ok) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = V(im)->depth;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = VK_FORMAT_D32_SFLOAT;
        vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        ok = VKCHECK(vkCreateImageView(dev_, &vi, nullptr, &V(im)->depth_view));
    }
    if (!ok) return false;
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = V(im)->depth;
    ib.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    ib.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &ib);
    return true;
}

// DEC-146: in one rendering, the Z image's values over the area go to the
// depth buffer, then every vertex is drawn with the depth test (primitive
// order: the device's own); then the depth buffer goes back to the Z image
// (its bits 24..31 kept).
void VkDev::draw_native(const Pass& p, uint32_t nverts, int ax, int ay, uint32_t aw, uint32_t ah) {
    constexpr VkPipelineStageFlags kAll = kWork | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                          VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr VkAccessFlags kAllAccess = kAccess | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    end_scaled();
    if (!nverts || !aw || !ah) return;
    VkDescriptorSet set = draw_set(p);
    if (!set || !make_depth(p.zb)) return;
    if (sets_z_used_ + 1u > sets_z_.size()) {
        VkDescriptorSet z = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_z_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_z_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &z))) return;
        sets_z_.push_back(z);
    }
    VkDescriptorSet zset = sets_z_[sets_z_used_++];
    VkDescriptorImageInfo zi[2] = {{sampler_, V(p.zb)->depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, V(p.zb)->view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet zw[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        zw[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        zw[i].dstSet = zset;
        zw[i].dstBinding = i;
        zw[i].descriptorCount = 1;
        zw[i].descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        zw[i].pImageInfo = &zi[i];
    }
    vkUpdateDescriptorSets(dev_, 2, zw, 0, nullptr);

    barrier(cmd_, kAll, kAllAccess, kAll, kAllAccess);
    // the area within both images: every pixel the pending primitives
    // cover lies in it (ps2_gpu.cpp: the union of their boxes)
    const int cx1 = std::min({ax + static_cast<int>(aw), static_cast<int>(p.fb->w), static_cast<int>(p.zb->w)});
    const int cy1 = std::min({ay + static_cast<int>(ah), static_cast<int>(p.fb->h), static_cast<int>(p.zb->h)});
    if (cx1 <= ax || cy1 <= ay) return;
    const VkRect2D conv{{ax, ay}, {static_cast<uint32_t>(cx1 - ax), static_cast<uint32_t>(cy1 - ay)}};
    const VkViewport vp{0, 0, static_cast<float>(p.vw), static_cast<float>(p.vh), 0, 1};

    if (!begin_pass(P_NATIVE, conv, std::min(p.fb->w, p.zb->w), std::min(p.fb->h, p.zb->h), V(p.fb)->view, V(p.zb)->depth_view)) return;
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &conv);
    // Z image -> depth over the area
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_zd_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_z_, 0, 1, &zset, 0, nullptr);
    vkCmdDraw(cmd_, 3, 1, 0, 0);
    // the primitives, in order
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_n_);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd_, 0, 1, &bufs_[B_VERT].buf, &zero);
    bind_draw_sets(set);
    vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p.pc, &p.pc);
    vkCmdDraw(cmd_, nverts, 1, 0, 0);
    end_pass();
    const bool lo = p.pc.scale[0] == p.pc.den[0] && p.pc.scale[1] == p.pc.den[1];
    tq_mark(lo ? T_NAT_LO : T_NAT_HD);

    // depth -> Z image over the area
    barrier(cmd_, kAll, kAllAccess, kAll, kAllAccess);
    if (!begin_pass(P_NONE, conv, p.vw, p.vh, VK_NULL_HANDLE, VK_NULL_HANDLE)) return;
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &conv);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_zb_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_z_, 0, 1, &zset, 0, nullptr);
    vkCmdDraw(cmd_, 3, 1, 0, 0);
    end_pass();
    barrier(cmd_, kAll, kAllAccess, kAll, kAllAccess);
    dirty_ = false; // the barrier above orders the next operation
    tq_mark(lo ? T_ZBACK_LO : T_ZBACK_HD);
}

// DEC-126: one dispatch, a workgroup of 16 x 16 invocations per tile
void VkDev::draw_tiles(const Pass& p, uint32_t ntiles) {
    if (!ntiles) return;
    sync();
    Image* src = p.src ? p.src : p.zb;
    use(p.fb);
    use(p.zb);
    use(src);
    if (sets_c_used_ == sets_c_.size()) {
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_c_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_c_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &set))) return;
        sets_c_.push_back(set);
    }
    VkDescriptorSet set = sets_c_[sets_c_used_++];
    VkDescriptorImageInfo ii[3] = {{VK_NULL_HANDLE, V(p.fb)->view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, V(p.zb)->view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, V(src)->view, VK_IMAGE_LAYOUT_GENERAL}};
    // bindings 2, 3, 4, 6 as draw(); 7 vertices, 8 tiles, 9 their triangles
    const Buf bb[10] = {B_COUNT, B_COUNT, B_PRIM, B_VRAM, B_CLUT, B_COUNT, B_REP, B_VERT, B_TILES, B_TLIST};
    VkDescriptorBufferInfo bi[10]{};
    VkWriteDescriptorSet w[10]{};
    for (uint32_t i = 0; i < 10; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        const bool img = i < 2 || i == 5;
        w[i].descriptorType = img ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (img) w[i].pImageInfo = &ii[i == 5 ? 2 : i];
        else {
            bi[i] = {bufs_[bb[i]].buf, 0, VK_WHOLE_SIZE};
            w[i].pBufferInfo = &bi[i];
        }
    }
    vkUpdateDescriptorSets(dev_, 10, w, 0, nullptr);
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_c_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, layout_c_, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd_, layout_c_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof p.pc, &p.pc);
    vkCmdDispatch(cmd_, ntiles, 1, 1);
    tq_mark(T_TILES);
}

bool VkDev::make_tile_pipeline() {
    VkDescriptorSetLayoutBinding b[10]{};
    for (uint32_t i = 0; i < 10; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i < 2 || i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 10;
    dl.pBindings = b;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_c_))) return false;
    const uint32_t kSets = 8u * nframes_; // DEC-163
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * kSets}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 7 * kSets}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kSets;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = ps;
    if (!VKCHECK(vkCreateDescriptorPool(dev_, &dp, nullptr, &dpool_c_))) return false;
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &dsl_c_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    if (!VKCHECK(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_c_))) return false;
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = sizeof gs_draw_tile;
    si.pCode = gs_draw_tile;
    VkShaderModule m = VK_NULL_HANDLE;
    if (!VKCHECK(vkCreateShaderModule(dev_, &si, nullptr, &m))) return false;
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp.stage.module = m;
    cp.stage.pName = "main";
    cp.layout = layout_c_;
    VkPipeline pipe = VK_NULL_HANDLE;
    const bool ok = VKCHECK(vkCreateComputePipelines(dev_, pcache_, 1, &cp, nullptr, &pipe));
    vkDestroyShaderModule(dev_, m, nullptr);
    if (ok) pipeline_c_ = pipe;
    return ok;
}

// ---- DEC-155: decoded textures and the light pipeline ----------------------
namespace {
void image_barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags ss, VkAccessFlags sa,
                   VkPipelineStageFlags ds, VkAccessFlags da);
}
bool VkDev::make_dtex_layout() {
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(phys_, VK_FORMAT_R32_UINT, &fp);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((fp.optimalTilingFeatures & need) != need) return false;
    for (int i = 0; i < 2; ++i) { // DEC-157: gathers of 4 packed texels, wrapped as the GS (REPEAT, CLAMP)
        VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sc.magFilter = sc.minFilter = VK_FILTER_NEAREST;
        sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sc.addressModeU = sc.addressModeV = i ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (!VKCHECK(vkCreateSampler(dev_, &sc, nullptr, &lsmp_[i]))) return false;
    }
    // set 1 of the draw shaders: dtexs[kLSlots] (entries written as slots are made) and the samplers
    VkDescriptorSetLayoutBinding lb[3]{};
    for (uint32_t i = 0; i < 3; ++i) {
        lb[i].binding = i;
        lb[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        lb[i].descriptorCount = i ? 1u : kLSlots;
        lb[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        if (i) lb[i].pImmutableSamplers = &lsmp_[i - 1];
    }
    const VkDescriptorBindingFlags bf[3] = {VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT, 0, 0};
    VkDescriptorSetLayoutBindingFlagsCreateInfo bfi{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    bfi.bindingCount = 3;
    bfi.pBindingFlags = bf;
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.pNext = &bfi;
    dl.bindingCount = 3;
    dl.pBindings = lb;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_l_))) return false;
    // set of each slot's decoding: local memory, CLUTs (as the draws), its image
    VkDescriptorSetLayoutBinding db[3]{};
    const uint32_t dbind[3] = {3, 4, 10};
    for (uint32_t i = 0; i < 3; ++i) {
        db[i].binding = dbind[i];
        db[i].descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        db[i].descriptorCount = 1;
        db[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    dl.pNext = nullptr;
    dl.bindingCount = 3;
    dl.pBindings = db;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_d_))) return false;
    VkDescriptorPoolSize ps[4] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kLSlots}, {VK_DESCRIPTOR_TYPE_SAMPLER, 2},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kLSlots * nframes_}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kLSlots * nframes_}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kLSlots * nframes_ + 1u;
    dp.poolSizeCount = 4;
    dp.pPoolSizes = ps;
    if (!VKCHECK(vkCreateDescriptorPool(dev_, &dp, nullptr, &dpool_l_))) return false;
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    da.descriptorPool = dpool_l_;
    da.descriptorSetCount = 1;
    da.pSetLayouts = &dsl_l_;
    return VKCHECK(vkAllocateDescriptorSets(dev_, &da, &lset_));
}

bool VkDev::make_dtex_decode() {
    VkPushConstantRange pcd{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &dsl_d_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcd;
    if (!VKCHECK(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_d_))) return false;
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = sizeof gs_tex_decode;
    si.pCode = gs_tex_decode;
    VkShaderModule m = VK_NULL_HANDLE;
    if (!VKCHECK(vkCreateShaderModule(dev_, &si, nullptr, &m))) return false;
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp.stage.module = m;
    cp.stage.pName = "main";
    cp.layout = layout_d_;
    VkPipeline d = VK_NULL_HANDLE;
    const bool ok = VKCHECK(vkCreateComputePipelines(dev_, pcache_, 1, &cp, nullptr, &d));
    vkDestroyShaderModule(dev_, m, nullptr);
    if (ok) pipeline_d_ = d; // last: light() true only with all of it
    return ok;
}

bool VkDev::tex_make(uint32_t slot, uint32_t w, uint32_t h) {
    if (!light() || slot >= kLSlots || recording_) return false; // before begin(): lset_ is not bound yet
    if (ltex_.size() <= slot) ltex_.resize(slot + 1u);
    LTex& t = ltex_[slot];
    if (t.img && t.w == w && t.h == h) return true;
    // the image and lset_ change: the work in flight (which reads them) first
    wait_gpu();
    if (t.view) vkDestroyImageView(dev_, t.view, nullptr);
    if (t.img) vkDestroyImage(dev_, t.img, nullptr);
    if (t.mem) vkFreeMemory(dev_, t.mem, nullptr);
    t.view = VK_NULL_HANDLE;
    t.img = VK_NULL_HANDLE;
    t.mem = VK_NULL_HANDLE;
    t.w = t.h = 0;
    t.fresh = true;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R32_UINT; // DEC-157: packed texels
    ii.extent = {w, h, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!VKCHECK(vkCreateImage(dev_, &ii, nullptr, &t.img))) return false;
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(dev_, t.img, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, 0);
    if (!VKCHECK(vkAllocateMemory(dev_, &ai, nullptr, &t.mem)) || !VKCHECK(vkBindImageMemory(dev_, t.img, t.mem, 0))) return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t.img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R32_UINT;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (!VKCHECK(vkCreateImageView(dev_, &vi, nullptr, &t.view))) return false;
    for (uint32_t i = 0; i < nframes_; ++i) {
        if (t.dset[i]) continue;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_l_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_d_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &t.dset[i]))) return false;
    }
    VkDescriptorImageInfo ti{VK_NULL_HANDLE, t.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    wr.dstSet = lset_;
    wr.dstBinding = 0;
    wr.dstArrayElement = slot;
    wr.descriptorCount = 1;
    wr.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    wr.pImageInfo = &ti;
    vkUpdateDescriptorSets(dev_, 1, &wr, 0, nullptr);
    t.w = w;
    t.h = h;
    return true;
}

void VkDev::tex_decode(uint32_t slot, uint32_t t0, uint32_t t1, uint32_t texa, uint32_t clut) {
    if (slot >= ltex_.size() || !ltex_[slot].img) return;
    LTex& t = ltex_[slot];
    end_scaled();
    tq_mark(T_COPY); // what was recorded before: not the decoding
    VkDescriptorBufferInfo bi[2] = {{bufs_[B_VRAM].buf, 0, VK_WHOLE_SIZE}, {bufs_[B_CLUT].buf, 0, VK_WHOLE_SIZE}};
    VkDescriptorImageInfo ii{VK_NULL_HANDLE, t.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[3]{};
    const uint32_t bind[3] = {3, 4, 10};
    for (uint32_t i = 0; i < 3; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = t.dset[cur_];
        w[i].dstBinding = bind[i];
        w[i].descriptorCount = 1;
        w[i].descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (i == 2) w[i].pImageInfo = &ii;
        else w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(dev_, 3, w, 0, nullptr);
    // the uploads of this flush (local memory, CLUTs) and earlier reads of the image first
    image_barrier(cmd_, t.img, t.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                  kWork | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
    barrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    t.fresh = false;
    PushConstants pc{};
    pc.scale[0] = t0;
    pc.scale[1] = t1;
    pc.src[0] = texa;
    pc.src[1] = clut;
    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_d_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, layout_d_, 0, 1, &t.dset[cur_], 0, nullptr);
    vkCmdPushConstants(cmd_, layout_d_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cmd_, (t.w + 7u) / 8u, (t.h + 7u) / 8u, 1);
    barrier(cmd_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    tq_mark(T_TEXDEC);
}

void VkDev::swap_frame(Frame& f) {
    std::swap(cmd_, f.cmd);
    std::swap(fence_, f.fence);
    sets_.swap(f.sets);
    sets_c_.swap(f.sets_c);
    sets_z_.swap(f.sets_z);
    sets_f_.swap(f.sets_f);
    std::swap(sets_v_, f.sets_v);
    std::swap(sets_k_, f.sets_k);
    for (int b = 0; b < B_COUNT; ++b)
        if (per_frame(static_cast<Buf>(b))) std::swap(bufs_[b], f.bufs[b]);
    std::swap(stages_[ST_REFRESH], f.refresh);
    std::swap(up_stage_, f.up_stage);
    std::swap(up_used_, f.up_used);
    std::swap(tq_, f.tq);
    std::swap(tq_n_, f.tq_n);
    tq_cat_.swap(f.tq_cat);
    std::swap(in_flight_, f.in_flight);
}

void VkDev::next_frame() {
    if (nframes_ < 2u) return;
    swap_frame(frames_[cur_]); // at rest there
    cur_ = (cur_ + 1u) % nframes_;
    swap_frame(frames_[cur_]);
    last_set_ = VK_NULL_HANDLE;
}

void VkDev::wait_gpu() {
    if (nframes_ > 1u) {
        const auto t0 = std::chrono::steady_clock::now();
        for (Frame& f : frames_) {
            if (!f.in_flight || f.waited) continue;
            VKCHECK(vkWaitForFences(dev_, 1, &f.fence, VK_TRUE, UINT64_MAX));
            f.waited = true; // its times are read and its fence reset when it comes back (wait_frame)
        }
        submit_ns.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                            std::memory_order_relaxed);
    }
    wait_frame();
}

void VkDev::wait_frame() {
    if (!in_flight_) { // DEC-163: this frame's first use
        if (nframes_ < 2u || recording_ || !pending_.empty()) return;
        if (!up_stage_.buf && up_want_) {
            up_used_ = 0;
            if (!make_buffer(up_stage_, up_want_, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false)) free_buffer(up_stage_);
        }
        Buffer& r = stages_[ST_REFRESH];
        if (!r.buf && refresh_want_ && !make_buffer(r, refresh_want_, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false)) free_buffer(r);
        return;
    }
    in_flight_ = false;
    frames_[cur_].waited = false;
    const auto t0 = std::chrono::steady_clock::now();
    VKCHECK(vkWaitForFences(dev_, 1, &fence_, VK_TRUE, UINT64_MAX));
    vkResetFences(dev_, 1, &fence_);
    tq_collect();
    // counted as time waiting for the GPU (DEC-115)
    submit_ns.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                        std::memory_order_relaxed);
}

bool VkDev::submit_async() {
    end_scaled();
    barrier(cmd_, kWork, kAccess, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    tq_mark(T_END);
    vkEndCommandBuffer(cmd_);
    recording_ = false;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    const bool ok = queue_submit(si, fence_);
    in_flight_ = ok;
    if (ok) next_frame();
    return ok;
}

bool VkDev::submit() {
    end_scaled();
    barrier(cmd_, kWork, kAccess, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    tq_mark(T_END);
    vkEndCommandBuffer(cmd_);
    recording_ = false;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    bool ok = queue_submit(si, fence_) && VKCHECK(vkWaitForFences(dev_, 1, &fence_, VK_TRUE, UINT64_MAX));
    vkResetFences(dev_, 1, &fence_);
    if (ok) tq_collect();
    return ok;
}

// PS2_VK_GPU_TIMES: the timestamps of the finished submission, by kind
void VkDev::tq_collect() {
    if (!tq_ || tq_n_ < 2) return;
    uint64_t t[kTimes];
    if (vkGetQueryPoolResults(dev_, tq_, 0, tq_n_, sizeof(uint64_t) * tq_n_, t, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    for (uint32_t i = 1; i < tq_n_; ++i) {
        tq_ns_[tq_cat_[i]] += static_cast<double>(t[i] - t[i - 1]) * tq_period_;
        ++tq_cnt_[tq_cat_[i]];
    }
    tq_n_ = 0;
    if (++tq_subs_ % 20000 == 0) tq_print();
}

void VkDev::tq_print() {
    static const char* const names[T_COUNT] = {"start", "upload", "stage_in", "readback", "scaled", "copy", "draw_lo", "draw_hd",
                                               "native_lo", "native_hd", "zback_lo", "zback_hd", "tiles", "blend_hd", "texdec", "catch_up", "end"};
    double total = 0;
    for (double v : tq_ns_) total += v;
    std::fprintf(stderr, "ps2_gpu (Vulkan): gpu times after %llu submissions, %.0f ms:", static_cast<unsigned long long>(tq_subs_), total / 1e6);
    for (int c = 1; c < T_COUNT; ++c)
        if (tq_cnt_[c]) std::fprintf(stderr, " %s=%.0fms/%llu", names[c], tq_ns_[c] / 1e6, static_cast<unsigned long long>(tq_cnt_[c]));
    std::fprintf(stderr, "\n");
}

// ---- DEC-151: picture slots and the presentation ----------------------------
// The shown picture stays on the GPU: the GS thread copies it into an RGBA8
// slot (no read back, no CPU conversion) and the presenting thread blits the
// slot onto the window's swapchain (nearest / linear, SHARP in two steps as
// the SDL window did). The GS words are bytes R, G, B, A: copied as they are
// into R8G8B8A8 (formats of the same size), the 4th byte is not shown.

bool VkDev::make_rgba(uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImage& img, VkDeviceMemory& mem) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM;
    ii.extent = {w, h, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    if (!VKCHECK(vkCreateImage(dev_, &ii, nullptr, &img))) {
        img = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(dev_, img, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = memory_type(mr.memoryTypeBits, 0);
    if (!VKCHECK(vkAllocateMemory(dev_, &ai, nullptr, &mem)) || !VKCHECK(vkBindImageMemory(dev_, img, mem, 0))) {
        free_rgba(img, mem);
        return false;
    }
    return true;
}

void VkDev::free_rgba(VkImage& img, VkDeviceMemory& mem) {
    if (img) vkDestroyImage(dev_, img, nullptr);
    if (mem) vkFreeMemory(dev_, mem, nullptr);
    img = VK_NULL_HANDLE;
    mem = VK_NULL_HANDLE;
}

void VkDev::wait_read(uint64_t value) {
    if (!value || !timeline_) return;
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &timeline_;
    wi.pValues = &value;
    wait_semaphores_(dev_, &wi, UINT64_C(2000000000)); // a lost present must not block the game for ever
}

namespace {
void image_barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags ss, VkAccessFlags sa,
                   VkPipelineStageFlags ds, VkAccessFlags da) {
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.oldLayout = from;
    ib.newLayout = to;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = img;
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ib.srcAccessMask = sa;
    ib.dstAccessMask = da;
    vkCmdPipelineBarrier(cmd, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &ib);
}
constexpr VkImageUsageFlags kRgbaUse = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
} // namespace

bool VkDev::picture_slot(int slot, Image* src, uint32_t w, uint32_t h, const PicCopy* c, size_t n) {
    if (slot < 0 || slot >= kSlots || !recording_ || !timeline_ || !w || !h || !n) return false;
    Slot& s = slots_[slot];
    if (!s.img || s.w != w || s.h != h) {
        wait_read(s.read.load(std::memory_order_acquire)); // a present may still read the old image
        if (s.img) wait_gpu(); // DEC-163: and an earlier submission still write it
        free_rgba(s.img, s.mem);
        s.w = s.h = 0;
        if (!make_rgba(w, h, kRgbaUse, s.img, s.mem)) return false;
        s.w = w;
        s.h = h;
        s.fresh = true;
    }
    sync();
    use(src);
    // after the GS work recorded so far and the presents that read the slot
    // (earlier submissions on the queue): the first scope covers them
    image_barrier(cmd_, s.img, s.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, kWork,
                  kAccess, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    s.fresh = false;
    std::vector<VkImageCopy> r(n);
    for (size_t i = 0; i < n; ++i) {
        r[i] = VkImageCopy{};
        r[i].srcSubresource = r[i].dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r[i].srcOffset = {c[i].sx, c[i].sy, 0};
        r[i].dstOffset = {c[i].dx, c[i].dy, 0};
        r[i].extent = {c[i].w, c[i].h, 1};
    }
    vkCmdCopyImage(cmd_, V(src)->img, VK_IMAGE_LAYOUT_GENERAL, s.img, VK_IMAGE_LAYOUT_GENERAL, static_cast<uint32_t>(n), r.data());
    return true;
}

bool VkDev::present_start(uint64_t surface) {
    present_stop();
    if (!can_present_ || !timeline_ || !surface) return false;
    VkSurfaceKHR sf;
    static_assert(sizeof sf <= sizeof surface, "surface handle");
    std::memcpy(&sf, &surface, sizeof sf);
    VkBool32 ok = VK_FALSE;
    if (vkGetPhysicalDeviceSurfaceSupportKHR(phys_, family_, sf, &ok) != VK_SUCCESS || !ok) return false;
    surface_ = sf;
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cp.queueFamilyIndex = family_;
    bool good = VKCHECK(vkCreateCommandPool(dev_, &cp, nullptr, &ppool_));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = ppool_;
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 2;
    good = good && VKCHECK(vkAllocateCommandBuffers(dev_, &ca, pcmd_));
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (int i = 0; i < 2 && good; ++i)
        good = VKCHECK(vkCreateFence(dev_, &fi, nullptr, &pfence_[i])) && VKCHECK(vkCreateSemaphore(dev_, &si, nullptr, &acq_[i]));
    if (!good) {
        present_stop();
        return false;
    }
    pframe_ = 0;
    return true; // the swapchain is made at the first present, at the window's size
}

void VkDev::free_swapchain() {
    for (VkSemaphore s : done_) vkDestroySemaphore(dev_, s, nullptr);
    done_.clear();
    swap_imgs_.clear();
    if (swap_) vkDestroySwapchainKHR(dev_, swap_, nullptr);
    swap_ = VK_NULL_HANDLE;
    swap_w_ = swap_h_ = 0;
    swap_vsync_ = -1;
}

void VkDev::present_stop() {
    if (!surface_ && !ppool_) return;
    device_idle();
    free_swapchain();
    for (int i = 0; i < 2; ++i) {
        if (pfence_[i]) vkDestroyFence(dev_, pfence_[i], nullptr);
        if (acq_[i]) vkDestroySemaphore(dev_, acq_[i], nullptr);
        pfence_[i] = VK_NULL_HANDLE;
        acq_[i] = VK_NULL_HANDLE;
        free_buffer(pup_[i]);
    }
    free_buffer(pshot_);
    free_rgba(cpu_img_, cpu_mem_);
    cpu_w_ = cpu_h_ = 0;
    free_rgba(mid_, mid_mem_);
    mid_w_ = mid_h_ = 0;
    for (Half& hf : half_) {
        free_rgba(hf.img, hf.mem);
        hf.w = hf.h = 0;
    }
    if (ppool_) vkDestroyCommandPool(dev_, ppool_, nullptr); // frees pcmd_
    ppool_ = VK_NULL_HANDLE;
    pcmd_[0] = pcmd_[1] = VK_NULL_HANDLE;
    surface_ = VK_NULL_HANDLE; // the window destroys it
    vsync_now_ = 0;
}

bool VkDev::make_swapchain(uint32_t w, uint32_t h, int vsync) {
    device_idle(); // the old images may still be drawn or shown
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps) != VK_SUCCESS) return false;
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return false;
    VkExtent2D ext = caps.currentExtent;
    if (ext.width == UINT32_MAX) {
        ext.width = std::clamp(w, caps.minImageExtent.width, caps.maxImageExtent.width);
        ext.height = std::clamp(h, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!ext.width || !ext.height) return false; // minimised
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &n, fmts.data());
    VkSurfaceFormatKHR pick{VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    for (VkFormat want : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM}) {
        if (pick.format != VK_FORMAT_UNDEFINED) break;
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(phys_, want, &fp);
        if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) continue;
        for (auto& f : fmts)
            if (f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { pick = f; break; }
    }
    if (pick.format == VK_FORMAT_UNDEFINED) return false;
    vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &n, modes.data());
    auto has = [&](VkPresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR; // always offered
    if (vsync == 2 && has(VK_PRESENT_MODE_FIFO_RELAXED_KHR)) mode = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
    else if (vsync == 0 && has(VK_PRESENT_MODE_IMMEDIATE_KHR)) mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if (vsync == 0 && has(VK_PRESENT_MODE_MAILBOX_KHR)) mode = VK_PRESENT_MODE_MAILBOX_KHR;
    uint32_t count = caps.minImageCount + 1u;
    if (caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface_;
    ci.minImageCount = count;
    ci.imageFormat = pick.format;
    ci.imageColorSpace = pick.colorSpace;
    ci.imageExtent = ext;
    ci.imageArrayLayers = 1;
    swap_src_ = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | static_cast<VkImageUsageFlags>(swap_src_ ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
#if defined(__ANDROID__)
    // DEC-162: a blit cannot turn the picture: on a phone held sideways the
    // compositor does it (identity), or the picture would lie on its side
    if (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
#endif
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & ci.compositeAlpha))
        for (uint32_t b = 1; b <= VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR; b <<= 1)
            if (caps.supportedCompositeAlpha & b) { ci.compositeAlpha = static_cast<VkCompositeAlphaFlagBitsKHR>(b); break; }
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = swap_;
    VkSwapchainKHR ns = VK_NULL_HANDLE;
    if (!VKCHECK(vkCreateSwapchainKHR(dev_, &ci, nullptr, &ns))) return false;
    free_swapchain();
    swap_ = ns;
    vkGetSwapchainImagesKHR(dev_, swap_, &n, nullptr);
    swap_imgs_.resize(n);
    vkGetSwapchainImagesKHR(dev_, swap_, &n, swap_imgs_.data());
    VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    done_.assign(n, VK_NULL_HANDLE);
    for (auto& s : done_)
        if (!VKCHECK(vkCreateSemaphore(dev_, &si, nullptr, &s))) return false;
    swap_fmt_ = pick.format;
    swap_w_ = w; // asked size (a fixed surface extent may differ: ext)
    swap_h_ = h;
    swap_vsync_ = vsync;
    vsync_now_ = mode == VK_PRESENT_MODE_FIFO_KHR ? 1 : mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR ? 2 : 0;
    ext_w_ = ext.width;
    ext_h_ = ext.height;
    return true;
}

int VkDev::present(const PresentView& v) {
    if (!surface_ || !ppool_) return -1;
    if (!v.ow || !v.oh) return 0;
    const uint32_t f = pframe_;
    VkFence both[2] = {pfence_[0], pfence_[1]};
    if (!VKCHECK(vkWaitForFences(dev_, 1, &pfence_[f], VK_TRUE, UINT64_MAX))) return -1;
    if (!swap_ || swap_w_ != v.ow || swap_h_ != v.oh || swap_vsync_ != v.vsync)
        if (!make_swapchain(v.ow, v.oh, v.vsync)) return 0; // minimised, or tried again at the next present
    // what this present reads, made before the image is acquired
    VkImage src = VK_NULL_HANDLE;
    bool upload = false;
    if (v.slot >= 0 && v.slot < kSlots && slots_[v.slot].img && slots_[v.slot].w == v.pw && slots_[v.slot].h == v.ph) {
        src = slots_[v.slot].img;
    } else if (v.pixels && v.pw && v.ph) {
        const VkDeviceSize bytes = VkDeviceSize{v.pw} * v.ph * 4u;
        Buffer& b = pup_[f];
        if (b.size < bytes || !b.map) {
            free_buffer(b);
            if (!make_buffer(b, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false) || !b.map) { free_buffer(b); return -1; }
        }
        std::memcpy(b.map, v.pixels, static_cast<size_t>(bytes));
        if (cpu_w_ != v.pw || cpu_h_ != v.ph) {
            vkWaitForFences(dev_, 2, both, VK_TRUE, UINT64_MAX); // the other frame may read it
            free_rgba(cpu_img_, cpu_mem_);
            cpu_w_ = cpu_h_ = 0;
            if (!make_rgba(v.pw, v.ph, kRgbaUse, cpu_img_, cpu_mem_)) return -1;
            cpu_w_ = v.pw;
            cpu_h_ = v.ph;
            cpu_fresh_ = true;
        }
        src = cpu_img_;
        upload = true;
    }
    const bool sharp = src && v.mw && v.mh;
    if (sharp && (mid_w_ != v.mw || mid_h_ != v.mh)) {
        vkWaitForFences(dev_, 2, both, VK_TRUE, UINT64_MAX);
        free_rgba(mid_, mid_mem_);
        mid_w_ = mid_h_ = 0;
        if (!make_rgba(v.mw, v.mh, kRgbaUse, mid_, mid_mem_)) return -1;
        mid_w_ = v.mw;
        mid_h_ = v.mh;
        mid_fresh_ = true;
    }
    // DEC-158: the halving steps of a picture larger than twice its rectangle
    int halves = 0;
    if (src && !sharp && v.dw && v.dh) {
        uint32_t w = v.pw, h = v.ph;
        while (halves < kHalves && (w > 2u * v.dw || h > 2u * v.dh)) {
            if (w > 2u * v.dw) w = (w + 1u) / 2u;
            if (h > 2u * v.dh) h = (h + 1u) / 2u;
            Half& hf = half_[halves];
            if (hf.w != w || hf.h != h) {
                vkWaitForFences(dev_, 2, both, VK_TRUE, UINT64_MAX);
                free_rgba(hf.img, hf.mem);
                hf.w = hf.h = 0;
                if (!make_rgba(w, h, kRgbaUse, hf.img, hf.mem)) return -1;
                hf.w = w;
                hf.h = h;
                hf.fresh = true;
            }
            ++halves;
        }
    }
    const VkDeviceSize shot_bytes = VkDeviceSize{ext_w_} * ext_h_ * 4u;
    const bool shot = v.shot && swap_src_;
    if (shot && pshot_.size < shot_bytes) {
        free_buffer(pshot_);
        if (!make_buffer(pshot_, shot_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)) { free_buffer(pshot_); return -1; }
    }
    uint32_t idx = 0;
    VkResult r = vkAcquireNextImageKHR(dev_, swap_, UINT64_MAX, acq_[f], VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        swap_vsync_ = -1; // made again at the next present
        return 0;
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        fail("vkAcquireNextImageKHR", r);
        return -1;
    }
    vkResetFences(dev_, 1, &pfence_[f]);
    VkCommandBuffer cmd = pcmd_[f];
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    // the GS thread's copies into the slot (earlier submissions, waited for)
    barrier(cmd, kWork, kAccess, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    if (upload) {
        image_barrier(cmd, cpu_img_, cpu_fresh_ ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        cpu_fresh_ = false;
        VkBufferImageCopy bc{};
        bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        bc.imageExtent = {v.pw, v.ph, 1};
        vkCmdCopyBufferToImage(cmd, pup_[f].buf, cpu_img_, VK_IMAGE_LAYOUT_GENERAL, 1, &bc);
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    }
    const VkImage dst = swap_imgs_[idx];
    image_barrier(cmd, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    const VkClearColorValue black{{0.0f, 0.0f, 0.0f, 1.0f}};
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
    // the picture's rectangle, within the swapchain's images
    const int x0 = std::clamp(v.dx, 0, static_cast<int>(ext_w_)), y0 = std::clamp(v.dy, 0, static_cast<int>(ext_h_));
    const int x1 = std::clamp(v.dx + static_cast<int>(v.dw), 0, static_cast<int>(ext_w_));
    const int y1 = std::clamp(v.dy + static_cast<int>(v.dh), 0, static_cast<int>(ext_h_));
    if (src && x1 > x0 && y1 > y0) {
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageBlit b{};
        b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        b.srcOffsets[1] = {static_cast<int>(v.pw), static_cast<int>(v.ph), 1};
        VkImage from = src;
        if (sharp) { // whole multiples first, each source pixel the same size
            image_barrier(cmd, mid_, mid_fresh_ ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
            mid_fresh_ = false;
            b.dstOffsets[1] = {static_cast<int>(v.mw), static_cast<int>(v.mh), 1};
            vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_GENERAL, mid_, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_NEAREST);
            barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            b.srcOffsets[1] = b.dstOffsets[1];
            from = mid_;
        }
        for (int i = 0; i < halves; ++i) { // DEC-158: box halving steps
            Half& hf = half_[i];
            image_barrier(cmd, hf.img, hf.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
            hf.fresh = false;
            b.dstOffsets[0] = {0, 0, 0};
            b.dstOffsets[1] = {static_cast<int>(hf.w), static_cast<int>(hf.h), 1};
            vkCmdBlitImage(cmd, from, VK_IMAGE_LAYOUT_GENERAL, hf.img, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_LINEAR);
            barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            b.srcOffsets[1] = b.dstOffsets[1];
            from = hf.img;
        }
        b.dstOffsets[0] = {x0, y0, 0};
        b.dstOffsets[1] = {x1, y1, 1};
        vkCmdBlitImage(cmd, from, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b,
                       sharp || v.linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
    if (shot) {
        image_barrier(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy bc{};
        bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        bc.imageExtent = {ext_w_, ext_h_, 1};
        vkCmdCopyImageToBuffer(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pshot_.buf, 1, &bc);
        barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        image_barrier(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                      VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
    } else {
        image_barrier(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
    }
    vkEndCommandBuffer(cmd);
    const uint64_t value = pvalue_ + 1u;
    const uint64_t signal_values[2] = {0, value};
    const VkSemaphore signals[2] = {done_[idx], timeline_};
    VkTimelineSemaphoreSubmitInfo ts{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    ts.signalSemaphoreValueCount = 2;
    ts.pSignalSemaphoreValues = signal_values;
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.pNext = &ts;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &acq_[f];
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 2;
    si.pSignalSemaphores = signals;
    if (!queue_submit(si, pfence_[f])) return -1;
    pvalue_ = value;
    if (v.slot >= 0 && v.slot < kSlots && src == slots_[v.slot].img) slots_[v.slot].read.store(value, std::memory_order_release);
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &done_[idx];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swap_;
    pi.pImageIndices = &idx;
    {
        std::lock_guard<std::mutex> g(qm_);
        r = vkQueuePresentKHR(queue_, &pi);
    }
    pframe_ = f ^ 1u;
#if defined(__ANDROID__)
    if (r == VK_SUBOPTIMAL_KHR) r = VK_SUCCESS; // DEC-162: said of every picture the compositor turns; a new size comes as v.ow / v.oh
#endif
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) swap_vsync_ = -1; // made again at the next present
    else if (r != VK_SUCCESS) {
        fail("vkQueuePresentKHR", r);
        return -1;
    }
    if (v.shot) {
        if (!shot) {
            std::memset(v.shot, 0, size_t{v.ow} * v.oh * 4u);
        } else {
            vkWaitForFences(dev_, 1, &pfence_[f], VK_TRUE, UINT64_MAX);
            const auto* s = static_cast<const uint8_t*>(pshot_.map);
            const bool bgra = swap_fmt_ == VK_FORMAT_B8G8R8A8_UNORM;
            for (uint32_t y = 0; y < v.oh; ++y)
                for (uint32_t x = 0; x < v.ow; ++x) {
                    uint8_t* o = v.shot + (size_t{y} * v.ow + x) * 4u;
                    if (x >= ext_w_ || y >= ext_h_) { o[0] = o[1] = o[2] = 0; o[3] = 255; continue; }
                    const uint8_t* p = s + (size_t{y} * ext_w_ + x) * 4u;
                    o[0] = bgra ? p[2] : p[0];
                    o[1] = p[1];
                    o[2] = bgra ? p[0] : p[2];
                    o[3] = 255;
                }
        }
    }
    return 1;
}

bool VkDev::make_pipeline() {
    VkDescriptorSetLayoutBinding b[7]{};
    for (uint32_t i = 0; i < 7; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i < 2 || i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        if (i == 2) b[i].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT; // DEC-171: gs_draw.vert reads the primitives' records
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 7;
    dl.pBindings = b;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_))) return false;
    // sets: one per draw of a submission
    const uint32_t kSets = kPassSets * nframes_; // DEC-163
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * kSets}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * kSets}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kSets;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = ps;
    if (!VKCHECK(vkCreateDescriptorPool(dev_, &dp, nullptr, &dpool_))) return false;
    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    if (dtex_ && !make_dtex_layout()) { // DEC-155: without it, the shaders that decode local memory
        std::fprintf(stderr, "ps2_gpu (Vulkan): decoded textures unavailable\n");
        lset_ = VK_NULL_HANDLE;
    }
    const VkDescriptorSetLayout sl[2] = {dsl_, dsl_l_};
    pl.setLayoutCount = lset_ ? 2u : 1u;
    pl.pSetLayouts = sl;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    if (!VKCHECK(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_))) return false;

    if (lset_) // DEC-155: the variants that read the decoded textures (set 1)
        pipeline_ = interlock_ ? graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_il_dtex, sizeof gs_draw_frag_il_dtex, layout_, true, false, 0)
                               : graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_dtex, sizeof gs_draw_frag_dtex, layout_, true, false, 0);
    else
        pipeline_ = interlock_ ? graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_il, sizeof gs_draw_frag_il, layout_, true, false, 0)
                               : graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag, sizeof gs_draw_frag, layout_, true, false, 0);
    return pipeline_ != VK_NULL_HANDLE;
}

VkPipeline VkDev::graphics_pipeline(const uint32_t* vs_code, size_t vs_bytes, const uint32_t* fs_code, size_t fs_bytes, VkPipelineLayout layout,
                                    bool verts, bool color, int depth, int blend, int one, const VkSpecializationInfo* spec, const HwState* hw) {
    auto shader = [&](const uint32_t* code, size_t bytes) {
        VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        si.codeSize = bytes;
        si.pCode = code;
        VkShaderModule m = VK_NULL_HANDLE;
        VKCHECK(vkCreateShaderModule(dev_, &si, nullptr, &m));
        return m;
    };
    VkShaderModule vs = shader(vs_code, vs_bytes);
    VkShaderModule fs = shader(fs_code, fs_bytes);
    if (!vs || !fs) {
        if (vs) vkDestroyShaderModule(dev_, vs, nullptr);
        if (fs) vkDestroyShaderModule(dev_, fs, nullptr);
        return VK_NULL_HANDLE;
    }
    VkPipelineShaderStageCreateInfo st[2]{};
    st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = vs;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = fs;
    st[1].pSpecializationInfo = spec; // DEC-171
    st[1].pName = "main";
    VkVertexInputBindingDescription vb{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription va[5] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, x)},
                                               {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, r)},
                                               {2, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, z)},
                                               {3, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, pid)},
                                               {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, s)}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (verts) {
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &vb;
        vi.vertexAttributeDescriptionCount = 5;
        vi.pVertexAttributeDescriptions = va;
    }
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    // DEC-146: the native draw's colour attachment (no blending: an integer
    // format); the Z -> depth conversion shares its rendering and writes no colour
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = depth == 2 ? (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT) : 0u;
    if (blend >= 0) { // DEC-154: colour = source + / - destination * factor, alpha replaced
        static const VkBlendOp ops[3] = {VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT};
        static const VkBlendFactor fd[4] = {VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC1_ALPHA,
                                            VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA};
        cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstColorBlendFactor = fd[blend & 3];
        cba.colorBlendOp = ops[blend >> 2];
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    if (blend == kBrighten) { // DEC-172: Cd * source + Cd
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
    }
    if (hw && !hw->blended) cba.blendEnable = VK_FALSE;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    if (color) {
        cb.attachmentCount = 1;
        cb.pAttachments = &cba;
    }
    // DEC-170: the frame (and Z) words, whole
    const VkPipelineColorBlendAttachmentState word{VK_FALSE, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ZERO,
                                                   VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, VK_COLOR_COMPONENT_R_BIT};
    const VkPipelineColorBlendAttachmentState words[2] = {word, word};
    if (one) {
        cb.attachmentCount = static_cast<uint32_t>(one);
        cb.pAttachments = words;
    }
    VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    dss.depthTestEnable = depth ? VK_TRUE : VK_FALSE;
    dss.depthWriteEnable = depth ? VK_TRUE : VK_FALSE;
    dss.depthCompareOp = depth == 2 ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_ALWAYS;
    if (hw) {
        dss.depthTestEnable = hw->ztest ? VK_TRUE : VK_FALSE;
        dss.depthWriteEnable = hw->zwrite ? VK_TRUE : VK_FALSE;
        dss.depthCompareOp = hw->op;
    }
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    const VkFormat cfmt = blend >= 0 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R32_UINT;
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    if (color) {
        ri.colorAttachmentCount = 1;
        ri.pColorAttachmentFormats = &cfmt;
    }
    if (depth) ri.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    if (one) gp.renderPass = rpass_[one == 2 ? P_ONEZ : P_ONE]; // DEC-170
    else if (legacy_) gp.renderPass = rpass_[blend >= 0 ? (depth ? P_HW : P_BLEND) : color ? P_NATIVE : depth ? P_DEPTH : P_NONE]; // DEC-162
    else gp.pNext = &ri;
    gp.stageCount = 2;
    gp.pStages = st;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pDepthStencilState = depth ? &dss : nullptr;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &ds;
    gp.layout = layout;
    VkPipeline pipe = VK_NULL_HANDLE;
    if (!VKCHECK(vkCreateGraphicsPipelines(dev_, pcache_, 1, &gp, nullptr, &pipe))) pipe = VK_NULL_HANDLE;
    vkDestroyShaderModule(dev_, vs, nullptr);
    vkDestroyShaderModule(dev_, fs, nullptr);
    return pipe;
}

// DEC-146: offered when the device keeps D32_SFLOAT as a sampled depth
// attachment; otherwise the layered draw() only (not an error)
bool VkDev::make_native_pipelines() {
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(phys_, VK_FORMAT_D32_SFLOAT, &fp);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((fp.optimalTilingFeatures & need) != need) return false;
    VkDescriptorSetLayoutBinding b[2]{};
    for (uint32_t i = 0; i < 2; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 2;
    dl.pBindings = b;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_z_))) return false;
    const uint32_t kSets = kPassSets * nframes_; // DEC-163
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSets}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSets}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kSets;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = ps;
    if (!VKCHECK(vkCreateDescriptorPool(dev_, &dp, nullptr, &dpool_z_))) return false;
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &dsl_z_;
    if (!VKCHECK(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_z_))) return false;
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sc.magFilter = sc.minFilter = VK_FILTER_NEAREST;
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (!VKCHECK(vkCreateSampler(dev_, &sc, nullptr, &sampler_))) return false;
    pipeline_zd_ = graphics_pipeline(gs_zconv_vert, sizeof gs_zconv_vert, gs_zconv_frag_depth, sizeof gs_zconv_frag_depth, layout_z_, false, true, 1);
    pipeline_zb_ = graphics_pipeline(gs_zconv_vert, sizeof gs_zconv_vert, gs_zconv_frag_zb, sizeof gs_zconv_frag_zb, layout_z_, false, false, 0);
    VkPipeline n = lset_ ? graphics_pipeline(gs_draw_vert_native, sizeof gs_draw_vert_native, gs_draw_frag_native_dtex, sizeof gs_draw_frag_native_dtex, layout_, true, true, 2)
                         : graphics_pipeline(gs_draw_vert_native, sizeof gs_draw_vert_native, gs_draw_frag_native, sizeof gs_draw_frag_native, layout_, true, true, 2);
    if (!pipeline_zd_ || !pipeline_zb_ || !n) {
        if (n) vkDestroyPipeline(dev_, n, nullptr);
        return false;
    }
    pipeline_n_ = n; // last: native() true only with all three
    return true;
}

// DEC-154: offered with dual-source blending (the factor C is the second
// output's alpha) and RGBA8 colour attachments that blend
bool VkDev::make_blend_pipelines() {
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(phys_, VK_FORMAT_R8G8B8A8_UNORM, &fp);
    if (!dual_src_ || !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)) return false;
    VkPipeline b[kBlendModes]{};
    bool ok = true;
    for (int m = 0; m < kBlendModes && ok; ++m)
        ok = (b[m] = lset_ ? graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_blend_dtex, sizeof gs_draw_frag_blend_dtex, layout_, true, true, 0, m)
                           : graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_blend, sizeof gs_draw_frag_blend, layout_, true, true, 0, m)) != VK_NULL_HANDLE;
    for (int m = kBlendModes - 1; m >= 0; --m) // pipeline_b_[0] last: blend() true only with all of them
        if (ok) pipeline_b_[m] = b[m];
        else if (b[m]) vkDestroyPipeline(dev_, b[m], nullptr);
    return ok;
}

// DEC-170: the draw shaders with the frame and Z words as attachments they
// read back (input attachments, core Vulkan)
bool VkDev::make_one_pass() {
    if (!make_render_passes(P_ONE, P_COUNT)) return false;
    VkDescriptorSetLayoutBinding b[7]{};
    for (uint32_t i = 0; i < 7; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT : i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        if (i == 2) b[i].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT; // DEC-171: gs_draw.vert reads the primitives' records
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 7;
    dl.pBindings = b;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_f_))) return false;
    const uint32_t kSets = kPassSets * nframes_;
    const VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 2 * kSets}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSets},
                                        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * kSets}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kSets;
    dp.poolSizeCount = 3;
    dp.pPoolSizes = ps;
    if (!VKCHECK(vkCreateDescriptorPool(dev_, &dp, nullptr, &dpool_f_))) return false;
    const VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
    const VkDescriptorSetLayout sl[2] = {dsl_f_, dsl_l_};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = lset_ ? 2u : 1u;
    pl.pSetLayouts = sl;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    if (!VKCHECK(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_f_))) return false;
    pipeline_f_[1] = lset_ ? graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_onez_dtex, sizeof gs_draw_frag_onez_dtex, layout_f_, true, true, 0, -1, 2)
                           : graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_onez, sizeof gs_draw_frag_onez, layout_f_, true, true, 0, -1, 2);
    if (!pipeline_f_[1]) return false;
    pipeline_f_[0] = lset_ ? graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_one_dtex, sizeof gs_draw_frag_one_dtex, layout_f_, true, true, 0, -1, 1)
                           : graphics_pipeline(gs_draw_vert, sizeof gs_draw_vert, gs_draw_frag_one, sizeof gs_draw_frag_one, layout_f_, true, true, 0, -1, 1);
    return pipeline_f_[0] != VK_NULL_HANDLE; // last: one_pass() true only with both
}

void VkDev::draw_blend(const Pass& p, const BlendRun* runs, size_t n) {
    constexpr VkPipelineStageFlags kAll = kWork | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    constexpr VkAccessFlags kAllAccess = kAccess | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    end_scaled();
    if (!n || !V(p.fb)->cview) return;
    VkDescriptorSet set = draw_set(p);
    if (!set) return;
    barrier(cmd_, kAll, kAllAccess, kAll, kAllAccess);
    const VkRect2D sc{{p.sc_x, p.sc_y}, {p.sc_w, p.sc_h}};
    const VkViewport vp{0, 0, static_cast<float>(p.vw), static_cast<float>(p.vh), 0, 1};
    if (!begin_pass(P_BLEND, sc, p.fb->w, p.fb->h, V(p.fb)->cview, VK_NULL_HANDLE)) return;
    vkCmdSetViewport(cmd_, 0, 1, &vp);
    vkCmdSetScissor(cmd_, 0, 1, &sc);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd_, 0, 1, &bufs_[B_VERT].buf, &zero);
    bind_draw_sets(set);
    vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p.pc, &p.pc);
    uint32_t bound = UINT32_MAX;
    for (size_t i = 0; i < n; ++i) {
        if (runs[i].mode >= static_cast<uint32_t>(kBlendModes) || !runs[i].count) continue;
        if (runs[i].mode != bound) vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_b_[bound = runs[i].mode]);
        vkCmdDraw(cmd_, runs[i].count, 1, runs[i].first, 0);
    }
    end_pass();
    barrier(cmd_, kAll, kAllAccess, kAll, kAllAccess);
    dirty_ = false; // the barrier above orders the next operation
    tq_mark(T_BLEND_HD);
}

// ---- DEC-169: compiled shaders kept between runs ---------------------------
// PS2_VK_CACHE names the file (not set: no file). The driver checks that the
// data is its own (device, driver version); ours says that the file is whole.
// FR : programmes graphiques deja compiles gardes entre deux lancements.
struct CacheHead { char magic[8]; uint64_t size, sum; };
static uint64_t cache_sum(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}
void VkDev::load_cache() {
    const char* path = std::getenv("PS2_VK_CACHE");
    if (path && *path) cache_path_ = path;
    std::vector<uint8_t> data;
    if (std::FILE* f = cache_path_.empty() ? nullptr : std::fopen(cache_path_.c_str(), "rb")) {
        CacheHead h{};
        if (std::fread(&h, sizeof h, 1, f) == 1 && std::memcmp(h.magic, "PS2VKPC1", 8) == 0 && h.size && h.size <= (uint64_t{64} << 20)) {
            data.resize(static_cast<size_t>(h.size));
            if (std::fread(data.data(), 1, data.size(), f) != data.size() || cache_sum(data.data(), data.size()) != h.sum) data.clear();
            else cache_sum_ = h.sum;
        }
        std::fclose(f);
    }
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    ci.initialDataSize = data.size();
    ci.pInitialData = data.empty() ? nullptr : data.data();
    if (vkCreatePipelineCache(dev_, &ci, nullptr, &pcache_) != VK_SUCCESS) pcache_ = VK_NULL_HANDLE; // compiled as before
    if (!cache_path_.empty()) std::fprintf(stderr, "ps2_gpu (Vulkan): shader cache %zu KiB read\n", data.size() / 1024u);
}
void VkDev::save_cache() {
    size_t n = 0;
    if (cache_path_.empty() || !pcache_ || vkGetPipelineCacheData(dev_, pcache_, &n, nullptr) != VK_SUCCESS || !n) return;
    std::vector<uint8_t> data(n);
    if (vkGetPipelineCacheData(dev_, pcache_, &n, data.data()) != VK_SUCCESS || !n) return;
    CacheHead h{{'P', 'S', '2', 'V', 'K', 'P', 'C', '1'}, n, cache_sum(data.data(), n)};
    if (h.sum == cache_sum_) return;
    const std::string tmp = cache_path_ + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    bool ok = std::fwrite(&h, sizeof h, 1, f) == 1 && std::fwrite(data.data(), 1, n, f) == n;
    ok = std::fclose(f) == 0 && ok;
    std::remove(ok ? cache_path_.c_str() : tmp.c_str()); // (Windows: rename does not replace)
    if (ok) std::rename(tmp.c_str(), cache_path_.c_str());
}

bool VkDev::init(const DevOptions& opt, char* err, size_t err_size) {
    auto set_err = [&](const char* m) { if (err && err_size) std::snprintf(err, err_size, "%s", m); return false; };
    bool validation = false;
    if (opt.validation) {
        uint32_t n = 0;
        vkEnumerateInstanceLayerProperties(&n, nullptr);
        std::vector<VkLayerProperties> layers(n);
        vkEnumerateInstanceLayerProperties(&n, layers.data());
        for (auto& l : layers) validation |= std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0;
    }
    const char* layer = "VK_LAYER_KHRONOS_validation";
    const char* ext = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = "ps2-native";
    ai.apiVersion = VK_API_VERSION_1_3;
    VkDebugUtilsMessengerCreateInfoEXT dm{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    dm.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    dm.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                     VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    dm.pfnUserCallback = on_debug;
    dm.pUserData = static_cast<Dev*>(this);
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    // DEC-151: the surface extensions the loader offers, so that the window's
    // surface can be made on this instance (the renderer shows its pictures)
    std::vector<const char*> iexts;
    bool surface_ext = false, platform_ext = false;
    {
        uint32_t m = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &m, nullptr);
        std::vector<VkExtensionProperties> all(m);
        vkEnumerateInstanceExtensionProperties(nullptr, &m, all.data());
        static const char* const platform[] = {"VK_KHR_win32_surface", "VK_KHR_xlib_surface", "VK_KHR_xcb_surface",
                                               "VK_KHR_wayland_surface", "VK_KHR_android_surface", "VK_EXT_metal_surface"};
        for (auto& e : all) {
            if (std::strcmp(e.extensionName, "VK_KHR_surface") == 0) { surface_ext = true; iexts.push_back("VK_KHR_surface"); }
            for (const char* p : platform)
                if (std::strcmp(e.extensionName, p) == 0) { platform_ext = true; iexts.push_back(p); }
        }
        if (!surface_ext) iexts.clear();
    }
    if (validation) {
        ici.pNext = &dm;
        ici.enabledLayerCount = 1;
        ici.ppEnabledLayerNames = &layer;
        iexts.push_back(ext);
    }
    ici.enabledExtensionCount = static_cast<uint32_t>(iexts.size());
    ici.ppEnabledExtensionNames = iexts.empty() ? nullptr : iexts.data();
    if (vkCreateInstance(&ici, nullptr, &instance_) != VK_SUCCESS) return set_err("vkCreateInstance failed");
    if (validation) {
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
        if (create) create(instance_, &dm, nullptr, &messenger_);
    }

    uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance_, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(instance_, &n, devs.data());
    int best = -1;
    // DEC-162: PS2_VK_RENDER_PASS=1 (tests): the Vulkan 1.1 path on any device
    const char* rpv = std::getenv("PS2_VK_RENDER_PASS");
    const bool force_legacy = rpv && rpv[0] == '1';
    for (auto d : devs) {
        VkPhysicalDeviceProperties pr;
        vkGetPhysicalDeviceProperties(d, &pr);
        if (pr.apiVersion < VK_API_VERSION_1_1) continue;
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        const bool v13 = pr.apiVersion >= VK_API_VERSION_1_3;
        if (v13) f.pNext = &f13;
        vkGetPhysicalDeviceFeatures2(d, &f);
        if (!f.features.fragmentStoresAndAtomics) continue;
        int score;
        bool cpu = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
        if (opt.prefer_software) score = cpu ? 3 : 1;
        else score = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : (cpu ? 1 : 2);
        if (score > best) {
            best = score;
            phys_ = d;
            name_ = pr.deviceName;
            legacy_ = !f13.dynamicRendering || force_legacy;
        }
    }
    if (!phys_) return set_err("no Vulkan 1.1 device with fragment stores");
    vkGetPhysicalDeviceMemoryProperties(phys_, &memprops_);
    if (const char* su = std::getenv("PS2_VK_STAGED_UPLOADS")) staged_uploads_ = std::strcmp(su, "1") == 0; // DEC-132 (test)
    {
        VkPhysicalDeviceProperties pr;
        vkGetPhysicalDeviceProperties(phys_, &pr);
        max_dim_ = std::min({pr.limits.maxImageDimension2D, pr.limits.maxFramebufferWidth, pr.limits.maxFramebufferHeight});
        max_viewport_ = std::min(pr.limits.maxViewportDimensions[0], pr.limits.maxViewportDimensions[1]);
        max_storage_ = pr.limits.maxStorageBufferRange; // lavapipe: 128 MiB
        // DEC-122: kind of device and its own memory, for the hardware profile
        kind_ = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU              ? 1
                : pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                : pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU   ? 3
                                                                          : 0;
        uint64_t local = 0;
        for (uint32_t h = 0; h < memprops_.memoryHeapCount; ++h)
            if (memprops_.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) local += memprops_.memoryHeaps[h].size;
        vram_mib_ = local >> 20;
        // DEC-135: ids, driver name and whether the free memory can be
        // asked (VK_EXT_memory_budget: physical-device query, not enabled)
        vendor_id_ = pr.vendorID;
        device_id_ = pr.deviceID;
        VkPhysicalDeviceDriverProperties dp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &dp;
        vkGetPhysicalDeviceProperties2(phys_, &p2);
        driver_.assign(dp.driverName, strnlen(dp.driverName, sizeof dp.driverName));
        uint32_t m = 0;
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &m, nullptr);
        std::vector<VkExtensionProperties> all(m);
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &m, all.data());
        for (auto& e : all) mem_budget_ |= std::strcmp(e.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0;
    }
    vkGetPhysicalDeviceQueueFamilyProperties(phys_, &n, nullptr);
    std::vector<VkQueueFamilyProperties> fam(n);
    vkGetPhysicalDeviceQueueFamilyProperties(phys_, &n, fam.data());
    family_ = UINT32_MAX;
    for (uint32_t i = 0; i < n; ++i)
        if (fam[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { family_ = i; break; }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = family_;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = VK_TRUE;
    bool v12 = false; // the device takes the Vulkan 1.2 structures
    VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if (!legacy_) f.pNext = &f13;
    f.features.fragmentStoresAndAtomics = VK_TRUE;
    // DEC-155: an array of decoded textures indexed per primitive (non-uniform
    // index, entries not yet written); PS2_LIGHT=0 leaves it off
    {
        VkPhysicalDeviceProperties pr{};
        vkGetPhysicalDeviceProperties(phys_, &pr);
        v12 = pr.apiVersion >= VK_API_VERSION_1_2;
        VkPhysicalDeviceVulkan12Features have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        if (v12) q.pNext = &have;
        vkGetPhysicalDeviceFeatures2(phys_, &q);
        const char* lv = std::getenv("PS2_LIGHT");
        dtex_ = have.shaderSampledImageArrayNonUniformIndexing && have.descriptorBindingPartiallyBound &&
                pr.limits.maxPerStageDescriptorSampledImages >= kLSlots + 16u && pr.limits.maxDescriptorSetSampledImages >= kLSlots + 16u &&
                !(lv && lv[0] == '0');
    }
    { // DEC-154: dual-source blending, where offered (PS2_HD_BLEND=0 leaves it off, 1: with every factor, ISSUE-150)
        VkPhysicalDeviceFeatures have{};
        vkGetPhysicalDeviceFeatures(phys_, &have);
        const char* hb = std::getenv("PS2_HD_BLEND");
        dual_src_ = have.dualSrcBlend == VK_TRUE && !(hb && hb[0] == '0');
        f.features.dualSrcBlend = dual_src_ ? VK_TRUE : VK_FALSE;
    }
    // ordered pixel interlock, if the device has it
    VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT il{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
    const char* il_ext = VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME;
    {
        // DEC-117: extensions that give ordered access to the pixels being
        // drawn (alternatives to the interlock on phone GPUs), in the journal
        // FR : extensions d'acces ordonne aux pixels (alternatives a l'interlock)
        uint32_t m = 0;
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &m, nullptr);
        std::vector<VkExtensionProperties> all(m);
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &m, all.data());
        static const char* const wanted[] = {"VK_EXT_fragment_shader_interlock", "VK_EXT_rasterization_order_attachment_access",
                                             "VK_ARM_rasterization_order_attachment_access", "VK_KHR_dynamic_rendering_local_read"};
        VkPhysicalDeviceProperties pr{};
        vkGetPhysicalDeviceProperties(phys_, &pr);
        std::fprintf(stderr, "ps2_gpu (Vulkan): api %u.%u.%u driver 0x%x extensions %u:", VK_API_VERSION_MAJOR(pr.apiVersion),
                     VK_API_VERSION_MINOR(pr.apiVersion), VK_API_VERSION_PATCH(pr.apiVersion), pr.driverVersion, m);
        for (const char* w : wanted) {
            bool has = false;
            for (auto& e : all) has |= std::strcmp(e.extensionName, w) == 0;
            std::fprintf(stderr, " %s=%d", w + 3, has ? 1 : 0);
        }
        std::fprintf(stderr, "\n");
    }
    if (!opt.no_interlock) {
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> exts(n);
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &n, exts.data());
        bool has = false;
        for (auto& e : exts) has |= std::strcmp(e.extensionName, il_ext) == 0;
        if (has) {
            VkPhysicalDeviceFeatures2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            q.pNext = &il;
            vkGetPhysicalDeviceFeatures2(phys_, &q);
            interlock_ = il.fragmentShaderPixelInterlock == VK_TRUE;
        }
    }
    il = VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
    il.fragmentShaderPixelInterlock = VK_TRUE;
    if (interlock_) {
        il.pNext = f.pNext;
        f.pNext = &il;
    }
    // DEC-151: timeline semaphores (core in Vulkan 1.2) and the swapchain
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    f12.timelineSemaphore = VK_TRUE;
    f12.shaderSampledImageArrayNonUniformIndexing = dtex_ ? VK_TRUE : VK_FALSE; // DEC-155
    f12.descriptorBindingPartiallyBound = dtex_ ? VK_TRUE : VK_FALSE;
    std::vector<const char*> dexts;
    VkPhysicalDeviceTimelineSemaphoreFeatures tsf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    bool timeline = v12;
    if (v12) {
        f12.pNext = f.pNext;
        f.pNext = &f12;
    } else { // DEC-162: the extension, where the driver has it (no picture slots otherwise)
        uint32_t m = 0;
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &m, nullptr);
        std::vector<VkExtensionProperties> all(m);
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &m, all.data());
        for (auto& e : all) timeline |= std::strcmp(e.extensionName, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME) == 0;
        if (timeline) {
            VkPhysicalDeviceFeatures2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            q.pNext = &tsf;
            vkGetPhysicalDeviceFeatures2(phys_, &q);
            timeline = tsf.timelineSemaphore == VK_TRUE;
        }
        if (timeline) {
            dexts.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
            tsf.pNext = f.pNext;
            f.pNext = &tsf;
        }
    }
    if (interlock_) dexts.push_back(il_ext);
    if (surface_ext && platform_ext) {
        uint32_t m = 0;
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &m, nullptr);
        std::vector<VkExtensionProperties> all(m);
        vkEnumerateDeviceExtensionProperties(phys_, nullptr, &m, all.data());
        for (auto& e : all)
            if (std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) { dexts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME); can_present_ = true; }
    }
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    dci.enabledExtensionCount = static_cast<uint32_t>(dexts.size());
    dci.ppEnabledExtensionNames = dexts.empty() ? nullptr : dexts.data();
    if (vkCreateDevice(phys_, &dci, nullptr, &dev_) != VK_SUCCESS) return set_err("vkCreateDevice failed");
    wait_semaphores_ = reinterpret_cast<PFN_vkWaitSemaphores>(vkGetDeviceProcAddr(dev_, v12 ? "vkWaitSemaphores" : "vkWaitSemaphoresKHR"));
    if (timeline && wait_semaphores_) {
        VkSemaphoreTypeCreateInfo st{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        st.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        sci.pNext = &st;
        if (vkCreateSemaphore(dev_, &sci, nullptr, &timeline_) != VK_SUCCESS) timeline_ = VK_NULL_HANDLE; // no slots then
    }
    vkGetDeviceQueue(dev_, family_, 0, &queue_);
    std::fprintf(stderr, "ps2_gpu (Vulkan): %s, picture slots %s\n", legacy_ ? "render passes (Vulkan 1.1 path)" : "dynamic rendering", timeline_ ? "on" : "off");
    if (legacy_ && !make_render_passes(0, P_ONE)) return set_err("render passes not available");
    begin_rendering_ = reinterpret_cast<PFN_vkCmdBeginRendering>(vkGetDeviceProcAddr(dev_, "vkCmdBeginRendering"));
    end_rendering_ = reinterpret_cast<PFN_vkCmdEndRendering>(vkGetDeviceProcAddr(dev_, "vkCmdEndRendering"));
    if (!legacy_ && (!begin_rendering_ || !end_rendering_)) return set_err("vkCmdBeginRendering not available");

    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cp.queueFamilyIndex = family_;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 1;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    bool ok = VKCHECK(vkCreateCommandPool(dev_, &cp, nullptr, &cpool_));
    ca.commandPool = cpool_;
    ok = ok && VKCHECK(vkAllocateCommandBuffers(dev_, &ca, &cmd_)) && VKCHECK(vkCreateFence(dev_, &fi, nullptr, &fence_));
    if (const char* nf = std::getenv("PS2_VK_FRAMES"); nf && *nf) nframes_ = static_cast<uint32_t>(std::clamp(std::atoi(nf), 1, static_cast<int>(kFrames)));
#ifdef __ANDROID__
    else nframes_ = 4;
#endif
    for (uint32_t i = 1; i < nframes_ && ok; ++i)
        ok = VKCHECK(vkAllocateCommandBuffers(dev_, &ca, &frames_[i].cmd)) && VKCHECK(vkCreateFence(dev_, &fi, nullptr, &frames_[i].fence));
    std::fprintf(stderr, "ps2_gpu (Vulkan): %u submission(s) in flight\n", nframes_);
    load_cache();
    // DEC-170: PS2_VK_ONE_PASS=1 / 0 imposes it (tests, comparisons)
    if (!interlock_) {
        const char* op = std::getenv("PS2_VK_ONE_PASS");
        one_wanted_ = op && *op ? op[0] == '1' : false;
    }
    ok = ok && make_pipeline();
    if (ok && one_wanted_) {
        make_one_pass();
        std::fprintf(stderr, "ps2_gpu (Vulkan): one pass per draw %s\n", one_pass() ? "on" : "unavailable");
    }
    if (const char* gt = std::getenv("PS2_VK_GPU_TIMES"); ok && gt && gt[0] == '1') {
        VkPhysicalDeviceProperties pr;
        vkGetPhysicalDeviceProperties(phys_, &pr);
        tq_period_ = pr.limits.timestampPeriod;
        VkQueryPoolCreateInfo tqi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        tqi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        tqi.queryCount = kTimes;
        if (!pr.limits.timestampComputeAndGraphics || !VKCHECK(vkCreateQueryPool(dev_, &tqi, nullptr, &tq_))) tq_ = VK_NULL_HANDLE;
        for (uint32_t i = 1; i < nframes_ && tq_; ++i)
            if (!VKCHECK(vkCreateQueryPool(dev_, &tqi, nullptr, &frames_[i].tq))) frames_[i].tq = VK_NULL_HANDLE;
        std::fprintf(stderr, "ps2_gpu (Vulkan): gpu times %s\n", tq_ ? "on" : "unavailable");
    }
    // DEC-126: only without the interlock; its absence is not an error (layers then)
    if (ok && !interlock_ && !make_tile_pipeline()) std::fprintf(stderr, "ps2_gpu (Vulkan): tile pass unavailable\n");
    ok = ok && (tmp_ = make_image(kTmpW, kTmpH)) != nullptr;
    // DEC-146: PS2_NATIVE_DRAW=0 keeps the layered draw for everything
    const char* nd = std::getenv("PS2_NATIVE_DRAW");
    if (ok && !(nd && nd[0] == '0') && !make_native_pipelines()) std::fprintf(stderr, "ps2_gpu (Vulkan): native drawing unavailable\n");
    if (ok && dual_src_ && !make_blend_pipelines()) std::fprintf(stderr, "ps2_gpu (Vulkan): blending of the larger image unavailable\n");
    if (ok && lset_ && !make_dtex_decode()) std::fprintf(stderr, "ps2_gpu (Vulkan): decoded textures unavailable\n"); // DEC-155
    if (ok && !make_to_vram()) std::fprintf(stderr, "ps2_gpu (Vulkan): buffers into local memory on the GPU unavailable\n"); // DEC-160
    if (ok && !make_pick()) std::fprintf(stderr, "ps2_gpu (Vulkan): larger images taken back by copies\n"); // DEC-173
    if (!ok) return set_err("Vulkan resource creation failed");
    if (!interlock_ && lset_ && pipeline_d_) { // DEC-171 (their textures: the decoded ones)
        const char* pv = std::getenv("PS2_VK_VARIANTS");
        variants_sync_ = pv && std::strcmp(pv, "sync") == 0;
#if defined(__ANDROID__)
        // DEC-207: 2.5 times faster in a fight at 1440p (Galaxy S24 Ultra);
        // only where the pictures were checked (Qualcomm), =1 elsewhere
        variants_on_ = variants_sync_ || (pv && pv[0] ? pv[0] != '0' : vendor_id_ == 0x5143u);
#else
        variants_on_ = variants_sync_ || (pv && pv[0] == '1');
#endif
        const char* ph = std::getenv("PS2_VK_HW"); // DEC-172
        if (variants_on_ && dual_src_ && pipeline_n_ && blend() && !(ph && ph[0] == '0')) {
            pipeline_zo_ = graphics_pipeline(gs_zconv_vert, sizeof gs_zconv_vert, gs_zconv_frag_depth, sizeof gs_zconv_frag_depth, layout_z_, false, false, 1);
            hw_on_ = pipeline_zo_ != VK_NULL_HANDLE;
        }
        std::fprintf(stderr, "ps2_gpu (Vulkan): the device's own depth and blending %s\n", hw_on_ ? "on" : "off");
        if (variants_on_ && !variants_sync_) vthread_ = std::thread([this] { variant_loop(); });
        if (variants_on_) std::fprintf(stderr, "ps2_gpu (Vulkan): a program per kind of primitive%s\n", variants_sync_ ? " (waited for)" : "");
    }
    return true;
}

VkDev::~VkDev() {
    if (vthread_.joinable()) { // DEC-171
        {
            std::lock_guard<std::mutex> g(vlock_);
            vstop_ = true;
        }
        vwake_.notify_one();
        vthread_.join();
        save_cache();
    }
    if (dev_) {
        present_stop();
        vkDeviceWaitIdle(dev_);
        if (tq_) {
            tq_print();
            vkDestroyQueryPool(dev_, tq_, nullptr);
        }
        for (Frame& f : frames_) { // DEC-163 (the current one's entry is empty)
            if (f.tq) vkDestroyQueryPool(dev_, f.tq, nullptr);
            if (f.fence) vkDestroyFence(dev_, f.fence, nullptr);
            for (auto& b : f.bufs) free_buffer(b);
            free_buffer(f.refresh);
            free_buffer(f.up_stage);
        }
        for (Slot& s : slots_) free_rgba(s.img, s.mem);
        if (timeline_) vkDestroySemaphore(dev_, timeline_, nullptr);
        free_image(tmp_);
        for (FrameBuf& q : fbufs_) vkDestroyFramebuffer(dev_, q.fb, nullptr); // DEC-162
        for (VkRenderPass q : rpass_)
            if (q) vkDestroyRenderPass(dev_, q, nullptr);
        if (pipeline_) vkDestroyPipeline(dev_, pipeline_, nullptr);
        if (pipeline_c_) vkDestroyPipeline(dev_, pipeline_c_, nullptr);
        for (LTex& t : ltex_) { // DEC-155
            if (t.view) vkDestroyImageView(dev_, t.view, nullptr);
            if (t.img) vkDestroyImage(dev_, t.img, nullptr);
            if (t.mem) vkFreeMemory(dev_, t.mem, nullptr);
        }
        if (pipeline_k_) vkDestroyPipeline(dev_, pipeline_k_, nullptr); // DEC-173
        if (layout_k_) vkDestroyPipelineLayout(dev_, layout_k_, nullptr);
        if (dpool_k_) vkDestroyDescriptorPool(dev_, dpool_k_, nullptr);
        if (dsl_k_) vkDestroyDescriptorSetLayout(dev_, dsl_k_, nullptr);
        if (pipeline_v_) vkDestroyPipeline(dev_, pipeline_v_, nullptr); // DEC-160
        if (layout_v_) vkDestroyPipelineLayout(dev_, layout_v_, nullptr);
        if (dpool_v_) vkDestroyDescriptorPool(dev_, dpool_v_, nullptr);
        if (dsl_v_) vkDestroyDescriptorSetLayout(dev_, dsl_v_, nullptr);
        if (pipeline_d_) vkDestroyPipeline(dev_, pipeline_d_, nullptr);
        if (layout_d_) vkDestroyPipelineLayout(dev_, layout_d_, nullptr);
        if (dpool_l_) vkDestroyDescriptorPool(dev_, dpool_l_, nullptr);
        for (VkDescriptorSetLayout q : {dsl_l_, dsl_d_})
            if (q) vkDestroyDescriptorSetLayout(dev_, q, nullptr);
        for (VkSampler q : lsmp_)
            if (q) vkDestroySampler(dev_, q, nullptr);
        for (VkPipeline q : {pipeline_n_, pipeline_zd_, pipeline_zb_})
            if (q) vkDestroyPipeline(dev_, q, nullptr);
        for (VkPipeline q : pipeline_b_)
            if (q) vkDestroyPipeline(dev_, q, nullptr);
        if (pipeline_zo_) vkDestroyPipeline(dev_, pipeline_zo_, nullptr); // DEC-172
        for (const auto& q : variants_) // DEC-171
            if (q.second) vkDestroyPipeline(dev_, q.second, nullptr);
        for (const auto& q : vdone_) vkDestroyPipeline(dev_, q.second, nullptr);
        for (VkPipeline q : pipeline_f_) // DEC-170
            if (q) vkDestroyPipeline(dev_, q, nullptr);
        if (layout_f_) vkDestroyPipelineLayout(dev_, layout_f_, nullptr);
        if (dpool_f_) vkDestroyDescriptorPool(dev_, dpool_f_, nullptr);
        if (dsl_f_) vkDestroyDescriptorSetLayout(dev_, dsl_f_, nullptr);
        if (pcache_) vkDestroyPipelineCache(dev_, pcache_, nullptr);
        if (layout_z_) vkDestroyPipelineLayout(dev_, layout_z_, nullptr);
        if (dpool_z_) vkDestroyDescriptorPool(dev_, dpool_z_, nullptr);
        if (dsl_z_) vkDestroyDescriptorSetLayout(dev_, dsl_z_, nullptr);
        if (sampler_) vkDestroySampler(dev_, sampler_, nullptr);
        if (layout_c_) vkDestroyPipelineLayout(dev_, layout_c_, nullptr);
        if (dpool_c_) vkDestroyDescriptorPool(dev_, dpool_c_, nullptr);
        if (dsl_c_) vkDestroyDescriptorSetLayout(dev_, dsl_c_, nullptr);
        if (layout_) vkDestroyPipelineLayout(dev_, layout_, nullptr);
        if (dpool_) vkDestroyDescriptorPool(dev_, dpool_, nullptr);
        if (dsl_) vkDestroyDescriptorSetLayout(dev_, dsl_, nullptr);
        for (auto& b : stages_) free_buffer(b);
        for (auto& b : bufs_) free_buffer(b);
        free_buffer(up_stage_);
        if (fence_) vkDestroyFence(dev_, fence_, nullptr);
        if (cpool_) vkDestroyCommandPool(dev_, cpool_, nullptr);
        vkDestroyDevice(dev_, nullptr);
    }
    if (messenger_) {
        auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy) destroy(instance_, messenger_, nullptr);
    }
    if (instance_) vkDestroyInstance(instance_, nullptr);
}

} // namespace

Dev* make_vulkan(const DevOptions& o, char* err, size_t err_size) {
    auto* d = new VkDev();
    if (!d->init(o, err, err_size)) { delete d; return nullptr; }
    d->save_cache();
    return d;
}

} // namespace ps2gpu
