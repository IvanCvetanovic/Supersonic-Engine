#pragma once

#include <string>

namespace Supersonic::ImageFile {

// THE ONE PLACE AN IMAGE FILE BECOMES PIXELS (HU12): from a mounted source through core/AssetIO, else stbi_load on the path, as before. `wanted` is stb_image's
// channel count (4 for RGBA). The pixels are freed with stbi_image_free. Null with `reason` set (stb_image's, or why the mounted file could not be read).
unsigned char* Load(const std::string& path, int* width, int* height, int* channels, int wanted, std::string& reason);

// The picture's size in pixels from its header alone, no pixels decoded, read from where Load reads it. False (outputs untouched) for a file that is not there or
// is not a picture stb_image knows.
bool Size(const std::string& path, int* width, int* height);

} // namespace Supersonic::ImageFile
