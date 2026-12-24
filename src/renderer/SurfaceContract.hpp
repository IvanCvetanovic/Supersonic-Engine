#pragma once

// The numbers a game's own surface shader is written against (HK9). The GLSL
// half is renderer/surface/surface_interface.glsl, which a shader includes.
// test_materials reads that include and shader.frag as text and holds both to
// these: SPIR-V reports no mismatch between a vertex stage and a fragment stage
// that was compiled against an older include.

#include "renderer/VulkanPipeline.hpp"

#include <cstdint>

namespace Supersonic::SurfaceContract {

// The fragment inputs, as the engine's vertex stage (shader.vert) writes them.
inline constexpr uint32_t kNormalLocation = 0;
inline constexpr uint32_t kColorLocation = 1;
inline constexpr uint32_t kTexCoordLocation = 2;
inline constexpr uint32_t kWorldPosLocation = 3;
inline constexpr uint32_t kTangentLocation = 4;
inline constexpr uint32_t kBitangentLocation = 5;
inline constexpr uint32_t kInstanceLocation = 6;  // flat int: which record

// The per draw records, set 0.
inline constexpr uint32_t kInstanceBinding = 11;

// The record's mapping: a draw that names a surface shader carries the
// material's three vec4 of surfaceParams in the members a lit draw uses for
// these, and the shader reads them as SURFACE_PARAM0 to 2.
inline constexpr const char* kParam0Member = "albedoColor";
inline constexpr const char* kParam1Member = "material";
inline constexpr const char* kParam2Member = "emissive";

// The clock's lanes in the scene block: the first two of the group appended at
// its end. scene_ubo.glsl declares the member with the Wave 6 shader batch, and
// until then a shader that reads SURFACE_TIME_* does not compile.
inline constexpr const char* kWorldClockLane = "surfaceClock.x";
inline constexpr const char* kRealClockLane = "surfaceClock.y";

static_assert(sizeof(PushConstantData) == 128, "the record is 128 bytes; the include declares each member of it");
static_assert(VulkanPipeline::kMaterialBindingCount == 5, "the include declares five material maps");
static_assert(VulkanPipeline::kSamplersPerSceneSet + VulkanPipeline::kMaterialBindingCount == 13,
              "thirteen of the sixteen samplers every device has; a custom shader has no more");

} // namespace Supersonic::SurfaceContract
