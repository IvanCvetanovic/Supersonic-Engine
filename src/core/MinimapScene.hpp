#pragma once

// THE MINIMAP, READ FROM THE WORLD (HS13): the terrain baked at load, the unit dots from a spatial index, the fog of a team, the camera's outline on the ground, where
// the minimap is on the screen and what a click on it points at. The picture, the mapping and the composer are core/Minimap.hpp (pure).
//
// Everything here READS: nothing is added to the registry but the caches the readers make for themselves (the heightfield cache, as a query makes it), nothing is hashed
// and nothing the simulation reads is changed.

#include <cstdint>

#include <entt/entt.hpp>

#include "core/Minimap.hpp"

namespace Supersonic {

namespace MinimapScene {

// The terrain under `area` as a picture of width x height pixels stretched over it, to be drawn as a layer: each pixel coloured (MinimapBuilder::ColourHeights) by the
// ground under its middle, in whole millimetres, the highest where terrains overlap. A terrain counts as ground as it does for the vision grid (core/TerrainGround.hpp:
// not a trigger, on `layerMask`, switched on, no box, capsule or sphere of its own, upright, parents composed). Once, at load: it walks every pixel of every terrain.
// False, and `out` empty, for an area that is not usable or not on XZ (a top-down 2D game has no heights) or a side of 0 or over MinimapMapping::kMaxSide.
bool BakeTerrain(entt::registry& registry, const MinimapArea& area, uint32_t width, uint32_t height, const MinimapTerrainStyle& style, MinimapImage& out,
                 uint32_t layerMask = 0xFFFFFFFFu);

} // namespace MinimapScene

} // namespace Supersonic
