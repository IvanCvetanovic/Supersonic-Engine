#pragma once

#include <string>

namespace Supersonic::ImageFile {

// THE ONE PLACE AN IMAGE FILE BECOMES PIXELS (HU12): from a mounted source through core/AssetIO, else stbi_load on the path, as before. `wanted` is stb_image's
// channel count (4 for RGBA). The pixels are freed with stbi_image_free. Null with `reason` set (stb_image's, or why the mounted file could not be read).
unsigned char* Load(const std::string& path, int* width, int* height, int* channels, int wanted, std::string& reason);

} // namespace Supersonic::ImageFile
