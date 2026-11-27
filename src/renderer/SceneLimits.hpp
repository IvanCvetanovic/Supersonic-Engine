#pragma once

#include <cstdint>
#include <string>

namespace Supersonic {

// What the scene pipeline layout asks of the fragment stage that Vulkan does not
// guarantee. The core minimums are 4 storage buffers a stage and 4 combined
// fragment output resources (storage buffers, storage images and colour outputs
// together); every other number the engine's layouts ask for is within the
// minimums. VulkanPipeline refuses to build a scene layout whose count disagrees
// with this one.
//
// Set 0, fragment stage: bindings 5, 6 and 7 (the clustered lights), 10 (texture
// coordinate transforms), 11 (instances), 12 and 13 (2D lights and their
// shadows).
inline constexpr uint32_t kSceneFragmentStorageBuffers = 7;
// Those, and the one colour output.
inline constexpr uint32_t kSceneFragmentOutputResources = kSceneFragmentStorageBuffers + 1;

// Empty when a GPU's two limits cover the scene layout, else the words for the
// one that is short, to follow the GPU's name in a message.
inline std::string SceneLimitShortfall(uint32_t storageBuffersPerStage, uint32_t fragmentOutputResources) {
    if (storageBuffersPerStage < kSceneFragmentStorageBuffers) {
        return "allows " + std::to_string(storageBuffersPerStage) + " storage buffers in a shader stage, the game needs " +
               std::to_string(kSceneFragmentStorageBuffers);
    }
    if (fragmentOutputResources < kSceneFragmentOutputResources) {
        return "allows " + std::to_string(fragmentOutputResources) + " fragment output resources, the game needs " +
               std::to_string(kSceneFragmentOutputResources);
    }
    return {};
}

} // namespace Supersonic
