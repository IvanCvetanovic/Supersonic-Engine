#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "core/NavGrid.hpp"

// UNITS THAT KEEP OUT OF EACH OTHER'S WAY (card HS6): reciprocal local avoidance, written from "Reciprocal n-body Collision Avoidance" (van den
// Berg, Guy, Lin, Manocha: ORCA). Each pair of units splits the job of not colliding: for every neighbour a unit is given a half-plane of
// velocities it may take, and it takes the one nearest the velocity it wants. NavAgentSystem uses it (NavAgentWorld::crowd); it is also usable
// on its own, over any points with a radius.
//
// PLANAR. Positions and velocities are glm::vec2 in the plane the caller moves in (world x and z on an XZ ground, x and y on an XY one), as
// core/Steering.hpp has them.
//
// DETERMINISTIC: + - * / sqrt on floats, contraction off, and no order that depends on anything but the keys the caller gives.
namespace Supersonic {
namespace Orca {

// A half-plane of velocities: v is allowed when dot(v - point, normal) >= 0. `normal` is a unit vector.
struct Line {
    glm::vec2 point{0.0f};
    glm::vec2 normal{1.0f, 0.0f};
};

// One unit's view of one other.
struct Pair {
    glm::vec2 relativePosition{0.0f};  // the other's position less this one's
    glm::vec2 relativeVelocity{0.0f};  // this one's velocity less the other's
    glm::vec2 velocity{0.0f};          // this one's velocity now
    float combinedRadius{0.0f};
    float horizon{1.0f};               // seconds: a collision farther off than this is not this tick's business (> 0)
    float dt{0.05f};                   // the tick: an overlap is resolved in one (> 0)
    float share{0.5f};                 // how much of the correction this one takes: 0.5, or 1 when the other does not give way
    uint64_t selfKey{0};               // two units on one spot take opposite ways, the lower key one and the higher the other
    uint64_t otherKey{1};
};

// The half-plane this unit must stay in because of the other (the paper's ORCA half-plane).
Line PairLine(const Pair& pair);

// The half-planes that keep the middle of a unit at `at` out of the blocked cells of `map` (off the grid counts) for `horizon` seconds at any
// velocity up to `maxSpeed`: at most four cells away, one per blocked cell that no nearer blocked cell stands in front of. Appended to `out`.
// The size of the unit is not in it (a class map of NavClearance keeps a big unit off a wall). None for a unit that is itself in a wall or
// off the grid, which is how it gets out.
void WallLines(const NavCostMap& map, const NavBounds& bounds, const glm::vec2& at, float maxSpeed, float horizon, std::vector<Line>& out);

// The velocity nearest `preferred` that is inside every line and the disc of `maxSpeed`. When there is none, the one that goes the least far
// into the forbidden side of any line, the first `hardLines` of them never (their half-planes must hold the velocity (0, 0): wall lines do).
// `scratch` is working space kept by the caller.
glm::vec2 Solve(std::span<const Line> lines, size_t hardLines, float maxSpeed, const glm::vec2& preferred, std::vector<Line>& scratch);

} // namespace Orca
} // namespace Supersonic
