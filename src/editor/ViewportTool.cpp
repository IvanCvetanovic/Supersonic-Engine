#include "editor/ViewportTool.hpp"

#include "core/DebugDraw.hpp"

namespace Supersonic::ViewportToolRules {

ViewportTool AfterKeys(ViewportTool current, bool translate, bool rotate, bool scale, bool collider) {
    if (translate || rotate || scale) current = ViewportTool::Transform;
    if (collider) current = ViewportTool::Collider;
    return current;
}

bool ClickPicks(bool brushOwnsClick, bool toolOwnsPointer, bool imageClicked, ViewportTool tool, bool transformGizmoOver) {
    if (brushOwnsClick || toolOwnsPointer || !imageClicked) return false;
    return !(tool == ViewportTool::Transform && transformGizmoOver);
}

PickOptions PickOptionsFor(const entt::registry& registry) {
    PickOptions options;
    if (const auto* debugView = registry.ctx().find<DebugDrawSettings>()) options.includeColliderOnly = debugView->colliders;
    return options;
}

bool DrawsTransformGizmo(ViewportTool tool) { return tool == ViewportTool::Transform; }

} // namespace Supersonic::ViewportToolRules
