#include "renderer/RenderTextureTargets.hpp"

#include <algorithm>

#include "renderer/VulkanDevice.hpp"

namespace Supersonic {

RenderTextureTargets::~RenderTextureTargets() {
    for (Picture& picture : m_pictures) retire(picture);
}

RenderTextureTargets::Picture* RenderTextureTargets::Find(std::string_view name) {
    for (Picture& picture : m_pictures) {
        if (picture.name == name) return &picture;
    }
    return nullptr;
}

void RenderTextureTargets::retire(Picture& picture) {
    m_textures.UnbindRenderTexture(picture.name);
    m_images.RemoveExternal(std::string(RenderTextures::kPrefix) + picture.name);
    if (!picture.target) return;
    m_device.DeferDestroy([target = std::move(picture.target)]() mutable { target.reset(); });
}

void RenderTextureTargets::Sync(const std::vector<RenderTextures::Target>& wanted, vk::SampleCountFlagBits samples, vk::PipelineCache cache) {
    // Gone first: a name no camera has any more.
    const auto named = [&wanted](const Picture& picture) {
        return std::any_of(wanted.begin(), wanted.end(), [&picture](const RenderTextures::Target& target) { return target.name == picture.name; });
    };
    for (Picture& picture : m_pictures) {
        if (!named(picture)) retire(picture);
    }
    m_pictures.erase(std::remove_if(m_pictures.begin(), m_pictures.end(), [](const Picture& picture) { return picture.target == nullptr; }), m_pictures.end());

    for (const RenderTextures::Target& target : wanted) {
        Picture* picture = Find(target.name);
        if (picture != nullptr && picture->width == target.width && picture->height == target.height && picture->target->GetSampleCount() == samples) continue;
        if (picture == nullptr) {
            m_pictures.push_back(Picture{});
            picture = &m_pictures.back();
            picture->name = target.name;
            picture->ids = m_textures.RenderTexture(target.name);
        } else {
            retire(*picture);
        }
        picture->target = std::make_shared<VulkanOffscreen>(m_device, target.width, target.height, samples, cache, false);   // no FXAA (BloomPass::ForRenderTexture)
        picture->width = target.width;
        picture->height = target.height;
        picture->fresh = true;
        picture->everDrawn = false;
        m_textures.BindRenderTexture(target.name, picture->target->GetSceneImageView(), picture->target->GetPresentedImageView(), picture->target->GetSampler(),
                                     target.width, target.height);
        m_images.SetExternal(std::string(RenderTextures::kPrefix) + target.name,
                             UIImageStore::PathImage{static_cast<uint64_t>(picture->target->GetTextureID()), target.width, target.height, false});
    }
}

} // namespace Supersonic
