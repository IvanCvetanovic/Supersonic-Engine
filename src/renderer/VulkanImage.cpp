#include "renderer/VulkanImage.hpp"
#include "core/Profiler.hpp"

#include <iostream>
#include <stdexcept>

namespace Supersonic {

VulkanImage::VulkanImage(
    VulkanDevice& device,
    uint32_t width,
    uint32_t height,
    vk::Format format,
    vk::ImageUsageFlags usage,
    vk::ImageAspectFlags aspectFlags,
    uint32_t arrayLayers,
    vk::SampleCountFlagBits samples,
    bool cubeCompatible,
    bool generateMipmaps,
    uint32_t explicitMipLevels,
    bool arrayView)
    : m_deviceRef(device), m_allocator(device.GetAllocator()), m_width(width), m_height(height), m_format(format) {

    m_arrayLayers = arrayLayers == 0 ? 1 : arrayLayers;
    m_samples = samples;

    // floor(log2(max(w, h))) + 1 levels, i.e. down to 1x1.
    //
    // Multisampled images are excluded outright: a mip chain on one is invalid,
    // and such an image is resolved rather than sampled anyway.
    if (generateMipmaps && m_samples == vk::SampleCountFlagBits::e1) {
        uint32_t largest = width > height ? width : height;
        while (largest > 1) { largest >>= 1; ++m_mipLevels; }
    }

    // A count the caller decided beats one worked out here, because a computed
    // chain - each level its own integral rather than a filter of the one above
    // - has as many levels as the caller chose to compute and no more.
    if (explicitMipLevels > 0 && m_samples == vk::SampleCountFlagBits::e1) {
        m_mipLevels = explicitMipLevels;
    }

    // A cube is six faces, no more and no less. Asking for a cube with any
    // other layer count is a caller bug, and creating a plain array instead
    // would fail later at descriptor binding with a message about view types
    // that says nothing about why.
    if (cubeCompatible && m_arrayLayers != 6) {
        throw std::runtime_error("A cube-compatible image needs exactly 6 layers, got " +
                                 std::to_string(m_arrayLayers));
    }

    if (!m_allocator) {
        throw std::runtime_error("Cannot create VulkanImage with null VmaAllocator!");
    }

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent.width = width;
    imageInfo.extent.height = height;
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = m_mipLevels;
    imageInfo.arrayLayers = m_arrayLayers;
    imageInfo.format = static_cast<VkFormat>(m_format);
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    // Building the chain blits level N-1 into level N, so the image is both a
    // transfer source and a destination. Requested here rather than by the
    // caller: forgetting it produces a validation error at blit time, a long
    // way from the create call that caused it.
    if (m_mipLevels > 1) {
        usage |= vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
    }
    m_usage = usage;
    imageInfo.usage = static_cast<VkImageUsageFlags>(usage);
    imageInfo.samples = static_cast<VkSampleCountFlagBits>(m_samples);
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (cubeCompatible) imageInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    VkImage rawImage = VK_NULL_HANDLE;
    VkResult result = vmaCreateImage(
        m_allocator,
        &imageInfo,
        &allocInfo,
        &rawImage,
        &m_allocation,
        nullptr
    );

    if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to allocate 2D Image via VMA! VkResult: " + std::to_string(static_cast<int>(result)));
    }

    // Constructed, not assigned: on a 32-bit build a VkImage is a uint64_t, and
    // vulkan.hpp makes the conversion from it explicit there.
    m_image = vk::Image(rawImage);

    // Create Image View
    vk::ImageViewCreateInfo viewInfo{};
    viewInfo.image = m_image;
    viewInfo.viewType = cubeCompatible ? vk::ImageViewType::eCube
                      : (m_arrayLayers > 1 || arrayView ? vk::ImageViewType::e2DArray
                                                        : vk::ImageViewType::e2D);
    viewInfo.format = m_format;
    viewInfo.subresourceRange.aspectMask = aspectFlags;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = m_mipLevels;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = m_arrayLayers;

#if defined(__APPLE__)
    // The whole-array (or cube) view is only ever SAMPLED: every attachment is
    // one of the per-layer views below. Said so, MoltenVK creates it on a GPU
    // that cannot render to layered attachments - the iOS simulator's (GPU
    // family Apple 2) - which refuses an array view of any image that is an
    // attachment (VK_ERROR_FEATURE_NOT_PRESENT) unless the view's own usage
    // leaves the attachment bits out.
    const vk::ImageUsageFlags attachmentUsage = vk::ImageUsageFlagBits::eColorAttachment |
                                                vk::ImageUsageFlagBits::eDepthStencilAttachment |
                                                vk::ImageUsageFlagBits::eInputAttachment |
                                                vk::ImageUsageFlagBits::eTransientAttachment;
    vk::ImageViewUsageCreateInfo sampledOnly{};
    sampledOnly.usage = usage & ~attachmentUsage;
    if ((m_arrayLayers > 1 || arrayView) && (usage & attachmentUsage) && sampledOnly.usage) {
        viewInfo.pNext = &sampledOnly;
    }
#endif

    // The image exists by now, and a destructor does not run for an object whose
    // constructor throws: so a createImageView that fails here (out of memory, a
    // lost device) used to leave the allocation, and any views already made, with
    // nobody to free them. Everything made so far is released, then the error goes on.
    try {
        m_imageView = m_deviceRef.GetDevice().createImageView(viewInfo);

        // Per-layer views for framebuffer attachments. Only worth creating for an
        // array image; a single-layer image's own view already is one.
        if (m_arrayLayers > 1 || arrayView) {
            m_layerViews.reserve(m_arrayLayers);
            for (uint32_t layer = 0; layer < m_arrayLayers; ++layer) {
                vk::ImageViewCreateInfo layerInfo = viewInfo;
#if defined(__APPLE__)
                layerInfo.pNext = nullptr;   // these ARE the attachments: the image's full usage
#endif
                layerInfo.viewType = vk::ImageViewType::e2D;
                layerInfo.subresourceRange.baseArrayLayer = layer;
                layerInfo.subresourceRange.layerCount = 1;
                m_layerViews.push_back(m_deviceRef.GetDevice().createImageView(layerInfo));
            }
        }
    } catch (...) {
        releaseResources();
        throw;
    }
}

VulkanImage::~VulkanImage() {
    releaseResources();
}

void VulkanImage::releaseResources() noexcept {
    vk::Device device = m_deviceRef.GetDevice();

    if (m_sampler) {
        device.destroySampler(m_sampler);
        m_sampler = nullptr;
    }
    for (auto& [wrap, sampler] : m_otherWraps) {
        (void)wrap;
        if (sampler) device.destroySampler(sampler);
    }
    m_otherWraps.clear();

    for (auto view : m_layerViews) {
        if (view) device.destroyImageView(view);
    }
    m_layerViews.clear();

    if (m_imageView) {
        device.destroyImageView(m_imageView);
        m_imageView = nullptr;
    }

    if (m_image && m_allocation && m_allocator) {
        vmaDestroyImage(m_allocator, static_cast<VkImage>(m_image), m_allocation);
        m_image = nullptr;
        m_allocation = VK_NULL_HANDLE;
    }
}

void VulkanImage::CreateSampler(vk::Filter filter, vk::SamplerAddressMode addressMode) {
    m_filter = filter;
    m_addressMode = addressMode;
    m_sampler = makeSampler(filter, addressMode);
}

vk::Sampler VulkanImage::GetSampler(vk::SamplerAddressMode addressMode) {
    // Before CreateSampler there is nothing to copy, and a twin made from the
    // defaults would describe a sampler this image was never given.
    if (!m_sampler || addressMode == m_addressMode) return m_sampler;
    for (const auto& [wrap, sampler] : m_otherWraps) {
        if (wrap == addressMode) return sampler;
    }
    const vk::Sampler sampler = makeSampler(m_filter, addressMode);
    m_otherWraps.emplace_back(addressMode, sampler);
    return sampler;
}

vk::Sampler VulkanImage::makeSampler(vk::Filter filter, vk::SamplerAddressMode addressMode) const {
    vk::SamplerCreateInfo samplerInfo{};
    samplerInfo.magFilter = filter;
    samplerInfo.minFilter = filter;
    samplerInfo.addressModeU = addressMode;
    samplerInfo.addressModeV = addressMode;
    samplerInfo.addressModeW = addressMode;
    // Both were hardcoded off. Anisotropy is the filtering that matters at a
    // glancing angle, which is exactly where a mip chain alone goes blurry -
    // the two are complementary, not alternatives.
    // Not on a Nearest image: Nearest asks for the texels themselves, and anisotropic filtering takes several and averages them (lavapipe filtered such
    // a sampler bilinearly, however large the picture was drawn).
    // Nor on a depth image, whatever its filter: the ones a sampler reads are the shadow maps, and the scene shader reads them inside the light loop, behind
    // early returns and across the cascade blend, where implicit derivatives are undefined (it reads them at level 0 for that reason). A map has one mip level
    // and the same filter both ways, so anisotropy is the only way derivatives could reach the value of an implicit read, and a footprint built from undefined
    // ones can average any texels at all. The shader's own taps are the smoothing. test_gpupass holds that such a sampler reads at its point.
    const bool depth = m_format == vk::Format::eD16Unorm || m_format == vk::Format::eD32Sfloat || m_format == vk::Format::eX8D24UnormPack32 ||
                       m_format == vk::Format::eD16UnormS8Uint || m_format == vk::Format::eD24UnormS8Uint || m_format == vk::Format::eD32SfloatS8Uint;
    const bool anisotropy = m_deviceRef.SupportsAnisotropy() && filter != vk::Filter::eNearest && !depth;
    samplerInfo.anisotropyEnable = anisotropy ? VK_TRUE : VK_FALSE;
    samplerInfo.maxAnisotropy = anisotropy ? m_deviceRef.MaxAnisotropy() : 1.0f;
    samplerInfo.borderColor = vk::BorderColor::eIntOpaqueBlack;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable = VK_FALSE;
    samplerInfo.compareOp = vk::CompareOp::eAlways;
    // Here, so the other-wrap twins GetSampler(addressMode) makes inherit it.
    samplerInfo.mipmapMode = MipmapModeFor(filter);
    // maxLod defaults to 0, which pins sampling to the base level and makes a
    // mip chain that exists but is never read.
    samplerInfo.minLod = 0.0f;
    samplerInfo.maxLod = static_cast<float>(m_mipLevels);

    return m_deviceRef.GetDevice().createSampler(samplerInfo);
}

std::optional<VulkanImage::LayoutBarrier> VulkanImage::BarrierFor(vk::ImageLayout oldLayout,
                                                                  vk::ImageLayout newLayout) {
    if (oldLayout == vk::ImageLayout::eUndefined && newLayout == vk::ImageLayout::eTransferDstOptimal) {
        return LayoutBarrier{vk::AccessFlagBits::eNone, vk::AccessFlagBits::eTransferWrite,
                             vk::PipelineStageFlagBits::eTopOfPipe,
                             vk::PipelineStageFlagBits::eTransfer};
    }
    if (oldLayout == vk::ImageLayout::eTransferDstOptimal && newLayout == vk::ImageLayout::eShaderReadOnlyOptimal) {
        return LayoutBarrier{vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eShaderRead,
                             vk::PipelineStageFlagBits::eTransfer,
                             vk::PipelineStageFlagBits::eFragmentShader};
    }
    // An image a shader has been sampling, written again (UIImageStore::Update).
    // A write after a read needs an execution dependency and nothing more: reads
    // leave no writes to make available, so the source access is empty and the
    // source stage is the point. The copy must not begin until the fragment
    // shader that was sampling the old pixels has finished with them.
    if (oldLayout == vk::ImageLayout::eShaderReadOnlyOptimal && newLayout == vk::ImageLayout::eTransferDstOptimal) {
        return LayoutBarrier{vk::AccessFlags{}, vk::AccessFlagBits::eTransferWrite,
                             vk::PipelineStageFlagBits::eFragmentShader,
                             vk::PipelineStageFlagBits::eTransfer};
    }
    return std::nullopt;
}

void VulkanImage::TransitionLayout(
    VulkanDevice& device,
    vk::CommandPool commandPool,
    vk::Image image,
    vk::ImageLayout oldLayout,
    vk::ImageLayout newLayout) {

    // Before anything is allocated: refusing a pair after the command buffer is
    // allocated and begun used to leave it recording and never freed.
    const std::optional<LayoutBarrier> table = BarrierFor(oldLayout, newLayout);
    if (!table) {
        throw std::invalid_argument("Unsupported layout transition!");
    }

    vk::CommandBufferAllocateInfo allocInfo{};
    allocInfo.level = vk::CommandBufferLevel::ePrimary;
    allocInfo.commandPool = commandPool;
    allocInfo.commandBufferCount = 1;

    vk::CommandBuffer commandBuffer = device.GetDevice().allocateCommandBuffers(allocInfo)[0];

    vk::CommandBufferBeginInfo beginInfo{};
    beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    commandBuffer.begin(beginInfo);

    vk::ImageMemoryBarrier barrier{};
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
    barrier.subresourceRange.baseMipLevel = 0;
    // VK_REMAINING_MIP_LEVELS: this helper is used on images with a chain now,
    // and transitioning only level 0 would leave the rest in eUndefined - which
    // a sampler reading them treats as containing anything at all.
    barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;

    barrier.srcAccessMask = table->srcAccess;
    barrier.dstAccessMask = table->dstAccess;
    const vk::PipelineStageFlags sourceStage = table->srcStage;
    const vk::PipelineStageFlags destinationStage = table->dstStage;

    commandBuffer.pipelineBarrier(
        sourceStage, destinationStage,
        vk::DependencyFlags(),
        0, nullptr,
        0, nullptr,
        1, &barrier
    );

    commandBuffer.end();

    vk::SubmitInfo submitInfo{};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    vk::Result submitRes = device.GetGraphicsQueue().submit(1, &submitInfo, nullptr);
    if (submitRes != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to submit image layout transition command buffer!");
    }

    { Profiler::DrainScope drain; device.GetGraphicsQueue().waitIdle(); }
    device.GetDevice().freeCommandBuffers(commandPool, 1, &commandBuffer);
}

bool VulkanImage::GenerateMipmaps(
    VulkanDevice& device,
    vk::CommandPool commandPool,
    vk::Image image,
    vk::Format format,
    uint32_t width,
    uint32_t height,
    uint32_t mipLevels) {

    // Blitting with eLinear against a format whose optimal tiling does not
    // support linear filtering is invalid usage, not a quality compromise. The
    // caller is told so it can decide; the levels are still transitioned, so
    // the image remains samplable with only level 0 populated rather than left
    // in eUndefined.
    const vk::FormatProperties properties =
        device.GetPhysicalDevice().getFormatProperties(format);
    const bool canFilter = static_cast<bool>(
        properties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eSampledImageFilterLinear);

    vk::CommandBufferAllocateInfo allocInfo{};
    allocInfo.level = vk::CommandBufferLevel::ePrimary;
    allocInfo.commandPool = commandPool;
    allocInfo.commandBufferCount = 1;
    vk::CommandBuffer cmd = device.GetDevice().allocateCommandBuffers(allocInfo)[0];

    vk::CommandBufferBeginInfo beginInfo{};
    beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    cmd.begin(beginInfo);

    vk::ImageMemoryBarrier barrier{};
    barrier.image = image;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;
    barrier.subresourceRange.levelCount = 1;

    // Every level arrives in eTransferDstOptimal, because the whole image was
    // transitioned there before the buffer copy that filled level 0.
    int32_t mipWidth = static_cast<int32_t>(width);
    int32_t mipHeight = static_cast<int32_t>(height);

    const uint32_t levels = canFilter ? mipLevels : 1;

    for (uint32_t level = 1; level < levels; ++level) {
        // Level-1 becomes a transfer source, and waits for the write that
        // produced it - the buffer copy for level 0, the previous blit after.
        barrier.subresourceRange.baseMipLevel = level - 1;
        barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
        barrier.newLayout = vk::ImageLayout::eTransferSrcOptimal;
        barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
        barrier.dstAccessMask = vk::AccessFlagBits::eTransferRead;
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                            vk::PipelineStageFlagBits::eTransfer,
                            vk::DependencyFlags(), 0, nullptr, 0, nullptr, 1, &barrier);

        // Halve, but never below 1: a 512x8 texture reaches height 1 while its
        // width is still 64, and a zero extent is an invalid blit.
        const int32_t nextWidth = mipWidth > 1 ? mipWidth / 2 : 1;
        const int32_t nextHeight = mipHeight > 1 ? mipHeight / 2 : 1;

        vk::ImageBlit blit{};
        blit.srcOffsets[0] = vk::Offset3D{0, 0, 0};
        blit.srcOffsets[1] = vk::Offset3D{mipWidth, mipHeight, 1};
        blit.srcSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
        blit.srcSubresource.mipLevel = level - 1;
        blit.srcSubresource.baseArrayLayer = 0;
        blit.srcSubresource.layerCount = 1;
        blit.dstOffsets[0] = vk::Offset3D{0, 0, 0};
        blit.dstOffsets[1] = vk::Offset3D{nextWidth, nextHeight, 1};
        blit.dstSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
        blit.dstSubresource.mipLevel = level;
        blit.dstSubresource.baseArrayLayer = 0;
        blit.dstSubresource.layerCount = 1;

        cmd.blitImage(image, vk::ImageLayout::eTransferSrcOptimal,
                      image, vk::ImageLayout::eTransferDstOptimal,
                      1, &blit, vk::Filter::eLinear);

        // And straight to shader-read, since nothing else will touch it.
        barrier.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
        barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        barrier.srcAccessMask = vk::AccessFlagBits::eTransferRead;
        barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                            vk::PipelineStageFlagBits::eFragmentShader,
                            vk::DependencyFlags(), 0, nullptr, 0, nullptr, 1, &barrier);

        mipWidth = nextWidth;
        mipHeight = nextHeight;
    }

    // The last level was never a blit source, so it is still eTransferDst.
    // When the format cannot be filtered this covers every level from 0 up,
    // which is what leaves the image samplable rather than undefined.
    barrier.subresourceRange.baseMipLevel = levels - 1;
    barrier.subresourceRange.levelCount = canFilter ? 1 : VK_REMAINING_MIP_LEVELS;
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eFragmentShader,
                        vk::DependencyFlags(), 0, nullptr, 0, nullptr, 1, &barrier);

    cmd.end();

    vk::SubmitInfo submitInfo{};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &cmd;
    const vk::Result submitRes = device.GetGraphicsQueue().submit(1, &submitInfo, nullptr);
    if (submitRes != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to submit mipmap generation command buffer!");
    }
    { Profiler::DrainScope drain; device.GetGraphicsQueue().waitIdle(); }
    device.GetDevice().freeCommandBuffers(commandPool, 1, &cmd);

    return canFilter;
}

void VulkanImage::UploadLayeredImage(
    VulkanDevice& device,
    vk::CommandPool commandPool,
    vk::Buffer staging,
    vk::Image image,
    uint32_t layerCount,
    uint32_t mipLevels,
    const std::vector<vk::BufferImageCopy>& regions) {

    if (regions.empty()) return;

    vk::CommandBufferAllocateInfo allocInfo{};
    allocInfo.level = vk::CommandBufferLevel::ePrimary;
    allocInfo.commandPool = commandPool;
    allocInfo.commandBufferCount = 1;

    vk::CommandBuffer commandBuffer = device.GetDevice().allocateCommandBuffers(allocInfo)[0];

    vk::CommandBufferBeginInfo beginInfo{};
    beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    commandBuffer.begin(beginInfo);

    vk::ImageMemoryBarrier barrier{};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = mipLevels;
    barrier.subresourceRange.baseArrayLayer = 0;
    // EVERY layer, not one. A cube face left in eUndefined is one a sampler
    // reads as containing anything at all, and the face that gets it is
    // whichever the light happens to come from.
    barrier.subresourceRange.layerCount = layerCount;

    barrier.oldLayout = vk::ImageLayout::eUndefined;
    barrier.newLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.srcAccessMask = vk::AccessFlagBits::eNone;
    barrier.dstAccessMask = vk::AccessFlagBits::eTransferWrite;
    commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe,
                                  vk::PipelineStageFlagBits::eTransfer, vk::DependencyFlags(), 0,
                                  nullptr, 0, nullptr, 1, &barrier);

    commandBuffer.copyBufferToImage(staging, image, vk::ImageLayout::eTransferDstOptimal,
                                    static_cast<uint32_t>(regions.size()), regions.data());

    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
    commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                                  vk::PipelineStageFlagBits::eFragmentShader,
                                  vk::DependencyFlags(), 0, nullptr, 0, nullptr, 1, &barrier);

    commandBuffer.end();

    vk::SubmitInfo submitInfo{};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    const vk::Result submitted = device.GetGraphicsQueue().submit(1, &submitInfo, nullptr);
    if (submitted != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to submit a layered image upload!");
    }

    { Profiler::DrainScope drain; device.GetGraphicsQueue().waitIdle(); }
    device.GetDevice().freeCommandBuffers(commandPool, 1, &commandBuffer);
}

void VulkanImage::CopyBufferToImage(
    VulkanDevice& device,
    vk::CommandPool commandPool,
    vk::Buffer buffer,
    vk::Image image,
    uint32_t width,
    uint32_t height) {

    vk::CommandBufferAllocateInfo allocInfo{};
    allocInfo.level = vk::CommandBufferLevel::ePrimary;
    allocInfo.commandPool = commandPool;
    allocInfo.commandBufferCount = 1;

    vk::CommandBuffer commandBuffer = device.GetDevice().allocateCommandBuffers(allocInfo)[0];

    vk::CommandBufferBeginInfo beginInfo{};
    beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    commandBuffer.begin(beginInfo);

    vk::BufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = vk::Offset3D{0, 0, 0};
    region.imageExtent = vk::Extent3D{width, height, 1};

    commandBuffer.copyBufferToImage(buffer, image, vk::ImageLayout::eTransferDstOptimal, 1, &region);
    commandBuffer.end();

    vk::SubmitInfo submitInfo{};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    vk::Result submitRes = device.GetGraphicsQueue().submit(1, &submitInfo, nullptr);
    if (submitRes != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to submit buffer-to-image copy command buffer!");
    }

    { Profiler::DrainScope drain; device.GetGraphicsQueue().waitIdle(); }
    device.GetDevice().freeCommandBuffers(commandPool, 1, &commandBuffer);
}

uint64_t VulkanImage::GetAllocationBytes() const {
    if (!m_allocation) return 0;
    VmaAllocationInfo info{};
    vmaGetAllocationInfo(m_allocator, m_allocation, &info);
    return info.size;
}

} // namespace Supersonic
