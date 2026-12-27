#include "core/ImageFile.hpp"

#include <climits>
#include <cstdint>
#include <vector>

#include <stb_image.h>

#include "core/AssetIO.hpp"

namespace Supersonic::ImageFile {

unsigned char* Load(const std::string& path, int* width, int* height, int* channels, int wanted, std::string& reason) {
    reason.clear();
    unsigned char* pixels = nullptr;
    std::vector<std::uint8_t> bytes;
    switch (AssetIO::ReadMounted(path, bytes, reason)) {
        case AssetIO::MountedRead::Failed:
            return nullptr;
        case AssetIO::MountedRead::Ok:
            if (bytes.empty() || bytes.size() > static_cast<std::size_t>(INT_MAX)) {
                reason = bytes.empty() ? "the file is empty" : "the file is too large";
                return nullptr;
            }
            pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), width, height, channels, wanted);
            break;
        case AssetIO::MountedRead::NotMounted:
            pixels = stbi_load(path.c_str(), width, height, channels, wanted);
            break;
    }
    if (pixels == nullptr) reason = stbi_failure_reason() != nullptr ? stbi_failure_reason() : "";
    return pixels;
}

bool Size(const std::string& path, int* width, int* height) {
    int w = 0, h = 0, channels = 0, known = 0;
    std::string reason;
    std::vector<std::uint8_t> bytes;
    switch (AssetIO::ReadMounted(path, bytes, reason)) {
        case AssetIO::MountedRead::Failed:
            return false;
        case AssetIO::MountedRead::Ok:
            if (bytes.empty() || bytes.size() > static_cast<std::size_t>(INT_MAX)) return false;
            known = stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels);
            break;
        case AssetIO::MountedRead::NotMounted:
            known = stbi_info(path.c_str(), &w, &h, &channels);
            break;
    }
    if (known == 0 || w <= 0 || h <= 0) return false;
    *width = w;
    *height = h;
    return true;
}

} // namespace Supersonic::ImageFile
