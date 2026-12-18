#pragma once

#include <entt/entt.hpp>
#include "imgui.h"

#include "core/Components.hpp"

namespace Supersonic {

// The 2D camera rig's overlay on the editor's viewport (S16): for the SELECTED entity when it is a camera with a
// CameraFollowComponent, the dead zone about the camera, the bounds, what the view covers now and the target (with its offset).
// Every rectangle comes from core/CameraRigOverlay.hpp (held by hand numbers in tests/test_camerarig.cpp); this file projects
// them through the viewport's camera and draws them into the window's draw list, the way ColliderGizmo does, and submits no
// ImGui item (the viewport image stays the last item of its window).
namespace CameraRigGizmo {

// Draws into the current window's draw list. `viewCamera` is the camera the viewport is looking through, `selected` the
// selection. Nothing is drawn for anything else, and nothing is written to the registry.
void Draw(entt::registry& registry, entt::entity selected, const CameraComponent& viewCamera, const ImVec2& viewportPos,
          const ImVec2& viewportSize);

} // namespace CameraRigGizmo

} // namespace Supersonic
