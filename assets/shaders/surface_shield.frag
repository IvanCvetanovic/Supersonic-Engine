#version 450
#extension GL_GOOGLE_include_directive : require
// A sample surface shader (HK9): an energy shield, a glow that pulses. A material names assets/shaders/surface_shield.spv and sets
// Transparent with the Additive blend: the pipeline's blend is the material's, not the shader's.
//
//   SURFACE_PARAM0: rgb the colour (linear, may exceed 1), a the glow at its strongest
//   SURFACE_PARAM1: x the pulses a second of world time, y the bands per world unit of height, z the rim's power
//   SURFACE_PARAM2: not read
//
// Fog: what an additive surface adds is dimmed by the air in front of it, and no fog colour is added a second time over what is behind.
// SurfaceFog(c) - SurfaceFog(0) is exactly that, c times the fog's visibility. Its CPU twin is SurfaceSamples::Shield
// (src/renderer/SurfaceSamples.hpp), line for line.
#include "surface_interface.glsl"

void main() {
    vec3 N = normalize(fragNormal);
    vec3 V = normalize(ubo.cameraPosition.xyz - fragWorldPos);
    float rim = pow(max(1.0 - abs(dot(N, V)), 0.0), max(SURFACE_PARAM1.z, 0.01));

    float band = 0.5 + 0.5 * cos(6.2831853 * (fragWorldPos.y * SURFACE_PARAM1.y - SURFACE_TIME_WORLD * SURFACE_PARAM1.x));
    float glow = SURFACE_PARAM0.a * clamp(rim + 0.5 * band * band, 0.0, 1.0);

    vec3 color = SURFACE_PARAM0.rgb * glow;
    outColor = vec4(SurfaceFog(color, fragWorldPos) - SurfaceFog(vec3(0.0), fragWorldPos), 1.0);
}
