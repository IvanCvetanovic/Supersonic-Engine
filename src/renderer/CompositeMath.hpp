#pragma once

// The post chain's shader arithmetic, on the CPU.
//
// bloom_bright.frag, bloom_blur.frag, bloom_composite.frag, bloom_composite_fx.frag and fxaa.frag are the only statement of what the passes after the
// scene do to a pixel, and a suite cannot hold a statement it can only run on a GPU. This is their twin: the same operations in the same order, in 32-bit
// floats, so a picture read back from BloomPass can be compared with arithmetic (tests/test_gpupass.cpp) and the constants it copies can be held to the
// shader sources (tests/test_screenoverlay.cpp). The shaders are the authority: a change there is a change here.
//
// Header only, glm only, and no shader named as a file to load, so that a test, and whatever later wants to know what the composite would write, can use it
// without a device. Nothing in the engine includes it.
//
// Of the finishing arithmetic below the composite, the sRGB transfer, grade, colour matrix, vignette, aberration, grain, dither and the tone-map
// operators are bloom_composite_fx.frag's (CompositeFx).

#include "core/Accessibility.hpp"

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
// The pieces the finishing composite (bloom_composite_fx.frag) is built from, each on its own, and after them the composite itself (CompositeFx).
// tests/test_screenoverlay.cpp holds their properties and tests/test_gpupass.cpp the shader to them.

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

// ---- The tone-map operators (third_party/tonemapping) ----------------------------

// Reinhard, the plain composite's.
inline glm::vec3 ToneReinhard(const glm::vec3& color) {
    return color / (color + glm::vec3(1.0f));
}

// ACES filmic, K. Narkowicz's fit (bgfx-shaderlib.sh, toAcesFilmic).
inline glm::vec3 ToneAces(const glm::vec3& x) {
    return glm::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), glm::vec3(0.0f), glm::vec3(1.0f));
}

// Khronos PBR Neutral (pbrNeutral.glsl).
inline glm::vec3 ToneKhronosNeutral(glm::vec3 color) {
    constexpr float kStartCompression = 0.8f - 0.04f;
    constexpr float kDesaturation = 0.15f;

    const float x = std::min(color.r, std::min(color.g, color.b));
    const float offset = x < 0.08f ? x - 6.25f * x * x : 0.04f;
    color -= offset;

    const float peak = std::max(color.r, std::max(color.g, color.b));
    if (peak < kStartCompression) return color;

    const float d = 1.0f - kStartCompression;
    const float newPeak = 1.0f - d * d / (peak + d - kStartCompression);
    color *= newPeak / peak;

    const float g = 1.0f - 1.0f / (kDesaturation * (peak - newPeak) + 1.0f);
    return glm::mix(color, newPeak * glm::vec3(1.0f), g);
}

// AgX (three-tonemapping_pars_fragment.glsl.js: AgXToneMapping and agxDefaultContrastApprox).
inline glm::vec3 ToneAgX(glm::vec3 color) {
    const glm::mat3 rec709ToRec2020(glm::vec3(0.6274f, 0.0691f, 0.0164f), glm::vec3(0.3293f, 0.9195f, 0.0880f),
                                    glm::vec3(0.0433f, 0.0113f, 0.8956f));
    const glm::mat3 rec2020ToRec709(glm::vec3(1.6605f, -0.1246f, -0.0182f), glm::vec3(-0.5876f, 1.1329f, -0.1006f),
                                    glm::vec3(-0.0728f, -0.0083f, 1.1187f));
    const glm::mat3 inset(glm::vec3(0.856627153315983f, 0.137318972929847f, 0.11189821299995f),
                          glm::vec3(0.0951212405381588f, 0.761241990602591f, 0.0767994186031903f),
                          glm::vec3(0.0482516061458583f, 0.101439036467562f, 0.811302368396859f));
    const glm::mat3 outset(glm::vec3(1.1271005818144368f, -0.1413297634984383f, -0.14132976349843826f),
                           glm::vec3(-0.11060664309660323f, 1.157823702216272f, -0.11060664309660294f),
                           glm::vec3(-0.016493938717834573f, -0.016493938717834257f, 1.2519364065950405f));
    constexpr float kMinEv = -12.47393f;
    constexpr float kMaxEv = 4.026069f;

    color = inset * (rec709ToRec2020 * color);
    color = glm::max(color, glm::vec3(1e-10f));
    color = glm::vec3(std::log2(color.r), std::log2(color.g), std::log2(color.b));
    color = glm::clamp((color - kMinEv) / (kMaxEv - kMinEv), glm::vec3(0.0f), glm::vec3(1.0f));
    const glm::vec3 x2 = color * color;
    const glm::vec3 x4 = x2 * x2;
    color = 15.5f * x4 * x2 - 40.14f * x4 * color + 31.96f * x4 - 6.868f * x2 * color + 0.4298f * x2 + 0.1191f * color - 0.00232f;
    color = glm::pow(glm::max(glm::vec3(0.0f), outset * color), glm::vec3(2.2f));
    return glm::clamp(rec2020ToRec709 * color, glm::vec3(0.0f), glm::vec3(1.0f));
}

// bloom_composite_fx.frag, for the pixel (x, y) whose uv is `uv`: the colour it writes, before the UNORM store, for the scene and bloom it sampled (a
// split sample's channels already chosen: AberrationOffset) and the three push vectors (BloomPass::CompositeValue, EffectsValue, FinishValue).
// The last three are BloomPass::GradeValue's (the grade: lift and saturation, gamma, gain; in gamma.w the colour-vision filter's mode), identity and
// no filter when not given.
inline glm::vec3 CompositeFx(const glm::vec3& scene, const glm::vec3& bloom, const glm::vec4& value, const glm::vec4& effects,
                             const glm::vec4& finish, const glm::vec2& uv, std::uint32_t x, std::uint32_t y,
                             const glm::vec4& lift = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f), const glm::vec4& gamma = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f),
                             const glm::vec4& gain = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f)) {
    const float exposure = std::max(value.y, 0.0001f);
    glm::vec3 color = (scene + bloom * value.x) * exposure;

    const auto encode = [&effects](const glm::vec3& linear) {
        if (effects.y < 0.5f) return glm::pow(linear, glm::vec3(1.0f / 2.2f));
        return glm::vec3(SrgbEncode(linear.r), SrgbEncode(linear.g), SrgbEncode(linear.b));
    };
    if (value.z < 0.5f) {
        color = glm::max(color, glm::vec3(0.0f));
        if (effects.x < 0.5f) color = ToneReinhard(color);
        else if (effects.x < 1.5f) color = ToneAces(color);
        else if (effects.x < 2.5f) color = ToneKhronosNeutral(color);
        else color = ToneAgX(color);
        color = encode(color);
    } else if (value.z < 1.5f) {
        color = encode(glm::clamp(color, 0.0f, 1.0f));
    } else {
        color = glm::clamp(scene * exposure, 0.0f, 1.0f);
    }

    const glm::vec4 identityLift(0.0f, 0.0f, 0.0f, 1.0f);
    if (lift != identityLift || glm::vec3(gamma) != glm::vec3(1.0f) || glm::vec3(gain) != glm::vec3(1.0f)) {
        color = ApplyGrade(color, Grade{glm::vec3(lift), glm::vec3(gamma), glm::vec3(gain), lift.w});
    }
    const int vision = static_cast<int>(gamma.w + 0.5f);
    if (vision >= 1 && vision <= 3) {
        color = ApplyColourMatrix(color, Accessibility::ColourFilterMatrix(static_cast<ColourVision>(vision), true));
    }

    color *= Vignette(uv, finish.x, finish.y);
    if (finish.z > 0.0f) color += glm::vec3(Grain(x, y, static_cast<std::uint32_t>(finish.w), finish.z));
    if (effects.w > 0.5f) color += glm::vec3(DitherOffset(x, y));
    color = glm::clamp(color, 0.0f, 1.0f);

    if (value.w > 0.5f) {
        const glm::vec3 levels(31.0f, 63.0f, 31.0f);
        color = glm::floor(glm::floor(color * levels + 0.5f) * 255.0f / levels + 0.5f) / 255.0f;
    }
    return color;
}

// ---- FXAA (fxaa.frag, card S21 B2) ----------------------------------------------

// fxaa.frag's numbers, as it writes them.
inline constexpr float kFxaaContrast = 0.125f;
inline constexpr float kFxaaContrastFloor = 0.0312f;
inline constexpr float kFxaaSinglePixel = 0.75f;
inline constexpr std::array<float, 10> kFxaaSteps{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.5f, 2.0f, 2.0f, 4.0f, 8.0f};

// fxaa.frag for the pixel whose uv is `uv`, of a picture whose texel is `texel` (1 over its size): the colour it writes, before its quantise. `centre` is
// that pixel's own texel, and `sample(uv)` the picture through a linear, edge-clamped sampler at level 0.
template <typename Sample>
inline glm::vec3 Fxaa(const glm::vec2& uv, const glm::vec2& texel, const glm::vec3& centre, const Sample& sample) {
    const auto lumaOf = [](const glm::vec3& color) { return glm::dot(color, glm::vec3(0.299f, 0.587f, 0.114f)); };
    const auto lumaAt = [&](const glm::vec2& at) { return lumaOf(sample(at)); };
    const float m = lumaOf(centre);
    const float n = lumaAt(uv + glm::vec2(0.0f, -texel.y));
    const float s = lumaAt(uv + glm::vec2(0.0f, texel.y));
    const float w = lumaAt(uv + glm::vec2(-texel.x, 0.0f));
    const float e = lumaAt(uv + glm::vec2(texel.x, 0.0f));
    const float highest = std::max(m, std::max(std::max(n, s), std::max(w, e)));
    const float lowest = std::min(m, std::min(std::min(n, s), std::min(w, e)));
    const float range = highest - lowest;
    if (range < std::max(kFxaaContrastFloor, highest * kFxaaContrast)) return centre;

    const float nw = lumaAt(uv + glm::vec2(-texel.x, -texel.y));
    const float ne = lumaAt(uv + glm::vec2(texel.x, -texel.y));
    const float sw = lumaAt(uv + glm::vec2(-texel.x, texel.y));
    const float se = lumaAt(uv + glm::vec2(texel.x, texel.y));
    const float horizontal = std::fabs(nw + sw - 2.0f * w) + 2.0f * std::fabs(n + s - 2.0f * m) + std::fabs(ne + se - 2.0f * e);
    const float vertical = std::fabs(nw + ne - 2.0f * n) + 2.0f * std::fabs(w + e - 2.0f * m) + std::fabs(sw + se - 2.0f * s);
    const bool isHorizontal = horizontal >= vertical;

    const float before = isHorizontal ? n : w;
    const float after = isHorizontal ? s : e;
    const bool onBefore = std::fabs(before - m) >= std::fabs(after - m);
    float across = isHorizontal ? texel.y : texel.x;
    if (onBefore) across = -across;
    const float edgeLuma = 0.5f * (m + (onBefore ? before : after));
    const float enough = 0.25f * std::max(std::fabs(before - m), std::fabs(after - m));

    glm::vec2 start = uv;
    if (isHorizontal) start.y += 0.5f * across;
    else start.x += 0.5f * across;
    const glm::vec2 along = isHorizontal ? glm::vec2(texel.x, 0.0f) : glm::vec2(0.0f, texel.y);
    glm::vec2 back = start - along * kFxaaSteps[0];
    glm::vec2 ahead = start + along * kFxaaSteps[0];
    float backLuma = lumaAt(back) - edgeLuma;
    float aheadLuma = lumaAt(ahead) - edgeLuma;
    bool backDone = std::fabs(backLuma) >= enough;
    bool aheadDone = std::fabs(aheadLuma) >= enough;
    for (std::size_t i = 1; i < kFxaaSteps.size() && !(backDone && aheadDone); ++i) {
        if (!backDone) {
            back -= along * kFxaaSteps[i];
            backLuma = lumaAt(back) - edgeLuma;
            backDone = std::fabs(backLuma) >= enough;
        }
        if (!aheadDone) {
            ahead += along * kFxaaSteps[i];
            aheadLuma = lumaAt(ahead) - edgeLuma;
            aheadDone = std::fabs(aheadLuma) >= enough;
        }
    }
    const float toBack = isHorizontal ? uv.x - back.x : uv.y - back.y;
    const float toAhead = isHorizontal ? ahead.x - uv.x : ahead.y - uv.y;
    const float nearest = std::min(toBack, toAhead);
    const float span = toBack + toAhead;

    const bool centreBelow = m - edgeLuma < 0.0f;
    const bool endBelow = (toBack < toAhead ? backLuma : aheadLuma) < 0.0f;
    float offset = endBelow != centreBelow ? 0.5f - nearest / span : 0.0f;

    const float average = (2.0f * (n + s + w + e) + nw + ne + sw + se) / 12.0f;
    float alone = std::clamp(std::fabs(average - m) / range, 0.0f, 1.0f);
    alone = alone * alone * (3.0f - 2.0f * alone);
    offset = std::max(offset, alone * alone * kFxaaSinglePixel);

    glm::vec2 at = uv;
    if (isHorizontal) at.y += offset * across;
    else at.x += offset * across;
    return sample(at);
}

// The byte a UNORM8 store of `value` reads back as, rounded to nearest. A driver may round either way (bloom_composite.frag records one that rounded down), so
// a comparison with a device is within one count except where the value has no fraction to round.
inline std::uint8_t ToUnorm8(float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

} // namespace Supersonic::CompositeMath
