// The flow-field service (card HS3): one cost map, any number of fields over it, built a fixed number of cells at a time and cached.
//
// Hand-numbered cases first, then an oracle written from the definition (relax every edge until nothing changes, with no queue and
// no order) over seeded grids, the equivalence of one big budget with many small ones, the walk property of the glided direction,
// the cache's rules one at a time, and pins. NavGrid's own behaviour is held by test_nav, which this card does not change.

#include "TestHarness.hpp"
#include "NavFixtures.hpp"

#include "core/FlowField.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/NavCostMap.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"
#include "core/StateHash.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

using navfix::SplitMix64;

// NavGrid before this card, read from the code that was here then (grid 40 by 30 of seed 42 with a fifth walls and some mud,
// goals (3, 4), (30, 20), (0, 0)): cells reached, a fold of every distance, a fold of every flow step, the grid's hash, and the
// hash after one more wall made the field stale.
constexpr uint32_t kBeforeReached = 958;
constexpr uint64_t kBeforeDistances = 0x42a9d541c6f17decull;
constexpr uint64_t kBeforeFlows = 0x810050fa94a52440ull;
constexpr uint64_t kBeforeHash = 0x3cdb8e4cb94b300bull;
constexpr uint64_t kBeforeStaleHash = 0x3cdb8d4cb94b2e58ull;

uint64_t fold(uint64_t hash, uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        hash ^= (value >> (8 * i)) & 0xff;
        hash *= 1099511628211ull;
    }
    return hash;
}
constexpr uint64_t kFoldSeed = 14695981039346656037ull;

// --- the cost map -----------------------------------------------------------

void testAFreshMapIsOpenGroundAndOutsideIsWall() {
    NavCostMap map;
    CHECK(map.CellCount() == 0);
    CHECK_MSG(map.Blocked(0, 0), "an unsized map is wall everywhere");
    CHECK(map.Resize(4, 3));
    CHECK(map.CellCount() == 12 && map.Width() == 4 && map.Height() == 3);
    CHECK(map.CostAt(0, 0) == NavCostMap::kNormal && map.CostAt(3, 2) == NavCostMap::kNormal);
    CHECK_MSG(map.Blocked(4, 0) && map.Blocked(0, 3), "one past each edge");
    CHECK_MSG(!map.Contains(4, 0) && map.Contains(3, 2), "and Contains says the same");
    CHECK(map.SetCost(2, 1, 9));
    CHECK_MSG(map.CostAt(2, 1) == 9 && map.Costs()[1 * 4 + 2] == 9, "row-major, y first");
    CHECK_MSG(!map.SetCost(4, 0, 9), "a write outside is refused");
}

void testAResizeThatCannotBeHeldKeepsTheMap() {
    NavCostMap map;
    CHECK(map.Resize(5, 4));
    CHECK(map.SetCost(3, 2, NavCostMap::kBlocked));
    const uint64_t version = map.Version();
    CHECK(!map.Resize(0, 3));
    CHECK(!map.Resize(3, 0));
    CHECK_MSG(!map.Resize(65536, 65536), "a product that wraps 32 bits is still too big");
    CHECK(!map.Resize(1024, 1025));
    CHECK_MSG(map.Width() == 5 && map.Height() == 4 && map.Blocked(3, 2) && map.Version() == version, "and nothing moved");
    CHECK_MSG(map.Resize(1024, 1024), "the cap itself is held");
}

void testTheVersionCountsChangesOnly() {
    NavCostMap map;
    CHECK(map.Resize(6, 6));
    const uint64_t sized = map.Version();
    CHECK(sized > 0);
    map.SetCost(1, 1, 5);
    CHECK_MSG(map.Version() == sized + 1, "a write that changes a cell is one change");
    map.SetCost(1, 1, 5);
    CHECK_MSG(map.Version() == sized + 1, "writing what is there is none");
    map.SetCost(99, 99, 5);
    CHECK_MSG(map.Version() == sized + 1, "nor is a write that was refused");
    map.Fill(NavCostMap::kNormal);
    CHECK_MSG(map.Version() == sized + 2 && map.CostAt(1, 1) == NavCostMap::kNormal, "a fill that changes something is one");
    map.Fill(NavCostMap::kNormal);
    CHECK_MSG(map.Version() == sized + 2, "a fill that changes nothing is none");
}

// The digest is kept as cells are written; here it is held against a map that was sized and then written once, cell by cell.
void testTheDigestIsThatOfTheCostsHoweverTheyGotThere() {
    NavCostMap churned;
    CHECK(churned.Resize(17, 13));
    SplitMix64 rng(5);
    bool matched = true;
    int compared = 0;
    for (int step = 0; step < 4000; ++step) {
        if (rng.below(200) == 0) {
            churned.Fill(static_cast<NavCostMap::Cost>(rng.below(4)));
        } else {
            const uint32_t x = rng.below(17);
            const uint32_t y = rng.below(13);
            churned.SetCost(x, y, static_cast<NavCostMap::Cost>(rng.below(6)));
        }
        if (step % 251 != 0) continue;
        NavCostMap fresh;
        fresh.Resize(17, 13);
        for (uint32_t y = 0; y < 13; ++y) {
            for (uint32_t x = 0; x < 17; ++x) fresh.SetCost(x, y, churned.CostAt(x, y));
        }
        matched = matched && fresh.Digest() == churned.Digest() && fresh.SameContent(churned);
        ++compared;
    }
    CHECK_MSG(matched, "the incremental digest is the digest of the costs");
    CHECK(compared >= 10);
}

// The controls: what the digest has to tell apart.
void testTheDigestTellsMapsApart() {
    NavCostMap a, b;
    a.Resize(8, 8);
    b.Resize(8, 8);
    CHECK_MSG(a.SameContent(b) && a.Digest() == b.Digest(), "two fresh maps of one size are one content");
    b.SetCost(3, 3, 2);
    CHECK_MSG(!a.SameContent(b) && a.Digest() != b.Digest(), "one cost differs");
    a.SetCost(3, 3, 2);
    CHECK(a.SameContent(b));
    a.SetCost(1, 2, 7);
    a.SetCost(2, 1, 3);
    b.SetCost(1, 2, 3);
    b.SetCost(2, 1, 7);
    CHECK_MSG(a.Digest() != b.Digest(), "the same two costs in each other's cells are another map");
    NavCostMap wide;
    wide.Resize(16, 4);
    NavCostMap tall;
    tall.Resize(4, 16);
    CHECK_MSG(!wide.SameContent(tall), "the same cells in another shape are another map");
}

void testTheHashFoldsSizeCostsAndVersion() {
    NavCostMap a, b;
    a.Resize(9, 5);
    b.Resize(9, 5);
    CHECK_MSG(a.Hash() == b.Hash() && a.Hash() != 0, "two equal histories hash alike");
    b.SetCost(0, 0, 3);
    CHECK_MSG(a.Hash() != b.Hash(), "costs are in it");
    b.SetCost(0, 0, NavCostMap::kNormal);
    CHECK_MSG(a.Digest() == b.Digest() && a.Hash() != b.Hash(), "and so is the version: the writes happened");
    NavCostMap c;
    c.Resize(5, 9);
    CHECK_MSG(c.Hash() != a.Hash(), "and the shape");
}

// --- NavGrid on top of the cost map ----------------------------------------

struct Read {
    uint32_t reached{0};
    uint64_t distances{kFoldSeed};
    uint64_t flows{kFoldSeed};
};

Read readGrid(const NavGrid& grid, uint32_t reached) {
    Read out;
    out.reached = reached;
    for (uint32_t y = 0; y < grid.Height(); ++y) {
        for (uint32_t x = 0; x < grid.Width(); ++x) {
            out.distances = fold(out.distances, grid.DistanceAt(x, y));
            const glm::ivec2 flow = grid.FlowAt(x, y);
            out.flows = fold(out.flows, static_cast<uint64_t>((flow.x + 1) * 3 + flow.y + 1));
        }
    }
    return out;
}

void testNavGridAnswersAsItDidBeforeItWasAWrapper() {
    NavGrid grid = navfix::RandomGrid(40, 30, 42, 20, 15, 9);
    const uint32_t reached = grid.Build({ NavGrid::Cell{3, 4}, NavGrid::Cell{30, 20}, NavGrid::Cell{0, 0} });
    const Read read = readGrid(grid, reached);
    CHECK_EQ(read.reached, kBeforeReached);
    CHECK_EQ(read.distances, kBeforeDistances);
    CHECK_EQ(read.flows, kBeforeFlows);
    CHECK_EQ(grid.Hash(), kBeforeHash);
    grid.SetCost(7, 7, NavGrid::kBlocked);
    CHECK_EQ(grid.Hash(), kBeforeStaleHash);
}

void testNavGridHandsOutItsCostMap() {
    NavGrid grid;
    CHECK(grid.Resize(7, 5));
    grid.SetCost(2, 3, 9);
    grid.SetCost(4, 1, NavGrid::kBlocked);
    const NavCostMap& map = grid.CostMap();
    CHECK_MSG(map.Width() == 7 && map.Height() == 5, "the map is the grid's");
    bool same = true;
    for (uint32_t y = 0; y < 6; ++y) {
        for (uint32_t x = 0; x < 8; ++x) same = same && map.CostAt(x, y) == grid.CostAt(x, y);
    }
    CHECK_MSG(same, "every cell of it, and outside too");
    const uint64_t version = map.Version();
    grid.Fill(2);
    CHECK_MSG(map.Version() == version + 1 && map.CostAt(4, 1) == 2, "writes to the grid are writes to the map");
}

// --- the field: the oracle --------------------------------------------------

using Goals = std::vector<NavCell>;

// THE DEFINITION, with no queue and no order: a goal is zero, and every open cell is the least, over the neighbours it may step
// onto, of what leaving it costs (ten or fourteen times its own cost) plus the neighbour's distance; repeated until nothing
// changes. `cornerRule` false is the control: a search that cut corners.
std::vector<uint32_t> relaxed(const NavCostMap& map, const Goals& goals, bool cornerRule = true) {
    const int64_t width = map.Width();
    const int64_t height = map.Height();
    std::vector<uint32_t> d(map.CellCount(), NavCostMap::kUnreachable);
    for (const NavCell& goal : goals) {
        if (!map.Blocked(goal.x, goal.y)) d[static_cast<size_t>(goal.y * width + goal.x)] = 0;
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (int64_t y = 0; y < height; ++y) {
            for (int64_t x = 0; x < width; ++x) {
                const uint16_t cost = map.CostAt(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
                if (cost == NavCostMap::kBlocked) continue;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int64_t nx = x + dx;
                        const int64_t ny = y + dy;
                        if ((dx == 0 && dy == 0) || nx < 0 || ny < 0 || nx >= width || ny >= height) continue;
                        if (map.Blocked(static_cast<uint32_t>(nx), static_cast<uint32_t>(ny))) continue;
                        if (cornerRule && dx != 0 && dy != 0 &&
                            (map.Blocked(static_cast<uint32_t>(nx), static_cast<uint32_t>(y)) ||
                             map.Blocked(static_cast<uint32_t>(x), static_cast<uint32_t>(ny)))) {
                            continue;
                        }
                        const uint64_t there = d[static_cast<size_t>(ny * width + nx)];
                        if (there == NavCostMap::kUnreachable) continue;
                        const uint64_t via = there + static_cast<uint64_t>((dx != 0 && dy != 0) ? 14 : 10) * cost;
                        if (via <= NavCostMap::kMaxDistance && via < d[static_cast<size_t>(y * width + x)]) {
                            d[static_cast<size_t>(y * width + x)] = static_cast<uint32_t>(via);
                            changed = true;
                        }
                    }
                }
            }
        }
    }
    return d;
}

std::shared_ptr<const NavCostMap> frozen(const NavCostMap& map) { return std::make_shared<const NavCostMap>(map); }

FlowField solved(const NavCostMap& map, const Goals& goals) {
    FlowField field;
    field.Begin(frozen(map), goals);
    field.Step(0xFFFFFFFFu);
    return field;
}

std::vector<uint32_t> distancesOf(const FlowField& field) {
    std::vector<uint32_t> d;
    d.reserve(static_cast<size_t>(field.Width()) * field.Height());
    for (uint32_t y = 0; y < field.Height(); ++y) {
        for (uint32_t x = 0; x < field.Width(); ++x) d.push_back(field.DistanceAt(x, y));
    }
    return d;
}

// Goals drawn from a generator, some of which land on walls or one past the edge, which the search must ignore.
Goals drawGoals(SplitMix64& rng, uint32_t width, uint32_t height, uint32_t count) {
    Goals goals;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t x = rng.below(width + 1);
        const uint32_t y = rng.below(height + 1);
        goals.push_back(NavCell{x, y});
    }
    return goals;
}

struct Seeded {
    uint64_t seed;
    uint32_t width, height, wall, mud, mudMax;   // mudMax 0: mud of the whole range a cost takes
    uint32_t goals;
};
const Seeded kSeeded[] = {
    {1, 23, 17, 20, 15, 9, 1},  {2, 31, 9, 25, 30, 255, 3},  {3, 16, 16, 35, 20, 5, 2}, {4, 40, 25, 10, 25, 0, 4},
    {5, 9, 9, 40, 20, 9, 5},    {6, 1, 30, 10, 30, 7, 1},    {7, 29, 1, 5, 50, 0, 2},    {8, 24, 24, 0, 40, 0, 3},
    {9, 33, 21, 30, 0, 2, 0},   {10, 12, 40, 22, 40, 65535, 2},
};

NavCostMap seededMap(const Seeded& spec) {
    const NavGrid grid = spec.mudMax == 0 ? navfix::RandomGridWide(spec.width, spec.height, spec.seed, spec.wall, spec.mud)
                                          : navfix::RandomGrid(spec.width, spec.height, spec.seed, spec.wall, spec.mud, spec.mudMax);
    return grid.CostMap();
}

void testAFieldIsWhatRelaxingEveryEdgeGives() {
    bool cornerRuleMatters = false;
    size_t reachable = 0;
    size_t walls = 0;
    for (const Seeded& spec : kSeeded) {
        const NavCostMap map = seededMap(spec);
        SplitMix64 rng(spec.seed * 31u);
        const Goals goals = drawGoals(rng, spec.width, spec.height, spec.goals);
        const std::vector<uint32_t> truth = relaxed(map, goals);
        const FlowField field = solved(map, goals);
        CHECK_MSG(field.Complete(), "a whole budget completes it");
        CHECK_MSG(distancesOf(field) == truth, "seed " + std::to_string(spec.seed) + ": the field is not the relaxation");

        NavGrid grid;
        grid.Resize(spec.width, spec.height);
        for (uint32_t y = 0; y < spec.height; ++y) {
            for (uint32_t x = 0; x < spec.width; ++x) grid.SetCost(x, y, map.CostAt(x, y));
        }
        grid.Build(goals);
        bool same = true;
        bool flowSame = true;
        for (uint32_t y = 0; y < spec.height; ++y) {
            for (uint32_t x = 0; x < spec.width; ++x) {
                same = same && grid.DistanceAt(x, y) == field.DistanceAt(x, y);
                flowSame = flowSame && grid.FlowAt(x, y) == field.FlowAt(x, y);
                reachable += field.DistanceAt(x, y) != NavCostMap::kUnreachable ? 1 : 0;
                walls += map.Blocked(x, y) ? 1 : 0;
            }
        }
        CHECK_MSG(same && flowSame, "seed " + std::to_string(spec.seed) + ": NavGrid answers the same");
        cornerRuleMatters = cornerRuleMatters || relaxed(map, goals, false) != truth;
    }
    CHECK_MSG(reachable > 1500 && walls > 500, "the grids had open ground and walls in number: " + std::to_string(reachable));
    CHECK_MSG(cornerRuleMatters, "control: a search that cut corners would not pass this oracle");
}

// The uint32 edge, with a radix heap's large keys: 655,350 a step, and 6,553 steps fit.
void testTheFieldRefusesADistanceThatWouldNotFit() {
    NavCostMap map;
    CHECK(map.Resize(7000, 1));
    map.Fill(65535);
    const FlowField field = solved(map, {NavCell{0, 0}});
    CHECK_EQ(field.DistanceAt(6553, 0), 6553u * (NavCostMap::kStraightStep * 65535u));
    CHECK_EQ(field.DistanceAt(6554, 0), NavCostMap::kUnreachable);
    CHECK_EQ(field.Reached(), 6554u);
    CHECK_EQ(field.Settled(), 6554u);
}

// --- budgets ----------------------------------------------------------------

struct Run {
    std::vector<uint32_t> distances;
    uint32_t settled{0};
    uint32_t steps{0};
    bool complete{false};
};

Run stepped(const NavCostMap& map, const Goals& goals, uint32_t budget, uint32_t maxSteps = 0xFFFFFFFFu) {
    FlowField field;
    field.Begin(frozen(map), goals);
    Run run;
    while (!field.Complete() && run.steps < maxSteps) {
        run.settled += field.Step(budget);
        ++run.steps;
    }
    run.complete = field.Complete();
    run.distances = distancesOf(field);
    return run;
}

void testOneBigStepAndManySmallOnesAreTheSameField() {
    const NavCostMap map = seededMap({11, 37, 29, 22, 20, 9, 0});
    const Goals goals{NavCell{0, 0}, NavCell{36, 28}, NavCell{20, 3}};
    const Run whole = stepped(map, goals, 0xFFFFFFFFu);
    CHECK_MSG(whole.complete && whole.steps == 1, "one step holds all of it");
    CHECK_MSG(whole.settled > 700, "a real field: " + std::to_string(whole.settled));
    CHECK(whole.distances == relaxed(map, goals));
    for (const uint32_t budget : {1u, 7u, 100u, 701u}) {
        const Run small = stepped(map, goals, budget);
        CHECK_MSG(small.complete && small.distances == whole.distances, "budget " + std::to_string(budget) + " changed the field");
        CHECK_EQ(small.settled, whole.settled);
        CHECK_EQ(small.steps, (whole.settled + budget - 1) / budget);
    }
    // The control: one step short of the end, the field is not complete and nothing of it can be read, the goals included.
    const uint32_t need = (whole.settled + 6) / 7;
    const Run early = stepped(map, goals, 7, need - 1);
    CHECK_MSG(!early.complete && early.distances != whole.distances, "one step short is not the field");
    bool nothing = true;
    for (const uint32_t d : early.distances) nothing = nothing && d == NavCostMap::kUnreachable;
    CHECK_MSG(nothing, "and nothing of a half-built field is visible");
}

void testAHalfBuiltFieldFlowsNowhere() {
    const NavCostMap map = seededMap({12, 20, 20, 10, 10, 5, 0});
    FlowField field;
    field.Begin(frozen(map), {NavCell{10, 10}});
    CHECK_EQ(field.Step(0), 0u);
    field.Step(50);
    CHECK_MSG(!field.Complete() && field.Settled() == 50, "fifty cells were settled");
    bool still = true;
    for (uint32_t y = 0; y < 20; ++y) {
        for (uint32_t x = 0; x < 20; ++x) still = still && field.FlowAt(x, y) == glm::ivec2(0, 0);
    }
    CHECK(still);
}

void testAFieldOfNothingIsCompleteAndUnreachable() {
    NavCostMap map;
    map.Resize(4, 4);
    map.SetCost(1, 1, NavCostMap::kBlocked);
    FlowField field;
    field.Begin(frozen(map), {NavCell{1, 1}, NavCell{9, 9}});
    CHECK_MSG(!field.Complete(), "not before a step looked");
    CHECK_EQ(field.Step(100), 0u);
    CHECK_MSG(field.Complete(), "goals on walls and outside leave nothing to search");
    CHECK_EQ(field.DistanceAt(0, 0), NavCostMap::kUnreachable);

    FlowField unsized;
    unsized.Begin(nullptr, {NavCell{0, 0}});
    unsized.Step(1);
    CHECK_MSG(unsized.Complete() && unsized.DistanceAt(0, 0) == NavCostMap::kUnreachable, "no map is no ground");
}

// --- the glided direction ----------------------------------------------------

std::string vec(const glm::vec2& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ")"; }

bool near(const glm::vec2& a, const glm::vec2& b) { return std::fabs(a.x - b.x) < 1e-6f && std::fabs(a.y - b.y) < 1e-6f; }

glm::vec2 unit(int x, int y) {
    const double length = std::sqrt(static_cast<double>(x) * x + static_cast<double>(y) * y);
    return glm::vec2(static_cast<float>(x / length), static_cast<float>(y / length));
}

// Whether a unit at (x, y) may step by (dx, dy): inside, open, reached, and no diagonal past a wall's corner.
bool mayEnter(const FlowField& field, int x, int y, int dx, int dy) {
    const NavCostMap& map = *field.Costs();
    const uint32_t nx = static_cast<uint32_t>(x + dx);
    const uint32_t ny = static_cast<uint32_t>(y + dy);
    if (x + dx < 0 || y + dy < 0 || !map.Contains(nx, ny) || map.Blocked(nx, ny)) return false;
    if (dx != 0 && dy != 0 &&
        (map.Blocked(nx, static_cast<uint32_t>(y)) || map.Blocked(static_cast<uint32_t>(x), ny))) {
        return false;
    }
    return field.DistanceAt(nx, ny) != NavCostMap::kUnreachable;
}

// What the header promises of a direction at (x, y), in words; "" when it holds. The first cell a walk from the middle enters is
// across the side the longer component points at, or the corner when they are equal.
std::string broken(const FlowField& field, int x, int y, const glm::vec2& d) {
    if (std::fabs(std::sqrt(d.x * d.x + d.y * d.y) - 1.0f) > 1e-5f) return "not a unit vector " + vec(d);
    const int sx = d.x > 0.0f ? 1 : (d.x < 0.0f ? -1 : 0);
    const int sy = d.y > 0.0f ? 1 : (d.y < 0.0f ? -1 : 0);
    if (sx != 0 && !mayEnter(field, x, y, sx, 0)) return "a component into what cannot be entered " + vec(d);
    if (sy != 0 && !mayEnter(field, x, y, 0, sy)) return "a component into what cannot be entered " + vec(d);
    const float ax = std::fabs(d.x);
    const float ay = std::fabs(d.y);
    const int ex = ax >= ay ? sx : 0;
    const int ey = ay >= ax ? sy : 0;
    if (!mayEnter(field, x, y, ex, ey)) return "the first cell entered cannot be entered " + vec(d);
    if (field.DistanceAt(static_cast<uint32_t>(x + ex), static_cast<uint32_t>(y + ey)) >=
        field.DistanceAt(static_cast<uint32_t>(x), static_cast<uint32_t>(y))) {
        return "the first cell entered is no closer " + vec(d);
    }
    return "";
}

// The gradient with neither rule: what the property check must be able to refuse.
glm::vec2 rawGradient(const FlowField& field, int x, int y) {
    const int64_t here = field.DistanceAt(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
    const auto v = [&](int dx, int dy) -> int64_t {
        return mayEnter(field, x, y, dx, dy) ? field.DistanceAt(static_cast<uint32_t>(x + dx), static_cast<uint32_t>(y + dy))
                                             : here;
    };
    const int64_t gx = (v(-1, -1) - v(1, -1)) + 2 * (v(-1, 0) - v(1, 0)) + (v(-1, 1) - v(1, 1));
    const int64_t gy = (v(-1, -1) - v(-1, 1)) + 2 * (v(0, -1) - v(0, 1)) + (v(1, -1) - v(1, 1));
    const double length = std::sqrt(static_cast<double>(gx) * static_cast<double>(gx) + static_cast<double>(gy) * static_cast<double>(gy));
    if (length == 0.0) return glm::vec2(0.0f);
    return glm::vec2(static_cast<float>(static_cast<double>(gx) / length), static_cast<float>(static_cast<double>(gy) / length));
}

// The hand numbers. On open ground the distances are 10 * the longer offset + 4 * the shorter, and the Sobel difference of that
// is (80, 32) wherever the goal is further across than down, so the direction is 21.8 degrees off the axis.
void testTheDirectionGlidesAtTheFieldsAngle() {
    NavCostMap map;
    map.Resize(41, 41);
    const FlowField field = solved(map, {NavCell{20, 20}});
    const struct { uint32_t x, y; int gx, gy; } cases[] = {
        {10, 17, 80, 32},    // ten across, three down
        {10, 23, 80, -32},   // and three up
        {30, 17, -80, 32},
        {17, 10, 32, 80},    // three across, ten down
        {10, 20, 1, 0},      // due east
        {20, 30, 0, -1},     // due north (row 0 at the top)
        {10, 10, 1, 1},      // exactly diagonal
        {30, 30, -1, -1},
    };
    for (const auto& c : cases) {
        const glm::vec2 d = field.FlowDirection(c.x, c.y);
        CHECK_MSG(near(d, unit(c.gx, c.gy)),
                  "from (" + std::to_string(c.x) + ", " + std::to_string(c.y) + ") got " + vec(d) + ", expected " + vec(unit(c.gx, c.gy)));
    }
    // Most cells of open ground head somewhere that is not one of the eight ways, which is what "glide" means.
    int glides = 0;
    int cells = 0;
    for (uint32_t y = 0; y < 41; ++y) {
        for (uint32_t x = 0; x < 41; ++x) {
            const glm::vec2 d = field.FlowDirection(x, y);
            if (d == glm::vec2(0.0f)) continue;
            ++cells;
            const bool eight = std::fabs(d.x) < 1e-6f || std::fabs(d.y) < 1e-6f || std::fabs(std::fabs(d.x) - std::fabs(d.y)) < 1e-6f;
            glides += eight ? 0 : 1;
        }
    }
    CHECK_MSG(cells == 41 * 41 - 1 && glides > cells / 2, std::to_string(glides) + " of " + std::to_string(cells));
}

void testTheDirectionIsNothingWhereFlowIsNothing() {
    NavCostMap map;
    map.Resize(5, 3);
    map.SetCost(2, 0, NavCostMap::kBlocked);
    map.SetCost(2, 1, NavCostMap::kBlocked);
    map.SetCost(2, 2, NavCostMap::kBlocked);
    const FlowField field = solved(map, {NavCell{0, 0}});
    CHECK_MSG(field.FlowDirection(0, 0) == glm::vec2(0.0f), "the goal");
    CHECK_MSG(field.FlowDirection(2, 1) == glm::vec2(0.0f), "a wall");
    CHECK_MSG(field.FlowDirection(4, 1) == glm::vec2(0.0f), "nothing reaches it");
    CHECK_MSG(field.FlowDirection(9, 9) == glm::vec2(0.0f), "outside");
    CHECK_MSG(field.FlowDirection(1, 2) != glm::vec2(0.0f), "and elsewhere it points somewhere");
    FlowField half;
    half.Begin(frozen(map), {NavCell{0, 0}});
    half.Step(2);
    CHECK_MSG(!half.Complete() && half.FlowDirection(1, 2) == glm::vec2(0.0f), "half-built");
}

void testTheDirectionNeverLeadsAwayOrIntoAWall() {
    std::vector<std::pair<NavCostMap, Goals>> scenes;
    for (const Seeded& spec : kSeeded) {
        const NavCostMap map = seededMap(spec);
        SplitMix64 rng(spec.seed * 77u);
        scenes.emplace_back(map, drawGoals(rng, spec.width, spec.height, spec.goals));
    }
    // A wall with its gap at the bottom, and a corridor: where the raw gradient leans into walls.
    scenes.emplace_back(navfix::FromPicture({"....#.....", "....#.....", "....#..#..", "....#..#..", ".......#..", "..##.....#", ".........."}).CostMap(),
                        Goals{NavCell{9, 0}});
    scenes.emplace_back(navfix::FromPicture({"..........", "##########", ".........."}).CostMap(), Goals{NavCell{9, 2}, NavCell{5, 0}});

    size_t checked = 0;
    size_t rawBroken = 0;
    size_t fellBack = 0;
    for (const auto& [map, goals] : scenes) {
        const FlowField field = solved(map, goals);
        for (uint32_t y = 0; y < field.Height(); ++y) {
            for (uint32_t x = 0; x < field.Width(); ++x) {
                const uint32_t distance = field.DistanceAt(x, y);
                const glm::vec2 d = field.FlowDirection(x, y);
                if (distance == NavCostMap::kUnreachable || distance == 0) {
                    CHECK_MSG(d == glm::vec2(0.0f), "nothing to head to");
                    continue;
                }
                ++checked;
                const int ix = static_cast<int>(x);
                const int iy = static_cast<int>(y);
                const std::string why = broken(field, ix, iy, d);
                CHECK_MSG(why.empty(), "at (" + std::to_string(x) + ", " + std::to_string(y) + "): " + why);
                rawBroken += broken(field, ix, iy, rawGradient(field, ix, iy)).empty() ? 0 : 1;
                const glm::ivec2 flow = field.FlowAt(x, y);
                fellBack += near(d, unit(flow.x, flow.y)) ? 1 : 0;

                // And it arrives: follow the cell each direction enters until a goal.
                uint32_t cx = x;
                uint32_t cy = y;
                size_t steps = 0;
                while (field.DistanceAt(cx, cy) != 0 && steps <= map.CellCount()) {
                    const glm::vec2 way = field.FlowDirection(cx, cy);
                    const float ax = std::fabs(way.x);
                    const float ay = std::fabs(way.y);
                    if (ax >= ay) cx += way.x > 0.0f ? 1u : ~0u;
                    if (ay >= ax) cy += way.y > 0.0f ? 1u : ~0u;
                    ++steps;
                }
                CHECK_MSG(field.DistanceAt(cx, cy) == 0, "a walk from a reachable cell reaches a goal");
            }
        }
    }
    CHECK_MSG(checked > 2500, std::to_string(checked));
    CHECK_MSG(rawBroken > 20, "control: the gradient without its rules breaks the property: " + std::to_string(rawBroken));
    CHECK_MSG(fellBack < checked, "and it is not simply the eight-way step: " + std::to_string(fellBack));
}

// A UNIT IS NOT AT A CELL'S MIDDLE after its first step. It takes the direction of the cell it is IN, from anywhere in it, so it can
// cross into any cell ahead of that direction: the two side cells and the diagonal one. Every one of them must be open, and no chain
// of them may come round (a cycle is a unit held on an edge for good, each side pushing it back to the other). Exact and exhaustive
// over the cells, where the walk above hops middle to middle and can see neither. "" when it holds.
template <typename Direction>
std::string trapped(const FlowField& field, Direction&& direction) {
    const int width = static_cast<int>(field.Width());
    const int height = static_cast<int>(field.Height());
    const NavCostMap& map = *field.Costs();
    const auto where = [](int x, int y) { return "(" + std::to_string(x) + ", " + std::to_string(y) + ")"; };
    enum : uint8_t { kUnseen, kOnPath, kArrives };
    std::vector<uint8_t> state(static_cast<size_t>(width) * height, kUnseen);
    std::string why;
    // Depth first: a cell met again while it is still on the path is a way round.
    const auto visit = [&](auto&& self, int x, int y) -> bool {
        const size_t index = static_cast<size_t>(y) * width + x;
        if (state[index] == kArrives) return true;
        if (state[index] == kOnPath) {
            why = "a way round through " + where(x, y);
            return false;
        }
        if (field.DistanceAt(x, y) == 0) {
            state[index] = kArrives;
            return true;
        }
        const glm::vec2 d = direction(x, y);
        const int sx = d.x > 0.0f ? 1 : (d.x < 0.0f ? -1 : 0);
        const int sy = d.y > 0.0f ? 1 : (d.y < 0.0f ? -1 : 0);
        if (sx == 0 && sy == 0) {
            why = "stops at " + where(x, y);
            return false;
        }
        state[index] = kOnPath;
        const std::pair<int, int> ahead[3] = {{sx, 0}, {0, sy}, {sx, sy}};
        for (const auto& [dx, dy] : ahead) {
            if (dx == 0 && dy == 0) continue;
            const int nx = x + dx;
            const int ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= width || ny >= height || map.Blocked(nx, ny)) {
                why = "from " + where(x, y) + " into the wall at " + where(nx, ny);
                return false;
            }
            if (!self(self, nx, ny)) return false;
        }
        state[index] = kArrives;
        return true;
    };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (field.DistanceAt(x, y) != NavCostMap::kUnreachable && !visit(visit, x, y)) return why;
        }
    }
    return "";
}

// Walks in steps of `step` cells from (px, py), taking the direction of the cell it is in. "" when it reaches a goal.
std::string walked(const FlowField& field, double px, double py, double step) {
    for (int moves = 0; moves < 200000; ++moves) {
        const uint32_t x = static_cast<uint32_t>(px);
        const uint32_t y = static_cast<uint32_t>(py);
        const std::string at = "(" + std::to_string(px) + ", " + std::to_string(py) + ")";
        if (px < 0.0 || py < 0.0 || !field.Costs()->Contains(x, y) || field.Costs()->Blocked(x, y)) return "in a wall at " + at;
        if (field.DistanceAt(x, y) == 0) return "";
        const glm::vec2 d = field.FlowDirection(x, y);
        px += d.x * step;
        py += d.y * step;
    }
    return "never arrived, at (" + std::to_string(px) + ", " + std::to_string(py) + ")";
}

void testAUnitAnywhereInACellArrivesAndTouchesNoWall() {
    // Two cells that pointed into their common edge, with what lies along it cancelling: a unit at x 2.2 stayed there for good.
    const FlowField held = solved(navfix::FromPicture({"#1G5", "59#1", "#195", "3981"}).CostMap(), {NavCell{2, 0}});
    for (const double step : {0.1, 0.001}) {
        for (const double x : {2.2, 2.5, 2.8}) {
            const std::string why = walked(held, x, 2.5, step);
            CHECK_MSG(why.empty(), "from x " + std::to_string(x) + " by " + std::to_string(step) + ": " + why);
        }
    }
    // Both components toward open straight neighbours and the diagonal between them a wall: past the middle of the first cell the walk
    // had left its own middle, clipped the corner and went into the wall.
    const FlowField corner = solved(navfix::FromPicture({"....", "#9#.", "....", ".6.."}).CostMap(), {NavCell{0, 0}});
    for (const double step : {0.05, 0.001}) {
        const std::string why = walked(corner, 0.5, 3.5, step);
        CHECK_MSG(why.empty(), "from the middle of (0, 3) by " + std::to_string(step) + ": " + why);
    }

    // And exhaustively, on fields with walls and mud (mud is what leaves a cell with no closer straight neighbour).
    std::vector<FlowField> fields;
    for (const Seeded& spec : kSeeded) {
        const NavCostMap map = seededMap(spec);
        SplitMix64 rng(spec.seed * 77u);
        fields.push_back(solved(map, drawGoals(rng, spec.width, spec.height, spec.goals)));
    }
    for (uint64_t seed = 1; seed <= 200; ++seed) {
        for (const uint32_t wall : {0u, 10u, 25u}) {
            NavGrid grid = navfix::RandomGrid(20, 20, seed * 1000 + wall, wall, 25, 9);
            SplitMix64 rng(seed + wall);
            const uint32_t x = rng.below(20);
            const uint32_t y = rng.below(20);
            grid.SetCost(x, y, NavCostMap::kNormal);
            fields.push_back(solved(grid.CostMap(), {NavCell{x, y}}));
        }
        const NavCostMap wide = navfix::RandomGridWide(14, 14, seed, 10, 40).CostMap();
        fields.push_back(solved(wide, {NavCell{3, 3}, NavCell{11, 9}}));
    }
    size_t arrived = 0;
    size_t rawHeld = 0;
    std::string first;
    for (size_t i = 0; i < fields.size(); ++i) {
        const FlowField& field = fields[i];
        const std::string why = trapped(field, [&](int x, int y) { return field.FlowDirection(x, y); });
        if (!why.empty() && first.empty()) first = "field " + std::to_string(i) + ": " + why;
        arrived += why.empty() ? 1 : 0;
        rawHeld += trapped(field, [&](int x, int y) {
                       return field.DistanceAt(x, y) == NavCostMap::kUnreachable ? glm::vec2(0.0f) : rawGradient(field, x, y);
                   }).empty()
                       ? 1
                       : 0;
    }
    CHECK_MSG(arrived == fields.size(), std::to_string(fields.size() - arrived) + " of " + std::to_string(fields.size()) + " fail, " + first);
    CHECK_MSG(rawHeld < fields.size() / 2, "control: the check can fail: " + std::to_string(rawHeld));
}

void testACellDirectionBecomesAWorldDirectionOnEitherPlane() {
    NavBounds flat;
    flat.plane = NavBounds::Plane::XZ;
    NavBounds upright;
    upright.plane = NavBounds::Plane::XY;
    CHECK(flat.Direction(glm::vec2(0.6f, 0.8f)) == glm::vec3(0.6f, 0.0f, 0.8f));
    CHECK(upright.Direction(glm::vec2(0.6f, 0.8f)) == glm::vec3(0.6f, -0.8f, 0.0f));
    for (const NavBounds& bounds : {flat, upright}) {
        const glm::vec3 oneRow = bounds.CellCenter(3, 5) - bounds.CellCenter(3, 4);
        CHECK_MSG(bounds.Direction(glm::vec2(0.0f, 1.0f)) == oneRow, "a row down is a row down in the world");
    }
}

// --- the cache --------------------------------------------------------------

std::vector<uint32_t> truthOf(const NavCostMap& map, const Goals& goals) { return relaxed(map, goals); }

// False for no field, so a case fails and does not crash.
bool holds(const std::shared_ptr<const FlowField>& field, const std::vector<uint32_t>& truth) {
    return field && distancesOf(*field) == truth;
}

// A seeded map with the goal cells of the cache cases open: a goal drawn onto a wall would make a field of nothing.
NavCostMap mapOf(uint32_t width, uint32_t height, uint64_t seed) {
    NavCostMap map = seededMap({seed, width, height, 15, 20, 7, 0});
    for (const NavCell open : {NavCell{0, 0}, NavCell{23, 17}, NavCell{12, 9}, NavCell{4, 14}, NavCell{2, 2}, NavCell{9, 9}}) {
        map.SetCost(open.x, open.y, NavCostMap::kNormal);
    }
    return map;
}

// A map that differs from `map` at one open cell far from the origin, so the fields differ.
NavCostMap walled(const NavCostMap& map) {
    NavCostMap changed = map;
    for (uint32_t x = 3; x < changed.Width(); ++x) changed.SetCost(x, changed.Height() / 2, NavCostMap::kBlocked);
    return changed;
}

const Goals kWest{NavCell{0, 0}};
const Goals kEast{NavCell{23, 17}};
const Goals kMid{NavCell{12, 9}, NavCell{4, 14}};

FlowFieldCache::Config capacityOf(uint32_t capacity) {
    FlowFieldCache::Config config;
    config.capacity = capacity;
    return config;
}

void testANewRequestIsPendingUntilStepsFinishIt() {
    const NavCostMap map = mapOf(24, 18, 41);
    FlowFieldCache cache;
    FlowFieldCache::Result first = cache.Request(map, kWest, 1);
    CHECK_MSG(!first.field && !first.current, "nothing until it is built");
    CHECK_EQ(cache.Size(), 1u);
    CHECK_EQ(cache.Pending(), 1u);
    CHECK_EQ(cache.Step(0), 0u);
    CHECK_EQ(cache.Step(10), 10u);
    CHECK_MSG(!cache.Request(map, kWest, 2).field && cache.Pending() == 1, "still building");
    CHECK_MSG(cache.Step(0xFFFFFFFFu) > 100, "the rest");
    CHECK_EQ(cache.Pending(), 0u);
    const FlowFieldCache::Result done = cache.Request(map, kWest, 3);
    CHECK_MSG(done.field && done.current && done.field->Complete(), "complete and of this map");
    CHECK_MSG(holds(done.field, truthOf(map, kWest)), "and it is the field");
    CHECK_EQ(cache.Step(100), 0u);
}

void testAKeyIsTheGoalSetAndTheClass() {
    const NavCostMap map = mapOf(24, 18, 42);
    FlowFieldCache cache;
    cache.Request(map, {NavCell{2, 2}, NavCell{9, 9}}, 1);
    cache.Request(map, {NavCell{9, 9}, NavCell{2, 2}, NavCell{9, 9}}, 1);
    CHECK_MSG(cache.Size() == 1, "one set in any order, once each");
    cache.Request(map, {NavCell{2, 2}}, 1);
    CHECK_EQ(cache.Size(), 2u);
    cache.Request(map, {NavCell{2, 2}, NavCell{9, 9}}, 1, 1);
    CHECK_MSG(cache.Size() == 3, "another agent class is another field");
    cache.Request(map, {}, 1);
    CHECK_EQ(cache.Size(), 4u);
    cache.Step(0xFFFFFFFFu);
    const FlowFieldCache::Result none = cache.Request(map, {}, 2);
    CHECK_MSG(none.field && none.field->DistanceAt(5, 5) == NavCostMap::kUnreachable, "no goals is a field with nothing");
}

void testAStaleFieldIsReadWhileItsReplacementIsBuilt() {
    const NavCostMap map = mapOf(24, 18, 43);
    const NavCostMap changed = walled(map);
    CHECK_MSG(truthOf(map, kWest) != truthOf(changed, kWest), "the change matters to this field");
    FlowFieldCache cache;
    cache.Request(map, kWest, 1);
    cache.Step(0xFFFFFFFFu);
    const auto old = cache.Request(map, kWest, 2).field;
    const FlowFieldCache::Result stale = cache.Request(changed, kWest, 3);
    CHECK_MSG(stale.field == old && !stale.current, "the old one, marked stale");
    CHECK_EQ(cache.Pending(), 1u);
    CHECK_MSG(cache.Find(changed, kWest).field == old && !cache.Find(changed, kWest).current, "Find says the same");
    cache.Step(0xFFFFFFFFu);
    const FlowFieldCache::Result fresh = cache.Request(changed, kWest, 4);
    CHECK_MSG(fresh.current && fresh.field != old, "a new one");
    CHECK_MSG(holds(fresh.field, truthOf(changed, kWest)), "of the new costs");
    CHECK_MSG(holds(old, truthOf(map, kWest)), "and the old one still reads what it read");
}

void testAStartedBuildFinishesOnTheCostsItBeganWith() {
    const NavCostMap map = mapOf(24, 18, 44);
    const NavCostMap changed = walled(map);
    FlowFieldCache cache;
    cache.Request(map, kWest, 1);
    CHECK_EQ(cache.Step(3), 3u);
    cache.Request(changed, kWest, 2);   // the map moves under it
    CHECK_EQ(cache.Pending(), 1u);
    cache.Step(0xFFFFFFFFu);
    const FlowFieldCache::Result first = cache.Request(changed, kWest, 3);
    CHECK_MSG(!first.current && holds(first.field, truthOf(map, kWest)), "finished on the old costs");
    CHECK_MSG(cache.Pending() == 1, "and the next one is queued");
    cache.Step(0xFFFFFFFFu);
    CHECK(holds(cache.Request(changed, kWest, 4).field, truthOf(changed, kWest)));

    // A map that changes every tick, with a budget that takes several ticks a field, still delivers fields.
    FlowFieldCache busy;
    NavCostMap moving = mapOf(24, 18, 45);
    int delivered = 0;
    for (uint64_t tick = 1; tick <= 200; ++tick) {
        moving.SetCost(tick % 2 == 0 ? 5 : 6, 5, static_cast<uint16_t>(1 + tick % 3));
        delivered += busy.Request(moving, kWest, tick).field ? 1 : 0;
        busy.Step(40);
    }
    CHECK_MSG(delivered > 100, std::to_string(delivered));
}

void testAnUnstartedBuildTakesTheNewestCosts() {
    const NavCostMap map = mapOf(24, 18, 46);
    const NavCostMap changed = walled(map);
    FlowFieldCache cache;
    cache.Request(map, kWest, 1);
    cache.Request(changed, kWest, 2);   // before any Step
    cache.Step(0xFFFFFFFFu);
    const FlowFieldCache::Result done = cache.Request(changed, kWest, 3);
    CHECK_MSG(done.current && holds(done.field, truthOf(changed, kWest)), "built of the newest costs");
}

// Begin walks the whole map, and a map that changes every tick would have every queued key pay that every tick: a build nobody has
// started only takes the newest costs, and the search is begun when a Step comes to it.
void testAChangingMapBeginsNoSearchForABuildThatWaits() {
    NavCostMap map = mapOf(24, 18, 52);
    FlowFieldCache cache;
    for (uint64_t tick = 1; tick <= 10; ++tick) {
        map.SetCost(5, 5, static_cast<uint16_t>(2 + tick % 3));
        cache.Request(map, kWest, tick);
        cache.Request(map, kEast, tick);
        cache.Request(map, kMid, tick);
    }
    CHECK_EQ(cache.Pending(), 3u);
    CHECK_MSG(cache.Begun() == 0, "requests alone begin nothing: " + std::to_string(cache.Begun()));
    CHECK_EQ(cache.Step(1), 1u);
    CHECK_MSG(cache.Begun() == 1, "the one the budget reaches: " + std::to_string(cache.Begun()));
    cache.Step(0xFFFFFFFFu);
    CHECK_EQ(cache.Begun(), 3u);
    CHECK_MSG(holds(cache.Find(map, kEast).field, truthOf(map, kEast)) && holds(cache.Find(map, kMid).field, truthOf(map, kMid)),
              "of the newest costs");
    cache.Clear();
    CHECK_EQ(cache.Begun(), 0u);
}

void testAMapChangedBackCancelsTheRebuild() {
    const NavCostMap map = mapOf(24, 18, 47);
    const NavCostMap changed = walled(map);
    FlowFieldCache cache;
    cache.Request(map, kWest, 1);
    cache.Step(0xFFFFFFFFu);
    cache.Request(changed, kWest, 2);
    cache.Step(5);
    CHECK_EQ(cache.Pending(), 1u);
    const FlowFieldCache::Result back = cache.Request(map, kWest, 3);
    CHECK_MSG(back.current && cache.Pending() == 0, "nothing to rebuild");
}

void testAMapOfAnotherSizeDropsTheFields() {
    FlowFieldCache cache;
    const NavCostMap small = mapOf(24, 18, 48);
    cache.Request(small, kWest, 1);
    cache.Step(0xFFFFFFFFu);
    const NavCostMap big = mapOf(30, 20, 48);
    const FlowFieldCache::Result after = cache.Request(big, kWest, 2);
    CHECK_MSG(!after.field, "a field of another size is no use");
    cache.Step(0xFFFFFFFFu);
    const FlowFieldCache::Result fresh = cache.Request(big, kWest, 3);
    CHECK_MSG(fresh.field && fresh.field->Width() == 30, "built again");
}

void testBuildOrderIsTheTickThenTheKey() {
    const NavCostMap map = mapOf(24, 18, 49);
    FlowFieldCache forwards;
    forwards.Request(map, kWest, 1);
    forwards.Request(map, kMid, 1);
    FlowFieldCache backwards;
    backwards.Request(map, kMid, 1);
    backwards.Request(map, kWest, 1);
    for (int tick = 0; tick < 4; ++tick) {
        forwards.Step(150);
        backwards.Step(150);
        CHECK_MSG(forwards.Hash() == backwards.Hash(), "the order of requests in a tick does not matter");
    }
    CHECK_MSG(forwards.Hash() != 0 && forwards.Pending() > 0, "still building after four");

    // An older request is built first: kWest sorts before kEast by key, and kEast was asked for a tick earlier.
    FlowFieldCache older;
    older.Request(map, kEast, 1);
    older.Request(map, kWest, 2);
    older.Step(50);
    older.Step(0xFFFFFFFFu - 1);
    CHECK_EQ(older.Pending(), 0u);
    FlowFieldCache first;
    first.Request(map, kEast, 1);
    first.Request(map, kWest, 2);
    const uint32_t eastCells = solved(map, kEast).Reached();
    first.Step(eastCells);
    CHECK_MSG(first.Find(map, kEast).field && !first.Find(map, kWest).field, "the older one finished first");

    // A build already started stays first, even past a key asked for in the same tick that sorts before it: only one search is
    // ever under way.
    FlowFieldCache started;
    started.Request(map, kEast, 1);
    CHECK_EQ(started.Step(3), 3u);
    started.Request(map, kWest, 1);
    started.Step(eastCells - 3);
    CHECK_MSG(started.Find(map, kEast).field && !started.Find(map, kWest).field, "the started one finished first");
}

void testEvictionDropsTheLeastRecentlyAskedFor() {
    const NavCostMap map = mapOf(24, 18, 50);
    FlowFieldCache cache(capacityOf(2));
    cache.Request(map, kWest, 1);
    cache.Request(map, kEast, 2);
    cache.Step(0xFFFFFFFFu);
    cache.Request(map, kWest, 3);      // kWest is now the more recent
    cache.Request(map, kMid, 4);
    CHECK_MSG(cache.Size() == 3, "nothing is dropped until Step");
    cache.Step(1);
    CHECK_EQ(cache.Size(), 2u);
    CHECK_MSG(cache.Find(map, kWest).field && !cache.Find(map, kEast).field, "kEast went, the least recently asked for");

    // Everything asked for in the latest tick stays, however far over the cap.
    FlowFieldCache greedy(capacityOf(1));
    greedy.Request(map, kWest, 7);
    greedy.Request(map, kEast, 7);
    greedy.Request(map, kMid, 7);
    greedy.Step(0xFFFFFFFFu);
    CHECK_EQ(greedy.Size(), 3u);
    greedy.Request(map, kMid, 8);
    greedy.Step(1);
    CHECK_EQ(greedy.Size(), 1u);
    CHECK(greedy.Find(map, kMid).field != nullptr);

    // Ties go to the smaller key: (0,0) sorts before (23,17), both were asked for at tick 1, and only one has to go.
    FlowFieldCache tied(capacityOf(2));
    tied.Request(map, kEast, 1);
    tied.Request(map, kWest, 1);
    tied.Step(0xFFFFFFFFu);
    tied.Request(map, kMid, 2);
    tied.Step(1);
    CHECK_EQ(tied.Size(), 2u);
    CHECK_MSG(tied.Find(map, kEast).field != nullptr && tied.Find(map, kWest).field == nullptr, "the smaller key went");
}

void testTheHashSeesProgressAndOnlyProgress() {
    const NavCostMap map = mapOf(24, 18, 51);
    const auto run = [&](uint32_t budget) {
        FlowFieldCache cache;
        cache.Request(map, kWest, 1);
        cache.Step(budget);
        return cache;
    };
    CHECK_MSG(run(40).Hash() == run(40).Hash(), "equal histories, equal hashes");
    CHECK_MSG(run(40).Hash() != run(41).Hash(), "control: one cell further is another state");
    FlowFieldCache cache = run(40);
    const uint64_t before = cache.Hash();
    cache.Find(map, kWest);
    cache.Find(map, kEast);
    CHECK_MSG(cache.Hash() == before, "Find changes nothing");
    cache.Request(map, kWest, 2);
    CHECK_MSG(cache.Hash() != before, "a request is remembered: eviction reads it");
    cache.Clear();
    CHECK_EQ(cache.Size(), 0u);
    CHECK_EQ(cache.Hash(), FlowFieldCache().Hash());
}

// --- the oracle of a game ----------------------------------------------------

void testTheContributorFoldsWhatIsPublished() {
    const std::string name = "test_flowfield.nav";
    CHECK(NavSystem::RegisterContributor(name));
    entt::registry registry;
    const uint64_t nothing = StateHash::Compute(registry);
    CHECK_MSG(NavSystem::PublishedCostMap(registry, name) == nullptr && NavSystem::PublishedFlowFields(registry, name) == nullptr,
              "nothing yet");

    NavCostMap map = mapOf(24, 18, 61);
    NavSystem::PublishCostMap(registry, name, &map);
    CHECK(NavSystem::PublishedCostMap(registry, name) == &map);
    const uint64_t mapped = StateHash::Compute(registry);
    CHECK_MSG(mapped != nothing, "a published map is state");
    map.SetCost(1, 1, 9);
    CHECK_MSG(StateHash::Compute(registry) != mapped, "and a changed cell moves it");

    FlowFieldCache cache;
    NavSystem::PublishFlowFields(registry, name, &cache);
    CHECK(NavSystem::PublishedFlowFields(registry, name) == &cache);
    const uint64_t idle = StateHash::Compute(registry);
    cache.Request(map, kWest, 1);
    const uint64_t queued = StateHash::Compute(registry);
    cache.Step(5);
    const uint64_t started = StateHash::Compute(registry);
    CHECK_MSG(idle != queued && queued != started, "a queued build and its progress are state");
    CHECK_MSG(cache.Find(map, kWest).field == nullptr && StateHash::Compute(registry) == started, "reading changes nothing");

    NavSystem::PublishFlowFields(registry, name, nullptr);
    NavSystem::PublishCostMap(registry, name, nullptr);
    CHECK_MSG(StateHash::Compute(registry) == nothing, "withdrawn, the world hashes as it did");

    // A grid published alone folds its own hash and nothing more; a map beside it is one more.
    const NavGrid grid = navfix::RandomGrid(20, 20, 61, 10, 10, 5);
    NavSystem::Publish(registry, name, &grid);
    const uint64_t gridded = StateHash::Compute(registry);
    NavSystem::PublishCostMap(registry, name, &grid.CostMap());
    CHECK_MSG(StateHash::Compute(registry) != gridded, "the map adds to the grid");
    NavSystem::PublishCostMap(registry, name, nullptr);
    CHECK_MSG(StateHash::Compute(registry) == gridded, "and takes itself back");
    NavSystem::Publish(registry, name, nullptr);
}

void runTests() {
    testAFreshMapIsOpenGroundAndOutsideIsWall();
    testAResizeThatCannotBeHeldKeepsTheMap();
    testTheVersionCountsChangesOnly();
    testTheDigestIsThatOfTheCostsHoweverTheyGotThere();
    testTheDigestTellsMapsApart();
    testTheHashFoldsSizeCostsAndVersion();
    testNavGridAnswersAsItDidBeforeItWasAWrapper();
    testNavGridHandsOutItsCostMap();
    testAFieldIsWhatRelaxingEveryEdgeGives();
    testTheFieldRefusesADistanceThatWouldNotFit();
    testOneBigStepAndManySmallOnesAreTheSameField();
    testAHalfBuiltFieldFlowsNowhere();
    testAFieldOfNothingIsCompleteAndUnreachable();
    testTheDirectionGlidesAtTheFieldsAngle();
    testTheDirectionIsNothingWhereFlowIsNothing();
    testTheDirectionNeverLeadsAwayOrIntoAWall();
    testAUnitAnywhereInACellArrivesAndTouchesNoWall();
    testACellDirectionBecomesAWorldDirectionOnEitherPlane();
    testANewRequestIsPendingUntilStepsFinishIt();
    testAKeyIsTheGoalSetAndTheClass();
    testAStaleFieldIsReadWhileItsReplacementIsBuilt();
    testAStartedBuildFinishesOnTheCostsItBeganWith();
    testAnUnstartedBuildTakesTheNewestCosts();
    testAChangingMapBeginsNoSearchForABuildThatWaits();
    testAMapChangedBackCancelsTheRebuild();
    testAMapOfAnotherSizeDropsTheFields();
    testBuildOrderIsTheTickThenTheKey();
    testEvictionDropsTheLeastRecentlyAskedFor();
    testTheHashSeesProgressAndOnlyProgress();
    testTheContributorFoldsWhatIsPublished();
}

} // namespace

TEST_MAIN("test_flowfield", 30)
