#include "core/ColliderGeometry.hpp"
#include "core/CompoundCollider.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic::ColliderGeometry {

// ---- Which collider an entity has, by the solver's own precedence ----
//
// PhysicsSystem gathers Box, then Capsule (not with a Box), then Sphere (not with either), then a Hull (only with none of
// those and no Heightfield), then a Heightfield (not with Box, Capsule or Sphere), then the tile maps, then a triangle mesh
// (only with none of the others): an entity carrying two collides as the first of these and never as the second, so a picture that drew both would show a shape nothing collides with
// (PhysicsSystem.cpp, the gather; and the same order in the queries).
Kind KindOf(const entt::registry& registry, entt::entity entity) {
    if (registry.all_of<BoxColliderComponent>(entity)) return Kind::Box;
    if (registry.all_of<CapsuleColliderComponent>(entity)) return Kind::Capsule;
    if (registry.all_of<SphereColliderComponent>(entity)) return Kind::Sphere;
    const bool field = registry.all_of<HeightfieldColliderComponent>(entity);
    if (!field && registry.all_of<ConvexHullColliderComponent>(entity)) return Kind::Hull;
    if (field) return Kind::Heightfield;
    if (registry.all_of<MeshColliderComponent>(entity) && !registry.all_of<TilemapColliderComponent>(entity)) return Kind::Mesh;
    if (CompoundCollider::Active(registry, entity)) return Kind::Compound;
    return Kind::None;
}

bool IsTrigger(const entt::registry& registry, entt::entity entity, Kind kind) {
    switch (kind) {
    case Kind::Box: {
        const auto* component = registry.try_get<BoxColliderComponent>(entity);
        return component != nullptr && component->isTrigger;
    }
    case Kind::Capsule: {
        const auto* component = registry.try_get<CapsuleColliderComponent>(entity);
        return component != nullptr && component->isTrigger;
    }
    case Kind::Sphere: {
        const auto* component = registry.try_get<SphereColliderComponent>(entity);
        return component != nullptr && component->isTrigger;
    }
    case Kind::Hull: {
        const auto* component = registry.try_get<ConvexHullColliderComponent>(entity);
        return component != nullptr && component->isTrigger;
    }
    case Kind::Heightfield: {
        const auto* component = registry.try_get<HeightfieldColliderComponent>(entity);
        return component != nullptr && component->isTrigger;
    }
    case Kind::Mesh: {
        const auto* component = registry.try_get<MeshColliderComponent>(entity);
        return component != nullptr && component->isTrigger;
    }
    case Kind::Compound: {
        // A trigger only when every part of it is.
        const auto* component = registry.try_get<CompoundColliderComponent>(entity);
        if (component == nullptr || CompoundCollider::Count(*component) == 0) return false;
        for (std::size_t i = 0; i < CompoundCollider::Count(*component); ++i) {
            if (!component->parts[i].isTrigger) return false;
        }
        return true;
    }
    case Kind::None:
        break;
    }
    return false;
}

// ---- Placement: the solver's rules, written out again (PhysicsSystem.cpp, the gather) ----

glm::vec3 ColliderCentre(const glm::mat4& world, const glm::vec3& localCenter) {
    glm::vec3 centre(world[3]);
    if (localCenter != glm::vec3(0.0f)) centre += glm::vec3(world * glm::vec4(localCenter, 0.0f));
    return centre;
}

BoxPlacement PlaceBox(const glm::mat4& world, const BoxColliderComponent& box) {
    // The world matrix's columns carry rotation AND scale, so a column times a half size is that half extent in the world;
    // the solver gets there as (column / length) x (half x length), the same vector.
    const glm::vec3 half = box.size * 0.5f;
    BoxPlacement placed;
    placed.centre = ColliderCentre(world, box.center);
    for (int axis = 0; axis < 3; ++axis) placed.halfAxes[axis] = glm::vec3(world[axis]) * half[axis];
    return placed;
}

SpherePlacement PlaceSphere(const glm::mat4& world, const SphereColliderComponent& sphere) {
    // One radius out of three scales: the largest column, as the solver takes it (a non-uniform scale on a sphere errs by
    // over-reporting).
    float largest = 0.0f;
    for (int axis = 0; axis < 3; ++axis) largest = std::max(largest, glm::length(glm::vec3(world[axis])));
    return SpherePlacement{ColliderCentre(world, sphere.center), sphere.radius * largest};
}

CapsulePlacement PlaceCapsule(const glm::mat4& world, const CapsuleColliderComponent& capsule) {
    // Radius from the larger of the two lateral scales, half the height from the Y one, the straight section whatever of
    // that is left after the two caps (a capsule shorter than its width is a ball), along the normalised Y column.
    const float lengthX = glm::length(glm::vec3(world[0]));
    const float lengthY = glm::length(glm::vec3(world[1]));
    const float lengthZ = glm::length(glm::vec3(world[2]));
    const float radius = std::max(capsule.radius * lengthX, capsule.radius * lengthZ);
    const float halfHeight = std::max(capsule.height * 0.5f * lengthY, radius);
    const float halfSegment = std::max(halfHeight - radius, 0.0f);
    const glm::vec3 axis = lengthY > 1e-6f ? glm::vec3(world[1]) / lengthY : glm::vec3(0.0f, 1.0f, 0.0f);

    const glm::vec3 centre = ColliderCentre(world, capsule.center);
    return CapsulePlacement{centre - axis * halfSegment, centre + axis * halfSegment, radius};
}

FieldPlacement PlaceField(const glm::mat4& world) {
    FieldPlacement placed;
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

// ---- The editable shapes' world description ----

bool Describe(const entt::registry& registry, entt::entity entity, Kind kind, World& out) {
    if (entity == entt::null || !registry.valid(entity)) return false;
    const auto* placed = registry.try_get<WorldTransformComponent>(entity);
    if (placed == nullptr) return false;
    const glm::mat4& world = placed->matrix;

    World shape;
    shape.kind = kind;
    // The solver's axes: each column normalised, and the identity axis for a column with no length.
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column(world[axis]);
        const float length = glm::length(column);
        shape.scale[axis] = length;
        shape.axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
    }

    switch (kind) {
    case Kind::Box: {
        const auto* box = registry.try_get<BoxColliderComponent>(entity);
        if (box == nullptr) return false;
        shape.isTrigger = box->isTrigger;
        shape.centre = ColliderCentre(world, box->center);
        for (int axis = 0; axis < 3; ++axis) shape.halfExtent[axis] = box->size[axis] * 0.5f * shape.scale[axis];
        break;
    }
    case Kind::Sphere: {
        const auto* sphere = registry.try_get<SphereColliderComponent>(entity);
        if (sphere == nullptr) return false;
        shape.isTrigger = sphere->isTrigger;
        shape.centre = ColliderCentre(world, sphere->center);
        const SpherePlacement placedSphere = PlaceSphere(world, *sphere);
        shape.radius = placedSphere.radius;
        shape.halfExtent = glm::vec3(shape.radius);
        break;
    }
    case Kind::Capsule: {
        const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity);
        if (capsule == nullptr) return false;
        shape.isTrigger = capsule->isTrigger;
        shape.centre = ColliderCentre(world, capsule->center);
        // PlaceCapsule's own arithmetic, so that the two cannot differ by a bit.
        shape.radius = std::max(capsule->radius * shape.scale.x, capsule->radius * shape.scale.z);
        shape.halfHeight = std::max(capsule->height * 0.5f * shape.scale.y, shape.radius);
        shape.halfSegment = std::max(shape.halfHeight - shape.radius, 0.0f);
        shape.halfExtent = glm::vec3(shape.radius, shape.halfHeight, shape.radius);
        break;
    }
    case Kind::None:
    case Kind::Hull:
    case Kind::Heightfield:
    case Kind::Mesh:
    case Kind::Compound:
        return false;
    }
    out = shape;
    return true;
}

bool DescribeEffective(const entt::registry& registry, entt::entity entity, World& out) {
    return Describe(registry, entity, KindOf(registry, entity), out);
}

} // namespace Supersonic::ColliderGeometry
