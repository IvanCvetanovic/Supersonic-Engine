#pragma once

#include <cstdint>

// How many joint matrices the renderer's palette holds for one frame (HK1): every skinned model's joints share it, so a crowd whose sum is over
// it has members drawn in the bind pose. A matrix is 64 bytes and there is one buffer for each frame in flight (two), so 8,192, the default,
// costs 1 MiB of device memory where the 1,024 it was cost 128 KiB; a game on a phone with no crowd asks for less with GameManifest::skinPaletteMatrices.
// A core header so that the manifest, the renderer and the tests read one number.
namespace Supersonic::SkinPalette {

inline constexpr uint32_t kBytesPerMatrix = 64;
inline constexpr uint32_t kDefaultMatrices = 8192;
// What the engine has always held, and so never less: a rig of 128 joints (the importer's limit) is served however little a game asks for.
inline constexpr uint32_t kMinimumMatrices = 1024;

struct Capacity {
    uint32_t matrices{kDefaultMatrices};
    const char* clamped{nullptr};   // why it is not what was asked for, or nullptr
};

// `asked` 0 is "not stated", which is the default. The device's maxStorageBufferRange is what one palette buffer may hold.
inline Capacity Resolve(uint32_t asked, uint64_t maxStorageBufferRange) {
    const uint64_t fits = maxStorageBufferRange / kBytesPerMatrix;
    Capacity capacity{ asked == 0 ? kDefaultMatrices : asked, nullptr };
    if (capacity.matrices < kMinimumMatrices) capacity = { kMinimumMatrices, "raised to the least the palette holds" };
    if (capacity.matrices > fits) capacity = { static_cast<uint32_t>(fits), "cut to the device's maxStorageBufferRange" };
    return capacity;
}

} // namespace Supersonic::SkinPalette
