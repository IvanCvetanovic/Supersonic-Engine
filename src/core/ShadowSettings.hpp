// The sizes of the renderer's shadow maps (HK5): three numbers, what a game states them as, and what they cost in memory.
//
// Core and not renderer, so that GameRuntime (which the window-less run reads) can resolve a manifest without reaching a renderer header; VulkanRenderer.cpp
// static_asserts that the counts below are the renderer's own.
#pragma once

#include <cstdint>

namespace Supersonic {

// Texels a side of the renderer's three shadow maps. The default is what every game had before it could say: the sun's cascades at 2048, the point lamps' cubes
// and the spot lamps' maps at 1024.
struct ShadowMapSizes {
    uint32_t sun{2048};    // the sun's cascade array, kSunLayers of them
    uint32_t point{1024};  // each face of a point lamp's cube
    uint32_t spot{1024};   // each spot lamp's map

    bool operator==(const ShadowMapSizes&) const = default;
};

// How many lamps may cast a shadow at once (HK8): a weak chip chooses one or none, and a lamp past the number shines without a shadow. The default is the renderer's capacity, which
// is as many as the scene shader reads (more needs a shader edit, HK8 steps 2 and 3).
struct ShadowCasterBudget {
    uint32_t point{2};  // point lamps: a cube of six depth passes each
    uint32_t spot{2};   // spot lamps: one pass each

    bool operator==(const ShadowCasterBudget&) const = default;
};

namespace ShadowSettings {

inline constexpr uint32_t kMinMapSize = 16;
inline constexpr uint32_t kMaxMapSize = 4096;

// The layers of the sun's shadow map array, ShadowCascades' cascades; the lamps' images are counted by the budget (MapCount, below).
inline constexpr uint32_t kSunLayers = 4;

// How many lamps of each kind can cast at all: PointShadow::kMaxShadowCasters and SpotLight::kMaxShadowCasters, which VulkanRenderer.cpp holds them to.
inline constexpr uint32_t kPointCasters = 2;
inline constexpr uint32_t kSpotCasters = 2;

// Each number brought to the renderer's capacity.
ShadowCasterBudget ClampBudget(ShadowCasterBudget budget);

// The depth passes a frame has for this budget: the sun's cascades, six for each point lamp that may cast and one for each spot lamp. 18 at the default.
uint32_t PassCount(ShadowCasterBudget budget);

// 0 stays 0 ("not stated"); anything else is brought into kMinMapSize to kMaxMapSize.
uint32_t ClampMapSize(uint32_t texels);

// The launch's three sizes from the two numbers a game states (GameManifest::shadowMapResolution and ::lampShadowMapResolution), each clamped:
//   neither   sun 2048, lamps 1024 (the default)
//   all N     every map at N, as it always was
//   lamps M   sun as the first says, the point and spot lamps at M
ShadowMapSizes Resolve(uint32_t all, uint32_t lamps);

// What the lamps' maps are made as for a budget (HK8 step 4): one image of each kind of lamp per lamp that may cast, and, where none may, one of the smallest size, since the shader's
// descriptors must name an image whether or not anything is drawn into it.
uint32_t MapCount(uint32_t budget);                 // max(budget, 1)
uint32_t MapSide(uint32_t size, uint32_t budget);   // `size`, or kMinMapSize for a budget of 0

// Bytes of depth memory the sizes and budget allocate (four bytes a texel). The default is 120 MiB (64 for the sun's four cascades, 48 for two cubes, 8 for two spot maps); 3072 all round is
// 648 MiB. Arithmetic for whatever budget is asked: the renderer's budget is clamped to its capacity first.
uint64_t MemoryBytes(const ShadowMapSizes& sizes, const ShadowCasterBudget& budget = {});

// How far the sun casts this frame: the scene's distance (a number that is not finite is the default 60), shortened to a cap that is a positive number.
float EffectiveDistance(float sceneDistance, float cap);

} // namespace ShadowSettings
} // namespace Supersonic
