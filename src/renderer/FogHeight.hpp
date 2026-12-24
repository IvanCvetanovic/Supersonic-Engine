#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

// Height fog: mist that lies in hollows (HK7).
//
// The CPU twin of the fog block the Wave 6 shader batch writes (assets/shaders/fog.glsl), in floats and meant to be
// transcribed line for line: change one and change both. Until that blob lands nothing draws through this; the scene
// shader's fog is the distance law alone.
//
// The density at height y is 1 at and below `base`, and exp(-falloff (y - base)) above it: a layer that fills the
// hollows and thins upward. A surface's fog thickness is f = distance * density * m, where m is the mean of that
// density along the straight segment from the camera to the surface, and the engine's squared law, exp2(-f f), is
// applied to f as it is now. The squared law does not integrate, so this is a look and not physics. What is held to a
// numeric integration is m (tests/test_cascades.cpp).

namespace Supersonic {

// Under this many e-foldings of height difference along a segment, (1 - exp(-x)) / x is a series: the subtraction
// loses its figures there, and a level ray has x = 0 exactly.
inline constexpr float kFogSeriesBelow = 0.05f;

// (1 - exp(-x)) / x for x >= 0, which is 1 at 0.
inline float FogExpRatio(float x) {
    if (x < kFogSeriesBelow) return 1.0f - x * (0.5f - x * (1.0f / 6.0f - x * (1.0f / 24.0f)));
    return (1.0f - std::exp(-x)) / x;
}

// m: the mean of the layer's density over the segment from height `from` to height `to`. A falloff that is not above
// zero is no layer, and 1.
inline float FogMeanDensity(float from, float to, float base, float falloff) {
    if (!(falloff > 0.0f)) return 1.0f;
    const float lower = std::min(from, to);
    const float upper = std::max(from, to);
    if (upper <= base) return 1.0f;   // wholly in the layer
    const float rise = upper - lower;
    // Wholly above it: the integral of the exponential over the rise, divided by the rise.
    if (lower >= base) return std::exp(-falloff * (lower - base)) * FogExpRatio(falloff * rise);
    // Across it: the part below counts in full, the part above by the exponential's mean. rise is above zero here.
    const float below = base - lower;
    const float above = upper - base;
    return (below + above * FogExpRatio(falloff * above)) / rise;
}

// The two numbers as the scene block's `fogHeight` holds them: (base, falloff, 0, 0), or all zero when there is no layer, so that a
// shader tests falloff above zero and nothing else. A number that is not finite is no layer: it would reach exp() as it stands.
inline glm::vec4 FogHeightLanes(float base, float falloff) {
    if (!(falloff > 0.0f) || !std::isfinite(falloff) || !std::isfinite(base)) return glm::vec4(0.0f);
    return glm::vec4(base, falloff, 0.0f, 0.0f);
}

// How much of a surface's own colour comes through the fog: 1 is clear. With a falloff that is not above zero this is
// the scene shader's distance fog, to the bit.
inline float FogVisibility(const glm::vec3& camera, const glm::vec3& point, float density, float base, float falloff) {
    if (!(density > 0.0f)) return 1.0f;
    const float viewDistance = glm::length(camera - point);
    float f = viewDistance * density;
    if (falloff > 0.0f) f *= FogMeanDensity(camera.y, point.y, base, falloff);
    return std::clamp(std::exp2(-f * f), 0.0f, 1.0f);
}

} // namespace Supersonic
