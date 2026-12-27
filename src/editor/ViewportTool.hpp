#pragma once

#include <entt/entt.hpp>

#include "core/Raycast.hpp"

namespace Supersonic {

// Which tool the editor's viewport has: the transform gizmo (ImGuizmo; W, E and R choose its operation), the collider tool (C, card S22b) or the
// path tool (P, card HU8). Separate modes, and not several sets of handles under one pointer, at the price of a key press.
enum class ViewportTool { Transform, Collider, Path };

// THE DECISIONS THE EDITOR MAKES ABOUT THE TOOL, as functions of their inputs. EditorLayer::BuildUI is ImGui and runs in no suite, and a wrong
// answer in these (a click on a handle that also picks, a key that does nothing, a volume that cannot be selected) is exactly what a person
// notices first and no test could see; so each is a function here and a case in tests/test_collideredit.cpp, and BuildUI only calls them.
namespace ViewportToolRules {

// The tool after this frame's key presses. W, E and R take the viewport back to the transform gizmo (they always chose its operation, and
// the operation is only meaningful there), C takes it to the collider tool and P to the path tool; with none pressed it stays, and the later
// of the list wins when several are pressed in one frame (the newer keys are read last).
ViewportTool AfterKeys(ViewportTool current, bool translate, bool rotate, bool scale, bool collider, bool path = false);

// Whether a left click on the viewport image is a PICK (it selects what is under the pointer, or nothing). Not when the tilemap brush has
// the click, not when the collider tool has the pointer (a click on a handle begins a drag), not when the transform gizmo is under the
// pointer (and `transformGizmoOver`, ImGuizmo's last answer, means nothing while it is not the tool: it keeps its answer when not called).
bool ClickPicks(bool brushOwnsClick, bool toolOwnsPointer, bool imageClicked, ViewportTool tool, bool transformGizmoOver);

// What a pick may look at beyond the drawable entities. An invisible trigger volume is selectable exactly when it is visible, which is while
// Debug Draw > Colliders is on (the DebugDrawSettings in the registry's context) and, with "Selected only" on too, while it is under the
// selection: an editor that selected what it did not show would select clutter, and one that could not select a volume it shows would leave
// it to the hierarchy.
PickOptions PickOptionsFor(const entt::registry& registry);

// Whether the transform gizmo is called this frame: only when it is the tool.
bool DrawsTransformGizmo(ViewportTool tool);

// Called on a frame the transform gizmo is NOT called (the collider tool is the tool): ends whatever ImGuizmo was in the middle of. ImGuizmo
// clears "in use" only in the handle code that Manipulate runs, so a key pressed with the left button down on the gizmo (C, taking the tool
// away) left it in use for good: the undo history waits for it ("mid-drag"), the game UI's pointer and the brush are refused by it, and every
// edit that followed was one step, until the transform gizmo was the tool again. The one function here that touches ImGuizmo, and no-op when
// nothing is in use.
void ReleaseTransformGizmo();

} // namespace ViewportToolRules

} // namespace Supersonic
