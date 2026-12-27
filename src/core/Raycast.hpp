#pragma once

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"

namespace Supersonic {

struct Ray {
    glm::vec3 origin{0.0f};
    glm::vec3 direction{0.0f, 0.0f, -1.0f};
};

// What PickEntity looks at beyond the drawable entities (card S22b).
//
// A struct of its own at NAMESPACE scope, before the class, and not nested in it: `const PickOptions& options = PickOptions{}` as a
// default argument of a member function of the class the struct is nested in fails on GCC and Clang ("default member initializer
// required before the end of its enclosing class") though MSVC accepts it, and the documented floor is GCC and Clang.
struct PickOptions {
    // Also test entities that have a collider and NO RenderableComponent (an invisible trigger volume): a ray against the oriented
    // box, the sphere or the capsule the solver collides as (each part of a compound). Off by default, so selection by click is what it always was; the editor
    // turns it on while it shows colliders (Debug Draw > Colliders), so that a volume is selectable exactly when it is visible.
    bool includeColliderOnly{false};

    // With the above, only the collider-only entities that are this one or under it in the hierarchy; null, all of them. The editor's
    // "selected only" debug view shows one selection's colliders, and a volume it does not show is not picked.
    entt::entity colliderOnlyWithin{entt::null};
};

class Raycast {
public:
    // mousePos is relative to the viewport's top-left corner, in pixels.
    static Ray ScreenPointToRay(const glm::vec2& mousePos,
                                const glm::vec2& viewportSize,
                                const CameraComponent& camera);

    // The nearest entity under the ray, or entt::null. An entity with a RenderableComponent is tested against its mesh bounds, in its
    // local space, and where it has a collider the collider's own local bounds stand in for them (Box, then Capsule, then Sphere,
    // then a compound's parts, the solver's order): the collider's size AND its centre offset, which the bounds of a collider tested at the origin ignored.
    // An entity that is not visible or is switched off (core/Activation.hpp) is never picked. With options.includeColliderOnly the
    // entities that have a collider and no RenderableComponent compete too, by the distance to where the ray meets the shape.
    static entt::entity PickEntity(entt::registry& registry, const Ray& ray, const PickOptions& options = PickOptions{});

    // The ray against a sphere and against a capsule (the segment `a` to `b` swept by `radius`): the parameters at which the ray enters
    // and leaves, along the ray's own direction (which need not be unit length: the parameters scale with it). True when the line meets
    // the shape in front of or around the origin (tFar >= 0), as IntersectRayAABB. An origin inside the shape has a negative tNear.
    // The two exact shapes the collider-only pass tests, which the solver collides as and the editor outlines.
    static bool IntersectRaySphere(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& centre, float radius,
                                   float& outTNear, float& outTFar);
    static bool IntersectRayCapsule(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& a, const glm::vec3& b,
                                    float radius, float& outTNear, float& outTFar);

    // Slab test against an axis-aligned box. outTNear is the entry parameter
    // along the ray. Exposed for testing because the depth sort depends on it
    // being the true entry distance, not merely "some value inside the box".
    static bool IntersectRayAABB(const glm::vec3& origin,
                                 const glm::vec3& direction,
                                 const glm::vec3& boundsMin,
                                 const glm::vec3& boundsMax,
                                 float& outTNear,
                                 float& outTFar);
};

} // namespace Supersonic
