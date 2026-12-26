#pragma once

#include <limits>
#include <optional>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/PhysicsSystem.hpp"
#include "core/Raycast.hpp"

namespace Supersonic {

// WHERE A RAY MEETS THE GROUND (HS19): a move order under the pointer, a building's ghost, the point a camera looks at.
//
// It looks at the HEIGHTFIELDS and at no other collider. PhysicsSystem::Raycast finds the same point and walks every collider in the world to get there; this walks only
// the terrains, and each one by its cells, so it is exact and cheap with a world full of units. Walls, buildings and units are not its business: a
// game that wants those asks the queries. The terrain it sees is the one the queries see (the same placement: the parent's world matrix times the local one, one scale,
// the largest), skipped by the same rules (switched off, no transform, an entity that also has a box, capsule or sphere) and by the filter's ignore, triggers, layers
// and mover layer (approximateShapes and hitFromInside mean nothing here). The march is Heightfield::RaycastExact, which also hits where the queries' march misses a ray
// that comes in at a far edge (Heightfield.hpp). A reader: the grid comes from HeightfieldCache::Read, which keeps nothing, so a world with no
// physics step rebuilds a terrain's grid on each call. Call it between ticks, not inside a physics step.
struct GroundHit {
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float distance{0.0f};                     // world units along the ray
    entt::entity terrain{entt::null};         // null for the plane of GroundPoint
};

class TerrainPick {
public:
    // The nearest terrain the ray meets within `maxDistance` (an infinite one is as far as floats go), or nothing. The direction need not be unit length; a ray that is not
    // finite, a zero direction or a distance that is not above zero is nothing. Of two terrains at the same distance, the one the registry walks first (under PhysicsSettings::canonicalOrder, the lowest stable id).
    static std::optional<GroundHit> Raycast(entt::registry& registry, const Ray& ray, float maxDistance, const QueryFilter& filter = {});

    // Raycast, else the plane y = planeHeight for a ray that comes down onto it from above, within maxDistance. A ray that runs level or up meets no plane.
    static std::optional<GroundHit> GroundPoint(entt::registry& registry, const Ray& ray, float planeHeight, float maxDistance = std::numeric_limits<float>::infinity(),
                                                const QueryFilter& filter = {});

    // The height of the highest terrain surface above or below (x, z), or nothing where there is none.
    static std::optional<float> HeightUnder(entt::registry& registry, float x, float z, const QueryFilter& filter = {});
};

} // namespace Supersonic
