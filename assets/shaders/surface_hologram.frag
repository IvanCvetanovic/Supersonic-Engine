#version 450
#extension GL_GOOGLE_include_directive : require
// A sample surface shader (HK9): a hologram. A material names assets/shaders/surface_hologram.spv and sets Transparent (alpha blending).
//
//   SURFACE_PARAM0: rgb the colour (linear), a the opacity between the scanlines
//   SURFACE_PARAM1: x the rim's power, y the scanlines per world unit of height, z how fast they rise in world units a second of world time,
//                   w how much of the opacity a scanline takes away, 0 to 1
//   SURFACE_PARAM2: not read
//
// The rim is where the surface turns away from the camera (either side). Its CPU twin is SurfaceSamples::Hologram
// (src/renderer/SurfaceSamples.hpp), line for line.
#include "surface_interface.glsl"

void main() {
    vec3 N = normalize(fragNormal);
    vec3 V = normalize(ubo.cameraPosition.xyz - fragWorldPos);
    float rim = pow(max(1.0 - abs(dot(N, V)), 0.0), max(SURFACE_PARAM1.x, 0.01));

    float phase = 6.2831853 * (fragWorldPos.y - SURFACE_TIME_WORLD * SURFACE_PARAM1.z) * SURFACE_PARAM1.y;
    float scanline = 0.5 + 0.5 * sin(phase);
    float opacity = clamp(SURFACE_PARAM0.a * (1.0 - clamp(SURFACE_PARAM1.w, 0.0, 1.0) * scanline) + rim, 0.0, 1.0);

    vec3 color = SURFACE_PARAM0.rgb * (1.0 + rim);
    outColor = vec4(SurfaceFog(color, fragWorldPos), opacity);
}
