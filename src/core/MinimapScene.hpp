#pragma once

// THE MINIMAP, READ FROM THE WORLD (HS13): the terrain baked at load, the unit dots from a spatial index, the fog of a team, the camera's outline on the ground, where
// the minimap is on the screen and what a click on it points at. The picture, the mapping and the composer are core/Minimap.hpp (pure).
//
// Everything here READS: nothing is added to the registry but the caches the readers make for themselves (the heightfield cache, as a query makes it), nothing is hashed
// and nothing the simulation reads is changed.

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Minimap.hpp"
#include "core/VisionPresentation.hpp"

namespace Supersonic {
struct CameraComponent;
class SpatialIndex;
}

namespace Supersonic {

namespace MinimapScene {

// The terrain under `area` as a picture of width x height pixels stretched over it, to be drawn as a layer: each pixel coloured (MinimapBuilder::ColourHeights) by the
// ground under its middle, in whole millimetres, the highest where terrains overlap. A terrain counts as ground as it does for the vision grid (core/TerrainGround.hpp:
// not a trigger, on `layerMask`, switched on, no box, capsule or sphere of its own, upright, parents composed). Once, at load: it walks every pixel of every terrain.
// False, and `out` empty, for an area that is not usable or not on XZ (a top-down 2D game has no heights) or a side of 0 or over MinimapMapping::kMaxSide.
bool BakeTerrain(entt::registry& registry, const MinimapArea& area, uint32_t width, uint32_t height, const MinimapTerrainStyle& style, MinimapImage& out,
                 uint32_t layerMask = 0xFFFFFFFFu);

// ---- Units ----

// What the game draws for a unit: its colour and its size.
struct MinimapMark {
    MinimapColour colour{255, 255, 255, 255};
    uint8_t radius{1};
};
using MinimapMarkOf = std::function<std::optional<MinimapMark>(const entt::registry&, entt::entity)>;

// Appends a dot for every entry of the index the game marks, at the place the index saw it. Left out: an entry whose entity has been destroyed or switched off since,
// and, with a `viewTeam` the vision grid has, a vision unit that team does not see and everything under one (as FogHider hides them); with no vision store, or a team it
// does not have (a spectator), nothing is hidden. What is appended is ordered larger first, then by stable id, so that the small dots are on top and the picture does
// not depend on how the index was filled.
void UnitDots(const SpatialIndex& index, const entt::registry& registry, const MinimapMarkOf& markOf, std::optional<uint32_t> viewTeam, std::vector<MinimapDot>& out);

// ---- Fog ----

// A team's fog (core/VisionPresentation.hpp's ComposeFog) as a layer and the area it covers, the vision grid's. False without a vision store or for a team it does not
// have.
bool FogLayer(const entt::registry& registry, uint32_t team, const FogColours& colours, bool smooth, MinimapImage& out, MinimapArea& area);

// ---- The camera ----

// Where the four corners of a camera's view of `viewSize` pixels meet the plane `planeHeight` off `area`'s plane (y on XZ, z on XY): top left, top right, bottom
// right, bottom left, the outline of what it looks at. A corner whose ray does not reach the plane within `maxDistance` (the sky, or too far) is put that far along its
// ray and then on the plane. On XZ the plane is met from above. False, and `out` empty, for a view with no size or a maxDistance that is not above zero and finite.
bool CameraOnGround(const CameraComponent& camera, const glm::vec2& viewSize, const MinimapArea& area, float planeHeight, float maxDistance,
                    std::vector<glm::vec3>& out);

// The same over the terrain (XZ): a corner's point is where its ray meets the terrain first (core/TerrainPick.hpp), else the plane as above.
bool CameraOnTerrain(entt::registry& registry, const CameraComponent& camera, const glm::vec2& viewSize, float planeHeight, float maxDistance,
                     std::vector<glm::vec3>& out);

// ---- The minimap on the screen ----

// Where UISystem draws `entity`'s image in a window showing the game in `gameRect` (the whole box: uvMin and uvMax are the picker's), mirrored right to left. Nothing
// for an entity with no image, a hidden HUD, an image that is invisible or switched off, and one that is in a stack or under a panel that clips (where it is then is
// UISystem's layout, which needs fonts).
std::optional<UIRect> ImageRect(const entt::registry& registry, entt::entity entity, const UIRect& gameRect);

// The point of the world a window position on the minimap means, with the terrain's height as y on XZ (the plane's where there is none): for the camera
// (StrategyCamera::Focus) or an order, which the game quantises. `shown`, `uvMin`, `uvMax` and `clamp` as in MinimapPicker::ScreenToWorld.
std::optional<glm::vec3> PickPoint(entt::registry& registry, const MinimapMapping& mapping, const UIRect& shown, const glm::vec2& uvMin, const glm::vec2& uvMax,
                                   const glm::vec2& pointer, bool clamp = false);

} // namespace MinimapScene

} // namespace Supersonic
