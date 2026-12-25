#pragma once

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"

#include <cstddef>

// HP12: a CompoundColliderComponent's parts in the world, and the mass properties of the body they make. ONE place, read by the solver, the queries, the debug view, picking and
// navigation, so that what collides is what is shown and queried. Nothing here writes anything.

namespace Supersonic::CompoundCollider {

// The most parts of one compound that are used; the rest are ignored.
inline constexpr std::size_t kMaxParts = 32;

// Whether the entity collides as its compound: it has one and none of the colliders that take precedence (Box, Capsule, Sphere, Hull, Heightfield, Mesh, Tilemap).
bool Active(const entt::registry& registry, entt::entity entity);

// The number of parts that are used.
std::size_t Count(const CompoundColliderComponent& compound);

// One part in the world, under the entity's world matrix (parent * model). Axes and extents come from the columns of `world`, as the solver takes them for a single collider.
struct Placed {
    ColliderPart::Shape shape{ColliderPart::Shape::Box};
    glm::mat4 world{1.0f};            // entity world * translate(center) * rotate(rotation)
    glm::vec3 centre{0.0f};
    glm::mat3 axes{1.0f};             // unit world axes
    glm::vec3 localHalfExtent{0.5f};  // in those axes, scale included; a capsule's is (radius, half the total height, radius)
    glm::vec3 halfExtent{0.5f};       // the world AABB's
    float radius{0.0f};               // Sphere and Capsule
    float halfSegment{0.0f};          // Capsule
};
Placed Place(const ColliderPart& part, const glm::mat4& entityWorld);

// The box round the used parts in the entity's local space (unscaled, the part rotations included). False, and nothing written, when there is no part.
bool LocalBounds(const CompoundColliderComponent& compound, glm::vec3& outMin, glm::vec3& outMax);

// The volume the mass is split by (a capsule's is a cylinder of its total height, the shape its inertia is).
float Volume(const Placed& placed);

// The diagonal inertia of a solid of `mass` in the part's own axes: the same formulas as a single collider's.
glm::vec3 LocalInertia(const Placed& placed, float mass);

struct MassProps {
    glm::vec3 localCentre{0.0f};  // the centre of mass in the entity's local space (unscaled): centre == entityWorld * (localCentre, 1)
    glm::vec3 centre{0.0f};       // world
    glm::mat3 inertia{0.0f};      // world axes, about `centre`
};
// The body of the parts, `mass` split by volume over the solid parts (over all of them when every part is a trigger). A mass of 0 or less gives no inertia and the centre alone.
MassProps Mass(const CompoundColliderComponent& compound, const glm::mat4& entityWorld, float mass);

} // namespace Supersonic::CompoundCollider
