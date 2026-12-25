#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

#include "core/NavCostMap.hpp"

namespace Supersonic {

class NavGrid;

// BUILDINGS THAT COME AND GO (HS4).
//
// The obstacles standing on one map, so that taking one away gives back what was under it. Stamp blocks a footprint's cells and
// counts them; Unstamp takes away one stamp of exactly that footprint and, where no other covers a cell, puts the cell's cost back.
// Two buildings may overlap, one may stand on a wall or on mud, and they may be taken away in any order.
//
//   NavObstacles buildings;                       // one per grid, kept beside it
//   std::vector<NavCell> dirty;
//   buildings.Stamp(grid, { 10, 4, 3, 2 }, &dirty);
//   ...
//   buildings.Unstamp(grid, { 10, 4, 3, 2 }, &dirty);
//
// The write changes the grid's costs, so its field is stale and a FlowFieldCache rebuilds what was built over the old costs, under
// its budget: a field is never repaired in place.
//
// THE STATIC WORLD IS WRITTEN FIRST. A cost the game writes to a cell while an obstacle covers it (NavSystem::StampColliders, a
// terrain stamp, SetCost) is replaced by the cost saved from before the first obstacle, when the last one leaves. Rebuilding the
// static world from scratch is Clear, then the static stamps, then the obstacles again.
//
// STATE, and the game's: a tick that stamps changes what later ticks read, so a game publishes it with the grid
// (NavSystem::PublishObstacles). Not part of a runtime save (a game that saves re-stamps its buildings when it restores).
class NavObstacles {
public:
    // Blocks the footprint and counts one more obstacle on each of its cells. False, and nothing changes, for an empty footprint,
    // one not wholly inside the map, or a map of another size than the obstacles already standing were stamped on. `changed`, when
    // given, is REPLACED by the cells whose cost changed, in row order (index order).
    bool Stamp(NavGrid& grid, const NavFootprint& footprint, std::vector<NavCell>* changed = nullptr);
    bool Stamp(NavCostMap& map, const NavFootprint& footprint, std::vector<NavCell>* changed = nullptr);

    // Takes away ONE stamp of exactly this footprint. False, and nothing changes, when no such stamp stands (another place or size,
    // taken away already) or the map is another size.
    bool Unstamp(NavGrid& grid, const NavFootprint& footprint, std::vector<NavCell>* changed = nullptr);
    bool Unstamp(NavCostMap& map, const NavFootprint& footprint, std::vector<NavCell>* changed = nullptr);

    // How many obstacles cover a cell, and how many stand in all (the same footprint twice counts twice).
    uint32_t CountAt(uint32_t x, uint32_t y) const;
    size_t Count() const { return m_total; }

    // Forgets everything WITHOUT touching the map: for a map that was rebuilt from scratch.
    void Clear();

    // What a later Unstamp will read: the standing footprints and, for each covered cell, how many cover it and the cost under it.
    // The order of the stamps does not show in it. Never zero.
    uint64_t Hash() const;

private:
    struct Covered {
        uint32_t count{0};
        NavCostMap::Cost under{0};
    };
    using Shape = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>;   // x, y, width, height

    template <typename Grid>
    bool stampOn(Grid& grid, const NavFootprint& footprint, std::vector<NavCell>* changed);
    template <typename Grid>
    bool unstampFrom(Grid& grid, const NavFootprint& footprint, std::vector<NavCell>* changed);

    // The size of the map while anything stands.
    uint32_t m_width{0};
    uint32_t m_height{0};
    size_t m_total{0};
    std::map<uint64_t, Covered> m_cells;   // by row-major index
    std::map<Shape, uint32_t> m_stamps;
};

} // namespace Supersonic
