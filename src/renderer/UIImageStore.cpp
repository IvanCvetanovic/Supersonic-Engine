#include "renderer/UIImageStore.hpp"

#include "core/AssetDatabase.hpp"
#include "core/Log.hpp"
#include "core/UIImageFiles.hpp"
#include "renderer/TextureRegistry.hpp"
#include "renderer/VulkanBuffer.hpp"
#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanHandle.hpp"

#include "backends/imgui_impl_vulkan.h"

#include <iterator>
#include <memory>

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
    if (it->second.width != width || it->second.height != height) return false;

    const vk::DeviceSize size = static_cast<vk::DeviceSize>(width) * height * 4u;

    VulkanBuffer staging(m_device.GetAllocator(), size, vk::BufferUsageFlagBits::eTransferSrc,
                         VMA_MEMORY_USAGE_CPU_ONLY);
    staging.UploadData(pixels, size);

    // Back to transfer-destination and then to shader-read again. Both
    // transitions submit and wait, which is what makes this safe without
    // tracking frames in flight - and what makes it the wrong call for a
    // texture updated every frame.
    VulkanImage::TransitionLayout(m_device, m_commandPool, it->second.image->GetImage(),
                                  vk::ImageLayout::eShaderReadOnlyOptimal,
                                  vk::ImageLayout::eTransferDstOptimal);
    VulkanImage::CopyBufferToImage(m_device, m_commandPool, staging.GetBuffer(),
                                   it->second.image->GetImage(), width, height);
    VulkanImage::TransitionLayout(m_device, m_commandPool, it->second.image->GetImage(),
                                  vk::ImageLayout::eTransferDstOptimal,
                                  vk::ImageLayout::eShaderReadOnlyOptimal);
    return true;
}

void UIImageStore::Destroy(uint64_t handle) {
    const auto it = m_images.find(handle);
    if (it == m_images.end()) return;

    // A path whose image this was must not keep answering with a handle that is gone: the next Acquire reads the file again.
    for (auto path = m_paths.begin(); path != m_paths.end();) {
        path = path->second.handle == handle ? m_paths.erase(path) : std::next(path);
    }

    // Out of the store now - Has() and Count() say it is gone, which is the
    // leak-finding the header promises - and off the device once no frame in
    // flight can name it. The descriptor set and the image used to go at
    // once, and the command buffer of the previous frame, still executing,
    // could be sampling both: ImGui records the set into its draw list, the
    // draw list is submitted, and the fence the renderer waits on at the top
    // of a frame is the one from TWO frames ago. Update is safe without this
    // only because each of its transitions drains the queue; Destroy drained
    // nothing.
    const VkDescriptorSet set = HandleFromU64<VkDescriptorSet>(handle);
    m_device.DeferDestroy(
        [set, image = std::shared_ptr<VulkanImage>(std::move(it->second.image))]() mutable {
            ImGui_ImplVulkan_RemoveTexture(set);
            image.reset();
        });
    m_images.erase(it);
}

} // namespace Supersonic
