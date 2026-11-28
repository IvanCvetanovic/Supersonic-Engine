#pragma once

#include <cstddef>
#include <vector>

namespace Supersonic {

// A GPU the device selection could use, as far as choosing among several goes.
struct DeviceCandidate {
    bool suitable{false};
    bool discrete{false};
    // Reports Vulkan 1.2 or newer, the engine's default minimum.
    bool meetsDefaultVersion{false};
    // A software rasteriser (VK_PHYSICAL_DEVICE_TYPE_CPU): after every real GPU.
    bool software{false};
};

// The index of the GPU to take, or -1 when none is suitable. Hardware comes
// before a software rasteriser. Then those that report 1.2 or newer come first:
// they are the only ones the engine takes unless a game asks for less, so a
// machine that ran such a game before keeps the GPU it had when the game lowers
// its minimum, instead of moving to an old discrete GPU. Among equals a discrete
// GPU is preferred, then the first listed.
inline int ChooseDevice(const std::vector<DeviceCandidate>& candidates) {
    int best = -1;
    int bestRank = -1;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const DeviceCandidate& candidate = candidates[i];
        if (!candidate.suitable) continue;
        const int rank = (candidate.software ? 0 : 4) + (candidate.meetsDefaultVersion ? 2 : 0) + (candidate.discrete ? 1 : 0);
        if (rank > bestRank) {
            best = static_cast<int>(i);
            bestRank = rank;
        }
    }
    return best;
}

} // namespace Supersonic
