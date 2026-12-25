#include "core/CompoundCollider.hpp"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace Supersonic::CompoundCollider {

bool Active(const entt::registry& registry, entt::entity entity) {
    return registry.all_of<CompoundColliderComponent>(entity) &&
           !registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent, HeightfieldColliderComponent, MeshColliderComponent,
                            TilemapColliderComponent>(entity);
}

std::size_t Count(const CompoundColliderComponent& compound) { return std::min(compound.parts.size(), kMaxParts); }

bool LocalBounds(const CompoundColliderComponent& compound, glm::vec3& outMin, glm::vec3& outMax) {
    if (Count(compound) == 0) return false;
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    for (std::size_t i = 0; i < Count(compound); ++i) {
        const Placed placed = Place(compound.parts[i], glm::mat4(1.0f));
        lo = i == 0 ? placed.centre - placed.halfExtent : glm::min(lo, placed.centre - placed.halfExtent);
        hi = i == 0 ? placed.centre + placed.halfExtent : glm::max(hi, placed.centre + placed.halfExtent);
    }
    outMin = lo;
    outMax = hi;
    return true;
}

Placed Place(const ColliderPart& part, const glm::mat4& entityWorld) {
    Placed placed;
    placed.shape = part.shape;

    TransformComponent local;
    local.position = part.center;
    local.rotation = part.rotation;
    placed.world = entityWorld * local.getModelMatrix();

    glm::vec3 half = part.size * 0.5f;
    if (part.shape == ColliderPart::Shape::Sphere) half = glm::vec3(part.radius);
    if (part.shape == ColliderPart::Shape::Capsule) half = glm::vec3(part.radius, part.height * 0.5f, part.radius);

    placed.centre = glm::vec3(placed.world[3]);
    const glm::mat3 basis(placed.world);
    for (int axis = 0; axis < 3; ++axis) {
        const float length = glm::length(basis[axis]);
        placed.axes[axis] = length > 1e-6f ? basis[axis] / length : glm::vec3(axis == 0, axis == 1, axis == 2);
        placed.localHalfExtent[axis] = half[axis] * length;
        placed.halfExtent[axis] = 0.0f;
    }
    placed.halfExtent = glm::abs(basis[0]) * half.x + glm::abs(basis[1]) * half.y + glm::abs(basis[2]) * half.z;

    if (part.shape == ColliderPart::Shape::Sphere) {
        // From the scale, not from the box of a turned transform, as a single sphere is.
        placed.radius = std::max({placed.localHalfExtent.x, placed.localHalfExtent.y, placed.localHalfExtent.z});
        placed.halfExtent = glm::vec3(placed.radius);
    } else if (part.shape == ColliderPart::Shape::Capsule) {
        placed.radius = std::max(placed.localHalfExtent.x, placed.localHalfExtent.z);
        const float halfHeight = std::max(placed.localHalfExtent.y, placed.radius);
        placed.halfSegment = std::max(halfHeight - placed.radius, 0.0f);
        placed.halfExtent = glm::abs(placed.axes[1]) * placed.halfSegment + glm::vec3(placed.radius);
        placed.localHalfExtent = glm::vec3(placed.radius, halfHeight, placed.radius);
    }
    return placed;
}

float Volume(const Placed& placed) {
    constexpr float kPi = glm::pi<float>();
    switch (placed.shape) {
    case ColliderPart::Shape::Sphere:
        return 4.0f / 3.0f * kPi * placed.radius * placed.radius * placed.radius;
    case ColliderPart::Shape::Capsule:
        return kPi * placed.radius * placed.radius * 2.0f * placed.localHalfExtent.y;
    case ColliderPart::Shape::Box:
        break;
    }
    return 8.0f * std::fabs(placed.localHalfExtent.x * placed.localHalfExtent.y * placed.localHalfExtent.z);
}

glm::vec3 LocalInertia(const Placed& placed, float mass) {
    if (placed.shape == ColliderPart::Shape::Sphere) return glm::vec3(0.4f * mass * placed.radius * placed.radius);
    if (placed.shape == ColliderPart::Shape::Capsule) {
        const float full = placed.localHalfExtent.y * 2.0f;
        const float aboutAxis = 0.5f * mass * placed.radius * placed.radius;
        const float acrossAxis = mass * (3.0f * placed.radius * placed.radius + full * full) / 12.0f;
        return glm::vec3(acrossAxis, aboutAxis, acrossAxis);
    }
    const glm::vec3 full = placed.localHalfExtent * 2.0f;
    return glm::vec3(mass * (full.y * full.y + full.z * full.z) / 12.0f, mass * (full.x * full.x + full.z * full.z) / 12.0f, mass * (full.x * full.x + full.y * full.y) / 12.0f);
}

MassProps Mass(const CompoundColliderComponent& compound, const glm::mat4& entityWorld, float mass) {
    MassProps out;
    out.centre = glm::vec3(entityWorld[3]);

    const std::size_t count = Count(compound);
    if (count == 0) return out;

    bool anySolid = false;
    for (std::size_t i = 0; i < count; ++i) anySolid = anySolid || !compound.parts[i].isTrigger;
    const auto weighs = [&](std::size_t i) { return !anySolid || !compound.parts[i].isTrigger; };

    float total = 0.0f;
    float volumes[kMaxParts];
    for (std::size_t i = 0; i < count; ++i) {
        volumes[i] = weighs(i) ? Volume(Place(compound.parts[i], entityWorld)) : 0.0f;
        total += volumes[i];
    }
    // Parts with no volume at all (every size 0) weigh the same, so that the centre is theirs.
    if (!(total > 0.0f)) {
        for (std::size_t i = 0; i < count; ++i) {
            volumes[i] = weighs(i) ? 1.0f : 0.0f;
            total += volumes[i];
        }
    }

    glm::vec3 weighted(0.0f);
    for (std::size_t i = 0; i < count; ++i) weighted += compound.parts[i].center * volumes[i];
    out.localCentre = weighted / total;
    out.centre = glm::vec3(entityWorld * glm::vec4(out.localCentre, 1.0f));

    if (!(mass > 0.0f)) return out;
    for (std::size_t i = 0; i < count; ++i) {
        if (!(volumes[i] > 0.0f)) continue;
        const Placed placed = Place(compound.parts[i], entityWorld);
        const float share = mass * volumes[i] / total;
        const glm::vec3 diagonal = LocalInertia(placed, share);
        // R diag R^T, then m (|d|^2 E - d d^T) for the offset from the common centre (the parallel-axis theorem).
        glm::mat3 inertia(0.0f);
        for (int axis = 0; axis < 3; ++axis) inertia += glm::outerProduct(placed.axes[axis] * diagonal[axis], placed.axes[axis]);
        const glm::vec3 offset = placed.centre - out.centre;
        inertia += share * (glm::dot(offset, offset) * glm::mat3(1.0f) - glm::outerProduct(offset, offset));
        out.inertia += inertia;
    }
    return out;
}

} // namespace Supersonic::CompoundCollider
