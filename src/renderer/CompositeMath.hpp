#pragma once

// The post chain's shader arithmetic, on the CPU.
//
// bloom_bright.frag, bloom_blur.frag and bloom_composite.frag are the only statement of what the passes after the scene do to a pixel, and a suite cannot hold
// a statement it can only run on a GPU. This is their twin: the same operations in the same order, in 32-bit floats, so a picture read back from BloomPass can
// be compared with arithmetic (tests/test_gpupass.cpp) and the constants it copies can be held to the shader sources (tests/test_screenoverlay.cpp). The
// shaders are the authority: a change there is a change here.
//
// Header only, glm only, and no shader named as a file to load, so that a test, and whatever later wants to know what the composite would write, can use it
// without a device. Nothing in the engine includes it.
//
// The finishing arithmetic below the composite (the exact sRGB transfer, vignette, aberration, grain, dither, grade, colour matrix) is no shader's yet.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <glm/glm.hpp>

namespace Supersonic::CompositeMath {

// bloom_blur.frag's five weights, the middle tap first, as that shader writes them.
inline constexpr std::array<float, 5> kBlurWeights{0.1964825f, 0.2969069f, 0.0944703f, 0.0103813f, 0.0002593f};

// What one pass of the blur multiplies a uniform input by: the middle weight once and the other four twice. About 1.0005, not 1, so a closed form for a flat
// picture has to carry it, once per direction.
constexpr float BlurWeightSum() {
    float sum = kBlurWeights[0];
    for (std::size_t i = 1; i < kBlurWeights.size(); ++i) sum += 2.0f * kBlurWeights[i];
    return sum;
}

// bloom_bright.frag: what of `color` is kept, for a push block of (threshold, softKnee).
inline glm::vec3 BrightPass(const glm::vec3& color, float threshold, float softKnee) {
    const float brightness = glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    const float knee = std::max(softKnee, 0.0001f);
    const float soft = std::clamp((brightness - threshold + knee) / (2.0f * knee), 0.0f, 1.0f);
    float contribution = std::max(brightness - threshold, 0.0f);
    contribution = std::max(contribution, soft * soft * knee);
    const float weight = brightness > 0.0001f ? contribution / brightness : 0.0f;
    return color * weight;
}

// bloom_composite.frag: the colour it writes, before the UNORM store, for a push block of `value` (BloomPass::CompositeValue: x the bloom's intensity,
// y the exposure, z the encoding's enum value, w 1 to quantise).
inline glm::vec3 Composite(const glm::vec3& scene, const glm::vec3& bloom, const glm::vec4& value) {
    const float exposure = std::max(value.y, 0.0001f);
    glm::vec3 color = (scene + bloom * value.x) * exposure;
    if (value.z < 0.5f) {
        color = color / (color + glm::vec3(1.0f));
        color = glm::pow(color, glm::vec3(1.0f / 2.2f));
    } else if (value.z < 1.5f) {
        color = glm::pow(glm::clamp(color, 0.0f, 1.0f), glm::vec3(1.0f / 2.2f));
    } else {
        color = glm::clamp(scene * exposure, 0.0f, 1.0f);
    }
    if (value.w > 0.5f) {
        const glm::vec3 levels(31.0f, 63.0f, 31.0f);
        color = glm::floor(glm::floor(color * levels + 0.5f) * 255.0f / levels + 0.5f) / 255.0f;
    }
    return color;
}

// ---- The finishing arithmetic ---------------------------------------------------
//
// The pieces a finishing composite is built from, each on its own. No shader reads them yet; tests/test_screenoverlay.cpp holds their properties, and a
// shader that does is held to them the way the composite is held to Composite above.

// The exact sRGB transfer of IEC 61966-2-1, one channel. Composite above applies pow(1/2.2), which is not this.
inline float SrgbEncode(float linear) {
    return linear <= 0.0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
}

inline float SrgbDecode(float encoded) {
    return encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
}

// What the vignette multiplies a pixel at `uv` by (0 to 1 across the picture): 1 - strength * smoothstep(1 - softness, 1, r), where r is the distance
// from the middle in units of the distance to a corner, so that it is 1 at every corner whatever the picture's shape. A softness below 0.0001 is taken as
// that: smoothstep with equal edges is undefined in GLSL, so the shader clamps it the same way.
inline float Vignette(const glm::vec2& uv, float strength, float softness) {
    const float radius = glm::length(uv - glm::vec2(0.5f)) / glm::length(glm::vec2(0.5f));
    const float width = std::max(softness, 0.0001f);
    const float t = std::clamp((radius - (1.0f - width)) / width, 0.0f, 1.0f);
    return 1.0f - strength * (t * t * (3.0f - 2.0f * t));
}

// Chromatic aberration's offset, in uv units, at `uv` of a picture of `size` pixels: away from the middle, growing with the distance, `pixels` pixels long
// at a corner. Red is sampled at uv + offset, green at uv and blue at uv - offset.
inline glm::vec2 AberrationOffset(const glm::vec2& uv, const glm::vec2& size, float pixels) {
    return (uv - glm::vec2(0.5f)) * (2.0f * pixels / glm::length(size));
}

// Film grain's noise for the pixel (x, y) and an integer seed: unsigned integer arithmetic only, so that a shader doing the same on a uint gets the same
// bits on every machine.
inline std::uint32_t GrainHash(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    std::uint32_t h = (x * 0x8DA6B343u) ^ (y * 0xD8163841u) ^ (seed * 0xCB1AB31Fu) ^ 0x27D4EB2Fu;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

// What the grain adds to each of red, green and blue of that pixel, in display units: in [-strength, strength). The top 24 bits of the hash, which a
// float holds exactly.
inline float Grain(std::uint32_t x, std::uint32_t y, std::uint32_t seed, float strength) {
    return strength * (static_cast<float>(GrainHash(x, y, seed) >> 8) / 8388608.0f - 1.0f);
}

// The 4x4 Bayer matrix, row by row, and what it adds to a pixel before the 8-bit store: a step centred on zero, under half of 1/255 either way.
inline constexpr std::array<std::uint8_t, 16> kBayer4{0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

inline float DitherOffset(std::uint32_t x, std::uint32_t y) {
    const float level = static_cast<float>(kBayer4[(y % 4u) * 4u + (x % 4u)]);
    return ((level + 0.5f) / 16.0f - 0.5f) / 255.0f;
}

// A parametric grade of a display value: c = pow(max(gain * (c + lift * (1 - c)), 0), 1 / gamma) per channel, then mix(luma, c, saturation) with
// Rec. 709 luma, held to [0, 1]. Lift raises black and keeps white; gain scales white and keeps black. The defaults change nothing.
struct Grade {
    glm::vec3 lift{0.0f};
    glm::vec3 gamma{1.0f};
    glm::vec3 gain{1.0f};
    float saturation = 1.0f;
};

inline glm::vec3 ApplyGrade(const glm::vec3& color, const Grade& grade) {
    glm::vec3 c = glm::max(grade.gain * (color + grade.lift * (glm::vec3(1.0f) - color)), glm::vec3(0.0f));
    c = glm::pow(c, glm::vec3(1.0f) / glm::max(grade.gamma, glm::vec3(1e-3f)));
    const float luma = glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    c = glm::mix(glm::vec3(luma), c, grade.saturation);
    return glm::clamp(c, glm::vec3(0.0f), glm::vec3(1.0f));
}

// A 3x3 colour matrix (core/Accessibility.hpp's filters) applied to a display value: decode to light with the exact sRGB transfer, multiply, clamp, and
// encode again.
inline glm::vec3 ApplyColourMatrix(const glm::vec3& encoded, const glm::mat3& matrix) {
    const glm::vec3 light(SrgbDecode(encoded.x), SrgbDecode(encoded.y), SrgbDecode(encoded.z));
    const glm::vec3 out = glm::clamp(matrix * light, glm::vec3(0.0f), glm::vec3(1.0f));
    return glm::vec3(SrgbEncode(out.x), SrgbEncode(out.y), SrgbEncode(out.z));
}

// The byte a UNORM8 store of `value` reads back as, rounded to nearest. A driver may round either way (bloom_composite.frag records one that rounded down), so
// a comparison with a device is within one count except where the value has no fraction to round.
inline std::uint8_t ToUnorm8(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

} // namespace Supersonic::CompositeMath
