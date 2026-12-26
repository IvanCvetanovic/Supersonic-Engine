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
// WHAT IT DOES NOT DO. Neither side of a pair has priority, so two streams meeting in a gap too narrow for two to pass jam and untangle slowly.
// It assumes a unit takes the velocity it is given at once: a caller that limits acceleration or turning afterwards (NavAgentSystem does) lets
// units overlap, the more the lower the limits.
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

struct CrowdSettings {
    uint32_t maxNeighbours{10};     // the nearest ones a unit avoids (at most kMaxNeighbours; 0: walls only)
    float neighbourDistance{5.0f};  // metres between the edges of two units past which they are not neighbours
    float timeHorizon{1.5f};        // seconds: a collision farther off than this is not acted on yet
    float wallHorizon{0.5f};        // seconds: a unit's middle does not enter a blocked cell within this
    float sideBias{0.01f};          // of the wanted velocity, turned to one side when somebody is in the way, so two units facing each other pass
};

// THE CROWD STORE: the units' numbers side by side (a structure of arrays), and the velocity each should take, written into an array of its
// own from a snapshot, so a unit's answer depends on nothing solved this time. That is what lets Solve split the work over JobSystem and give
// the same bits with no pool, one worker or many: every unit writes only its own slot, the groups are a fixed size and the neighbours are
// ordered by (distance, key).
class CrowdStore {
public:
    static constexpr uint32_t kGroupSize = 64;      // units a job takes; never derived from the pool's size
    static constexpr uint32_t kMaxNeighbours = 64;

    CrowdSettings settings;

    void Clear();
    // In any order: an answer does not depend on it. `key` must be unique (a stable id). `walls` is the map this unit must stay out of the
    // blocked cells of, or null. A number that is not finite or is negative where it cannot be is taken as zero; a position that is not
    // finite takes no part. Returns the slot.
    size_t Add(uint64_t key, const glm::vec2& position, const glm::vec2& velocity, const glm::vec2& preferred, float radius, float maxSpeed,
               const NavCostMap* walls = nullptr);
    size_t Size() const { return m_keys.size(); }

    // Works out a velocity for every unit (zero for all when dt is not positive). `bounds` places the walls' cells.
    void Solve(const NavBounds& bounds, float dt);

    glm::vec2 Velocity(size_t slot) const { return m_results[slot]; }
    // What the unit was added with: its key, and the velocity it wanted before it was changed. For a debug view (card HS9).
    uint64_t Key(size_t slot) const { return m_keys[slot]; }
    glm::vec2 Preferred(size_t slot) const { return m_preferred[slot]; }
    // The last Solve did not solve it: idle, with every neighbour idle and none overlapping it. Its velocity is zero and it gives way to nobody.
    bool Skipped(size_t slot) const { return m_skipped[slot] != 0; }
    // The slots of the neighbours the last Solve gave it, nearest first.
    std::span<const uint32_t> Neighbours(size_t slot) const;
    // How many units the last Solve looked at to find them, all units together: the cost of the search, which needs no clock to check.
    size_t Examined() const;

private:
    // A unit filed by the cell it is in, the list sorted by (row, column, slot): derived from the positions every solve. Only occupied cells
    // cost anything, so a unit parked far off costs the others nothing.
    struct Filed {
        int32_t row{0};
        int32_t column{0};
        uint32_t slot{0};
    };
    // A candidate neighbour: the squared distance between the two middles, then the key, then the slot, is the order they are taken in.
    struct Near {
        double distanceSquared{0.0};
        uint64_t key{0};
        uint32_t slot{0};
    };
    struct Scratch {
        std::vector<Near> found;
        std::vector<Orca::Line> lines;
        std::vector<Orca::Line> program;
        size_t examined{0};
    };
    void buildGrid();
    int32_t cellIndex(double at) const;
    // The units whose middles are within `radius` of unit i's middle, each widened by its own radius, into scratch.found.
    void gather(size_t i, double radius, Scratch& scratch) const;
    void findNeighbours(size_t i, Scratch& scratch);
    void solveOne(size_t i, const NavBounds& bounds, float dt, Scratch& scratch);

    std::vector<uint64_t> m_keys;
    std::vector<glm::vec2> m_positions;
    std::vector<glm::vec2> m_velocities;
    std::vector<glm::vec2> m_preferred;
    std::vector<glm::vec2> m_results;
    std::vector<float> m_radii;
    std::vector<float> m_speeds;
    std::vector<const NavCostMap*> m_walls;
    std::vector<uint8_t> m_present;  // a finite position
    std::vector<uint8_t> m_skipped;
    std::vector<uint32_t> m_neighbourCount;
    std::vector<uint32_t> m_neighbourSlots;  // Size() * m_stride
    uint32_t m_stride{0};
    std::vector<Filed> m_filed;
    double m_cell{1.0};
    double m_largestRadius{0.0};
    std::vector<Scratch> m_scratch;  // one a group
};

} // namespace Supersonic
