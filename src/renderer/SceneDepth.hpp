#pragma once

#include <glm/glm.hpp>

namespace Supersonic::SceneDepth {

// The scene's depth as a texture (HK6 stage B): what its values mean, and how a fragment finds its own. This header is the contract a consumer
// is written against, and the CPU twin of what that consumer computes in GLSL; no shader of the engine reads the texture yet. The first that
// will is the soft-particle fade (HK14 step 6).
//
// WHAT THE TEXTURE IS. A one-sample D32 image at the render target's size, written before the scene pass by the opaque surfaces only: cut-out
// (alpha-tested) surfaces and blended ones are not in it, so where a consumer looks through one of them it reads what is behind. It is written
// only in a frame that asked for it (core/SceneDepthControl.hpp); otherwise the descriptor is a 1x1 stand-in cleared to 1, the far plane,
// which every consumer must be able to treat as "nothing here".
//
// The geometry is the scene pass's: the level of detail's mesh where one was chosen (HK3), and a soil-blended ground of one surface is whole, as it
// is never cut out (HK11). "Cut-out" is the material's alpha cutoff: what a game's own surface shader (HK9) discards is still written, as it still
// casts a shadow, since the engine cannot know it.
//
// The descriptor is scene set 0, binding VulkanPipeline::kSceneDepthBinding: a SAMPLED IMAGE with no sampler, so it is read with texelFetch and
// never with texture(). See TexelOf for why the coordinate must be clamped.
//
// NOT BIT EQUAL TO THE SCENE PASS. The prepass projects with a matrix multiplied on the CPU and is one-sampled, where the scene pass multiplies
// in the vertex shader and may be multisampled, so the same surface's two depths agree only to within rounding (and, at a triangle's edge,
// within a sample). Every consumer applies a bias of its own and documents it; comparing for equality is a bug.
//
// Values: d is the device depth in [0, 1] (GLM_FORCE_DEPTH_ZERO_TO_ONE), z the distance in front of the camera (positive), n and f the camera's
// near and far planes, which a shader has as clusterParams.zw.

// Which of the two projections a matrix is. An orthographic one leaves w alone, so proj[3][3] is 1, where a perspective one writes -z into w
// and has 0 there. A shader tests the same element of ubo.proj.
inline bool IsOrthographic(const glm::mat4& proj) { return proj[3][3] != 0.0f; }

// The distance in front of the camera of a depth value: z = n f / (f - d (f - n)) in perspective, n + d (f - n) in orthographic.
inline float ViewDistance(float deviceDepth, float nearPlane, float farPlane, bool orthographic) {
    if (orthographic) return nearPlane + deviceDepth * (farPlane - nearPlane);
    return nearPlane * farPlane / (farPlane - deviceDepth * (farPlane - nearPlane));
}

// The inverse: the depth value a surface at that distance is written with. For a consumer that compares in device depth.
inline float DeviceDepth(float viewDistance, float nearPlane, float farPlane, bool orthographic) {
    if (orthographic) return (viewDistance - nearPlane) / (farPlane - nearPlane);
    return farPlane * (viewDistance - nearPlane) / ((farPlane - nearPlane) * viewDistance);
}

// Where a fragment is on the render target, as 0 to 1: gl_FragCoord.xy / clusterParams.xy (the target's size). gl_FragCoord is the pixel's
// centre, so the first pixel is half a pixel in.
inline glm::vec2 UvOf(const glm::vec2& fragCoord, const glm::vec2& targetSize) { return fragCoord / targetSize; }

// The texel of the depth texture a fragment reads: its own pixel, clamped to what is bound. The clamp is not decoration: the stand-in is 1x1,
// and a texelFetch outside an image is undefined, not zero.
inline glm::ivec2 TexelOf(const glm::vec2& fragCoord, const glm::ivec2& textureSize) {
    return glm::clamp(glm::ivec2(fragCoord), glm::ivec2(0), textureSize - 1);
}

} // namespace Supersonic::SceneDepth
