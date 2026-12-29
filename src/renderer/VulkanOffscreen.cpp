#include "renderer/VulkanOffscreen.hpp"
#include "renderer/VulkanHandle.hpp"
#include "core/Profiler.hpp"
#include "core/Log.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace Supersonic {

VulkanOffscreen::VulkanOffscreen(VulkanDevice& device, uint32_t width, uint32_t height, vk::SampleCountFlagBits maxSamples,
                                 vk::PipelineCache pipelineCache, bool fxaaAllowed)
    : m_deviceRef(device), m_width(width > 0 ? width : 1), m_height(height > 0 ? height : 1), m_pipelineCache(pipelineCache),
      m_fxaaAllowed(fxaaAllowed) {
    
    // Chosen before anything else: the render pass, the images and every
    // pipeline drawing into this target all have to agree on it.
    m_samples = m_deviceRef.GetMaxUsableSampleCount(maxSamples);

    // Before the driver is asked for the render pass and the images (RGBA16F colour and depth at this
    // sample count, the largest allocation of the start): the line a log ends on if it dies there.
    SUPERSONIC_LOG_INFO("VulkanOffscreen") << "Creating Offscreen Render Target (" << m_width << "x" << m_height
              << ", " << static_cast<uint32_t>(m_samples) << "x MSAA)..." << std::endl;

    // The bloom chain loads shaders, and a constructor that throws never runs its destructor: without this a missing blob left the render pass, the framebuffer
    // and the sampler alive on a device that was then destroyed.
    try {
        createRenderPass();
        createResources();
        createFramebuffer();
        createSamplerAndTextureID();
        createBloom();
    } catch (...) {
        destroy();
        throw;
    }

    SUPERSONIC_LOG_INFO("VulkanOffscreen") << "Created Offscreen Render Target (" << m_width << "x" << m_height
              << ", " << static_cast<uint32_t>(m_samples) << "x MSAA)." << std::endl;
}

VulkanOffscreen::~VulkanOffscreen() {
    destroy();
}

void VulkanOffscreen::destroy() {
    cleanup();
    if (m_renderPass) {
        m_deviceRef.GetDevice().destroyRenderPass(m_renderPass);
        m_renderPass = nullptr;
    }
}

void VulkanOffscreen::cleanup() {
    vk::Device device = m_deviceRef.GetDevice();

    if (m_textureID != 0) {
        ImGui_ImplVulkan_RemoveTexture(HandleFromU64<VkDescriptorSet>(m_textureID));
        m_textureID = 0;
    }

    if (m_sampler) {
        device.destroySampler(m_sampler);
        m_sampler = nullptr;
    }

    if (m_framebuffer) {
        device.destroyFramebuffer(m_framebuffer);
        m_framebuffer = nullptr;
    }

    // Before the images it samples.
    m_bloom.reset();

    m_depthImage.reset();
    m_colorImage.reset();
    m_resolveImage.reset();
}

void VulkanOffscreen::RequestResize(uint32_t width, uint32_t height) {
    // Only records intent. Actually destroying and rebuilding the framebuffer
    // here would be a use-after-free: this is called while building the ImGui
    // frame, at which point DrawFrame has already recorded a render pass
    // referencing the current framebuffer into a command buffer that has not
    // been submitted yet. vkDeviceWaitIdle does not help - it drains submitted
    // work, and the offending buffer is still in the recording state.
    m_pendingWidth = width;
    m_pendingHeight = height;
}

bool VulkanOffscreen::ApplyPendingResize() {
    if (m_pendingWidth == 0 || m_pendingHeight == 0) return false;
    if (m_pendingWidth == m_width && m_pendingHeight == m_height) return false;

    m_width = m_pendingWidth;
    m_height = m_pendingHeight;

    // Safe here: called from the top of the frame, before any recording begins.
    rebuildTarget();

    SUPERSONIC_LOG_INFO("VulkanOffscreen") << "Resized Offscreen Viewport Target (" << m_width << "x" << m_height << ")." << std::endl;
    return true;
}

void VulkanOffscreen::rebuildTarget() {
    { Profiler::DrainScope drain; m_deviceRef.GetDevice().waitIdle(); }
    cleanup();

    createResources();
    createFramebuffer();
    createSamplerAndTextureID();
    createBloom();
}

void VulkanOffscreen::SetSceneReadable(bool readable) {
    if (readable == m_sceneReadable) return;
    m_sceneReadable = readable;
    // The images are made with their usage, and the constructor made them: this is a change that needs new ones.
    // Nothing exists to rebuild before the first resize has built a target, and it is built by the constructor.
    if (m_bloom) {
        rebuildTarget();
        SUPERSONIC_LOG_INFO("VulkanOffscreen") << "Scene image " << (readable ? "readable" : "not readable")
                                               << " (rebuilt at " << m_width << "x" << m_height << ")." << std::endl;
    }
}

vk::Image VulkanOffscreen::GetSceneImage() const {
    if (m_resolveImage) return m_resolveImage->GetImage();
    // Multisampled with no resolve cannot happen; single-sample, the colour image is the scene image.
    return m_colorImage && m_samples == vk::SampleCountFlagBits::e1 ? m_colorImage->GetImage() : vk::Image{};
}

vk::ImageUsageFlags VulkanOffscreen::GetSceneImageUsage() const {
    if (m_resolveImage) return m_resolveImage->GetUsage();
    return m_colorImage && m_samples == vk::SampleCountFlagBits::e1 ? m_colorImage->GetUsage() : vk::ImageUsageFlags{};
}

void VulkanOffscreen::createRenderPass() {
    // 1. Offscreen Color Attachment (Final layout = eShaderReadOnlyOptimal for ImGui sampling)
    //
    // kColorFormat is BloomPass::kHdrFormat - R16G16B16A16Sfloat. This target
    // holds LINEAR, UNBOUNDED scene radiance, not a displayable image.
    //
    // This comment used to say "UNORM, not SRGB - shader.frag already encodes
    // to sRGB itself", which described the chain before bloom existed and had
    // been wrong ever since. It is worth correcting rather than deleting,
    // because acting on it is silent: an 8-bit target clamps every value above
    // 1.0, which is precisely the set of pixels the bright pass exists to find,
    // so bloom stops working and no validation layer says a word.
    //
    // Tone mapping and the single sRGB encode both happen at the end of the
    // chain, in bloom_composite.frag, which writes into BloomPass::kOutputFormat
    // (R8G8B8A8Unorm). UNORM there, for the original reason: ImGui samples that
    // image and blits it to the swapchain with no colour conversion, so an SRGB
    // attachment would encode a second time and nothing downstream would cancel
    // it. One encode, still - just no longer here.
    const bool multisampled = m_samples != vk::SampleCountFlagBits::e1;

    vk::AttachmentDescription colorAttachment{};
    colorAttachment.format = kColorFormat;
    colorAttachment.samples = m_samples;
    colorAttachment.loadOp = vk::AttachmentLoadOp::eClear;
    // Nothing reads the multisampled image after the pass: the resolve is what
    // survives, so storing the samples would be pure bandwidth.
    colorAttachment.storeOp = multisampled ? vk::AttachmentStoreOp::eDontCare
                                           : vk::AttachmentStoreOp::eStore;
    colorAttachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    colorAttachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    colorAttachment.initialLayout = vk::ImageLayout::eUndefined;
    colorAttachment.finalLayout = multisampled ? vk::ImageLayout::eColorAttachmentOptimal
                                               : vk::ImageLayout::eShaderReadOnlyOptimal;

    vk::AttachmentReference colorAttachmentRef{};
    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout = vk::ImageLayout::eColorAttachmentOptimal;

    // The single-sample image ImGui samples. A multisampled image cannot be
    // sampled in a shader at all, so with MSAA on this is the only one that can
    // be shown.
    vk::AttachmentDescription resolveAttachment{};
    resolveAttachment.format = kColorFormat;
    resolveAttachment.samples = vk::SampleCountFlagBits::e1;
    resolveAttachment.loadOp = vk::AttachmentLoadOp::eDontCare;
    resolveAttachment.storeOp = vk::AttachmentStoreOp::eStore;
    resolveAttachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    resolveAttachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    resolveAttachment.initialLayout = vk::ImageLayout::eUndefined;
    resolveAttachment.finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

    vk::AttachmentReference resolveAttachmentRef{};
    resolveAttachmentRef.attachment = 2;
    resolveAttachmentRef.layout = vk::ImageLayout::eColorAttachmentOptimal;

    // 2. Offscreen Depth Attachment
    vk::AttachmentDescription depthAttachment{};
    depthAttachment.format = m_deviceRef.FindDepthFormat();
    depthAttachment.samples = m_samples;
    depthAttachment.loadOp = vk::AttachmentLoadOp::eClear;
    depthAttachment.storeOp = vk::AttachmentStoreOp::eDontCare;
    depthAttachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    depthAttachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    depthAttachment.initialLayout = vk::ImageLayout::eUndefined;
    depthAttachment.finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

    vk::AttachmentReference depthAttachmentRef{};
    depthAttachmentRef.attachment = 1;
    depthAttachmentRef.layout = vk::ImageLayout::eDepthStencilAttachmentOptimal;

    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;
    subpass.pResolveAttachments = multisampled ? &resolveAttachmentRef : nullptr;
    subpass.pDepthStencilAttachment = &depthAttachmentRef;

    // Two dependencies, because this image is both written here and sampled by
    // ImGui in the swapchain pass, with MAX_FRAMES_IN_FLIGHT frames overlapping.
    std::array<vk::SubpassDependency, 2> dependencies{};

    // Frame N+1 must not touch this image while frame N is still using it. A
    // single colour/depth target is shared by MAX_FRAMES_IN_FLIGHT frames, so
    // there are two distinct hazards to cover:
    //   WRITE_AFTER_READ  - N+1's clear vs N's ImGui sample (eFragmentShader /
    //                       eShaderRead)
    //   WRITE_AFTER_WRITE - N+1's loadOp clear vs N's storeOp write
    //                       (eColorAttachmentWrite / eDepthStencilAttachmentWrite)
    // Declaring only eShaderRead left the write-after-write uncovered, which
    // synchronization validation reports at every vkQueueSubmit.
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput
                                 | vk::PipelineStageFlagBits::eLateFragmentTests
                                 | vk::PipelineStageFlagBits::eFragmentShader;
    dependencies[0].srcAccessMask = vk::AccessFlagBits::eShaderRead
                                  | vk::AccessFlagBits::eColorAttachmentWrite
                                  | vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    dependencies[0].dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput
                                 | vk::PipelineStageFlagBits::eEarlyFragmentTests;
    dependencies[0].dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite
                                  | vk::AccessFlagBits::eDepthStencilAttachmentWrite;

    // READ_AFTER_WRITE: make the colour write visible to ImGui's sampled read.
    // Without this the viewport can present a stale or torn frame.
    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    dependencies[1].srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;
    dependencies[1].dstStageMask = vk::PipelineStageFlagBits::eFragmentShader;
    dependencies[1].dstAccessMask = vk::AccessFlagBits::eShaderRead;

    const std::array<vk::AttachmentDescription, 3> attachments = {
        colorAttachment, depthAttachment, resolveAttachment
    };

    vk::RenderPassCreateInfo renderPassInfo{};
    renderPassInfo.attachmentCount = multisampled ? 3u : 2u;
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = static_cast<uint32_t>(dependencies.size());
    renderPassInfo.pDependencies = dependencies.data();

    m_renderPass = m_deviceRef.GetDevice().createRenderPass(renderPassInfo);
}

void VulkanOffscreen::createResources() {
    const bool multisampled = m_samples != vk::SampleCountFlagBits::e1;

    // eTransientAttachment would be the ideal usage for the multisampled colour
    // and depth, since neither outlives the pass - but it requires lazily
    // allocated memory that VMA is not being asked for here, so plain
    // attachment usage it is.
    //
    // SetSceneReadable adds eTransferSrc to the HDR scene image, at BOTH of the places it is made: here, when it is
    // the single-sample colour image, and below, when it is the resolve target. The multisampled colour image is
    // never the scene image and is left alone (a multisampled image cannot be copied from at all).
    const vk::ImageUsageFlags readable =
        m_sceneReadable ? vk::ImageUsageFlags(vk::ImageUsageFlagBits::eTransferSrc) : vk::ImageUsageFlags{};
    m_colorImage = std::make_unique<VulkanImage>(
        m_deviceRef,
        m_width,
        m_height,
        kColorFormat,
        multisampled ? vk::ImageUsageFlags(vk::ImageUsageFlagBits::eColorAttachment)
                     : (vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled | readable),
        vk::ImageAspectFlagBits::eColor,
        1,
        m_samples
    );
    m_deviceRef.Name(m_colorImage->GetImage(), "Scene color");

    vk::Format depthFormat = m_deviceRef.FindDepthFormat();
    m_depthImage = std::make_unique<VulkanImage>(
        m_deviceRef,
        m_width,
        m_height,
        depthFormat,
        vk::ImageUsageFlagBits::eDepthStencilAttachment,
        vk::ImageAspectFlagBits::eDepth,
        1,
        m_samples
    );
    m_deviceRef.Name(m_depthImage->GetImage(), "Scene depth");

    if (multisampled) {
        m_resolveImage = std::make_unique<VulkanImage>(
            m_deviceRef,
            m_width,
            m_height,
            kColorFormat,
            vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled | readable,
            vk::ImageAspectFlagBits::eColor
        );
        m_deviceRef.Name(m_resolveImage->GetImage(), "Scene resolve");
    }
}

void VulkanOffscreen::createFramebuffer() {
    const bool multisampled = m_resolveImage != nullptr;

    const std::array<vk::ImageView, 3> attachments = {
        m_colorImage->GetImageView(),
        m_depthImage->GetImageView(),
        multisampled ? m_resolveImage->GetImageView() : vk::ImageView{}
    };

    vk::FramebufferCreateInfo framebufferInfo{};
    framebufferInfo.renderPass = m_renderPass;
    framebufferInfo.attachmentCount = multisampled ? 3u : 2u;
    framebufferInfo.pAttachments = attachments.data();
    framebufferInfo.width = m_width;
    framebufferInfo.height = m_height;
    framebufferInfo.layers = 1;

    m_framebuffer = m_deviceRef.GetDevice().createFramebuffer(framebufferInfo);
}

void VulkanOffscreen::createSamplerAndTextureID() {
    vk::SamplerCreateInfo samplerInfo{};
    samplerInfo.magFilter = vk::Filter::eLinear;
    samplerInfo.minFilter = vk::Filter::eLinear;
    samplerInfo.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    samplerInfo.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    samplerInfo.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    samplerInfo.mipmapMode = vk::SamplerMipmapMode::eLinear;

    m_sampler = m_deviceRef.GetDevice().createSampler(samplerInfo);

    // Only the sampler is made here; the view ImGui shows is decided in
    // createBloom(), because the scene image is floating point and un-encoded -
    // showing it directly would present linear values as if they were sRGB.
}


void VulkanOffscreen::createBloom() {
    // The scene image the chain reads: the resolve when multisampling, because
    // a multisampled image cannot be sampled at all.
    const vk::ImageView sceneView = m_resolveImage ? m_resolveImage->GetImageView()
                                                   : m_colorImage->GetImageView();

    m_bloom = std::make_unique<BloomPass>(m_deviceRef, m_width, m_height, sceneView,
                                          m_sampler, m_pipelineCache, m_fxaaAllowed && m_samples == vk::SampleCountFlagBits::e1);

    // ImGui shows the bloom chain's output, not the scene image. The scene
    // image is linear and floating point; presenting it directly would show
    // un-tone-mapped, un-encoded values.
    VkDescriptorSet ds = ImGui_ImplVulkan_AddTexture(
        static_cast<VkSampler>(m_bloom->GetOutputSampler()),
        static_cast<VkImageView>(m_bloom->GetOutputView()),
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    );
    // Not through uintptr_t: on a 32-bit build that would keep the low half of
    // the 64-bit handle and ImGui would draw with the wrong descriptor.
    m_textureID = static_cast<ImTextureID>(HandleToU64(ds));
}

void VulkanOffscreen::RecordPostProcess(vk::CommandBuffer commandBuffer) const {
    if (m_bloom) m_bloom->Record(commandBuffer);
}

void VulkanOffscreen::RecordOverlay(vk::CommandBuffer commandBuffer,
                                    const std::function<void(vk::CommandBuffer)>& draw) const {
    if (m_bloom) m_bloom->RecordOverlay(commandBuffer, draw);
}


vk::Image VulkanOffscreen::GetPresentedImage() const {
    return m_bloom ? m_bloom->GetOutputImage() : vk::Image{};
}

vk::ImageView VulkanOffscreen::GetSceneImageView() const {
    if (m_resolveImage) return m_resolveImage->GetImageView();
    return m_colorImage ? m_colorImage->GetImageView() : vk::ImageView{};
}

vk::ImageView VulkanOffscreen::GetPresentedImageView() const {
    return m_bloom ? m_bloom->GetOutputView() : vk::ImageView{};
}

} // namespace Supersonic
