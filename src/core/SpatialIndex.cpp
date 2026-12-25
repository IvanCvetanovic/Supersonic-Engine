#include "core/SpatialIndex.hpp"

#include <cmath>

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic {

static_assert(SpatialGrid::kAllMasks == kQueryAllLayers, "a mask of every bit is a mask of every layer");

namespace {

SpatialGrid::Filter gridFilter(const QueryFilter& filter) {
    SpatialGrid::Filter grid;
    grid.layerMask = filter.layerMask;
    grid.ignoreHandle = filter.ignore == entt::null ? SpatialGrid::kNoHandle : static_cast<uint32_t>(entt::to_integral(filter.ignore));
    grid.hitFromInside = filter.hitFromInside;
    return grid;
}

void append(const std::vector<SpatialGrid::Found>& found, std::vector<entt::entity>& out) {
    for (const SpatialGrid::Found& one : found) out.push_back(static_cast<entt::entity>(one.handle));
}

} // namespace

uint64_t SpatialKey(const entt::registry& registry, entt::entity entity) {
    const EntityIds::Id id = EntityIds::Of(registry, entity);
    if (id != EntityIds::kNone && id <= EntityIds::kMax) return id;
    return (uint64_t{1} << 63) | static_cast<uint64_t>(entt::to_entity(entity));
}

bool SpatialIndex::usable(const entt::registry& registry, entt::entity entity, bool anyOff) {
    if (!registry.valid(entity) || !registry.all_of<TransformComponent>(entity)) return false;
    return !anyOff || Activation::IsActive(registry, entity);
}

SpatialGrid::Entry SpatialIndex::entryFor(const entt::registry& registry, entt::entity entity, const SpatialShape& shape) {
    SpatialGrid::Entry entry;
    entry.id = SpatialKey(registry, entity);
    entry.handle = static_cast<uint32_t>(entt::to_integral(entity));
    entry.radius = shape.radius;
    entry.mask = shape.mask;
    const auto* link = registry.try_get<HierarchyComponent>(entity);
    // A root's position is its own, to the bit; a child's is composed from what its parents are now.
    if (link == nullptr || link->parent == entt::null) {
        entry.position = registry.get<TransformComponent>(entity).position;
    } else {
        entry.position = glm::vec3(TransformSystem::CurrentWorldMatrix(registry, entity)[3]);
    }
    return entry;
}

void SpatialIndex::OverlapSphere(const glm::vec3& centre, float radius, std::vector<entt::entity>& out,
                                 const QueryFilter& filter) const {
    std::vector<SpatialGrid::Found> found;
    m_grid.OverlapSphere(centre, radius, gridFilter(filter), found);
    append(found, out);
}

void SpatialIndex::OverlapBox(const glm::vec3& centre, const glm::vec3& halfExtent, std::vector<entt::entity>& out,
                              const QueryFilter& filter) const {
    std::vector<SpatialGrid::Found> found;
    m_grid.OverlapBox(centre, halfExtent, gridFilter(filter), found);
    append(found, out);
}

void SpatialIndex::NearestN(const glm::vec3& centre, size_t k, float maxRadius, std::vector<entt::entity>& out,
                            const QueryFilter& filter) const {
    std::vector<SpatialGrid::Found> found;
    m_grid.NearestN(centre, k, maxRadius, gridFilter(filter), found);
    append(found, out);
}

void SpatialIndex::RaycastAll(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, const QueryFilter& filter,
                              std::vector<PhysicsSystem::RayHit>& out, size_t maxHits) const {
    std::vector<SpatialGrid::Hit> hits;
    m_grid.RaycastAll(origin, direction, maxDistance, gridFilter(filter), hits, maxHits);
    if (hits.empty()) return;

    // A hit came back, so the direction has a planar part.
    const bool xy = m_grid.Configuration().bounds.plane == NavBounds::Plane::XY;
    const double du = direction.x;
    const double dv = xy ? direction.y : direction.z;
    const double planarLength = std::sqrt(du * du + dv * dv);
    const glm::dvec3 ray(direction);
    const glm::dvec3 start(origin);
    const glm::vec3 facing = glm::vec3(-ray / std::sqrt(ray.x * ray.x + ray.y * ray.y + ray.z * ray.z));

    for (const SpatialGrid::Hit& one : hits) {
        PhysicsSystem::RayHit hit;
        hit.entity = static_cast<entt::entity>(one.handle);
        hit.distance = static_cast<float>(one.distance);
        hit.hit = true;
        hit.startsInside = one.startsInside;
        const glm::dvec3 point = start + ray * (one.distance / planarLength);
        hit.point = glm::vec3(point);
        const double nu = point.x - one.centre.x;
        const double nv = xy ? point.y - one.centre.y : point.z - one.centre.z;
        const double length = std::sqrt(nu * nu + nv * nv);
        if (one.startsInside || !(length > 0.0)) {
            hit.normal = facing;
        } else {
            const float a = static_cast<float>(nu / length);
            const float b = static_cast<float>(nv / length);
            hit.normal = xy ? glm::vec3(a, b, 0.0f) : glm::vec3(a, 0.0f, b);
        }
        out.push_back(hit);
    }
}

} // namespace Supersonic
