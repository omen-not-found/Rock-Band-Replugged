// The part of Vulkan the renderer uses, implemented on deko3d, for the
// Nintendo Switch: the renderer itself is the same on every system.
//
// It is not a general Vulkan driver. It covers the calls, formats and states
// that host/gpu/vulkan_renderer.cpp and ImGui's Vulkan backend use, in the way
// they use them, and says so on stdout when something else is asked of it.
//
// How Vulkan's model maps onto deko3d:
//   - VkDeviceMemory is a DkMemBlock. Buffers live in type 0, images in type 1
//     (deko3d keeps images in blocks of their own); both are host visible.
//   - Every image view and sampler gets a slot in one image and one sampler
//     descriptor table, bound at the start of every command buffer; a
//     descriptor set is a list of slots and buffer ranges, bound as deko3d
//     bindings S * 4 + B (tools/deko3d_glsl.py compiles the shaders the same
//     way).
//   - Push constants go to a uniform block at binding 15 through
//     dkCmdBufPushConstants, and a draw's first instance to binding 14.
//   - A pipeline is a set of deko3d states bound with it; render passes bind
//     targets and clear; images have no layouts.
//   - Barriers are coarse: a full barrier for vkCmdPipelineBarrier and after
//     every copy, a fragment barrier at the end of every render pass.
//   - Shader modules hold deko3d binaries (embed_deko3d_shaders.py), not SPIR-V.

#include <deko3d.h>
#include <switch.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t kImageSlots = 8192u;
constexpr std::uint32_t kSamplerSlots = 1024u;
constexpr std::uint32_t kCodeSize = 4u << 20;
// Large enough that a frame fits in one piece: a list continued in a second
// piece was refused at submission in Ryujinx.
constexpr std::uint32_t kCmdChunk = 2u << 20;
constexpr std::uint32_t kPushBinding = 15u;
constexpr std::uint32_t kDrawBinding = 14u;
constexpr std::uint32_t kSetStride = 4u;
constexpr std::uint32_t kShaderMagic = 0x31564B44u;  // 'DKV1'
constexpr std::uint32_t kScreenWidth = 1280u;
constexpr std::uint32_t kScreenHeight = 720u;

void warn_once(const char *what) {
    static std::mutex mutex;
    static std::vector<std::string> seen;
    std::lock_guard lock(mutex);
    if (std::find(seen.begin(), seen.end(), what) != seen.end()) return;
    seen.emplace_back(what);
    std::printf("[deko3d] unsupported: %s\n", what);
}

std::uint32_t align_up(std::uint32_t value, std::uint32_t alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}

struct Slots {
    std::uint32_t capacity = 0u;
    std::uint32_t next = 0u;
    std::vector<std::uint32_t> free;
    std::uint32_t take() {
        if (!free.empty()) {
            const std::uint32_t id = free.back();
            free.pop_back();
            return id;
        }
        if (next >= capacity) {
            warn_once("descriptor table full");
            return 0u;
        }
        return next++;
    }
    void give(std::uint32_t id) { free.push_back(id); }
};

struct Global {
    std::mutex mutex;
    DkDevice device = nullptr;
    DkQueue queue = nullptr;
    DkMemBlock descriptors = nullptr;  // image descriptors, then sampler descriptors
    Slots image_slots{kImageSlots};
    Slots sampler_slots{kSamplerSlots};
    DkMemBlock code = nullptr;
    std::uint32_t code_used = 0u;
    std::uint64_t presents = 0u;
} g;

DkGpuAddr image_descriptors() { return dkMemBlockGetGpuAddr(g.descriptors); }
DkGpuAddr sampler_descriptors() { return image_descriptors() + kImageSlots * sizeof(DkImageDescriptor); }

void write_image_descriptor(std::uint32_t id, const DkImageView &view) {
    DkImageDescriptor descriptor;
    dkImageDescriptorInitialize(&descriptor, &view, false, false);
    auto *table = static_cast<DkImageDescriptor *>(dkMemBlockGetCpuAddr(g.descriptors));
    std::memcpy(&table[id], &descriptor, sizeof(descriptor));
}

void write_sampler_descriptor(std::uint32_t id, const DkSampler &sampler) {
    DkSamplerDescriptor descriptor;
    dkSamplerDescriptorInitialize(&descriptor, &sampler);
    auto *table = reinterpret_cast<DkSamplerDescriptor *>(static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(g.descriptors)) +
                                                          kImageSlots * sizeof(DkImageDescriptor));
    std::memcpy(&table[id], &descriptor, sizeof(descriptor));
}

DkMemBlock make_block(std::uint32_t size, std::uint32_t flags) {
    DkMemBlockMaker maker;
    dkMemBlockMakerDefaults(&maker, g.device, align_up(std::max(size, 1u), DK_MEMBLOCK_ALIGNMENT));
    maker.flags = flags;
    return dkMemBlockCreate(&maker);
}

struct FormatInfo {
    VkFormat vk;
    DkImageFormat dk;
    std::uint32_t bytes;
    bool depth;
};

constexpr FormatInfo kFormats[] = {
    {VK_FORMAT_R8G8B8A8_UNORM, DkImageFormat_RGBA8_Unorm, 4u, false},
    {VK_FORMAT_B8G8R8A8_UNORM, DkImageFormat_BGRA8_Unorm, 4u, false},
    {VK_FORMAT_R8G8B8A8_SRGB, DkImageFormat_RGBA8_Unorm_sRGB, 4u, false},
    {VK_FORMAT_R8_UNORM, DkImageFormat_R8_Unorm, 1u, false},
    {VK_FORMAT_BC7_UNORM_BLOCK, DkImageFormat_RGBA_BC7_Unorm, 16u, false},  // bytes of a 4x4 block; only sampled
    {VK_FORMAT_R32G32B32A32_SFLOAT, DkImageFormat_RGBA32_Float, 16u, false},
    {VK_FORMAT_R32G32_SFLOAT, DkImageFormat_RG32_Float, 8u, false},
    // The renderer's first choice, as on the PC; a 24-bit depth with stencil
    // left every song frame showing an old picture on the console.
    // SWITCH_NO_FLOAT_DEPTH offers it no longer (see format_info()).
    {VK_FORMAT_D32_SFLOAT, DkImageFormat_ZF32, 4u, true},
    {VK_FORMAT_D16_UNORM, DkImageFormat_Z16, 2u, true},
    {VK_FORMAT_X8_D24_UNORM_PACK32, DkImageFormat_Z24X8, 4u, true},
    {VK_FORMAT_D24_UNORM_S8_UINT, DkImageFormat_Z24S8, 4u, true},
    {VK_FORMAT_D32_SFLOAT_S8_UINT, DkImageFormat_ZF32_X24S8, 8u, true},
};

const FormatInfo *format_info(VkFormat format) {
    static const bool no_float_depth = std::getenv("SWITCH_NO_FLOAT_DEPTH") != nullptr;
    if (no_float_depth && format == VK_FORMAT_D32_SFLOAT) return nullptr;
    for (const FormatInfo &info : kFormats)
        if (info.vk == format) return &info;
    return nullptr;
}

DkMsMode ms_mode(VkSampleCountFlagBits samples) {
    switch (samples) {
    case VK_SAMPLE_COUNT_2_BIT: return DkMsMode_2x;
    case VK_SAMPLE_COUNT_4_BIT: return DkMsMode_4x;
    case VK_SAMPLE_COUNT_8_BIT: return DkMsMode_8x;
    default: return DkMsMode_1x;
    }
}

DkCompareOp compare_op(VkCompareOp op) { return static_cast<DkCompareOp>(static_cast<int>(op) + 1); }

DkBlendFactor blend_factor(VkBlendFactor factor) {
    switch (factor) {
    case VK_BLEND_FACTOR_ZERO: return DkBlendFactor_Zero;
    case VK_BLEND_FACTOR_ONE: return DkBlendFactor_One;
    case VK_BLEND_FACTOR_SRC_COLOR: return DkBlendFactor_SrcColor;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: return DkBlendFactor_InvSrcColor;
    case VK_BLEND_FACTOR_DST_COLOR: return DkBlendFactor_DstColor;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR: return DkBlendFactor_InvDstColor;
    case VK_BLEND_FACTOR_SRC_ALPHA: return DkBlendFactor_SrcAlpha;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA: return DkBlendFactor_InvSrcAlpha;
    case VK_BLEND_FACTOR_DST_ALPHA: return DkBlendFactor_DstAlpha;
    case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA: return DkBlendFactor_InvDstAlpha;
    case VK_BLEND_FACTOR_CONSTANT_COLOR: return DkBlendFactor_ConstColor;
    case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR: return DkBlendFactor_InvConstColor;
    case VK_BLEND_FACTOR_CONSTANT_ALPHA: return DkBlendFactor_ConstAlpha;
    case VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA: return DkBlendFactor_InvConstAlpha;
    case VK_BLEND_FACTOR_SRC_ALPHA_SATURATE: return DkBlendFactor_SrcAlphaSaturate;
    default: warn_once("blend factor"); return DkBlendFactor_One;
    }
}

DkBlendOp blend_op(VkBlendOp op) {
    switch (op) {
    case VK_BLEND_OP_SUBTRACT: return DkBlendOp_Sub;
    case VK_BLEND_OP_REVERSE_SUBTRACT: return DkBlendOp_RevSub;
    case VK_BLEND_OP_MIN: return DkBlendOp_Min;
    case VK_BLEND_OP_MAX: return DkBlendOp_Max;
    default: return DkBlendOp_Add;
    }
}

bool vertex_format(VkFormat format, DkVtxAttribState &attrib) {
    attrib.isBgra = 0;
    switch (format) {
    case VK_FORMAT_R32_SFLOAT: attrib.size = DkVtxAttribSize_1x32; attrib.type = DkVtxAttribType_Float; return true;
    case VK_FORMAT_R32G32_SFLOAT: attrib.size = DkVtxAttribSize_2x32; attrib.type = DkVtxAttribType_Float; return true;
    case VK_FORMAT_R32G32B32_SFLOAT: attrib.size = DkVtxAttribSize_3x32; attrib.type = DkVtxAttribType_Float; return true;
    case VK_FORMAT_R32G32B32A32_SFLOAT: attrib.size = DkVtxAttribSize_4x32; attrib.type = DkVtxAttribType_Float; return true;
    case VK_FORMAT_R32_UINT: attrib.size = DkVtxAttribSize_1x32; attrib.type = DkVtxAttribType_Uint; return true;
    case VK_FORMAT_R8G8B8A8_UNORM: attrib.size = DkVtxAttribSize_4x8; attrib.type = DkVtxAttribType_Unorm; return true;
    case VK_FORMAT_B8G8R8A8_UNORM:
        attrib.size = DkVtxAttribSize_4x8;
        attrib.type = DkVtxAttribType_Unorm;
        attrib.isBgra = 1;
        return true;
    default: return false;
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// The objects behind the handles.

struct VkInstance_T { int unused; };
struct VkPhysicalDevice_T { int unused; };
struct VkDevice_T { int unused; };
struct VkQueue_T { int unused; };
struct VkSurfaceKHR_T { int unused; };
struct VkSemaphore_T { int unused; };
struct VkPipelineCache_T { int unused; };
struct VkCommandPool_T { int unused; };
struct VkDescriptorPool_T { int unused; };

struct VkDeviceMemory_T {
    DkMemBlock block = nullptr;
    VkDeviceSize size = 0u;
};

struct VkBuffer_T {
    VkDeviceMemory_T *memory = nullptr;
    VkDeviceSize offset = 0u;
    VkDeviceSize size = 0u;
    DkGpuAddr address() const { return memory != nullptr ? dkMemBlockGetGpuAddr(memory->block) + offset : 0u; }
};

struct VkImage_T {
    DkImageLayout layout{};
    DkImage image{};
    const FormatInfo *format = nullptr;
    std::uint32_t width = 0u, height = 0u, mips = 1u;
    bool multisampled = false;
    bool owns_memory = false;
    DkMemBlock memory = nullptr;
};

struct VkImageView_T {
    VkImage_T *image = nullptr;
    DkImageView view{};
    std::uint32_t id = 0u;
};

struct VkSampler_T { std::uint32_t id = 0u; };

struct VkShaderModule_T {
    struct Variant {
        std::uint32_t constant = 0u;
        DkShader shader{};
    };
    std::vector<Variant> variants;
    const DkShader *pick(const VkSpecializationInfo *specialization) const {
        if (variants.empty()) return nullptr;
        if (specialization != nullptr) {
            // Constant 0 in bit 0, constant 1 plus one above it (tools/
            // embed_deko3d_shaders.py); without that binary, the general one.
            std::uint32_t flag = 1u, combination = 0u;
            for (std::uint32_t i = 0; i < specialization->mapEntryCount; ++i) {
                const VkSpecializationMapEntry &entry = specialization->pMapEntries[i];
                std::uint32_t value = 0u;
                std::memcpy(&value, static_cast<const std::uint8_t *>(specialization->pData) + entry.offset,
                            std::min<std::size_t>(entry.size, 4u));
                if (entry.constantID == 0u) flag = value != 0u ? 1u : 0u;
                if (entry.constantID == 1u) combination = value + 1u;
            }
            for (const std::uint32_t wanted : {flag | combination << 1u, flag})
                for (const Variant &variant : variants)
                    if (variant.constant == wanted) return &variant.shader;
        }
        return &variants.front().shader;
    }
};

struct VkDescriptorSetLayout_T {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
};

struct VkPipelineLayout_T { int unused; };

struct DescriptorSlot {
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
    std::uint32_t image = 0u;
    std::uint32_t sampler = 0u;
    bool has_image = false, has_sampler = false;
    DkGpuAddr address = 0u;
    std::uint32_t range = 0u;
};

struct VkDescriptorSet_T {
    std::vector<DescriptorSlot> slots;  // by binding
};

struct VkRenderPass_T {
    std::vector<VkAttachmentDescription> attachments;
    std::vector<std::uint32_t> colors;
    std::vector<std::uint32_t> resolves;
    std::uint32_t depth = VK_ATTACHMENT_UNUSED;
};

struct VkFramebuffer_T {
    std::vector<VkImageView_T *> views;
    std::uint32_t width = 0u, height = 0u;
};

struct VkPipeline_T {
    DkShader const *shaders[2]{};
    DkRasterizerState rasterizer{};
    DkMultisampleState multisample{};
    DkColorState color{};
    DkColorWriteState color_write{};
    std::vector<DkBlendState> blends;
    DkDepthStencilState depth_stencil{};
    std::vector<DkVtxAttribState> attribs;
    std::vector<DkVtxBufferState> buffers;
    DkPrimitive primitive = DkPrimitive_Triangles;
    bool dynamic_viewport = false, dynamic_scissor = false, dynamic_blend = false;
    VkViewport viewport{};
    VkRect2D scissor{};
    bool has_viewport = false, has_scissor = false;
    float blend_constants[4]{};
};

struct VkFence_T {
    DkFence fence{};
    bool signaled = false;
    bool pending = false;
};

struct VkQueryPool_T {
    DkMemBlock block = nullptr;
    std::uint32_t count = 0u;
};

struct VkSwapchainKHR_T {
    DkSwapchain swapchain = nullptr;
    std::vector<VkImage_T *> images;
    DkMemBlock memory = nullptr;
};

struct VkCommandBuffer_T {
    DkCmdBuf cmd = nullptr;
    std::vector<DkMemBlock> chunks;
    std::size_t chunk = 0u;
    std::vector<DkCmdList> lists;  // submitted in order, the queue flushed between them
    std::uint32_t passes_in_list = 0u;
    DkMemBlock uniforms = nullptr;  // push constants at 0, the draw block at 0x100
    // Recording state.
    VkPipeline_T *pipeline = nullptr;
    std::uint32_t first_instance = ~0u;
    std::uint32_t separate_sampler = 0u;
    bool has_separate_sampler = false;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sampled_images;  // deko3d binding, image slot
    VkViewport viewport{};
    VkRect2D scissor{};
    bool has_scissor = false;
    VkRenderPass_T *pass = nullptr;
    VkFramebuffer_T *framebuffer = nullptr;
    DkGpuAddr push_address() const { return dkMemBlockGetGpuAddr(uniforms); }
    DkGpuAddr draw_address() const { return dkMemBlockGetGpuAddr(uniforms) + 0x100u; }
};

namespace {

VkInstance_T g_instance;
VkPhysicalDevice_T g_physical;
VkDevice_T g_device;
VkQueue_T g_queue;

void add_command_memory(void *user, DkCmdBuf cmd, std::size_t) {
    auto *buffer = static_cast<VkCommandBuffer_T *>(user);
    ++buffer->chunk;
    if (buffer->chunk >= buffer->chunks.size())
        buffer->chunks.push_back(make_block(kCmdChunk, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached));
    dkCmdBufAddMemory(cmd, buffer->chunks[buffer->chunk], 0u, kCmdChunk);
}

// SWITCH_EXPERIMENT=S: from S seconds after start, one way of drawing changes
// every 10 seconds, so a single run on the console compares them. 0 as given,
// 1 the old viewports of negative height, 2 a frame in one list, 3 every pass
// in its own list, 4 no tile cache, 5 a full barrier before every pass and a
// wait after every list, 6 no depth test; then 0 again.
int experiment() {
    static const char *text = std::getenv("SWITCH_EXPERIMENT");
    if (text == nullptr) return 0;
    static const double start = std::strtod(text, nullptr);
    static const std::uint64_t origin = armGetSystemTick();
    const double seconds = static_cast<double>(armGetSystemTick() - origin) / armGetSystemTickFreq();
    if (seconds < start) return 0;
    const int variant = static_cast<int>((seconds - start) / 10.0) % 7;
    static int announced = -1;
    if (variant != announced) {
        announced = variant;
        static const char *const names[] = {"as given", "viewports of negative height", "a frame in one list", "every pass in its own list",
                                            "no tile cache", "full barrier before every pass, wait after every list",
                                            "no depth test"};
        std::printf("[deko3d] experiment %d from %.0f s: %s\n", variant, seconds, names[variant]);
        std::fflush(stdout);
    }
    return variant;
}

void apply_viewport(VkCommandBuffer_T *cb, const VkViewport &v) {
    cb->viewport = v;
    // deko3d's clip space has y pointing up, as OpenGL's does; Vulkan's points
    // down. A plain viewport turns clip-space y over with a swizzle; a Vulkan
    // viewport of negative height is already turned over and is given upright.
    // The height handed to deko3d must never be negative: the library also
    // makes the GPU's clip rectangle from it as an unsigned size, so a negative
    // height is an empty rectangle and the console draws nothing (Ryujinx
    // ignores the rectangle). SWITCH_NEGATIVE_VIEWPORT=1 gives it as before.
    static const bool negative_viewport = std::getenv("SWITCH_NEGATIVE_VIEWPORT") != nullptr;
    const bool upright = v.height < 0.0f || negative_viewport || experiment() == 1;
    const DkViewport viewport = upright ? DkViewport{v.x, v.y + v.height, v.width, -v.height, v.minDepth, v.maxDepth}
                                        : DkViewport{v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth};
    const DkViewportSwizzle swizzle{DkSwizzle_PositiveX, upright ? DkSwizzle_PositiveY : DkSwizzle_NegativeY,
                                    DkSwizzle_PositiveZ, DkSwizzle_PositiveW};
    dkCmdBufSetViewports(cb->cmd, 0u, &viewport, 1u);
    dkCmdBufSetViewportSwizzles(cb->cmd, 0u, &swizzle, 1u);
}

void apply_scissor(VkCommandBuffer_T *cb, const VkRect2D &r) {
    cb->scissor = r;
    cb->has_scissor = true;
    const DkScissor scissor{static_cast<std::uint32_t>(std::max(r.offset.x, 0)), static_cast<std::uint32_t>(std::max(r.offset.y, 0)),
                            r.extent.width, r.extent.height};
    dkCmdBufSetScissors(cb->cmd, 0u, &scissor, 1u);
}

void set_scissor_only(VkCommandBuffer_T *cb, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
    const DkScissor scissor{x, y, w, h};
    dkCmdBufSetScissors(cb->cmd, 0u, &scissor, 1u);
}

void restore_scissor(VkCommandBuffer_T *cb) {
    if (cb->has_scissor) apply_scissor(cb, cb->scissor);
    else set_scissor_only(cb, 0u, 0u, 16384u, 16384u);
}

void bind_texture(VkCommandBuffer_T *cb, std::uint32_t binding, DkResHandle handle) {
    dkCmdBufBindTexture(cb->cmd, DkStage_Vertex, binding, handle);
    dkCmdBufBindTexture(cb->cmd, DkStage_Fragment, binding, handle);
}

void after_transfer(VkCommandBuffer_T *cb) {
    dkCmdBufBarrier(cb->cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Shader);
}

DkImageView view_of(VkImage_T *image, std::uint32_t mip) {
    DkImageView view;
    dkImageViewDefaults(&view, &image->image);
    view.mipLevelOffset = static_cast<std::uint8_t>(mip);
    view.mipLevelCount = 1u;
    return view;
}


// A check of the GPU operations the renderer leans on, run once at startup on
// the console, where the emulator is no guide: each line says whether a
// colour written one way reads back through another. SWITCH_NO_SELF_TEST
// skips it.
void self_test() {
    if (std::getenv("SWITCH_NO_SELF_TEST") != nullptr) return;
    constexpr std::uint32_t kSize = 64u;
    struct TestImage {
        DkImageLayout layout{};
        DkImage image{};
        DkMemBlock memory = nullptr;
    };
    std::vector<TestImage *> images;
    const auto make = [&](DkMsMode ms, std::uint32_t flags) {
        auto *t = new TestImage;
        DkImageLayoutMaker maker;
        dkImageLayoutMakerDefaults(&maker, g.device);
        maker.type = ms != DkMsMode_1x ? DkImageType_2DMS : DkImageType_2D;
        maker.format = DkImageFormat_RGBA8_Unorm;
        maker.msMode = ms;
        maker.dimensions[0] = kSize;
        maker.dimensions[1] = kSize;
        maker.dimensions[2] = 1u;
        maker.flags = flags;
        dkImageLayoutInitialize(&t->layout, &maker);
        const std::uint32_t size = static_cast<std::uint32_t>(
            align_up(static_cast<std::uint32_t>(dkImageLayoutGetSize(&t->layout)), dkImageLayoutGetAlignment(&t->layout)));
        t->memory = make_block(size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
        dkImageInitialize(&t->image, &t->layout, t->memory, 0u);
        images.push_back(t);
        return t;
    };
    DkMemBlock command_memory = make_block(64u << 10, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    DkMemBlock readback = make_block(kSize * kSize * 4u, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    DkCmdBufMaker cmd_maker;
    dkCmdBufMakerDefaults(&cmd_maker, g.device);
    DkCmdBuf cmd = dkCmdBufCreate(&cmd_maker);
    const auto view = [](TestImage *t) {
        DkImageView v;
        dkImageViewDefaults(&v, &t->image);
        return v;
    };
    const auto clear = [&](TestImage *t, float r, float gr, float b) {
        DkImageView v = view(t);
        dkCmdBufBindRenderTarget(cmd, &v, nullptr);
        const DkScissor scissor{0u, 0u, kSize, kSize};
        dkCmdBufSetScissors(cmd, 0u, &scissor, 1u);
        dkCmdBufClearColorFloat(cmd, 0u, DkColorMask_RGBA, r, gr, b, 1.0f);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    };
    const auto check = [&](const char *name, TestImage *t, std::uint32_t expected) {
        std::memset(dkMemBlockGetCpuAddr(readback), 0x55, kSize * kSize * 4u);
        DkImageView v = view(t);
        const DkImageRect rect{0u, 0u, 0u, kSize, kSize, 1u};
        const DkCopyBuf target{dkMemBlockGetGpuAddr(readback), kSize * 4u, kSize};
        dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &target, 0u);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_L2Cache);
        dkQueueSubmitCommands(g.queue, dkCmdBufFinishList(cmd));
        dkQueueWaitIdle(g.queue);
        dkCmdBufClear(cmd);
        dkCmdBufAddMemory(cmd, command_memory, 0u, 64u << 10);
        const auto *pixels = static_cast<const std::uint32_t *>(dkMemBlockGetCpuAddr(readback));
        const std::uint32_t got = pixels[10u * kSize + 10u];
        std::printf("[deko3d] self-test %-34s %s (0x%08x, wanted 0x%08x)\n", name, got == expected ? "ok" : "FAILED", got,
                    expected);
        std::fflush(stdout);
    };
    dkCmdBufAddMemory(cmd, command_memory, 0u, 64u << 10);
    const std::uint32_t render = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
    const std::uint32_t compressed = render | DkImageFlags_HwCompression;
    constexpr std::uint32_t kRed = 0xff0000ffu, kGreen = 0xff00ff00u, kBlue = 0xffff0000u, kWhite = 0xffffffffu;

    TestImage *plain = make(DkMsMode_1x, render);
    clear(plain, 1.0f, 0.0f, 0.0f);
    check("clear", plain, kRed);

    for (const bool pack : {false, true}) {
        TestImage *msaa = make(DkMsMode_4x, pack ? compressed : render);
        TestImage *resolved = make(DkMsMode_1x, pack ? compressed : render);
        clear(resolved, 0.0f, 0.0f, 1.0f);
        clear(msaa, 0.0f, 1.0f, 0.0f);
        DkImageView from = view(msaa), to = view(resolved);
        dkCmdBufBarrier(cmd, DkBarrier_Fragments, 0u);
        dkCmdBufResolveImage(cmd, &from, &to);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
        check(pack ? "4x resolve, compressed" : "4x resolve", resolved, kGreen);
    }
    for (const bool pack : {false, true}) {
        TestImage *a = make(DkMsMode_1x, pack ? compressed : render);
        TestImage *b = make(DkMsMode_1x, pack ? compressed : render);
        clear(b, 1.0f, 0.0f, 0.0f);
        clear(a, 1.0f, 1.0f, 1.0f);
        DkImageView from = view(a), to = view(b);
        const DkImageRect rect{0u, 0u, 0u, kSize, kSize, 1u};
        dkCmdBufBlitImage(cmd, &from, &rect, &to, &rect, DkBlitFlag_FilterNearest, 0u);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
        check(pack ? "blit, compressed" : "blit", b, kWhite);
        clear(b, 1.0f, 0.0f, 0.0f);
        clear(a, 0.0f, 0.0f, 1.0f);
        dkCmdBufCopyImage(cmd, &from, &rect, &to, &rect, 0u);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
        check(pack ? "copy, compressed" : "copy", b, kBlue);
    }
    dkCmdBufDestroy(cmd);
    for (TestImage *t : images) {
        dkMemBlockDestroy(t->memory);
        delete t;
    }
    dkMemBlockDestroy(readback);
    dkMemBlockDestroy(command_memory);
}

// The same checks with patterns at the game's picture size: a picture of one
// colour reads back right whatever order the memory holds it in, so these fill
// rectangles of several colours and compare every pixel. Each line names the
// colour picture and the depth picture bound with it while it was drawn.
// SWITCH_NO_SELF_TEST skips it too.
void pattern_test() {
    if (std::getenv("SWITCH_NO_SELF_TEST") != nullptr) return;
    constexpr std::uint32_t kW = 960u, kH = 544u;
    struct TestImage {
        DkImageLayout layout{};
        DkImage image{};
        DkMemBlock memory = nullptr;
    };
    std::vector<TestImage *> images;
    const auto make = [&](DkImageFormat format, DkMsMode ms, std::uint32_t flags) {
        auto *t = new TestImage;
        DkImageLayoutMaker maker;
        dkImageLayoutMakerDefaults(&maker, g.device);
        maker.type = ms != DkMsMode_1x ? DkImageType_2DMS : DkImageType_2D;
        maker.format = format;
        maker.msMode = ms;
        maker.dimensions[0] = kW;
        maker.dimensions[1] = kH;
        maker.dimensions[2] = 1u;
        maker.flags = flags;
        dkImageLayoutInitialize(&t->layout, &maker);
        // As vkAllocateMemory makes them for the renderer.
        t->memory = make_block(static_cast<std::uint32_t>(dkImageLayoutGetSize(&t->layout)),
                               DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
        dkImageInitialize(&t->image, &t->layout, t->memory, 0u);
        images.push_back(t);
        return t;
    };
    DkMemBlock command_memory = make_block(64u << 10, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    DkMemBlock readback = make_block(kW * kH * 4u, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    DkCmdBufMaker cmd_maker;
    dkCmdBufMakerDefaults(&cmd_maker, g.device);
    DkCmdBuf cmd = dkCmdBufCreate(&cmd_maker);
    dkCmdBufAddMemory(cmd, command_memory, 0u, 64u << 10);
    const auto submit = [&] {
        dkQueueSubmitCommands(g.queue, dkCmdBufFinishList(cmd));
        dkQueueWaitIdle(g.queue);
        dkCmdBufClear(cmd);
        dkCmdBufAddMemory(cmd, command_memory, 0u, 64u << 10);
    };
    struct Rect { std::uint32_t x, y, w, h, colour; };
    // Edges off the GPU's 16x8 pixel tiles on purpose.
    const Rect rects[] = {{0u, 0u, kW, kH, 0xff202020u}, {5u, 3u, 33u, 27u, 0xff0000ffu}, {100u, 50u, 513u, 251u, 0xff00ff00u},
                          {300u, 290u, 77u, 199u, 0xffff0000u}, {901u, 500u, 59u, 44u, 0xffffffffu}};
    const auto expected = [&](std::uint32_t x, std::uint32_t y) {
        std::uint32_t colour = 0u;
        for (const Rect &r : rects)
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) colour = r.colour;
        return colour;
    };
    const auto paint = [&](TestImage *colour, TestImage *depth) {
        DkImageView cv, dv;
        dkImageViewDefaults(&cv, &colour->image);
        DkImageView const *colours[1] = {&cv};
        if (depth != nullptr) dkImageViewDefaults(&dv, &depth->image);
        dkCmdBufBindRenderTargets(cmd, colours, 1u, depth != nullptr ? &dv : nullptr);
        if (depth != nullptr) {
            const DkScissor all{0u, 0u, kW, kH};
            dkCmdBufSetScissors(cmd, 0u, &all, 1u);
            dkCmdBufClearDepthStencil(cmd, true, 1.0f, 0xFFu, 0u);
        }
        for (const Rect &r : rects) {
            const DkScissor scissor{r.x, r.y, r.w, r.h};
            dkCmdBufSetScissors(cmd, 0u, &scissor, 1u);
            dkCmdBufClearColorFloat(cmd, 0u, DkColorMask_RGBA, static_cast<float>(r.colour & 0xFFu) / 255.0f,
                                    static_cast<float>((r.colour >> 8u) & 0xFFu) / 255.0f,
                                    static_cast<float>((r.colour >> 16u) & 0xFFu) / 255.0f, 1.0f);
        }
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    };
    const auto check = [&](const char *name, TestImage *t) {
        std::memset(dkMemBlockGetCpuAddr(readback), 0x55, kW * kH * 4u);
        DkImageView v;
        dkImageViewDefaults(&v, &t->image);
        const DkImageRect rect{0u, 0u, 0u, kW, kH, 1u};
        const DkCopyBuf target{dkMemBlockGetGpuAddr(readback), kW * 4u, kH};
        dkCmdBufCopyImageToBuffer(cmd, &v, &rect, &target, 0u);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_L2Cache);
        submit();
        const auto *pixels = static_cast<const std::uint32_t *>(dkMemBlockGetCpuAddr(readback));
        std::uint32_t wrong = 0u, first_x = 0u, first_y = 0u, got = 0u, wanted = 0u;
        for (std::uint32_t y = 0; y < kH; ++y)
            for (std::uint32_t x = 0; x < kW; ++x) {
                const std::uint32_t want = expected(x, y);
                if (pixels[y * kW + x] != want) {
                    if (wrong++ == 0u) first_x = x, first_y = y, got = pixels[y * kW + x], wanted = want;
                }
            }
        if (wrong == 0u)
            std::printf("[deko3d] pattern %-44s ok\n", name);
        else
            std::printf("[deko3d] pattern %-44s FAILED: %u of %u pixels wrong, first at %u,%u: 0x%08x, wanted 0x%08x\n", name,
                        wrong, kW * kH, first_x, first_y, got, wanted);
        std::fflush(stdout);
    };
    const std::uint32_t render = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
    const std::uint32_t depth_plain = DkImageFlags_UsageRender;
    const std::uint32_t depth_packed = DkImageFlags_UsageRender | DkImageFlags_HwCompression;
    struct Case { const char *name; DkImageFormat depth; DkMsMode depth_ms; std::uint32_t flags; };
    const Case cases[] = {
        {"colour, no depth", DkImageFormat_RGBA8_Unorm, DkMsMode_1x, 0u},
        {"colour + float depth", DkImageFormat_ZF32, DkMsMode_1x, depth_plain},
        {"colour + float depth, compressed", DkImageFormat_ZF32, DkMsMode_1x, depth_packed},
        {"colour + 24-bit depth", DkImageFormat_Z24S8, DkMsMode_1x, depth_plain},
        {"colour + 24-bit depth, compressed", DkImageFormat_Z24S8, DkMsMode_1x, depth_packed},
        {"colour + 4x depth (mismatch, expect FAILED)", DkImageFormat_ZF32, DkMsMode_4x, depth_plain},
    };
    for (const Case &c : cases) {
        TestImage *colour = make(DkImageFormat_RGBA8_Unorm, DkMsMode_1x, render);
        TestImage *depth = c.flags != 0u ? make(c.depth, c.depth_ms, c.flags) : nullptr;
        paint(colour, depth);
        check(c.name, colour);
        // The same picture drawn again after other work, as the game redraws.
        paint(colour, depth);
        check((std::string(c.name) + ", again").c_str(), colour);
    }
    // Pattern through the copy paths the renderer uses on a drawn picture.
    {
        TestImage *a = make(DkImageFormat_RGBA8_Unorm, DkMsMode_1x, render);
        TestImage *b = make(DkImageFormat_RGBA8_Unorm, DkMsMode_1x, render);
        TestImage *d = make(DkImageFormat_ZF32, DkMsMode_1x, depth_plain);
        paint(a, d);
        DkImageView from, to;
        dkImageViewDefaults(&from, &a->image);
        dkImageViewDefaults(&to, &b->image);
        const DkImageRect rect{0u, 0u, 0u, kW, kH, 1u};
        dkCmdBufBlitImage(cmd, &from, &rect, &to, &rect, DkBlitFlag_FilterNearest, 0u);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
        check("blit of a drawn picture", b);
        dkCmdBufCopyImage(cmd, &from, &rect, &to, &rect, 0u);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
        check("copy of a drawn picture", b);
    }
    dkCmdBufDestroy(cmd);
    for (TestImage *t : images) {
        dkMemBlockDestroy(t->memory);
        delete t;
    }
    dkMemBlockDestroy(readback);
    dkMemBlockDestroy(command_memory);
}

}  // namespace

// deko3d ends the program without a word when the system refuses a submission
// or the GPU reports an error. Both are told here, straight to the system's
// debug output as well, because the log's last lines are lost in such an end.
void tell_now(const char *text) {
    svcOutputDebugString(text, std::strlen(text));
    std::fputs(text, stdout);
    std::fflush(stdout);
}

Result told(Result result, const char *name, u32 count, u32 flags) {
    if (R_FAILED(result)) {
        char text[160];
        std::snprintf(text, sizeof(text), "[deko3d] %s refused: 0x%x, %u entries, flags 0x%x\n", name, static_cast<unsigned>(result), count,
                      flags);
        tell_now(text);
    }
    return result;
}

extern "C" {
Result __real_nvioctlChannel_KickoffPb(u32 fd, nvioctl_gpfifo_entry *entries, u32 count, u32 flags, nvioctl_fence *fence);
Result __wrap_nvioctlChannel_KickoffPb(u32 fd, nvioctl_gpfifo_entry *entries, u32 count, u32 flags, nvioctl_fence *fence) {
    return told(__real_nvioctlChannel_KickoffPb(fd, entries, count, flags, fence), "KickoffPb", count, flags);
}

// What the system had before version 4, and what libnx uses in Ryujinx, which
// calls itself older than that. The entries travel inside the call, and
// Ryujinx refused one of 536 entries, so a long list goes in pieces. deko3d
// asks for no fence here (flags 4); with one, the call is left whole.
Result __real_nvioctlChannel_SubmitGpfifo(u32 fd, nvioctl_gpfifo_entry *entries, u32 count, u32 flags, nvioctl_fence *fence);
Result __wrap_nvioctlChannel_SubmitGpfifo(u32 fd, nvioctl_gpfifo_entry *entries, u32 count, u32 flags, nvioctl_fence *fence) {
    constexpr u32 kPiece = 256u;
    while (flags == 4u && count > kPiece) {
        nvioctl_fence between = *fence;
        const Result result = told(__real_nvioctlChannel_SubmitGpfifo(fd, entries, kPiece, flags, &between), "SubmitGpfifo", kPiece, flags);
        if (R_FAILED(result)) return result;
        entries += kPiece;
        count -= kPiece;
    }
    return told(__real_nvioctlChannel_SubmitGpfifo(fd, entries, count, flags, fence), "SubmitGpfifo", count, flags);
}

Result __real_nvGpuChannelGetErrorNotification(NvGpuChannel *channel, NvNotification *notification);
Result __wrap_nvGpuChannelGetErrorNotification(NvGpuChannel *channel, NvNotification *notification) {
    const Result result = __real_nvGpuChannelGetErrorNotification(channel, notification);
    // A failed result only says that no error is waiting.
    if (R_SUCCEEDED(result) && notification->status != 0) {
        char text[160];
        std::snprintf(text, sizeof(text), "[deko3d] the GPU reports error %u, status %u\n", notification->info32, notification->status);
        tell_now(text);
    }
    return result;
}
}

extern "C" {

// ---------------------------------------------------------------------------
// Instance, device, queries.

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *, uint32_t *count,
                                                                     VkExtensionProperties *properties) {
    static const char *const kNames[] = {VK_KHR_SURFACE_EXTENSION_NAME};
    if (properties == nullptr) {
        *count = 1u;
        return VK_SUCCESS;
    }
    const std::uint32_t n = std::min(*count, 1u);
    for (std::uint32_t i = 0; i < n; ++i) {
        std::memset(&properties[i], 0, sizeof(properties[i]));
        std::snprintf(properties[i].extensionName, sizeof(properties[i].extensionName), "%s", kNames[i]);
        properties[i].specVersion = 1u;
    }
    *count = n;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char *, uint32_t *count,
                                                                   VkExtensionProperties *properties) {
    if (properties == nullptr) {
        *count = 1u;
        return VK_SUCCESS;
    }
    if (*count >= 1u) {
        std::memset(properties, 0, sizeof(*properties));
        std::snprintf(properties->extensionName, sizeof(properties->extensionName), "%s", VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        properties->specVersion = 1u;
        *count = 1u;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *, const VkAllocationCallbacks *,
                                               VkInstance *instance) {
    *instance = &g_instance;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance, uint32_t *count, VkPhysicalDevice *devices) {
    if (devices != nullptr && *count >= 1u) devices[0] = &g_physical;
    *count = 1u;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties *properties) {
    std::memset(properties, 0, sizeof(*properties));
    properties->apiVersion = VK_API_VERSION_1_1;
    properties->deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    std::snprintf(properties->deviceName, sizeof(properties->deviceName), "deko3d (Tegra X1)");
    VkPhysicalDeviceLimits &limits = properties->limits;
    limits.maxImageDimension1D = limits.maxImageDimension2D = 16384u;
    limits.maxImageDimension3D = 2048u;
    limits.maxImageArrayLayers = 2048u;
    limits.maxUniformBufferRange = DK_UNIFORM_BUF_MAX_SIZE;
    limits.maxStorageBufferRange = 1u << 27;
    limits.maxPushConstantsSize = 256u;
    limits.maxBoundDescriptorSets = kSetStride;
    limits.maxPerStageDescriptorSamplers = limits.maxPerStageDescriptorSampledImages = 32u;
    limits.maxPerStageDescriptorUniformBuffers = 14u;
    limits.maxPerStageDescriptorStorageBuffers = 16u;
    limits.maxVertexInputAttributes = 16u;
    limits.maxVertexInputBindings = 16u;
    limits.maxVertexInputAttributeOffset = 2047u;
    limits.maxVertexInputBindingStride = 2048u;
    limits.maxColorAttachments = DK_MAX_RENDER_TARGETS;
    limits.maxFramebufferWidth = limits.maxFramebufferHeight = 16384u;
    limits.maxFramebufferLayers = 1u;
    limits.maxViewports = 1u;
    limits.maxViewportDimensions[0] = limits.maxViewportDimensions[1] = 16384u;
    limits.minUniformBufferOffsetAlignment = DK_UNIFORM_BUF_ALIGNMENT;
    limits.minStorageBufferOffsetAlignment = 32u;
    limits.minMemoryMapAlignment = 64u;
    limits.nonCoherentAtomSize = 64u;
    limits.optimalBufferCopyOffsetAlignment = 32u;
    limits.optimalBufferCopyRowPitchAlignment = 32u;
    limits.maxSamplerAnisotropy = 16.0f;
    limits.maxSamplerLodBias = 15.0f;
    limits.framebufferColorSampleCounts = limits.framebufferDepthSampleCounts =
        VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT | VK_SAMPLE_COUNT_8_BIT;
    limits.sampledImageColorSampleCounts = limits.framebufferColorSampleCounts;
    limits.timestampComputeAndGraphics = VK_TRUE;
    limits.timestampPeriod = 625.0f / 384.0f;
    limits.maxMemoryAllocationCount = 1u << 20;
    limits.bufferImageGranularity = 1u;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures *features) {
    std::memset(features, 0, sizeof(*features));
    features->samplerAnisotropy = VK_TRUE;
    // Reading compressed textures lets the renderer load a whole texture pack
    // ahead, some 250 MB: only where the program has an application's memory
    // (3 GB), not the few hundred megabytes of one started from the album.
    static const bool roomy = [] {
        u64 total = 0;
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        const bool enough = total >= (1ull << 30) && std::getenv("SWITCH_PLAIN_DRAWING") == nullptr;
        std::printf("[deko3d] %llu MB for the program, compressed textures %s\n",
                    static_cast<unsigned long long>(total >> 20), enough ? "on" : "off");
        return enough;
    }();
    features->textureCompressionBC = roomy ? VK_TRUE : VK_FALSE;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *memory) {
    std::memset(memory, 0, sizeof(*memory));
    memory->memoryHeapCount = 1u;
    memory->memoryHeaps[0].size = 3ull << 30;
    memory->memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
    memory->memoryTypeCount = 2u;
    for (std::uint32_t i = 0; i < 2u; ++i) {
        memory->memoryTypes[i].heapIndex = 0u;
        memory->memoryTypes[i].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t *count,
                                                                   VkQueueFamilyProperties *families) {
    if (families != nullptr && *count >= 1u) {
        std::memset(families, 0, sizeof(*families));
        families->queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_TRANSFER_BIT;
        families->queueCount = 1u;
        families->timestampValidBits = 64u;
        families->minImageTransferGranularity = {1u, 1u, 1u};
    }
    *count = 1u;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat format, VkFormatProperties *properties) {
    std::memset(properties, 0, sizeof(*properties));
    const FormatInfo *info = format_info(format);
    if (info == nullptr) return;
    properties->optimalTilingFeatures =
        info->depth ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
                    : VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                          VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                          VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                          VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    properties->bufferFeatures = VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo *, const VkAllocationCallbacks *,
                                             VkDevice *device) {
    std::lock_guard lock(g.mutex);
    if (g.device == nullptr) {
        DkDeviceMaker maker;
        dkDeviceMakerDefaults(&maker);
        maker.cbDebug = [](void *, const char *context, DkResult result, const char *message) {
            std::printf("[deko3d] %s: error %d: %s\n", context, static_cast<int>(result), message != nullptr ? message : "");
            std::fflush(stdout);
        };
        g.device = dkDeviceCreate(&maker);
        DkQueueMaker queue_maker;
        dkQueueMakerDefaults(&queue_maker, g.device);
        // The GPU's early depth culling keeps a coarse copy of one depth picture
        // on the chip. The game switches between several depth pictures every
        // frame and fills them by drawing, so that copy goes stale and whole
        // draws are thrown away before they reach the picture. SWITCH_ZCULL=1
        // turns it back on.
        queue_maker.flags = DkQueueFlags_Graphics |
                            (std::getenv("SWITCH_ZCULL") != nullptr ? DkQueueFlags_EnableZcull : DkQueueFlags_DisableZcull);
        std::printf("[deko3d] early depth culling %s\n", std::getenv("SWITCH_ZCULL") != nullptr ? "on" : "off");
        queue_maker.commandMemorySize = 1u << 20;
        queue_maker.flushThreshold = 128u << 10;
        g.queue = dkQueueCreate(&queue_maker);
        g.descriptors = make_block(kImageSlots * sizeof(DkImageDescriptor) + kSamplerSlots * sizeof(DkSamplerDescriptor),
                                   DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached);
        g.code = make_block(kCodeSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
        std::printf("[deko3d] device ready\n");
        self_test();
        pattern_test();
    }
    *device = &g_device;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *) {}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice, uint32_t, uint32_t, VkQueue *queue) { *queue = &g_queue; }

VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice) {
    std::lock_guard lock(g.mutex);
    dkQueueWaitIdle(g.queue);
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue) { return vkDeviceWaitIdle(&g_device); }

// ---------------------------------------------------------------------------
// Memory, buffers, images.

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *,
                                               VkDeviceMemory *memory) {
    std::uint32_t flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    if (info->memoryTypeIndex == 1u) flags |= DkMemBlockFlags_Image;
    if (info->allocationSize > 0xFFFFF000ull) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    DkMemBlock block = make_block(static_cast<std::uint32_t>(info->allocationSize), flags);
    if (block == nullptr) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    auto *result = new VkDeviceMemory_T;
    result->block = block;
    result->size = info->allocationSize;
    *memory = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks *) {
    if (memory == nullptr) return;
    dkMemBlockDestroy(memory->block);
    delete memory;
}

VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags,
                                          void **data) {
    *data = static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(memory->block)) + offset;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice, VkDeviceMemory) {}

VKAPI_ATTR VkResult VKAPI_CALL vkFlushMappedMemoryRanges(VkDevice, uint32_t, const VkMappedMemoryRange *) { return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkInvalidateMappedMemoryRanges(VkDevice, uint32_t, const VkMappedMemoryRange *) {
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice, const VkBufferCreateInfo *info, const VkAllocationCallbacks *,
                                             VkBuffer *buffer) {
    auto *result = new VkBuffer_T;
    result->size = info->size;
    *buffer = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer buffer, const VkAllocationCallbacks *) { delete buffer; }

VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice, VkBuffer buffer, VkMemoryRequirements *requirements) {
    requirements->size = (buffer->size + 255u) & ~VkDeviceSize{255u};
    requirements->alignment = DK_UNIFORM_BUF_ALIGNMENT;
    requirements->memoryTypeBits = 1u;
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset) {
    buffer->memory = memory;
    buffer->offset = offset;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo *info, const VkAllocationCallbacks *,
                                            VkImage *image) {
    const FormatInfo *format = format_info(info->format);
    if (format == nullptr) {
        std::printf("[deko3d] image format %d is not supported\n", static_cast<int>(info->format));
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    }
    auto *result = new VkImage_T;
    result->format = format;
    result->width = info->extent.width;
    result->height = info->extent.height;
    result->mips = info->mipLevels;
    result->multisampled = info->samples != VK_SAMPLE_COUNT_1_BIT;
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, g.device);
    maker.type = result->multisampled ? DkImageType_2DMS : DkImageType_2D;
    maker.format = format->dk;
    maker.msMode = ms_mode(info->samples);
    maker.dimensions[0] = info->extent.width;
    maker.dimensions[1] = info->extent.height;
    maker.dimensions[2] = 1u;
    maker.mipLevels = info->mipLevels;
    maker.flags = 0u;
    if ((info->usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) != 0u)
        maker.flags |= DkImageFlags_UsageRender;
    // Colour images go through the 2D engine (MSAA resolves, copies, blits),
    // which on the console does not read what compression wrote: the shown
    // picture never changed while the game drew into its MSAA image. Only
    // depth is compressed; SWITCH_COLOUR_COMPRESSION=1 compresses colour too.
    static const bool colour_compression = std::getenv("SWITCH_COLOUR_COMPRESSION") != nullptr;
    // SWITCH_NO_DEPTH_COMPRESSION=1 leaves depth uncompressed as well.
    static const bool depth_compression = std::getenv("SWITCH_NO_DEPTH_COMPRESSION") == nullptr;
    if ((depth_compression && (info->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0u) ||
        (colour_compression && (info->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0u))
        maker.flags |= DkImageFlags_HwCompression;
    if ((info->usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0u) maker.flags |= DkImageFlags_UsageLoadStore;
    // vkCmdBlitImage runs on the 2D engine, which only takes images made for
    // it; any colour image may be blitted.
    if ((info->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0u && info->format != VK_FORMAT_BC7_UNORM_BLOCK)
        maker.flags |= DkImageFlags_Usage2DEngine;
    dkImageLayoutInitialize(&result->layout, &maker);
    *image = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage image, const VkAllocationCallbacks *) { delete image; }

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice, VkImage image, VkMemoryRequirements *requirements) {
    requirements->size = dkImageLayoutGetSize(&image->layout);
    requirements->alignment = dkImageLayoutGetAlignment(&image->layout);
    requirements->memoryTypeBits = 2u;
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    dkImageInitialize(&image->image, &image->layout, memory->block, static_cast<std::uint32_t>(offset));
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo *info, const VkAllocationCallbacks *,
                                                VkImageView *view) {
    auto *result = new VkImageView_T;
    result->image = info->image;
    dkImageViewDefaults(&result->view, &info->image->image);
    result->view.type = info->image->multisampled ? DkImageType_2DMS : DkImageType_2D;
    if (const FormatInfo *format = format_info(info->format); format != nullptr) result->view.format = format->dk;
    result->view.mipLevelOffset = static_cast<std::uint8_t>(info->subresourceRange.baseMipLevel);
    const std::uint32_t levels = info->subresourceRange.levelCount == VK_REMAINING_MIP_LEVELS
                                     ? info->image->mips - info->subresourceRange.baseMipLevel
                                     : info->subresourceRange.levelCount;
    result->view.mipLevelCount = static_cast<std::uint8_t>(levels);
    const VkComponentSwizzle swizzles[4] = {info->components.r, info->components.g, info->components.b, info->components.a};
    for (int i = 0; i < 4; ++i) {
        switch (swizzles[i]) {
        case VK_COMPONENT_SWIZZLE_ZERO: result->view.swizzle[i] = DkImageSwizzle_Zero; break;
        case VK_COMPONENT_SWIZZLE_ONE: result->view.swizzle[i] = DkImageSwizzle_One; break;
        case VK_COMPONENT_SWIZZLE_R: result->view.swizzle[i] = DkImageSwizzle_Red; break;
        case VK_COMPONENT_SWIZZLE_G: result->view.swizzle[i] = DkImageSwizzle_Green; break;
        case VK_COMPONENT_SWIZZLE_B: result->view.swizzle[i] = DkImageSwizzle_Blue; break;
        case VK_COMPONENT_SWIZZLE_A: result->view.swizzle[i] = DkImageSwizzle_Alpha; break;
        default: break;  // identity
        }
    }
    {
        std::lock_guard lock(g.mutex);
        result->id = g.image_slots.take();
    }
    if (!info->image->format->depth) write_image_descriptor(result->id, result->view);
    *view = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView view, const VkAllocationCallbacks *) {
    if (view == nullptr) return;
    {
        std::lock_guard lock(g.mutex);
        g.image_slots.give(view->id);
    }
    delete view;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo *info, const VkAllocationCallbacks *,
                                              VkSampler *sampler) {
    DkSampler state;
    dkSamplerDefaults(&state);
    state.minFilter = info->minFilter == VK_FILTER_LINEAR ? DkFilter_Linear : DkFilter_Nearest;
    state.magFilter = info->magFilter == VK_FILTER_LINEAR ? DkFilter_Linear : DkFilter_Nearest;
    state.mipFilter = info->mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR ? DkMipFilter_Linear : DkMipFilter_Nearest;
    const VkSamplerAddressMode modes[3] = {info->addressModeU, info->addressModeV, info->addressModeW};
    for (int i = 0; i < 3; ++i) {
        switch (modes[i]) {
        case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE: state.wrapMode[i] = DkWrapMode_ClampToEdge; break;
        case VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT: state.wrapMode[i] = DkWrapMode_MirroredRepeat; break;
        case VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER: state.wrapMode[i] = DkWrapMode_ClampToBorder; break;
        default: state.wrapMode[i] = DkWrapMode_Repeat; break;
        }
    }
    state.lodClampMin = info->minLod;
    state.lodClampMax = info->maxLod;
    state.lodBias = info->mipLodBias;
    state.maxAnisotropy = info->anisotropyEnable ? std::clamp(info->maxAnisotropy, 1.0f, 16.0f) : 1.0f;
    auto *result = new VkSampler_T;
    {
        std::lock_guard lock(g.mutex);
        result->id = g.sampler_slots.take();
    }
    write_sampler_descriptor(result->id, state);
    *sampler = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler sampler, const VkAllocationCallbacks *) {
    if (sampler == nullptr) return;
    {
        std::lock_guard lock(g.mutex);
        g.sampler_slots.give(sampler->id);
    }
    delete sampler;
}

// ---------------------------------------------------------------------------
// Shaders and pipelines.

VKAPI_ATTR VkResult VKAPI_CALL vkCreateShaderModule(VkDevice, const VkShaderModuleCreateInfo *info, const VkAllocationCallbacks *,
                                                   VkShaderModule *module) {
    const auto *words = info->pCode;
    if (info->codeSize < 8u || words[0] != kShaderMagic) {
        std::printf("[deko3d] a shader module that is not a deko3d binary (SPIR-V?) was refused\n");
        return VK_ERROR_INVALID_SHADER_NV;
    }
    auto *result = new VkShaderModule_T;
    const std::uint32_t count = words[1];
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(words);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t constant = words[2 + i * 3], offset = words[3 + i * 3], size = words[4 + i * 3];
        std::lock_guard lock(g.mutex);
        const std::uint32_t at = align_up(g.code_used, DK_SHADER_CODE_ALIGNMENT);
        if (at + size + DK_SHADER_CODE_UNUSABLE_SIZE > kCodeSize) {
            std::printf("[deko3d] out of shader code memory\n");
            delete result;
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        std::memcpy(static_cast<std::uint8_t *>(dkMemBlockGetCpuAddr(g.code)) + at, bytes + offset, size);
        g.code_used = at + size;
        VkShaderModule_T::Variant variant;
        variant.constant = constant;
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, g.code, at);
        dkShaderInitialize(&variant.shader, &maker);
        result->variants.push_back(variant);
    }
    *module = result;
    return VK_SUCCESS;
}

// Code memory is never reused: shaders are made once, at start-up.
VKAPI_ATTR void VKAPI_CALL vkDestroyShaderModule(VkDevice, VkShaderModule, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo *, const VkAllocationCallbacks *,
                                                    VkPipelineCache *cache) {
    *cache = new VkPipelineCache_T;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineCache(VkDevice, VkPipelineCache cache, const VkAllocationCallbacks *) { delete cache; }

VKAPI_ATTR VkResult VKAPI_CALL vkGetPipelineCacheData(VkDevice, VkPipelineCache, size_t *size, void *) {
    *size = 0u;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo *info,
                                                          const VkAllocationCallbacks *, VkDescriptorSetLayout *layout) {
    auto *result = new VkDescriptorSetLayout_T;
    result->bindings.assign(info->pBindings, info->pBindings + info->bindingCount);
    *layout = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout layout, const VkAllocationCallbacks *) {
    delete layout;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo *, const VkAllocationCallbacks *,
                                                     VkPipelineLayout *layout) {
    *layout = new VkPipelineLayout_T;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout layout, const VkAllocationCallbacks *) {
    delete layout;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice, VkPipelineCache, uint32_t count,
                                                        const VkGraphicsPipelineCreateInfo *infos, const VkAllocationCallbacks *,
                                                        VkPipeline *pipelines) {
    for (std::uint32_t p = 0; p < count; ++p) {
        const VkGraphicsPipelineCreateInfo &info = infos[p];
        auto *result = new VkPipeline_T;
        for (std::uint32_t s = 0; s < info.stageCount; ++s) {
            const VkPipelineShaderStageCreateInfo &stage = info.pStages[s];
            const DkShader *shader = stage.module->pick(stage.pSpecializationInfo);
            result->shaders[stage.stage == VK_SHADER_STAGE_VERTEX_BIT ? 0 : 1] = shader;
        }
        // Vertex input: attributes by location, unused locations fixed.
        const VkPipelineVertexInputStateCreateInfo *input = info.pVertexInputState;
        if (input != nullptr) {
            std::uint32_t locations = 0u;
            for (std::uint32_t a = 0; a < input->vertexAttributeDescriptionCount; ++a)
                locations = std::max(locations, input->pVertexAttributeDescriptions[a].location + 1u);
            result->attribs.resize(locations);
            for (DkVtxAttribState &attrib : result->attribs) {
                std::memset(&attrib, 0, sizeof(attrib));
                attrib.isFixed = 1;
                attrib.size = DkVtxAttribSize_1x32;
                attrib.type = DkVtxAttribType_Float;
            }
            for (std::uint32_t a = 0; a < input->vertexAttributeDescriptionCount; ++a) {
                const VkVertexInputAttributeDescription &d = input->pVertexAttributeDescriptions[a];
                DkVtxAttribState &attrib = result->attribs[d.location];
                attrib.isFixed = 0;
                attrib.bufferId = d.binding;
                attrib.offset = d.offset;
                if (!vertex_format(d.format, attrib)) warn_once("vertex format");
            }
            std::uint32_t bindings = 0u;
            for (std::uint32_t b = 0; b < input->vertexBindingDescriptionCount; ++b)
                bindings = std::max(bindings, input->pVertexBindingDescriptions[b].binding + 1u);
            result->buffers.assign(bindings, DkVtxBufferState{0u, 0u});
            for (std::uint32_t b = 0; b < input->vertexBindingDescriptionCount; ++b) {
                const VkVertexInputBindingDescription &d = input->pVertexBindingDescriptions[b];
                result->buffers[d.binding] = DkVtxBufferState{d.stride, d.inputRate == VK_VERTEX_INPUT_RATE_INSTANCE ? 1u : 0u};
            }
        }
        if (info.pInputAssemblyState != nullptr &&
            info.pInputAssemblyState->topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST) {
            switch (info.pInputAssemblyState->topology) {
            case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: result->primitive = DkPrimitive_TriangleStrip; break;
            case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN: result->primitive = DkPrimitive_TriangleFan; break;
            case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: result->primitive = DkPrimitive_Lines; break;
            case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: result->primitive = DkPrimitive_LineStrip; break;
            case VK_PRIMITIVE_TOPOLOGY_POINT_LIST: result->primitive = DkPrimitive_Points; break;
            default: warn_once("topology"); break;
            }
        }
        dkRasterizerStateDefaults(&result->rasterizer);
        // Vulkan's flat inputs come from a primitive's first vertex.
        result->rasterizer.provokingVertex = DkProvokingVertex_First;
        if (const VkPipelineRasterizationStateCreateInfo *r = info.pRasterizationState; r != nullptr) {
            result->rasterizer.cullMode = static_cast<DkFace>(r->cullMode & 3u);
            // Both libraries name a winding as it looks on the screen, however
            // the viewport got it there, so it is passed on as given.
            // SWITCH_FLIP_WINDING=1 turns it over, as this layer once did: the
            // console then showed the inside of every model and no highway.
            static const bool flip_winding = std::getenv("SWITCH_FLIP_WINDING") != nullptr;
            const bool clockwise = (r->frontFace == VK_FRONT_FACE_CLOCKWISE) != flip_winding;
            result->rasterizer.frontFace = clockwise ? DkFrontFace_CW : DkFrontFace_CCW;
            result->rasterizer.depthClampEnable = r->depthClampEnable ? 1u : 0u;
            if (r->depthBiasEnable) warn_once("depth bias");
        }
        dkMultisampleStateDefaults(&result->multisample);
        if (const VkPipelineMultisampleStateCreateInfo *m = info.pMultisampleState; m != nullptr) {
            result->multisample.mode = ms_mode(m->rasterizationSamples);
            result->multisample.rasterizerMode = result->multisample.mode;
            result->multisample.alphaToCoverageEnable = m->alphaToCoverageEnable ? 1u : 0u;
        }
        dkColorStateDefaults(&result->color);
        dkColorWriteStateDefaults(&result->color_write);
        if (const VkPipelineColorBlendStateCreateInfo *c = info.pColorBlendState; c != nullptr) {
            if (c->logicOpEnable) warn_once("logic op");
            result->blends.resize(c->attachmentCount);
            for (std::uint32_t a = 0; a < c->attachmentCount; ++a) {
                const VkPipelineColorBlendAttachmentState &s = c->pAttachments[a];
                dkColorStateSetBlendEnable(&result->color, a, s.blendEnable == VK_TRUE);
                dkColorWriteStateSetMask(&result->color_write, a, s.colorWriteMask & 0xFu);
                DkBlendState &blend = result->blends[a];
                dkBlendStateDefaults(&blend);
                dkBlendStateSetOps(&blend, blend_op(s.colorBlendOp), blend_op(s.alphaBlendOp));
                dkBlendStateSetFactors(&blend, blend_factor(s.srcColorBlendFactor), blend_factor(s.dstColorBlendFactor),
                                       blend_factor(s.srcAlphaBlendFactor), blend_factor(s.dstAlphaBlendFactor));
            }
            std::memcpy(result->blend_constants, c->blendConstants, sizeof(result->blend_constants));
        }
        dkDepthStencilStateDefaults(&result->depth_stencil);
        if (const VkPipelineDepthStencilStateCreateInfo *d = info.pDepthStencilState; d != nullptr) {
            result->depth_stencil.depthTestEnable = d->depthTestEnable ? 1u : 0u;
            result->depth_stencil.depthWriteEnable = d->depthWriteEnable ? 1u : 0u;
            result->depth_stencil.depthCompareOp = compare_op(d->depthCompareOp);
            if (d->stencilTestEnable) warn_once("stencil test");
        } else {
            result->depth_stencil.depthTestEnable = 0u;
            result->depth_stencil.depthWriteEnable = 0u;
        }
        if (const VkPipelineDynamicStateCreateInfo *dyn = info.pDynamicState; dyn != nullptr) {
            for (std::uint32_t i = 0; i < dyn->dynamicStateCount; ++i) {
                switch (dyn->pDynamicStates[i]) {
                case VK_DYNAMIC_STATE_VIEWPORT: result->dynamic_viewport = true; break;
                case VK_DYNAMIC_STATE_SCISSOR: result->dynamic_scissor = true; break;
                case VK_DYNAMIC_STATE_BLEND_CONSTANTS: result->dynamic_blend = true; break;
                default: warn_once("dynamic state"); break;
                }
            }
        }
        if (const VkPipelineViewportStateCreateInfo *v = info.pViewportState; v != nullptr) {
            if (!result->dynamic_viewport && v->pViewports != nullptr && v->viewportCount > 0u) {
                result->viewport = v->pViewports[0];
                result->has_viewport = true;
            }
            if (!result->dynamic_scissor && v->pScissors != nullptr && v->scissorCount > 0u) {
                result->scissor = v->pScissors[0];
                result->has_scissor = true;
            }
        }
        pipelines[p] = result;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyPipeline(VkDevice, VkPipeline pipeline, const VkAllocationCallbacks *) { delete pipeline; }

// ---------------------------------------------------------------------------
// Descriptors.

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo *, const VkAllocationCallbacks *,
                                                     VkDescriptorPool *pool) {
    *pool = new VkDescriptorPool_T;
    return VK_SUCCESS;
}

// Sets are freed one by one; a pool destroyed with sets in it leaks them.
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool pool, const VkAllocationCallbacks *) { delete pool; }

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo *info, VkDescriptorSet *sets) {
    for (std::uint32_t i = 0; i < info->descriptorSetCount; ++i) {
        auto *result = new VkDescriptorSet_T;
        std::uint32_t size = 0u;
        for (const VkDescriptorSetLayoutBinding &binding : info->pSetLayouts[i]->bindings)
            size = std::max(size, binding.binding + 1u);
        result->slots.resize(size);
        for (const VkDescriptorSetLayoutBinding &binding : info->pSetLayouts[i]->bindings)
            result->slots[binding.binding].type = binding.descriptorType;
        sets[i] = result;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkFreeDescriptorSets(VkDevice, VkDescriptorPool, uint32_t count, const VkDescriptorSet *sets) {
    for (std::uint32_t i = 0; i < count; ++i) delete sets[i];
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, uint32_t count, const VkWriteDescriptorSet *writes, uint32_t copies,
                                                 const VkCopyDescriptorSet *) {
    if (copies != 0u) warn_once("descriptor copies");
    for (std::uint32_t w = 0; w < count; ++w) {
        const VkWriteDescriptorSet &write = writes[w];
        for (std::uint32_t i = 0; i < write.descriptorCount; ++i) {
            const std::uint32_t binding = write.dstBinding + write.dstArrayElement + i;
            if (binding >= write.dstSet->slots.size()) write.dstSet->slots.resize(binding + 1u);
            DescriptorSlot &slot = write.dstSet->slots[binding];
            slot.type = write.descriptorType;
            switch (write.descriptorType) {
            case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
            case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
            case VK_DESCRIPTOR_TYPE_SAMPLER: {
                const VkDescriptorImageInfo &image = write.pImageInfo[i];
                if (image.imageView != nullptr && write.descriptorType != VK_DESCRIPTOR_TYPE_SAMPLER) {
                    slot.image = image.imageView->id;
                    slot.has_image = true;
                }
                if (image.sampler != nullptr && write.descriptorType != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) {
                    slot.sampler = image.sampler->id;
                    slot.has_sampler = true;
                }
                break;
            }
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: {
                const VkDescriptorBufferInfo &buffer = write.pBufferInfo[i];
                slot.address = buffer.buffer->address() + buffer.offset;
                slot.range = static_cast<std::uint32_t>(buffer.range == VK_WHOLE_SIZE ? buffer.buffer->size - buffer.offset
                                                                                      : buffer.range);
                break;
            }
            default: warn_once("descriptor type"); break;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Render passes and framebuffers.

VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass(VkDevice, const VkRenderPassCreateInfo *info, const VkAllocationCallbacks *,
                                                 VkRenderPass *pass) {
    auto *result = new VkRenderPass_T;
    result->attachments.assign(info->pAttachments, info->pAttachments + info->attachmentCount);
    if (info->subpassCount > 1u) warn_once("render pass with several subpasses");
    if (info->subpassCount > 0u) {
        const VkSubpassDescription &subpass = info->pSubpasses[0];
        for (std::uint32_t i = 0; i < subpass.colorAttachmentCount; ++i) {
            result->colors.push_back(subpass.pColorAttachments[i].attachment);
            result->resolves.push_back(subpass.pResolveAttachments != nullptr ? subpass.pResolveAttachments[i].attachment
                                                                              : VK_ATTACHMENT_UNUSED);
        }
        if (subpass.pDepthStencilAttachment != nullptr) result->depth = subpass.pDepthStencilAttachment->attachment;
    }
    *pass = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyRenderPass(VkDevice, VkRenderPass pass, const VkAllocationCallbacks *) { delete pass; }

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(VkDevice, const VkFramebufferCreateInfo *info, const VkAllocationCallbacks *,
                                                  VkFramebuffer *framebuffer) {
    auto *result = new VkFramebuffer_T;
    result->views.assign(info->pAttachments, info->pAttachments + info->attachmentCount);
    result->width = info->width;
    result->height = info->height;
    *framebuffer = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyFramebuffer(VkDevice, VkFramebuffer framebuffer, const VkAllocationCallbacks *) {
    delete framebuffer;
}

// ---------------------------------------------------------------------------
// Command buffers.

VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo *, const VkAllocationCallbacks *,
                                                  VkCommandPool *pool) {
    *pool = new VkCommandPool_T;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice, VkCommandPool pool, const VkAllocationCallbacks *) { delete pool; }

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo *info,
                                                       VkCommandBuffer *buffers) {
    for (std::uint32_t i = 0; i < info->commandBufferCount; ++i) {
        auto *result = new VkCommandBuffer_T;
        DkCmdBufMaker maker;
        dkCmdBufMakerDefaults(&maker, g.device);
        maker.userData = result;
        maker.cbAddMem = &add_command_memory;
        result->cmd = dkCmdBufCreate(&maker);
        result->chunks.push_back(make_block(kCmdChunk, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached));
        result->uniforms = make_block(DK_MEMBLOCK_ALIGNMENT, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        buffers[i] = result;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(VkDevice, VkCommandPool, uint32_t count, const VkCommandBuffer *buffers) {
    for (std::uint32_t i = 0; i < count; ++i) {
        VkCommandBuffer_T *buffer = buffers[i];
        if (buffer == nullptr) continue;
        dkCmdBufDestroy(buffer->cmd);
        for (DkMemBlock chunk : buffer->chunks) dkMemBlockDestroy(chunk);
        dkMemBlockDestroy(buffer->uniforms);
        delete buffer;
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandPool(VkDevice, VkCommandPool, VkCommandPoolResetFlags) { return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandBuffer(VkCommandBuffer, VkCommandBufferResetFlags) { return VK_SUCCESS; }

static void bind_own_uniforms(VkCommandBuffer cb) {
    for (DkStage stage : {DkStage_Vertex, DkStage_Fragment}) {
        dkCmdBufBindUniformBuffer(cb->cmd, stage, kPushBinding, cb->push_address(), 0x100u);
        dkCmdBufBindUniformBuffer(cb->cmd, stage, kDrawBinding, cb->draw_address(), 0x100u);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *) {
    dkCmdBufClear(cb->cmd);
    cb->lists.clear();
    cb->passes_in_list = 0u;
    cb->chunk = 0u;
    dkCmdBufAddMemory(cb->cmd, cb->chunks[0], 0u, kCmdChunk);
    cb->pipeline = nullptr;
    cb->first_instance = ~0u;
    cb->has_separate_sampler = false;
    cb->sampled_images.clear();
    cb->has_scissor = false;
    cb->pass = nullptr;
    // SWITCH_NO_TILED_CACHE_FROM=N: from the Nth shown picture on, the GPU
    // draws straight to memory instead of through its on-chip tile cache.
    static const long no_tiled_from = [] {
        const char *v = std::getenv("SWITCH_NO_TILED_CACHE_FROM");
        return v != nullptr ? std::strtol(v, nullptr, 10) : -1L;
    }();
    static bool tiled_off = false;
    if ((no_tiled_from >= 0 && static_cast<long>(g.presents) >= no_tiled_from) || experiment() == 4) {
        static bool said = false;
        if (!said) {
            said = true;
            std::printf("[deko3d] tile cache off from picture %ld\n", no_tiled_from);
            std::fflush(stdout);
        }
        dkCmdBufTiledCacheOp(cb->cmd, DkTiledCacheOp_Disable);
        tiled_off = true;
    } else if (tiled_off) {
        dkCmdBufTiledCacheOp(cb->cmd, DkTiledCacheOp_Enable);
        tiled_off = false;
    }
    dkCmdBufBindImageDescriptorSet(cb->cmd, image_descriptors(), kImageSlots);
    dkCmdBufBindSamplerDescriptorSet(cb->cmd, sampler_descriptors(), kSamplerSlots);
    // Every sample of a multisampled target is written, whatever the GPU's
    // mask was left at.
    dkCmdBufSetSampleMask(cb->cmd, 0xFFFFu);
    dkCmdBufBarrier(cb->cmd, DkBarrier_None, DkInvalidateFlags_Descriptors | DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_L2Cache);
    bind_own_uniforms(cb);
    return VK_SUCCESS;
}

// Secondary command buffers: their lists go between this one's, so what they
// left bound is what follows them starts from.
VKAPI_ATTR void VKAPI_CALL vkCmdExecuteCommands(VkCommandBuffer cb, uint32_t count, const VkCommandBuffer *others) {
    if (const DkCmdList list = dkCmdBufFinishList(cb->cmd); list != 0u) cb->lists.push_back(list);
    for (std::uint32_t i = 0; i < count; ++i)
        cb->lists.insert(cb->lists.end(), others[i]->lists.begin(), others[i]->lists.end());
    cb->passes_in_list = 0u;
    cb->pipeline = nullptr;
    cb->first_instance = ~0u;
    cb->has_separate_sampler = false;
    cb->sampled_images.clear();
    cb->has_scissor = false;
    bind_own_uniforms(cb);
}

VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer cb) {
    cb->lists.push_back(dkCmdBufFinishList(cb->cmd));
    // The largest command buffer so far, in pieces of command memory.
    static std::uint32_t largest = 1u;
    if (cb->chunk + 1u > largest) {
        largest = static_cast<std::uint32_t>(cb->chunk) + 1u;
        std::printf("[deko3d] a command buffer of %u pieces\n", largest);
        std::fflush(stdout);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkCmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo *info, VkSubpassContents) {
    VkRenderPass_T *pass = info->renderPass;
    VkFramebuffer_T *framebuffer = info->framebuffer;
    cb->pass = pass;
    cb->framebuffer = framebuffer;
    DkImageView const *colors[DK_MAX_RENDER_TARGETS]{};
    std::uint32_t color_count = 0u;
    for (std::uint32_t attachment : pass->colors)
        colors[color_count++] = attachment != VK_ATTACHMENT_UNUSED ? &framebuffer->views[attachment]->view : nullptr;
    DkImageView const *depth = pass->depth != VK_ATTACHMENT_UNUSED ? &framebuffer->views[pass->depth]->view : nullptr;
    if (experiment() == 5)
        dkCmdBufBarrier(cb->cmd, DkBarrier_Full,
                        DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_Descriptors |
                            DkInvalidateFlags_L2Cache | DkInvalidateFlags_Zcull);
    dkCmdBufBindRenderTargets(cb->cmd, colors, color_count, depth);
    // SWITCH_TRACE_TARGETS=1: each new pair of colour and depth pictures the
    // first time it is drawn into, with how each is laid out.
    static const bool trace_targets = std::getenv("SWITCH_TRACE_TARGETS") != nullptr;
    if (trace_targets) {
        static std::vector<VkFramebuffer_T *> seen;
        if (std::find(seen.begin(), seen.end(), framebuffer) == seen.end() && seen.size() < 200u) {
            seen.push_back(framebuffer);
            const auto describe = [](const char *what, VkImageView_T *view) {
                if (view == nullptr) {
                    std::printf(" %s none", what);
                    return;
                }
                const VkImage_T *image = view->image;
                std::printf(" %s %ux%u fmt %d%s size 0x%llx align 0x%x", what, image->width, image->height,
                            static_cast<int>(image->format->vk), image->multisampled ? " MSAA" : "",
                            static_cast<unsigned long long>(dkImageLayoutGetSize(&image->layout)),
                            dkImageLayoutGetAlignment(&image->layout));
            };
            std::printf("[deko3d] targets #%u %ux%u area %ux%u:", static_cast<unsigned>(seen.size()), framebuffer->width,
                        framebuffer->height, info->renderArea.extent.width, info->renderArea.extent.height);
            for (std::uint32_t attachment : pass->colors)
                describe("colour", attachment != VK_ATTACHMENT_UNUSED ? framebuffer->views[attachment] : nullptr);
            describe("depth", pass->depth != VK_ATTACHMENT_UNUSED ? framebuffer->views[pass->depth] : nullptr);
            std::printf("\n");
            std::fflush(stdout);
        }
    }
    const VkRect2D &area = info->renderArea;
    set_scissor_only(cb, static_cast<std::uint32_t>(area.offset.x), static_cast<std::uint32_t>(area.offset.y), area.extent.width,
                     area.extent.height);
    for (std::uint32_t i = 0; i < color_count; ++i) {
        const std::uint32_t attachment = pass->colors[i];
        if (attachment == VK_ATTACHMENT_UNUSED || pass->attachments[attachment].loadOp != VK_ATTACHMENT_LOAD_OP_CLEAR) continue;
        const float *c = info->pClearValues[attachment].color.float32;
        dkCmdBufClearColorFloat(cb->cmd, i, DkColorMask_RGBA, c[0], c[1], c[2], c[3]);
    }
    if (pass->depth != VK_ATTACHMENT_UNUSED) {
        const VkAttachmentDescription &d = pass->attachments[pass->depth];
        const bool clear_depth = d.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR;
        const bool clear_stencil = d.stencilLoadOp == VK_ATTACHMENT_LOAD_OP_CLEAR;
        if (clear_depth || clear_stencil) {
            const VkClearDepthStencilValue &v = info->pClearValues[pass->depth].depthStencil;
            dkCmdBufClearDepthStencil(cb->cmd, clear_depth, v.depth, clear_stencil ? 0xFFu : 0u, static_cast<std::uint8_t>(v.stencil));
        }
    }
    restore_scissor(cb);
}

VKAPI_ATTR void VKAPI_CALL vkCmdEndRenderPass(VkCommandBuffer cb) {
    VkRenderPass_T *pass = cb->pass;
    if (pass != nullptr) {
        bool resolved = false;
        for (std::size_t i = 0; i < pass->colors.size(); ++i) {
            const std::uint32_t source = pass->colors[i], target = pass->resolves[i];
            if (source == VK_ATTACHMENT_UNUSED || target == VK_ATTACHMENT_UNUSED) continue;
            if (!resolved) dkCmdBufBarrier(cb->cmd, DkBarrier_Fragments, 0u);
            resolved = true;
            dkCmdBufResolveImage(cb->cmd, &cb->framebuffer->views[source]->view, &cb->framebuffer->views[target]->view);
        }
    }
    dkCmdBufBarrier(cb->cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
    cb->pass = nullptr;
    // A frame of many render passes goes to the GPU in parts: one list of
    // 130 passes was refused at submission in Ryujinx. The GPU keeps its
    // state from one list to the next. SWITCH_SPLIT_PASSES=0 keeps one list.
    static const std::uint32_t split = [] {
        const char *value = std::getenv("SWITCH_SPLIT_PASSES");
        return value != nullptr ? static_cast<std::uint32_t>(std::strtoul(value, nullptr, 10)) : 16u;
    }();
    const int variant = experiment();
    const std::uint32_t every = variant == 2 ? 0u : variant == 3 ? 1u : split;
    if (every != 0u && ++cb->passes_in_list >= every) {
        cb->lists.push_back(dkCmdBufFinishList(cb->cmd));
        cb->passes_in_list = 0u;
    }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint, VkPipeline pipeline) {
    cb->pipeline = pipeline;
    DkShader const *shaders[2] = {pipeline->shaders[0], pipeline->shaders[1]};
    const std::uint32_t shader_count = shaders[1] != nullptr ? 2u : 1u;
    dkCmdBufBindShaders(cb->cmd, DkStageFlag_GraphicsMask, shaders, shader_count);
    const int variant = experiment();
    dkCmdBufBindRasterizerState(cb->cmd, &pipeline->rasterizer);
    dkCmdBufBindMultisampleState(cb->cmd, &pipeline->multisample);
    dkCmdBufBindColorState(cb->cmd, &pipeline->color);
    dkCmdBufBindColorWriteState(cb->cmd, &pipeline->color_write);
    if (!pipeline->blends.empty())
        dkCmdBufBindBlendStates(cb->cmd, 0u, pipeline->blends.data(), static_cast<std::uint32_t>(pipeline->blends.size()));
    if (variant == 6) {
        DkDepthStencilState depth = pipeline->depth_stencil;
        depth.depthTestEnable = 0u;
        dkCmdBufBindDepthStencilState(cb->cmd, &depth);
    } else {
        dkCmdBufBindDepthStencilState(cb->cmd, &pipeline->depth_stencil);
    }
    if (!pipeline->attribs.empty())
        dkCmdBufBindVtxAttribState(cb->cmd, pipeline->attribs.data(), static_cast<std::uint32_t>(pipeline->attribs.size()));
    dkCmdBufBindVtxBufferState(cb->cmd, pipeline->buffers.empty() ? nullptr : pipeline->buffers.data(),
                               static_cast<std::uint32_t>(pipeline->buffers.size()));
    if (!pipeline->dynamic_blend) {
        const float *c = pipeline->blend_constants;
        dkCmdBufSetBlendConst(cb->cmd, c[0], c[1], c[2], c[3]);
    }
    if (pipeline->has_viewport) apply_viewport(cb, pipeline->viewport);
    if (pipeline->has_scissor) apply_scissor(cb, pipeline->scissor);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer cb, VkPipelineBindPoint, VkPipelineLayout, uint32_t first,
                                                  uint32_t count, const VkDescriptorSet *sets, uint32_t dynamic_count,
                                                  const uint32_t *dynamic_offsets) {
    std::uint32_t dynamic = 0u;
    bool sampler_changed = false;
    // Separate samplers first, so the sampled images of the same call pair with them.
    for (std::uint32_t s = 0; s < count; ++s)
        for (const DescriptorSlot &slot : sets[s]->slots)
            if (slot.type == VK_DESCRIPTOR_TYPE_SAMPLER && slot.has_sampler) {
                cb->separate_sampler = slot.sampler;
                cb->has_separate_sampler = true;
                sampler_changed = true;
            }
    for (std::uint32_t s = 0; s < count; ++s) {
        const std::uint32_t set = first + s;
        const auto &slots = sets[s]->slots;
        for (std::uint32_t b = 0; b < slots.size(); ++b) {
            const DescriptorSlot &slot = slots[b];
            const std::uint32_t binding = set * kSetStride + b;
            switch (slot.type) {
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC: {
                DkGpuAddr address = slot.address;
                if (slot.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC && dynamic < dynamic_count)
                    address += dynamic_offsets[dynamic++];
                const std::uint32_t size = align_up(std::min<std::uint32_t>(slot.range, DK_UNIFORM_BUF_MAX_SIZE), 0x10u);
                for (DkStage stage : {DkStage_Vertex, DkStage_Fragment})
                    dkCmdBufBindUniformBuffer(cb->cmd, stage, binding, address, size);
                break;
            }
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: {
                DkGpuAddr address = slot.address;
                if (slot.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC && dynamic < dynamic_count)
                    address += dynamic_offsets[dynamic++];
                for (DkStage stage : {DkStage_Vertex, DkStage_Fragment})
                    dkCmdBufBindStorageBuffer(cb->cmd, stage, binding, address, slot.range);
                break;
            }
            case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
                if (slot.has_image && slot.has_sampler) bind_texture(cb, binding, dkMakeTextureHandle(slot.image, slot.sampler));
                break;
            case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
                if (slot.has_image) {
                    auto it = std::find_if(cb->sampled_images.begin(), cb->sampled_images.end(),
                                           [&](const auto &entry) { return entry.first == binding; });
                    if (it != cb->sampled_images.end()) it->second = slot.image;
                    else cb->sampled_images.emplace_back(binding, slot.image);
                    if (cb->has_separate_sampler) bind_texture(cb, binding, dkMakeTextureHandle(slot.image, cb->separate_sampler));
                }
                break;
            default: break;
            }
        }
    }
    if (sampler_changed)
        for (const auto &[binding, image] : cb->sampled_images)
            bind_texture(cb, binding, dkMakeTextureHandle(image, cb->separate_sampler));
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout, VkShaderStageFlags, uint32_t offset,
                                             uint32_t size, const void *data) {
    dkCmdBufPushConstants(cb->cmd, cb->push_address(), 0x100u, offset, size, data);
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(VkCommandBuffer cb, uint32_t, uint32_t count, const VkViewport *viewports) {
    if (count > 0u) apply_viewport(cb, viewports[0]);
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(VkCommandBuffer cb, uint32_t, uint32_t count, const VkRect2D *scissors) {
    if (count > 0u) apply_scissor(cb, scissors[0]);
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetBlendConstants(VkCommandBuffer cb, const float constants[4]) {
    dkCmdBufSetBlendConst(cb->cmd, constants[0], constants[1], constants[2], constants[3]);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkBuffer *buffers,
                                                 const VkDeviceSize *offsets) {
    DkBufExtents extents[DK_MAX_VERTEX_BUFFERS];
    count = std::min<std::uint32_t>(count, DK_MAX_VERTEX_BUFFERS);
    for (std::uint32_t i = 0; i < count; ++i) {
        extents[i].addr = buffers[i]->address() + offsets[i];
        extents[i].size = static_cast<std::uint32_t>(buffers[i]->size - offsets[i]);
    }
    dkCmdBufBindVtxBuffers(cb->cmd, first, extents, count);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer(VkCommandBuffer cb, VkBuffer buffer, VkDeviceSize offset, VkIndexType type) {
    dkCmdBufBindIdxBuffer(cb->cmd, type == VK_INDEX_TYPE_UINT32 ? DkIdxFormat_Uint32 : DkIdxFormat_Uint16,
                          buffer->address() + offset);
}

static void set_first_instance(VkCommandBuffer_T *cb, std::uint32_t first_instance) {
    if (cb->first_instance == first_instance) return;
    cb->first_instance = first_instance;
    dkCmdBufPushConstants(cb->cmd, cb->draw_address(), 0x100u, 0u, 4u, &first_instance);
}

VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer cb, uint32_t vertices, uint32_t instances, uint32_t first_vertex,
                                    uint32_t first_instance) {
    if (cb->pipeline == nullptr) return;
    set_first_instance(cb, first_instance);
    dkCmdBufDraw(cb->cmd, cb->pipeline->primitive, vertices, instances, first_vertex, first_instance);
}

VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexed(VkCommandBuffer cb, uint32_t indices, uint32_t instances, uint32_t first_index,
                                           int32_t vertex_offset, uint32_t first_instance) {
    if (cb->pipeline == nullptr) return;
    set_first_instance(cb, first_instance);
    dkCmdBufDrawIndexed(cb->cmd, cb->pipeline->primitive, indices, instances, first_index, vertex_offset, first_instance);
}

VKAPI_ATTR void VKAPI_CALL vkCmdClearAttachments(VkCommandBuffer cb, uint32_t count, const VkClearAttachment *attachments,
                                                uint32_t rect_count, const VkClearRect *rects) {
    for (std::uint32_t r = 0; r < rect_count; ++r) {
        const VkRect2D &rect = rects[r].rect;
        set_scissor_only(cb, static_cast<std::uint32_t>(rect.offset.x), static_cast<std::uint32_t>(rect.offset.y), rect.extent.width,
                         rect.extent.height);
        for (std::uint32_t a = 0; a < count; ++a) {
            const VkClearAttachment &attachment = attachments[a];
            if ((attachment.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) != 0u) {
                const float *c = attachment.clearValue.color.float32;
                dkCmdBufClearColorFloat(cb->cmd, attachment.colorAttachment, DkColorMask_RGBA, c[0], c[1], c[2], c[3]);
            }
            const bool depth = (attachment.aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT) != 0u;
            const bool stencil = (attachment.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u;
            if (depth || stencil)
                dkCmdBufClearDepthStencil(cb->cmd, depth, attachment.clearValue.depthStencil.depth, stencil ? 0xFFu : 0u,
                                          static_cast<std::uint8_t>(attachment.clearValue.depthStencil.stencil));
        }
    }
    restore_scissor(cb);
}

VKAPI_ATTR void VKAPI_CALL vkCmdClearColorImage(VkCommandBuffer cb, VkImage image, VkImageLayout, const VkClearColorValue *color,
                                               uint32_t, const VkImageSubresourceRange *) {
    DkImageView view = view_of(image, 0u);
    dkCmdBufBindRenderTarget(cb->cmd, &view, nullptr);
    set_scissor_only(cb, 0u, 0u, image->width, image->height);
    dkCmdBufClearColorFloat(cb->cmd, 0u, DkColorMask_RGBA, color->float32[0], color->float32[1], color->float32[2],
                            color->float32[3]);
    restore_scissor(cb);
    dkCmdBufBarrier(cb->cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
}

VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags,
                                               uint32_t, const VkMemoryBarrier *, uint32_t, const VkBufferMemoryBarrier *, uint32_t,
                                               const VkImageMemoryBarrier *) {
    dkCmdBufBarrier(cb->cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_L2Cache);
}

static DkImageRect image_rect(const VkOffset3D &offset, const VkExtent3D &extent) {
    return DkImageRect{static_cast<std::uint32_t>(offset.x), static_cast<std::uint32_t>(offset.y), static_cast<std::uint32_t>(offset.z),
                       extent.width, extent.height, std::max(extent.depth, 1u)};
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer buffer, VkImage image, VkImageLayout, uint32_t count,
                                                 const VkBufferImageCopy *regions) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkBufferImageCopy &region = regions[i];
        DkImageView view = view_of(image, region.imageSubresource.mipLevel);
        if (image->format->vk == VK_FORMAT_BC7_UNORM_BLOCK) {
            // Whole blocks, one row after another (a row length of 0).
            const DkCopyBuf blocks{buffer->address() + region.bufferOffset, 0u, 0u};
            const DkImageRect rect{static_cast<std::uint32_t>(region.imageOffset.x),
                                   static_cast<std::uint32_t>(region.imageOffset.y), 0u,
                                   align_up(region.imageExtent.width, 4u), align_up(region.imageExtent.height, 4u), 1u};
            dkCmdBufCopyBufferToImage(cb->cmd, &blocks, &view, &rect, 0u);
            continue;
        }
        const std::uint32_t row = region.bufferRowLength != 0u ? region.bufferRowLength : region.imageExtent.width;
        const std::uint32_t height = region.bufferImageHeight != 0u ? region.bufferImageHeight : region.imageExtent.height;
        const DkCopyBuf source{buffer->address() + region.bufferOffset, row * image->format->bytes, height};
        const DkImageRect rect = image_rect(region.imageOffset, region.imageExtent);
        dkCmdBufCopyBufferToImage(cb->cmd, &source, &view, &rect, 0u);
    }
    after_transfer(cb);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage image, VkImageLayout, VkBuffer buffer, uint32_t count,
                                                 const VkBufferImageCopy *regions) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkBufferImageCopy &region = regions[i];
        DkImageView view = view_of(image, region.imageSubresource.mipLevel);
        if (image->format->vk == VK_FORMAT_BC7_UNORM_BLOCK) {
            const DkCopyBuf blocks{buffer->address() + region.bufferOffset, 0u, 0u};
            const DkImageRect rect{0u, 0u, 0u, align_up(region.imageExtent.width, 4u), align_up(region.imageExtent.height, 4u), 1u};
            dkCmdBufCopyImageToBuffer(cb->cmd, &view, &rect, &blocks, 0u);
            continue;
        }
        const std::uint32_t row = region.bufferRowLength != 0u ? region.bufferRowLength : region.imageExtent.width;
        const std::uint32_t height = region.bufferImageHeight != 0u ? region.bufferImageHeight : region.imageExtent.height;
        const DkCopyBuf target{buffer->address() + region.bufferOffset, row * image->format->bytes, height};
        const DkImageRect rect = image_rect(region.imageOffset, region.imageExtent);
        dkCmdBufCopyImageToBuffer(cb->cmd, &view, &rect, &target, 0u);
    }
    after_transfer(cb);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage(VkCommandBuffer cb, VkImage source, VkImageLayout, VkImage target, VkImageLayout,
                                         uint32_t count, const VkImageCopy *regions) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkImageCopy &region = regions[i];
        DkImageView from = view_of(source, region.srcSubresource.mipLevel);
        DkImageView to = view_of(target, region.dstSubresource.mipLevel);
        const DkImageRect from_rect = image_rect(region.srcOffset, region.extent);
        const DkImageRect to_rect = image_rect(region.dstOffset, region.extent);
        // On the console a copy between two colour images left the target as
        // it was (frame interpolation kept showing an old picture), while
        // blits draw. Colour copies go through the 2D engine as a one-to-one
        // blit; SWITCH_COPY_IMAGE keeps dkCmdBufCopyImage.
        static const bool use_copy = std::getenv("SWITCH_COPY_IMAGE") != nullptr;
        const bool colour = !source->format->depth && !target->format->depth && !source->multisampled &&
                            !target->multisampled;
        if (colour && !use_copy)
            dkCmdBufBlitImage(cb->cmd, &from, &from_rect, &to, &to_rect, DkBlitFlag_FilterNearest, 0u);
        else
            dkCmdBufCopyImage(cb->cmd, &from, &from_rect, &to, &to_rect, 0u);
    }
    after_transfer(cb);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(VkCommandBuffer cb, VkImage source, VkImageLayout, VkImage target, VkImageLayout,
                                         uint32_t count, const VkImageBlit *regions, VkFilter filter) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkImageBlit &region = regions[i];
        DkImageView from = view_of(source, region.srcSubresource.mipLevel);
        DkImageView to = view_of(target, region.dstSubresource.mipLevel);
        std::uint32_t flags = filter == VK_FILTER_LINEAR ? DkBlitFlag_FilterLinear : DkBlitFlag_FilterNearest;
        auto rect = [&flags](const VkOffset3D offsets[2], bool track_flip) {
            const int x0 = std::min(offsets[0].x, offsets[1].x), x1 = std::max(offsets[0].x, offsets[1].x);
            const int y0 = std::min(offsets[0].y, offsets[1].y), y1 = std::max(offsets[0].y, offsets[1].y);
            if (track_flip) {
                if ((offsets[1].x < offsets[0].x)) flags ^= DkBlitFlag_FlipX;
                if ((offsets[1].y < offsets[0].y)) flags ^= DkBlitFlag_FlipY;
            }
            return DkImageRect{static_cast<std::uint32_t>(x0), static_cast<std::uint32_t>(y0), 0u, static_cast<std::uint32_t>(x1 - x0),
                               static_cast<std::uint32_t>(y1 - y0), 1u};
        };
        const DkImageRect from_rect = rect(region.srcOffsets, true);
        const DkImageRect to_rect = rect(region.dstOffsets, true);
        dkCmdBufBlitImage(cb->cmd, &from, &from_rect, &to, &to_rect, flags, 0u);
    }
    after_transfer(cb);
}

VKAPI_ATTR void VKAPI_CALL vkCmdResolveImage(VkCommandBuffer cb, VkImage source, VkImageLayout, VkImage target, VkImageLayout,
                                            uint32_t, const VkImageResolve *) {
    DkImageView from = view_of(source, 0u);
    DkImageView to = view_of(target, 0u);
    dkCmdBufBarrier(cb->cmd, DkBarrier_Fragments, 0u);
    dkCmdBufResolveImage(cb->cmd, &from, &to);
    after_transfer(cb);
}

// ---------------------------------------------------------------------------
// Queries: timestamps only.

VKAPI_ATTR VkResult VKAPI_CALL vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo *info, const VkAllocationCallbacks *,
                                                VkQueryPool *pool) {
    auto *result = new VkQueryPool_T;
    result->count = info->queryCount;
    result->block = make_block(info->queryCount * 16u, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached | DkMemBlockFlags_ZeroFillInit);
    *pool = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice, VkQueryPool pool, const VkAllocationCallbacks *) {
    if (pool == nullptr) return;
    dkMemBlockDestroy(pool->block);
    delete pool;
}

VKAPI_ATTR void VKAPI_CALL vkCmdResetQueryPool(VkCommandBuffer, VkQueryPool, uint32_t, uint32_t) {}

VKAPI_ATTR void VKAPI_CALL vkCmdWriteTimestamp(VkCommandBuffer cb, VkPipelineStageFlagBits, VkQueryPool pool, uint32_t query) {
    dkCmdBufReportCounter(cb->cmd, DkCounter_Timestamp, dkMemBlockGetGpuAddr(pool->block) + query * 16u);
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(VkDevice, VkQueryPool pool, uint32_t first, uint32_t count, size_t, void *data,
                                                    VkDeviceSize stride, VkQueryResultFlags flags) {
    const auto *reports = static_cast<const std::uint8_t *>(dkMemBlockGetCpuAddr(pool->block));
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t timestamp = 0u;
        std::memcpy(&timestamp, reports + (first + i) * 16u + 8u, 8u);
        auto *out = static_cast<std::uint8_t *>(data) + i * stride;
        // Read after the frame's fence, so what was written is there.
        const std::uint64_t available = timestamp != 0u ? 1u : 0u;
        const bool wants_available = (flags & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) != 0u;
        if ((flags & VK_QUERY_RESULT_64_BIT) != 0u) {
            std::memcpy(out, &timestamp, 8u);
            if (wants_available) std::memcpy(out + 8u, &available, 8u);
        } else {
            const std::uint32_t low[2] = {static_cast<std::uint32_t>(timestamp), static_cast<std::uint32_t>(available)};
            std::memcpy(out, low, wants_available ? 8u : 4u);
        }
    }
    return VK_SUCCESS;
}

// ---------------------------------------------------------------------------
// Submission and synchronisation. One queue: semaphores order nothing extra.

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice, const VkFenceCreateInfo *info, const VkAllocationCallbacks *, VkFence *fence) {
    auto *result = new VkFence_T;
    result->signaled = (info->flags & VK_FENCE_CREATE_SIGNALED_BIT) != 0u;
    *fence = result;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice, VkFence fence, const VkAllocationCallbacks *) { delete fence; }

VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, uint32_t count, const VkFence *fences) {
    for (std::uint32_t i = 0; i < count; ++i) {
        fences[i]->signaled = false;
        fences[i]->pending = false;
    }
    return VK_SUCCESS;
}

static VkResult wait_fence(VkFence_T *fence, std::int64_t timeout) {
    if (fence->signaled) return VK_SUCCESS;
    if (!fence->pending) return timeout == 0 ? VK_NOT_READY : VK_TIMEOUT;
    if (dkFenceWait(&fence->fence, timeout) != DkResult_Success) return timeout == 0 ? VK_NOT_READY : VK_TIMEOUT;
    fence->signaled = true;
    fence->pending = false;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence fence) { return wait_fence(fence, 0); }

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice, uint32_t count, const VkFence *fences, VkBool32, uint64_t timeout) {
    const std::int64_t ns = timeout > static_cast<std::uint64_t>(INT64_MAX) ? -1 : static_cast<std::int64_t>(timeout);
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkResult result = wait_fence(fences[i], ns);
        if (result != VK_SUCCESS) return result == VK_NOT_READY ? VK_TIMEOUT : result;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice, const VkSemaphoreCreateInfo *, const VkAllocationCallbacks *,
                                                VkSemaphore *semaphore) {
    *semaphore = new VkSemaphore_T;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice, VkSemaphore semaphore, const VkAllocationCallbacks *) { delete semaphore; }

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue, uint32_t count, const VkSubmitInfo *submits, VkFence fence) {
    std::lock_guard lock(g.mutex);
    for (std::uint32_t s = 0; s < count; ++s)
        for (std::uint32_t c = 0; c < submits[s].commandBufferCount; ++c)
            for (DkCmdList list : submits[s].pCommandBuffers[c]->lists) {
                dkQueueSubmitCommands(g.queue, list);
                dkQueueFlush(g.queue);
                if (experiment() == 5) dkQueueWaitIdle(g.queue);
            }
    if (fence != nullptr) {
        dkQueueSignalFence(g.queue, &fence->fence, true);
        fence->pending = true;
        fence->signaled = false;
    }
    dkQueueFlush(g.queue);
    return VK_SUCCESS;
}

// ---------------------------------------------------------------------------
// Presentation: the console's screen through its default window.

VKAPI_ATTR void VKAPI_CALL vkDestroySurfaceKHR(VkInstance, VkSurfaceKHR surface, const VkAllocationCallbacks *) { delete surface; }

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32 *supported) {
    *supported = VK_TRUE;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice, VkSurfaceKHR,
                                                                        VkSurfaceCapabilitiesKHR *capabilities) {
    std::memset(capabilities, 0, sizeof(*capabilities));
    capabilities->minImageCount = 2u;
    capabilities->maxImageCount = 3u;
    capabilities->currentExtent = capabilities->minImageExtent = capabilities->maxImageExtent = {kScreenWidth, kScreenHeight};
    capabilities->maxImageArrayLayers = 1u;
    capabilities->supportedTransforms = capabilities->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    capabilities->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    capabilities->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice, VkSurfaceKHR, uint32_t *count,
                                                                   VkSurfaceFormatKHR *formats) {
    if (formats != nullptr && *count >= 1u) formats[0] = {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    *count = 1u;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice, VkSurfaceKHR, uint32_t *count,
                                                                        VkPresentModeKHR *modes) {
    if (modes != nullptr && *count >= 1u) modes[0] = VK_PRESENT_MODE_FIFO_KHR;
    *count = 1u;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *,
                                                   VkSwapchainKHR *swapchain) {
    if (info->oldSwapchain != nullptr && info->oldSwapchain->swapchain != nullptr) {
        // Only one swapchain can own the window.
        dkQueueWaitIdle(g.queue);
        dkSwapchainDestroy(info->oldSwapchain->swapchain);
        info->oldSwapchain->swapchain = nullptr;
    }
    auto *result = new VkSwapchainKHR_T;
    const std::uint32_t count = std::clamp(info->minImageCount, 2u, 3u);
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, g.device);
    maker.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_HwCompression | DkImageFlags_Usage2DEngine;
    maker.format = DkImageFormat_RGBA8_Unorm;
    maker.dimensions[0] = kScreenWidth;
    maker.dimensions[1] = kScreenHeight;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &maker);
    const std::uint32_t size = align_up(static_cast<std::uint32_t>(dkImageLayoutGetSize(&layout)), dkImageLayoutGetAlignment(&layout));
    result->memory = make_block(size * count, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    DkImage const *images[3]{};
    for (std::uint32_t i = 0; i < count; ++i) {
        auto *image = new VkImage_T;
        image->layout = layout;
        image->format = format_info(VK_FORMAT_R8G8B8A8_UNORM);
        image->width = kScreenWidth;
        image->height = kScreenHeight;
        dkImageInitialize(&image->image, &layout, result->memory, i * size);
        result->images.push_back(image);
        images[i] = &image->image;
    }
    DkSwapchainMaker swapchain_maker;
    dkSwapchainMakerDefaults(&swapchain_maker, g.device, nwindowGetDefault(), images, count);
    result->swapchain = dkSwapchainCreate(&swapchain_maker);
    *swapchain = result;
    std::printf("[deko3d] swapchain %ux%u, %u images\n", kScreenWidth, kScreenHeight, count);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR(VkDevice, VkSwapchainKHR swapchain, const VkAllocationCallbacks *) {
    if (swapchain == nullptr) return;
    dkQueueWaitIdle(g.queue);
    if (swapchain->swapchain != nullptr) dkSwapchainDestroy(swapchain->swapchain);
    for (VkImage_T *image : swapchain->images) delete image;
    dkMemBlockDestroy(swapchain->memory);
    delete swapchain;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetSwapchainImagesKHR(VkDevice, VkSwapchainKHR swapchain, uint32_t *count, VkImage *images) {
    if (images != nullptr)
        for (std::uint32_t i = 0; i < std::min<std::uint32_t>(*count, swapchain->images.size()); ++i) images[i] = swapchain->images[i];
    *count = static_cast<std::uint32_t>(swapchain->images.size());
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(VkDevice, VkSwapchainKHR swapchain, uint64_t, VkSemaphore, VkFence fence,
                                                    uint32_t *index) {
    std::lock_guard lock(g.mutex);
    *index = static_cast<std::uint32_t>(dkQueueAcquireImage(g.queue, swapchain->swapchain));
    if (fence != nullptr) {
        dkQueueSignalFence(g.queue, &fence->fence, true);
        fence->pending = true;
        fence->signaled = false;
        dkQueueFlush(g.queue);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue, const VkPresentInfoKHR *info) {
    ++g.presents;
    std::lock_guard lock(g.mutex);
    for (std::uint32_t i = 0; i < info->swapchainCount; ++i)
        dkQueuePresentImage(g.queue, info->pSwapchains[i]->swapchain, static_cast<int>(info->pImageIndices[i]));
    if (info->pResults != nullptr)
        for (std::uint32_t i = 0; i < info->swapchainCount; ++i) info->pResults[i] = VK_SUCCESS;
    return VK_SUCCESS;
}

// ---------------------------------------------------------------------------
// Function lookup, for code that asks for its entry points by name.

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name);

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *name) {
    return vkGetDeviceProcAddr(nullptr, name);
}

}  // extern "C"

namespace {
struct Entry {
    const char *name;
    PFN_vkVoidFunction function;
};
#define PK_VK(name) {#name, reinterpret_cast<PFN_vkVoidFunction>(&name)}
const Entry kEntries[] = {
    PK_VK(vkEnumerateInstanceExtensionProperties), PK_VK(vkEnumerateDeviceExtensionProperties), PK_VK(vkCreateInstance),
    PK_VK(vkDestroyInstance), PK_VK(vkEnumeratePhysicalDevices), PK_VK(vkGetPhysicalDeviceProperties),
    PK_VK(vkGetPhysicalDeviceFeatures), PK_VK(vkGetPhysicalDeviceMemoryProperties), PK_VK(vkGetPhysicalDeviceQueueFamilyProperties),
    PK_VK(vkGetPhysicalDeviceFormatProperties), PK_VK(vkCreateDevice), PK_VK(vkDestroyDevice), PK_VK(vkGetDeviceQueue),
    PK_VK(vkDeviceWaitIdle), PK_VK(vkQueueWaitIdle), PK_VK(vkAllocateMemory), PK_VK(vkFreeMemory), PK_VK(vkMapMemory),
    PK_VK(vkUnmapMemory), PK_VK(vkFlushMappedMemoryRanges), PK_VK(vkInvalidateMappedMemoryRanges), PK_VK(vkCreateBuffer),
    PK_VK(vkDestroyBuffer), PK_VK(vkGetBufferMemoryRequirements), PK_VK(vkBindBufferMemory), PK_VK(vkCreateImage),
    PK_VK(vkDestroyImage), PK_VK(vkGetImageMemoryRequirements), PK_VK(vkBindImageMemory), PK_VK(vkCreateImageView),
    PK_VK(vkDestroyImageView), PK_VK(vkCreateSampler), PK_VK(vkDestroySampler), PK_VK(vkCreateShaderModule),
    PK_VK(vkDestroyShaderModule), PK_VK(vkCreatePipelineCache), PK_VK(vkDestroyPipelineCache), PK_VK(vkGetPipelineCacheData),
    PK_VK(vkCreateDescriptorSetLayout), PK_VK(vkDestroyDescriptorSetLayout), PK_VK(vkCreatePipelineLayout),
    PK_VK(vkDestroyPipelineLayout), PK_VK(vkCreateGraphicsPipelines), PK_VK(vkDestroyPipeline), PK_VK(vkCreateDescriptorPool),
    PK_VK(vkDestroyDescriptorPool), PK_VK(vkAllocateDescriptorSets), PK_VK(vkFreeDescriptorSets), PK_VK(vkUpdateDescriptorSets),
    PK_VK(vkCreateRenderPass), PK_VK(vkDestroyRenderPass), PK_VK(vkCreateFramebuffer), PK_VK(vkDestroyFramebuffer),
    PK_VK(vkCreateCommandPool), PK_VK(vkDestroyCommandPool), PK_VK(vkAllocateCommandBuffers), PK_VK(vkFreeCommandBuffers),
    PK_VK(vkResetCommandBuffer), PK_VK(vkResetCommandPool), PK_VK(vkBeginCommandBuffer), PK_VK(vkEndCommandBuffer), PK_VK(vkCmdBeginRenderPass),
    PK_VK(vkCmdEndRenderPass), PK_VK(vkCmdExecuteCommands), PK_VK(vkCmdBindPipeline), PK_VK(vkCmdBindDescriptorSets), PK_VK(vkCmdPushConstants),
    PK_VK(vkCmdSetViewport), PK_VK(vkCmdSetScissor), PK_VK(vkCmdSetBlendConstants), PK_VK(vkCmdBindVertexBuffers),
    PK_VK(vkCmdBindIndexBuffer), PK_VK(vkCmdDraw), PK_VK(vkCmdDrawIndexed), PK_VK(vkCmdClearAttachments),
    PK_VK(vkCmdClearColorImage), PK_VK(vkCmdPipelineBarrier), PK_VK(vkCmdCopyBufferToImage), PK_VK(vkCmdCopyImageToBuffer),
    PK_VK(vkCmdCopyImage), PK_VK(vkCmdBlitImage), PK_VK(vkCmdResolveImage), PK_VK(vkCreateQueryPool), PK_VK(vkDestroyQueryPool),
    PK_VK(vkCmdResetQueryPool), PK_VK(vkCmdWriteTimestamp), PK_VK(vkGetQueryPoolResults), PK_VK(vkCreateFence),
    PK_VK(vkDestroyFence), PK_VK(vkResetFences), PK_VK(vkGetFenceStatus), PK_VK(vkWaitForFences), PK_VK(vkCreateSemaphore),
    PK_VK(vkDestroySemaphore), PK_VK(vkQueueSubmit), PK_VK(vkDestroySurfaceKHR), PK_VK(vkGetPhysicalDeviceSurfaceSupportKHR),
    PK_VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR), PK_VK(vkGetPhysicalDeviceSurfaceFormatsKHR),
    PK_VK(vkGetPhysicalDeviceSurfacePresentModesKHR), PK_VK(vkCreateSwapchainKHR), PK_VK(vkDestroySwapchainKHR),
    PK_VK(vkGetSwapchainImagesKHR), PK_VK(vkAcquireNextImageKHR), PK_VK(vkQueuePresentKHR), PK_VK(vkGetInstanceProcAddr),
};
#undef PK_VK
}  // namespace

extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *name) {
    for (const Entry &entry : kEntries)
        if (std::strcmp(entry.name, name) == 0) return entry.function;
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&vkGetDeviceProcAddr);
    return nullptr;
}

// The window's surface: SDL's Switch layer (sdl3_switch.cpp) hands this out.
VkSurfaceKHR portablekit_switch_make_surface() { return new VkSurfaceKHR_T; }
