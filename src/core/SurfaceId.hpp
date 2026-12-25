#pragma once

// WHAT A SURFACE IS MADE OF (HP14). A number on a collider (PhysicsMaterialComponent::surface), carried by a PhysicsSystem query's or cast's hit (RayHit, OverlapHit, ShapeCastHit), both contact
// lists, a ContactTracker::Event and a ProjectileHit. Where an answer does not say, ask PhysicsSystem::SurfaceOf about the entity: the overlaps that give entities alone, and
// SpatialIndex::RaycastAll, whose RayHit leaves it 0 (a SpatialIndex is not about colliders). The engine reads nothing into the number: what it means is the game's, usually through the
// SurfaceTable (core/SurfaceTable.hpp). 0 is "default", which is what a collider that says nothing is.

#include <cstdint>

namespace Supersonic {

using SurfaceId = uint16_t;

inline constexpr SurfaceId kDefaultSurface = 0;

} // namespace Supersonic
