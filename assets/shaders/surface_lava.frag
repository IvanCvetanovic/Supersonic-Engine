#version 450
#extension GL_GOOGLE_include_directive : require
// A sample surface shader (HK9): molten ground, lit by nothing but itself. A material names assets/shaders/surface_lava.spv.
//
//   SURFACE_PARAM0: rgb the glowing colour (linear, may exceed 1), a the pattern's waves per world unit
//   SURFACE_PARAM1: rgb the crust's colour, a how fast the pattern flows towards +x, in world units a second of world time
//   SURFACE_PARAM2: not read
//
// The pattern is a function of the world position (x + z and y + z, so that a floor and a wall both show it) and of the world clock, so it stops
// when the game is paused and follows the time scale. It loops without a seam at the clock's 4096 s wrap only when speed x frequency x 4096 is an
// EVEN whole number: the veins repeat every pattern unit along x, the pools every two. No screen derivative and no texture: its CPU twin is
// SurfaceSamples::Lava (src/renderer/SurfaceSamples.hpp), line for line.
#include "surface_interface.glsl"

void main() {
    float frequency = SURFACE_PARAM0.a;
    float flow = SURFACE_TIME_WORLD * SURFACE_PARAM1.a;
    vec2 p = (fragWorldPos.xy + fragWorldPos.zz - vec2(flow, 0.0)) * frequency;

    float veins = sin(6.2831853 * p.x + 1.5 * sin(6.2831853 * p.y));
    float pools = sin(3.14159265 * (p.x + p.y) + 1.5 * sin(3.14159265 * p.x));
    float heat = clamp(0.5 + 0.35 * veins + 0.35 * pools, 0.0, 1.0);

    vec3 color = mix(SURFACE_PARAM1.rgb, SURFACE_PARAM0.rgb, heat * heat);
    outColor = vec4(SurfaceFog(color, fragWorldPos), 1.0);
}
