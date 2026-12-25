#pragma once

#include <cstdint>

#include "core/NavCostMap.hpp"

namespace Supersonic {

// The eight neighbours of a cell, in a fixed order, straight ones first. Shared by the field search, the field's flow and
// NavGrid's A*; not part of any public surface.
//
// The ORDER IS PART OF THE ANSWER, not a detail of the loop. Two neighbours
// can be exactly the same distance away - which on a uniform grid is the rule
// rather than the exception - and the flow breaks that tie by taking the first
// it meets. A different order is a different, equally correct field, and a
// field that changed between runs would send a unit down one side of an
// obstacle here and the other side there.
//
// Straight before diagonal, which decides a tie between the two - and it is
// worth being exact about when that tie happens, because it is rarer than it
// looks. The flow compares the neighbours' own distances, and a straight and a
// diagonal predecessor of the same cell never hold the same one: reaching a
// cell of cost c costs ten from the straight neighbour and fourteen from the
// diagonal, so a diagonal that is equally optimal sits four times c LOWER and
// wins on its own merits. Both are shortest paths, so either is a correct
// answer.
//
// The order decides an EXACT tie - two neighbours at the same distance, which
// on a uniform grid is the ordinary case: two goals either side of a cell, two
// ways round an obstacle of equal length. What matters there is not which one
// is chosen but that the same one is chosen on every machine.
struct NavNeighbour {
    int32_t dx;
    int32_t dy;
    uint32_t step;
};

inline constexpr NavNeighbour kNavNeighbours[8] = {
    { 0, -1, NavCostMap::kStraightStep },
    { -1, 0, NavCostMap::kStraightStep },
    { 1, 0, NavCostMap::kStraightStep },
    { 0, 1, NavCostMap::kStraightStep },
    { -1, -1, NavCostMap::kDiagonalStep },
    { 1, -1, NavCostMap::kDiagonalStep },
    { -1, 1, NavCostMap::kDiagonalStep },
    { 1, 1, NavCostMap::kDiagonalStep },
};

} // namespace Supersonic
