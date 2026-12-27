#include "renderer/PointShadowMap.hpp"
#include "core/Log.hpp"

#include <array>
#include <iostream>
#include <utility>

namespace Supersonic {

PointShadowMap::Images::~Images() {
    for (auto framebuffer : framebuffers) {
        if (framebuffer) device.destroyFramebuffer(framebuffer);
    }
    framebuffers.clear();
    descriptorInfos.clear();
    for (auto& cube : cubes) cube.reset();
}

PointShadowMap::Images& PointShadowMap::Images::operator=(Images&& other) noexcept {
    std::swap(device, other.device);
    std::swap(resolution, other.resolution);
    std::swap(casters, other.casters);
    cubes.swap(other.cubes);
    framebuffers.swap(other.framebuffers);
    descriptorInfos.swap(other.descriptorInfos);
    return *this;
}

PointShadowMap::PointShadowMap(VulkanDevice& device, uint32_t resolution, uint32_t casters)
    : m_deviceRef(device) {

    // Same requirement as the cascaded map: sampled as well as attached, so a
    // depth/stencil format would need a single-aspect view and is avoided.
    const vk::PhysicalDevice physical = m_deviceRef.GetPhysicalDevice();
    const auto supports = [&](vk::Format format, vk::FormatFeatureFlags features) {
        return (physical.getFormatProperties(format).optimalTilingFeatures & features) == features;
    };

    constexpr auto kNeeded = vk::FormatFeatureFlagBits::eDepthStencilAttachment |
                             vk::FormatFeatureFlagBits::eSampledImage;

    if (supports(vk::Format::eD32Sfloat, kNeeded)) {
        m_format = vk::Format::eD32Sfloat;
    } else if (supports(vk::Format::eD16Unorm, kNeeded)) {
        m_format = vk::Format::eD16Unorm;
    } else {
        m_format = m_deviceRef.FindDepthFormat();
        SUPERSONIC_LOG_ERROR("PointShadowMap") << "No sampleable depth-only format; falling back to "
                  << vk::to_string(m_format) << "." << std::endl;
    }

    createRenderPass();
    m_images = Build(resolution == 0 ? 512 : resolution, casters == 0 ? 1 : casters);

    SUPERSONIC_LOG_INFO("PointShadowMap") << "Created " << m_images.casters << " x "
              << m_images.resolution << "x" << m_images.resolution << " cube shadow map(s) ("
              << vk::to_string(m_format) << ")." << std::endl;
}

PointShadowMap::~PointShadowMap() {
    vk::Device device = m_deviceRef.GetDevice();
    { const Images gone = std::move(m_images); }   // before the render pass they were made against

    if (m_renderPass) {
        device.destroyRenderPass(m_renderPass);
        m_renderPass = nullptr;
    }
}

void PointShadowMap::createRenderPass() {
    vk::AttachmentDescription depth{};
    depth.format = m_format;
    depth.samples = vk::SampleCountFlagBits::e1;
    depth.loadOp = vk::AttachmentLoadOp::eClear;
    depth.storeOp = vk::AttachmentStoreOp::eStore;   // sampled by the scene pass
    depth.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    depth.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    depth.initialLayout = vk::ImageLayout::eUndefined;
    depth.finalLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;

    vk::AttachmentReference depthRef{};
    depthRef.attachment = 0;
    depthRef.layout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.colorAttachmentCount = 0;
    subpass.pDepthStencilAttachment = &depthRef;

    // Two-sided, like every other target here: written in this pass, sampled by
    // the scene pass, and frames overlap.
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
    info.pAttachments = &depth;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = static_cast<uint32_t>(dependencies.size());
    info.pDependencies = dependencies.data();

    m_renderPass = m_deviceRef.GetDevice().createRenderPass(info);
}

PointShadowMap::Images PointShadowMap::Build(uint32_t resolution, uint32_t casters) const {
    Images images;
    images.device = m_deviceRef.GetDevice();
    images.resolution = resolution;
    images.casters = casters;
    images.framebuffers.reserve(casters * PointShadow::kFaceCount);
    images.descriptorInfos.reserve(PointShadow::kMaxShadowCasters);

    for (uint32_t caster = 0; caster < casters; ++caster) {
        images.cubes[caster] = std::make_unique<VulkanImage>(
            m_deviceRef, resolution, resolution, m_format,
            vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled,
            vk::ImageAspectFlagBits::eDepth,
            PointShadow::kFaceCount,
            vk::SampleCountFlagBits::e1,
            /*cubeCompatible=*/true);
        m_deviceRef.Name(images.cubes[caster]->GetImage(), "Shadow point cube " + std::to_string(caster));

        // Clamp: a direction that lands exactly on a face edge must not wrap to
        // the opposite side of the cube and shadow the fragment with geometry
        // behind the light.
        images.cubes[caster]->CreateSampler(vk::Filter::eNearest, vk::SamplerAddressMode::eClampToEdge);

        // One framebuffer per face, each attached to that face's single layer.
        for (uint32_t face = 0; face < PointShadow::kFaceCount; ++face) {
            vk::ImageView attachment = images.cubes[caster]->GetLayerView(face);

            vk::FramebufferCreateInfo info{};
            info.renderPass = m_renderPass;
            info.attachmentCount = 1;
            info.pAttachments = &attachment;
            info.width = resolution;
            info.height = resolution;
            info.layers = 1;

            images.framebuffers.push_back(m_deviceRef.GetDevice().createFramebuffer(info));
        }

        // Populated for every slot whether or not a light is using it, so the
        // descriptor set is always complete. An unwritten descriptor is
        // undefined behaviour the moment any shader reads the array, even in a
        // branch it never takes.
        vk::DescriptorImageInfo descriptor{};
        descriptor.imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
        descriptor.imageView = images.cubes[caster]->GetImageView();
        descriptor.sampler = images.cubes[caster]->GetSampler();
        images.descriptorInfos.push_back(descriptor);
    }
    // The shader's array is of the capacity, and an unwritten element is undefined behaviour: the rest name the first cube, which no lamp past the budget reads.
    while (images.descriptorInfos.size() < PointShadow::kMaxShadowCasters) images.descriptorInfos.push_back(images.descriptorInfos.front());
    return images;
}

void PointShadowMap::Adopt(Images&& images) noexcept {
    const Images old = std::move(m_images);
    m_images = std::move(images);
}

vk::Framebuffer PointShadowMap::GetFramebuffer(uint32_t caster, uint32_t face) const {
    const size_t index = static_cast<size_t>(caster) * PointShadow::kFaceCount + face;
    return index < m_images.framebuffers.size() ? m_images.framebuffers[index] : nullptr;
}

} // namespace Supersonic
