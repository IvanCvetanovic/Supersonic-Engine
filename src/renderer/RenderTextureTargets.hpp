#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <vulkan/vulkan.hpp>

#include "core/RenderTextures.hpp"
#include "renderer/TextureRegistry.hpp"
#include "renderer/UIImageStore.hpp"
#include "renderer/VulkanOffscreen.hpp"

namespace Supersonic {

class VulkanDevice;

// HP3: the pictures of the render textures (core/RenderTextures.hpp), one VulkanOffscreen a name. A target is made in the frame a camera first wants one, is cleared in that
// frame (the renderer's part) so that no sampler meets an undefined image, is made again when its size changes and is dropped when no camera names it. A dropped or replaced
// target is destroyed only when the frames in flight that could read it are done (VulkanDevice::DeferDestroy), so nothing waits for the device. The renderer draws into them.
class RenderTextureTargets {
public:
    struct Picture {
        std::string name;
        std::shared_ptr<VulkanOffscreen> target;
        uint32_t width{0};
        uint32_t height{0};
        TextureRegistry::RenderTextureIds ids;
        bool fresh{true};       // made since the last frame that recorded: not yet cleared
        bool everDrawn{false};
        uint64_t lastDrawn{0};
    };

    RenderTextureTargets(VulkanDevice& device, TextureRegistry& textures, UIImageStore& images) : m_device(device), m_textures(textures), m_images(images) {}
    // Drops every target (deferred), unbinding the registry's ids and the HUD's entries.
    ~RenderTextureTargets();
    RenderTextureTargets(const RenderTextureTargets&) = delete;
    RenderTextureTargets& operator=(const RenderTextureTargets&) = delete;

    // Makes, replaces and drops targets to match `wanted`, at the scene's sample count.
    void Sync(const std::vector<RenderTextures::Target>& wanted, vk::SampleCountFlagBits samples, vk::PipelineCache cache);

    Picture* Find(std::string_view name);
    std::vector<Picture>& Pictures() { return m_pictures; }

private:
    void retire(Picture& picture);

    VulkanDevice& m_device;
    TextureRegistry& m_textures;
    UIImageStore& m_images;
    std::vector<Picture> m_pictures;
};

} // namespace Supersonic
