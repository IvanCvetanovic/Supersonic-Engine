#pragma once

#include <vector>

#include <entt/entt.hpp>
#include "imgui.h"

#include "core/Components.hpp"
#include "editor/SplineEdit.hpp"

namespace Supersonic {

// THE PATH TOOL'S IMGUI LAYER (card HU8): the selected entity's spline, its points and tangents, drawn into the viewport window's draw list and
// dragged with the mouse, as ColliderGizmo does for a collider. Thin on purpose: every number it draws and every value it writes comes from
// SplineEdit. A selected follower that walks a route or a spline of another entity has that path drawn, and no handles.
//
// A DRAG IS ONE UNDO STEP without any code here (the history is committed when the button comes up). PLAY MODE: the lines only.
class SplineGizmo {
public:
    static constexpr float kHandleHalfPixels = 5.0f;
    static constexpr float kHitRadiusPixels = 11.0f;

    // Draws the path of `selected` and, when `editing`, the handles of its own spline, and runs the mouse. `snap` is the lattice a dragged point is
    // rounded to (zero for none). Call it with the viewport window current, after the image and before the click is acted on.
    void Draw(entt::registry& registry, entt::entity selected, const CameraComponent& camera, const ImVec2& viewportPos, const ImVec2& viewportSize,
              bool editing, bool viewportHovered, const glm::vec3& snap);

    bool OwnsPointer() const { return m_dragging || m_hovered >= 0; }
    bool Dragging() const { return m_dragging; }
    int HoveredHandle() const { return m_hovered; }
    const std::vector<SplineEdit::Handle>& Handles() const { return m_handles; }
    void Cancel();

private:
    std::vector<SplineEdit::Handle> m_handles;
    int m_hovered{-1};
    bool m_dragging{false};
    SplineEdit::DragState m_drag;
    entt::entity m_dragEntity{entt::null};
};

} // namespace Supersonic
