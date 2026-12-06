#pragma once

#include <vector>

#include <entt/entt.hpp>
#include "imgui.h"

#include "core/Components.hpp"
#include "editor/ColliderEdit.hpp"

namespace Supersonic {

// THE COLLIDER TOOL'S IMGUI LAYER (card S22b): the selected entity's collider outline and its handles, drawn into the viewport window's
// draw list the way ImGuizmo draws its gizmo, and the mouse that drags them.
//
// Thin on purpose. Every number it draws and every value it writes comes from ColliderEdit (which tests/test_collideredit.cpp holds to
// the solver); this file only asks ColliderEdit where things are, draws them in the editor's colours, reads the mouse and the Ctrl key,
// and keeps the one drag in progress. It submits no ImGui item, so the viewport image stays the last item of its window and the click
// test the editor makes on it (IsItemClicked) is unaffected; the editor asks OwnsPointer() before it picks.
//
// A DRAG IS ONE UNDO STEP without any code here: ApplyDrag writes straight into the component every frame the button is down, and the
// editor's history (a text diff of the scene) is committed only once the left button is up (EditorLayer::handleUndoRedo).
//
// PLAY MODE: the outline only. A handle written during Play would be reverted by Stop, so none is offered.
//
// NOT REMEMBERED: whether the tool is on is the editor's (EditorLayer), and like the transform gizmo's operation it is not saved
// between sessions; there is no imgui.ini entry for it. The look (sizes, colours) is in code.
class ColliderGizmo {
public:
    // Half the side of a handle's square, and how far from a handle the pointer still counts as on it, in pixels at the default font
    // size (both scale with the font, which is how the editor scales for a high-DPI display).
    static constexpr float kHandleHalfPixels = 5.0f;
    static constexpr float kHitRadiusPixels = 11.0f;
    // Held Ctrl while dragging rounds the distance a handle moved to a multiple of this, in world units. Until the editor has a snap
    // setting of its own (card S23), which will feed ColliderEdit::ApplyDrag's `snap` instead.
    static constexpr float kCtrlSnap = 0.25f;

    // Draws the outline of `selected`'s collider (the one the solver uses, bright; the others it carries and the solver ignores, dim) and,
    // when `editing` (not in Play), the handles of an editable one, and runs the mouse: hover, press to begin a drag, hold to drag,
    // release to end. `viewportHovered` is whether the pointer is over the viewport image and not under a panel floating on it. Call it
    // with the viewport window current (its draw list is the one drawn into), after the image and before the click is acted on.
    // Nothing is drawn, and a drag in progress is cancelled, when nothing is selected or the selection has no collider.
    void Draw(entt::registry& registry, entt::entity selected, const CameraComponent& camera, const ImVec2& viewportPos,
              const ImVec2& viewportSize, bool editing, bool viewportHovered);

    // Whether the tool has the pointer: a handle is under it or being dragged. The editor does not pick a click the tool owns.
    bool OwnsPointer() const { return m_dragging || m_hovered >= 0; }
    bool Dragging() const { return m_dragging; }

    // The handle under the pointer (an index into Handles()), or -1; while dragging, the handle being dragged.
    int HoveredHandle() const { return m_hovered; }

    // The handles of the last Draw, as they were drawn.
    const std::vector<ColliderEdit::Handle>& Handles() const { return m_handles; }

    // Ends a drag in progress without applying anything more (the values already written stay: the editor's undo is the way back).
    void Cancel();

private:
    std::vector<ColliderEdit::Handle> m_handles;
    int m_hovered{-1};
    bool m_dragging{false};
    ColliderEdit::DragState m_drag;
    entt::entity m_dragEntity{entt::null};
};

} // namespace Supersonic
