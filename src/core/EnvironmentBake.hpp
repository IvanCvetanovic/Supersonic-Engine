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

struct Baked {
    bool ok{false};
    bool cancelled{false};
    std::string error;         // why not, when not ok
    std::string path;          // the file it was made from
    uint32_t width{0};         // the panorama's
    uint32_t height{0};
    Cubemap irradiance;
    std::vector<Cubemap> prefiltered;
};

// `parallel` runs the convolution's rows on the job system (EnvironmentMap::Rows; the bytes are the same either way). `cancel`, when set, is asked before every
// row and every scanline, and a set flag ends the bake with `cancelled`. Nothing here throws but an allocation.
Baked Bake(const std::string& path, float intensity, const Sizes& sizes, bool parallel, const std::atomic<bool>* cancel = nullptr);

} // namespace EnvironmentBake
} // namespace Supersonic
