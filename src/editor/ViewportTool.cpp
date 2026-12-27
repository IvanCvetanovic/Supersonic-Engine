#include "editor/ViewportTool.hpp"

#include <imgui.h>

#include "ImGuizmo.h"
#include "core/DebugDraw.hpp"

namespace Supersonic::ViewportToolRules {

ViewportTool AfterKeys(ViewportTool current, bool translate, bool rotate, bool scale, bool collider, bool path) {
    if (translate || rotate || scale) current = ViewportTool::Transform;
    if (collider) current = ViewportTool::Collider;
    if (path) current = ViewportTool::Path;
    return current;
}

bool ClickPicks(bool brushOwnsClick, bool toolOwnsPointer, bool imageClicked, ViewportTool tool, bool transformGizmoOver) {
    if (brushOwnsClick || toolOwnsPointer || !imageClicked) return false;
    return !(tool == ViewportTool::Transform && transformGizmoOver);
}

PickOptions PickOptionsFor(const entt::registry& registry) {
    PickOptions options;
    if (const auto* debugView = registry.ctx().find<DebugDrawSettings>()) {
        options.includeColliderOnly = debugView->colliders;
        if (debugView->selectedOnly) {
            // Only the selection's volumes are on screen (DebugDrawSettings::Shows), so only those are pickable.
            options.includeColliderOnly = debugView->colliders && debugView->selected != entt::null && registry.valid(debugView->selected);
            options.colliderOnlyWithin = debugView->selected;
        }
    }
    return options;
}

bool DrawsTransformGizmo(ViewportTool tool) { return tool == ViewportTool::Transform; }

void ReleaseTransformGizmo() {
    // Enable(false) is ImGuizmo's one public way to end an interaction it is in the middle of (it clears "using" for the gizmo being edited, which
    // is every gizmo here: the editor never pushes an ImGuizmo id), and Enable(true) puts the switch back where it is when nobody has touched it.
    if (!ImGuizmo::IsUsingAny()) return;
    ImGuizmo::Enable(false);
    ImGuizmo::Enable(true);
}

} // namespace Supersonic::ViewportToolRules
