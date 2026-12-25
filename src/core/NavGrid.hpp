#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "core/NavCostMap.hpp"

namespace Supersonic {

// Whether a straight line between the middles of two cells of `map` passes over open ground only, as NavGrid::LineOfSight says below, for a map that is
// not a grid's (a size class's).
bool NavLineOfSight(const NavCostMap& map, const NavCell& a, const NavCell& b);

// A grid of integer movement costs, and the flow field that solves it.
//
// WHY A FLOW FIELD AND NOT A* PER AGENT. The shape of game this engine has in
// front of it is an RTS: many units, few destinations. A* answers "how does
// THIS unit get THERE" and costs a search per unit; a flow field answers "from
// anywhere, which way is the goal" and costs one search for the whole army. At
// two hundred units heading for one rally point that is two hundred searches
// against one. The plan this engine is built to says nav stops after the grid
// unless a game asks for more, and this is the half that serves the many.
//
// WHY INTEGERS, EVERYWHERE. This engine's differentiator is that a simulation
// reproduces bit for bit, and a cost field summed in floats does not: addition
// is not associative in floating point, so a frontier expanded in a different
// order gives a different total, and two machines that disagree about a
// distance disagree about where a unit walks. Integers make the arithmetic
// exact and the tie-breaks decidable, which is the whole reason a navmesh is
// not being vendored - see the roadmap, which refuses Detour on exactly this
// ground.
//
// NO WORLD, NO REGISTRY, NO COMPONENTS. This is a grid of numbers. Where it
// sits in the world is NavBounds below, which is a separate and separately
// tested thing, and what stamps obstacles into it is the caller's business.
// The reason is the one the sprite and tilemap systems already gave: the
// arithmetic is where this goes wrong, it goes wrong quietly, and it is only
// checkable if it can be reached without a device or a scene.
// ONE QUESTION AT A TIME. This is a cost map (core/NavCostMap.hpp) with one field and one search over it. A game that asks
// several questions of one map keeps a FlowFieldCache (core/FlowFieldCache.hpp) and hands it CostMap().
class NavGrid {
public:
    // What a cell costs to LEAVE, as a multiplier on the step: a walker pays
    // the cost of the cell it stands on for each step it takes off it. One is
    // ordinary ground; higher is mud, water, a road nobody wants to leave.
    //
    // LEAVE and not enter, because that is what the search computes and what
    // test_nav pins. The field is searched outward from the goal, and Build
    // charges `step * Cost(N)` when it reaches a cell N from its neighbour C -
    // which, walked the other way, is the price of stepping off N. So the
    // start's own cost is paid and the goal's is not, and a route can cost
    // more one way than back when its two ends differ. (This comment used to
    // say ENTER. The numbers never did: only the wording was wrong, and the
    // search below it, FindPath and the pinned fields all follow the numbers.)
    using Cost = NavCostMap::Cost;

    // ZERO IS A WALL, and it is a sentinel rather than a very high price. A
    // cost of zero would otherwise mean "free", which is the opposite of what
    // anybody typing it into a tile means - and "very expensive" is a thing a
    // path can still be forced through, while a wall must not be.
    static constexpr Cost kBlocked = NavCostMap::kBlocked;
    static constexpr Cost kNormal = NavCostMap::kNormal;

    // What a step over one cell edge costs before the cost of the cell being
    // LEFT multiplies it. Ten and fourteen, because 14/10 is 1.4 and the true
    // ratio is 1.41421 - the classic integer approximation, wrong by three
    // parts in a thousand, and exact in a way that sqrt(2.0f) is not.
    static constexpr uint32_t kStraightStep = NavCostMap::kStraightStep;
    static constexpr uint32_t kDiagonalStep = NavCostMap::kDiagonalStep;

    // No path from here. Distinct from a very large distance so a caller can
    // tell "the goal is far" from "the goal cannot be reached at all", which
    // are different things to a unit deciding whether to walk or to give up.
    static constexpr uint32_t kUnreachable = NavCostMap::kUnreachable;

    // The largest number that is a distance rather than the sentinel. The
    // search refuses a step that would carry a total past it, which is what
    // keeps an unsigned sum from wrapping into a small number the field would
    // then believe.
    static constexpr uint32_t kMaxDistance = NavCostMap::kMaxDistance;

    using Cell = NavCell;

    // Cells past this are refused. A cell is a uint16 cost and a uint32
    // distance, six bytes, so a grid at the cap is SIX megabytes and a
    // Dijkstra over it is a million pushes - already past what a frame can
    // absorb, and well past what any game here has asked for. A bigger world
    // is several grids, or a coarser cell.
    static constexpr size_t kMaxCells = NavCostMap::kMaxCells;

    // One path through the grid, as FindPath answers it.
    //
    // `cost` is what the FIELD would say: the sum over the steps of
    // `step * Cost(the cell it leaves)`, which is exactly DistanceAt(start)
    // after Build({goal}) - the property that makes the flow field the oracle
    // for the search. `cells` runs from the start to the goal inclusive and is
    // empty when nothing was found.
    //
    // `expanded` and `generated` are what the search DID, so a test can hold a
    // count and a heuristic that stopped helping shows as a number rather than
    // as a slow frame: cells taken off the open list and expanded (stale
    // entries and the goal's own pop included only when they were expanded:
    // see FindPath), and entries pushed onto it. Milliseconds are a machine's;
    // these are the search's.
    struct Path {
        bool found{false};
        uint32_t cost{kUnreachable};
        std::vector<Cell> cells;
        uint32_t expanded{0};
        uint32_t generated{0};
    };

    // Scratch memory for FindPath, which a caller may keep and hand back so a
    // hundred searches over one grid allocate once. It holds nothing a later
    // search reads: every search stamps what it writes with its own number, so
    // an answer never depends on what the buffers searched before (a case
    // holds that), and one made for a different grid is simply resized.
    // One search at a time per buffer; two searches on two buffers over one
    // const grid may run on two threads.
    class PathBuffers {
    public:
        PathBuffers() = default;

    private:
        friend class NavGrid;
        // Named for the one thing that uses it: tests/test_nav.cpp sets the search number beside its wrap, which a real run
        // is four billion searches from, so that the clear of the stamps at the wrap is run by a case and not only read.
        friend struct NavGridTestAccess;
        std::vector<uint32_t> m_stamp;    // the search that last wrote this cell's entries
        std::vector<uint32_t> m_g;
        std::vector<uint32_t> m_parent;
        uint32_t m_search{0};
    };

    NavGrid() = default;
    // A grid of the costs of `map`, for a search over one that is not a grid's own: a size class's (core/NavClearance.hpp).
    explicit NavGrid(const NavCostMap& map) : m_map(map) {}

    // Sizes the grid and sets every cell to ordinary ground. Refuses a grid
    // past the cap or with a zero side, leaving the grid as it was.
    bool Resize(uint32_t width, uint32_t height);

    uint32_t Width() const { return m_map.Width(); }
    uint32_t Height() const { return m_map.Height(); }
    size_t CellCount() const { return m_map.CellCount(); }
    bool Contains(uint32_t x, uint32_t y) const { return m_map.Contains(x, y); }

    // Blocked for anything outside the grid, so a caller walking neighbours
    // needs no bounds check of its own - and so an agent at the edge of the
    // world does not step off it.
    Cost CostAt(uint32_t x, uint32_t y) const;
    bool Blocked(uint32_t x, uint32_t y) const { return CostAt(x, y) == kBlocked; }

    // False for a cell outside the grid. The grid is not resized to fit.
    bool SetCost(uint32_t x, uint32_t y, Cost cost);
    void Fill(Cost cost);

    // ---- The field ------------------------------------------------------

    // Integer Dijkstra outward from every goal at once, filling the distance
    // field. Returns how many cells were reached.
    //
    // MULTI-SOURCE BY DESIGN. One field for "the nearest of these four
    // barracks" costs exactly one search, and is what a game asking "go home"
    // actually means. A goal outside the grid, or on a blocked cell, is
    // ignored - a wall is not a destination, and silently seeding one would
    // hand back a field that flows into geometry.
    //
    // DETERMINISTIC: the distances are the shortest ones, a function of the
    // costs and the goals alone, and the flow's ties are broken by a fixed
    // neighbour order. The search is FlowSearch's (core/FlowField.hpp), whose
    // queue gives equal distances back in the order they were pushed, never in
    // whatever order a heap happened to sift them - the same defect this engine
    // already fixed twice, once for blended draws and once for particles.
    uint32_t Build(const std::vector<Cell>& goals);

    // What the LAST SEARCH found, which is not the same as what the grid says
    // now. `kUnreachable` for a cell outside the grid and for one the search
    // could not reach - which included every blocked cell AT THE TIME IT RAN.
    // A cell blocked since then keeps the distance it had, because nothing
    // has re-searched; FieldIsCurrent is how a caller knows to, and reading a
    // stale field is a caller's decision rather than a hidden one.
    uint32_t DistanceAt(uint32_t x, uint32_t y) const;

    // WHICH WAY TO WALK, as the offset of the neighbour to step onto. (0, 0)
    // means stay: the cell is a goal, is blocked, is unreachable, or has no
    // neighbour closer than itself.
    //
    // Derived from the distance field on demand rather than stored. A stored
    // direction is a second copy of the answer that can disagree with the
    // first - and the cost of deriving it is eight reads, against a megabyte
    // of grid that would otherwise be walked twice to fill it.
    glm::ivec2 FlowAt(uint32_t x, uint32_t y) const;

    // Whether Build has been run against the costs as they are now. Any write
    // to a cost clears it, so a field can never be read as current after the
    // wall it routes around has moved.
    bool FieldIsCurrent() const { return m_fieldBuilt; }

    // The costs alone, for a FlowFieldCache (core/FlowFieldCache.hpp) to search over: what SetCost, Fill and StampColliders write.
    const NavCostMap& CostMap() const { return m_map; }

    // A number standing for the whole grid - size, costs, the goals the field
    // was built from, and whether that field is still current.
    //
    // For StateHash::RegisterContributor, which is how a game whose state is
    // not in components gets that state into the oracle. A grid IS simulation
    // state the moment a tick writes it: a wall knocked down on one tick is
    // read by every unit on the next, and a replay that did not see the change
    // would diverge silently.
    //
    // The DISTANCES are not hashed, because they are a pure function of the
    // three things that are. That is only true while the field is current,
    // which is exactly why the fourth thing is in there: a wall built and then
    // searched, and a wall built after the search, have identical costs and
    // identical goals and send their units different ways.
    uint64_t Hash() const;

    // ---- One path ---------------------------------------------------------

    // A* from `start` to `goal`, over the costs as they are NOW.
    //
    // THE FIELD IS THE ORACLE. The cost it returns is the flow field's
    // DistanceAt(start) after Build({goal}), on every pair of every grid: the
    // same eight neighbours, the same corner rule (a diagonal is refused when
    // EITHER orthogonal neighbour is blocked), the same price for a step
    // (`step * Cost(the cell it leaves)`, so the start's cost is paid and the
    // goal's is not), and the same refusal of a total past kMaxDistance. The
    // rules are written out again here rather than shared with Build, so that
    // comparing the two is a comparison of two implementations and not of one
    // with itself.
    //
    // NOT FOUND (found false, no cells, cost kUnreachable): a start or goal
    // outside the grid or on a wall, a goal nothing reaches, a total that would
    // not fit. The search reads the costs and never the field, so it works on a
    // grid whose field is stale or was never built, and it changes nothing: the
    // field and FieldIsCurrent are as they were.
    //
    // THE HEURISTIC is the octile distance, fourteen per diagonal and ten per
    // straight step, which is admissible and consistent because no step costs
    // less than its own base cost (a cell's cost is at least one). The open
    // list is an ordered map of buckets keyed by (f, h), each a first-in
    // first-out queue, so equal f goes to the cell
    // nearer the goal and equal (f, h) to the one pushed first. The route
    // chosen among equal ones is therefore a function of the grid, the two
    // cells and the neighbour table, and the same on every machine. f is
    // 64-bit: g alone can sit at kMaxDistance.
    //
    // `expanded` counts the cells taken off the open list and expanded, the
    // goal's own pop included; a start that is the goal is one expansion.
    // `generated` counts pushes, the start's included.
    //
    // THERE IS NO BUDGET. What a search costs depends on the ask: a goal that
    // is far but straight over open ground is cheap (1,024 cells expanded of a
    // million, 0.4 to 1.9 ms on the cloud box), a goal that nothing reaches
    // floods every cell that can be reached before it is called unreachable
    // (an open 1,024 by 1,024 grid with the goal walled in: 1,048,572
    // expanded, 2,094,076 generated, 239 to 277 ms). A caller that cannot tell
    // whether a goal is reachable limits how often it asks.
    Path FindPath(const Cell& start, const Cell& goal) const;
    Path FindPath(const Cell& start, const Cell& goal, PathBuffers& buffers) const;

    // ---- Line of sight and smoothing ---------------------------------------

    // Whether a straight line between the MIDDLES of two cells passes over
    // open ground only: false if any cell whose closed square the segment
    // touches is a wall, which includes a wall the segment merely grazes - a
    // line through the exact corner where four cells meet touches all four,
    // so it is refused when either side cell is a wall, as the corner rule
    // refuses the diagonal step there. Either end on a wall or outside the
    // grid is false. It is symmetric: LineOfSight(a, b) == LineOfSight(b, a).
    //
    // The cells are decided in whole-number arithmetic (the line is walked by
    // comparing products of integers, never a float that a compiler might
    // round differently), so the answer is the same on every machine.
    //
    // `price`, when given, is set to what walking the line costs when the
    // walker stays on the DIGITAL LINE between the two cells (the cell in each
    // column, or row if the line is steeper, nearest the true line, half up):
    // ten or fourteen a step times the cost of the cell left, exactly as a
    // path is priced, so for two adjacent cells it is the one step's cost and
    // a path's own steps add up to its cost. It is a measure to compare a
    // shortcut with the route it replaces, not a promise that the digital line
    // obeys the corner rule at every diagonal: the CLEARANCE is the touched
    // cells above. Set to zero when the answer is false.
    bool LineOfSight(const Cell& a, const Cell& b, uint64_t* price = nullptr) const;

    // Pulls a path taut: from each cell kept, the farthest later cell it has a
    // line of sight to AND can reach no dearer than the route it already has,
    // and so on to the end. The result is a subsequence of `cells` with both
    // ends kept, and, for `cells` a path as FindPath returns it:
    //   - every hop between two cells that were not neighbours has a line of
    //     sight (so no hop crosses a wall, or grazes one);
    //   - every hop's DIGITAL-LINE price (LineOfSight's `price`) is no more
    //     than the price of the cells it skips over, so a straight line
    //     through mud that a path went round is refused, and the whole list
    //     therefore prices no more than the input BY THAT RULER. The ruler is
    //     the digital line and not the segment a unit walks, so the segment
    //     can clip a dearer cell than the line visits: on a grid of 3 by 2
    //     with a cell of 99 at (1, 0), the path (0,0) (1,1) (2,1) costs 24,
    //     its smoothing (0,0) (2,1) prices 24 too, and the segment spends a
    //     quarter of its length in the cell of 99 (test_nav holds it as the
    //     limit). It never touches a wall;
    //   - smoothing the result changes nothing.
    // `cells` that are not a path are not promised any of that: a list with a
    // cell outside the grid or on a wall, and a list of two cells or fewer, is
    // returned as it came, and a list with a GAP in it (two listed cells that
    // are not neighbours, which FindPath never returns) keeps each hop it
    // finds no shorter way to exactly as given, sight or none: the guarantees
    // above are for the hops Smooth makes. Which cells are kept is a function
    // of the grid and the list alone (the farthest wins, never the first
    // found).
    //
    // Cost: from each cell kept, a line of sight to every later cell until one
    // is taken, so cheap where a path collapses in a few hops and between the
    // square and the cube of its length where almost nothing is dropped. A
    // winding road of cost 1 through mud of 6,000 measured (cloud box,
    // Release) 2.0 ms at 568 cells, 8.0 ms at 1,072, 36.5 ms at 2,080 and 204
    // ms at 4,096. A path of tens to a few hundred cells is not a cost; one of
    // thousands is smoothed in pieces, or not at all.
    std::vector<Cell> Smooth(const std::vector<Cell>& cells) const;

private:
    NavCostMap m_map;
    std::vector<uint32_t> m_distances;
    std::vector<Cell> m_goals;
    bool m_fieldBuilt{false};
};

// Where a grid sits in the world.
//
// Separate from the grid on purpose, and it is the same split the tilemap
// makes between its bake and its cell arithmetic: one of these is a search and
// the other is a coordinate change, they fail in completely different ways, and
// only the second one needs to know which way up the world is.
struct NavBounds {
    // The world position of the OUTER CORNER of cell (0, 0) - not its middle.
    // A corner is what a caller has when it says "the map starts here", and a
    // centre is what it has to derive; putting the derivation in the wrong
    // place puts every cell half a cell out, which reads as an off-by-one in
    // the pathing rather than in the setup.
    glm::vec3 origin{0.0f};

    // World units per cell, both axes. One number, because a non-square cell
    // makes the ten-and-fourteen step costs wrong by whatever the ratio is,
    // and a nav grid that lies about its diagonals routes units into walls to
    // save a distance that was never there.
    float cellSize{1.0f};

    // WHICH PLANE THE GRID LIES IN. The 3D lane walks on XZ, with y up; the 2D
    // lane is authored in XY, and its ground is the screen. Both are real here
    // now, so this is a choice rather than an assumption - and an assumption
    // is what would silently put a 2D game's nav grid edge-on to its own world.
    enum class Plane { XZ, XY };
    Plane plane{Plane::XZ};

    // The world position of the MIDDLE of a cell, which is where a unit
    // walking to it is walking to.
    glm::vec3 CellCenter(uint32_t x, uint32_t y) const;

    // A direction in the grid's own axes (x to the next column, y to the next row, as FlowField::FlowDirection gives it) as a
    // direction in the world, the plane's normal zero. In the XY plane the rows count DOWN, so y is negated there.
    glm::vec3 Direction(const glm::vec2& cellDirection) const;

    // The middles of a list of cells, in order: what a path (or a smoothed
    // one) is as a list of places to walk to.
    std::vector<glm::vec3> CellCenters(const std::vector<NavGrid::Cell>& cells) const;

    // Which cell a world position is in. False when it is outside the grid the
    // caller describes; the size is passed in rather than stored, because the
    // grid owns its own size and two copies of a number are one too many.
    bool CellAt(const glm::vec3& world, uint32_t width, uint32_t height,
                uint32_t& outX, uint32_t& outY) const;

    // The two world corners of the whole grid, for a debug overlay and for a
    // caller deciding whether a thing is inside it at all.
    void WorldBounds(uint32_t width, uint32_t height, glm::vec3& outMin, glm::vec3& outMax) const;
};

} // namespace Supersonic
