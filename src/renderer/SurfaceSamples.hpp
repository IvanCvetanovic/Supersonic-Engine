#pragma once

// The engine's three sample surface shaders (assets/shaders/surface_{lava,hologram,shield}.frag), on the CPU.
//
// Each function is what its shader writes before the blend, line for line, without the scene's fog: the fog is renderer/FogHeight.hpp's
// fogVisibility over the result (the shield's is dimmed by it, the others mixed towards the fog colour by it). tests/test_gpupass.cpp draws a
// quad with each shader and holds the HDR scene image to these. The shaders are the authority: a change there is a change here.
//
// Header only, glm only.

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

namespace Supersonic::SurfaceSamples {

// What a surface shader is given at a fragment, as far as these three read it.
struct Fragment {
    glm::vec3 world{0.0f};          // fragWorldPos
    glm::vec3 normal{0.0f, 0.0f, 1.0f};  // fragNormal, any length
    glm::vec3 camera{0.0f};         // ubo.cameraPosition.xyz
    float worldTime{0.0f};          // SURFACE_TIME_WORLD
    glm::vec4 param0{0.0f};         // SURFACE_PARAM0
    glm::vec4 param1{0.0f};         // SURFACE_PARAM1
};

inline constexpr float kPi = 3.14159265f;
inline constexpr float kTau = 6.2831853f;

// How much the surface turns away from the camera, to a power: 0 facing it, 1 edge on, from either side.
inline float Rim(const Fragment& f, float power) {
    const glm::vec3 n = glm::normalize(f.normal);
    const glm::vec3 v = glm::normalize(f.camera - f.world);
    return std::pow(std::max(1.0f - std::fabs(glm::dot(n, v)), 0.0f), std::max(power, 0.01f));
}

// surface_lava.frag: an opaque colour.
inline glm::vec4 Lava(const Fragment& f) {
    const float frequency = f.param0.a;
    const float flow = f.worldTime * f.param1.a;
    const glm::vec2 p = (glm::vec2(f.world.x, f.world.y) + glm::vec2(f.world.z) - glm::vec2(flow, 0.0f)) * frequency;

    const float veins = std::sin(kTau * p.x + 1.5f * std::sin(kTau * p.y));
    const float pools = std::sin(kPi * (p.x + p.y) + 1.5f * std::sin(kPi * p.x));
    const float heat = std::clamp(0.5f + 0.35f * veins + 0.35f * pools, 0.0f, 1.0f);

    return glm::vec4(glm::mix(glm::vec3(f.param1), glm::vec3(f.param0), heat * heat), 1.0f);
}

// surface_hologram.frag: a colour and the opacity it is alpha blended with.
inline glm::vec4 Hologram(const Fragment& f) {
    const float rim = Rim(f, f.param1.x);
    const float phase = kTau * (f.world.y - f.worldTime * f.param1.z) * f.param1.y;
    const float scanline = 0.5f + 0.5f * std::sin(phase);
    const float opacity = std::clamp(f.param0.a * (1.0f - std::clamp(f.param1.w, 0.0f, 1.0f) * scanline) + rim, 0.0f, 1.0f);
    return glm::vec4(glm::vec3(f.param0) * (1.0f + rim), opacity);
}

// surface_shield.frag: the light it adds (its alpha is 1, so Additive adds all of it).
inline glm::vec4 Shield(const Fragment& f) {
    const float rim = Rim(f, f.param1.z);
    const float band = 0.5f + 0.5f * std::cos(kTau * (f.world.y * f.param1.y - f.worldTime * f.param1.x));
    const float glow = f.param0.a * std::clamp(rim + 0.5f * band * band, 0.0f, 1.0f);
    return glm::vec4(glm::vec3(f.param0) * glow, 1.0f);
}

} // namespace Supersonic::SurfaceSamples
