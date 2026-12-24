#pragma once

#include <cmath>

#include <glm/glm.hpp>

// The arithmetic of blended soils (HK11, MaterialComponent::SoilBlend) on the CPU: what shader.frag's soil branch computes (batch W6-1), written here first
// so that a suite holds it and the picture check that follows the blobs has an oracle. Pure functions, no device and no scene.
namespace Supersonic::SoilBlendMath {

// The number of repeats the record carries: finite and above zero, else one. A zero would read every soil at one texel and a negative would mirror it.
inline float Scale(float authored) {
    return std::isfinite(authored) && authored > 0.0f ? authored : 1.0f;
}

// The four shares a weight map texel means (red soil A, green B, blue C, alpha D): a negative channel counts as nothing, the rest are divided by their
// sum, and a texel that sums to nothing is soil A.
inline glm::vec4 Weights(const glm::vec4& sample) {
    const glm::vec4 kept = glm::max(sample, glm::vec4(0.0f));
    const float sum = kept.x + kept.y + kept.z + kept.w;
    if (!(sum > 0.0f)) return glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
    return kept / sum;
}

// The albedo: the four soil texels weighted by Weights' shares. The vertex colour and the tint multiply it afterwards, as they do an albedo map.
inline glm::vec4 Mix(const glm::vec4& weights, const glm::vec4& a, const glm::vec4& b, const glm::vec4& c, const glm::vec4& d) {
    return a * weights.x + b * weights.y + c * weights.z + d * weights.w;
}

// Where the weight map is read: the mesh's own UV held half a texel (of the map's full size) inside the image, because the set has one sampler and it
// repeats for the soils' sake, and the far edge must not bleed into the near one. A size below one is read as one texel.
inline glm::vec2 WeightUv(const glm::vec2& meshUv, const glm::ivec2& mapSize) {
    const glm::vec2 half = 0.5f / glm::vec2(glm::max(mapSize, glm::ivec2(1)));
    return glm::clamp(meshUv, half, glm::vec2(1.0f) - half);
}

// Where each soil is read: the mesh's own UV (the entity's UV transform is not applied) times the scale the record carries.
inline glm::vec2 SoilUv(const glm::vec2& meshUv, float scale) {
    return meshUv * Scale(scale);
}

} // namespace Supersonic::SoilBlendMath
