#pragma once

#include <cstdint>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/ColliderGeometry.hpp"
#include "core/Components.hpp"
#include "core/Raycast.hpp"

namespace Supersonic {

// THE EDITOR'S COLLIDER TOOL, WITHOUT ANY UI (card S22b).
//
// A box, a sphere or a capsule edited with handles in the viewport - a box's faces (and, in the 2D view, its corners), a sphere's
// radius, a capsule's radius and the two ends of its height - correctly under rotation, non-uniform scale and parenting, in
// perspective or orthographic. This file is everything about it that is ARITHMETIC: where the handles are, which are dropped, what
// a drag turns into, how a point is projected to the screen (and a segment clipped at the camera), what the outline of the shape
// is, what "Fit to mesh bounds" writes. None of it touches ImGui, so all of it is held by tests/test_collideredit.cpp; the part
// that does (editor/ColliderGizmo.cpp) only draws these and reads the mouse. A drag is stateless between calls - ApplyDrag is a
// function of the mouse ray and the DragState taken at the start - so sixty calls leave the component exactly where the last one
// does, and the editor's history (a text diff of the scene, taken when the button comes up) sees one change.
//
// WHERE THE SHAPE IS comes from core/ColliderGeometry.hpp, the rules the solver places a collider by; this follows them rather than
// the mesh, and tests/test_collideredit.cpp asks the solver itself (a probe 0.01 outside and 0.01 inside every point of the drawn
// outline, in a real physics step, with the shape solid and as a trigger).
namespace ColliderEdit {

// The editor's view of "which collider": the solver's precedence (ColliderGeometry::Kind). A Hull, a Heightfield or a Mesh is a kind the
// outline can show and nothing can edit (Editable is false): their shape is the asset's.
using Kind = ColliderGeometry::Kind;

// The smallest size, radius or height a drag writes.
constexpr float kMinSize = 0.01f;

// A handle whose direction is within 15 degrees of the line of sight is not offered: its motion is depth, which no mouse can drag.
constexpr float kViewAlignedCos = 0.96592583f;

// ProjectSegment clips at clip-space w of this much (a perspective view's w is the distance in front of the eye).
constexpr float kMinW = 1e-3f;

// A mouse ray whose angle to the handle's axis line is below about a degree and a half (1 - cos^2 under this) is called parallel.
constexpr float kParallelEpsilon = 7e-4f;

// The collider the solver uses for the entity (None when it has none). The same function the debug view and the solver's gather agree on.
Kind Effective(const entt::registry& registry, entt::entity entity);

// Box, Capsule and Sphere have handles; a Hull, a Heightfield and a Mesh are outline-only.
bool Editable(Kind kind);

// The colliders the entity carries that the solver does NOT use (it collides as the Effective one only), in the solver's order:
// for the inspector's note and for the dimmed outline.
std::vector<Kind> Shadowed(const entt::registry& registry, entt::entity entity);

// ---- Handles ----

struct Handle {
    enum class Role : uint8_t {
        Face,     // a box's face: `axis` (0..2) and `sign` (+1 the face on the positive side of that local axis)
        Corner,   // a box's corner in a 2D view: `axis`/`sign` and `axisB`/`signB`, the two axes the view shows
        Radius,   // a sphere's or a capsule's radius
        CapEnd    // a capsule's top (sign +1) or bottom (sign -1), on its local Y axis (axis 1)
    };
    Role role{Role::Face};
    int axis{0};
    int sign{1};
    int axisB{0};
    int signB{1};
    glm::vec3 position{0.0f};    // in the world
    glm::vec3 direction{0.0f};   // unit, in the world: the way a Face or CapEnd handle moves outward, and the way a Radius handle points from the centre; zero for a Corner
    glm::vec3 normal{0.0f};      // unit: for a Corner the normal of the section it is on (the box axis the view looks along), for a Radius the camera's front; the plane its drag happens in
};

bool SameHandle(const Handle& a, const Handle& b);

// The handles of the entity's effective collider, as seen by `camera`. Box: its faces and, with `twoD` (an orthographic view), the four
// corners of the section the view shows. Sphere: one radius handle on the side the camera's right points to. Capsule: the radius handle
// (on the lateral direction that is across both its axis and the view) and the two ends. Dropped: a handle whose direction is within
// kViewAlignedCos of the line of sight, one at or behind the near plane in perspective, and one whose axis has no length in the world.
// Empty for an entity with no editable collider or no world transform.
std::vector<Handle> HandlesFor(const entt::registry& registry, entt::entity entity, const CameraComponent& camera, bool twoD);

// ---- Dragging ----

// Everything a drag needs from its first frame, so that ApplyDrag is a function of the mouse alone.
struct DragState {
    bool valid{false};
    Handle handle;
    Kind kind{Kind::None};

    // The component's values at the start.
    glm::vec3 startSize{0.0f};    // Box
    glm::vec3 startCenter{0.0f};   // Box, Capsule
    float startHeight{0.0f};      // Capsule: the TOTAL height as the solver sees it, never below the two caps' (2 x the radius, in local units)
    float startRadius{0.0f};      // Sphere, Capsule: the component's own radius (the move is added to it, so that no move writes it back to the bit)
    float authoredHeight{0.0f};   // Capsule: the component's own height, which is not `startHeight` for a capsule that is a ball

    // The world description at the start.
    glm::vec3 centre{0.0f};
    glm::vec3 axes[3]{glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)};
    glm::vec3 scale{1.0f};
    float radiusWorld{0.0f};

    // The drag's geometry: a Face or CapEnd moves along a line through the handle (`lineOrigin`, `lineDir`, and `startParam` where the
    // mouse's nearest point on it was at the start); a Corner moves in the plane of the section it is on and a Radius in the plane across
    // the view (`lineOrigin` is the point the plane passes through, `planeNormal` its normal, `startPoint` where the mouse met it).
    glm::vec3 lineOrigin{0.0f};
    glm::vec3 lineDir{0.0f};
    float startParam{0.0f};
    glm::vec3 planeNormal{0.0f};
    glm::vec3 startPoint{0.0f};
    // A capsule's radius handle: the unit direction across the capsule, in the plane, that the radius is measured along (zero for a sphere,
    // whose radius is the distance from its centre). Measured along it and not as the distance from the axis, because in a view that is
    // tilted toward the capsule's axis the distance from the axis grows with a movement along the axis's picture too.
    glm::vec3 radialDir{0.0f};
};

// Takes the state at the start of a drag. `valid` is false when `handle` is not one this entity's collider has, or the mouse ray cannot
// meet the handle's line or plane. The geometry is taken from the collider as it is now and the handle's own role, axis and sign (a Radius
// handle's plane from its `position` and `normal`), not from where a possibly stale handle says a face is.
DragState BeginDrag(const entt::registry& registry, entt::entity entity, const Handle& handle, const Ray& mouse);

// Writes the component for a mouse at `mouse`; true when it wrote. Never writes when the ray is parallel to the handle's line (no NaN,
// nothing), when the state is not valid or when the entity has lost the collider. `snap` (0 = off) rounds the distance the handle has
// moved, in world units, to a multiple of it (the Ctrl-held 0.25 of the editor, until the editor has a snap setting of its own).
//
//   Face    ONE face moves, the opposite face stays where it is in the world: size += delta / axisScale, center += delta / (2 axisScale)
//           along that local axis (axisScale is the world matrix's column length, the number the solver multiplies by).
//   Corner  two Face drags, one per axis, by the two components of the move.
//   Sphere radius   the distance from the centre / the LARGEST column length (the solver's rule), the move taken from where the grab began.
//   Capsule radius  the distance from the capsule's axis across the view (along the handle's direction) / the larger of the X and Z column lengths.
//   CapEnd  height (TOTAL, caps included) += delta / (Y column length), center.y += delta / (2 Y column length): the other end stays.
//           The height is held at the two caps' (2 x the radius in the world, which is all the solver sees below it), so a drag inward stops at the
//           ball and the other end is where it was the whole way.
// Everything is clamped to kMinSize, and a clamped drag moves the centre by what the size actually did, so the opposite face stays put.
// A number that began under kMinSize (a hand-authored 0.005, or a zero) is held at where it began and not pulled up to it.
//
// A drag with the mouse where the drag began (a click that did not move) writes every number as it was, to the bit: the radius is the radius
// the component had plus the move, the height of a capsule that is a ball is the height it was authored with, and the clamp never moves what
// the drag found. The editor's history compares the whole scene as text, and a click that changed one bit would be a step of its own.
bool ApplyDrag(entt::registry& registry, entt::entity entity, const DragState& state, const Ray& mouse, float snap = 0.0f);

// The index of the handle nearest to `mouse` (screen pixels, in the same space as `viewportPos`) within `radiusPixels`, or -1. A handle
// that does not project (behind the eye) is not a candidate.
int NearestHandle(const std::vector<Handle>& handles, const glm::mat4& viewProj, const glm::vec2& viewportPos,
                  const glm::vec2& viewportSize, const glm::vec2& mouse, float radiusPixels);

// ---- Projection (the convention of Raycast::ScreenPointToRay) ----

// A world point to a screen position inside the viewport rectangle (`viewportPos` the rectangle's top-left, in the pixels the mouse is
// in). Vulkan's clip space has +Y down and the projection matrices already carry that, so NDC y is a straight remap of the pixel, as it
// is in Raycast::ScreenPointToRay; ProjectPoint followed by ScreenPointToRay returns the ray the point is on. False, and `out` untouched,
// when the point's clip-space w is not safely positive (at or behind the eye in perspective). An orthographic projection has w = 1.
bool ProjectPoint(const glm::mat4& viewProj, const glm::vec2& viewportPos, const glm::vec2& viewportSize, const glm::vec3& point,
                  glm::vec2& out);

// A world segment to screen, CLIPPED at w >= minW in homogeneous coordinates before the divide: the part in front of the eye is kept
// and the part behind it is not drawn, where dividing a point behind the eye by its negative w would mirror it across the screen. False
// when nothing of the segment is in front. A large box, a trigger the camera is inside and a circle that passes behind the eye are
// all drawn as what is in front.
bool ProjectSegment(const glm::mat4& viewProj, const glm::vec2& viewportPos, const glm::vec2& viewportSize, const glm::vec3& a,
                    const glm::vec3& b, glm::vec2& outA, glm::vec2& outB, float minW = kMinW);

// A screen segment cut to the rectangle [min, max] (Liang-Barsky); false when none of it is inside. For the gizmo, which hands the draw
// list a segment that is clipped at the camera and may still run off the screen by a very long way.
bool ClipSegmentToRect(glm::vec2& a, glm::vec2& b, const glm::vec2& min, const glm::vec2& max);

// ---- The inspector's buttons ----

// "Fit to mesh bounds": the collider takes the bounds' centre as its `center` and their extent as its size (a box, per axis), its radius (a
// sphere: half the largest extent) or its radius and height (a capsule: half the larger of the X and Z extents, and the Y extent). Every
// number is clamped to kMinSize, because a Quad has no depth. `keepDepth` (the 2D view) leaves the Z extent and the centre's Z alone
// and does not count Z in a sphere's or a capsule's radius. The first form fits the effective collider, the second the one of `kind`.
// False when the entity has no such collider.
bool FitToBounds(entt::registry& registry, entt::entity entity, const glm::vec3& boundsMin, const glm::vec3& boundsMax, bool keepDepth);
bool FitToBounds(entt::registry& registry, entt::entity entity, Kind kind, const glm::vec3& boundsMin, const glm::vec3& boundsMax,
                 bool keepDepth);

// "Reset center": the collider's `center` back to the entity's origin. False when the entity has no such collider.
bool ResetCenter(entt::registry& registry, entt::entity entity, Kind kind);

// ---- The outline ----

struct Segment {
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
};

// The lines of a box (its twelve edges), a sphere (three great circles) or a capsule (the two end rings, four side lines and a pair of
// half circles on each cap), in the world, from the same description the handles are put on. `arcSegments` is the segments of a full
// circle. Appends to `out`.
void OutlineOf(const ColliderGeometry::World& shape, std::vector<Segment>& out, int arcSegments = 24);

// The lines of the entity's collider of `kind`: OutlineOf for the three editable kinds, and for a Hull or a Heightfield the debug view's
// own lines (core/DebugDraw.hpp) for it, a net for a field. False (nothing added) for None or a kind the entity does not carry. The
// registry is not const because a hull's and a terrain's geometry is read through the per-registry caches.
bool Outline(entt::registry& registry, entt::entity entity, Kind kind, std::vector<Segment>& out);

} // namespace ColliderEdit

} // namespace Supersonic
