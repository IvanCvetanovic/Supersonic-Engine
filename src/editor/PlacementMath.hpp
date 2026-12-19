#pragma once

// S23: the arithmetic of placing things in the editor's viewport, with no window, no ImGui and no registry.
//
// The viewport used to hand the gizmo to ImGuizmo and write back what it gave, move the camera with whatever GLFW said, draw a grid on
// y = 0 only and place an asset 6 units in front of the eye. Every one of those has a rule (round to a lattice, turn about a pivot, keep
// this point where it is on the screen, put the thing on the ground under the cursor) and a rule is decidable without a screen, which
// is where the sign mistakes and the off-by-a-step ones live. They are here so tests/test_camera.cpp can run them; the pieces that
// need a registry are in PlacementCommands.hpp, the camera's own in EditorCamera.hpp.
//
// The editor is not in the tick (SimulationDriver::Simulate's twenty steps): nothing in this file reaches a hash, a recording or a
// script, and nothing in it is used by a packaged game.

#include <cstdint>

#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "core/Raycast.hpp"

namespace Supersonic {

class WorldShapes;

namespace Placement {

// ---- Snapping ----------------------------------------------------------------------------------------------------------

// `value` rounded to the nearest multiple of `step`, halves away from zero (0.5 -> 1, -0.5 -> -1). A step that is not positive and
// finite, or a value that is not finite, comes back as it was: a lattice that cannot be built is no lattice, and snapping to nothing
// must never turn a position into NaN or an infinity (that includes a step so small that value / step overflows a float).
float SnapValue(float value, float step);

// Absolute snapping of a gizmo move. ImGuizmo's own translate snap is relative to where the drag began (an object at 0.37 with a step
// of 1 lands on 1.37, which is a lattice of its own and not the grid), so the gizmo is given none and the result is rounded here.
//
// `before` and `after` are the entity's world position before and after the gizmo's move; `frame` is the matrix whose axes the
// lattice lies along: the identity for World, the parent's world matrix for Local (so the numbers the inspector shows are the rounded
// ones). Only the axes the move changed are rounded: an axis moved by more than 1e-5 of a metre AND by more than eight spacings of the
// floats around the largest world coordinate involved (so the dead zone does not grow with the numbers, as a fraction of the value did).
// An axis the drag did not touch keeps the value it had, so grabbing one handle never moves the object on the others: bit for bit for the
// identity frame, and to the rounding of the world coordinates for any other (the position goes through the frame's inverse and back, so
// an axis of a turned parent is the number it was to a few spacings of the coordinates, and no more). A move that changed nothing returns
// `after` bit for bit (pressing a handle does not jump the object), and so does a frame that has no inverse.
glm::vec3 SnapMovedAxes(const glm::vec3& before, const glm::vec3& after, const glm::vec3& step, const glm::mat4& frame);

// What the toolbar holds. Off by default, so an editor that never asked for rounding does not start doing it. Not persisted.
struct SnapSettings {
    bool enabled{false};
    glm::vec3 step{1.0f};       // translate, per axis, in metres (one tilemap cell)
    float rotateDegrees{15.0f}; // rotate
    float scaleStep{0.1f};      // scale, as a FACTOR on the drag's start (ImGuizmo's scale is a factor)
};

// Whether snapping applies right now: Ctrl inverts the toolbar's state while it is held, as the collider tool's Ctrl already snaps.
bool SnapActive(const SnapSettings& settings, bool ctrlHeld);

enum class GizmoKind { Translate, Rotate, Scale };

// The value handed to ImGuizmo's snap array for an operation, 0 for "none". Translate is ALWAYS 0 (it is rounded absolutely by
// SnapMovedAxes); rotate is in degrees and scale a factor, both relative to the drag's start, which is ImGuizmo's. Inactive snapping
// and a value that is not positive and finite are 0.
float RelativeSnap(const SnapSettings& settings, bool active, GizmoKind kind);

// Whether the relative snap (rotate and scale) is handed to ImGuizmo on a frame. ImGuizmo snaps the CUMULATIVE value of a drag to
// multiples of the step, and on the click frame that value is the one the drag starts from: a scale factor of 1.0 snapped to a step that
// does not divide it (0.15, 0.3, 0.4) becomes 1.05 or 0.9, and an angle is rounded to the step, so a bare click, with no movement at
// all, resized or turned the entity. The gate is closed on the press frame and until the pointer has moved since it, then open until
// the drag ends. One per panel; it holds only the pointer's place at the press and whether it has moved.
class DragSnapGate {
public:
    // `wasUsing` is ImGuizmo::IsUsing() BEFORE this frame's Manipulate (false on the click frame, when the drag begins inside it);
    // the pointer is in the same units from frame to frame. True when the snap applies this frame.
    bool Frame(bool wasUsing, float pointerX, float pointerY);

private:
    bool m_moved{false};
    float m_pressX{0.0f};
    float m_pressY{0.0f};
};

// ---- The scene's keys ----------------------------------------------------------------------------------------------------

// Whether Home (frame all) and End (drop to the ground) act on the SCENE this frame. They are also ImGui's keyboard-navigation keys (the
// first and last item of a list, a tree or a panel; NavEnableKeyboard is on), so a person who presses Home in the hierarchy to reach its
// first row would also move the camera. The scene takes them when the viewport is what is being worked in: the pointer is over it or it
// has the focus (the values of the frame before, which is what the layer has when it reads the keys).
bool SceneKeysApply(bool viewportHovered, bool viewportFocused);

// ---- Pivot ---------------------------------------------------------------------------------------------------------------

enum class PivotMode { Origin, Center };

// Where the gizmo is drawn. Origin: the entity's own origin, the world matrix's last column. Center: the world image of the middle of
// its local bounds, which is where the thing LOOKS to be (a mesh whose pivot is at its feet turns about its middle). An entity with no
// bounds, bounds that are inverted or not finite, or a world matrix with no inverse falls back to the origin.
glm::vec3 PivotPoint(PivotMode mode, const glm::mat4& entityWorld, bool hasBounds, const glm::vec3& localBoundsMin,
                     const glm::vec3& localBoundsMax);

// The entity's new world matrix after the gizmo moved from `gizmoBefore` to `gizmoAfter`: gizmoAfter * inverse(gizmoBefore) * entityWorld.
// Whatever the operation was, a gizmo drawn at the pivot turned or scaled the whole entity ABOUT that pivot. When the gizmo was drawn
// on the entity's own matrix (the Origin pivot, `gizmoBefore == entityWorld`) the answer is `gizmoAfter` exactly, with no round trip
// through an inverse, so that pivot writes back what ImGuizmo gave bit for bit as it always did. A gizmo matrix with no inverse
// returns `entityWorld` (nothing moves), and so does a gizmo that came back as it went in (a click that has not dragged yet).
glm::mat4 ApplyGizmoDelta(const glm::mat4& entityWorld, const glm::mat4& gizmoBefore, const glm::mat4& gizmoAfter);

// ---- 2D ------------------------------------------------------------------------------------------------------------------

// A camera that looks straight along the Z axis through a box: the view a 2D scene is authored in (the camera is orthographic and its
// front is within 0.5 degree of +/-Z). A Top view is square to Y and is NOT this: its three axes all mean something.
bool IsPlaneView2D(const CameraComponent& camera);

// ImGuizmo's axis mask for a camera (true = the axis is hidden, SetAxisMask's argument). In a plane view the axis that points INTO the
// screen is masked: translate shows the two arrows and the plane square that lie in the view, rotate only the ring about the view axis,
// scale only the two axes in it. ImGuizmo indexes the mask by the GIZMO's own axes, which are the world's in World mode and the
// entity's in Local mode (and in scale, which is always Local), so `localAxes` and the gizmo's matrix say which is which: the axis
// whose direction is within half a degree of the view's, nothing when none is (an entity turned 45 degrees about X in a Front view has no
// axis to hide, and hiding the wrong one hides a handle that is on screen). With the default arguments (the world's axes) it is Z in
// the plane view of a 2D scene, which is the case a 2D author is in. Anywhere else nothing is masked. The mask is global ImGuizmo
// state, so it is set on EVERY call, not only when it changes.
glm::bvec3 GizmoAxisMask(const CameraComponent& camera, bool localAxes = false, const glm::mat4& gizmo = glm::mat4(1.0f));

// ---- The XY grid ---------------------------------------------------------------------------------------------------------

constexpr int kGridMaxLinesPerAxis = 64;
constexpr float kGridZOffset = 0.01f;

// Whether the grid is drawn: editing (not playing), not a packaged game, the View menu's switch on, and a plane view to draw it on.
bool GridVisible(bool editing, bool gameMode, bool toggle, const CameraComponent& camera);

// Lines on the lattice of `step` (per axis) across what a plane view sees, into the DEPTH-TESTED list of `shapes`; returns how many.
// At most `maxLinesPerAxis` cross the view on each axis: past that the step is doubled until they fit, so a view 5000 units wide with
// a step of 0.001 draws a grid and not four million lines. Every tenth line is heavier, the two axes (x = 0 and y = 0) are coloured
// (red for the X axis, green for the Y axis), and the lines lie at z = +kGridZOffset for a camera looking down -Z and -kGridZOffset
// for one looking down +Z: a hair toward the camera, so a tile written at z = 0 does not hide it. A step that is not positive and finite
// is 1. Nothing is emitted for a camera that is not a plane view or whose size is not a finite positive number, nor for one so far from the
// origin that a lattice index would be past 2^53 (a camera at 1e19: the index is a 64-bit integer made from a double, and out of range the
// conversion is undefined).
int EmitXYGrid(WorldShapes& shapes, const CameraComponent& camera, const glm::vec2& step,
               int maxLinesPerAxis = kGridMaxLinesPerAxis);

// ---- Where a drop lands --------------------------------------------------------------------------------------------------

// The parameter t >= 0 at which origin + t * direction meets the plane through `planePoint` with normal `planeNormal`. False for a ray
// parallel to the plane, one that meets it behind its origin, and anything not finite.
bool RayPlane(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& planePoint, const glm::vec3& planeNormal,
              float& outT);

// What a drop found under the cursor, from a query that is not this file's (a collider hit, a drawn entity's bounds).
struct DropSurface {
    bool hit{false};
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

enum class DropSource { Collider, Bounds, Plane, Ahead };

struct DropPoint {
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    DropSource source{DropSource::Ahead};
};

// The point a thing dropped under the cursor lands on. In a plane view ONLY the plane square to the view (z = 0) counts, whatever a
// collider's face or a sprite's bounds say: the author is in one plane (the point is the ray's own x and y on that plane, even when
// the plane is behind the eye). Otherwise, in order: the NEARER of the collider hit and the bounds hit along the ray (a plain mesh
// standing on a floor is hit before the floor; a tie goes to the collider), the ground y = 0 where the ray meets it ahead of the eye AND
// within the camera's far plane (a ray near the horizon does not land hundreds of kilometres away), in an orthographic Left or Right view
// (square to X, where the ground is edge-on) the plane x = 0 as a plane view's is z = 0, and `aheadDistance` units along the ray. A ray
// that is not finite lands that far in front of the camera.
DropPoint ChooseDropPoint(const CameraComponent& camera, const Ray& ray, const DropSurface& collider, const DropSurface& bounds,
                          float aheadDistance = 6.0f);

// A snapped drop: every axis rounded to `step` EXCEPT the one the surface's normal lies along (a thing dropped on the ground keeps
// the ground's height, a thing dropped against a wall keeps the wall's depth). A normal along no axis (all components under 0.9)
// rounds all three.
glm::vec3 SnapDrop(const glm::vec3& point, const glm::vec3& surfaceNormal, const glm::vec3& step);

// The unit axis vector of the face a ray enters an axis-aligned box through (the slab whose entry parameter is the largest). A ray that
// starts inside the box, or misses it, has no entry face and gets +Y.
glm::vec3 AabbEntryNormal(const glm::vec3& origin, const glm::vec3& direction, const glm::vec3& boundsMin, const glm::vec3& boundsMax);

} // namespace Placement
} // namespace Supersonic
