#pragma once

#include <entt/entt.hpp>

namespace Supersonic {

// The bodies of the two inspector sections of the 2D camera rig (S16): "Camera Follow" and "Parallax". InspectorPanel draws the
// collapsing header (with the remove button, as for every component) and calls one of these inside it; each submits its widgets
// for the entity's component and edits it in place. They are free functions in a file of their own so that a headless ImGui frame
// can run them (tests/test_camerarig.cpp) and so that the panel's own file only gains a call.
//
// Both return whether a value was edited this frame (the panel's history is committed by the editor when the mouse is released,
// not by this). Neither writes anything on a frame in which nothing is touched: not a normalised value, not a clamp.
namespace CameraRigInspector {

bool DrawFollow(entt::registry& registry, entt::entity entity);
bool DrawParallax(entt::registry& registry, entt::entity entity);

// The Add Component menu's "Camera Follow": a rig needs a camera to move, so an entity that has none is given an ORTHOGRAPHIC one (the
// rig is for 2D; it is the primary camera only if no other camera is) and an entity that has one keeps it exactly as it is. False,
// and nothing changed, for an entity that already has a rig or is not valid.
bool AddFollow(entt::registry& registry, entt::entity entity);

} // namespace CameraRigInspector

} // namespace Supersonic
