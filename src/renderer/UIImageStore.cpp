#include "renderer/UIImageStore.hpp"

#include "core/AssetDatabase.hpp"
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

uint64_t UIImageStore::Create(const uint8_t* pixels, uint32_t width, uint32_t height) {
    if (pixels == nullptr || width == 0 || height == 0) return 0;

    const vk::DeviceSize size = static_cast<vk::DeviceSize>(width) * height * 4u;

    VulkanBuffer staging(m_device.GetAllocator(), size, vk::BufferUsageFlagBits::eTransferSrc,
                         VMA_MEMORY_USAGE_CPU_ONLY);
    staging.UploadData(pixels, size);

    Entry entry;
    entry.width = width;
    entry.height = height;

    // UNORM rather than sRGB. ImGui composites the UI with no colour
    // conversion, so a texture the hardware decoded to linear arrives washed
    // out - the same decision the editor's thumbnail cache records.
    entry.image = std::make_unique<VulkanImage>(m_device, width, height,
                                                vk::Format::eR8G8B8A8Unorm);
    entry.image->CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge);

    VulkanImage::TransitionLayout(m_device, m_commandPool, entry.image->GetImage(),
                                  vk::ImageLayout::eUndefined,
                                  vk::ImageLayout::eTransferDstOptimal);
    VulkanImage::CopyBufferToImage(m_device, m_commandPool, staging.GetBuffer(),
                                   entry.image->GetImage(), width, height);
    VulkanImage::TransitionLayout(m_device, m_commandPool, entry.image->GetImage(),
                                  vk::ImageLayout::eTransferDstOptimal,
                                  vk::ImageLayout::eShaderReadOnlyOptimal);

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
    m_images.emplace(handle, std::move(entry));
    return handle;
}

UIImageStore::PathImage UIImageStore::Acquire(const std::string& path) {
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
            const uint64_t handle = Create(decoded.rgba.data(), decoded.width, decoded.height);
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
        const vk::DeviceSize bytes = m_images.at(m_queue[take]).pending.size();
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
    for (size_t i = 0; i < take; ++i) {
        Entry& entry = m_images.at(m_queue[i]);
        staging.UploadData(entry.pending.data(), entry.pending.size(), offset);
        vk::BufferImageCopy region{};
        region.bufferOffset = offset;
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.imageExtent = vk::Extent3D{entry.width, entry.height, 1};
        cmd.copyBufferToImage(staging.GetBuffer(), entry.image->GetImage(), vk::ImageLayout::eTransferDstOptimal, region);
        offset += entry.pending.size();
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

} // namespace Supersonic
