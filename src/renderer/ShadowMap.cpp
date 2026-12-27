#include "renderer/ShadowMap.hpp"
#include "core/Log.hpp"

#include <array>
#include <iostream>
#include <utility>

namespace Supersonic {

ShadowMap::Images::~Images() {
    for (auto framebuffer : framebuffers) {
        if (framebuffer) device.destroyFramebuffer(framebuffer);
    }
    framebuffers.clear();
    depth.reset();
}

ShadowMap::Images& ShadowMap::Images::operator=(Images&& other) noexcept {
    std::swap(device, other.device);
    std::swap(resolution, other.resolution);
    std::swap(layers, other.layers);
    depth.swap(other.depth);
    framebuffers.swap(other.framebuffers);
    return *this;
}

ShadowMap::ShadowMap(VulkanDevice& device, uint32_t resolution, uint32_t layerCount, const char* name)
    : m_deviceRef(device), m_name(name) {

    // This image is SAMPLED, not just used as an attachment, so the generic
    // FindDepthFormat is not sufficient: it can return a depth/stencil format,
    // which would need a single-aspect view to sample, and linear filtering of
    // depth is only guaranteed where the driver advertises it.
    const vk::PhysicalDevice physical = m_deviceRef.GetPhysicalDevice();

    const auto supports = [&](vk::Format format, vk::FormatFeatureFlags features) {
        const vk::FormatProperties properties = physical.getFormatProperties(format);
        return (properties.optimalTilingFeatures & features) == features;
    };

    constexpr auto kAttachment = vk::FormatFeatureFlagBits::eDepthStencilAttachment;
    constexpr auto kSampled = vk::FormatFeatureFlagBits::eSampledImage;

    if (supports(vk::Format::eD32Sfloat, kAttachment | kSampled)) {
        m_format = vk::Format::eD32Sfloat;
    } else if (supports(vk::Format::eD16Unorm, kAttachment | kSampled)) {
        m_format = vk::Format::eD16Unorm;
    } else {
        m_format = m_deviceRef.FindDepthFormat();
        SUPERSONIC_LOG_ERROR("ShadowMap") << "No sampleable depth-only format; falling back to "
                  << vk::to_string(m_format) << "." << std::endl;
    }

    // Linear filtering of a depth image is an optional feature. Falling back to
    // nearest costs almost nothing here because the 3x3 PCF kernel in
    // shader.frag already does the smoothing.
    m_filter = supports(m_format, vk::FormatFeatureFlagBits::eSampledImageFilterLinear)
             ? vk::Filter::eLinear
             : vk::Filter::eNearest;

    createRenderPass();
    m_images = Build(resolution == 0 ? 1024 : resolution, layerCount == 0 ? 1 : layerCount);

    SUPERSONIC_LOG_INFO("ShadowMap") << "Created " << m_images.layers << " x " << m_images.resolution << "x"
              << m_images.resolution << " shadow map layer(s) (" << vk::to_string(m_format) << ", "
              << (m_filter == vk::Filter::eLinear ? "linear" : "nearest") << " filter)." << std::endl;
}

ShadowMap::~ShadowMap() {
    vk::Device device = m_deviceRef.GetDevice();
    { const Images gone = std::move(m_images); }   // the framebuffers and image before the render pass they were made against

    if (m_renderPass) {
        device.destroyRenderPass(m_renderPass);
        m_renderPass = nullptr;
    }
}

void ShadowMap::createRenderPass() {
    // Depth only: no colour attachment at all.
    vk::AttachmentDescription depthAttachment{};
    depthAttachment.format = m_format;
    depthAttachment.samples = vk::SampleCountFlagBits::e1;
    depthAttachment.loadOp = vk::AttachmentLoadOp::eClear;
    depthAttachment.storeOp = vk::AttachmentStoreOp::eStore;  // sampled afterwards
    depthAttachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    depthAttachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    depthAttachment.initialLayout = vk::ImageLayout::eUndefined;
    depthAttachment.finalLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;

    vk::AttachmentReference depthRef{};
    depthRef.attachment = 0;
    depthRef.layout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.colorAttachmentCount = 0;
    subpass.pDepthStencilAttachment = &depthRef;

    // Same two-sided hazard as the offscreen target: this image is written here
    // and sampled by the scene pass, with frames overlapping.
    std::array<vk::SubpassDependency, 2> dependencies{};

    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = vk::PipelineStageFlagBits::eFragmentShader
                                 | vk::PipelineStageFlagBits::eLateFragmentTests;
    dependencies[0].srcAccessMask = vk::AccessFlagBits::eShaderRead
                                  | vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    dependencies[0].dstStageMask = vk::PipelineStageFlagBits::eEarlyFragmentTests;
    dependencies[0].dstAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentWrite;

    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = vk::PipelineStageFlagBits::eLateFragmentTests;
    dependencies[1].srcAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    dependencies[1].dstStageMask = vk::PipelineStageFlagBits::eFragmentShader;
    dependencies[1].dstAccessMask = vk::AccessFlagBits::eShaderRead;

    vk::RenderPassCreateInfo info{};
    info.attachmentCount = 1;
    info.pAttachments = &depthAttachment;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = static_cast<uint32_t>(dependencies.size());
    info.pDependencies = dependencies.data();

    m_renderPass = m_deviceRef.GetDevice().createRenderPass(info);
}

ShadowMap::Images ShadowMap::Build(uint32_t resolution, uint32_t layerCount) const {
    Images images;
    images.device = m_deviceRef.GetDevice();
    images.resolution = resolution;
    images.layers = layerCount;
    images.depth = std::make_unique<VulkanImage>(
        m_deviceRef, resolution, resolution, m_format,
        vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled,
        vk::ImageAspectFlagBits::eDepth,
        layerCount, vk::SampleCountFlagBits::e1, false, false, 0, /*arrayView=*/true);
    m_deviceRef.Name(images.depth->GetImage(), m_name);

    // Clamp to edge: fragments outside the light frustum sample the border
    // depth rather than wrapping and producing phantom shadows on the far side
    // of the scene. The shader also range-checks the projected coordinate.
    images.depth->CreateSampler(m_filter, vk::SamplerAddressMode::eClampToEdge);

    // One framebuffer per cascade, each bound to a single-layer view. Four
    // render pass instances in the same command buffer, rather than one
    // multiview pass: multiview would rasterise every caster into every layer,
    // which throws away exactly the per-cascade culling the depth pass exists
    // to do.
    images.framebuffers.reserve(layerCount);
    for (uint32_t layer = 0; layer < layerCount; ++layer) {
        vk::ImageView attachment = images.depth->GetLayerView(layer);

        vk::FramebufferCreateInfo info{};
        info.renderPass = m_renderPass;
        info.attachmentCount = 1;
        info.pAttachments = &attachment;
        info.width = resolution;
        info.height = resolution;
        info.layers = 1;

        images.framebuffers.push_back(m_deviceRef.GetDevice().createFramebuffer(info));
    }
    return images;
}

void ShadowMap::Adopt(Images&& images) noexcept {
    const Images old = std::move(m_images);
    m_images = std::move(images);
}

} // namespace Supersonic
