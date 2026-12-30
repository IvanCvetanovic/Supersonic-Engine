#pragma once

// What the CPU makes of a number of the scene's on its way to a uniform block, a push block or a clear value.
//
// A light's intensity, an emissive strength or a fog colour that is not finite (1e999 in a file, or a script's arithmetic) leaves pixels that are not
// numbers, which are drawn black, and so can the largest float a save writes for an infinity. These are applied where a value is uploaded and nowhere
// else: the registry and the scene file keep what was written. A finite number inside the bounds is uploaded as it is.
//
// They bound the numbers they are applied to, one at a time, and not what the shaders make of them: finite lights whose sum passes what the half-float
// scene target holds, one very bright light among them, can still leave a pixel that is not a number, and so can numbers that nothing here is applied
// to (an albedo, a light's range or position, a texel of an environment; UPGRADING.md lists them).

#include <algorithm>
#include <cmath>
#include <limits>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

namespace Supersonic::ShaderNumbers {

// The largest colour uploaded. The scene target's 16-bit float holds 65504, and the bloom blurs what the bright pass keeps in two passes (across, then
// down), each multiplying a flat picture by the sum of its five weights, about 1.0005. So this leaves that room: 65408 is a 16-bit float, and through
// both passes it stays under 65504 (about 65476), where 65504 itself would pass the 65520 that rounds to infinity after one.
inline constexpr float kMaxColour = 65408.0f;
// The largest fog density: full fog at any distance, and no distance times it is infinite.
inline constexpr float kMaxFogDensity = 1e18f;
// The largest factor on a colour, so that the product with a colour is still a float.
inline constexpr float kMaxFactor = 1e30f;
// This large or larger is an infinity as a save may write it: about the largest float, to six digits.
inline constexpr float kEndless = std::numeric_limits<float>::max() / 2.0f;

// `value` held to [lowest, highest]; 0 for one that is not a number or is endless.
inline float Held(float value, float lowest, float highest) {
    return std::abs(value) < kEndless ? std::clamp(value, lowest, highest) : 0.0f;   // false for a NaN
}

// A colour channel, or a strength that only gives: [0, kMaxColour].
inline float Colour(float value) { return Held(value, 0.0f, kMaxColour); }
inline glm::vec3 Colour(const glm::vec3& colour) { return glm::vec3(Colour(colour.x), Colour(colour.y), Colour(colour.z)); }

// A colour times a factor, held to a colour: an emission.
inline glm::vec3 Colour(const glm::vec3& colour, float factor) { return Colour(Colour(colour) * Held(factor, -kMaxFactor, kMaxFactor)); }

// Light added to or taken from a colour (a highlight's glow, a 2D light's colour by its intensity): either sign.
inline glm::vec3 Change(const glm::vec3& colour) {
    return glm::vec3(Held(colour.x, -kMaxColour, kMaxColour), Held(colour.y, -kMaxColour, kMaxColour), Held(colour.z, -kMaxColour, kMaxColour));
}

// A light as the uniform block and the light buffer take it: the colour, and in w the intensity, which may be below zero to take light away.
inline glm::vec4 Light(const glm::vec3& colour, float intensity) {
    return glm::vec4(Colour(colour), Held(intensity, -kMaxColour, kMaxColour));
}

// The uniform block's fog: the colour, and in w the density. An endless density is the thickest, not none: a save writes it as the largest float.
inline glm::vec4 Fog(const float (&colour)[3], float density) {
    return glm::vec4(Colour(colour[0]), Colour(colour[1]), Colour(colour[2]),
                     std::isnan(density) ? 0.0f : std::clamp(density, 0.0f, kMaxFogDensity));
}

// `value`, or `otherwise` for one that is not a number or is endless: for a number that any finite value may be (an occlusion, a UV transform).
inline float Finite(float value, float otherwise) {
    return std::abs(value) < kEndless ? value : otherwise;
}

// Where a light points: `direction` normalised, or `otherwise` when it is too short to aim or its length is not a finite number (a component that is
// not one, or components so large that their squares are not).
inline glm::vec3 Aim(const glm::vec3& direction, const glm::vec3& otherwise) {
    const float length = glm::length(direction);
    return std::isfinite(length) && length > 1e-4f ? glm::normalize(direction) : otherwise;
}

// A spot lamp's two half angles, the smaller first. Each is held to half a turn either way, past which its cosine only comes round again, and one that
// is not a number or is endless is the one given for it (the component's default): the cosine of an infinity is not a number.
struct HalfAngles {
    float inner;
    float outer;
};
inline HalfAngles SpotHalfAngles(float inner, float outer, float innerOtherwise, float outerOtherwise) {
    const auto held = [](float angle, float otherwise) {
        return std::abs(angle) < kEndless ? std::clamp(angle, -glm::pi<float>(), glm::pi<float>()) : otherwise;
    };
    const float a = held(inner, innerOtherwise);
    const float b = held(outer, outerOtherwise);
    return {std::min(a, b), std::max(a, b)};
}

} // namespace Supersonic::ShaderNumbers
