#pragma once

// THE TERRAIN THAT COUNTS AS GROUND, and its height under a point: what the vision grid stamps (HS12, VisionSystem::StampTerrain) and the minimap bakes (HS13,
// MinimapScene::BakeTerrain), so that the two read the same ground. A heightfield counts when it is not a trigger, is on a wanted layer, is switched on, has no box,
// capsule or sphere of its own (the solver collides such an entity as that shape) and stands upright, parents composed. Its place is read as the solver and
// NavSystem::StampHeightfield read it: the translation, the columns' directions and the largest column length as the scale of all three axes.

#include <cstdint>
#include <functional>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

class Heightfield;

namespace TerrainGround {

struct Frame {
    glm::vec3 origin{0.0f};
    glm::vec3 axes[3]{glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)};
    float scale{1.0f};

    // Not tilted, mirrored or sheared.
    bool Upright() const;
};

Frame FrameOf(const glm::mat4& world);

// The surface's height (world y) under a point of the world (x and z), or false where this field has none.
bool HeightAt(const Heightfield& field, const Frame& frame, float worldX, float worldZ, float& outHeight);

// Calls `visit` for every terrain that counts, in the registry's order; the field is valid during that call only (the cache is read, not kept: HeightfieldCache::Read).
// `notUpright` is called for each terrain left out for its pose alone, so that the caller can say so.
void ForEach(entt::registry& registry, uint32_t layerMask, const std::function<void(const Heightfield&, const Frame&)>& visit,
             const std::function<void()>& notUpright);

} // namespace TerrainGround

} // namespace Supersonic
