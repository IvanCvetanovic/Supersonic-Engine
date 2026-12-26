#include "core/TerrainPick.hpp"

#include <algorithm>
#include <cmath>

#include "core/Activation.hpp"
#include "core/CanonicalOrder.hpp"
#include "core/Components.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"

namespace Supersonic {
namespace {

// The queries' unbounded range (PhysicsQueries.cpp): finite, so that the cell march has an end to reach.
constexpr float kFarthest = 1e30f;

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The ray's unit direction and range, held to the queries' rules; false for one that means nothing.
bool prepare(const Ray& ray, float& maxDistance, glm::vec3& direction) {
    if (!finite(ray.origin) || !finite(ray.direction)) return false;
    if (!(maxDistance > 0.0f)) return false;
    maxDistance = std::min(maxDistance, kFarthest);
    const float length = glm::length(ray.direction);
    if (!(length >= 1e-8f) || !std::isfinite(length)) return false;
    direction = ray.direction / length;
    return true;
}

// Where a terrain stands, as the queries place it: the parent's cached world matrix times the local one, unit axes and ONE scale, the largest.
struct Placed {
    glm::vec3 origin{0.0f};
    glm::mat3 axes{1.0f};
    float scale{1.0f};
};

glm::mat4 parentWorldMatrix(const entt::registry& registry, entt::entity entity) {
    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    if (!hierarchy || hierarchy->parent == entt::null || !registry.valid(hierarchy->parent)) return glm::mat4(1.0f);
    const auto* world = registry.try_get<WorldTransformComponent>(hierarchy->parent);
    return world ? world->matrix : glm::mat4(1.0f);
}

Placed place(const entt::registry& registry, entt::entity entity, const TransformComponent& transform) {
    const glm::mat4 world = parentWorldMatrix(registry, entity) * transform.getModelMatrix();
    Placed placed;
    placed.origin = glm::vec3(world[3]);
    float largest = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column(world[axis]);
        const float length = glm::length(column);
        placed.axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
        largest = std::max(largest, length);
    }
    placed.scale = largest > 1e-6f ? largest : 1.0f;
    return placed;
}

// Every terrain a pick can see, in the registry's order, or by stable id under PhysicsSettings::canonicalOrder (card HS18). The filter and the other rules are asked BEFORE the grid is fetched.
template <typename Visit>
void forEachTerrain(entt::registry& registry, const QueryFilter& filter, Visit&& visit) {
    const bool anyInactive = Activation::Any(registry);
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    for (const entt::entity entity : CanonicalOrder::Walk(registry, registry.view<HeightfieldColliderComponent>(), CanonicalOrder::Physics(registry))) {
        // The solver and the queries take such an entity as the box, capsule or sphere it also has.
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent>(entity)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const auto* transform = registry.try_get<TransformComponent>(entity);
        if (!transform) continue;
        const auto& terrain = registry.get<HeightfieldColliderComponent>(entity);
        if (entity == filter.ignore) continue;
        if (terrain.isTrigger && !filter.includeTriggers) continue;
        if ((filter.layerMask & terrain.layer) == 0) continue;
        if (filter.moverLayer != 0 && (terrain.collidesWith & filter.moverLayer) == 0) continue;
        // Read, not Get: a reader keeps nothing, and the grid is used before the next is asked for.
        const Heightfield* field = cache.Read(terrain);
        if (!field) continue;
        visit(entity, *field, place(registry, entity, *transform));
    }
}

// The ray taken into the grid's own space, its distance brought back in world units.
bool meets(const Heightfield& field, const Placed& placed, const glm::vec3& origin, const glm::vec3& direction, float maxDistance, float& outDistance, glm::vec3& outNormal) {
    const glm::mat3 intoField = glm::transpose(placed.axes);
    const float inverseScale = 1.0f / placed.scale;
    const glm::vec3 localOrigin = intoField * (origin - placed.origin) * inverseScale;
    const glm::vec3 localRay = intoField * direction;
    float localDistance = 0.0f;
    glm::vec3 localNormal(0.0f, 1.0f, 0.0f);
    if (!field.RaycastExact(localOrigin, localRay, maxDistance * inverseScale, localDistance, localNormal)) return false;
    outDistance = localDistance * placed.scale;
    outNormal = placed.axes * localNormal;
    return true;
}

} // namespace

std::optional<GroundHit> TerrainPick::Raycast(entt::registry& registry, const Ray& ray, float maxDistance, const QueryFilter& filter) {
    glm::vec3 direction(0.0f);
    if (!prepare(ray, maxDistance, direction)) return std::nullopt;

    std::optional<GroundHit> best;
    float nearest = maxDistance;
    forEachTerrain(registry, filter, [&](entt::entity entity, const Heightfield& field, const Placed& placed) {
        float distance = 0.0f;
        glm::vec3 normal(0.0f, 1.0f, 0.0f);
        if (!meets(field, placed, ray.origin, direction, nearest, distance, normal)) return;
        // A tie goes to the terrain walked first, as in the queries.
        if (distance > nearest || (distance == nearest && best)) return;
        nearest = distance;
        best = GroundHit{ray.origin + direction * distance, normal, distance, entity};
    });
    return best;
}

std::optional<GroundHit> TerrainPick::GroundPoint(entt::registry& registry, const Ray& ray, float planeHeight, float maxDistance, const QueryFilter& filter) {
    if (std::optional<GroundHit> hit = Raycast(registry, ray, maxDistance, filter)) return hit;

    glm::vec3 direction(0.0f);
    if (!prepare(ray, maxDistance, direction)) return std::nullopt;
    // Only a ray coming down onto the plane from above (a NaN plane is met by none).
    if (!(direction.y < 0.0f) || !(ray.origin.y >= planeHeight)) return std::nullopt;
    const float distance = (planeHeight - ray.origin.y) / direction.y;
    if (!(distance <= maxDistance)) return std::nullopt;
    glm::vec3 point = ray.origin + direction * distance;
    point.y = planeHeight;
    return GroundHit{point, glm::vec3(0.0f, 1.0f, 0.0f), distance, entt::null};
}

std::optional<float> TerrainPick::HeightUnder(entt::registry& registry, float x, float z, const QueryFilter& filter) {
    if (!std::isfinite(x) || !std::isfinite(z)) return std::nullopt;
    std::optional<float> highest;
    forEachTerrain(registry, filter, [&](entt::entity, const Heightfield& field, const Placed& placed) {
        // A vertical ray from just above this field's own highest corner, so that the distance, and with it the rounding, is no more than the terrain's own size.
        const glm::vec3 localMin = field.LocalMin();
        const glm::vec3 localMax = field.LocalMax();
        float low = std::numeric_limits<float>::max();
        float high = std::numeric_limits<float>::lowest();
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec3 local((corner & 1) ? localMax.x : localMin.x, (corner & 2) ? localMax.y : localMin.y, (corner & 4) ? localMax.z : localMin.z);
            const float y = placed.origin.y + (placed.axes * (local * placed.scale)).y;
            low = std::min(low, y);
            high = std::max(high, y);
        }
        const glm::vec3 from(x, high + 1.0f, z);
        float distance = 0.0f;
        glm::vec3 normal(0.0f, 1.0f, 0.0f);
        if (!finite(from) || !meets(field, placed, from, glm::vec3(0.0f, -1.0f, 0.0f), std::min(high - low + 2.0f, kFarthest), distance, normal)) return;
        const float height = from.y - distance;
        if (!highest || height > *highest) highest = height;
    });
    return highest;
}

} // namespace Supersonic
