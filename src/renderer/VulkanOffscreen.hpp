#pragma once

#include <functional>
#include <memory>
#include <vulkan/vulkan.hpp>

#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanImage.hpp"
#include "renderer/BloomPass.hpp"
#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"

namespace Supersonic {

class VulkanOffscreen {
public:
    // Floating point, so highlights can exceed 1.0 and the bloom pass has
    // something to threshold. Tone mapping and the sRGB encode moved out of
    // shader.frag and into BloomPass's composite, which is the only place
    // either now happens - see BloomPass for why that order is required.
    static constexpr vk::Format kColorFormat = BloomPass::kHdrFormat;

    // The post chain, so its look can be edited. Null before the target has
    // been built, which is why every caller has to check.
    BloomPass* GetBloom() { return m_bloom.get(); }

    // `maxSamples` caps the multisampling: the device's best up to it (4, the default, is the engine as it was). `pipelineCache` is what SetPipelineCache sets, given at
    // once so that the first bloom chain uses it too.
    VulkanOffscreen(VulkanDevice& device, uint32_t width, uint32_t height,
                    vk::SampleCountFlagBits maxSamples = vk::SampleCountFlagBits::e4, vk::PipelineCache pipelineCache = nullptr,
                    bool fxaaAllowed = true);
    ~VulkanOffscreen();

    // The renderer's persistent pipeline cache, handed down so the bloom chain
    // stops recompiling its pipelines from SPIR-V on every viewport resize -
    // while that cache, which persists to disk and is validated against the
    // driver UUID, sat unused two frames away. Set before the first resize; a
    // null cache is legal and merely slow.
    void SetPipelineCache(vk::PipelineCache cache) { m_pipelineCache = cache; }

    VulkanOffscreen(const VulkanOffscreen&) = delete;
    VulkanOffscreen& operator=(const VulkanOffscreen&) = delete;

    // Records a desired size. Safe to call at any point in the frame, including
    // while ImGui is being built.
    void RequestResize(uint32_t width, uint32_t height);

    // Performs any pending resize. MUST only be called at the top of a frame,
    // before command buffer recording begins. Returns true if it resized.
    bool ApplyPendingResize();

    vk::RenderPass GetRenderPass() const { return m_renderPass; }

    // Pipelines drawing into this pass must declare the same count.
    vk::SampleCountFlagBits GetSampleCount() const { return m_samples; }

    // Runs the bloom chain and the tone map. Called after the scene render pass
    // has ended, on the same command buffer.
    void RecordPostProcess(vk::CommandBuffer commandBuffer) const;

    // The screen overlay's pass over the composited image (BloomPass::RecordOverlay).
    // Nothing is recorded before the target has been built.
    void RecordOverlay(vk::CommandBuffer commandBuffer, const std::function<void(vk::CommandBuffer)>& draw) const;
    vk::Framebuffer GetFramebuffer() const { return m_framebuffer; }
    uint32_t GetWidth() const { return m_width; }
    uint32_t GetHeight() const { return m_height; }
    ImTextureID GetTextureID() const { return m_textureID; }

    // The composited image, for --screenshot. Null before the first resize.
    vk::Image GetPresentedImage() const;

    // What a render texture (HP3) samples: the HDR scene image (the resolve), the composited one and the sampler for both (linear, clamped).
    vk::ImageView GetSceneImageView() const;
    vk::ImageView GetPresentedImageView() const;
    vk::Sampler GetSampler() const { return m_sampler; }

    // Whether the HDR scene image can be COPIED FROM (eTransferSrc), so a test can read the radiance the scene
    // pass wrote before the tone map: a value above 1.0 is only visible there, the picture --screenshot reads
    // being the tone map's 8-bit output. Off by default, and nothing in the engine turns it on: an extra usage
    // flag on a colour attachment may change a tiler's choice of compression, which is unverified and which the
    // phones' images must not risk, so they keep exactly the usage they always had.
    //
    // The usage is chosen when the image is made, and the constructor has made it by the time a caller can ask,
    // so a change of the setting REBUILDS the target (as ApplyPendingResize does, with the same contract: not
    // while a command buffer that names it is being recorded - the top of a frame, or before the first). A
    // setting that does not change does nothing. The render pass is not rebuilt, so every pipeline drawing into
    // it stays valid; the framebuffer, the images and the bloom chain are new, as is GetTextureID().
    void SetSceneReadable(bool readable);
    bool SceneReadable() const { return m_sceneReadable; }

    // The HDR scene image: the single-sample resolve target when the target is multisampled, else the colour
    // image itself (the multisampled colour image is never readable and is not offered). After a frame it is in
    // eShaderReadOnlyOptimal. Null before the target has been built.
    vk::Image GetSceneImage() const;

    // What GetSceneImage() was created with, which is the answer to "is it readable" that a handle cannot give.
    // Empty when there is no scene image.
    vk::ImageUsageFlags GetSceneImageUsage() const;

private:
    void createRenderPass();
    void createResources();
    void createFramebuffer();
    void createSamplerAndTextureID();
    void createBloom();
    void cleanup();
    void destroy(); // cleanup and the render pass: the destructor's work, and a constructor's that throws

    // Everything but the render pass, made again at the current size and settings: what a resize and a change of
    // SetSceneReadable both do, after the device has gone idle.
    void rebuildTarget();

    VulkanDevice& m_deviceRef;
    uint32_t m_width{1280};
    uint32_t m_height{720};
    uint32_t m_pendingWidth{0};
    uint32_t m_pendingHeight{0};
    bool m_sceneReadable{false};

    vk::RenderPass m_renderPass{nullptr};

    // Multisampled colour and depth are what the scene rasterises into;
    // m_resolveImage is the single-sample copy the render pass resolves to and
    // the only one that can be sampled.
    vk::SampleCountFlagBits m_samples{vk::SampleCountFlagBits::e1};
    std::unique_ptr<VulkanImage> m_colorImage;
    std::unique_ptr<VulkanImage> m_depthImage;
    std::unique_ptr<VulkanImage> m_resolveImage;

    // Rebuilt with the target, because every image in the chain is sized to it.
    vk::PipelineCache m_pipelineCache{nullptr};
    // False for a picture that is never anti-aliased (a render texture): its chain then makes no image for FXAA.
    bool m_fxaaAllowed{true};
    std::unique_ptr<BloomPass> m_bloom;
    vk::Framebuffer m_framebuffer{nullptr};

    vk::Sampler m_sampler{nullptr};
    ImTextureID m_textureID{0};
};

} // namespace Supersonic
