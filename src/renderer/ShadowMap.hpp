#pragma once

#include <memory>
#include <vector>

#include <vulkan/vulkan.hpp>
#include <glm/glm.hpp>

#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanImage.hpp"
#include "renderer/ShadowCascades.hpp"

namespace Supersonic {

struct LightComponent;

// Cascaded shadow map for the primary directional light.
//
// The scene is rendered depth-only from the light's point of view, once per
// cascade, into the layers of one 2D array image. The fragment shader picks a
// layer by view depth and samples it through a single sampler2DArray - an array
// of separate samplers would need a dynamically-uniform index, which a
// per-fragment cascade choice is not.
class ShadowMap {
public:
    // The image and framebuffers at one resolution, as Build makes them. Move only; whatever is still in one when it goes is destroyed, which is what takes a build that
    // failed half way, or one that was never adopted, away again.
    struct Images {
        Images() = default;
        ~Images();
        Images(Images&&) noexcept = default;
        Images& operator=(Images&& other) noexcept;

        vk::Device device{nullptr};
        uint32_t resolution{0};
        uint32_t layers{0};
        std::unique_ptr<VulkanImage> depth;
        std::vector<vk::Framebuffer> framebuffers;
    };

    // layerCount is how many depth slices the array holds. Four is the
    // cascade count and the reason this class exists; a spot light wants one
    // layer per caster and needs nothing else this class does differently, so
    // it borrows the same render pass, format selection and per-layer
    // framebuffers rather than duplicating them. The view over them is a
    // 2D_ARRAY view even of one layer, which is what a sampler2DArray asks for.
    // `name`: what a capture tool calls its image (VulkanDevice::Name).
    explicit ShadowMap(VulkanDevice& device, uint32_t resolution = 2048,
                       uint32_t layerCount = kShadowCascadeCount, const char* name = "Shadow cascades");
    ~ShadowMap();

    ShadowMap(const ShadowMap&) = delete;
    ShadowMap& operator=(const ShadowMap&) = delete;

    vk::RenderPass GetRenderPass() const { return m_renderPass; }

    // Replacements at another resolution and layer count against the same render pass, so no pipeline is rebuilt. Throws, leaving nothing behind, when the device cannot make them;
    // what is drawn from is untouched either way until Adopt.
    Images Build(uint32_t resolution, uint32_t layerCount) const;
    // Takes them and destroys the old ones: the GPU must be idle, and every descriptor that named the old view written again.
    void Adopt(Images&& images) noexcept;

    // One framebuffer per cascade, each attached to a single layer.
    vk::Framebuffer GetFramebuffer(uint32_t layer) const {
        return layer < m_images.framebuffers.size() ? m_images.framebuffers[layer] : nullptr;
    }
    uint32_t GetLayerCount() const { return m_images.layers; }

    // The 2D_ARRAY view covering every layer, which is what the scene pass
    // samples.
    vk::ImageView GetImageView() const { return m_images.depth->GetImageView(); }
    vk::Sampler GetSampler() const { return m_images.depth->GetSampler(); }
    uint32_t GetResolution() const { return m_images.resolution; }

private:
    void createRenderPass();

    VulkanDevice& m_deviceRef;
    const char* m_name;

    // Chosen at construction: must be both a depth attachment and sampleable,
    // which the generic depth-format query does not guarantee.
    vk::Format m_format{vk::Format::eD32Sfloat};

    // Linear depth filtering is an optional format feature; falls back to
    // nearest where the driver does not advertise it.
    vk::Filter m_filter{vk::Filter::eLinear};
    vk::RenderPass m_renderPass{nullptr};
    Images m_images;
};

} // namespace Supersonic
