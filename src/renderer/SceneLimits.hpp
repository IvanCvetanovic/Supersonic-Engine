#pragma once

#include <cstdint>
#include <string>

namespace Supersonic {

// What the scene pipeline layout asks of the fragment stage that Vulkan does not
// guarantee. The core minimums are 4 storage buffers a stage and 4 combined
// fragment output resources (storage buffers, storage images and colour outputs
// together); every other number the engine's layouts ask for is within the
// minimums. VulkanPipeline refuses to build a scene layout whose count disagrees
// with these.
//
// The full set, fragment stage: bindings 5, 6 and 7 (the clustered lights), 10
// (texture coordinate transforms), 11 (instances), 12 and 13 (2D lights and their
// shadows).
inline constexpr uint32_t kSceneFragmentStorageBuffers = 7;
// Those, and the one colour output.
inline constexpr uint32_t kSceneFragmentOutputResources = kSceneFragmentStorageBuffers + 1;

// The compact set, for a game whose every draw is unlit: without bindings 5 to 7
// and the sky, which alone reads one of them outside the lit surface. It is built
// from the scene fragment shader compiled without the lit surface
// (assets/shaders/frag_compact.spv) and draws a sprite exactly as the full one
// does.
inline constexpr uint32_t kCompactFragmentStorageBuffers = 4;
inline constexpr uint32_t kCompactFragmentOutputResources = kCompactFragmentStorageBuffers + 1;

// The fragment stage's samplers and sampled images, set 0 and set 1 together: Vulkan guarantees sixteen of each a stage. A combined image sampler is
// one of both; the scene's depth (HK6, set 0 binding 14) is a sampled image with no sampler. VulkanPipeline.hpp holds these to the layouts.
// Four of them are the point lamps' cube maps (PointShadow::kMaxShadowCasters): the sampled images are all used, and a fifth cube or a sixteenth of
// anything else needs a binding given up first.
inline constexpr uint32_t kSceneFragmentSamplers = 15;
inline constexpr uint32_t kSceneFragmentSampledImages = 16;
static_assert(kSceneFragmentSamplers <= 16, "past the sixteen samplers a stage every device guarantees");
static_assert(kSceneFragmentSampledImages <= 16, "past the sixteen sampled images a stage every device guarantees");

// Empty when a GPU's two limits cover the scene layout (the compact one when
// `compact`), else the words for the one that is short, to follow the GPU's name
// in a message.
inline std::string SceneLimitShortfall(uint32_t storageBuffersPerStage, uint32_t fragmentOutputResources, bool compact = false) {
    const uint32_t buffers = compact ? kCompactFragmentStorageBuffers : kSceneFragmentStorageBuffers;
    const uint32_t outputs = compact ? kCompactFragmentOutputResources : kSceneFragmentOutputResources;
    if (storageBuffersPerStage < buffers) {
        return "allows " + std::to_string(storageBuffersPerStage) + " storage buffers in a shader stage, the game needs " +
               std::to_string(buffers);
    }
    if (fragmentOutputResources < outputs) {
        return "allows " + std::to_string(fragmentOutputResources) + " fragment output resources, the game needs " +
               std::to_string(outputs);
    }
    return {};
}

enum class SceneSet { Full, Compact, Refused };

struct SceneSetChoice {
    SceneSet set{SceneSet::Full};
    // Why the full set was not taken (for the log), or why the GPU is refused.
    std::string shortfall;
};

// Which scene layout a GPU gets. `compactAllowed`: the game's every draw is unlit
// and it draws no sky (GameManifest::compactSceneForOldGpus).
// `belowVulkan11`: the GPU reports 1.0. `compactAsked`: --compact-scene, for
// testing the compact set on a GPU that needs none.
//
// A GPU that covers the full set gets it. One that does not gets the compact set
// where the game allows it and the GPU covers that. Otherwise a 1.0 GPU, which
// the engine did not take before, is refused with the reason, and a 1.1 or newer
// one, which it always took whatever it said, still gets the full set.
inline SceneSetChoice ChooseSceneSet(uint32_t storageBuffersPerStage, uint32_t fragmentOutputResources, bool compactAllowed,
                                     bool belowVulkan11, bool compactAsked) {
    const std::string full = SceneLimitShortfall(storageBuffersPerStage, fragmentOutputResources);
    const std::string compact = SceneLimitShortfall(storageBuffersPerStage, fragmentOutputResources, true);
    if (compactAsked && compact.empty()) return {SceneSet::Compact, "asked by --compact-scene"};
    if (full.empty()) return {SceneSet::Full, {}};
    if (compactAllowed && compact.empty()) return {SceneSet::Compact, full};
    if (belowVulkan11) return {SceneSet::Refused, compactAllowed ? compact : full};
    return {SceneSet::Full, full};
}

} // namespace Supersonic
