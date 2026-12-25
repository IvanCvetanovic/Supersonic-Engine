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

// The byte a UNORM8 store of `value` reads back as, rounded to nearest. A driver may round either way (bloom_composite.frag records one that rounded down), so
// a comparison with a device is within one count except where the value has no fraction to round.
inline std::uint8_t ToUnorm8(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

} // namespace Supersonic::CompositeMath
