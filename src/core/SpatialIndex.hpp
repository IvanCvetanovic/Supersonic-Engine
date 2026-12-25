#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Activation.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SpatialGrid.hpp"

namespace Supersonic {

// The registry's way into a SpatialGrid (card HS1): gathers entries from whatever the game points it at and answers in S3's words.
//
// A game owns one (or several: units, projectiles, pickups), configures it once and Rebuilds it in the tick before asking, in the
// `layers` or `scripts` step (ARCHITECTURE.md 8f). Nothing is global and nothing is in the state hash: what is built comes from
// hashed state every time.
//
//   SpatialIndex index;
//   index.Configure(config);
//   index.Rebuild(registry, registry.view<UnitComponent>(), [&](entt::entity e) {
//       return std::optional<SpatialShape>{{registry.get<UnitComponent>(e).radius, registry.get<UnitComponent>(e).team}};
//   });
//   index.OverlapSphere(at, 8.0f, near, {.ignore = self});
//
// IT IS A SNAPSHOT. An entity destroyed or moved after Rebuild is still where the index saw it until the next one.

struct SpatialShape {
    // 0 is a point. A negative or non-finite one is refused at Rebuild.
    float radius{0.0f};
    // A game's own bits, matched against QueryFilter::layerMask as a collider's layer is.
    uint32_t mask{kQueryAllLayers};
};

// The key an entity is ordered by: its stable id (core/EntityIds) when it has one from 1 to EntityIds::kMax, otherwise past every
// id, by its index. The same order as EntityIds::Before.
uint64_t SpatialKey(const entt::registry& registry, entt::entity entity);

class SpatialIndex {
public:
    bool Configure(const SpatialGrid::Config& config) { return m_grid.Configure(config); }

    // Replaces the contents with the entities `range` yields (a view, a vector: an entity listed twice is indexed twice).
    // `shapeOf(entity)` returns std::optional<SpatialShape>, nullopt leaving it out. Left out as well: an entity that does not exist,
    // has no TransformComponent or is switched off, itself or an ancestor. The position is the entity's world position now
    // (a parented one composed from its local transforms, not from the last frame's cached matrix). A non-finite position or a bad
    // radius is refused and counted in the report.
    template <typename Range, typename ShapeOf>
    SpatialGrid::BuildReport Rebuild(const entt::registry& registry, const Range& range, ShapeOf&& shapeOf) {
        m_entries.clear();
        const bool anyOff = Activation::Any(registry);
        for (const entt::entity entity : range) {
            if (!usable(registry, entity, anyOff)) continue;
            const std::optional<SpatialShape> shape = shapeOf(entity);
            if (shape) m_entries.push_back(entryFor(registry, entity, *shape));
        }
        return m_grid.Build(m_entries);
    }

    // ---- S3's queries over the index. ---------------------------------------------------------------------------------------
    //
    // Each appends. QueryFilter::layerMask, ignore and hitFromInside are read; includeTriggers, moverLayer and approximateShapes
    // describe colliders and are not. Distances and rays are planar (SpatialGrid).

    // Ascending by stable id.
    void OverlapSphere(const glm::vec3& centre, float radius, std::vector<entt::entity>& out, const QueryFilter& filter = {}) const;
    void OverlapBox(const glm::vec3& centre, const glm::vec3& halfExtent, std::vector<entt::entity>& out, const QueryFilter& filter = {}) const;
    // Nearest first, ties by stable id.
    void NearestN(const glm::vec3& centre, size_t k, float maxRadius, std::vector<entt::entity>& out, const QueryFilter& filter = {}) const;
    // S3's RaycastAll: nearest first, ties by stable id, cut to maxHits when not 0. `distance` is along the planar ray, `point` is
    // on the ray there, `normal` is planar, from the entry's centre (opposite the ray when it starts inside). `surface` and `isTrigger` describe a collider and stay 0 and false
    // whatever the entity has: PhysicsSystem::SurfaceOf(registry, hit.entity) answers its surface.
    void RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter,
                    std::vector<PhysicsSystem::RayHit>& out, size_t maxHits = 0) const;

    // The grid itself, for CellWalk, the counts and a query that keeps its own buffers.
    const SpatialGrid& Grid() const { return m_grid; }
    size_t Size() const { return m_grid.Size(); }

private:
    static bool usable(const entt::registry& registry, entt::entity entity, bool anyOff);
    static SpatialGrid::Entry entryFor(const entt::registry& registry, entt::entity entity, const SpatialShape& shape);

    SpatialGrid m_grid;
    std::vector<SpatialGrid::Entry> m_entries;  // Rebuild's scratch, kept for its capacity
};

} // namespace Supersonic
