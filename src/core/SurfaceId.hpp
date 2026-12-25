#pragma once

// WHAT A SURFACE IS MADE OF (HP14). A number on a collider (PhysicsMaterialComponent::surface) that every query, cast, contact and projectile hit carries. The engine reads nothing into it:
// what a number means is the game's, usually through the SurfaceTable (core/SurfaceTable.hpp). 0 is "default", which is what a collider that says nothing is.

#include <cstdint>

namespace Supersonic {

using SurfaceId = uint16_t;

inline constexpr SurfaceId kDefaultSurface = 0;

} // namespace Supersonic
