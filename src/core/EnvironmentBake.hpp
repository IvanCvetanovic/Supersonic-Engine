#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/EnvironmentMap.hpp"

namespace Supersonic {

// An HDRI or a reflection probe's file made into the two cubemaps the shader lights from: read, scaled by the intensity, projected onto a cube and convolved
// (S21 A2). It was the body of EnvironmentProbe::Load, moved here with no Vulkan in it, so that the same work can run on the thread that draws or in a job:
// the probe's Load is this and then an upload.
namespace EnvironmentBake {

struct Sizes {
    uint32_t source{0};        // the cube the panorama is projected onto, which both convolutions read
    uint32_t irradiance{0};    // the diffuse map's face
    uint32_t prefiltered{0};   // the sharpest specular level's face
    uint32_t levels{0};        // specular levels
};

// The sizes a scene's environment and a reflection probe are baked at (EnvironmentProbe::BakeSizes, renderer). Here so that a bake made ahead of the renderer
// (AssetPrefetch, for SceneManager::Prepare) is made at the sizes it will be asked for.
inline constexpr Sizes kProbeSizes{/*source*/ 256, /*irradiance*/ 16, /*prefiltered*/ 256, /*levels*/ 5};

// How many reflection probes the renderer gives a slot, beside the scene's environment (VulkanPipeline::kMaxEnvironmentProbes - 1; the renderer holds the two
// together). SceneManager::Prepare bakes as many ahead.
inline constexpr uint32_t kProbeSlots = 1;

struct Baked {
    bool ok{false};
    bool cancelled{false};
    std::string error;         // why not, when not ok
    std::string path;          // the file it was made from
    uint32_t width{0};         // the panorama's
    uint32_t height{0};
    Cubemap irradiance;
    std::vector<Cubemap> prefiltered;
    uint64_t cacheKey{0};      // what the disk cache calls this bake, when a cache folder was given; else 0
    bool fromCache{false};     // read from that folder rather than computed
};

// `parallel` runs the convolution's rows on the job system (EnvironmentMap::Rows; the bytes are the same either way). `cancel`, when set, is asked before every
// row and every scanline, and a set flag ends the bake with `cancelled`. Nothing here throws but an allocation.
//
// With a `cacheFolder`, the source is read ONCE into memory, hashed into the key (core/EnvironmentCache.hpp) and decoded from those same bytes, so a file
// edited in between can never store one picture's cubes under another's key; a file the folder has for the key is returned instead of the bake (`fromCache`).
// Nothing is written: whoever adopts the result stores it.
Baked Bake(const std::string& path, float intensity, const Sizes& sizes, bool parallel, const std::atomic<bool>* cancel = nullptr,
           const std::filesystem::path& cacheFolder = {});

} // namespace EnvironmentBake
} // namespace Supersonic
