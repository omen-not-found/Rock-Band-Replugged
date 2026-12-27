#include "../profile.hpp"
#include "replacement_textures.hpp"
#include "../audio/audio_file.hpp"
#include "../audio/audio_sink.hpp"
#include "../background_thread.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace portablekit::gpu {
namespace {

// Replacements on the GPU at once, at most; each holds one descriptor set.
constexpr std::uint32_t kMaxResident = 4096u;
// Pixels copied to the GPU per frame, at most, past the first image: a scene
// change can bring in dozens of large images, and copying them all in one
// frame would stall it.
constexpr std::uint64_t kUploadBytesPerFrame = 32ull * 1024u * 1024u;
// A replacement drawn within this many frames is never dropped for the budget.
// When a frame begins, the renderer has waited only for the frame two back:
// the frame before may still be drawing, and so may the presents between the
// flips before it, which draw the frame before that again with frame
// interpolation. Those reach three frames back; a fourth is margin. (Two was
// enough while each frame waited for the one before.)
constexpr std::uint64_t kKeepFrames = 4u;
// Images uploaded ahead per frame, at most (upload_ahead()).
constexpr int kAheadPerFrame = 6;
constexpr std::uint64_t kAheadBytesPerFrame = 4ull * 1024u * 1024u;
// Finished uploads kept for the next ones, and the least room each has.
constexpr std::size_t kSpareUploads = 8u;
constexpr VkDeviceSize kLeastStaging = 1024u * 1024u;
constexpr VkDeviceSize kPoolBytes = 16ull * 1024u * 1024u;

std::uint64_t budget_from_environment() {
    // <prefix>_TEXTURE_PACK_MEMORY: megabytes of GPU memory for replacements.
    std::uint64_t megabytes = 1024u;
    if (const char *value = portablekit::env("TEXTURE_PACK_MEMORY"); value != nullptr && *value != '\0') {
        char *end = nullptr;
        const unsigned long long parsed = std::strtoull(value, &end, 10);
        if (end != value && parsed >= 64u) megabytes = parsed;
    }
    return megabytes * 1024u * 1024u;
}

// An animation's sound: decoded and mixed over the game's audio on a thread
// of its own, a little ahead of the device, from `delay` milliseconds on.
void play_sound(std::filesystem::path file, std::uint32_t delay) {
    start_background_thread([file = std::move(file), delay] {
        using clock = std::chrono::steady_clock;
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        std::string error;
        const auto sound = audio::decode_audio_file(file, &error);
        if (!sound) {
            std::cerr << "[texpack] cannot play " << file.string() << ": " << error << "\n";
            return;
        }
        constexpr std::size_t kChunk = 1024u;  // frames, about 23 ms
        constexpr std::size_t kAhead = 4u * kChunk;
        std::vector<std::int16_t> chunk(kChunk * 2u);
        std::uint64_t cursor = 0u;  // behind the device: snapped to where the game writes
        const auto begun = clock::now();
        for (std::size_t at = 0; at < sound->frames(); at += kChunk) {
            const std::size_t count = std::min(kChunk, sound->frames() - at);
            for (std::size_t i = 0; i < count; ++i) {
                chunk[i * 2u] = sound->channel(at + i, 0u);
                chunk[i * 2u + 1u] = sound->channel(at + i, 1u);
            }
            audio::AudioSink::instance().mix(cursor, chunk.data(), count, 0x8000u, 0x8000u);
            const std::size_t written = at + count;
            if (written > kAhead)
                std::this_thread::sleep_until(begun + std::chrono::microseconds((written - kAhead) * 1'000'000ull /
                                                                                audio::kSampleRate));
        }
    });
}

bool check(VkResult result, const char *what, std::string &error) {
    if (result == VK_SUCCESS) return true;
    error = std::string(what) + " failed (" + std::to_string(static_cast<int>(result)) + ")";
    return false;
}

void barrier(VkCommandBuffer commands, VkImage image, std::uint32_t level, std::uint32_t levels, VkImageLayout from,
             VkImageLayout to, VkAccessFlags source_access, VkAccessFlags destination_access,
             VkPipelineStageFlags source_stage, VkPipelineStageFlags destination_stage) {
    VkImageMemoryBarrier info{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    info.oldLayout = from;
    info.newLayout = to;
    info.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    info.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    info.image = image;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, levels, 0u, 1u};
    info.srcAccessMask = source_access;
    info.dstAccessMask = destination_access;
    vkCmdPipelineBarrier(commands, source_stage, destination_stage, 0u, 0u, nullptr, 0u, nullptr, 1u, &info);
}

} // namespace

bool ReplacementTextures::initialize(const Device &device, std::string &error) {
    device_ = device;
    budget_bytes_ = budget_from_environment();
    vkGetPhysicalDeviceMemoryProperties(device.physical_device, &memory_properties_);

    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = device.queue_family;
    if (!check(vkCreateCommandPool(device.device, &pool_info, nullptr, &command_pool_), "vkCreateCommandPool", error))
        return false;

    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxResident};
    VkDescriptorPoolCreateInfo descriptor_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    descriptor_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    descriptor_info.maxSets = kMaxResident;
    descriptor_info.poolSizeCount = 1u;
    descriptor_info.pPoolSizes = &size;
    if (!check(vkCreateDescriptorPool(device.device, &descriptor_info, nullptr, &descriptor_pool_),
               "vkCreateDescriptorPool", error))
        return false;

    // Replacements are usually several times the original's size and are
    // drawn at the original's size on screen, so they are mip-mapped;
    // repeat addressing matches the renderer's own samplers.
    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter = VK_FILTER_LINEAR;
    sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.maxLod = VK_LOD_CLAMP_NONE;
    // Anisotropic filtering when the device has it on (see the renderer).
    sampler_info.anisotropyEnable = device.max_anisotropy > 1.0f ? VK_TRUE : VK_FALSE;
    sampler_info.maxAnisotropy = device.max_anisotropy > 1.0f ? device.max_anisotropy : 1.0f;
    if (!check(vkCreateSampler(device.device, &sampler_info, nullptr, &linear_), "vkCreateSampler", error))
        return false;
    sampler_info.anisotropyEnable = VK_FALSE;
    sampler_info.maxAnisotropy = 1.0f;
    sampler_info.magFilter = VK_FILTER_NEAREST;
    sampler_info.minFilter = VK_FILTER_NEAREST;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    return check(vkCreateSampler(device.device, &sampler_info, nullptr, &nearest_), "vkCreateSampler", error);
}

void ReplacementTextures::shutdown() {
    if (device_.device == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_.device);
    clear();
    if (linear_ != VK_NULL_HANDLE) vkDestroySampler(device_.device, linear_, nullptr);
    if (nearest_ != VK_NULL_HANDLE) vkDestroySampler(device_.device, nearest_, nullptr);
    if (descriptor_pool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(device_.device, descriptor_pool_, nullptr);
    if (command_pool_ != VK_NULL_HANDLE) vkDestroyCommandPool(device_.device, command_pool_, nullptr);
    *this = ReplacementTextures{};
}

std::uint32_t ReplacementTextures::memory_type(std::uint32_t mask, VkMemoryPropertyFlags flags) const {
    for (std::uint32_t i = 0; i < memory_properties_.memoryTypeCount; ++i)
        if ((mask & (1u << i)) != 0u && (memory_properties_.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return 0u;
}

VkSampler ReplacementTextures::sampler_for(ReplacementFilter filter) const {
    switch (filter) {
    case ReplacementFilter::Nearest: return nearest_;
    case ReplacementFilter::Linear: return linear_;
    default: return sharp_ ? nearest_ : linear_;
    }
}

void ReplacementTextures::write_descriptor(const Resident &resident) {
    VkDescriptorImageInfo image_info{sampler_for(resident.owner->filter), resident.view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = resident.descriptor;
    write.descriptorCount = 1u;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image_info;
    vkUpdateDescriptorSets(device_.device, 1u, &write, 0u, nullptr);
}

VkDescriptorSet ReplacementTextures::animated(Replacement &replacement, TexturePack &pack, std::uint64_t frame) {
    using clock = std::chrono::steady_clock;
    const clock::time_point now = clock::now();
    // Shown for the first time, or back after a while away: from the start.
    if (!replacement.running || now - replacement.seen > std::chrono::seconds(2)) {
        replacement.running = true;
        replacement.started = now;
        if (!replacement.sound.empty()) play_sound(replacement.sound, replacement.sound_delay);
        if (texture_pack_trace()) std::cout << "[texpack] frame " << frame << ": " << replacement.name << " starts\n";
    }
    replacement.seen = now;
    const auto elapsed = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now - replacement.started).count());
    std::size_t at = 0u;
    for (std::uint64_t until = 0u; at + 1u < replacement.animation.size(); ++at) {
        until += replacement.animation[at].milliseconds;
        if (elapsed < until) break;
    }
    // The next few, decoded ahead; until the one due is on the GPU, the one
    // before it stays.
    for (std::size_t k = at; k < std::min(at + 4u, replacement.animation.size()); ++k)
        if (replacement.animation[k].image->state.load(std::memory_order_acquire) == Replacement::State::Unloaded)
            pack.request(*replacement.animation[k].image);
    for (std::size_t k = at + 1u; k-- > 0u;)
        if (const VkDescriptorSet set = descriptor(*replacement.animation[k].image, pack, frame)) return set;
    return VK_NULL_HANDLE;
}

VkDescriptorSet ReplacementTextures::descriptor(Replacement &replacement, TexturePack &pack, std::uint64_t frame) {
    if (!replacement.animation.empty()) return animated(replacement, pack, frame);
    if (replacement.gpu != nullptr) {
        auto &resident = *static_cast<Resident *>(replacement.gpu);
        resident.last_used = frame;
        return resident.descriptor;
    }
    switch (replacement.state.load(std::memory_order_acquire)) {
    case Replacement::State::Unloaded:
        pack.request(replacement);
        return VK_NULL_HANDLE;
    case Replacement::State::Decoded: break;
    case Replacement::State::Queued:
        // A whole pack may be queued ahead of it (textures.bc7).
        pack.hurry(replacement);
        return VK_NULL_HANDLE;
    default: return VK_NULL_HANDLE;
    }
    if (frame != frame_) {
        frame_ = frame;
        uploaded_this_frame_ = 0u;
    }
    if (uploaded_this_frame_ != 0u && uploaded_this_frame_ + replacement.pixels.size() > kUploadBytesPerFrame)
        return VK_NULL_HANDLE;  // next frame; the original is drawn meanwhile
    if (resident_.size() >= kMaxResident) return VK_NULL_HANDLE;

    Resident *resident = make_resident(replacement, pack, frame);
    return resident != nullptr ? resident->descriptor : VK_NULL_HANDLE;
}

ReplacementTextures::Resident *ReplacementTextures::make_resident(Replacement &replacement, TexturePack &pack,
                                                                  std::uint64_t frame) {
    auto resident = std::make_unique<Resident>();
    resident->owner = &replacement;
    if (!upload(replacement, *resident)) {
        destroy(*resident);
        // Retrying every draw would only fail again; the original stays.
        pack.consumed(replacement);
        replacement.state.store(Replacement::State::Failed, std::memory_order_release);
        return nullptr;
    }
    if (texture_pack_trace())
        std::cout << "[texpack] frame " << frame << ": uploaded " << replacement.name << " (" << (resident->bytes >> 10u)
                  << " KiB with mips)\n";
    uploaded_this_frame_ += replacement.pixels.size();
    resident->last_used = frame;
    resident_bytes_ += resident->bytes;
    pack.consumed(replacement);
    replacement.gpu = resident.get();
    return resident_.emplace(&replacement, std::move(resident)).first->second.get();
}

void ReplacementTextures::upload_ahead(TexturePack &pack, std::uint64_t frame) {
    std::vector<Replacement *> &ahead = pack.ahead();
    if (ahead.empty() || device_.device == VK_NULL_HANDLE) return;
    if (frame != frame_) {
        frame_ = frame;
        uploaded_this_frame_ = 0u;
    }
    int uploaded = 0;
    std::erase_if(ahead, [&](Replacement *replacement) {
        const Replacement::State state = replacement->state.load(std::memory_order_acquire);
        if (state == Replacement::State::Queued) return false;
        if (state != Replacement::State::Decoded) return true;
        if (uploaded >= kAheadPerFrame || uploaded_this_frame_ >= kAheadBytesPerFrame) return false;
        // The last quarter of the budget is for what draws ask for.
        if (resident_bytes_ > budget_bytes_ / 4u * 3u || resident_.size() >= kMaxResident) return true;
        ++uploaded;
        (void)make_resident(*replacement, pack, frame);
        return true;
    });
    if (ahead.empty())
        std::cout << "[texpack] all " << resident_.size() << " images are on the GPU at frame " << frame << " ("
                  << (resident_bytes_ >> 20u) << " MB)" << std::endl;
}

bool ReplacementTextures::pool_memory(const VkMemoryRequirements &requirements, VkDeviceMemory &memory,
                                      VkDeviceSize &offset, std::string &error) {
    offset = (pool_used_ + requirements.alignment - 1u) / requirements.alignment * requirements.alignment;
    if (pool_.empty() || offset + requirements.size > pool_size_) {
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = std::max(kPoolBytes, requirements.size);
        allocate.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkDeviceMemory block{};
        if (!check(vkAllocateMemory(device_.device, &allocate, nullptr, &block), "vkAllocateMemory", error)) return false;
        pool_.push_back(block);
        pool_size_ = allocate.allocationSize;
        offset = 0u;
    }
    memory = pool_.back();
    pool_used_ = offset + requirements.size;
    return true;
}

void ReplacementTextures::release(Upload &upload) {
    const VkDevice device = device_.device;
    if (upload.staging != VK_NULL_HANDLE) vkDestroyBuffer(device, upload.staging, nullptr);
    if (upload.staging_memory != VK_NULL_HANDLE) vkFreeMemory(device, upload.staging_memory, nullptr);
    if (upload.commands != VK_NULL_HANDLE) vkFreeCommandBuffers(device, command_pool_, 1u, &upload.commands);
    if (upload.fence != VK_NULL_HANDLE) vkDestroyFence(device, upload.fence, nullptr);
    upload = Upload{};
}

bool ReplacementTextures::take_upload(VkDeviceSize bytes, Upload &upload, std::string &error) {
    const VkDevice device = device_.device;
    for (auto spare = spare_uploads_.begin(); spare != spare_uploads_.end(); ++spare) {
        if (spare->size < bytes) continue;
        upload = *spare;
        spare_uploads_.erase(spare);
        vkResetFences(device, 1u, &upload.fence);
        vkResetCommandBuffer(upload.commands, 0u);
        return true;
    }
    upload.size = std::max(bytes, kLeastStaging);
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = upload.size;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (!check(vkCreateBuffer(device, &buffer_info, nullptr, &upload.staging), "vkCreateBuffer", error)) return false;
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device, upload.staging, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    command_info.commandPool = command_pool_;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = 1u;
    const VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    return check(vkAllocateMemory(device, &allocate, nullptr, &upload.staging_memory), "vkAllocateMemory", error) &&
           check(vkBindBufferMemory(device, upload.staging, upload.staging_memory, 0u), "vkBindBufferMemory", error) &&
           check(vkMapMemory(device, upload.staging_memory, 0u, VK_WHOLE_SIZE, 0u, &upload.mapped), "vkMapMemory", error) &&
           check(vkAllocateCommandBuffers(device, &command_info, &upload.commands), "vkAllocateCommandBuffers", error) &&
           check(vkCreateFence(device, &fence_info, nullptr, &upload.fence), "vkCreateFence", error);
}

bool ReplacementTextures::upload(Replacement &replacement, Resident &resident) {
    std::string error;
    const VkDevice device = device_.device;
    const std::uint32_t width = replacement.width;
    const std::uint32_t height = replacement.height;
    const std::uint32_t levels = static_cast<std::uint32_t>(std::bit_width(std::max(width, height)));
    // From textures.bc7: every level is there already.
    const bool complete = replacement.levels == levels;
    const VkFormat format = !replacement.compressed ? VK_FORMAT_R8G8B8A8_UNORM
                            : replacement.astc      ? VK_FORMAT_ASTC_4x4_UNORM_BLOCK
                                                    : VK_FORMAT_BC7_UNORM_BLOCK;

    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {width, height, 1u};
    image_info.mipLevels = levels;
    image_info.arrayLayers = 1u;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!complete || portablekit::env("CHECK_TEXTURE_UPLOADS") != nullptr)
        image_info.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;  // each level is made from the one before
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!check(vkCreateImage(device, &image_info, nullptr, &resident.image), "vkCreateImage", error)) return false;
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device, resident.image, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkDeviceMemory memory{};
    VkDeviceSize memory_offset = 0u;
    resident.pooled = complete;
    const bool allocated = complete ? pool_memory(requirements, memory, memory_offset, error)
                                    : check(vkAllocateMemory(device, &allocate, nullptr, &resident.memory),
                                            "vkAllocateMemory", error);
    if (!complete) memory = resident.memory;
    if (!allocated) {
        std::cerr << "[texpack] no GPU memory for " << replacement.name << ": " << error << "\n";
        return false;
    }
    vkBindImageMemory(device, resident.image, memory, memory_offset);
    resident.bytes = requirements.size;

    VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = resident.image;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = format;
    view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, levels, 0u, 1u};
    if (!check(vkCreateImageView(device, &view_info, nullptr, &resident.view), "vkCreateImageView", error))
        return false;

    VkDescriptorSetAllocateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set_info.descriptorPool = descriptor_pool_;
    set_info.descriptorSetCount = 1u;
    set_info.pSetLayouts = &device_.layout;
    if (!check(vkAllocateDescriptorSets(device, &set_info, &resident.descriptor), "vkAllocateDescriptorSets", error))
        return false;
    write_descriptor(resident);

    Upload upload{};
    const VkDeviceSize bytes = replacement.pixels.size();
    if (!take_upload(bytes, upload, error)) {
        release(upload);
        return false;
    }
    std::memcpy(upload.mapped, replacement.pixels.data(), static_cast<std::size_t>(bytes));

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(upload.commands, &begin);
    const VkImage image = resident.image;
    barrier(upload.commands, image, 0u, levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0u,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
    copy.imageExtent = {width, height, 1u};
    if (complete) {
        std::vector<VkBufferImageCopy> copies(levels, copy);
        VkDeviceSize at = 0u;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const std::uint32_t w = std::max(width >> level, 1u), h = std::max(height >> level, 1u);
            copies[level].bufferOffset = at;
            copies[level].imageSubresource.mipLevel = level;
            copies[level].imageExtent = {w, h, 1u};
            at += replacement.compressed ? VkDeviceSize{(w + 3u) / 4u} * ((h + 3u) / 4u) * 16u : VkDeviceSize{w} * h * 4u;
        }
        vkCmdCopyBufferToImage(upload.commands, upload.staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels,
                               copies.data());
        barrier(upload.commands, image, 0u, levels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        if (!submit_upload(upload, resident, error)) return false;
        // <prefix>_CHECK_TEXTURE_UPLOADS=N reads every Nth image back.
        static const long check_every = [] {
            const char *value = portablekit::env("CHECK_TEXTURE_UPLOADS");
            return value != nullptr ? std::strtol(value, nullptr, 10) : 0L;
        }();
        static long uploaded = 0;
        if (check_every > 0 && uploaded++ % check_every == 0) check_upload(replacement, image, copies);
        return true;
    }
    vkCmdCopyBufferToImage(upload.commands, upload.staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copy);
    // Each level is the previous one halved with a linear filter.
    std::int32_t level_width = static_cast<std::int32_t>(width);
    std::int32_t level_height = static_cast<std::int32_t>(height);
    for (std::uint32_t level = 1; level < levels; ++level) {
        barrier(upload.commands, image, level - 1u, 1u, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        const std::int32_t next_width = std::max(level_width / 2, 1);
        const std::int32_t next_height = std::max(level_height / 2, 1);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1u, 0u, 1u};
        blit.srcOffsets[1] = {level_width, level_height, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0u, 1u};
        blit.dstOffsets[1] = {next_width, next_height, 1};
        vkCmdBlitImage(upload.commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &blit, VK_FILTER_LINEAR);
        barrier(upload.commands, image, level - 1u, 1u, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        level_width = next_width;
        level_height = next_height;
    }
    barrier(upload.commands, image, levels - 1u, 1u, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    return submit_upload(upload, resident, error);
}

void ReplacementTextures::check_upload(const Replacement &replacement, VkImage image,
                                       const std::vector<VkBufferImageCopy> &copies) {
    static int right = 0, wrong = 0;
    const VkDevice device = device_.device;
    vkDeviceWaitIdle(device);
    Upload back{};
    std::string error;
    if (!take_upload(replacement.pixels.size(), back, error)) return release(back);
    std::memset(back.mapped, 0xCD, replacement.pixels.size());
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(back.commands, &begin);
    const auto levels_count = static_cast<std::uint32_t>(copies.size());
    barrier(back.commands, image, 0u, levels_count, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0u, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT);
    vkCmdCopyImageToBuffer(back.commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.staging,
                           levels_count, copies.data());
    barrier(back.commands, image, 0u, levels_count, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0u, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    vkEndCommandBuffer(back.commands);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &back.commands;
    vkQueueSubmit(device_.queue, 1u, &submit, back.fence);
    vkDeviceWaitIdle(device);
    const auto *read = static_cast<const std::uint8_t *>(back.mapped);
    std::string levels;
    for (std::size_t level = 0; level < copies.size(); ++level) {
        const std::size_t from = copies[level].bufferOffset;
        const std::size_t to = level + 1u < copies.size() ? copies[level + 1u].bufferOffset : replacement.pixels.size();
        if (std::memcmp(read + from, replacement.pixels.data() + from, to - from) != 0) levels += " " + std::to_string(level);
    }
    ++(levels.empty() ? right : wrong);
    std::cout << "[texpack] read back " << replacement.name << " " << replacement.width << "x" << replacement.height
              << (levels.empty() ? ": right" : ": wrong levels" + levels) << " (" << right << " right, " << wrong
              << " wrong)" << std::endl;
    release(back);
}

bool ReplacementTextures::submit_upload(Upload &upload, Resident &resident, std::string &error) {
    vkEndCommandBuffer(upload.commands);
    // Submitted now, ahead of the frame being recorded: queue order puts the
    // copy before every draw that samples the image, with no wait here.
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &upload.commands;
    if (!check(vkQueueSubmit(device_.queue, 1u, &submit, upload.fence), "vkQueueSubmit", error)) {
        release(upload);
        return false;
    }
    resident.upload_fence = upload.fence;
    upload.resident = &resident;
    uploads_.push_back(upload);
    return true;
}

void ReplacementTextures::destroy(Resident &resident) {
    const VkDevice device = device_.device;
    if (resident.descriptor != VK_NULL_HANDLE) vkFreeDescriptorSets(device, descriptor_pool_, 1u, &resident.descriptor);
    if (resident.view != VK_NULL_HANDLE) vkDestroyImageView(device, resident.view, nullptr);
    if (resident.image != VK_NULL_HANDLE) vkDestroyImage(device, resident.image, nullptr);
    if (resident.memory != VK_NULL_HANDLE) vkFreeMemory(device, resident.memory, nullptr);
    resident.descriptor = VK_NULL_HANDLE;
    resident.view = VK_NULL_HANDLE;
    resident.image = VK_NULL_HANDLE;
    resident.memory = VK_NULL_HANDLE;
}

void ReplacementTextures::begin_frame(std::uint64_t frame) {
    if (device_.device == VK_NULL_HANDLE) return;
    const VkDevice device = device_.device;
    // Finished uploads give back their staging memory.
    std::erase_if(uploads_, [&](Upload &upload) {
        if (vkGetFenceStatus(device, upload.fence) != VK_SUCCESS) return false;
        upload.resident->upload_fence = VK_NULL_HANDLE;
        if (spare_uploads_.size() < kSpareUploads) spare_uploads_.push_back(upload);
        else release(upload);
        return true;
    });

    if (resident_bytes_ <= budget_bytes_ && resident_.size() < kMaxResident) return;
    // Over budget: drop the least recently drawn replacements. The frame
    // fence has signalled, so no recorded work still reads them; the texture
    // that used one draws its original until the file is loaded again.
    std::vector<Resident *> candidates;
    for (auto &[owner, resident] : resident_)
        if (!resident->pooled && resident->upload_fence == VK_NULL_HANDLE && resident->last_used + kKeepFrames < frame)
            candidates.push_back(resident.get());
    std::sort(candidates.begin(), candidates.end(),
              [](const Resident *a, const Resident *b) { return a->last_used < b->last_used; });
    for (Resident *resident : candidates) {
        if (resident_bytes_ <= budget_bytes_ * 7u / 8u && resident_.size() < kMaxResident) break;
        Replacement *owner = resident->owner;
        resident_bytes_ -= resident->bytes;
        destroy(*resident);
        owner->gpu = nullptr;
        owner->state.store(Replacement::State::Unloaded, std::memory_order_release);
        resident_.erase(owner);
    }
    if (resident_bytes_ > budget_bytes_ && !warned_budget_) {
        warned_budget_ = true;
        std::cerr << "[texpack] the replacements drawn right now need " << (resident_bytes_ >> 20u)
                  << " MB, over the " << (budget_bytes_ >> 20u) << " MB budget ("
                  << portablekit::env_name("TEXTURE_PACK_MEMORY") << ")\n";
    }
}

void ReplacementTextures::clear() {
    if (device_.device == VK_NULL_HANDLE) return;
    for (Upload &upload : uploads_) {
        vkWaitForFences(device_.device, 1u, &upload.fence, VK_TRUE, UINT64_MAX);
        release(upload);
    }
    uploads_.clear();
    for (Upload &upload : spare_uploads_) release(upload);
    spare_uploads_.clear();
    for (auto &[owner, resident] : resident_) {
        destroy(*resident);
        owner->gpu = nullptr;
        owner->state.store(Replacement::State::Unloaded, std::memory_order_release);
    }
    resident_.clear();
    resident_bytes_ = 0u;
    for (VkDeviceMemory memory : pool_) vkFreeMemory(device_.device, memory, nullptr);
    pool_.clear();
    pool_used_ = pool_size_ = 0u;
}

void ReplacementTextures::set_sharp(bool sharp) {
    sharp_ = sharp;
    for (auto &[owner, resident] : resident_) write_descriptor(*resident);
}

} // namespace portablekit::gpu
