#include "editor/SplineEdit.hpp"

#include <algorithm>
#include <cmath>

#include "core/PathFollowerSystem.hpp"
#include "core/TransformSystem.hpp"
#include "editor/ColliderEdit.hpp"
#include "editor/PlacementMath.hpp"

namespace Supersonic::SplineEdit {

namespace {

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

const SplineComponent* splineOf(const entt::registry& registry, entt::entity entity) {
    return registry.valid(entity) ? registry.try_get<SplineComponent>(entity) : nullptr;
}

bool planeHit(const glm::vec3& origin, const glm::vec3& normal, const Ray& ray, glm::vec3& out) {
    const float along = glm::dot(ray.direction, normal);
    if (!(std::fabs(along) > 1e-6f)) return false;
    const float t = glm::dot(origin - ray.origin, normal) / along;
    if (!(t >= 0.0f) || !std::isfinite(t)) return false;
    out = ray.origin + ray.direction * t;
    return finite3(out);
}

// How many points of a CLOSED Bezier chain its segments use (three each; the last segment ends on the first point), 0 for any other chain.
size_t ringOf(const SplineComponent& spline) {
    return spline.type == SplineType::Bezier && spline.closed ? spline.points.size() / 3 * 3 : 0;
}

// The unit direction of the last stretch of a list of points, +X when there is none.
glm::vec3 lastDirection(const glm::vec3& from, const glm::vec3& to) {
    const glm::vec3 d = to - from;
    const float squared = glm::dot(d, d);
    if (!(squared > 0.0f) || !std::isfinite(squared)) return {1.0f, 0.0f, 0.0f};
    return d / std::sqrt(squared);
}

} // namespace

std::vector<Handle> HandlesFor(const entt::registry& registry, entt::entity entity) {
    std::vector<Handle> handles;
    const SplineComponent* spline = splineOf(registry, entity);
    if (spline == nullptr) return handles;

    const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, entity);
    const auto placed = [&](const glm::vec3& p) { return glm::vec3(world * glm::vec4(p, 1.0f)); };
    const std::vector<glm::vec3>& points = spline->points;
    handles.reserve(points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        Handle handle;
        handle.index = i;
        if (spline->type == SplineType::Hermite && (i % 2) == 1) {
            handle.role = Handle::Role::Tangent;
            handle.anchor = placed(points[i - 1]);
            handle.position = placed(points[i - 1] + points[i] / 3.0f);
        } else {
            handle.position = placed(points[i]);
            handle.anchor = handle.position;
            if (spline->type == SplineType::Bezier && (i % 3) != 0) {
                handle.role = Handle::Role::Control;
                // The first control of a segment belongs to the anchor before it, the second to the one after (the first point, after the last of a closed chain); a list that
                // stops short of that one shows the control on the anchor before.
                const size_t ring = ringOf(*spline);
                const size_t anchor = (i % 3) == 1 ? i - 1 : (ring != 0 && i == ring - 1 ? 0 : (i + 1 < points.size() ? i + 1 : i - 2));
                handle.anchor = placed(points[anchor]);
            }
        }
        if (finite3(handle.position) && finite3(handle.anchor)) handles.push_back(handle);
    }
    return handles;
}

int NearestHandle(const std::vector<Handle>& handles, const glm::mat4& viewProj, const glm::vec2& viewportPos, const glm::vec2& viewportSize,
                  const glm::vec2& mouse, float radiusPixels) {
    int best = -1;
    float bestDistance = radiusPixels * radiusPixels;
    for (size_t i = 0; i < handles.size(); ++i) {
        glm::vec2 screen(0.0f);
        if (!ColliderEdit::ProjectPoint(viewProj, viewportPos, viewportSize, handles[i].position, screen)) continue;
        const glm::vec2 offset = screen - mouse;
        const float distance = glm::dot(offset, offset);
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = static_cast<int>(i);
        }
    }
    return best;
}

DragState BeginDrag(const entt::registry& registry, entt::entity entity, const Handle& handle, const Ray& mouse, const glm::vec3& viewDirection) {
    DragState state;
    const SplineComponent* spline = splineOf(registry, entity);
    if (spline == nullptr || handle.index >= spline->points.size()) return state;

    const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, entity);
    const float determinant = glm::determinant(glm::mat3(world));
    if (!(std::fabs(determinant) > 1e-12f) || !std::isfinite(determinant)) return state;
    const float squared = glm::dot(viewDirection, viewDirection);
    if (!(squared > 0.0f) || !std::isfinite(squared)) return state;

    state.index = handle.index;
    state.role = handle.role;
    state.startLocal = spline->points[handle.index];
    state.startWorld = handle.position;
    state.planeNormal = viewDirection / std::sqrt(squared);
    state.toLocal = glm::inverse(world);
    if (spline->type == SplineType::Bezier && handle.role == Handle::Role::Point) {
        const size_t count = spline->points.size();
        const auto carry = [&](size_t other) {
            state.carried[state.carriedCount] = other;
            state.carriedStart[state.carriedCount] = spline->points[other];
            ++state.carriedCount;
        };
        // The one before: the control of the segment that ends here, or the last point of a closed chain for the first anchor.
        if (handle.index > 0) {
            carry(handle.index - 1);
        } else if (const size_t ring = ringOf(*spline); ring != 0) {
            carry(ring - 1);
        }
        if (handle.index + 1 < count) carry(handle.index + 1);
    }
    state.valid = planeHit(state.startWorld, state.planeNormal, mouse, state.startHit);
    return state;
}

bool ApplyDrag(entt::registry& registry, entt::entity entity, const DragState& state, const Ray& mouse, const glm::vec3& snap) {
    if (!state.valid || !registry.valid(entity)) return false;
    auto* spline = registry.try_get<SplineComponent>(entity);
    if (spline == nullptr || state.index >= spline->points.size()) return false;

    glm::vec3 hit(0.0f);
    if (!planeHit(state.startWorld, state.planeNormal, mouse, hit)) return false;
    const glm::vec3 delta = hit - state.startHit;
    if (delta == glm::vec3(0.0f)) return false;   // a click that did not move writes nothing

    glm::vec3 local;
    if (state.role == Handle::Role::Tangent) {
        local = state.startLocal + glm::mat3(state.toLocal) * delta * 3.0f;
    } else {
        local = glm::vec3(state.toLocal * glm::vec4(state.startWorld + delta, 1.0f));
    }
    if (snap.x > 0.0f || snap.y > 0.0f || snap.z > 0.0f) {
        local = Placement::SnapMovedAxes(state.startLocal, local, snap, glm::mat4(1.0f));
    }
    if (!finite3(local)) return false;
    spline->points[state.index] = local;
    for (size_t i = 0; i < state.carriedCount; ++i) {
        if (state.carried[i] < spline->points.size()) spline->points[state.carried[i]] = state.carriedStart[i] + (local - state.startLocal);
    }
    return true;
}

size_t PointsPerStep(SplineType type) {
    switch (type) {
    case SplineType::Bezier: return 3;
    case SplineType::Hermite: return 2;
    default: return 1;
    }
}

bool AddPoint(SplineComponent& spline) {
    std::vector<glm::vec3>& points = spline.points;
    if (points.size() + PointsPerStep(spline.type) + 2 > kMaxSplinePoints) return false;

    if (spline.type == SplineType::Hermite) {
        if ((points.size() % 2) == 1) points.push_back(glm::vec3(0.0f));
        if (points.empty()) {
            points.push_back(glm::vec3(0.0f));
            points.push_back(glm::vec3(1.0f, 0.0f, 0.0f));
            return true;
        }
        const glm::vec3 at = points[points.size() - 2];
        const glm::vec3 tangent = points.back();
        const glm::vec3 direction = lastDirection(glm::vec3(0.0f), tangent);
        points.push_back(at + direction);
        points.push_back(glm::dot(tangent, tangent) > 0.0f ? tangent : direction);
        return true;
    }

    if (points.empty()) {
        points.push_back(glm::vec3(0.0f));
        return true;
    }
    if (spline.type == SplineType::Bezier && spline.closed) {
        const size_t ring = ringOf(spline);
        if (ring == 0) {
            // Not a segment yet: the point is made a loop on itself, keeping what there is.
            while (points.size() < 3) points.push_back(points.back() + (points.size() == 1 ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f)));
            return true;
        }
        // One more anchor in the middle of the closing segment (de Casteljau at a half), so that the curve is the same curve.
        const glm::vec3 p0 = points[ring - 3], p1 = points[ring - 2], p2 = points[ring - 1], p3 = points[0];
        const glm::vec3 q0 = (p0 + p1) * 0.5f, q1 = (p1 + p2) * 0.5f, q2 = (p2 + p3) * 0.5f;
        const glm::vec3 r0 = (q0 + q1) * 0.5f, r1 = (q1 + q2) * 0.5f;
        points[ring - 2] = q0;
        points[ring - 1] = r0;
        points.insert(points.begin() + static_cast<std::ptrdiff_t>(ring), {(r0 + r1) * 0.5f, r1, q2});
        return true;
    }
    const glm::vec3 last = points.back();
    const glm::vec3 direction = points.size() >= 2 ? lastDirection(points[points.size() - 2], last) : glm::vec3(1.0f, 0.0f, 0.0f);
    if (spline.type == SplineType::Bezier) {
        // The list stops short of a whole segment when a file said so: the last point is repeated until it does not, so that nothing authored is dropped.
        while ((points.size() % 3) != 1) points.push_back(points.back());
        points.push_back(last + direction / 3.0f);
        points.push_back(last + direction * (2.0f / 3.0f));
        points.push_back(last + direction);
        return true;
    }
    points.push_back(last + direction);
    return true;
}

bool RemovePoint(SplineComponent& spline, size_t index) {
    std::vector<glm::vec3>& points = spline.points;
    if (index >= points.size()) return false;
    const auto erase = [&](size_t from, size_t to) {
        points.erase(points.begin() + static_cast<std::ptrdiff_t>(from), points.begin() + static_cast<std::ptrdiff_t>(std::min(to, points.size())));
        return true;
    };
    switch (spline.type) {
    case SplineType::Hermite:
        if (points.size() <= 2) return false;
        return erase(index - index % 2, index - index % 2 + 2);
    case SplineType::Bezier: {
        if (points.size() <= 1) return false;
        if (const size_t ring = ringOf(spline); ring != 0) {
            if (index >= ring) return erase(index, index + 1);   // beyond the last segment
            if (ring == 3) {
                points.resize(1);
                return true;
            }
            // An anchor takes the control on each side of it, so its two segments are one. Before the FIRST anchor is the last point of the ring, and what is left of the first segment's
            // second control goes to the end so that the list starts with an anchor.
            const size_t anchor = ((index + 1) / 3 * 3) % ring;
            if (anchor != 0) return erase(anchor - 1, anchor + 2);
            erase(ring - 1, ring);
            erase(0, 2);
            std::rotate(points.begin(), points.begin() + 1, points.begin() + static_cast<std::ptrdiff_t>(ring - 3));
            return true;
        }
        if (points.size() < 4) {
            points.resize(1);
            return true;
        }
        const size_t lastAnchor = (points.size() - 1) / 3 * 3;
        const size_t anchor = std::min((index + 1) / 3 * 3, lastAnchor);
        if (anchor == 0) return erase(0, 3);
        if (anchor == lastAnchor) return erase(anchor - 2, points.size());
        return erase(anchor - 1, anchor + 2);
    }
    default:
        if (points.size() <= 1) return false;
        return erase(index, index + 1);
    }
}

bool Outline(const entt::registry& registry, entt::entity entity, std::vector<Line>& curve, std::vector<Line>& controls) {
    const SplineComponent* spline = splineOf(registry, entity);
    if (spline == nullptr) return false;
    const SplinePath path = PathFollowerSystem::SplineInWorld(registry, entity);
    const std::vector<glm::vec3>& samples = path.Samples();
    for (size_t i = 1; i < samples.size(); ++i) curve.push_back({samples[i - 1], samples[i]});
    for (const Handle& handle : HandlesFor(registry, entity)) {
        if (handle.role != Handle::Role::Point) controls.push_back({handle.anchor, handle.position});
    }
    return true;
}

} // namespace Supersonic::SplineEdit
