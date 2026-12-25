#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

#include "core/NavCostMap.hpp"

namespace Supersonic {

// UNITS OF DIFFERENT SIZES ON ONE MAP (HS4).
//
// A size class is a radius in cells: a unit of radius r needs 2r + 1 cells across. Such a unit is not searched for separately; it is
// given a map in which every cell it cannot stand on is a wall, and everything that reads a map (NavGrid, FlowFieldCache) then works
// for it unchanged:
//
//   auto to = cache.Request(clearance.Map(grid.CostMap(), radius), goals, tick, radius);   // the radius is the agent class
//
// The clearance is judged with the search's own integers, ten per straight step and fourteen per diagonal (a chamfer distance): a cell
// is open to radius r when it is open and farther than NavClearanceNeeded(r) from every wall, THE OUTSIDE OF THE MAP COUNTING AS
// WALL (as it does for the search, which does not step off it). At radius 1 that is exactly "no wall in the 3 by 3 around it"; at
// every radius a passage needs 2r + 1 open cells; a large unit's corners are round (within a few parts in a hundred).
//
// An open cell KEEPS ITS OWN COST: a big unit is slowed by the mud under its middle and not by the mud under its edge.
//
// A goal that is open on the map but too close to a wall for the class is a wall in the class's map, and a field ignores it
// (NavNearestFree on the class's map finds where to aim instead).

// The distance from each cell (row-major, y first) to the nearest wall in ten-and-fourteen steps, the outside of the map counted as
// wall: 0 at a wall, 10 beside one or on the map's edge, 14 diagonally from one. Two passes over the map.
std::vector<uint32_t> NavWallDistances(const NavCostMap& map);

// The distance a cell must EXCEED for a unit of `radius` to stand on it: 0 for radius 0 (a point needs only an open cell), else
// ten per cell of radius and the four a diagonal adds, so that radius 1 is the 3 by 3 block.
constexpr uint64_t NavClearanceNeeded(uint32_t radius) {
    return radius == 0 ? 0 : static_cast<uint64_t>(radius) * NavCostMap::kStraightStep +
                                 (NavCostMap::kDiagonalStep - NavCostMap::kStraightStep);
}

// ---- Placement queries (a build ghost, a formation slot, a spawn) ----------

// Whether every cell of `footprint` is inside the map and open. False for an empty footprint. Ask it of a class's map (or use
// NavClearance::CanPlace) to keep a margin of clear cells around what is placed.
bool NavCanPlace(const NavCostMap& map, const NavFootprint& footprint);

inline constexpr uint32_t kNavAllRings = 0xFFFFFFFFu;

// The open cell of `map` nearest to `from` in a FIXED SPIRAL: rings of growing Chebyshev distance (ring 0 is `from` itself), within a
// ring the cells nearest the middle of a side first (the smaller of |dx| and |dy|, so the four straight ones lead and the corners
// come last), then row by row and column by column. At ring 1 that is the engine's neighbour order: straight before diagonal.
//
// False (and `out` untouched) when `from` is outside the map or no open cell is within `maxRing` rings. "Free" is open, not reachable:
// a cell walled off from the rest is free, and a game that needs a reachable one asks a flow field.
//
// The walk costs no more than a few times the cells of the map, however long and thin it is. `looked`, when given, is set to how many
// cells it asked about (ones past the edge included), for a caller that watches its own budget.
bool NavNearestFree(const NavCostMap& map, const NavCell& from, NavCell& out, uint32_t maxRing = kNavAllRings,
                    uint64_t* looked = nullptr);

// The same walk, for the first open cell `accept` says yes to (asked of open cells only): one a caller can walk to from a place, say.
bool NavNearestFree(const NavCostMap& map, const NavCell& from, NavCell& out, uint32_t maxRing, uint64_t* looked,
                    const std::function<bool(const NavCell&)>& accept);

// The class maps of one base map, each made when it is first asked for and kept until the base's content changes. A value the game
// owns beside its map. Derived data, a function of the base map and the radius: nothing to hash or save (a FlowFieldCache hashes the
// content of what it builds on).
//
// A change to the base costs one transform (every class shares it) and one pass per class asked for again, both walks of the whole
// map: not incremental, and not inside a field budget.
class NavClearance {
public:
    // `base` as a unit of `radius` cells sees it. Radius 0 IS `base`. The reference stays valid until this is asked again for the
    // same radius after the base changed, or Clear.
    const NavCostMap& Map(const NavCostMap& base, uint32_t radius);

    // NavCanPlace on the class's map: every footprint cell is open for a unit of `radius`, which leaves at least `radius` open
    // cells between the footprint and a wall in its row or column (the corners are rounded, as above). Ask with 2 r + 1 to keep
    // units of radius r passing between it and one.
    bool CanPlace(const NavCostMap& base, const NavFootprint& footprint, uint32_t radius);

    void Clear();

    uint64_t Transforms() const { return m_transforms; }   // distance transforms made since the last Clear
    uint64_t Erosions() const { return m_erosions; }       // class maps made since the last Clear

private:
    struct Eroded {
        NavCostMap map;
        uint64_t transform{0};   // the transform it was made from (0: never made)
    };

    // The base the distances were made from, by size and content digest (NavCostMap::SameContent's judgement).
    std::vector<uint32_t> m_distances;
    uint32_t m_width{0};
    uint32_t m_height{0};
    uint64_t m_digest{0};
    std::map<uint32_t, Eroded> m_maps;
    uint64_t m_transforms{0};
    uint64_t m_erosions{0};
};

} // namespace Supersonic
