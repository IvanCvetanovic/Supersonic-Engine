#pragma once

#include <cstddef>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "core/Raycast.hpp"
#include "core/SplineComponents.hpp"

namespace Supersonic {

// THE EDITOR'S PATH TOOL, WITHOUT ANY UI (card HU8).
//
// The points of a spline dragged in the viewport: every point of a polyline and of a Catmull-Rom curve, the anchors and controls of a Bezier,
// the points and tangents of a Hermite. This file is the arithmetic (where the handles are, what a drag turns into, adding and removing points,
// the lines to draw); editor/SplineGizmo.cpp only draws them and reads the mouse, so all of it is held by tests/test_spline.cpp. A drag is
// stateless between calls (ApplyDrag is a function of the mouse ray and the DragState taken at the start), so the editor's history, which takes a
// text difference when the button comes up, sees one change.
namespace SplineEdit {

struct Handle {
    enum class Role : uint8_t {
        Point,     // a point the curve goes through, or a polyline's corner
        Control,   // a Bezier control point
        Tangent    // a Hermite tangent, drawn a third of its length from its point (the Bezier handle of the same curve)
    };
    Role role{Role::Point};
    size_t index{0};               // into SplineComponent::points
    glm::vec3 position{0.0f};      // in the world
    glm::vec3 anchor{0.0f};        // in the world: for a Control its anchor point, for a Tangent its point; equal to `position` for a Point
};

// The handles of the entity's spline, empty for an entity with none.
std::vector<Handle> HandlesFor(const entt::registry& registry, entt::entity entity);

// The nearest handle to `mouse` (screen pixels) within `radiusPixels`, or -1. A handle that does not project (behind the eye) is not a candidate.
int NearestHandle(const std::vector<Handle>& handles, const glm::mat4& viewProj, const glm::vec2& viewportPos, const glm::vec2& viewportSize,
                  const glm::vec2& mouse, float radiusPixels);

struct DragState {
    bool valid{false};
    size_t index{0};
    Handle::Role role{Handle::Role::Point};
    glm::vec3 startLocal{0.0f};     // the point as the component had it
    glm::vec3 startWorld{0.0f};     // the handle in the world
    glm::vec3 planeNormal{0.0f};    // the plane the drag moves in, through startWorld: it faces the camera
    glm::vec3 startHit{0.0f};
    glm::mat4 toLocal{1.0f};        // the inverse of the entity's world matrix at the start
    // A Bezier ANCHOR takes its controls with it, so the curve keeps its shape through it: up to two indices, moved by what the anchor moved.
    size_t carriedCount{0};
    size_t carried[2]{0, 0};
    glm::vec3 carriedStart[2]{glm::vec3(0.0f), glm::vec3(0.0f)};
};

// The state at the start of a drag of `handle`, seen along `viewDirection` (the camera's front). Not valid when the entity has no such point, the
// plane cannot be met or the entity's matrix has no inverse.
DragState BeginDrag(const entt::registry& registry, entt::entity entity, const Handle& handle, const Ray& mouse, const glm::vec3& viewDirection);

// Writes the point (and, for a Bezier anchor, its controls) for a mouse at `mouse`; true when it wrote. A drag that has not moved writes nothing (so a click changes no bit of the scene), and
// neither does a ray that misses the plane or an entity that lost the point. With `snap` non-zero (per axis) the axes of the LOCAL point that moved
// are rounded to that lattice, the numbers the inspector shows.
bool ApplyDrag(entt::registry& registry, entt::entity entity, const DragState& state, const Ray& mouse, const glm::vec3& snap = glm::vec3(0.0f));

// How many entries of `points` one press of Add or Remove takes: 1 for a polyline and a Catmull-Rom curve, 3 for a Bezier (one segment),
// 2 for a Hermite (a point and its tangent).
size_t PointsPerStep(SplineType type);

// Adds one step to the end, continuing the last stretch's direction (one unit along +X when there is none). False at the point cap.
bool AddPoint(SplineComponent& spline);

// Removes the step that holds `index` (for a Bezier, the anchor and the controls of the segment that ends at it); false when nothing is left
// to remove without leaving less than the first point.
bool RemovePoint(SplineComponent& spline, size_t index);

struct Line {
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
};

// The lines of the entity's spline in the world: the curve itself (`curve`), and the lines from each control or tangent to its point
// (`controls`). Both are appended. False for an entity with no spline.
bool Outline(const entt::registry& registry, entt::entity entity, std::vector<Line>& curve, std::vector<Line>& controls);

} // namespace SplineEdit

} // namespace Supersonic
