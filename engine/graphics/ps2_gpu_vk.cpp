// FR : Rendu Vulkan 1.3.
// Vulkan 1.3 backend of the GPU renderer (ps2_gpu_dev.hpp). Storage images
// in the GENERAL layout, one command buffer recorded between begin() and
// submit(), a memory barrier between two operations, dynamic rendering
// without attachments.
#include "graphics/ps2_gpu_dev.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "gs_draw_frag.h"
#include "gs_draw_frag_il.h"
#include "gs_draw_tile.h"
#include "gs_draw_vert.h"

namespace ps2gpu {

namespace {

struct VImage final : Image {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    bool init = false; // layout GENERAL set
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

class VkDev final : public Dev {
public:
    ~VkDev() override;
    bool init(const DevOptions& o, char* err, size_t err_size);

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
    void draw(const Pass& p, const Group* groups, size_t n) override;
    bool tiles() const override { return pipeline_c_ != VK_NULL_HANDLE; } // DEC-126
    void draw_tiles(const Pass& p, uint32_t ntiles) override;
    bool submit() override;
    bool submit_async() override; // DEC-124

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
    void use(Image* im);  // first use: layout GENERAL
    void sync();          // the previous operation's writes before the next one
    void end_scaled();    // records the pending enlargements
    void wait_gpu();      // DEC-124: the work of submit_async() finished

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
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    // DEC-126: the tile pass (compute), its own layout, pool and sets
    VkDescriptorSetLayout dsl_c_ = VK_NULL_HANDLE;
    VkDescriptorPool dpool_c_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_c_;
    size_t sets_c_used_ = 0;
    VkPipelineLayout layout_c_ = VK_NULL_HANDLE;
    VkPipeline pipeline_c_ = VK_NULL_HANDLE;
    VkCommandPool cpool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    bool recording_ = false, dirty_ = false;
    bool in_flight_ = false; // DEC-124: submit_async() not waited for yet

    // enlargements recorded together: page k staged at (k % 32, k / 32) of tmp_
    Image* tmp_ = nullptr;
    Stage scaled_stage_ = ST_REFRESH;
    std::vector<VkBufferImageCopy> scaled_copies_;
    std::vector<std::pair<Image*, VkImageBlit>> scaled_blits_;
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
    if ((memprops_.memoryTypes[ai.memoryTypeIndex].propertyFlags & host) == host && !(device_local && staged_uploads_)) {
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
    ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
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
    }
    if (!ok) { free_image(im); return nullptr; }
    return im;
}

void VkDev::free_image(Image* im) {
    if (!im) return;
    wait_gpu();
    vkDeviceWaitIdle(dev_);
    if (V(im)->view) vkDestroyImageView(dev_, V(im)->view, nullptr);
    if (V(im)->img) vkDestroyImage(dev_, V(im)->img, nullptr);
    if (V(im)->mem) vkFreeMemory(dev_, V(im)->mem, nullptr);
    delete im;
}

uint32_t* VkDev::stage(Stage s, size_t words) {
    wait_gpu(); // the caller writes or reads it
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
    wait_gpu();
    Buffer& b = bufs_[which];
    if (b.size >= bytes) return true;
    VkDeviceSize size = std::max<VkDeviceSize>(bytes, b.size * 2);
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
    VkDeviceSize want = which == B_REP && size > kUpStageSmall ? kUpStage : kUpStageSmall;
    if (staged_uploads_) want = VkDeviceSize{64} << 10; // tests: uploads go in parts too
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
    wait_gpu();
    Buffer& d = bufs_[b];
    if (!bytes || offset + bytes > d.size) return;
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
}

void VkDev::begin() {
    wait_gpu(); // one command buffer, descriptor sets rewritten
    vkResetCommandBuffer(cmd_, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_, &bi);
    recording_ = true;
    dirty_ = false;
    sets_used_ = 0;
    sets_c_used_ = 0;
    record_copies(); // DEC-132: the uploads made before this work
}

void VkDev::use(Image* im) {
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
}

void VkDev::image_to_stage(Image* im, int x, int y, uint32_t w, uint32_t h, Stage s, size_t off, uint32_t row_len) {
    sync();
    use(im);
    VkBufferImageCopy c{};
    c.bufferOffset = VkDeviceSize{off} * 4u;
    c.bufferRowLength = row_len;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {x, y, 0};
    c.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cmd_, V(im)->img, VK_IMAGE_LAYOUT_GENERAL, stages_[s].buf, 1, &c);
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
}

void VkDev::copy_image(Image* src, Image* dst, int x, int y, uint32_t w, uint32_t h) {
    sync();
    use(src);
    use(dst);
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.srcOffset = c.dstOffset = {x, y, 0};
    c.extent = {w, h, 1};
    vkCmdCopyImage(cmd_, V(src)->img, VK_IMAGE_LAYOUT_GENERAL, V(dst)->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
}

void VkDev::draw(const Pass& p, const Group* groups, size_t n) {
    sync();
    Image* src = p.src ? p.src : p.zb;
    use(p.fb);
    use(p.zb);
    use(src);
    if (sets_used_ == sets_.size()) {
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool_;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &dsl_;
        if (!VKCHECK(vkAllocateDescriptorSets(dev_, &da, &set))) return;
        sets_.push_back(set);
    }
    VkDescriptorSet set = sets_[sets_used_++];
    // binding 5: the larger texture source (DEC-069); any storage image where
    // it is not read (GS-resolution pass). Binding 6: texture pack
    // replacements (DEC-073).
    VkDescriptorImageInfo ii[3] = {{VK_NULL_HANDLE, V(p.fb)->view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, V(p.zb)->view, VK_IMAGE_LAYOUT_GENERAL},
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
        w[i].descriptorType = img ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (img) w[i].pImageInfo = &ii[i == 5 ? 2 : i];
        else w[i].pBufferInfo = &bi[i == 6 ? 3 : i - 2];
    }
    vkUpdateDescriptorSets(dev_, 7, w, 0, nullptr);

    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd_, 0, 1, &bufs_[B_VERT].buf, &zero);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p.pc, &p.pc);
    VkViewport vp{0, 0, static_cast<float>(p.vw), static_cast<float>(p.vh), 0, 1};
    VkRect2D sc{{p.sc_x, p.sc_y}, {p.sc_w, p.sc_h}};
    for (size_t g = 0; g < n; ++g) {
        if (g) barrier(cmd_, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = sc;
        ri.layerCount = 1;
        begin_rendering_(cmd_, &ri);
        vkCmdSetViewport(cmd_, 0, 1, &vp);
        vkCmdSetScissor(cmd_, 0, 1, &sc);
        vkCmdDraw(cmd_, groups[g].count, 1, groups[g].first, 0);
        end_rendering_(cmd_);
    }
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
    constexpr uint32_t kSets = 8;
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
    const bool ok = VKCHECK(vkCreateComputePipelines(dev_, VK_NULL_HANDLE, 1, &cp, nullptr, &pipe));
    vkDestroyShaderModule(dev_, m, nullptr);
    if (ok) pipeline_c_ = pipe;
    return ok;
}

void VkDev::wait_gpu() {
    if (!in_flight_) return;
    in_flight_ = false;
    const auto t0 = std::chrono::steady_clock::now();
    VKCHECK(vkWaitForFences(dev_, 1, &fence_, VK_TRUE, UINT64_MAX));
    vkResetFences(dev_, 1, &fence_);
    // counted as time waiting for the GPU (DEC-115)
    submit_ns.fetch_add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()),
                        std::memory_order_relaxed);
}

bool VkDev::submit_async() {
    end_scaled();
    barrier(cmd_, kWork, kAccess, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    vkEndCommandBuffer(cmd_);
    recording_ = false;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    in_flight_ = VKCHECK(vkQueueSubmit(queue_, 1, &si, fence_));
    return in_flight_;
}

bool VkDev::submit() {
    end_scaled();
    barrier(cmd_, kWork, kAccess, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    vkEndCommandBuffer(cmd_);
    recording_ = false;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    bool ok = VKCHECK(vkQueueSubmit(queue_, 1, &si, fence_)) && VKCHECK(vkWaitForFences(dev_, 1, &fence_, VK_TRUE, UINT64_MAX));
    vkResetFences(dev_, 1, &fence_);
    return ok;
}

bool VkDev::make_pipeline() {
    VkDescriptorSetLayoutBinding b[7]{};
    for (uint32_t i = 0; i < 7; ++i) {
        b[i].binding = i;
        b[i].descriptorType = i < 2 || i == 5 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 7;
    dl.pBindings = b;
    if (!VKCHECK(vkCreateDescriptorSetLayout(dev_, &dl, nullptr, &dsl_))) return false;
    // sets: one per draw of a submission (two: GS resolution, internal resolution)
    constexpr uint32_t kSets = 8;
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * kSets}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * kSets}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = kSets;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = ps;
    if (!VKCHECK(vkCreateDescriptorPool(dev_, &dp, nullptr, &dpool_))) return false;
    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &dsl_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    if (!VKCHECK(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_))) return false;

    auto shader = [&](const uint32_t* code, size_t bytes) {
        VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        si.codeSize = bytes;
        si.pCode = code;
        VkShaderModule m = VK_NULL_HANDLE;
        VKCHECK(vkCreateShaderModule(dev_, &si, nullptr, &m));
        return m;
    };
    VkShaderModule vs = shader(gs_draw_vert, sizeof gs_draw_vert);
    VkShaderModule fs = interlock_ ? shader(gs_draw_frag_il, sizeof gs_draw_frag_il) : shader(gs_draw_frag, sizeof gs_draw_frag);
    if (!vs || !fs) return false;
    VkPipelineShaderStageCreateInfo st[2]{};
    st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = vs;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = fs;
    st[1].pName = "main";
    VkVertexInputBindingDescription vb{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription va[5] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, x)},
                                               {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, r)},
                                               {2, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, z)},
                                               {3, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, pid)},
                                               {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, s)}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vb;
    vi.vertexAttributeDescriptionCount = 5;
    vi.pVertexAttributeDescriptions = va;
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
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; // no attachment
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.pNext = &ri;
    gp.stageCount = 2;
    gp.pStages = st;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &ds;
    gp.layout = layout_;
    bool ok = VKCHECK(vkCreateGraphicsPipelines(dev_, VK_NULL_HANDLE, 1, &gp, nullptr, &pipeline_));
    vkDestroyShaderModule(dev_, vs, nullptr);
    vkDestroyShaderModule(dev_, fs, nullptr);
    return ok;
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
    if (validation) {
        ici.pNext = &dm;
        ici.enabledLayerCount = 1;
        ici.ppEnabledLayerNames = &layer;
        ici.enabledExtensionCount = 1;
        ici.ppEnabledExtensionNames = &ext;
    }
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
    for (auto d : devs) {
        VkPhysicalDeviceProperties pr;
        vkGetPhysicalDeviceProperties(d, &pr);
        if (pr.apiVersion < VK_API_VERSION_1_3) continue;
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f.pNext = &f13;
        vkGetPhysicalDeviceFeatures2(d, &f);
        if (!f13.dynamicRendering || !f.features.fragmentStoresAndAtomics) continue;
        int score;
        bool cpu = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
        if (opt.prefer_software) score = cpu ? 3 : 1;
        else score = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : (cpu ? 1 : 2);
        if (score > best) { best = score; phys_ = d; name_ = pr.deviceName; }
    }
    if (!phys_) return set_err("no Vulkan 1.3 device with dynamic rendering and fragment stores");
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
    VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f.pNext = &f13;
    f.features.fragmentStoresAndAtomics = VK_TRUE;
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
    if (interlock_) f13.pNext = &il;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    if (interlock_) {
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = &il_ext;
    }
    if (vkCreateDevice(phys_, &dci, nullptr, &dev_) != VK_SUCCESS) return set_err("vkCreateDevice failed");
    vkGetDeviceQueue(dev_, family_, 0, &queue_);
    begin_rendering_ = reinterpret_cast<PFN_vkCmdBeginRendering>(vkGetDeviceProcAddr(dev_, "vkCmdBeginRendering"));
    end_rendering_ = reinterpret_cast<PFN_vkCmdEndRendering>(vkGetDeviceProcAddr(dev_, "vkCmdEndRendering"));
    if (!begin_rendering_ || !end_rendering_) return set_err("vkCmdBeginRendering not available");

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
    ok = ok && make_pipeline();
    // DEC-126: only without the interlock; its absence is not an error (layers then)
    if (ok && !interlock_ && !make_tile_pipeline()) std::fprintf(stderr, "ps2_gpu (Vulkan): tile pass unavailable\n");
    ok = ok && (tmp_ = make_image(kTmpW, kTmpH)) != nullptr;
    if (!ok) return set_err("Vulkan resource creation failed");
    return true;
}

VkDev::~VkDev() {
    if (dev_) {
        vkDeviceWaitIdle(dev_);
        free_image(tmp_);
        if (pipeline_) vkDestroyPipeline(dev_, pipeline_, nullptr);
        if (pipeline_c_) vkDestroyPipeline(dev_, pipeline_c_, nullptr);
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
    return d;
}

} // namespace ps2gpu
