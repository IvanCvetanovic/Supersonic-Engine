#include "renderer/DepthPrepass.hpp"

#include "core/Log.hpp"
#include "core/Profiler.hpp"
#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanImage.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace Supersonic {

namespace {

constexpr vk::ImageUsageFlags kUsage = vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled |
                                       vk::ImageUsageFlagBits::eTransferSrc;   // read back by the suite and a capture tool

std::unique_ptr<VulkanImage> depthImage(VulkanDevice& device, uint32_t width, uint32_t height, vk::Format format) {
    auto image = std::make_unique<VulkanImage>(device, width, height, format, kUsage, vk::ImageAspectFlagBits::eDepth);
    device.Name(image->GetImage(), "Depth prepass");
    return image;
}

} // namespace

DepthPrepass::DepthPrepass(VulkanDevice& device, vk::CommandPool pool)
    : m_deviceRef(device) {
    // D32 where it can be sampled, else D16, which every device can (the shadow maps' choice, without the linear filter: nothing filters this).
    const auto supports = [&](vk::Format format) {
        constexpr auto kNeeded = vk::FormatFeatureFlagBits::eDepthStencilAttachment | vk::FormatFeatureFlagBits::eSampledImage;
        return (m_deviceRef.GetPhysicalDevice().getFormatProperties(format).optimalTilingFeatures & kNeeded) == kNeeded;
    };
    m_format = supports(vk::Format::eD32Sfloat) ? vk::Format::eD32Sfloat : vk::Format::eD16Unorm;

    vk::AttachmentDescription depth{};
    depth.format = m_format;
    depth.samples = vk::SampleCountFlagBits::e1;
    depth.loadOp = vk::AttachmentLoadOp::eClear;
    depth.storeOp = vk::AttachmentStoreOp::eStore;
    depth.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    depth.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    depth.initialLayout = vk::ImageLayout::eUndefined;
    depth.finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;   // RecordToShaderRead takes it from here

    vk::AttachmentReference depthRef{0, vk::ImageLayout::eDepthStencilAttachmentOptimal};
    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.pDepthStencilAttachment = &depthRef;

    // Frames overlap: the frame before this one may still be reading the image, or writing it.
    vk::SubpassDependency incoming{};
    incoming.srcSubpass = VK_SUBPASS_EXTERNAL;
    incoming.dstSubpass = 0;
    incoming.srcStageMask = vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eEarlyFragmentTests |
                            vk::PipelineStageFlagBits::eLateFragmentTests;
    incoming.srcAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    incoming.dstStageMask = vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests;
    incoming.dstAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentRead | vk::AccessFlagBits::eDepthStencilAttachmentWrite;

    vk::RenderPassCreateInfo info{};
    info.attachmentCount = 1;
    info.pAttachments = &depth;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &incoming;
    m_renderPass = m_deviceRef.GetDevice().createRenderPass(info);

    // The stand-in, written the way the image is: a pass that clears it and draws nothing, then the barrier.
    m_standIn = depthImage(m_deviceRef, 1, 1, m_format);
    const vk::Framebuffer framebuffer = makeFramebuffer(m_standIn->GetImageView(), 1, 1);

    vk::CommandBufferAllocateInfo allocate{pool, vk::CommandBufferLevel::ePrimary, 1};
    const vk::CommandBuffer commandBuffer = m_deviceRef.GetDevice().allocateCommandBuffers(allocate)[0];
    commandBuffer.begin(vk::CommandBufferBeginInfo{vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
    vk::ClearValue farPlane{};
    farPlane.depthStencil = vk::ClearDepthStencilValue{1.0f, 0};
    vk::RenderPassBeginInfo pass{};
    pass.renderPass = m_renderPass;
    pass.framebuffer = framebuffer;
    pass.renderArea.extent = vk::Extent2D{1, 1};
    pass.clearValueCount = 1;
    pass.pClearValues = &farPlane;
    commandBuffer.beginRenderPass(pass, vk::SubpassContents::eInline);
    commandBuffer.endRenderPass();
    RecordToShaderRead(commandBuffer, m_standIn->GetImage());
    commandBuffer.end();
    vk::SubmitInfo submit{};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commandBuffer;
    const vk::Result submitted = m_deviceRef.GetGraphicsQueue().submit(1, &submit, nullptr);
    if (submitted != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to submit the depth stand-in's clear!");
    }
    { Profiler::DrainScope drain; m_deviceRef.GetGraphicsQueue().waitIdle(); }
    m_deviceRef.GetDevice().freeCommandBuffers(pool, 1, &commandBuffer);
    m_deviceRef.GetDevice().destroyFramebuffer(framebuffer);
}

DepthPrepass::~DepthPrepass() {
    const vk::Device device = m_deviceRef.GetDevice();
    if (m_framebuffer) device.destroyFramebuffer(m_framebuffer);
    m_image.reset();
    m_standIn.reset();
    device.destroyRenderPass(m_renderPass);
}

vk::Framebuffer DepthPrepass::makeFramebuffer(vk::ImageView view, uint32_t width, uint32_t height) const {
    vk::FramebufferCreateInfo info{};
    info.renderPass = m_renderPass;
    info.attachmentCount = 1;
    info.pAttachments = &view;
    info.width = width;
    info.height = height;
    info.layers = 1;
    return m_deviceRef.GetDevice().createFramebuffer(info);
}

bool DepthPrepass::NeedsImage(uint32_t width, uint32_t height) const {
    return !m_image || m_width != width || m_height != height;
}

void DepthPrepass::Build(uint32_t width, uint32_t height) {
    if (m_framebuffer) {
        m_deviceRef.GetDevice().destroyFramebuffer(m_framebuffer);
        m_framebuffer = nullptr;
    }
    m_image.reset();
    m_image = depthImage(m_deviceRef, width, height, m_format);
    m_framebuffer = makeFramebuffer(m_image->GetImageView(), width, height);
    m_width = width;
    m_height = height;
    ++m_generation;
    SUPERSONIC_LOG_INFO("DepthPrepass") << "Depth prepass image " << width << "x" << height << " (" << vk::to_string(m_format) << ")."
                                        << std::endl;
}

bool DepthPrepass::HasImage() const { return static_cast<bool>(m_image); }

vk::Image DepthPrepass::GetImage() const { return m_image ? m_image->GetImage() : vk::Image{}; }

vk::ImageView DepthPrepass::GetImageView() const { return m_image ? m_image->GetImageView() : vk::ImageView{}; }

vk::ImageView DepthPrepass::GetStandInView() const { return m_standIn->GetImageView(); }

void DepthPrepass::RecordToShaderRead(vk::CommandBuffer commandBuffer, vk::Image image) {
    vk::ImageMemoryBarrier barrier{};
    barrier.oldLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    barrier.newLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    barrier.srcAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
    commandBuffer.pipelineBarrier(vk::PipelineStageFlagBits::eEarlyFragmentTests | vk::PipelineStageFlagBits::eLateFragmentTests,
                                  vk::PipelineStageFlagBits::eFragmentShader, {}, {}, {}, barrier);
}

} // namespace Supersonic
