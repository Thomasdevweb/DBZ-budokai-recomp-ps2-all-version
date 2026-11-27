// See ps2_vk.h. Register field positions: GS User's Manual.
#include "graphics/ps2_vk.h"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cmath>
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

#include "gs_draw_frag.h"
#include "gs_draw_frag_il.h"
#include "gs_draw_vert.h"
#include "graphics/ps2_texpack.h"

namespace {

constexpr uint32_t kDim = 2048; // GS coordinate space and storage image size

// keep in sync with gs_draw.frag
constexpr uint32_t F_GOURAUD = 1, F_ZINTERP = 2, F_ABE = 4, F_PABE = 8, F_FBA = 16, F_COLCLAMP = 32, F_FB24 = 64,
                   F_Z24 = 128, F_ZMSK = 256, F_TEX = 512, F_FST = 1024, F_SPRITE_UV = 2048;
struct PrimRec {
    uint32_t flags, rgba, z, fbmsk, test, alpha, fix, sx, sy;
    uint32_t t0, t1;
    int32_t k;
    uint32_t c0, c1, texa;
    int32_t spx0, spx1, spu0, spu1, spy0, spy1, spv0, spv1;
    uint32_t clut; // CLUT version of this primitive (Ps2Vk::cluts)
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
};
static_assert(sizeof(PrimRec) == 116, "std430 layout of struct Prim");
constexpr uint32_t kHdTex = 0x80000000u;
struct Vertex {
    float x, y, r, g, b, a, z;
    uint32_t pid;
    float s, t, q, pad;
};
static_assert(sizeof(Vertex) == 48, "vertex layout");

// keep in sync with the push_constant blocks of the shaders
struct PushConstants {
    float ndc[2];      // 2 * scale / target image size
    uint32_t scale[2]; // image pixels per GS pixel
    uint32_t src[2];   // DEC-069: GS size of the larger texture source (0: none)
};

struct Rect {
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1; // inclusive
    bool empty() const { return x1 < x0 || y1 < y0; }
    bool overlaps(const Rect& o) const { return !(o.x0 > x1 || o.x1 < x0 || o.y0 > y1 || o.y1 < y0); }
    void add(const Rect& o) {
        if (empty()) { *this = o; return; }
        x0 = std::min(x0, o.x0); y0 = std::min(y0, o.y0); x1 = std::max(x1, o.x1); y1 = std::max(y1, o.y1);
    }
};

uint32_t field(uint64_t v, unsigned lo, unsigned n) { return static_cast<uint32_t>((v >> lo) & ((uint64_t{1} << n) - 1)); }

struct Buffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void* map = nullptr;
    VkDeviceSize size = 0;
};
struct Image {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

// Internal resolution (DEC-064): a frame or Z buffer drawn again sx x sy
// times larger. Local memory stays the reference: `mirror` holds, page by
// page (64 x 32 pixels, 2048 words), the local memory the image stands for.
// A page whose local memory no longer equals its mirror was written by
// something else (transfer, a draw without the larger image): it is enlarged
// again from local memory before use.
constexpr uint32_t kHdLines = 512;  // GS lines held (16 page rows)
constexpr size_t kHdMax = 8;        // images kept (least recently used dropped)
struct HdTarget {
    uint32_t bp = 0, bw = 0;  // FBP / ZBP (2048-word pages), FBW
    bool z = false;           // Z buffer (PSMZ32 page layout), else frame (PSMCT32)
    bool display = false;     // shown by the PCRTC: drawn at the larger size
    uint32_t shown_rows = 0;  // page rows read by the last picture (DEC-069: the larger texture source)
    uint32_t sx = 1, sy = 1;
    uint32_t w1 = 0, h1 = 0;  // size in GS pixels
    Image img;
    bool init = false;        // layout set
    std::vector<uint32_t> mirror;
    std::vector<uint8_t> valid;
    uint64_t used = 0;
    uint32_t cols() const { return bw; }
    uint32_t rows() const { return h1 / 32u; }
};

} // namespace

struct Ps2Vk {
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    // Vulkan 1.3 commands taken from the device, not linked: the program then
    // loads with an older Vulkan loader (libvulkan.so.1 < 1.3, older Linux
    // distributions); the device itself must still offer Vulkan 1.3.
    PFN_vkCmdBeginRendering begin_rendering = nullptr;
    PFN_vkCmdEndRendering end_rendering = nullptr;
    uint32_t family = 0;
    VkPhysicalDeviceMemoryProperties memprops{};
    std::string name;
    // ordered pixel interlock (VK_EXT_fragment_shader_interlock): all pending
    // primitives in one draw, ordered per pixel by the device (DEC-042)
    bool interlock = false;

    Image fb, zb;
    bool images_initialised = false;
    Buffer fb_stage, zb_stage, vbuf, pbuf, vram_buf, clut_buf;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkDescriptorPool dpool = VK_NULL_HANDLE;
    VkDescriptorSet dset = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkCommandPool cpool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    Ps2Gs* gs = nullptr;
    // pending work, all for one target (frame + Z buffer)
    std::vector<Vertex> verts;
    std::vector<PrimRec> prims;
    struct Group { uint32_t first, count; };
    std::vector<Group> groups;
    std::vector<Rect> group_boxes; // boxes of the current (last) group
    Rect area;                     // union of all boxes
    bool uses_z = false;
    bool uses_tex = false;
    uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    // CLUT buffer as each pending textured primitive saw it: a CLUT load
    // between primitives adds a version instead of drawing what is pending
    std::vector<uint16_t> cluts;  // 512 halfwords per version
    uint64_t clut_seen = 0;       // Ps2Gs::clut_loads of the last version
    // local memory pages (8 KiB) pending textured primitives may read: only
    // those are copied to vram_buf at the flush (DEC-042)
    uint8_t tex_page[PS2_GS_VRAM_BYTES / 8192u] = {};
    std::vector<uint32_t> tex_pages;

    Ps2RenderStats stats{};

    // internal resolution (DEC-064), used on the renderer's thread; the
    // wanted scale may be set from another thread
    std::atomic<int> want_scale{1};
    int scale = 1;
    std::vector<std::unique_ptr<HdTarget>> hd;
    uint64_t hd_tick = 0;
    VkDescriptorSet hd_set = VK_NULL_HANDLE;
    Image tmp;                 // GS-resolution scratch image of the enlargements
    Image hd_src;              // copy of a larger image read as a texture by the larger pass (DEC-069)
    uint32_t hd_src_w = 0, hd_src_h = 0;
    bool hd_src_init = false;
    bool tmp_init = false;
    Buffer refresh_stage, hd_read;
    uint32_t max_dim = 4096, max_viewport = 4096;
    Ps2VkHdStats hd_stats{};

    // texture packs (DEC-073), see ps2_vk_set_texpack
    Ps2TexPack* pack = nullptr;
    std::string export_dir;
    uint64_t gen = 0;                  // change counter of local memory pages
    std::vector<uint64_t> page_gen;    // last change of each 8 KiB page
    std::vector<uint8_t> page_rt;      // page last written by drawing (render target): not named
    std::vector<uint64_t> page_hash;   // hash of each page's words, valid while page_hashed == page_gen
    std::vector<uint64_t> page_hashed;
    std::unordered_map<uint64_t, uint64_t> raw_names; // TEX0/TEXA/CLUT + page words -> name (no decoding)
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
        uint32_t pictures = 0;
        int32_t rep = -1;      // index in reps, -1: original
        bool exported = false;
    };
    std::unordered_map<TexKey, TexEntry, TexKeyHash> tex_names;
    struct Rep { uint32_t off, w, h; };
    std::vector<Rep> reps;
    std::unordered_map<uint64_t, int32_t> rep_of;  // name -> index in reps (-1: unreadable)
    std::unordered_set<uint64_t> exported;
    // pictures each texture (by name) was used in, for the export: counted
    // by content, as menus send the same picture again every frame
    struct Seen { uint64_t last_picture = UINT64_MAX; uint32_t pictures = 0; };
    std::unordered_map<uint64_t, Seen> seen;
    std::vector<uint32_t> rep_data;                // RGBA8 texels of all replacements
    size_t rep_uploaded = 0;                       // words of rep_data already in rep_buf
    bool rep_full_reported = false;
    std::vector<uint8_t> decode_buf, zone_buf;
    // the texture in decode_buf: key (zone 0) and gen when decoded (valid
    // while none of its pages changed since)
    TexKey decoded{};
    uint64_t decoded_gen = 0;
    Buffer rep_buf;
    Ps2VkPackStats pack_stats{};
};

namespace {

void fail(Ps2Vk* vk, const char* what, VkResult r) {
    ++vk->stats.api_errors;
    std::fprintf(stderr, "ps2_vk: %s failed (VkResult %d)\n", what, static_cast<int>(r));
}
#define VKCHECK(vk, call) ([&] { VkResult r_ = (call); if (r_ != VK_SUCCESS) { fail(vk, #call, r_); return false; } return true; }())

VKAPI_ATTR VkBool32 VKAPI_CALL on_debug(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT,
                                        const VkDebugUtilsMessengerCallbackDataEXT* d, void* user) {
    if (sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        ++static_cast<Ps2Vk*>(user)->stats.validation_messages;
        std::fprintf(stderr, "ps2_vk validation: %s\n", d->pMessage);
    }
    return VK_FALSE;
}

uint32_t memory_type(const Ps2Vk* vk, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < vk->memprops.memoryTypeCount; ++i)
        if ((bits >> i & 1u) && (vk->memprops.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

// readback: the CPU reads the buffer after the GPU wrote it. Such buffers are
// taken in host-cached memory when the device has it: a host-visible,
// device-local, uncached type (resizable BAR) is read across the bus word by
// word (measured: 58 s of a 66 s run of SLPS-25174 on an RTX 5060, ISSUE-068).
bool make_buffer(Ps2Vk* vk, Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, bool readback = false) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = usage;
    if (!VKCHECK(vk, vkCreateBuffer(vk->dev, &bi, nullptr, &b.buf))) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(vk->dev, b.buf, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    ai.memoryTypeIndex = readback ? memory_type(vk, mr.memoryTypeBits, host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) : UINT32_MAX;
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = memory_type(vk, mr.memoryTypeBits, host);
    if (ai.memoryTypeIndex == UINT32_MAX) return false;
    if (!VKCHECK(vk, vkAllocateMemory(vk->dev, &ai, nullptr, &b.mem))) return false;
    if (!VKCHECK(vk, vkBindBufferMemory(vk->dev, b.buf, b.mem, 0))) return false;
    if (!VKCHECK(vk, vkMapMemory(vk->dev, b.mem, 0, size, 0, &b.map))) return false;
    b.size = size;
    return true;
}
void free_buffer(Ps2Vk* vk, Buffer& b) {
    if (b.buf) vkDestroyBuffer(vk->dev, b.buf, nullptr);
    if (b.mem) vkFreeMemory(vk->dev, b.mem, nullptr);
    b = Buffer{};
}

bool make_image(Ps2Vk* vk, Image& im, uint32_t w = kDim, uint32_t h = kDim) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R32_UINT;
    ii.extent = {w, h, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!VKCHECK(vk, vkCreateImage(vk->dev, &ii, nullptr, &im.img))) return false;
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(vk->dev, im.img, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = memory_type(vk, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = memory_type(vk, mr.memoryTypeBits, 0);
    if (!VKCHECK(vk, vkAllocateMemory(vk->dev, &ai, nullptr, &im.mem))) return false;
    if (!VKCHECK(vk, vkBindImageMemory(vk->dev, im.img, im.mem, 0))) return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im.img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R32_UINT;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return VKCHECK(vk, vkCreateImageView(vk->dev, &vi, nullptr, &im.view));
}
void free_image(Ps2Vk* vk, Image& im) {
    if (im.view) vkDestroyImageView(vk->dev, im.view, nullptr);
    if (im.img) vkDestroyImage(vk->dev, im.img, nullptr);
    if (im.mem) vkFreeMemory(vk->dev, im.mem, nullptr);
    im = Image{};
}

VkShaderModule shader(Ps2Vk* vk, const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize = bytes;
    si.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    VKCHECK(vk, vkCreateShaderModule(vk->dev, &si, nullptr, &m));
    return m;
}

bool make_pipeline(Ps2Vk* vk) {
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
    if (!VKCHECK(vk, vkCreateDescriptorSetLayout(vk->dev, &dl, nullptr, &vk->dsl))) return false;
    // two sets: GS-resolution images, and the internal-resolution ones (DEC-064)
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 6}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = 2;
    dp.poolSizeCount = 2;
    dp.pPoolSizes = ps;
    if (!VKCHECK(vk, vkCreateDescriptorPool(vk->dev, &dp, nullptr, &vk->dpool))) return false;
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    da.descriptorPool = vk->dpool;
    da.descriptorSetCount = 1;
    da.pSetLayouts = &vk->dsl;
    if (!VKCHECK(vk, vkAllocateDescriptorSets(vk->dev, &da, &vk->dset))) return false;
    if (!VKCHECK(vk, vkAllocateDescriptorSets(vk->dev, &da, &vk->hd_set))) return false;
    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &vk->dsl;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pcr;
    if (!VKCHECK(vk, vkCreatePipelineLayout(vk->dev, &pl, nullptr, &vk->layout))) return false;

    VkShaderModule vs = shader(vk, gs_draw_vert, sizeof gs_draw_vert);
    VkShaderModule fs = vk->interlock ? shader(vk, gs_draw_frag_il, sizeof gs_draw_frag_il) : shader(vk, gs_draw_frag, sizeof gs_draw_frag);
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
                                               {4, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, s)}};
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
    gp.layout = vk->layout;
    bool ok = VKCHECK(vk, vkCreateGraphicsPipelines(vk->dev, VK_NULL_HANDLE, 1, &gp, nullptr, &vk->pipeline));
    vkDestroyShaderModule(vk->dev, vs, nullptr);
    vkDestroyShaderModule(vk->dev, fs, nullptr);
    return ok;
}

// binding 5: the larger texture source (DEC-069); any storage image where
// it is not read (GS-resolution pass). Binding 6: texture pack replacements
// (DEC-073).
void write_set(Ps2Vk* vk, VkDescriptorSet set, VkImageView fbv, VkImageView zbv, VkImageView srcv = VK_NULL_HANDLE) {
    VkDescriptorImageInfo ii[3] = {{VK_NULL_HANDLE, fbv, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, zbv, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, srcv ? srcv : zbv, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi[4] = {{vk->pbuf.buf, 0, VK_WHOLE_SIZE}, {vk->vram_buf.buf, 0, VK_WHOLE_SIZE},
                                    {vk->clut_buf.buf, 0, VK_WHOLE_SIZE}, {vk->rep_buf.buf, 0, VK_WHOLE_SIZE}};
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
    vkUpdateDescriptorSets(vk->dev, 7, w, 0, nullptr);
}
void update_descriptors(Ps2Vk* vk) { write_set(vk, vk->dset, vk->fb.view, vk->zb.view); }

// grown: set when the buffer was replaced. A new VkBuffer may get the same handle
// value as the destroyed one (lavapipe reuses the freed memory), so callers must
// not compare handles to decide whether descriptors need rewriting (ISSUE-085).
bool ensure_buffer(Ps2Vk* vk, Buffer& b, VkDeviceSize need, VkBufferUsageFlags usage, bool* grown = nullptr) {
    if (b.size >= need) return true;
    VkDeviceSize size = std::max<VkDeviceSize>(need, b.size * 2);
    free_buffer(vk, b);
    if (grown) *grown = true;
    return make_buffer(vk, b, size, usage);
}

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da) {
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = sa;
    mb.dstAccessMask = da;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

void on_prim(void* user, const Ps2GsPrim* p);
int on_picture(void* user, const Ps2GsPicture* pic, uint8_t* rgba, size_t max_pixels, uint32_t* w, uint32_t* h);
void on_flush(void* user) { ps2_vk_flush(static_cast<Ps2Vk*>(user)); }
int on_writes(void* user, uint32_t lo, uint32_t hi);
int on_touches(void* user, uint32_t lo, uint32_t hi);
void on_changed(void* user, uint32_t lo, uint32_t hi);

void push_vertex(Ps2Vk* vk, float px, float py, const Ps2GsVertex& v, uint32_t pid, const float* stq) {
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
    o.pad = 0;
    vk->verts.push_back(o);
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
int on_writes(void* user, uint32_t lo, uint32_t hi) {
    auto* vk = static_cast<Ps2Vk*>(user);
    if (vk->prims.empty()) return 0;
    return overlaps(target_blocks(vk->fbp * 32u, vk->fbw, vk->area), {lo, hi}) ||
           (vk->uses_z && overlaps(target_blocks(vk->zbp * 32u, vk->fbw, vk->area), {lo, hi}));
}
// ... or read them as a texture: the pages copied to the GPU at the flush
// (DEC-059). A transfer that touches neither may write local memory with
// primitives still pending.
int on_touches(void* user, uint32_t lo, uint32_t hi) {
    auto* vk = static_cast<Ps2Vk*>(user);
    if (vk->prims.empty()) return 0;
    if (on_writes(user, lo, hi)) return 1;
    if (hi - lo >= kBlocks) return !vk->tex_pages.empty();
    for (uint32_t pg = lo / 32u; pg <= (hi - 1u) / 32u; ++pg)
        if (vk->tex_page[pg % kPages]) return 1;
    return 0;
}

// ---- texture packs (DEC-073) ----------------------------------------------
// A texture is named (decoded, hashed) once and its name kept for its
// TEX0 / TEXA / CLUT contents while none of the local memory pages it reads
// changes (transfer from the host or local copy: Ps2Gs.changed; drawing:
// the flush). Textures read from pages the renderer drew (render targets:
// effects, copies of the picture) change every frame and are never named.

void mark_pages(Ps2Vk* vk, uint32_t lo, uint32_t hi, int rt) {
    if (vk->page_gen.empty()) return;
    ++vk->gen;
    if (hi - lo >= kBlocks) { lo = 0; hi = kBlocks; }
    for (uint32_t pg = lo / 32u; pg <= (hi - 1u) / 32u; ++pg) {
        vk->page_gen[pg % kPages] = vk->gen;
        if (rt >= 0) vk->page_rt[pg % kPages] = static_cast<uint8_t>(rt);
    }
}

void on_changed(void* user, uint32_t lo, uint32_t hi) {
    auto* vk = static_cast<Ps2Vk*>(user);
    // from the host: a texture now (no longer a render target); local copy
    // (all memory announced): what it copies is unknown, flags kept
    mark_pages(vk, lo, hi, hi - lo >= kBlocks ? -1 : 0);
}

uint64_t fnv(const void* d, size_t n, uint64_t x = 14695981039346656037ull) {
    const auto* b = static_cast<const uint8_t*>(d);
    for (size_t i = 0; i < n; ++i) x = (x ^ b[i]) * 1099511628211ull;
    return x;
}

// replacement texels loaded into rep_data (once per name); -1: none
int32_t load_rep(Ps2Vk* vk, uint64_t name) {
    auto it = vk->rep_of.find(name);
    if (it != vk->rep_of.end()) return it->second;
    int32_t idx = -1;
    uint32_t w = 0, h = 0;
    uint8_t* px = ps2_texpack_load(vk->pack, name, &w, &h);
    constexpr size_t kMaxWords = size_t{64} << 20; // 256 MiB of replacements
    if (px && w <= 0xffffu && h <= 0xffffu) {
        size_t n = size_t{w} * h;
        if (vk->rep_data.size() + n <= kMaxWords) {
            uint32_t off = static_cast<uint32_t>(vk->rep_data.size());
            vk->rep_data.resize(vk->rep_data.size() + n);
            for (size_t i = 0; i < n; ++i)
                vk->rep_data[off + i] = uint32_t{px[i * 4]} | uint32_t{px[i * 4 + 1]} << 8 | uint32_t{px[i * 4 + 2]} << 16 |
                                        uint32_t{px[i * 4 + 3]} << 24;
            idx = static_cast<int32_t>(vk->reps.size());
            vk->reps.push_back({off, w, h});
            ++vk->pack_stats.loaded;
        } else if (!vk->rep_full_reported) {
            vk->rep_full_reported = true;
            std::fprintf(stderr, "texture pack: more than 256 MiB of replacements, the next textures stay the originals\n");
        }
    }
    std::free(px);
    vk->rep_of[name] = idx;
    return idx;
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
        int mode = static_cast<int>(field(p->clamp, a * 2, 2));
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
const uint8_t* decode_texture(Ps2Vk* vk, const Ps2GsPrim* p, Ps2Vk::TexKey key, uint32_t first, uint32_t last) {
    key.zone = 0;
    bool valid = vk->decoded_gen != 0 && vk->decoded == key;
    for (uint32_t pg = first; valid && pg <= last; ++pg) valid = vk->page_gen[pg % kPages] <= vk->decoded_gen;
    if (valid) return vk->decode_buf.data();
    uint32_t w = 1u << field(p->tex0, 26, 4), h = 1u << field(p->tex0, 30, 4);
    vk->decode_buf.resize(size_t{w} * h * 4);
    vk->decoded_gen = 0;
    if (!ps2_texpack_decode(vk->gs, p->tex0, p->texa, nullptr, vk->decode_buf.data())) return nullptr;
    vk->decoded = key;
    vk->decoded_gen = vk->gen;
    return vk->decode_buf.data();
}

// The texels a primitive reads (its zone, or the whole texture), and
// their size; nullptr if it cannot be decoded
const uint8_t* texture_texels(Ps2Vk* vk, const Ps2GsPrim* p, const Ps2Vk::TexKey& key, uint32_t first, uint32_t last,
                              uint32_t* w, uint32_t* h) {
    const uint8_t* px = decode_texture(vk, p, key, first, last);
    uint32_t tw = 1u << field(p->tex0, 26, 4);
    *w = tw;
    *h = 1u << field(p->tex0, 30, 4);
    if (!px || !key.zone) return px;
    uint32_t u0 = key.zone & 0xffffu, v0 = key.zone >> 16 & 0xffffu;
    *w = key.zone >> 32 & 0xffffu;
    *h = static_cast<uint32_t>(key.zone >> 48);
    vk->zone_buf.resize(size_t{*w} * *h * 4);
    for (uint32_t y = 0; y < *h; ++y)
        std::memcpy(vk->zone_buf.data() + size_t{y} * *w * 4, px + (size_t{v0 + y} * tw + u0) * 4, size_t{*w} * 4);
    return vk->zone_buf.data();
}

// Name of the texture of a primitive (pack and export), replacement index
// into reps or -1. first..last: the 8 KiB pages it reads (wrapped).
// zone: the area named (prim_zone), 0 for the whole texture.
int32_t texture_rep(Ps2Vk* vk, const Ps2GsPrim* p, uint32_t first, uint32_t last, uint64_t zone) {
    for (uint32_t pg = first; pg <= last; ++pg)
        if (vk->page_rt[pg % kPages]) { ++vk->pack_stats.render_targets; return -1; }
    uint32_t psm = field(p->tex0, 20, 6);
    bool pal = psm == PS2_PSMT8 || psm == PS2_PSMT4 || psm == PS2_PSMT8H || psm == PS2_PSMT4HL || psm == PS2_PSMT4HH;
    if (pal && vk->gs->clut_loads != vk->clut_hash_seen) {
        vk->clut_hash = fnv(vk->gs->clut, 512 * sizeof(uint16_t));
        vk->clut_hash_seen = vk->gs->clut_loads;
    }
    constexpr uint64_t kTex0 = ((uint64_t{1} << 34) - 1u) | uint64_t{15} << 51 | uint64_t{31} << 56;
    Ps2Vk::TexKey key{p->tex0 & kTex0, pal ? vk->clut_hash : 0,
                      static_cast<uint32_t>(field(p->texa, 0, 8) | field(p->texa, 15, 1) << 15 | field(p->texa, 32, 8) << 16),
                      zone};
    if (vk->tex_names.size() > 65536) vk->tex_names.clear();
    Ps2Vk::TexEntry& e = vk->tex_names[key];
    bool stale = e.stamp == 0;
    for (uint32_t pg = first; !stale && pg <= last; ++pg) stale = vk->page_gen[pg % kPages] > e.stamp;
    if (stale) {
        // the game often sends a texture again unchanged: the words of its
        // pages (hashed once per change of a page) find its name without
        // decoding it
        uint64_t raw = Ps2Vk::TexKeyHash{}(key) * 0x100000001b3ull ^ key.clut;
        for (uint32_t pg = first; pg <= last; ++pg) {
            uint32_t q = pg % kPages;
            if (vk->page_hashed[q] != vk->page_gen[q]) {
                const uint64_t* w64 = reinterpret_cast<const uint64_t*>(vk->gs->vram) + size_t{q} * 1024u;
                uint64_t h = 0x9e3779b97f4a7c15ull;
                for (uint32_t i = 0; i < 1024; ++i) { h ^= w64[i]; h *= 0xff51afd7ed558ccdull; h ^= h >> 32; }
                vk->page_hash[q] = h;
                vk->page_hashed[q] = vk->page_gen[q];
            }
            raw = (raw ^ vk->page_hash[q]) * 0xc4ceb9fe1a85ec53ull;
            raw ^= raw >> 29;
        }
        e = Ps2Vk::TexEntry{};
        e.stamp = ++vk->gen;
        auto rn = vk->raw_names.find(raw);
        if (rn != vk->raw_names.end()) {
            e.name = rn->second;
        } else {
            uint32_t w, h;
            const uint8_t* px = texture_texels(vk, p, key, first, last, &w, &h);
            if (!px) return -1;
            e.name = ps2_texpack_hash(px, w, h);
            if (vk->raw_names.size() > 262144) vk->raw_names.clear();
            vk->raw_names[raw] = e.name;
            ++vk->pack_stats.named;
        }
        ++vk->pack_stats.lookups;
        if (vk->pack && ps2_texpack_has(vk->pack, e.name)) e.rep = load_rep(vk, e.name);
        e.exported = vk->export_dir.empty() || vk->exported.count(e.name);
    }
    if (e.last_picture != vk->pictures) { e.last_picture = vk->pictures; ++e.pictures; }
    // export: a texture used in 3 pictures or more (a picture streamed into
    // a texture every frame, a film, is not written: heuristic, DEC-073).
    // Counted by name: a menu sends the same picture again every frame, so
    // its entry is made anew each time (DEC-078)
    if (!e.exported) {
        if (vk->seen.size() > 262144) vk->seen.clear();
        Ps2Vk::Seen& sn = vk->seen[e.name];
        if (sn.last_picture != vk->pictures) { sn.last_picture = vk->pictures; ++sn.pictures; }
    }
    if (!e.exported && vk->seen[e.name].pictures >= 3) {
        e.exported = true;
        vk->exported.insert(e.name);
        uint32_t w, h;
        const uint8_t* px = texture_texels(vk, p, key, first, last, &w, &h);
        if (px && ps2_texpack_export(vk->export_dir.c_str(), e.name, px, w, h)) ++vk->pack_stats.exported;
    }
    if (e.rep >= 0) ++vk->pack_stats.replaced_prims;
    return e.rep;
}

void on_prim(void* user, const Ps2GsPrim* p) {
    auto* vk = static_cast<Ps2Vk*>(user);
    uint32_t attr = p->attr;
    if (p->type == 0) { ++vk->stats.unsupported[PS2_RU_POINT]; return; }
    if (p->type == 1) { ++vk->stats.unsupported[PS2_RU_LINE]; return; }
    bool tme = (attr >> 4) & 1u, fst = (attr >> 8) & 1u;
    uint32_t tpsm = field(p->tex0, 20, 6), tw = field(p->tex0, 26, 4), th = field(p->tex0, 30, 4);
    if (tme && (!ps2_gs_psm_valid(tpsm) || tw > 10 || th > 10)) { ++vk->stats.unsupported[PS2_RU_TEXTURE]; return; }
    if (tme && field(p->tex1, 2, 3) > 0 && field(p->tex1, 6, 3) >= 2) ++vk->stats.unsupported[PS2_RU_MIPMAP];
    if (attr & (1u << 5)) ++vk->stats.unsupported[PS2_RU_FOG];
    if (attr & (1u << 7)) ++vk->stats.unsupported[PS2_RU_AA1];
    if (p->dthe & 1) ++vk->stats.unsupported[PS2_RU_DITHER];

    uint32_t fbp = field(p->frame, 0, 9), fbw = field(p->frame, 16, 6), fpsm = field(p->frame, 24, 6);
    if ((fpsm != PS2_PSMCT32 && fpsm != PS2_PSMCT24) || fbw == 0) { ++vk->stats.unsupported[PS2_RU_FRAME]; return; }
    bool zte = (p->test >> 16) & 1;
    uint32_t zbp = field(p->zbuf, 0, 9), zpsm = field(p->zbuf, 24, 4);
    if (zte && zpsm > 1) { ++vk->stats.unsupported[PS2_RU_ZBUF]; return; }

    // one target per flush: a new frame or Z buffer draws what is pending first
    if (!vk->prims.empty() &&
        (fbp != vk->fbp || fbw != vk->fbw || fpsm != vk->fpsm || (zte && vk->uses_z && (zbp != vk->zbp || zpsm != vk->zpsm))))
        ps2_vk_flush(vk);
    vk->fbp = fbp;
    vk->fbw = fbw;
    vk->fpsm = fpsm;
    // render to texture: a texture read from blocks that pending primitives
    // write must see their result, so those are drawn first
    BlockRange t{};
    if (tme) {
        t = texture_blocks(tpsm, field(p->tex0, 0, 14), field(p->tex0, 14, 6),
                           texel_max(field(p->clamp, 0, 2), tw, field(p->clamp, 4, 10), field(p->clamp, 14, 10)),
                           texel_max(field(p->clamp, 2, 2), th, field(p->clamp, 24, 10), field(p->clamp, 34, 10)));
    }
    if (tme && !vk->prims.empty()) {
        if (overlaps(t, target_blocks(vk->fbp * 32u, vk->fbw, vk->area)) ||
            (vk->uses_z && overlaps(t, target_blocks(vk->zbp * 32u, vk->fbw, vk->area))))
            ps2_vk_flush(vk);
    }
    if (zte) {
        vk->uses_z = true;
        vk->zbp = zbp;
        vk->zpsm = zpsm;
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
    if (box.empty()) return; // nothing can be covered

    PrimRec r{};
    const Ps2GsVertex& last = p->v[n - 1]; // flat colour / sprite attributes: last vertex (to confirm)
    bool gouraud = p->type == 3 && (attr & (1u << 3));
    bool zinterp = p->type == 3 && !(p->v[0].z == p->v[1].z && p->v[1].z == p->v[2].z);
    r.flags = (gouraud ? F_GOURAUD : 0) | (zinterp ? F_ZINTERP : 0) | ((attr & (1u << 6)) ? F_ABE : 0) |
              ((p->pabe & 1) ? F_PABE : 0) | ((p->fba & 1) ? F_FBA : 0) | ((p->colclamp & 1) ? F_COLCLAMP : 0) |
              (fpsm == PS2_PSMCT24 ? F_FB24 : 0) | (zpsm == 1 ? F_Z24 : 0) | (field(p->zbuf, 32, 1) ? F_ZMSK : 0);
    r.rgba = last.rgbaq_lo;
    r.z = last.z;
    r.fbmsk = field(p->frame, 32, 32);
    r.test = static_cast<uint32_t>(p->test);
    r.alpha = static_cast<uint32_t>(p->alpha);
    r.fix = field(p->alpha, 32, 8);
    r.sx = field(p->scissor, 0, 11) | field(p->scissor, 16, 11) << 16;
    r.sy = field(p->scissor, 32, 11) | field(p->scissor, 48, 11) << 16;
    if (tme) {
        // local memory pages the shader may read, uploaded at the flush
        uint32_t first = t.lo / 32u, last = (t.hi - 1u) / 32u;
        if (last - first >= kPages - 1u) { first = 0; last = kPages - 1u; }
        for (uint32_t pg = first; pg <= last; ++pg) {
            uint32_t q = pg % kPages;
            if (!vk->tex_page[q]) { vk->tex_page[q] = 1; vk->tex_pages.push_back(q); }
        }
        // texture pack (DEC-073); REGION_REPEAT keeps the original
        if (!vk->page_gen.empty() && field(p->clamp, 0, 2) != 3 && field(p->clamp, 2, 2) != 3) {
            uint64_t zone = prim_zone(p);
            int32_t ri = texture_rep(vk, p, first, last, zone);
            if (ri >= 0) {
                r.rep_off = vk->reps[static_cast<size_t>(ri)].off;
                r.rep_wh = vk->reps[static_cast<size_t>(ri)].w | vk->reps[static_cast<size_t>(ri)].h << 16;
                if (zone) {
                    r.rep_zo = static_cast<uint32_t>(zone);
                    r.rep_zs = static_cast<uint32_t>(zone >> 32);
                } else {
                    r.rep_zs = 1u << tw | 1u << th << 16;
                }
            }
        }
        if (vk->cluts.empty() || vk->gs->clut_loads != vk->clut_seen) {
            vk->cluts.insert(vk->cluts.end(), vk->gs->clut, vk->gs->clut + 512);
            vk->clut_seen = vk->gs->clut_loads;
        }
        r.clut = static_cast<uint32_t>(vk->cluts.size() / 512 - 1);
        vk->uses_tex = true;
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
    uint32_t pid = static_cast<uint32_t>(vk->prims.size());
    vk->prims.push_back(r);

    // ordering: a primitive overlapping the current group starts a new one
    // (with the interlock the device orders overlapping fragments itself)
    // The larger pass (DEC-064) samples at x / N: a primitive also covers
    // samples between floor(min) and its first GS pixel ceil(min), so the
    // ordering box starts at floor(min) when the scale is above 1 (DEC-072:
    // two primitives sharing an edge were drawn unordered there).
    Rect obox = box;
    if (vk->scale > 1) {
        obox.x0 = std::max({static_cast<int>(std::floor(minx)), sc.x0, 0});
        obox.y0 = std::max({static_cast<int>(std::floor(miny)), sc.y0, 0});
    }
    bool overlap = !vk->interlock && std::any_of(vk->group_boxes.begin(), vk->group_boxes.end(), [&](const Rect& b) { return b.overlaps(obox); });
    if (vk->groups.empty() || overlap) {
        vk->groups.push_back({static_cast<uint32_t>(vk->verts.size()), 0});
        vk->group_boxes.clear();
    }
    if (!vk->interlock) vk->group_boxes.push_back(obox);
    vk->area.add(box);
    uint32_t before = static_cast<uint32_t>(vk->verts.size());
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
        push_vertex(vk, x0, y0, a, pid, c0); push_vertex(vk, x1, y0, a, pid, c10); push_vertex(vk, x0, y1, a, pid, c01);
        push_vertex(vk, x1, y0, a, pid, c10); push_vertex(vk, x1, y1, a, pid, c1); push_vertex(vk, x0, y1, a, pid, c01);
    } else {
        for (uint32_t i = 0; i < 3; ++i) {
            float c[3];
            tex_coords(p->v[i], fst, c);
            push_vertex(vk, px[i], py[i], p->v[i], pid, c);
        }
    }
    vk->groups.back().count += static_cast<uint32_t>(vk->verts.size()) - before;
    ++vk->stats.prims_drawn;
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

void copy_rect(VkCommandBuffer cmd, const Buffer& b, const Image& im, const Rect& r, bool to_image) {
    VkBufferImageCopy c{};
    c.bufferRowLength = static_cast<uint32_t>(r.x1 - r.x0 + 1);
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {r.x0, r.y0, 0};
    c.imageExtent = {static_cast<uint32_t>(r.x1 - r.x0 + 1), static_cast<uint32_t>(r.y1 - r.y0 + 1), 1};
    if (to_image) vkCmdCopyBufferToImage(cmd, b.buf, im.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    else vkCmdCopyImageToBuffer(cmd, im.img, VK_IMAGE_LAYOUT_GENERAL, b.buf, 1, &c);
}

// ---- internal resolution (DEC-064) ----------------------------------------

uint32_t pow2_at_least(uint32_t v) { uint32_t p = 1; while (p < v) p <<= 1; return p; }

void image_barrier_init(VkCommandBuffer cmd, VkImage img) {
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ib.image = img;
    ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ib);
}

void drop_hd(Ps2Vk* vk) {
    if (!vk->hd.empty()) vkDeviceWaitIdle(vk->dev);
    for (auto& h : vk->hd) free_image(vk, h->img);
    vk->hd.clear();
}

// the scale asked for (any thread) takes effect here, on the renderer's thread
void apply_scale(Ps2Vk* vk) {
    int want = vk->want_scale.load(std::memory_order_relaxed);
    if (want == vk->scale) return;
    drop_hd(vk);
    vk->scale = want;
}

HdTarget* hd_find(Ps2Vk* vk, uint32_t bp, uint32_t bw, bool z) {
    for (auto& h : vk->hd)
        if (h->bp == bp && h->bw == bw && h->z == z) { h->used = ++vk->hd_tick; return h.get(); }
    return nullptr;
}

// the larger image of (bp, bw, z) at sx x sy, made (or remade) if needed
HdTarget* hd_get(Ps2Vk* vk, uint32_t bp, uint32_t bw, bool z, uint32_t sx, uint32_t sy) {
    HdTarget* h = hd_find(vk, bp, bw, z);
    if (h && h->sx == sx && h->sy == sy) return h;
    uint32_t w1 = bw * 64u;
    if (bw == 0 || w1 > kDim || w1 * sx > vk->max_dim || kHdLines * sy > vk->max_dim ||
        pow2_at_least(w1 * sx) > vk->max_viewport || pow2_at_least(kHdLines * sy) > vk->max_viewport)
        return nullptr;
    vkDeviceWaitIdle(vk->dev);
    if (h) {
        free_image(vk, h->img);
    } else {
        if (vk->hd.size() >= kHdMax) { // drop the least recently used
            auto old = std::min_element(vk->hd.begin(), vk->hd.end(), [](const auto& a, const auto& b) { return a->used < b->used; });
            free_image(vk, (*old)->img);
            vk->hd.erase(old);
        }
        vk->hd.push_back(std::make_unique<HdTarget>());
        h = vk->hd.back().get();
    }
    h->bp = bp;
    h->bw = bw;
    h->z = z;
    h->sx = sx;
    h->sy = sy;
    h->w1 = w1;
    h->h1 = kHdLines;
    h->init = false;
    h->mirror.assign(size_t{h->cols()} * h->rows() * 2048u, 0);
    h->valid.assign(size_t{h->cols()} * h->rows(), 0);
    h->used = ++vk->hd_tick;
    if (!make_image(vk, h->img, w1 * sx, kHdLines * sy)) {
        free_image(vk, h->img);
        vk->hd.pop_back();
        return nullptr;
    }
    return h;
}

const uint32_t* vram_page(const Ps2Vk* vk, const HdTarget& t, uint32_t col, uint32_t row) {
    return vk->gs->vram + size_t{(t.bp + row * t.bw + col) % kPages} * 2048u;
}

// Records the enlargement of the pages of t covering GS rectangle r whose
// local memory changed since t last matched it. slot: half of `tmp` used
// (frame and Z buffer refreshed in the same command buffer).
void record_refresh(Ps2Vk* vk, VkCommandBuffer cmd, HdTarget& t, const Rect& r, uint32_t slot, uint32_t& staged) {
    if (!t.init) { image_barrier_init(cmd, t.img.img); t.init = true; }
    if (!vk->tmp_init) { image_barrier_init(cmd, vk->tmp.img); vk->tmp_init = true; }
    std::vector<VkBufferImageCopy> copies;
    std::vector<VkImageBlit> blits;
    uint32_t c0 = static_cast<uint32_t>(r.x0) / 64u, c1 = static_cast<uint32_t>(r.x1) / 64u;
    uint32_t r0 = static_cast<uint32_t>(r.y0) / 32u, r1 = static_cast<uint32_t>(r.y1) / 32u;
    const uint32_t psm = t.z ? PS2_PSMZ32 : PS2_PSMCT32;
    for (uint32_t row = r0; row <= r1 && row < t.rows(); ++row)
        for (uint32_t col = c0; col <= c1 && col < t.cols(); ++col) {
            size_t i = size_t{row} * t.cols() + col;
            const uint32_t* src = vram_page(vk, t, col, row);
            uint32_t* mir = t.mirror.data() + i * 2048u;
            if (t.valid[i] && std::memcmp(mir, src, 8192u) == 0) continue;
            if (staged >= kPages) return; // cannot happen: at most cols x rows <= kPages pages per call
            Rect pr{static_cast<int>(col * 64u), static_cast<int>(row * 32u), static_cast<int>(col * 64u + 63u), static_cast<int>(row * 32u + 31u)};
            gather(vk->gs, psm, t.bp * 32u, t.bw, pr, static_cast<uint32_t*>(vk->refresh_stage.map) + size_t{staged} * 2048u);
            std::memcpy(mir, src, 8192u);
            t.valid[i] = 1;
            VkBufferImageCopy c{};
            c.bufferOffset = VkDeviceSize{staged} * 8192u;
            c.bufferRowLength = 64;
            c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            c.imageOffset = {pr.x0, pr.y0 + static_cast<int>(slot * kHdLines), 0};
            c.imageExtent = {64, 32, 1};
            copies.push_back(c);
            VkImageBlit b{};
            b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            b.srcOffsets[0] = {pr.x0, pr.y0 + static_cast<int>(slot * kHdLines), 0};
            b.srcOffsets[1] = {pr.x0 + 64, pr.y0 + 32 + static_cast<int>(slot * kHdLines), 1};
            b.dstOffsets[0] = {pr.x0 * static_cast<int>(t.sx), pr.y0 * static_cast<int>(t.sy), 0};
            b.dstOffsets[1] = {(pr.x0 + 64) * static_cast<int>(t.sx), (pr.y0 + 32) * static_cast<int>(t.sy), 1};
            blits.push_back(b);
            ++staged;
        }
    if (copies.empty()) return;
    vk->hd_stats.pages_refreshed += copies.size();
    // earlier uses of tmp / t (previous refresh, drawing) before these writes
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdCopyBufferToImage(cmd, vk->refresh_stage.buf, vk->tmp.img, VK_IMAGE_LAYOUT_GENERAL, static_cast<uint32_t>(copies.size()), copies.data());
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    vkCmdBlitImage(cmd, vk->tmp.img, VK_IMAGE_LAYOUT_GENERAL, t.img.img, VK_IMAGE_LAYOUT_GENERAL, static_cast<uint32_t>(blits.size()),
                   blits.data(), VK_FILTER_NEAREST);
}

// after drawing: t matches the local memory of the pages of r again
void mirror_pages(Ps2Vk* vk, HdTarget& t, const Rect& r) {
    for (uint32_t row = static_cast<uint32_t>(r.y0) / 32u; row <= static_cast<uint32_t>(r.y1) / 32u && row < t.rows(); ++row)
        for (uint32_t col = static_cast<uint32_t>(r.x0) / 64u; col <= static_cast<uint32_t>(r.x1) / 64u && col < t.cols(); ++col) {
            size_t i = size_t{row} * t.cols() + col;
            std::memcpy(t.mirror.data() + i * 2048u, vram_page(vk, t, col, row), 8192u);
            t.valid[i] = 1;
        }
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
HdTarget* pick_hd_source(Ps2Vk* vk, const HdTarget& hf, Rect& read, uint32_t& src_h) {
    HdTarget* src = nullptr;
    read = Rect{};
    src_h = 0;
    for (PrimRec& p : vk->prims) {
        if (!(p.flags & F_TEX)) continue;
        const uint32_t tbp = p.t0 & 0x3fffu, tbw = (p.t0 >> 14) & 63u, psm = (p.t0 >> 20) & 63u;
        const uint32_t tw = (p.t0 >> 26) & 15u, th = p.t1 & 15u;
        if ((psm != PS2_PSMCT32 && psm != PS2_PSMCT24) || (p.c0 & 3u) == 3u || ((p.c0 >> 2) & 3u) == 3u) continue;
        HdTarget* t = nullptr;
        uint32_t col = 0, row = 0;
        for (auto& h : vk->hd) {
            if (!h->display || h->z || h->bw != tbw || h->sx != hf.sx || h->sy != hf.sy) continue;
            uint32_t rel = (tbp + kBlocks - h->bp * 32u) % kBlocks;
            if (rel % 32u) continue;
            uint32_t pg = rel / 32u;
            if (pg >= h->cols() * h->shown_rows) continue;
            t = h.get();
            col = pg % h->cols();
            row = pg / h->cols();
            break;
        }
        if (!t || (src && t != src)) continue;
        Rect r{static_cast<int>(col * 64u), static_cast<int>(row * 32u), static_cast<int>(col * 64u + (1u << tw) - 1u),
               static_cast<int>(row * 32u + (1u << th) - 1u)};
        r.x1 = std::min(r.x1, static_cast<int>(t->w1) - 1);
        r.y1 = std::min(r.y1, static_cast<int>(t->shown_rows * 32u) - 1);
        if (r.empty()) continue;
        src = t;
        src_h = t->shown_rows * 32u;
        read.add(r);
        p.hd = kHdTex | (col * 64u) | (row * 32u) << 12;
    }
    return src;
}

bool submit_wait(Ps2Vk* vk, VkCommandBuffer cmd) {
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    bool ok = VKCHECK(vk, vkQueueSubmit(vk->queue, 1, &si, vk->fence)) &&
              VKCHECK(vk, vkWaitForFences(vk->dev, 1, &vk->fence, VK_TRUE, UINT64_MAX));
    vkResetFences(vk->dev, 1, &vk->fence);
    return ok;
}

int on_picture(void* user, const Ps2GsPicture* pic, uint8_t* rgba, size_t max_pixels, uint32_t* w, uint32_t* h) {
    auto* vk = static_cast<Ps2Vk*>(user);
    if (rgba) ++vk->pictures;
    apply_scale(vk);
    if (vk->scale <= 1 || (pic->psm != PS2_PSMCT32 && pic->psm != PS2_PSMCT24) || !pic->w || !pic->h) return 0;
    const uint32_t n = static_cast<uint32_t>(vk->scale), sx = n, sy = pic->halve ? 2u * n : n;
    const uint32_t rows = pic->halve ? (pic->h + 1u) / 2u : pic->h; // buffer lines shown
    if (pic->dbx + pic->w > pic->fbw * 64u || pic->dby + rows > kHdLines) return 0;
    HdTarget* t = hd_get(vk, pic->fbp, pic->fbw, false, sx, sy);
    if (!t) return 0;
    t->display = true;
    t->shown_rows = std::min(t->rows(), (pic->dby + rows + 31u) / 32u);
    const uint32_t ow = pic->w * n, oh = pic->h * n;
    *w = ow;
    *h = oh;
    if (!rgba) return 1;
    if (size_t{ow} * oh > max_pixels) return 0;
    const uint32_t iw = pic->w * sx, ih = rows * sy; // region of the larger image read
    VkDeviceSize need = VkDeviceSize{iw} * ih * 4u;
    if (vk->hd_read.size < need) {
        free_buffer(vk, vk->hd_read);
        if (!make_buffer(vk, vk->hd_read, need, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)) return 0;
    }
    VkCommandBuffer cmd = vk->cmd;
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    uint32_t staged = 0;
    Rect r{static_cast<int>(pic->dbx), static_cast<int>(pic->dby), static_cast<int>(pic->dbx + pic->w - 1u), static_cast<int>(pic->dby + rows - 1u)};
    uint64_t before = vk->hd_stats.pages_refreshed;
    record_refresh(vk, cmd, *t, r, 0, staged);
    vk->hd_stats.pages_at_picture += vk->hd_stats.pages_refreshed - before;
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy c{};
    c.bufferRowLength = iw;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {static_cast<int>(pic->dbx * sx), static_cast<int>(pic->dby * sy), 0};
    c.imageExtent = {iw, ih, 1};
    vkCmdCopyImageToBuffer(cmd, t->img.img, VK_IMAGE_LAYOUT_GENERAL, vk->hd_read.buf, 1, &c);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    vkEndCommandBuffer(cmd);
    if (!submit_wait(vk, cmd)) return 0;
    ++vk->hd_stats.pictures;
    // same placement as ps2_gs_display_field, n output lines per picture line:
    // halve mode shows buffer line (y - low) / 2 on picture line y, so output
    // line Y shows image line Y - low * n (the top lines repeat line 0)
    const uint32_t* src = static_cast<const uint32_t*>(vk->hd_read.map);
    const uint32_t shift = pic->halve ? pic->low * n : 0u;
    for (uint32_t y = 0; y < oh; ++y) {
        uint32_t line = y < shift ? 0u : y - shift;
        if (line >= ih) line = ih - 1u;
        const uint32_t* s = src + size_t{line} * iw;
        uint8_t* o = rgba + size_t{y} * ow * 4u;
        // R G B A bytes in memory order: the stored word with A = 255, a
        // word at a time (little-endian hosts; byte by byte otherwise)
        if constexpr (std::endian::native == std::endian::little) {
            for (uint32_t x = 0; x < ow; ++x) {
                uint32_t p = s[x] | 0xff000000u;
                std::memcpy(o + 4u * x, &p, 4);
            }
        } else {
            for (uint32_t x = 0; x < ow; ++x) {
                uint32_t p = s[x];
                o[4 * x] = static_cast<uint8_t>(p);
                o[4 * x + 1] = static_cast<uint8_t>(p >> 8);
                o[4 * x + 2] = static_cast<uint8_t>(p >> 16);
                o[4 * x + 3] = 255;
            }
        }
    }
    return 1;
}

void reset_pending(Ps2Vk* vk) {
    for (uint32_t q : vk->tex_pages) vk->tex_page[q] = 0;
    vk->tex_pages.clear();
    vk->cluts.clear();
    vk->verts.clear();
    vk->prims.clear();
    vk->groups.clear();
    vk->group_boxes.clear();
    vk->area = Rect{};
    vk->uses_z = false;
    vk->uses_tex = false;
}

} // namespace

extern "C" {

Ps2Vk* ps2_vk_create(const Ps2VkOptions* opt, char* err, size_t err_size) {
    auto set_err = [&](const char* m) { if (err && err_size) std::snprintf(err, err_size, "%s", m); };
    auto* vk = new Ps2Vk();
    bool validation = false;
    if (opt && opt->validation) {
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
    dm.pUserData = vk;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    if (validation) {
        ici.pNext = &dm;
        ici.enabledLayerCount = 1;
        ici.ppEnabledLayerNames = &layer;
        ici.enabledExtensionCount = 1;
        ici.ppEnabledExtensionNames = &ext;
    }
    if (vkCreateInstance(&ici, nullptr, &vk->instance) != VK_SUCCESS) { set_err("vkCreateInstance failed"); delete vk; return nullptr; }
    if (validation) {
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(vk->instance, "vkCreateDebugUtilsMessengerEXT"));
        if (create) create(vk->instance, &dm, nullptr, &vk->messenger);
    }

    uint32_t n = 0;
    vkEnumeratePhysicalDevices(vk->instance, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(vk->instance, &n, devs.data());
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
        if (opt && opt->prefer_software) score = cpu ? 3 : 1;
        else score = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : (cpu ? 1 : 2);
        if (score > best) { best = score; vk->phys = d; vk->name = pr.deviceName; }
    }
    if (!vk->phys) { set_err("no Vulkan 1.3 device with dynamic rendering and fragment stores"); ps2_vk_destroy(vk); return nullptr; }
    vkGetPhysicalDeviceMemoryProperties(vk->phys, &vk->memprops);
    {
        VkPhysicalDeviceProperties pr;
        vkGetPhysicalDeviceProperties(vk->phys, &pr);
        vk->max_dim = std::min({pr.limits.maxImageDimension2D, pr.limits.maxFramebufferWidth, pr.limits.maxFramebufferHeight});
        vk->max_viewport = std::min(pr.limits.maxViewportDimensions[0], pr.limits.maxViewportDimensions[1]);
    }
    vkGetPhysicalDeviceQueueFamilyProperties(vk->phys, &n, nullptr);
    std::vector<VkQueueFamilyProperties> fam(n);
    vkGetPhysicalDeviceQueueFamilyProperties(vk->phys, &n, fam.data());
    vk->family = UINT32_MAX;
    for (uint32_t i = 0; i < n; ++i)
        if (fam[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { vk->family = i; break; }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = vk->family;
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
    if (!(opt && opt->no_interlock)) {
        vkEnumerateDeviceExtensionProperties(vk->phys, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> exts(n);
        vkEnumerateDeviceExtensionProperties(vk->phys, nullptr, &n, exts.data());
        bool has = false;
        for (auto& e : exts) has |= std::strcmp(e.extensionName, il_ext) == 0;
        if (has) {
            VkPhysicalDeviceFeatures2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            q.pNext = &il;
            vkGetPhysicalDeviceFeatures2(vk->phys, &q);
            vk->interlock = il.fragmentShaderPixelInterlock == VK_TRUE;
        }
    }
    il = VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT};
    il.fragmentShaderPixelInterlock = VK_TRUE;
    if (vk->interlock) f13.pNext = &il;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    if (vk->interlock) {
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = &il_ext;
    }
    if (vkCreateDevice(vk->phys, &dci, nullptr, &vk->dev) != VK_SUCCESS) { set_err("vkCreateDevice failed"); ps2_vk_destroy(vk); return nullptr; }
    vkGetDeviceQueue(vk->dev, vk->family, 0, &vk->queue);
    vk->begin_rendering = reinterpret_cast<PFN_vkCmdBeginRendering>(vkGetDeviceProcAddr(vk->dev, "vkCmdBeginRendering"));
    vk->end_rendering = reinterpret_cast<PFN_vkCmdEndRendering>(vkGetDeviceProcAddr(vk->dev, "vkCmdEndRendering"));
    if (!vk->begin_rendering || !vk->end_rendering) { set_err("vkCmdBeginRendering not available"); ps2_vk_destroy(vk); return nullptr; }

    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cp.queueFamilyIndex = vk->family;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 1;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    bool ok = VKCHECK(vk, vkCreateCommandPool(vk->dev, &cp, nullptr, &vk->cpool));
    ca.commandPool = vk->cpool;
    ok = ok && VKCHECK(vk, vkAllocateCommandBuffers(vk->dev, &ca, &vk->cmd)) && VKCHECK(vk, vkCreateFence(vk->dev, &fi, nullptr, &vk->fence));
    ok = ok && make_image(vk, vk->fb) && make_image(vk, vk->zb);
    const VkDeviceSize stage = VkDeviceSize{kDim} * kDim * 4;
    ok = ok && make_buffer(vk, vk->fb_stage, stage, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true) &&
         make_buffer(vk, vk->zb_stage, stage, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true) &&
         make_buffer(vk, vk->vbuf, 64 * 1024, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) &&
         make_buffer(vk, vk->pbuf, 64 * 1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
         make_buffer(vk, vk->vram_buf, PS2_GS_VRAM_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
         make_buffer(vk, vk->clut_buf, sizeof(uint16_t) * 512, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
         make_buffer(vk, vk->rep_buf, 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    ok = ok && make_pipeline(vk);
    ok = ok && make_image(vk, vk->tmp, kDim, 2 * kHdLines) &&
         make_buffer(vk, vk->refresh_stage, VkDeviceSize{kPages} * 8192u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    if (!ok) { set_err("Vulkan resource creation failed"); ps2_vk_destroy(vk); return nullptr; }
    update_descriptors(vk);
    return vk;
}

void ps2_vk_destroy(Ps2Vk* vk) {
    if (!vk) return;
    if (vk->dev) {
        vkDeviceWaitIdle(vk->dev);
        if (vk->pipeline) vkDestroyPipeline(vk->dev, vk->pipeline, nullptr);
        if (vk->layout) vkDestroyPipelineLayout(vk->dev, vk->layout, nullptr);
        if (vk->dpool) vkDestroyDescriptorPool(vk->dev, vk->dpool, nullptr);
        if (vk->dsl) vkDestroyDescriptorSetLayout(vk->dev, vk->dsl, nullptr);
        free_buffer(vk, vk->fb_stage);
        free_buffer(vk, vk->zb_stage);
        free_buffer(vk, vk->vbuf);
        free_buffer(vk, vk->pbuf);
        free_buffer(vk, vk->vram_buf);
        free_buffer(vk, vk->clut_buf);
        free_buffer(vk, vk->rep_buf);
        free_image(vk, vk->fb);
        free_image(vk, vk->zb);
        free_image(vk, vk->tmp);
        free_image(vk, vk->hd_src);
        for (auto& h : vk->hd) free_image(vk, h->img);
        free_buffer(vk, vk->refresh_stage);
        free_buffer(vk, vk->hd_read);
        if (vk->fence) vkDestroyFence(vk->dev, vk->fence, nullptr);
        if (vk->cpool) vkDestroyCommandPool(vk->dev, vk->cpool, nullptr);
        vkDestroyDevice(vk->dev, nullptr);
    }
    if (vk->messenger) {
        auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(vk->instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy) destroy(vk->instance, vk->messenger, nullptr);
    }
    if (vk->instance) vkDestroyInstance(vk->instance, nullptr);
    delete vk;
}

void ps2_vk_attach(Ps2Vk* vk, Ps2Gs* gs) {
    vk->gs = gs;
    gs->prim = on_prim;
    gs->flush = on_flush;
    gs->writes = on_writes;
    gs->touches = on_touches;
    gs->picture = on_picture;
    gs->changed = on_changed;
    gs->user = vk;
}

void ps2_vk_flush(Ps2Vk* vk) {
    if (vk->prims.empty() || !vk->gs) { reset_pending(vk); return; }
    ++vk->stats.flushes;
    const Rect r = vk->area;
    const uint32_t fbp = vk->fbp * 32u, zbp = vk->zbp * 32u; // FBP/ZBP count 2048-word pages = 32 blocks
    gather(vk->gs, PS2_PSMCT32, fbp, vk->fbw, r, static_cast<uint32_t*>(vk->fb_stage.map));
    if (vk->uses_z) gather(vk->gs, PS2_PSMZ32, zbp, vk->fbw, r, static_cast<uint32_t*>(vk->zb_stage.map)); // Z width = FBW (to confirm)

    bool ok = ensure_buffer(vk, vk->vbuf, vk->verts.size() * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    bool grown = false;
    ok = ok && ensure_buffer(vk, vk->pbuf, vk->prims.size() * sizeof(PrimRec), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &grown);
    if (!ok) { reset_pending(vk); return; }
    ok = ok && ensure_buffer(vk, vk->clut_buf, std::max<size_t>(vk->cluts.size(), 512) * sizeof(uint16_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &grown);
    if (!ok) { reset_pending(vk); return; }
    if (vk->rep_uploaded < vk->rep_data.size()) { // replacements loaded since the last flush (DEC-073)
        bool rep_grown = false;
        if (!ensure_buffer(vk, vk->rep_buf, vk->rep_data.size() * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &rep_grown)) {
            reset_pending(vk);
            return;
        }
        if (rep_grown) { grown = true; vk->rep_uploaded = 0; }
        std::memcpy(static_cast<uint32_t*>(vk->rep_buf.map) + vk->rep_uploaded, vk->rep_data.data() + vk->rep_uploaded,
                    (vk->rep_data.size() - vk->rep_uploaded) * 4);
        vk->rep_uploaded = vk->rep_data.size();
    }
    if (grown) update_descriptors(vk);
    // internal resolution: drawn a second time into the larger images of a
    // shown frame buffer and its Z buffer, when the area fits in them
    apply_scale(vk);
    HdTarget *hf = nullptr, *hz = nullptr;
    if (vk->scale > 1) {
        hf = hd_find(vk, vk->fbp, vk->fbw, false);
        if (hf && !hf->display) hf = nullptr;
        bool fits = hf && r.x1 < static_cast<int>(hf->w1) && r.y1 < static_cast<int>(hf->h1);
        if (fits && vk->uses_z) {
            hz = hd_get(vk, vk->zbp, vk->fbw, true, hf->sx, hf->sy);
            fits = hz != nullptr;
        }
        if (hf && !fits) { ++vk->hd_stats.hd_skipped; hf = hz = nullptr; }
        if (!hd_find(vk, vk->fbp, vk->fbw, false) || !hd_find(vk, vk->fbp, vk->fbw, false)->display) {
            ++vk->hd_stats.lo_flushes;
            vk->hd_stats.lo_prims += vk->prims.size();
        }
        if (hf && vk->uses_tex) {
            bool shown = false;
            for (uint32_t q : vk->tex_pages)
                for (auto& t : vk->hd)
                    if (t->display && !t->z && (q + kPages - t->bp) % kPages < t->cols() * t->shown_rows) shown = true;
            vk->hd_stats.hd_tex_shown += shown;
        }
    }
    HdTarget* hs = nullptr; // larger texture source (DEC-069)
    Rect hs_read;
    uint32_t hs_h = 0;
    if (hf && vk->uses_tex) {
        hs = pick_hd_source(vk, *hf, hs_read, hs_h);
        const uint32_t need_w = hs ? hs->w1 * hs->sx : 0, need_h = hs ? hs->h1 * hs->sy : 0;
        if (hs && (vk->hd_src_w < need_w || vk->hd_src_h < need_h)) {
            vkDeviceWaitIdle(vk->dev);
            free_image(vk, vk->hd_src);
            vk->hd_src_w = vk->hd_src_h = 0;
            vk->hd_src_init = false;
            if (make_image(vk, vk->hd_src, need_w, need_h)) { vk->hd_src_w = need_w; vk->hd_src_h = need_h; }
            else free_image(vk, vk->hd_src);
        }
        if (hs && !vk->hd_src.img) { // no copy possible: GS-resolution textures
            for (PrimRec& p : vk->prims) p.hd = 0;
            hs = nullptr;
        }
        if (hs) ++vk->hd_stats.hd_tex_flushes;
    }
    if (hf) {
        ++vk->hd_stats.hd_flushes;
        write_set(vk, vk->hd_set, hf->img.view, hz ? hz->img.view : vk->zb.view, hs ? vk->hd_src.view : VK_NULL_HANDLE);
    }
    std::memcpy(vk->vbuf.map, vk->verts.data(), vk->verts.size() * sizeof(Vertex));
    std::memcpy(vk->pbuf.map, vk->prims.data(), vk->prims.size() * sizeof(PrimRec));
    if (vk->uses_tex) { // textures read local memory as it is before this flush's primitives
        for (uint32_t q : vk->tex_pages)
            std::memcpy(static_cast<uint8_t*>(vk->vram_buf.map) + q * 8192u, reinterpret_cast<const uint8_t*>(vk->gs->vram) + q * 8192u, 8192u);
        std::memcpy(vk->clut_buf.map, vk->cluts.data(), vk->cluts.size() * sizeof(uint16_t));
    }

    VkCommandBuffer cmd = vk->cmd;
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    if (!vk->images_initialised) {
        VkImageMemoryBarrier ib[2]{};
        for (int i = 0; i < 2; ++i) {
            ib[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            ib[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            ib[i].newLayout = VK_IMAGE_LAYOUT_GENERAL;
            ib[i].srcQueueFamilyIndex = ib[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ib[i].image = i ? vk->zb.img : vk->fb.img;
            ib[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            ib[i].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        }
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, ib);
        vk->images_initialised = true;
    }
    if (hf) {
        uint32_t staged = 0;
        if (hs) {
            // the source as local memory has it now, then its copy
            record_refresh(vk, cmd, *hs, hs_read, 0, staged);
            if (!vk->hd_src_init) { image_barrier_init(cmd, vk->hd_src.img); vk->hd_src_init = true; }
            barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
            VkImageCopy c{};
            c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            c.srcOffset = c.dstOffset = {hs_read.x0 * static_cast<int>(hs->sx), hs_read.y0 * static_cast<int>(hs->sy), 0};
            c.extent = {static_cast<uint32_t>(hs_read.x1 - hs_read.x0 + 1) * hs->sx, static_cast<uint32_t>(hs_read.y1 - hs_read.y0 + 1) * hs->sy, 1};
            vkCmdCopyImage(cmd, hs->img.img, VK_IMAGE_LAYOUT_GENERAL, vk->hd_src.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
        }
        record_refresh(vk, cmd, *hf, r, 0, staged);
        if (hz) record_refresh(vk, cmd, *hz, r, 1, staged);
    }
    copy_rect(cmd, vk->fb_stage, vk->fb, r, true);
    if (vk->uses_z) copy_rect(cmd, vk->zb_stage, vk->zb, r, true);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->pipeline);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vk->vbuf.buf, &zero);
    // vertices are in GS pixels + 0.5; the viewport is a power of two in
    // pixels of the target image, so in_pos * ndc - 1 then the viewport
    // transform give in_pos * scale exactly
    auto draw_pass = [&](VkDescriptorSet set, uint32_t sx, uint32_t sy, uint32_t img_w, uint32_t img_h, const HdTarget* src) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->layout, 0, 1, &set, 0, nullptr);
        uint32_t vw = pow2_at_least(img_w), vh = pow2_at_least(img_h);
        PushConstants pc{{2.0f * static_cast<float>(sx) / static_cast<float>(vw), 2.0f * static_cast<float>(sy) / static_cast<float>(vh)}, {sx, sy}, {src ? src->w1 : 0u, src ? hs_h : 0u}};
        vkCmdPushConstants(cmd, vk->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
        VkViewport vp{0, 0, static_cast<float>(vw), static_cast<float>(vh), 0, 1};
        // only the pixels of the pending area (all of the image at GS resolution, as before)
        VkRect2D sc = sx == 1 && sy == 1 ? VkRect2D{{0, 0}, {img_w, img_h}}
                                         : VkRect2D{{static_cast<int>(r.x0 * sx), static_cast<int>(r.y0 * sy)},
                                                    {static_cast<uint32_t>(r.x1 - r.x0 + 1) * sx, static_cast<uint32_t>(r.y1 - r.y0 + 1) * sy}};
        for (size_t g = 0; g < vk->groups.size(); ++g) {
            if (g) barrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                           VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
            VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
            ri.renderArea = sc;
            ri.layerCount = 1;
            vk->begin_rendering(cmd, &ri);
            vkCmdSetViewport(cmd, 0, 1, &vp);
            vkCmdSetScissor(cmd, 0, 1, &sc);
            vkCmdDraw(cmd, vk->groups[g].count, 1, vk->groups[g].first, 0);
            vk->end_rendering(cmd);
        }
    };
    draw_pass(vk->dset, 1, 1, kDim, kDim, nullptr);
    if (hf) draw_pass(vk->hd_set, hf->sx, hf->sy, hf->w1 * hf->sx, hf->h1 * hf->sy, hs);
    vk->stats.groups += vk->groups.size();
    barrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    copy_rect(cmd, vk->fb_stage, vk->fb, r, false);
    if (vk->uses_z) copy_rect(cmd, vk->zb_stage, vk->zb, r, false);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    vkEndCommandBuffer(cmd);
    if (!vk->page_gen.empty()) { // drawn pages: render targets (DEC-073)
        BlockRange fr = target_blocks(fbp, vk->fbw, r);
        mark_pages(vk, fr.lo, fr.hi, 1);
        if (vk->uses_z) { BlockRange zr = target_blocks(zbp, vk->fbw, r); mark_pages(vk, zr.lo, zr.hi, 1); }
    }
    if (submit_wait(vk, cmd)) {
        scatter(vk->gs, PS2_PSMCT32, fbp, vk->fbw, r, static_cast<const uint32_t*>(vk->fb_stage.map));
        if (vk->uses_z) scatter(vk->gs, PS2_PSMZ32, zbp, vk->fbw, r, static_cast<const uint32_t*>(vk->zb_stage.map));
        if (hf) mirror_pages(vk, *hf, r);
        if (hz) mirror_pages(vk, *hz, r);
    } else {
        for (HdTarget* t : {hf, hz}) // contents unknown: enlarged again before use
            if (t) std::fill(t->valid.begin(), t->valid.end(), 0);
    }
    reset_pending(vk);
}

const char* ps2_vk_device_name(const Ps2Vk* vk) { return vk->name.c_str(); }
int ps2_vk_interlock(const Ps2Vk* vk) { return vk->interlock ? 1 : 0; }
Ps2RenderStats ps2_vk_stats(const Ps2Vk* vk) { return vk->stats; }

int ps2_vk_set_scale(Ps2Vk* vk, int scale) {
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    // a 640-wide, 512-line buffer at this scale (twice vertically for field buffers)
    while (scale > 1 && (640u * scale > vk->max_dim || kHdLines * 2u * scale > vk->max_dim ||
                         pow2_at_least(kHdLines * 2u * static_cast<uint32_t>(scale)) > vk->max_viewport))
        --scale;
    vk->want_scale.store(scale, std::memory_order_relaxed);
    return scale;
}

void ps2_vk_set_texpack(Ps2Vk* vk, Ps2TexPack* pack, const char* export_dir) {
    ps2_vk_flush(vk);
    vk->pack = pack;
    vk->export_dir = export_dir ? export_dir : "";
    vk->tex_names.clear();
    vk->rep_of.clear();
    vk->reps.clear();
    vk->decoded_gen = 0; // pages were not followed until now
    vk->rep_data.clear();
    vk->rep_uploaded = 0;
    if (pack || !vk->export_dir.empty()) {
        vk->page_gen.assign(kPages, 0);
        vk->page_rt.assign(kPages, 0);
        vk->page_hash.assign(kPages, 0);
        vk->page_hashed.assign(kPages, UINT64_MAX);
    } else {
        vk->page_gen.clear();
        vk->page_rt.clear();
        vk->page_hash.clear();
        vk->page_hashed.clear();
    }
    vk->raw_names.clear();
}

Ps2VkPackStats ps2_vk_pack_stats(const Ps2Vk* vk) { return vk->pack_stats; }

Ps2VkHdStats ps2_vk_hd_stats(const Ps2Vk* vk) {
    Ps2VkHdStats s = vk->hd_stats;
    s.scale = vk->scale;
    s.targets = static_cast<uint32_t>(vk->hd.size());
    return s;
}

} // extern "C"
