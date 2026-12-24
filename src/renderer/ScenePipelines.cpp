#include "renderer/ScenePipelines.hpp"

namespace Supersonic {

namespace {

// The depth bias of a groundBias material's pipelines, toward the camera. The depth range is standard (smaller is nearer)
// and the scene pipelines compare lessOrEqual, so toward the camera is NEGATIVE; a positive bias would push the surface
// into what it lies on, and that mistake draws nothing rather than failing (test_gpupass holds the sign). The constant is
// in units of the depth buffer's resolution and the slope is per pixel of the surface's own depth slope. This is a starting
// pair, held only to remove a tie on lavapipe; the values each real GPU needs are the owner's to record (W6.L12).
constexpr float kGroundBiasConstant = -4.0f;
constexpr float kGroundBiasSlope = -1.0f;

} // namespace

VulkanPipelineOptions GroundBiasedOptions(const VulkanPipelineOptions& blended, BlendEquation equation) {
    VulkanPipelineOptions options = blended;
    options.blendEquation = equation;
    options.depthBias = true;
    options.depthBiasConstant = kGroundBiasConstant;
    options.depthBiasSlope = kGroundBiasSlope;
    return options;
}

} // namespace Supersonic
