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

    // Inside: no farther from the segment than the radius. Closed, so a point on the surface
    // is inside, as it is for the box.
    {
        const float along = axisLengthSquared > 0.0f
                                ? std::min(std::max(glm::dot(origin - endA, axis) / axisLengthSquared, 0.0f), 1.0f)
                                : 0.0f;
        const glm::vec3 offset = origin - (endA + axis * along);
        if (glm::dot(offset, offset) <= radiusSquared) return insideHit(direction);
    }

    bool found = false;
    float best = maxDistance;
    glm::vec3 bestNormal(0.0f, 1.0f, 0.0f);

    // The near root of the ray against the sphere of the capsule's radius about `centre`. The
    // origin is outside the whole capsule here, so it is outside this sphere too, and the near
    // root is the entry or it is behind.
    const auto sphere = [&](const glm::vec3& centre) {
        const glm::vec3 offset = origin - centre;
        const float b = glm::dot(offset, direction);
        const float c = glm::dot(offset, offset) - radiusSquared;
        if (c > 0.0f && b > 0.0f) return;   // outside and moving away
        const float discriminant = b * b - c;
        if (discriminant < 0.0f) return;
        const float t = -b - std::sqrt(discriminant);
        if (t < 0.0f || t > best) return;
        if (found && t == best) return;      // the first of an exact tie keeps it
        const glm::vec3 surface = offset + direction * t;
        const float length = glm::length(surface);
        found = true;
        best = t;
        bestNormal = length > 0.0f ? surface / length : -direction;
    };
    sphere(endA);

    if (axisLengthSquared > 0.0f) {
        sphere(endB);

        // The straight section: the ray against the infinite cylinder about the axis, kept
        // only where the hit lies between the two ends.
        const float axisLength = std::sqrt(axisLengthSquared);
        const glm::vec3 unit = axis / axisLength;
        const glm::vec3 offset = origin - endA;
        const float offsetAlong = glm::dot(offset, unit);
        const float directionAlong = glm::dot(direction, unit);
        const glm::vec3 offsetAcross = offset - unit * offsetAlong;
        const glm::vec3 directionAcross = direction - unit * directionAlong;

        const float a = glm::dot(directionAcross, directionAcross);
        const float b = glm::dot(offsetAcross, directionAcross);
        const float c = glm::dot(offsetAcross, offsetAcross) - radiusSquared;
        // A ray along the axis never meets the side; the end spheres have it.
        if (a > 1e-12f) {
            const float discriminant = b * b - a * c;
            if (discriminant >= 0.0f) {
                const float root = std::sqrt(discriminant);
                // The near root, in the form that does not cancel when the ray nearly
                // follows the axis: (-b - root) / a for a ray moving away from the axis
                // (it is behind us then), c / (-b + root) for one moving toward it.
                const float t = b < 0.0f ? c / (-b + root) : (-b - root) / a;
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
