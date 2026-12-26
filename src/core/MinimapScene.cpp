#include "core/MinimapScene.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/Heightfield.hpp"
#include "core/Log.hpp"
#include "core/TerrainGround.hpp"

namespace Supersonic {

namespace {

// Whole millimetres of a number of metres, kept inside what an int holds; not a number is 0.
int32_t millimetres(float metres) {
    const double mm = static_cast<double>(metres) * 1000.0;
    if (std::isnan(mm)) return 0;
    return static_cast<int32_t>(std::floor(std::clamp(mm, -1.0e9, 1.0e9) + 0.5));
}

} // namespace

namespace MinimapScene {

bool BakeTerrain(entt::registry& registry, const MinimapArea& area, uint32_t width, uint32_t height, const MinimapTerrainStyle& style, MinimapImage& out,
                 uint32_t layerMask) {
    out = {};
    if (!area.Usable() || area.plane != NavBounds::Plane::XZ) return false;
    if (width == 0 || height == 0 || width > MinimapMapping::kMaxSide || height > MinimapMapping::kMaxSide) return false;
    const size_t count = static_cast<size_t>(width) * height;
    std::vector<int32_t> ground(count, 0);
    std::vector<uint8_t> covered(count, 0);
    const double across = static_cast<double>(area.extent.x) / width;
    const double along = static_cast<double>(area.extent.y) / height;
    TerrainGround::ForEach(
        registry, layerMask,
        [&](const Heightfield& field, const TerrainGround::Frame& frame) {
            size_t i = 0;
            for (uint32_t y = 0; y < height; ++y) {
                const float z = static_cast<float>(area.origin.z + (y + 0.5) * along);
                for (uint32_t x = 0; x < width; ++x, ++i) {
                    float metres = 0.0f;
                    if (!TerrainGround::HeightAt(field, frame, static_cast<float>(area.origin.x + (x + 0.5) * across), z, metres)) continue;
                    const int32_t mm = millimetres(metres);
                    ground[i] = covered[i] ? std::max(ground[i], mm) : mm;
                    covered[i] = 1;
                }
            }
        },
        [] { SUPERSONIC_LOG_WARN("MinimapScene") << "a terrain that is tilted, mirrored or sheared is not baked: only an upright one is."; });
    MinimapBuilder::ColourHeights(ground, covered, width, height, {static_cast<float>(across), static_cast<float>(along)}, style, out);
    return true;
}

} // namespace MinimapScene

} // namespace Supersonic
