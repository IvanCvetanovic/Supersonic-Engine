#include "core/RayGeometry.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {
namespace RayGeometry {

namespace {

// A ray this close to parallel with a slab or a face is treated as parallel to it: either
// outside the slab and a miss, or unconstrained by it. The number rayHitsAabb always used;
// dividing by anything smaller makes an infinity that poisons the compare.
constexpr float kParallel = 1e-8f;

bool finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finite(const glm::mat3& m) {
    return finite(m[0]) && finite(m[1]) && finite(m[2]);
}

// The result of a ray that begins inside the solid.
Hit insideHit(const glm::vec3& direction) {
    Hit hit;
    hit.hit = true;
    hit.t = 0.0f;
    hit.normal = -direction;
    hit.startsInside = true;
    return hit;
}

} // namespace

Hit RayObb(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
           const glm::vec3& centre, const glm::mat3& axes, const glm::vec3& halfExtent) {
    const Hit miss;
    if (!finite(origin) || !finite(direction) || !finite(centre) || !finite(axes) ||
        !finite(halfExtent) || !std::isfinite(maxDistance) || maxDistance < 0.0f) {
        return miss;
    }
    // A box with a negative extent is empty; it has no inside to begin in.
    if (halfExtent.x < 0.0f || halfExtent.y < 0.0f || halfExtent.z < 0.0f) return miss;

    // Into the box's own frame, where the problem is the slab test it always was. The axes
    // are orthonormal, so the direction stays unit and `t` stays a distance in the world.
    const glm::vec3 relative = origin - centre;
    const glm::vec3 localOrigin(glm::dot(relative, axes[0]), glm::dot(relative, axes[1]),
                                glm::dot(relative, axes[2]));
    const glm::vec3 localDirection(glm::dot(direction, axes[0]), glm::dot(direction, axes[1]),
                                   glm::dot(direction, axes[2]));

    float tEnter = 0.0f;
    float tExit = maxDistance;
    int entryAxis = -1;
    float entrySign = 1.0f;

    for (int axis = 0; axis < 3; ++axis) {
        // A ray parallel to a slab either misses entirely or is unconstrained by it.
        if (std::fabs(localDirection[axis]) < kParallel) {
            if (std::fabs(localOrigin[axis]) > halfExtent[axis]) return miss;
            continue;
        }

        const float inverse = 1.0f / localDirection[axis];
        float tNear = (-halfExtent[axis] - localOrigin[axis]) * inverse;
        float tFar = (halfExtent[axis] - localOrigin[axis]) * inverse;
        float sign = -1.0f;   // entering through the face on this axis' negative side
        if (tNear > tFar) { std::swap(tNear, tFar); sign = 1.0f; }

        if (tNear > tEnter) {
            tEnter = tNear;
            entryAxis = axis;
            entrySign = sign;
        }
        tExit = std::min(tExit, tFar);
        if (tEnter > tExit) return miss;
    }

    // No slab was entered after the start: the origin is inside (or on) the box.
    if (entryAxis < 0) return insideHit(direction);

    Hit hit;
    hit.hit = true;
    hit.t = tEnter;
    hit.normal = axes[entryAxis] * entrySign;
    return hit;
}

Hit RayCapsule(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
               const glm::vec3& endA, const glm::vec3& endB, float radius) {
    const Hit miss;
    if (!finite(origin) || !finite(direction) || !finite(endA) || !finite(endB) ||
        !std::isfinite(radius) || !std::isfinite(maxDistance) || maxDistance < 0.0f ||
        radius < 0.0f) {
        return miss;
    }

    const glm::vec3 axis = endB - endA;
    const float axisLengthSquared = glm::dot(axis, axis);
    const float radiusSquared = radius * radius;

    // "Inside" and the roots are decided by the SAME numbers. An earlier version asked the distance to the segment
    // whether the origin was inside and then solved three quadratics with arithmetic of their own, so an origin within a
    // rounding error of the surface could be inside to one and outside to the other, and the answer was a miss, or a hit
    // at a point inside the capsule (about one surface origin in twenty). Now `c`, the squared distance to a part's
    // axis or centre less the squared radius, is computed once per part, the origin is inside the capsule exactly when
    // it is not positive for a part it belongs to, and when every part says outside, each root below is taken from
    // that same `c` and cannot come out behind the origin.
    //
    // The two end spheres first (a sphere is a capsule whose ends meet, and is only these).
    const glm::vec3 offsetA = origin - endA;
    if (glm::dot(offsetA, offsetA) - radiusSquared <= 0.0f) return insideHit(direction);
    const bool segment = axisLengthSquared > 0.0f;
    const glm::vec3 offsetB = origin - endB;
    if (segment && glm::dot(offsetB, offsetB) - radiusSquared <= 0.0f) return insideHit(direction);

    // The straight section's own frame, which the inside test and the cylinder's roots share.
    float axisLength = 0.0f;
    glm::vec3 unit(0.0f);
    float offsetAlong = 0.0f;
    glm::vec3 offsetAcross(0.0f);
    float cylinderC = 0.0f;
    if (segment) {
        axisLength = std::sqrt(axisLengthSquared);
        unit = axis / axisLength;
        offsetAlong = glm::dot(offsetA, unit);
        offsetAcross = offsetA - unit * offsetAlong;
        cylinderC = glm::dot(offsetAcross, offsetAcross) - radiusSquared;
        if (cylinderC <= 0.0f && offsetAlong >= 0.0f && offsetAlong <= axisLength) return insideHit(direction);
    }

    bool found = false;
    float best = maxDistance;
    glm::vec3 bestNormal(0.0f, 1.0f, 0.0f);

    // The near root of the ray against the sphere of the capsule's radius about `centre`, whose offset from the origin is `offset`
    // (the origin is outside every part here, so the near root is the entry or it is behind). The discriminant is the radius less the
    // PERPENDICULAR distance of the ray's line from the centre, not b*b - c: at a range a thousand times the radius that difference of
    // two near-equal numbers is nothing a float can resolve, and a ray aimed well inside a small sphere from far away missed (18 in
    // 100 at 1000 units from a sphere of radius 0.1). Written so that a NaN, which compares false, is a miss.
    const auto sphere = [&](const glm::vec3& offset) {
        const float b = glm::dot(offset, direction);
        if (!(b < 0.0f)) return;   // moving away or across: the near root is behind or there is none
        const glm::vec3 perpendicular = offset - direction * b;
        const float discriminant = radiusSquared - glm::dot(perpendicular, perpendicular);
        if (!(discriminant >= 0.0f)) return;
        // Not behind the origin: it is outside, so mathematically the near root is not negative, and a rounding that says it is, is zero.
        const float t = std::max(-b - std::sqrt(discriminant), 0.0f);
        if (!(t <= best)) return;
        if (found && t == best) return;      // the first of an exact tie keeps it
        const glm::vec3 surface = offset + direction * t;
        const float length = glm::length(surface);
        found = true;
        best = t;
        bestNormal = length > 0.0f ? surface / length : -direction;
    };
    sphere(offsetA);

    if (segment) {
        sphere(offsetB);

        // The straight section: the ray against the infinite cylinder about the axis, kept only where the hit lies between the two ends.
        const float directionAlong = glm::dot(direction, unit);
        const glm::vec3 directionAcross = direction - unit * directionAlong;

        const float a = glm::dot(directionAcross, directionAcross);
        const float b = glm::dot(offsetAcross, directionAcross);
        // A ray along the axis never meets the side; the end spheres have it.
        if (a > 1e-12f) {
            // The perpendicular form again: the cylinder's discriminant is a times (the radius squared less the squared distance of the
            // line from the axis), and the line's nearest point to the axis is the foot of the projection of offsetAcross onto the
            // direction across it.
            const glm::vec3 perpendicular = offsetAcross - directionAcross * (b / a);
            const float discriminant = a * (radiusSquared - glm::dot(perpendicular, perpendicular));
            if (discriminant >= 0.0f) {
                const float root = std::sqrt(discriminant);
                // The near root, in the form that does not cancel when the ray nearly follows the axis: (-b - root) / a for a ray
                // moving away from the axis (it is behind us then), c / (-b + root) for one moving toward it.
                const float t = b < 0.0f ? cylinderC / (-b + root) : (-b - root) / a;
                if (t >= 0.0f && t <= best && !(found && t == best)) {
                    const float along = offsetAlong + t * directionAlong;
                    if (along >= 0.0f && along <= axisLength) {
                        const glm::vec3 across = offsetAcross + directionAcross * t;
                        const float length = glm::length(across);
                        found = true;
                        best = t;
                        bestNormal = length > 0.0f ? across / length : -direction;
                    }
                }
            }
        }
    }

    if (!found) return miss;
    Hit hit;
    hit.hit = true;
    hit.t = best;
    hit.normal = bestNormal;
    return hit;
}

Hit RayConvexPiece(const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                   const CollisionHull::Instance& piece) {
    const Hit miss;
    if (!piece.hull || !piece.hull->valid() || !finite(origin) || !finite(direction) ||
        !finite(piece.origin) || !finite(piece.basis) || !finite(piece.normalBasis) ||
        !std::isfinite(maxDistance) || maxDistance < 0.0f) {
        return miss;
    }

    // The ray in the hull's own space: the inverse of the basis, which is the transpose of
    // the matrix a plane normal goes by. The PARAMETER is unchanged by a linear map, so `t`
    // is still the world distance along the unit direction even though the carried direction
    // is not unit length.
    const glm::mat3 inverse = glm::transpose(piece.normalBasis);
    const glm::vec3 localOrigin = inverse * (origin - piece.origin);
    const glm::vec3 localDirection = inverse * direction;
    const float directionLength = glm::length(localDirection);
    if (!std::isfinite(directionLength) || directionLength <= 0.0f) return miss;

    float tEnter = 0.0f;
    float tExit = maxDistance;
    const ConvexHull::Face* entryFace = nullptr;

    for (const ConvexHull::Face& face : piece.hull->faces()) {
        const float toward = glm::dot(face.normal, localDirection);
        const float room = face.offset - glm::dot(face.normal, localOrigin);   // >= 0 behind the plane

        // Parallel to the face, to within the number the box uses (scaled by how long the
        // carried direction is, so a hull squashed to a tenth does not move the threshold).
        if (std::fabs(toward) < kParallel * directionLength) {
            if (room < 0.0f) return miss;
            continue;
        }

        const float t = room / toward;
        if (toward < 0.0f) {
            if (t > tEnter) {
                tEnter = t;
                entryFace = &face;
            }
        } else if (t < tExit) {
            tExit = t;
        }
        if (tEnter > tExit) return miss;
    }

    if (!entryFace) return insideHit(direction);

    glm::vec3 normal = piece.normalBasis * entryFace->normal;
    const float length = glm::length(normal);
    // Not `> 1e-12`: the normal that comes out of the inverse transpose is 1 / scale long, so a hull scaled up by 1e13 would have
    // no hit at all. All that is wanted here is something that can be divided by.
    if (!(length > 0.0f) || !std::isfinite(length)) return miss;

    Hit hit;
    hit.hit = true;
    hit.t = tEnter;
    hit.normal = normal / length;
    return hit;
}

} // namespace RayGeometry
} // namespace Supersonic
