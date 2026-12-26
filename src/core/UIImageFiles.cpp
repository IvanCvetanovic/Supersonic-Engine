#include "core/UIImageFiles.hpp"
#include "core/ImageFile.hpp"

#include <memory>

#include <stb_image.h>

#include "core/AssetDatabase.hpp"
#include "core/ImagePixels.hpp"

namespace Supersonic {
namespace UIImageFiles {

bool Load(const std::string& path, Decoded& out, std::string* reason) {
    const auto fail = [&](const std::string& why) {
        if (reason != nullptr) *reason = why;
        return false;
    };
    if (path.empty()) return fail("the path is empty");

    int width = 0;
    int height = 0;
    int channels = 0;
    // Forced to four channels, as TextureRegistry does, so the upload only ever deals with RGBA8. Owned from the moment it exists.
    std::string why;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(ImageFile::Load(path, &width, &height, &channels, STBI_rgb_alpha, why), &stbi_image_free);
    if (!decoded || width <= 0 || height <= 0) {
        return fail(why.empty() ? "unreadable" : why.c_str());
    }

    // What the .meta beside the file asks, read once per load: a hot reload (the store's Invalidate, then the next Acquire) reads it again, so an edited .meta
    // takes effect with the file. The filter is the asset's and so is the alpha border; the wrap is not read (a UI image is clamped), and the mip chain is one only when
    // the .meta states it (HK13).
    const AssetDatabase::TextureSettings settings = AssetDatabase::TextureSettingsForAsset(path);
    if (settings.fixAlphaBorder) {
        ImagePixels::FixAlphaBorder(decoded.get(), static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    }

    out.width = static_cast<uint32_t>(width);
    out.height = static_cast<uint32_t>(height);
    out.nearest = settings.filter == AssetDatabase::TextureFilter::Nearest;
    out.mipmaps = settings.hudMipmaps && !out.nearest;
    out.mipmapsRefused = settings.hudMipmaps && out.nearest;
    out.rgba.assign(decoded.get(), decoded.get() + static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
    return true;
}

} // namespace UIImageFiles
} // namespace Supersonic
