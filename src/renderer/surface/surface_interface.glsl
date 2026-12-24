// What a game's own surface shader is written against (HK9).
//
// A surface shader is a fragment shader named by a material
// (MaterialComponent::surfaceShaderPath). The engine's vertex stage feeds it,
// the draw's descriptor sets are the scene pass's own, and it owns everything
// about the pixel: lighting, discard and fog included.
//
//   #version 450
//   #extension GL_GOOGLE_include_directive : require
//   #include "surface_interface.glsl"
//
//   void main() {
//       outColor = vec4(SurfaceFog(SURFACE_PARAM0.rgb, fragWorldPos), 1.0);
//   }
//
// Compile it with the CMake function supersonic_add_surface_shader, which passes
// -I for this folder and for assets/shaders (where scene_ubo.glsl is).
//
// Must match renderer/SurfaceContract.hpp and assets/shaders/shader.frag;
// test_materials holds it to both. A change here means every game's .spv has to
// be built again, and needs an UPGRADING.md entry of its own.

#ifndef SUPERSONIC_SURFACE_INTERFACE_GLSL
#define SUPERSONIC_SURFACE_INTERFACE_GLSL

layout(location = 0) in vec3 fragNormal;
layout(location = 1) in vec3 fragColor;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) in vec3 fragWorldPos;
layout(location = 4) in vec3 fragTangent;
layout(location = 5) in vec3 fragBitangent;
// Which record this draw is.
layout(location = 6) flat in int fragInstance;

layout(location = 0) out vec4 outColor;

#include "scene_ubo.glsl"

// The draw's maps, as its material names them. Coordinates are the mesh's own:
// a shader that wants the material's UV scroll or atlas cell computes it.
layout(set = 1, binding = 0) uniform sampler2D albedoMap;
layout(set = 1, binding = 1) uniform sampler2D normalMap;
layout(set = 1, binding = 2) uniform sampler2D ormMap;
layout(set = 1, binding = 3) uniform sampler2D overlayMap;
layout(set = 1, binding = 4) uniform sampler2D glossMap;

struct InstanceData {
    mat4 model;
    vec4 albedoColor;
    vec4 material;
    vec4 emissive;
    int skinPaletteBase;
    int skinJointCount;
    int probeIndex;
    int flags;
};

layout(std430, set = 0, binding = 11) readonly buffer InstanceBuffer {
    InstanceData instances[];
};

// The material's twelve numbers (surfaceParams). They travel in the record
// where a lit draw carries its colour, its material factors and its emission.
#define SURFACE_PARAM0 (instances[fragInstance].albedoColor)
#define SURFACE_PARAM1 (instances[fragInstance].material)
#define SURFACE_PARAM2 (instances[fragInstance].emissive)

// Seconds, both wrapped at 4096 so that a shader whose period divides 4096
// loops without a seam. WORLD stops when the game is paused or held and follows
// the time scale; REAL follows the frame clock.
//
// The scene block gets the member these read with the Wave 6 shader batch;
// until it does, a shader that uses either does not compile.
#define SURFACE_TIME_WORLD (ubo.surfaceClock.x)
#define SURFACE_TIME_REAL (ubo.surfaceClock.y)

// The scene's fog, exactly as the stock shader applies it. A shader that skips
// it stands out of the fog.
vec3 SurfaceFog(vec3 color, vec3 worldPos) {
    float fogDensity = ubo.fogColorAndDensity.a;
    if (fogDensity > 0.0) {
        float viewDistance = length(ubo.cameraPosition.xyz - worldPos);
        float f = viewDistance * fogDensity;
        float visibility = clamp(exp2(-f * f), 0.0, 1.0);
        color = mix(ubo.fogColorAndDensity.rgb, color, visibility);
    }
    return color;
}

#endif // SUPERSONIC_SURFACE_INTERFACE_GLSL
