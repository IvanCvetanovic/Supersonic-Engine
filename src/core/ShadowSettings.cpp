#include "core/ShadowSettings.hpp"

#include <cmath>

namespace Supersonic::ShadowSettings {

uint32_t ClampMapSize(uint32_t texels) {
    if (texels == 0u) return 0u;
    return texels < kMinMapSize ? kMinMapSize : texels > kMaxMapSize ? kMaxMapSize : texels;
}

ShadowMapSizes Resolve(uint32_t all, uint32_t lamps) {
    const uint32_t every = ClampMapSize(all);
    const uint32_t lamp = ClampMapSize(lamps);

    ShadowMapSizes sizes;
    if (every != 0u) sizes = ShadowMapSizes{every, every, every};
    if (lamp != 0u) sizes.point = sizes.spot = lamp;
    return sizes;
}

uint32_t MapCount(uint32_t budget) {
    return budget == 0u ? 1u : budget;
}

uint32_t MapSide(uint32_t size, uint32_t budget) {
    return budget == 0u ? kMinMapSize : size;
}

uint64_t MemoryBytes(const ShadowMapSizes& sizes, const ShadowCasterBudget& budget) {
    const auto square = [](uint32_t side) { return static_cast<uint64_t>(side) * side * 4u; };
    return square(sizes.sun) * kSunLayers + square(MapSide(sizes.point, budget.point)) * 6u * MapCount(budget.point) +
           square(MapSide(sizes.spot, budget.spot)) * MapCount(budget.spot);
}

ShadowCasterBudget ClampBudget(ShadowCasterBudget budget) {
    if (budget.point > kPointCasters) budget.point = kPointCasters;
    if (budget.spot > kSpotCasters) budget.spot = kSpotCasters;
    return budget;
}

uint32_t PassCount(ShadowCasterBudget budget) {
    return kSunLayers + budget.point * 6u + budget.spot;
}

float EffectiveDistance(float sceneDistance, float cap) {
    const float distance = std::isfinite(sceneDistance) ? sceneDistance : 60.0f;
    return (std::isfinite(cap) && cap > 0.0f && cap < distance) ? cap : distance;
}

} // namespace Supersonic::ShadowSettings
