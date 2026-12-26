#pragma once

#include "core/ResourceLedger.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "core/UIImageFiles.hpp"
#include "renderer/VulkanImage.hpp"

namespace Supersonic {

class VulkanBuffer;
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
class UIImageStore : public ResourceSource {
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
    //
    // `mipmaps` (HK13) gives the image a chain down to 1 x 1, built on the CPU (ImagePixels::BuildMipChain) and rebuilt by every Update, so it stays sharp drawn small.
    // Off unless asked, as every image was; the small levels of an atlas drawn by uvMin and uvMax bleed across its cells.
    uint64_t Create(const uint8_t* pixels, uint32_t width, uint32_t height, bool mipmaps = false);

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
    // texture on a mesh (core/UIImageFiles; a mip chain only when the .meta SAYS "Mipmaps": true and the filter is not Nearest, which is said once), and the wrap is
    // ignored: a UI image is clamped.
    //
    // A file that cannot be used (missing, not an image, larger than the device can make an image of) logs ONCE, is cached as a failure so it is not decoded
    // again every frame, and answers a zero handle: the component draws nothing. Invalidate forgets the failure too, so a file that appears is read.
    //
    // The upload is synchronous like Create's, so a new path costs one hitch: UISystem::PrefetchImages asks for every path of a scene when it loads.
    PathImage Acquire(const std::string& path);

    // HP3: a path "rt:<name>" is a render texture's composited picture, which the renderer owns and no file backs. It is set while the picture exists; a path with none
    // answers a zero handle and is remembered nowhere, because it may have one next frame. SetExternal replaces what the path answered.
    void SetExternal(const std::string& path, const PathImage& image) { m_external[path] = image; }
    void RemoveExternal(const std::string& path) { m_external.erase(path); }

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
    // RETURNS BEFORE THE GPU HAS THE PIXELS (HK13). It copies them (so the caller may free them at once) and the next frame that is drawn records the copy into
    // its own command buffer (RecordPendingUploads), before the pass that samples the image, so they are on screen in that frame: the same frame as the call, when
    // the call is before DrawFrame, as a game's layers and the editor's are. It waits on no queue. A later Update of the same handle before that frame replaces
    // the earlier pixels (one copy, the newest). A frame that is not drawn (a rebuilt swapchain) keeps the copy; Destroy and Invalidate drop it.
    //
    // False, and nothing held, for a handle that is not the store's, no pixels, or a size that is not the image's.
    bool Update(uint64_t handle, const uint8_t* pixels, uint32_t width, uint32_t height);

    // ---- The copies (HK13) ------------------------------------------------

    // The most bytes one frame copies. What does not fit waits for the next frame, oldest first; one image always goes, however large, so none waits for ever.
    // The default is a guess (a 1024 x 1024 image is 4 MiB); the deferral is said once in the log.
    static constexpr vk::DeviceSize kDefaultUploadBudget = 8u * 1024u * 1024u;
    void SetUploadBudget(vk::DeviceSize bytes) { m_uploadBudget = bytes; }
    vk::DeviceSize UploadBudget() const { return m_uploadBudget; }

    // Images whose newest pixels no frame has copied yet.
    size_t PendingUploads() const { return m_queue.size(); }

    // What one call of RecordPendingUploads did.
    struct UploadResult {
        uint32_t recorded{0};          // images copied
        vk::DeviceSize bytes{0};       // and the bytes of the copies
        uint32_t pending{0};           // images still waiting (the budget)
    };

    // Records the waiting copies into `cmd`, outside a render pass and before any pass that samples the images: a barrier from shader-read to transfer-destination
    // (it waits for the fragment shaders of earlier frames on this queue), the copies, and the barrier back. The staging buffer is the one of `frameSlot`, grown by
    // doubling and never shrunk, so NO COMMAND BUFFER RECORDED WITH THIS SLOT MAY STILL BE EXECUTING - the renderer calls it after that slot's fence wait.
    UploadResult RecordPendingUploads(vk::CommandBuffer cmd, uint32_t frameSlot);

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
    // The image behind a handle, for a test or a tool that reads it back (an image with a chain can be copied from); null for a handle that is not the store's.
    const VulkanImage* ImageOf(uint64_t handle) const {
        const auto it = m_images.find(handle);
        return it == m_images.end() ? nullptr : it->second.image.get();
    }
    size_t Count() const { return m_images.size(); }

    // What is resident (HU13, core/ResourceLedger.hpp): one entry an image, reported for the figures and never let go here (a HUD draws with the handle it
    // holds, and only Destroy or Invalidate may end one).
    void ReportResources(std::vector<ResourceEntry>& out) const override;
    bool EvictResource(const ResourceEntry&) override { return false; }
    void TouchResource(const ResourceEntry&) override {}

private:
    struct Entry {
        std::unique_ptr<VulkanImage> image;
        uint32_t width{0};
        uint32_t height{0};
        uint32_t levels{1};
        uint64_t handle{0};

        // The newest pixels not yet copied, and whether the handle is in m_queue (the vector keeps its capacity, so an image updated every frame allocates once).
        std::vector<uint8_t> pending;
        bool queued{false};
    };

    VulkanBuffer& stagingFor(uint32_t frameSlot, vk::DeviceSize bytes);

    VulkanDevice& m_device;
    vk::CommandPool m_commandPool;
    std::unordered_map<uint64_t, Entry> m_images;

    // Handles with pending pixels, in the order they first became pending.
    std::vector<uint64_t> m_queue;
    std::vector<std::unique_ptr<VulkanBuffer>> m_staging;   // by frame slot
    vk::DeviceSize m_uploadBudget{kDefaultUploadBudget};
    bool m_saidDeferred{false};

    // By normalised path. A failure is an entry with a zero handle.
    std::unordered_map<std::string, PathImage> m_paths;
    std::unordered_map<std::string, PathImage> m_external;
};

} // namespace Supersonic
