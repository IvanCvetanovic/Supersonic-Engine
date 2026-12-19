#include "editor/PlacementMath.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "core/WorldShapes.hpp"

namespace Supersonic {
namespace Placement {

namespace {

bool isFinite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool isFiniteMat4(const glm::mat4& m) {
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(m[column][row])) return false;
        }
    }
    return true;
}

// Whether a 3x3 can be inverted without handing back garbage: every column has a length, and the volume they span is not a sliver
// of the product of those lengths (a scale of 0 on one axis, two axes folded onto each other). Relative, so a thing scaled to a
// thousandth is as invertible as one scaled to a thousand.
bool isInvertible(const glm::mat3& m) {
    const float l0 = glm::length(m[0]);
    const float l1 = glm::length(m[1]);
    const float l2 = glm::length(m[2]);
    if (!std::isfinite(l0) || !std::isfinite(l1) || !std::isfinite(l2)) return false;
    if (!(l0 > 1e-12f) || !(l1 > 1e-12f) || !(l2 > 1e-12f)) return false;
    const float det = glm::determinant(m);
    return std::isfinite(det) && std::fabs(det) > 1e-6f * l0 * l1 * l2;
}

bool isInvertible(const glm::mat4& m) { return isFiniteMat4(m) && isInvertible(glm::mat3(m)); }

bool usableStep(float step) { return std::isfinite(step) && step > 0.0f; }

float maxAbs(const glm::vec3& v) { return std::max(std::fabs(v.x), std::max(std::fabs(v.y), std::fabs(v.z))); }

// How far apart two positions must be before a drag has moved an axis: eight spacings of the floats around the largest coordinate involved, but
// never under a hundred-thousandth of a metre. What a matrix round trip leaves on an axis nobody touched is a few spacings of the coordinates it
// went through, so the threshold grows with them: a fixed fraction of the LOCAL value (1e-5 of it) made a 8 cm pointer move at x = 10000 "no
// move", and the object was left off the lattice, while the same move at x = 0 snapped.
// Within half a degree of square to an axis: cos(0.5 degree).
constexpr float kPlaneViewCos = 0.99996192f;

constexpr float kMovedFloor = 1e-5f;
constexpr float kMovedSpacings = 8.0f;

// A line count on a lattice of `step` between `lo` and `hi` (both included). Doubles, so a view of 1e30 does not overflow an integer.
double latticeCount(double lo, double hi, double step) {
    const double count = std::floor(hi / step) - std::ceil(lo / step) + 1.0;
    return count < 0.0 ? 0.0 : count;
}

} // namespace

// ---- Snapping ----------------------------------------------------------------------------------------------------------

float SnapValue(float value, float step) {
    if (!std::isfinite(value) || !usableStep(step)) return value;
    // A step so small that value / step is not a float, or a product that is not one, is a lattice a float cannot hold: the value stays.
    const float quotient = value / step;
    if (!std::isfinite(quotient)) return value;
    // std::round is halves away from zero; the product is the lattice point.
    const float snapped = std::round(quotient) * step;
    return std::isfinite(snapped) ? snapped : value;
}

glm::vec3 SnapMovedAxes(const glm::vec3& before, const glm::vec3& after, const glm::vec3& step, const glm::mat4& frame) {
    if (!isFinite3(before) || !isFinite3(after)) return after;

    const bool identity = frame == glm::mat4(1.0f);
    if (!identity && !isInvertible(frame)) return after;
    const glm::mat4 toLocal = identity ? glm::mat4(1.0f) : glm::inverse(frame);

    const glm::vec3 from = identity ? before : glm::vec3(toLocal * glm::vec4(before, 1.0f));
    const glm::vec3 to = identity ? after : glm::vec3(toLocal * glm::vec4(after, 1.0f));

    // The noise floor is measured in WORLD coordinates (the frame's own translation is one of them: the inverse carries it), and handed to each
    // local axis through the length of that axis's row of the inverse, so a parent that is scaled gets its own units.
    const float magnitude = std::max(maxAbs(before), std::max(maxAbs(after), identity ? 0.0f : maxAbs(glm::vec3(frame[3]))));
    const float worldThreshold = std::max(kMovedFloor, kMovedSpacings * std::numeric_limits<float>::epsilon() * magnitude);
    const glm::mat3 toLocalLinear(toLocal);

    glm::vec3 snapped = to;
    bool moved = false;
    for (int axis = 0; axis < 3; ++axis) {
        const float rowScale = identity ? 1.0f : glm::length(glm::vec3(toLocalLinear[0][axis], toLocalLinear[1][axis], toLocalLinear[2][axis]));
        if (std::fabs(to[axis] - from[axis]) > worldThreshold * rowScale) {
            moved = true;
            snapped[axis] = SnapValue(to[axis], step[axis]);
        }
    }
    // Nothing moved: whatever the gizmo handed back, bit for bit. Pressing a handle must never jump the object onto the lattice.
    if (!moved) return after;
    return identity ? snapped : glm::vec3(frame * glm::vec4(snapped, 1.0f));
}

bool SnapActive(const SnapSettings& settings, bool ctrlHeld) {
    return settings.enabled != ctrlHeld;
}

float RelativeSnap(const SnapSettings& settings, bool active, GizmoKind kind) {
    if (!active) return 0.0f;
    switch (kind) {
        case GizmoKind::Translate: return 0.0f;
        case GizmoKind::Rotate: return usableStep(settings.rotateDegrees) ? settings.rotateDegrees : 0.0f;
        case GizmoKind::Scale: return usableStep(settings.scaleStep) ? settings.scaleStep : 0.0f;
    }
    return 0.0f;
}

bool DragSnapGate::Frame(bool wasUsing, float pointerX, float pointerY) {
    if (!wasUsing) {
        // Not in a drag (or the frame it begins in): remember where the pointer is, which is where it will be pressed.
        m_moved = false;
        m_pressX = pointerX;
        m_pressY = pointerY;
        return false;
    }
    // A pointer that is not a number has not moved anywhere, and does not close a gate that is already open.
    if (!m_moved && std::isfinite(pointerX) && std::isfinite(pointerY) && (pointerX != m_pressX || pointerY != m_pressY)) m_moved = true;
    return m_moved;
}

bool SceneKeysApply(bool viewportHovered, bool viewportFocused) { return viewportHovered || viewportFocused; }

// ---- Pivot -------------------------------------------------------------------------------------------------------------

glm::vec3 PivotPoint(PivotMode mode, const glm::mat4& entityWorld, bool hasBounds, const glm::vec3& localBoundsMin,
                     const glm::vec3& localBoundsMax) {
    const glm::vec3 origin(entityWorld[3]);
    if (mode == PivotMode::Origin || !hasBounds) return origin;
    if (!isFinite3(localBoundsMin) || !isFinite3(localBoundsMax)) return origin;
    if (localBoundsMin.x > localBoundsMax.x || localBoundsMin.y > localBoundsMax.y || localBoundsMin.z > localBoundsMax.z) return origin;
    // A world matrix with no inverse cannot carry a gizmo about its own pivot (ApplyGizmoDelta divides by it).
    if (!isInvertible(entityWorld)) return origin;

    const glm::vec3 centre = glm::vec3(entityWorld * glm::vec4((localBoundsMin + localBoundsMax) * 0.5f, 1.0f));
    return isFinite3(centre) ? centre : origin;
}

glm::mat4 ApplyGizmoDelta(const glm::mat4& entityWorld, const glm::mat4& gizmoBefore, const glm::mat4& gizmoAfter) {
    // A gizmo that did not move (the click frame of a drag, where ImGuizmo hands back what it was given) moved nothing: not through an
    // inverse, which would give the entity back to within an ulp or two and call that an edit.
    if (gizmoAfter == gizmoBefore) return entityWorld;
    // The gizmo was drawn on the entity itself: what ImGuizmo made IS the entity's matrix, exactly as before pivots existed.
    if (gizmoBefore == entityWorld) return gizmoAfter;
    if (!isInvertible(gizmoBefore)) return entityWorld;
    const glm::mat4 moved = gizmoAfter * glm::inverse(gizmoBefore) * entityWorld;
    return isFiniteMat4(moved) ? moved : entityWorld;
}

// ---- 2D ----------------------------------------------------------------------------------------------------------------

bool IsPlaneView2D(const CameraComponent& camera) {
    if (!camera.isOrthographic()) return false;
    if (!std::isfinite(camera.front.x) || !std::isfinite(camera.front.y) || !std::isfinite(camera.front.z)) return false;
    // Within half a degree of square: cos(0.5 degree).
    return std::fabs(camera.front.z) >= kPlaneViewCos;
}

glm::bvec3 GizmoAxisMask(const CameraComponent& camera, bool localAxes, const glm::mat4& gizmo) {
    glm::bvec3 mask(false);
    if (!IsPlaneView2D(camera)) return mask;
    for (int axis = 0; axis < 3; ++axis) {
        glm::vec3 direction(0.0f);
        direction[axis] = 1.0f;
        if (localAxes) {
            // The entity's own axis: the column, as a direction. A column that has none (zero, or not a number) is not along anything.
            const glm::vec3 column(gizmo[axis]);
            const float length = glm::length(column);
            if (!std::isfinite(length) || length < 1e-12f) continue;
            direction = column / length;
        }
        const float along = std::fabs(glm::dot(direction, camera.front));
        if (along >= kPlaneViewCos) mask[axis] = true;
    }
    return mask;
}

// ---- The XY grid -------------------------------------------------------------------------------------------------------

bool GridVisible(bool editing, bool gameMode, bool toggle, const CameraComponent& camera) {
    return editing && !gameMode && toggle && IsPlaneView2D(camera);
}

int EmitXYGrid(WorldShapes& shapes, const CameraComponent& camera, const glm::vec2& step, int maxLinesPerAxis) {
    if (!IsPlaneView2D(camera)) return 0;
    if (!isFinite3(camera.position) || !std::isfinite(camera.orthoHeight) || camera.orthoHeight <= 0.0f || !std::isfinite(camera.aspect) ||
        camera.aspect <= 0.0f) {
        return 0;
    }

    const double halfHeight = static_cast<double>(camera.orthoHeight) * 0.5;
    const double halfWidth = halfHeight * static_cast<double>(camera.aspect);
    const double loX = static_cast<double>(camera.position.x) - halfWidth;
    const double hiX = static_cast<double>(camera.position.x) + halfWidth;
    const double loY = static_cast<double>(camera.position.y) - halfHeight;
    const double hiY = static_cast<double>(camera.position.y) + halfHeight;

    const double cap = static_cast<double>(std::max(maxLinesPerAxis, 2));
    double stepX = usableStep(step.x) ? static_cast<double>(step.x) : 1.0;
    double stepY = usableStep(step.y) ? static_cast<double>(step.y) : 1.0;
    // Thinned by doubling, so the lines that stay are a coarser lattice of the same one, and a line never moves as the zoom changes.
    for (int doublings = 0; doublings < 256 && latticeCount(loX, hiX, stepX) > cap; ++doublings) stepX *= 2.0;
    for (int doublings = 0; doublings < 256 && latticeCount(loY, hiY, stepY) > cap; ++doublings) stepY *= 2.0;
    if (latticeCount(loX, hiX, stepX) > cap || latticeCount(loY, hiY, stepY) > cap) return 0;

    // The lattice indices below are 64-bit integers made from these doubles. Out of that integer's range (a camera at 1e19) the conversion is
    // undefined, and where the doubles themselves stop counting by one (past 2^53) a loop over the indices is a loop over nothing real. Such a
    // view is not one a grid can be drawn on: the count above compares a DIFFERENCE, which says nothing about how far from zero the lattice is.
    constexpr double kMaxLatticeIndex = 9.0e15; // under 2^53 = 9.007e15
    if (!(std::fabs(loX / stepX) <= kMaxLatticeIndex && std::fabs(hiX / stepX) <= kMaxLatticeIndex &&
          std::fabs(loY / stepY) <= kMaxLatticeIndex && std::fabs(hiY / stepY) <= kMaxLatticeIndex)) {
        return 0;
    }

    const long long firstX = static_cast<long long>(std::ceil(loX / stepX));
    const long long lastX = static_cast<long long>(std::floor(hiX / stepX));
    const long long firstY = static_cast<long long>(std::ceil(loY / stepY));
    const long long lastY = static_cast<long long>(std::floor(hiY / stepY));
    const long long lines = std::max(0LL, lastX - firstX + 1) + std::max(0LL, lastY - firstY + 1);
    if (lines == 0) return 0;
    // Whole or absent, like every shape of the buffer: a grid cut off part-way would read as a smaller one.
    if (!shapes.ReserveLines(static_cast<size_t>(lines))) return 0;

    // A hair toward the camera, so a tile written at z = 0 does not hide it.
    const float z = (camera.front.z < 0.0f ? 1.0f : -1.0f) * kGridZOffset;
    const glm::vec4 minor(0.5f, 0.5f, 0.5f, 0.22f);
    const glm::vec4 major(0.6f, 0.6f, 0.6f, 0.45f);
    const glm::vec4 xAxis(0.90f, 0.25f, 0.25f, 0.85f);
    const glm::vec4 yAxis(0.35f, 0.85f, 0.35f, 0.85f);

    const float fromX = static_cast<float>(loX);
    const float toX = static_cast<float>(hiX);
    const float fromY = static_cast<float>(loY);
    const float toY = static_cast<float>(hiY);

    int emitted = 0;
    for (long long index = firstX; index <= lastX; ++index) {
        const float x = static_cast<float>(static_cast<double>(index) * stepX);
        const glm::vec4& colour = index == 0 ? yAxis : (index % 10 == 0 ? major : minor);
        shapes.AddLine(glm::vec3(x, fromY, z), glm::vec3(x, toY, z), colour);
        ++emitted;
    }
    for (long long index = firstY; index <= lastY; ++index) {
        const float y = static_cast<float>(static_cast<double>(index) * stepY);
        const glm::vec4& colour = index == 0 ? xAxis : (index % 10 == 0 ? major : minor);
        shapes.AddLine(glm::vec3(fromX, y, z), glm::vec3(toX, y, z), colour);
        ++emitted;
    }
    return emitted;
}

// ---- Where a drop lands ------------------------------------------------------------------------------------------------

bool RayPlane(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& planePoint, const glm::vec3& planeNormal, float& outT) {
    if (!isFinite3(origin) || !isFinite3(direction) || !isFinite3(planePoint) || !isFinite3(planeNormal)) return false;
    const float denominator = glm::dot(planeNormal, direction);
    if (std::fabs(denominator) < 1e-12f) return false;
    const float t = glm::dot(planeNormal, planePoint - origin) / denominator;
    if (!(t >= 0.0f)) return false;
    outT = t;
    return true;
}

DropPoint ChooseDropPoint(const CameraComponent& camera, const Ray& ray, const DropSurface& collider, const DropSurface& bounds,
                          float aheadDistance) {
    DropPoint result;
    const float directionLength = glm::length(ray.direction);
    if (!isFinite3(ray.origin) || !isFinite3(ray.direction) || !(directionLength > 1e-6f)) {
        result.point = camera.position + camera.front * aheadDistance;
        result.source = DropSource::Ahead;
        return result;
    }
    const glm::vec3 direction = ray.direction / directionLength;

    if (IsPlaneView2D(camera)) {
        // The author is in one plane: z = 0, square to the view, whatever stands in front of it.
        const glm::vec3 normal(0.0f, 0.0f, camera.front.z < 0.0f ? 1.0f : -1.0f);
        float t = 0.0f;
        if (RayPlane(ray.origin, direction, glm::vec3(0.0f), normal, t)) {
            result.point = ray.origin + direction * t;
        } else {
            // The plane is behind the eye (the camera was flown past it): the ray's own x and y on the plane, which is what a click means.
            result.point = glm::vec3(ray.origin.x, ray.origin.y, 0.0f);
        }
        result.point.z = 0.0f;
        result.normal = normal;
        result.source = DropSource::Plane;
        return result;
    }

    const bool haveCollider = collider.hit && isFinite3(collider.point);
    const bool haveBounds = bounds.hit && isFinite3(bounds.point);
    const float colliderT = haveCollider ? glm::dot(collider.point - ray.origin, direction) : 0.0f;
    const float boundsT = haveBounds ? glm::dot(bounds.point - ray.origin, direction) : 0.0f;
    if (haveCollider && (!haveBounds || colliderT <= boundsT)) {
        result.point = collider.point;
        result.normal = collider.normal;
        result.source = DropSource::Collider;
        return result;
    }
    if (haveBounds) {
        result.point = bounds.point;
        result.normal = bounds.normal;
        result.source = DropSource::Bounds;
        return result;
    }

    // The ground, where the camera can see it: a ray near the horizon meets y = 0 hundreds of kilometres away, past the far plane, where an asset
    // cannot be seen and cannot be found again. (The editor camera's far plane grows with a framed scene, so the limit is this camera's.)
    const float farLimit = (std::isfinite(camera.farPlane) && camera.farPlane > 0.0f) ? camera.farPlane : 1000.0f;
    float t = 0.0f;
    if (RayPlane(ray.origin, direction, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), t) && t <= farLimit) {
        result.point = ray.origin + direction * t;
        result.point.y = 0.0f;
        result.source = DropSource::Plane;
        return result;
    }

    // The Left and Right views look along X with the ground edge-on: the plane square to the view (x = 0) is the one such an author means,
    // as z = 0 is a 2D author's. It is not asked for before the colliders and bounds above, because a 3D author in a side view drops on things.
    if (camera.isOrthographic() && std::isfinite(camera.front.x) && std::fabs(camera.front.x) >= kPlaneViewCos) {
        const glm::vec3 normal(camera.front.x < 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f);
        if (RayPlane(ray.origin, direction, glm::vec3(0.0f), normal, t)) {
            result.point = ray.origin + direction * t;
        } else {
            result.point = glm::vec3(0.0f, ray.origin.y, ray.origin.z);
        }
        result.point.x = 0.0f;
        result.normal = normal;
        result.source = DropSource::Plane;
        return result;
    }
    result.point = ray.origin + direction * aheadDistance;
    result.source = DropSource::Ahead;
    return result;
}

glm::vec3 SnapDrop(const glm::vec3& point, const glm::vec3& surfaceNormal, const glm::vec3& step) {
    glm::vec3 snapped = point;
    for (int axis = 0; axis < 3; ++axis) {
        // The axis the surface lies across keeps the surface's own height there.
        if (std::fabs(surfaceNormal[axis]) >= 0.9f) continue;
        snapped[axis] = SnapValue(point[axis], step[axis]);
    }
    return snapped;
}

glm::vec3 AabbEntryNormal(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& boundsMin, const glm::vec3& boundsMax) {
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    if (!isFinite3(origin) || !isFinite3(direction) || !isFinite3(boundsMin) || !isFinite3(boundsMax)) return up;

    float tNear = -std::numeric_limits<float>::infinity();
    float tFar = std::numeric_limits<float>::infinity();
    int entryAxis = -1;
    float entrySign = 1.0f;
    for (int axis = 0; axis < 3; ++axis) {
        if (std::fabs(direction[axis]) < 1e-12f) {
            // Parallel to this slab: a miss unless the origin is between its faces.
            if (origin[axis] < boundsMin[axis] || origin[axis] > boundsMax[axis]) return up;
            continue;
        }
        const float t1 = (boundsMin[axis] - origin[axis]) / direction[axis];
        const float t2 = (boundsMax[axis] - origin[axis]) / direction[axis];
        const float enter = std::min(t1, t2);
        const float leave = std::max(t1, t2);
        if (enter > tNear) {
            tNear = enter;
            entryAxis = axis;
            // Moving up an axis enters through the low face, whose normal points down it, and the other way round.
            entrySign = direction[axis] > 0.0f ? -1.0f : 1.0f;
        }
        tFar = std::min(tFar, leave);
    }
    if (entryAxis < 0 || tNear > tFar || tFar < 0.0f || tNear < 0.0f) return up;

    glm::vec3 normal(0.0f);
    normal[entryAxis] = entrySign;
    return normal;
}

} // namespace Placement
} // namespace Supersonic
