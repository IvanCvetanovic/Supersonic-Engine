#pragma once

#include <entt/entt.hpp>

namespace Supersonic {

// The body of the inspector's "Camera Rig (3D)" section (HU18). InspectorPanel draws the collapsing header (with the remove button, as for every component) and
// calls this inside it; it submits the widgets for the entity's CameraRig3DComponent, the ones its mode uses, and edits it in place. A free function in a file of its
// own so that a headless ImGui frame can run it (tests/test_camerarig3d.cpp).
namespace CameraRig3DInspector {

// Whether a value was edited this frame. Writes nothing on a frame in which nothing is touched: not a normalised value, not a clamp.
bool Draw(entt::registry& registry, entt::entity entity);

} // namespace CameraRig3DInspector

} // namespace Supersonic
