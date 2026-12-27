#include "core/Activation.hpp"
#include "core/ColliderGeometry.hpp"
#include "core/CompoundCollider.hpp"
#include "core/Raycast.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>

namespace Supersonic {

Ray Raycast::ScreenPointToRay(
    const glm::vec2& mousePos,
    const glm::vec2& viewportSize,
    const CameraComponent& camera) {

    if (viewportSize.x <= 0.0f || viewportSize.y <= 0.0f) return Ray{};

    // Vulkan clip space has +Y pointing DOWN, and getProjectionMatrix already
    // negates the Y row for that. Screen mouse coordinates also grow downward,
    // so NDC Y is a straight remap.
    //
    // The old code used the OpenGL convention (1 - 2y/h) and then unprojected
    // through the already-Y-flipped matrix, double-negating Y and mirroring
    // every pick about the horizontal centreline.
    const float ndcX = (2.0f * mousePos.x) / viewportSize.x - 1.0f;
    const float ndcY = (2.0f * mousePos.y) / viewportSize.y - 1.0f;

    const glm::mat4 invProj = glm::inverse(camera.getProjectionMatrix());

    // ORTHOGRAPHIC first, because it is the case the rest of this function is
    // wrong for.
    //
    // Under perspective every ray leaves the same point and only the DIRECTION
    // varies with the pixel, which is why the code below unprojects a direction
    // and hangs it off camera.position. Under orthographic that is exactly
    // inverted: the direction is the same everywhere and the ORIGIN varies. Run
    // the perspective arithmetic on an orthographic camera and every pick
    // resolves as though it were taken from the centre of the screen - the
    // failure is invisible in the middle of the viewport and grows toward the
    // edges, which is the worst way for a bug like this to present.
    if (camera.isOrthographic()) {
        // The near-plane point this pixel looks through, in eye space. w is 1
        // for an orthographic projection, so no divide is needed - but doing it
        // costs nothing and survives someone changing the matrix.
        glm::vec4 nearEye = invProj * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
        if (std::fabs(nearEye.w) > 1e-8f) nearEye /= nearEye.w;

        const glm::mat4 invView = glm::inverse(camera.getViewMatrix());

        Ray ray;
        ray.origin = glm::vec3(invView * glm::vec4(glm::vec3(nearEye), 1.0f));
        // Eye space looks down -Z, and the view matrix is a rigid transform, so
        // its inverse takes that to the camera's world forward.
        ray.direction = glm::normalize(glm::vec3(invView * glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        return ray;
    }

    glm::vec4 eyeCoords = invProj * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
    if (std::fabs(eyeCoords.w) > 1e-8f) {
        eyeCoords /= eyeCoords.w;
    }
    // Direction only; drop the position and w.
    eyeCoords = glm::vec4(eyeCoords.x, eyeCoords.y, eyeCoords.z, 0.0f);

    const glm::mat4 invView = glm::inverse(camera.getViewMatrix());
    const glm::vec3 worldDir = glm::vec3(invView * eyeCoords);

    Ray ray;
    ray.origin = camera.position;
    const float len = glm::length(worldDir);
    ray.direction = len > 1e-8f ? worldDir / len : glm::vec3(0.0f, 0.0f, -1.0f);
    return ray;
}

bool Raycast::IntersectRayAABB(const glm::vec3& origin,
                               const glm::vec3& direction,
                               const glm::vec3& boundsMin,
                               const glm::vec3& boundsMax,
                               float& outTNear,
                               float& outTFar) {
    float tNear = -std::numeric_limits<float>::infinity();
    float tFar  =  std::numeric_limits<float>::infinity();

    for (int axis = 0; axis < 3; ++axis) {
        const float o = origin[axis];
        const float d = direction[axis];
        const float lo = boundsMin[axis];
        const float hi = boundsMax[axis];

        if (std::fabs(d) < 1e-8f) {
            // Ray is parallel to this slab: either it is inside it forever, or
            // it never enters. Substituting a tiny epsilon divisor instead
            // produced enormous finite t values that corrupted the comparison.
            if (o < lo || o > hi) return false;
            continue;
        }

        float t1 = (lo - o) / d;
        float t2 = (hi - o) / d;
        if (t1 > t2) std::swap(t1, t2);

        // Both clamps are required on every axis. Omitting the Z clamp left
        // tNear below the true entry point, so the depth sort was wrong on
        // every hit and boxes containing the ray origin in X and Y were
        // rejected outright.
        tNear = std::max(tNear, t1);
        tFar  = std::min(tFar, t2);

        if (tNear > tFar) return false;
    }

    if (tFar < 0.0f) return false; // box is entirely behind the ray

    outTNear = tNear;
    outTFar = tFar;
    return true;
}

bool Raycast::IntersectRaySphere(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& centre, float radius,
                                 float& outTNear, float& outTFar) {
    // |origin + t direction - centre|^2 = radius^2, a quadratic in t with the half-b form.
    const float a = glm::dot(direction, direction);
    if (!(a > 1e-16f)) return false;   // no direction (or not a number)
    const glm::vec3 toOrigin = origin - centre;
    const float halfB = glm::dot(toOrigin, direction);
    const float c = glm::dot(toOrigin, toOrigin) - radius * radius;
    const float discriminant = halfB * halfB - a * c;
    if (!(discriminant >= 0.0f)) return false;
    const float root = std::sqrt(discriminant);
    const float tNear = (-halfB - root) / a;
    const float tFar = (-halfB + root) / a;
    if (tFar < 0.0f) return false;   // the sphere is entirely behind the ray
    outTNear = tNear;
    outTFar = tFar;
    return true;
}

bool Raycast::IntersectRayCapsule(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& a, const glm::vec3& b,
                                  float radius, float& outTNear, float& outTFar) {
    const glm::vec3 segment = b - a;
    const float length = glm::length(segment);
    if (!(length > 1e-6f)) return IntersectRaySphere(origin, direction, a, radius, outTNear, outTFar);

    // A capsule is the union of a finite cylinder and two balls, and a convex solid meets a line in one interval, so the interval of
    // the whole is from the earliest entry of the three pieces to the latest exit: they overlap, and each lies inside the whole.
    bool any = false;
    float first = 0.0f;
    float last = 0.0f;
    const auto include = [&](float low, float high) {
        if (low > high) return;
        if (!any) {
            first = low;
            last = high;
            any = true;
        } else {
            first = std::min(first, low);
            last = std::max(last, high);
        }
    };

    float low = 0.0f;
    float high = 0.0f;
    if (IntersectRaySphere(origin, direction, a, radius, low, high)) include(low, high);
    if (IntersectRaySphere(origin, direction, b, radius, low, high)) include(low, high);

    // The cylinder between the end planes: split the ray into the part along the axis and the part across it.
    const glm::vec3 axis = segment / length;
    const glm::vec3 toOrigin = origin - a;
    const float directionAlong = glm::dot(direction, axis);
    const float originAlong = glm::dot(toOrigin, axis);
    const glm::vec3 directionAcross = direction - axis * directionAlong;
    const glm::vec3 originAcross = toOrigin - axis * originAlong;

    // The interval of t for which the point is between the two end planes.
    float slabLow = -std::numeric_limits<float>::infinity();
    float slabHigh = std::numeric_limits<float>::infinity();
    if (std::fabs(directionAlong) > 1e-12f) {
        slabLow = (0.0f - originAlong) / directionAlong;
        slabHigh = (length - originAlong) / directionAlong;
        if (slabLow > slabHigh) std::swap(slabLow, slabHigh);
    } else if (originAlong < 0.0f || originAlong > length) {
        slabLow = 1.0f;   // parallel to the end planes and outside them: no part of the ray is between
        slabHigh = 0.0f;
    }

    const float quadratic = glm::dot(directionAcross, directionAcross);
    const float halfB = glm::dot(originAcross, directionAcross);
    const float c = glm::dot(originAcross, originAcross) - radius * radius;
    if (quadratic > 1e-12f) {
        const float discriminant = halfB * halfB - quadratic * c;
        if (discriminant >= 0.0f) {
            const float root = std::sqrt(discriminant);
            include(std::max((-halfB - root) / quadratic, slabLow), std::min((-halfB + root) / quadratic, slabHigh));
        }
    }
    // A ray parallel to the axis has no side to enter or leave, and needs none: it goes in through one end ball and out through the other, which
    // the two balls above have already given, so the earliest entry and the latest exit are the whole interval.

    if (!any || last < 0.0f) return false;
    outTNear = first;
    outTFar = last;
    return true;
}

namespace {

// The ray against a local-space box under the entity's world matrix, the way a renderable is tested: in the entity's own space, so that
// rotation, non-uniform scale and parenting are exact and not an approximation by a world-space AABB. The ray's direction is not
// renormalised in local space, so the parameters stay measured along the original world-space ray and are comparable between entities
// of different scales. False for a matrix with no volume (zero scale).
bool hitLocalBox(const glm::mat4& model, const Ray& ray, const glm::vec3& boundsMin, const glm::vec3& boundsMax, float& tNear, float& tFar) {
    const float det = glm::determinant(model);
    if (std::fabs(det) < 1e-12f) return false;   // degenerate (zero scale)

    const glm::mat4 invModel = glm::inverse(model);
    const glm::vec3 localOrigin = glm::vec3(invModel * glm::vec4(ray.origin, 1.0f));
    const glm::vec3 localDir = glm::vec3(invModel * glm::vec4(ray.direction, 0.0f));
    return Raycast::IntersectRayAABB(localOrigin, localDir, boundsMin, boundsMax, tNear, tFar);
}

} // namespace

entt::entity Raycast::PickEntity(entt::registry& registry, const Ray& ray, const PickOptions& options) {
    entt::entity closestEntity = entt::null;
    float minDistance = std::numeric_limits<float>::max();

    // An inactive entity is not drawn, so it is not picked in the viewport; it stays selectable in the hierarchy.
    const bool anyInactive = Activation::Any(registry);

    // When the ray enters the shape ahead of the origin the entry is the distance; when the origin is inside it, the entry is
    // negative and the first surface ahead of the viewer is the exit.
    const auto consider = [&](entt::entity entity, float tNear, float tFar) {
        const float hitDistance = tNear >= 0.0f ? tNear : tFar;
        if (hitDistance >= 0.0f && hitDistance < minDistance) {
            minDistance = hitDistance;
            closestEntity = entity;
        }
    };

    auto view = registry.view<WorldTransformComponent, RenderableComponent>();
    for (auto entity : view) {
        const auto& renderable = view.get<RenderableComponent>(entity);

        if (!renderable.isVisible) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        // Test in the entity's local space so rotation and non-uniform scale
        // are handled exactly, instead of approximating with a world-space AABB
        // that ignores both.
        // World matrix, so picking follows parenting.
        const glm::mat4 model = view.get<WorldTransformComponent>(entity).matrix;

        glm::vec3 boundsMin = renderable.localBoundsMin;
        glm::vec3 boundsMax = renderable.localBoundsMax;

        // An explicit collider overrides the mesh bounds, the one the solver collides as (Box, then Capsule, then Sphere), at its
        // centre offset: the offset is in the entity's local space, so it moves the bounds there and the entity's matrix does the rest.
        // A capsule is tested by its local bounding box here, as a sphere is by its cube: the pick volume of a drawable, which stays
        // a little generous; the exact shapes are what a collider-only entity is tested against, below.
        if (const auto* box = registry.try_get<BoxColliderComponent>(entity)) {
            boundsMin = box->center - box->size * 0.5f;
            boundsMax = box->center + box->size * 0.5f;
        } else if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity)) {
            const glm::vec3 half(capsule->radius, std::max(capsule->height * 0.5f, capsule->radius), capsule->radius);
            boundsMin = capsule->center - half;
            boundsMax = capsule->center + half;
        } else if (const auto* sphere = registry.try_get<SphereColliderComponent>(entity)) {
            boundsMin = sphere->center - glm::vec3(sphere->radius);
            boundsMax = sphere->center + glm::vec3(sphere->radius);
        } else if (CompoundCollider::Active(registry, entity)) {
            CompoundCollider::LocalBounds(registry.get<CompoundColliderComponent>(entity), boundsMin, boundsMax);
        }

        float tNear = 0.0f;
        float tFar = 0.0f;
        if (!hitLocalBox(model, ray, boundsMin, boundsMax, tNear, tFar)) continue;
        consider(entity, tNear, tFar);
    }

    // The entities with a collider and nothing to draw (an invisible trigger volume): the shape the solver collides as, not the box
    // around it. Asked for by the editor while it shows colliders, so that a volume is selectable exactly when it is visible.
    if (options.includeColliderOnly) {
        auto volumes = registry.view<WorldTransformComponent>(entt::exclude<RenderableComponent>);
        for (auto entity : volumes) {
            const ColliderGeometry::Kind kind = ColliderGeometry::KindOf(registry, entity);
            const bool compound = kind == ColliderGeometry::Kind::Compound;
            if (kind != ColliderGeometry::Kind::Box && kind != ColliderGeometry::Kind::Capsule && kind != ColliderGeometry::Kind::Sphere && !compound) continue;
            if (anyInactive && !Activation::IsActive(registry, entity)) continue;
            if (options.colliderOnlyWithin != entt::null && !TransformSystem::IsDescendantOf(registry, entity, options.colliderOnlyWithin)) continue;

            const glm::mat4& model = volumes.get<WorldTransformComponent>(entity).matrix;
            if (compound) {
                // Each part by its own exact shape: the gap between two parts is not the entity.
                const auto& parts = registry.get<CompoundColliderComponent>(entity);
                for (std::size_t i = 0; i < CompoundCollider::Count(parts); ++i) {
                    const ColliderPart& part = parts.parts[i];
                    const CompoundCollider::Placed placed = CompoundCollider::Place(part, model);
                    float near = 0.0f;
                    float far = 0.0f;
                    bool hit = false;
                    if (part.shape == ColliderPart::Shape::Sphere) {
                        hit = IntersectRaySphere(ray.origin, ray.direction, placed.centre, placed.radius, near, far);
                    } else if (part.shape == ColliderPart::Shape::Capsule) {
                        const glm::vec3 along = placed.axes[1] * placed.halfSegment;
                        hit = IntersectRayCapsule(ray.origin, ray.direction, placed.centre - along, placed.centre + along, placed.radius, near, far);
                    } else {
                        hit = hitLocalBox(placed.world, ray, part.size * -0.5f, part.size * 0.5f, near, far);
                    }
                    if (hit) consider(entity, near, far);
                }
                continue;
            }
            float tNear = 0.0f;
            float tFar = 0.0f;
            if (kind == ColliderGeometry::Kind::Box) {
                const auto& box = registry.get<BoxColliderComponent>(entity);
                if (!hitLocalBox(model, ray, box.center - box.size * 0.5f, box.center + box.size * 0.5f, tNear, tFar)) continue;
            } else if (kind == ColliderGeometry::Kind::Sphere) {
                const ColliderGeometry::SpherePlacement placed = ColliderGeometry::PlaceSphere(model, registry.get<SphereColliderComponent>(entity));
                if (!IntersectRaySphere(ray.origin, ray.direction, placed.centre, placed.radius, tNear, tFar)) continue;
            } else {
                const ColliderGeometry::CapsulePlacement placed = ColliderGeometry::PlaceCapsule(model, registry.get<CapsuleColliderComponent>(entity));
                if (!IntersectRayCapsule(ray.origin, ray.direction, placed.a, placed.b, placed.radius, tNear, tFar)) continue;
            }
            consider(entity, tNear, tFar);
        }
    }

    return closestEntity;
}

} // namespace Supersonic
