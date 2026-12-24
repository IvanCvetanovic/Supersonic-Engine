#pragma once

#include <vulkan/vulkan.hpp>

#include <cstdint>
#include <memory>

namespace Supersonic {

class VulkanDevice;
class VulkanImage;

// The image the depth prepass writes (HK6 stage B; renderer/SceneDepth.hpp is the contract for its values): a one-sample depth image of its own,
// written before the scene pass by the opaque surfaces, in a render pass of its own, so it works with a multisampled scene too. It does not exist
// until something asks for it (core/SceneDepthControl.hpp). Beside it, from construction, a 1x1 stand-in cleared to 1 (the far plane), which is
// what a reader is given in a frame with no prepass.
//
// Both are left in eDepthStencilReadOnlyOptimal. The render pass leaves its attachment in the attachment layout, and RecordToShaderRead is the
// barrier that hands it to the fragment stage: an explicit one, so that a frame that left it out is one synchronization validation reports.
class DepthPrepass {
public:
    // Makes the render pass and the stand-in. The stand-in's clear is submitted on `pool` and waited for.
    DepthPrepass(VulkanDevice& device, vk::CommandPool pool);
    ~DepthPrepass();

    DepthPrepass(const DepthPrepass&) = delete;
    DepthPrepass& operator=(const DepthPrepass&) = delete;

    vk::Format Format() const { return m_format; }
    vk::RenderPass GetRenderPass() const { return m_renderPass; }

    // True when there is no image of this size: Build makes it. The caller waits for the GPU to be idle first when one already exists.
    bool NeedsImage(uint32_t width, uint32_t height) const;
    void Build(uint32_t width, uint32_t height);
    bool HasImage() const;

    vk::Framebuffer GetFramebuffer() const { return m_framebuffer; }
    vk::Image GetImage() const;
    vk::ImageView GetImageView() const;
    vk::ImageView GetStandInView() const;
    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }
    // Counts the images built, so a caller tells a rebuilt view from the one it bound (a handle may be recycled). Zero before the first.
    uint64_t Generation() const { return m_generation; }

    // After the render pass that wrote `image`: makes it readable by a fragment shader, in eDepthStencilReadOnlyOptimal.
    static void RecordToShaderRead(vk::CommandBuffer commandBuffer, vk::Image image);

private:
    vk::Framebuffer makeFramebuffer(vk::ImageView view, uint32_t width, uint32_t height) const;

    VulkanDevice& m_deviceRef;
    vk::Format m_format{};
    vk::RenderPass m_renderPass;
    std::unique_ptr<VulkanImage> m_standIn;
    std::unique_ptr<VulkanImage> m_image;
    vk::Framebuffer m_framebuffer;
    uint32_t m_width{0};
    uint32_t m_height{0};
    uint64_t m_generation{0};
};

} // namespace Supersonic
