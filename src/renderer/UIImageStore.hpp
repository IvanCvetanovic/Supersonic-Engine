#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "core/UIImageFiles.hpp"
#include "renderer/VulkanImage.hpp"

namespace Supersonic {

class VulkanDevice;

// Pixels a game owns, as something the UI can draw.
//
// The engine could already put an image on screen in exactly one place - the
// editor's thumbnail cache - and a game could not reach it. So a minimap, a fog
// overlay, a portrait and an item icon were all missing for one reason: there
// was no way to hand the UI a texture that did not come out of the asset
// pipeline as a material.
//
// The handle is an ImTextureID widened to a uint64_t, so UIImageComponent can
// carry it without Components.hpp needing ImGui or Vulkan in its translation
// unit. Zero is never a valid handle and means "nothing yet".
//
// EVERY IMAGE HERE IS RGBA8 AND UNORM, not sRGB, and that is not a detail. The
// UI is composited by ImGui without a colour conversion, so a texture the
// hardware decoded to linear would arrive washed out - which is the same
// decision, for the same reason, that the thumbnail cache records.
class UIImageStore {
public:
    UIImageStore(VulkanDevice& device, vk::CommandPool commandPool);
    ~UIImageStore();

    UIImageStore(const UIImageStore&) = delete;
    UIImageStore& operator=(const UIImageStore&) = delete;

    // Uploads RGBA8 pixels and returns a handle, or 0 on failure.
    //
    // `pixels` must hold width * height * 4 bytes and is copied, so the caller
    // may free it immediately.
    //
    // How the image is SAMPLED is not the image's to say: the vendored ImGui Vulkan backend ignores the sampler a texture is registered with and uses one of
    // its own two (linear by default), so an image that wants Nearest is drawn between the backend's two sampler-switch callbacks (UISystem does that for a
    // path image whose .meta asks for it; see PathImage::nearest). A generated image (a minimap) is linear, as every image made here always was.
    uint64_t Create(const uint8_t* pixels, uint32_t width, uint32_t height);

    // ---- Images named by PATH (S13) ----------------------------------------
    //
    // The component holds a path and nothing else, so what the store keeps is a cache from path to image, and the handle can change under a path (a hot
    // reload) without anything in a scene having to know.

    // What a path is, as the UI draws it: the handle and the picture's size in pixels.
    struct PathImage {
        uint64_t handle{0};     // 0: the file could not be used, or there is no path
        uint32_t width{0};
        uint32_t height{0};
        bool nearest{false};    // the .meta asks for Nearest filtering: the draw switches the backend's sampler for it
    };

    // The image for `path`, read and uploaded on the first ask and cached by normalised path (AssetDatabase::NormalisePath: "./a\\b.png" and "a/b.png" are
    // one image). Decoded with stb as a texture is (forced RGBA); the FILTER and the alpha-border fix come from the .meta beside the file, exactly as for a
    // texture on a mesh (core/UIImageFiles), and the wrap and the mip chain are ignored: a UI image is one level, clamped.
    //
    // A file that cannot be used (missing, not an image, larger than the device can make an image of) logs ONCE, is cached as a failure so it is not decoded
    // again every frame, and answers a zero handle: the component draws nothing. Invalidate forgets the failure too, so a file that appears is read.
    //
    // The upload is synchronous like Create's, so a new path costs one hitch: UISystem::PrefetchImages asks for every path of a scene when it loads.
    PathImage Acquire(const std::string& path);

    // The file's size in pixels, reading it if it was not read yet; zero for a path that cannot be used. What a nine-slice border is cut against when the
    // component names no texture size.
    glm::vec2 SizeOf(const std::string& path);

    // Forgets `path`: the image (destroyed through the device's deferred queue, so a frame in flight that names it still draws) and a cached failure alike.
    // The next Acquire reads the file again, and its .meta again. True when the store held anything under the path. This is what the asset watcher calls.
    bool Invalidate(const std::string& path);

    bool HasPath(const std::string& path) const;
    size_t PathCount() const { return m_paths.size(); }

    // What UISystem asks (UIImageResolver, core/UIImageFiles.hpp): Acquire's answer as the handle, the size and the filter. The app publishes it in the
    // registry's context, and so does a suite that wants the real store behind a UIImage; the function holds `this`, so the store must outlive every registry
    // it was published to.
    UIImageResolver Resolver();

    // Replaces the pixels of an existing image, keeping the handle valid.
    //
    // This is what fog of war needs and what makes it worth having at all: a
    // visibility overlay changes every few frames, and creating a texture per
    // update would allocate and leak device memory at frame rate. Dimensions
    // must match the original - a resize is a new image, because the descriptor
    // ImGui is holding describes the old extent.
    //
    // BLOCKS until the copy is done. The alternative is tracking which frames
    // in flight still read the image, and for an overlay updated a few times a
    // second the stall is smaller than the bookkeeping. Said plainly because it
    // is the wrong trade for a texture updated every frame.
    bool Update(uint64_t handle, const uint8_t* pixels, uint32_t width, uint32_t height);

    // Frees an image. The handle is invalid afterwards and must not be drawn.
    //
    // The store forgets the image at once - Has() and Count() answer "gone",
    // so a store that quietly outlived its users would still show the leak it
    // exists to prevent - and the device frees the image and the descriptor
    // set through VulkanDevice::DeferDestroy, once no frame in flight can name
    // them. The caller clears the component first, so nothing draws it again;
    // what it need not do is wait for the frames already recorded against it.
    void Destroy(uint64_t handle);

    bool Has(uint64_t handle) const { return m_images.find(handle) != m_images.end(); }
    size_t Count() const { return m_images.size(); }

private:
    struct Entry {
        std::unique_ptr<VulkanImage> image;
        uint32_t width{0};
        uint32_t height{0};
        uint64_t handle{0};
    };

    VulkanDevice& m_device;
    vk::CommandPool m_commandPool;
    std::unordered_map<uint64_t, Entry> m_images;

    // By normalised path. A failure is an entry with a zero handle.
    std::unordered_map<std::string, PathImage> m_paths;
};

} // namespace Supersonic
