#pragma once

#include <cmath>

// The arithmetic of blended soils (HK11, MaterialComponent::SoilBlend) on the CPU: what shader.frag's soil branch computes (batch W6-1), written here first
// so that a suite holds it and the picture check that follows the blobs has an oracle. Pure functions, no device and no scene.
namespace Supersonic::SoilBlendMath {

// The number of repeats the record carries: finite and above zero, else one. A zero would read every soil at one texel and a negative would mirror it.
inline float Scale(float authored) {
    return std::isfinite(authored) && authored > 0.0f ? authored : 1.0f;
}

} // namespace Supersonic::SoilBlendMath
