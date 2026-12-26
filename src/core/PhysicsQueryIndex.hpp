#pragma once

// A query index (HS2): every collider's bounds in a grid, so that many queries over a world that is not moving look at the colliders near them instead of at
// every one. It answers as PhysicsSystem's queries do - element for element, in the same order, to the same bits - because it visits the same colliders through
// the same per-kind code and runs the same query bodies; it only leaves out colliders those bodies would have rejected (PhysicsQueries.cpp).
//
// A SNAPSHOT, AND ONLY A CALLER'S. Build walks the colliders once. From then until the last query, nothing that changes a collider or where it is may happen: no
// transform, collider, parent, activation or canonical-order change, no step, nothing added or removed. Under that rule the answers are the walk's. What is
// destroyed or loses its collider after Build is left out, and never a crash; nothing else is noticed. Build again when the world has changed: once after the step
// and before the queries of a tick is the use it is made for. PhysicsSystem's own queries do not use an index, and no engine system builds one.
//
// Like those queries it is not thread-safe (it writes the placement caches in the registry's context) and a ShapeCastOptions hook must not call a query.

#include <cstddef>
#include <cstdint>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/BoundsGrid.hpp"
#include "core/PhysicsSystem.hpp"

namespace Supersonic {

class PhysicsQueryIndex {
public:
    // What the last query looked at.
    struct Stats {
        std::size_t candidates{0};     // the colliders handed to the query, in walk order
        std::size_t itemsTested{0};    // boxes the grid tested
        std::size_t cellsVisited{0};
    };

    // Forgets what it held and files every collider of `registry`, which the queries below then read. The registry must outlive them.
    void Build(entt::registry& registry);
    void Clear();

    // How many shapes are filed: a compound is one for each of its parts.
    std::size_t Size() const { return m_entries.size(); }
    const Stats& LastStats() const { return m_stats; }

    // As PhysicsSystem's queries of the same names that take a filter. Before any Build they find nothing, and IsGrounded is false: there is no registry to read a ground plane from.
    PhysicsSystem::RayHit Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter);
    void RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter,
                    std::vector<PhysicsSystem::RayHit>& out, size_t maxHits = 0);
    void OverlapSphere(const glm::vec3& centre, float radius, std::vector<entt::entity>& outEntities, const QueryFilter& filter);
    void OverlapShape(const PhysicsShape& shape, std::vector<entt::entity>& outEntities, const QueryFilter& filter);
    void OverlapShapeHits(const PhysicsShape& shape, std::vector<PhysicsSystem::OverlapHit>& out, const QueryFilter& filter);
    void OverlapPoint(const glm::vec3& point, std::vector<entt::entity>& outEntities, const QueryFilter& filter);
    ShapeCastHit ShapeCast(const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter, const ShapeCastOptions& options);
    ShapeCastHit ShapeCast(const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter) {
        return ShapeCast(shape, motion, filter, ShapeCastOptions{});
    }
    void ShapeCastAll(const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter, const ShapeCastOptions& options,
                      std::vector<ShapeCastHit>& out, size_t maxHits = 0);
    bool IsGrounded(const glm::vec3& footPosition, float distance, const QueryFilter& filter);

private:
    friend struct IndexSource;

    // One shape of the walk, by what finds it again: the collider kind (PhysicsQueries.cpp's own), its entity and, for a compound, the part.
    struct Entry {
        entt::entity entity{entt::null};
        uint32_t part{0};
        uint8_t kind{0};
    };

    entt::registry* m_registry{nullptr};
    std::vector<Entry> m_entries;            // in walk order
    std::vector<uint32_t> m_entryOfItem;     // the grid's item i is m_entries[m_entryOfItem[i]]; ascending, so the grid's order is the walk's
    BoundsGrid m_grid;
    float m_largestTarget{0.0f};             // the largest |centre| + |bounds| filed, which bounds a cast's tolerance
    std::vector<uint32_t> m_found;           // scratch
    Stats m_stats;
};

} // namespace Supersonic
