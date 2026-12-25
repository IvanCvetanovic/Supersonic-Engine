// The scene's fog, in one place (HK7): the stock scene shader (shader.frag) and a game's surface shader (SurfaceFog, in
// src/renderer/surface/surface_interface.glsl) both apply it, so a custom surface stands in the same air as the rest of
// the scene.
//
// Include it AFTER scene_ubo.glsl: it reads ubo. It is no job of its own (cmake/ShaderJobs.cmake), so a change here makes
// every job that includes it stale.
//
// Fog is the squared law exp2(-f f) over a thickness f = distance x density, mixed in LINEAR space towards the fog
// colour. A falloff above zero lays it in a layer: the density is 1 at and below the base height and
// exp(-falloff (y - base)) above it, so it fills the hollows and thins upward, and f is multiplied by the MEAN of that
// density along the straight segment from the camera to the surface. A falloff of 0 is no layer, and the arithmetic is
// the distance fog's. The squared law does not integrate, so this is a look and not physics.
//
// FOG_SERIES_BELOW, fogExpRatio, fogMeanDensity and fogVisibility are src/renderer/FogHeight.hpp's, line for line: change
// one and change both. test_cascades holds the C++ to a numeric integration, and test_gpupass holds a picture drawn with
// this to the C++.

#ifndef SUPERSONIC_FOG_GLSL
#define SUPERSONIC_FOG_GLSL

// Under this many e-foldings of height difference along a segment, (1 - exp(-x)) / x is a series: the subtraction loses
// its figures there, and a level ray has x = 0 exactly.
const float FOG_SERIES_BELOW = 0.05;

// (1 - exp(-x)) / x for x >= 0, which is 1 at 0.
float fogExpRatio(float x) {
    if (x < FOG_SERIES_BELOW) return 1.0 - x * (0.5 - x * (1.0 / 6.0 - x * (1.0 / 24.0)));
    return (1.0 - exp(-x)) / x;
}

// The mean of the layer's density over the segment from height `from` to height `to`. A falloff that is not above zero is
// no layer, and 1.
float fogMeanDensity(float from, float to, float base, float falloff) {
    if (!(falloff > 0.0)) return 1.0;
    float lower = min(from, to);
    float upper = max(from, to);
    if (upper <= base) return 1.0;   // wholly in the layer
    float rise = upper - lower;
    // Wholly above it: the integral of the exponential over the rise, divided by the rise.
    if (lower >= base) return exp(-falloff * (lower - base)) * fogExpRatio(falloff * rise);
    // Across it: the part below counts in full, the part above by the exponential's mean. rise is above zero here.
    float below = base - lower;
    float above = upper - base;
    return (below + above * fogExpRatio(falloff * above)) / rise;
}

// How much of a surface's own colour comes through the fog: 1 is clear.
float fogVisibility(vec3 camera, vec3 point, float density, float base, float falloff) {
    if (!(density > 0.0)) return 1.0;
    float viewDistance = length(camera - point);
    float f = viewDistance * density;
    if (falloff > 0.0) f *= fogMeanDensity(camera.y, point.y, base, falloff);
    return clamp(exp2(-f * f), 0.0, 1.0);
}

// `color`, linear, as the air between the camera and `worldPos` leaves it. A scene with no fog leaves it untouched.
vec3 applyFog(vec3 color, vec3 worldPos) {
    float fogDensity = ubo.fogColorAndDensity.a;
    if (fogDensity > 0.0) {
        float visibility = fogVisibility(ubo.cameraPosition.xyz, worldPos, fogDensity, ubo.fogHeight.x, ubo.fogHeight.y);
        color = mix(ubo.fogColorAndDensity.rgb, color, visibility);
    }
    return color;
}

#endif // SUPERSONIC_FOG_GLSL
