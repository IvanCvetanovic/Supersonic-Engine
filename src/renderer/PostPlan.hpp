#pragma once

// Which passes BloomPass records, in order, for a set of settings.
//
// A function of the settings alone, so a suite holds it without a device (tests/test_screenoverlay.cpp). BloomPass::Record walks what it returns over its table
// of stages and decides nothing else: a step that adds a pass says so here.

#include <array>
#include <cstddef>
#include <cstdint>

#include "renderer/BloomPass.hpp"

namespace Supersonic {

// One pass of the post chain. The value is the row of BloomPass's stage table.
enum class PostStage : uint8_t {
    Bright,              // what of the scene is above the threshold, at half resolution
    BlurAcross,          // blurred across, into the second half resolution image
    BlurDown,            // and down, back into the first
    CompositeWithBloom,  // the scene plus that bloom, exposure, tone map and encode, into the output image
    CompositeSceneOnly,  // the same composite with the scene bound where the bloom would be, for a chain that records none
    Count
};

inline constexpr std::size_t kPostStageCount = static_cast<std::size_t>(PostStage::Count);

// The steps of one frame's chain, in the order they are recorded. Of a fixed size, so asking for a plan allocates nothing.
struct PostPlan {
    std::array<PostStage, kPostStageCount> steps{};
    std::size_t count{0};

    const PostStage* begin() const { return steps.data(); }
    const PostStage* end() const { return steps.data() + count; }
};

// The composite alone for a DisplayEncoded scene, and for one that turned the bloom down to exactly nothing: the composite reads scene + bloom * intensity, so
// at zero the three passes that make the bloom would make a term that adds nothing (for every finite value bloom * 0 is a zero, and scene + 0 is scene).
// Otherwise the whole chain. The composite is never left out: it writes the image --screenshot reads and the screen overlay loads.
inline PostPlan PlanFor(const BloomPass::Settings& settings) {
    if (!BloomPass::RunsBloomChain(settings) || settings.intensity == 0.0f) {
        return PostPlan{{PostStage::CompositeSceneOnly}, 1};
    }
    return PostPlan{{PostStage::Bright, PostStage::BlurAcross, PostStage::BlurDown, PostStage::CompositeWithBloom}, 4};
}

} // namespace Supersonic
