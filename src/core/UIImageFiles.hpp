#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace Supersonic {

// What the UI needs to draw an image it was given by PATH (S13): the handle to draw and the size of the picture. A handle of zero is "nothing to draw", which is
// what a file that could not be read, a store that does not exist, and an image still being read all answer.
struct UIImageInfo {
    uint64_t texture{0};         // an ImTextureID, carried as an integer like UIImageComponent::texture
    glm::vec2 size{0.0f, 0.0f};  // the file's size in pixels; zero when there is none
    bool nearest{false};         // the file's .meta asks for Nearest filtering (pixel art): UISystem asks the backend to sample it point by point while it draws it
};

// How UISystem turns a path into an image. A function in the registry CONTEXT and not a pointer to the store, for two reasons: UISystem is core and the
// store is the renderer's (a headless program links UISystem and must not link a Vulkan object file), and a suite can publish a fake and draw an image
// without a device. SupersonicApp publishes one over its UIImageStore beside the UIImageStore* it always published; with none published, a path draws nothing.
using UIImageResolver = std::function<UIImageInfo(const std::string& path)>;

// The Vulkan-free half of loading an image file: decode it, and read what its .meta asks. The store (renderer/UIImageStore) uploads what this returns.
namespace UIImageFiles {

struct Decoded {
    std::vector<uint8_t> rgba;   // tightly packed RGBA8, width * height * 4 bytes
    uint32_t width{0};
    uint32_t height{0};
    bool nearest{false};         // the .meta's Filter is Nearest (pixel art); drawn through UIImageInfo::nearest
    bool mipmaps{false};         // the .meta says "Mipmaps": true (HK13): the store uploads a chain
    bool mipmapsRefused{false};  // it does, but the image is Nearest, and the HUD's Nearest sampler would read the small levels too: one level
};

// Reads `path` (any format stb reads) as RGBA, applies the .meta's alpha-border fix when it asks for one, and says which filter it asks for and whether it states a
// mip chain. The wrap is ignored: a UI image is clamped. A chain is off unless the .meta says "Mipmaps": true (a texture's default does not count), and an image
// drawn through uvMin and uvMax as an atlas should think twice: the small levels bleed across its cells, and nothing pads them. False, with `reason` filled when given, for a file that is missing, is not an image, or has no
// pixels; `out` is untouched then.
bool Load(const std::string& path, Decoded& out, std::string* reason = nullptr);

} // namespace UIImageFiles

} // namespace Supersonic
