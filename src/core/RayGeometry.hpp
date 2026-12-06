#pragma once

#include <glm/glm.hpp>

#include "core/CollisionHull.hpp"

namespace Supersonic {

// A ray against the shapes the solver collides, as pure geometry.
//
// Registry-free and Vulkan-free like CollisionSAT and CollisionHull beside it, and for the
// same reason: this is where a wrong sign is a bullet that goes through a wall, and the only
// practical way to be sure of it is to call it with numbers that can be checked by hand.
//
// WHAT THE QUERIES USED TO DO INSTEAD. PhysicsSystem::Raycast tested a rotated box as the
// world AABB that holds it, and a capsule and a hull as the box that holds THEM, so a ray
// could graze the shoulder of a capsule or the cut corner of a chamfered prism and be told it
// had hit. Every function here answers about the shape itself.
//
// THE CONVENTIONS, shared by all three and the same for every shape (the old tests disagreed:
// a sphere gave the far surface and a box gave a +X normal when the ray began inside):
//   * `direction` is UNIT length. The caller normalises it once; `t` is then a distance in
//     world units, whatever scale the shape carries.
//   * A hit at exactly `maxDistance` counts, as it always did.
//   * A shape is a SOLID and closed: an origin on its surface is inside it.
//   * An origin inside the solid answers t = 0, normal = -direction and startsInside = true,
//     for every shape. The registry layer can then skip such a hit (QueryFilter::hitFromInside).
//   * Any non-finite input (an origin, a direction, a centre, a radius, a maxDistance) is a
//     miss, so a caller needs no check of its own, and a collider that a script sent to NaN
//     cannot be hit by a ray that was fine. A shape so far off that the SQUARE of its distance
//     is not a float (about 1e19 units) is a miss too, and never a hit at a NaN distance, which
//     would be the nearest hit of every later collider.
//   * Only + - * / sqrt and fabs, and no libm transcendental, so the answer is the same bits
//     on every machine (the build turns floating-point contraction off).
namespace RayGeometry {

struct Hit {
    bool hit{false};

    // Distance along the ray, in world units: 0 for a ray that begins inside.
    float t{0.0f};

    // Outward, unit, at the entry point; -direction when the ray begins inside.
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    bool startsInside{false};
};

// An oriented box: `axes` has the box's unit, orthonormal world axes as columns and
// `halfExtent` is the half size ALONG them, scale included (CollisionSAT::Obb's convention).
// Slab test in the box's own frame, so a rotated box is the box and not its bounds.
Hit RayObb(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
           const glm::vec3& centre, const glm::mat3& axes, const glm::vec3& halfExtent);

// A capsule: every point within `radius` of the segment [endA, endB], which is a cylinder
// and two end spheres. A sphere is the same call with endA == endB.
Hit RayCapsule(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
               const glm::vec3& endA, const glm::vec3& endB, float radius);

// One convex piece of a hull, placed by a CollisionHull::Instance (the scale-carrying basis,
// its inverse transpose and where the hull's own origin sits). Cyrus-Beck over the piece's
// faces in the hull's own space, with the ray carried there by the inverse of the basis so
// that `t` is still a world distance; the normal comes back through normalBasis and is
// renormalised, which is what a squashed hull needs.
Hit RayConvexPiece(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                   const CollisionHull::Instance& piece);

} // namespace RayGeometry
} // namespace Supersonic
