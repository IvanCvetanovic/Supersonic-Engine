#include "renderer/UIImageStore.hpp"
#include "core/RenderTextures.hpp"

#include "core/AssetDatabase.hpp"
#include "core/ImagePixels.hpp"
#include "core/Log.hpp"
#include "core/UIImageFiles.hpp"
#include "renderer/TextureRegistry.hpp"
#include "renderer/VulkanBuffer.hpp"
#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanHandle.hpp"

#include "backends/imgui_impl_vulkan.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <vector>

namespace Supersonic {

UIImageStore::UIImageStore(VulkanDevice& device, vk::CommandPool commandPool)
    : m_device(device), m_commandPool(commandPool) {}

UIImageStore::~UIImageStore() = default;

namespace {

// Writes a picture, and for `levels` above one the chain ImagePixels::BuildMipChain makes of it, into `staging` from `offset` on, and appends one copy region for each
// level. Returns the bytes written.
vk::DeviceSize stageLevels(VulkanBuffer& staging, vk::DeviceSize offset, const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t levels,
                           std::vector<vk::BufferImageCopy>& regions) {
    const std::vector<std::vector<uint8_t>> chain = levels > 1 ? ImagePixels::BuildMipChain(pixels, width, height) : std::vector<std::vector<uint8_t>>{};
    const vk::DeviceSize start = offset;
    for (uint32_t level = 0; level < levels; ++level) {
        const uint32_t w = ImagePixels::MipExtent(width, level);
        const uint32_t h = ImagePixels::MipExtent(height, level);
        const vk::DeviceSize bytes = static_cast<vk::DeviceSize>(w) * h * 4u;
        staging.UploadData(level == 0 ? pixels : chain[level - 1].data(), bytes, offset);
        vk::BufferImageCopy region{};
        region.bufferOffset = offset;   // every level is a multiple of four bytes, so every offset is one
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, level, 0, 1};
        region.imageExtent = vk::Extent3D{w, h, 1};
        regions.push_back(region);
        offset += bytes;
    }
    return offset - start;
}

} // namespace

uint64_t UIImageStore::Create(const uint8_t* pixels, uint32_t width, uint32_t height, bool mipmaps) {
    if (pixels == nullptr || width == 0 || height == 0) return 0;

    Entry entry;
    entry.width = width;
    entry.height = height;
    entry.levels = mipmaps ? ImagePixels::MipLevelCount(width, height) : 1;

    VulkanBuffer staging(m_device.GetAllocator(), ImagePixels::MipChainBytes(width, height, entry.levels), vk::BufferUsageFlagBits::eTransferSrc,
                         VMA_MEMORY_USAGE_CPU_ONLY);
    std::vector<vk::BufferImageCopy> regions;
    stageLevels(staging, 0, pixels, width, height, entry.levels, regions);

    // UNORM rather than sRGB. ImGui composites the UI with no colour
    // conversion, so a texture the hardware decoded to linear arrives washed
    // out - the same decision the editor's thumbnail cache records.
    entry.image = std::make_unique<VulkanImage>(m_device, width, height, vk::Format::eR8G8B8A8Unorm,
                                                vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                                                vk::ImageAspectFlagBits::eColor, 1, vk::SampleCountFlagBits::e1, false, false,
                                                entry.levels);
    entry.image->CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge);

    if (entry.levels == 1) {
        VulkanImage::TransitionLayout(m_device, m_commandPool, entry.image->GetImage(),
                                      vk::ImageLayout::eUndefined,
                                      vk::ImageLayout::eTransferDstOptimal);
        VulkanImage::CopyBufferToImage(m_device, m_commandPool, staging.GetBuffer(),
                                       entry.image->GetImage(), width, height);
        VulkanImage::TransitionLayout(m_device, m_commandPool, entry.image->GetImage(),
                                      vk::ImageLayout::eTransferDstOptimal,
                                      vk::ImageLayout::eShaderReadOnlyOptimal);
    } else {
        VulkanImage::UploadLayeredImage(m_device, m_commandPool, staging.GetBuffer(), entry.image->GetImage(), 1, entry.levels, regions);
    }

    VkDescriptorSet set = ImGui_ImplVulkan_AddTexture(
        static_cast<VkSampler>(entry.image->GetSampler()),
        static_cast<VkImageView>(entry.image->GetImageView()),
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    if (set == VK_NULL_HANDLE) {
        SUPERSONIC_LOG_ERROR("UIImageStore")
            << "ImGui refused a descriptor for a " << width << "x" << height << " image."
            << std::endl;
        return 0;
    }

    const uint64_t handle = HandleToU64(set);
    entry.handle = handle;
    m_device.Name(entry.image->GetImage(), "UI image " + std::to_string(handle));
    m_images.emplace(handle, std::move(entry));
    return handle;
}

UIImageStore::PathImage UIImageStore::Acquire(const std::string& path) {
    if (RenderTextures::IsPath(path)) {   // HP3: a render texture, not a file
        const auto it = m_external.find(path);
        return it != m_external.end() ? it->second : PathImage{};
    }
    const std::string key = AssetDatabase::NormalisePath(path);   // "" and "./" are the same nothing: not even a failure to remember
    if (key.empty()) return PathImage{};
    if (const auto it = m_paths.find(key); it != m_paths.end()) return it->second;

    // Whatever happens next, the answer is cached under the key: a failure is a zero handle, so it is not decoded again every frame.
    PathImage answer;
    UIImageFiles::Decoded decoded;
    std::string reason;
    if (!UIImageFiles::Load(key, decoded, &reason)) {
        SUPERSONIC_LOG_ERROR("UIImageStore") << "Could not load the UI image '" << key << "': " << reason << " - it draws nothing." << std::endl;
    } else {
        const uint32_t maxDimension = m_device.GetPhysicalDevice().getProperties().limits.maxImageDimension2D;
        if (!TextureRegistry::FitsTheDevice(decoded.width, decoded.height, maxDimension)) {
            SUPERSONIC_LOG_ERROR("UIImageStore") << "The UI image '" << key << "' is " << decoded.width << "x" << decoded.height << ", larger than the " << maxDimension
                                                 << " this device can make an image of - it draws nothing." << std::endl;
        } else {
            if (decoded.mipmapsRefused) {
                SUPERSONIC_LOG_WARN("UIImageStore") << key << ": its .meta asks for a mip chain and nearest filtering; the HUD's nearest sampler would blur it drawn small, "
                                                    << "so it has one level." << std::endl;
            }
            const uint64_t handle = Create(decoded.rgba.data(), decoded.width, decoded.height, decoded.mipmaps);
            if (handle != 0) {
                answer = PathImage{handle, decoded.width, decoded.height, decoded.nearest};
                if (decoded.nearest) {
                    SUPERSONIC_LOG_INFO("UIImageStore") << key << ": nearest filtering, as its .meta asks." << std::endl;
                }
            }
        }
    }
    m_paths.emplace(key, answer);
    return answer;
}

glm::vec2 UIImageStore::SizeOf(const std::string& path) {
    const PathImage image = Acquire(path);
    return glm::vec2(static_cast<float>(image.width), static_cast<float>(image.height));
}

bool UIImageStore::Invalidate(const std::string& path) {
    const auto it = m_paths.find(AssetDatabase::NormalisePath(path));
    if (it == m_paths.end()) return false;
    const uint64_t handle = it->second.handle;
    m_paths.erase(it);
    if (handle != 0) Destroy(handle);   // deferred on the device, so a frame still in flight may name it
    return true;
}

bool UIImageStore::HasPath(const std::string& path) const {
    return m_paths.find(AssetDatabase::NormalisePath(path)) != m_paths.end();
}

UIImageResolver UIImageStore::Resolver() {
    return [this](const std::string& path) {
        const PathImage image = Acquire(path);
        return UIImageInfo{image.handle, glm::vec2(static_cast<float>(image.width), static_cast<float>(image.height)), image.nearest};
    };
}

bool UIImageStore::Update(uint64_t handle, const uint8_t* pixels, uint32_t width,
                          uint32_t height) {
    const auto it = m_images.find(handle);
    if (it == m_images.end() || pixels == nullptr) return false;

    // A resize is a NEW image, refused rather than silently reallocated: the
    // descriptor ImGui already holds describes the old extent, and replacing
    // the image under it would draw the new pixels through the old view.
    Entry& entry = it->second;
    if (entry.width != width || entry.height != height) return false;

    // Held until a frame records the copy (RecordPendingUploads). Nothing waits and nothing is submitted here.
    entry.pending.assign(pixels, pixels + static_cast<size_t>(width) * height * 4u);
    if (!entry.queued) {
        m_queue.push_back(handle);
        entry.queued = true;
    }
    return true;
}

VulkanBuffer& UIImageStore::stagingFor(uint32_t frameSlot, vk::DeviceSize bytes) {
    if (frameSlot >= m_staging.size()) m_staging.resize(static_cast<size_t>(frameSlot) + 1);
    std::unique_ptr<VulkanBuffer>& buffer = m_staging[frameSlot];
    if (!buffer || buffer->GetSize() < bytes) {
        vk::DeviceSize capacity = buffer ? buffer->GetSize() : bytes;
        while (capacity < bytes) capacity *= 2;
        // The old one goes at once: the caller has waited for every command buffer of this slot (RecordPendingUploads).
        buffer = std::make_unique<VulkanBuffer>(m_device.GetAllocator(), capacity, vk::BufferUsageFlagBits::eTransferSrc,
                                                VMA_MEMORY_USAGE_CPU_ONLY, VMA_ALLOCATION_CREATE_MAPPED_BIT);
        m_device.Name(buffer->GetBuffer(), "UI image staging " + std::to_string(frameSlot));
    }
    return *buffer;
}

UIImageStore::UploadResult UIImageStore::RecordPendingUploads(vk::CommandBuffer cmd, uint32_t frameSlot) {
    UploadResult result;
    if (m_queue.empty()) return result;

    // The oldest first, as many as the budget takes - and always the first, or an image larger than the budget would never be written.
    size_t take = 0;
    vk::DeviceSize total = 0;
    for (; take < m_queue.size(); ++take) {
        const Entry& entry = m_images.at(m_queue[take]);
        const vk::DeviceSize bytes = ImagePixels::MipChainBytes(entry.width, entry.height, entry.levels);
        if (take > 0 && total + bytes > m_uploadBudget) break;
        total += bytes;
    }

    VulkanBuffer& staging = stagingFor(frameSlot, total);

    // The same pairs of layouts Create's transitions use, so there is one table to get right (VulkanImage::BarrierFor). The first waits for the fragment shaders that
    // sampled the image in an earlier frame; the second holds this frame's fragment shaders until the copy is done. Every level of every image, in one call each.
    const VulkanImage::LayoutBarrier toCopy = *VulkanImage::BarrierFor(vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eTransferDstOptimal);
    const VulkanImage::LayoutBarrier toSample = *VulkanImage::BarrierFor(vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eShaderReadOnlyOptimal);
    std::vector<vk::ImageMemoryBarrier> before;
    std::vector<vk::ImageMemoryBarrier> after;
    before.reserve(take);
    after.reserve(take);
    for (size_t i = 0; i < take; ++i) {
        vk::ImageMemoryBarrier barrier{};
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = m_images.at(m_queue[i]).image->GetImage();
        barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
        barrier.oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        barrier.newLayout = vk::ImageLayout::eTransferDstOptimal;
        barrier.srcAccessMask = toCopy.srcAccess;
        barrier.dstAccessMask = toCopy.dstAccess;
        before.push_back(barrier);
        barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
        barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        barrier.srcAccessMask = toSample.srcAccess;
        barrier.dstAccessMask = toSample.dstAccess;
        after.push_back(barrier);
    }

    cmd.pipelineBarrier(toCopy.srcStage, toCopy.dstStage, {}, {}, {}, before);
    vk::DeviceSize offset = 0;
    std::vector<vk::BufferImageCopy> regions;
    for (size_t i = 0; i < take; ++i) {
        Entry& entry = m_images.at(m_queue[i]);
        regions.clear();
        offset += stageLevels(staging, offset, entry.pending.data(), entry.width, entry.height, entry.levels, regions);
        cmd.copyBufferToImage(staging.GetBuffer(), entry.image->GetImage(), vk::ImageLayout::eTransferDstOptimal, regions);
        entry.pending.clear();
        entry.queued = false;
    }
    cmd.pipelineBarrier(toSample.srcStage, toSample.dstStage, {}, {}, {}, after);
    m_queue.erase(m_queue.begin(), m_queue.begin() + static_cast<std::ptrdiff_t>(take));

    result.recorded = static_cast<uint32_t>(take);
    result.bytes = total;
    result.pending = static_cast<uint32_t>(m_queue.size());
    if (result.pending != 0 && !m_saidDeferred) {
        m_saidDeferred = true;
        SUPERSONIC_LOG_WARN("UIImageStore") << result.pending << " image update(s) did not fit the " << m_uploadBudget
                                            << "-byte upload budget of one frame and wait for the next (said once)." << std::endl;
    }
    return result;
}

void UIImageStore::Destroy(uint64_t handle) {
    const auto it = m_images.find(handle);
    if (it == m_images.end()) return;

    // A path whose image this was must not keep answering with a handle that is gone: the next Acquire reads the file again.
    for (auto path = m_paths.begin(); path != m_paths.end();) {
        path = path->second.handle == handle ? m_paths.erase(path) : std::next(path);
    }

    // Its copy, if one is waiting, goes with it: nothing may be written into an image on its way out.
    if (it->second.queued) std::erase(m_queue, handle);

    // Out of the store now - Has() and Count() say it is gone, which is the
    // leak-finding the header promises - and off the device once no frame in
    // flight can name it. The descriptor set and the image used to go at
    // once, and the command buffer of the previous frame, still executing,
    // could be sampling both: ImGui records the set into its draw list, the
    // draw list is submitted, and the fence the renderer waits on at the top
    // of a frame is the one from TWO frames ago. Update needs none of this:
    // its copy is recorded into a frame's own command buffer, behind a barrier
    // that waits for the earlier frames' fragment shaders.
    const VkDescriptorSet set = HandleFromU64<VkDescriptorSet>(handle);
    m_device.DeferDestroy(
        [set, image = std::shared_ptr<VulkanImage>(std::move(it->second.image))]() mutable {
            ImGui_ImplVulkan_RemoveTexture(set);
            image.reset();
        });
    m_images.erase(it);
}

void UIImageStore::ReportResources(std::vector<ResourceEntry>& out) const {
    std::unordered_map<uint64_t, const std::string*> paths;
    for (const auto& [path, image] : m_paths) {
        if (image.handle != 0) paths.emplace(image.handle, &path);
    }
    for (const auto& [handle, image] : m_images) {
        const auto path = paths.find(handle);
        ResourceEntry entry;
        entry.kind = ResourceKind::UIImage;
        entry.path = path == paths.end() ? std::string() : *path->second;
        entry.key = entry.path.empty() ? "generated:" + std::to_string(handle) : entry.path;
        entry.bytes = image.image ? image.image->GetAllocationBytes() : 0;
        out.push_back(std::move(entry));
    }
}

} // namespace Supersonic
