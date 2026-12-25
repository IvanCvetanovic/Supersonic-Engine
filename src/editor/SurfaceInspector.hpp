#pragma once

#include <entt/entt.hpp>

#include "core/Components.hpp"

namespace Supersonic {

// The inspector's part of the Physics Material section for HP14: which surface the collider is, and the table that says what each surface means (core/SurfaceTable.hpp). Free functions in a
// file of their own, as the camera rig's are, so that a headless ImGui frame can run them (tests/test_surfaces.cpp). Both edit in place and return whether something was changed this frame;
// neither writes anything, to the component or to a file, on a frame in which nothing is touched.
namespace SurfaceInspector {

// A combo of the table's entries (and the built-in "default"), and the number itself, for a surface the table does not name.
bool DrawChoice(entt::registry& registry, PhysicsMaterialComponent& material);

// The "Surface table" tree: the table's file, each entry's name, prefab, material, cue files and penetration, Add, Remove, Save and Reload. It edits the library's table in memory; Save writes it.
bool DrawTable(entt::registry& registry);

} // namespace SurfaceInspector

} // namespace Supersonic
