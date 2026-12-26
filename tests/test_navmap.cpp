// Nav map features (card HS4): size classes, placement queries, dynamic obstacles and terrain.
//
// Each part is held to an oracle written from its definition, and each oracle to a control that must fail: a chamfer distance by
// every wall cell against the two passes, a sort of every cell against the spiral, a recount of the live footprints against the
// obstacle counts, and the terrain's own triangle normals against the integer slope test. test_nav and test_flowfield hold what
// this card does not change.

#include "TestHarness.hpp"
#include "NavFixtures.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/FlowField.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/NavClearance.hpp"
#include "core/NavCostMap.hpp"
#include "core/NavGrid.hpp"
#include "core/NavObstacles.hpp"
#include "core/NavSystem.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

using navfix::Fnv;
using navfix::SplitMix64;

// --- the chamfer distance, from its definition ------------------------------

// The least cost of walking from (x, y) to a wall with no walls in the way, ten a straight step and fourteen a diagonal, which for an
// offset is 10 max + 4 min. Every wall cell, and (when `outsideIsWall`) every cell of the ring one past the edge.
uint32_t byEveryWall(const NavCostMap& map, int x, int y, bool outsideIsWall = true) {
    const int width = static_cast<int>(map.Width());
    const int height = static_cast<int>(map.Height());
    uint32_t best = NavCostMap::kUnreachable;
    for (int wy = -1; wy <= height; ++wy) {
        for (int wx = -1; wx <= width; ++wx) {
            const bool outside = wx < 0 || wy < 0 || wx >= width || wy >= height;
            if (outside ? !outsideIsWall : !map.Blocked(static_cast<uint32_t>(wx), static_cast<uint32_t>(wy))) continue;
            const uint32_t dx = static_cast<uint32_t>(wx > x ? wx - x : x - wx);
            const uint32_t dy = static_cast<uint32_t>(wy > y ? wy - y : y - wy);
            best = std::min(best, 10 * std::max(dx, dy) + 4 * std::min(dx, dy));
        }
    }
    return best;
}

// The class map from the definition, with the threshold handed in so a wrong one can be shown to differ.
NavCostMap erodedByDefinition(const NavCostMap& base, uint64_t needed, bool outsideIsWall = true) {
    NavCostMap out;
    out.Resize(base.Width(), base.Height());
    for (uint32_t y = 0; y < base.Height(); ++y) {
        for (uint32_t x = 0; x < base.Width(); ++x) {
            const bool open = !base.Blocked(x, y) &&
                              byEveryWall(base, static_cast<int>(x), static_cast<int>(y), outsideIsWall) > needed;
            out.SetCost(x, y, open ? base.CostAt(x, y) : NavCostMap::kBlocked);
        }
    }
    return out;
}

bool sameCosts(const NavCostMap& a, const NavCostMap& b) {
    return a.Width() == b.Width() && a.Height() == b.Height() && a.Costs() == b.Costs();
}

std::string picture(const NavCostMap& map) {
    std::string out = "\n";
    for (uint32_t y = 0; y < map.Height(); ++y) {
        for (uint32_t x = 0; x < map.Width(); ++x) {
            const NavCostMap::Cost cost = map.CostAt(x, y);
            out += cost == 0 ? '#' : (cost == 1 ? '.' : static_cast<char>('0' + (cost < 10 ? cost : 9)));
        }
        out += '\n';
    }
    return out;
}

NavCostMap openMap(uint32_t width, uint32_t height) {
    NavCostMap map;
    map.Resize(width, height);
    return map;
}

struct Seeded {
    uint32_t width;
    uint32_t height;
    uint64_t seed;
    uint32_t walls;
};

const Seeded kSeeded[] = {
    { 1, 1, 1, 0 },    { 1, 9, 2, 20 },   { 9, 1, 3, 20 },   { 13, 7, 4, 10 },  { 24, 24, 5, 0 },  { 24, 24, 6, 5 },
    { 24, 24, 7, 30 }, { 24, 24, 8, 60 }, { 40, 31, 9, 8 },  { 40, 31, 10, 2 }, { 33, 33, 11, 1 }, { 5, 37, 12, 12 },
};

NavCostMap seeded(const Seeded& s) {
    return navfix::RandomGrid(s.width, s.height, s.seed, s.walls, 30, 9).CostMap();
}

// --- distances --------------------------------------------------------------

void testDistancesOnAnOpenMapCountFromTheEdge() {
    const NavCostMap map = openMap(5, 5);
    const std::vector<uint32_t> d = NavWallDistances(map);
    CHECK(d.size() == 25);
    CHECK_MSG(d[0] == 10 && d[4] == 10 && d[2] == 10 && d[24] == 10, "the outside is wall: the border is one step from it");
    CHECK_MSG(d[6] == 20 && d[8] == 20 && d[18] == 20, "the second ring, a straight step further");
    CHECK_MSG(d[12] == 30, "the middle");
}

void testDistancesAreTenAStraightStepAndFourteenADiagonal() {
    NavCostMap map = openMap(11, 11);
    map.SetCost(5, 5, NavCostMap::kBlocked);
    const std::vector<uint32_t> d = NavWallDistances(map);
    const auto at = [&](int x, int y) { return d[static_cast<size_t>(y) * 11 + x]; };
    CHECK_MSG(at(5, 5) == 0, "the wall itself");
    CHECK_MSG(at(6, 5) == 10 && at(5, 4) == 10 && at(6, 6) == 14 && at(4, 4) == 14, "beside and across");
    CHECK_MSG(at(7, 6) == 24 && at(7, 7) == 28 && at(8, 5) == 30, "a knight's move, two diagonals, three straight");
}

void testDistancesAreWhatEveryWallGives() {
    size_t cells = 0;
    size_t wrong = 0;
    for (const Seeded& s : kSeeded) {
        const NavCostMap map = seeded(s);
        const std::vector<uint32_t> d = NavWallDistances(map);
        CHECK_EQ(d.size(), map.CellCount());
        if (d.size() != map.CellCount()) continue;
        for (uint32_t y = 0; y < map.Height(); ++y) {
            for (uint32_t x = 0; x < map.Width(); ++x) {
                ++cells;
                wrong += d[static_cast<size_t>(y) * map.Width() + x] != byEveryWall(map, static_cast<int>(x), static_cast<int>(y));
            }
        }
    }
    CHECK_MSG(cells > 4000 && wrong == 0, std::to_string(wrong) + " of " + std::to_string(cells) + " cells differ");
}

// --- class maps -------------------------------------------------------------

void testRadiusZeroIsTheBaseItself() {
    NavCostMap map = openMap(8, 6);
    map.SetCost(3, 3, NavCostMap::kBlocked);
    NavClearance clearance;
    CHECK_MSG(&clearance.Map(map, 0) == &map, "no copy: class 0 is the map");
    CHECK_MSG(clearance.Transforms() == 0 && clearance.Erosions() == 0, "and costs nothing");
}

void testRadiusOneKeepsTheThreeByThreeClear() {
    NavCostMap map = openMap(9, 7);
    map.SetCost(4, 3, NavCostMap::kBlocked);
    map.SetCost(1, 1, 5);   // mud: a cell the class can stand on keeps its cost
    NavClearance clearance;
    const NavCostMap& one = clearance.Map(map, 1);
    CHECK_MSG(picture(one) == "\n"
                              "#########\n"
                              "#5......#\n"
                              "#..###..#\n"
                              "#..###..#\n"
                              "#..###..#\n"
                              "#.......#\n"
                              "#########\n",
              "radius 1:" + picture(one));
    CHECK_EQ(clearance.Transforms(), uint64_t{ 1 });
    CHECK_EQ(clearance.Erosions(), uint64_t{ 1 });
}

void testAPassageNeedsTwiceTheRadiusAndOne() {
    // Two rows of wall with a passage of `gap` rows between them, open ground on both sides, long enough that the ends do not matter:
    // a unit of radius r passes from left to right when gap >= 2r + 1, and not otherwise.
    for (uint32_t gap = 1; gap <= 9; ++gap) {
        NavCostMap map = openMap(41, 30);
        for (uint32_t y = 0; y < 30; ++y) {
            if (y >= 10 && y < 10 + gap) continue;
            map.SetCost(20, y, NavCostMap::kBlocked);
        }
        for (uint32_t radius = 0; radius <= 5; ++radius) {
            NavClearance clearance;
            const NavCostMap& classMap = clearance.Map(map, radius);
            FlowField field;
            field.Begin(std::make_shared<const NavCostMap>(classMap), { NavCell{ 35, 15 } });
            field.Step(0xFFFFFFFFu);
            // From the left of the wall, at a row the unit fits on.
            const bool passes = field.DistanceAt(5, 15) != NavCostMap::kUnreachable;
            CHECK_MSG(passes == (gap >= 2 * radius + 1),
                      "gap " + std::to_string(gap) + " radius " + std::to_string(radius) + (passes ? " passes" : " is stopped"));
        }
    }
}

void testClassMapsAreWhatTheDefinitionGives() {
    size_t compared = 0;
    for (const Seeded& s : kSeeded) {
        const NavCostMap map = seeded(s);
        NavClearance clearance;
        for (uint32_t radius : { 1u, 2u, 3u, 5u }) {
            const NavCostMap& made = clearance.Map(map, radius);
            const NavCostMap wanted = erodedByDefinition(map, 10ull * radius + 4);
            CHECK_MSG(sameCosts(made, wanted) && made.Digest() == wanted.Digest(),
                      "seed " + std::to_string(s.seed) + " radius " + std::to_string(radius) + picture(made) + picture(wanted));
            ++compared;
        }
    }
    CHECK_EQ(compared, size_t{ 48 });
}

// CONTROLS: the definition with a threshold a diagonal short, and one that does not count the outside as wall, are not the answer.
void testTheOracleCanTellAWrongClearance() {
    size_t shortThreshold = 0;
    size_t openEdge = 0;
    for (const Seeded& s : kSeeded) {
        const NavCostMap map = seeded(s);
        NavClearance clearance;
        for (uint32_t radius : { 1u, 2u }) {
            const NavCostMap& made = clearance.Map(map, radius);
            shortThreshold += !sameCosts(made, erodedByDefinition(map, 10ull * radius));
            openEdge += !sameCosts(made, erodedByDefinition(map, 10ull * radius + 4, false));
        }
    }
    CHECK_MSG(shortThreshold > 5, "ten per cell without the diagonal's four: " + std::to_string(shortThreshold));
    CHECK_MSG(openEdge > 5, "an edge that is not a wall: " + std::to_string(openEdge));
}

void testAHugeRadiusBlocksEverythingAndDoesNotWrap() {
    const NavCostMap map = openMap(30, 20);
    NavClearance clearance;
    for (uint32_t radius : { 1000u, 429496730u, 0x7FFFFFFFu, 0xFFFFFFFFu }) {
        const NavCostMap& classMap = clearance.Map(map, radius);
        CHECK_MSG(std::all_of(classMap.Costs().begin(), classMap.Costs().end(), [](NavCostMap::Cost c) { return c == 0; }),
                  "radius " + std::to_string(radius) + " fits nowhere");
    }
    NavCostMap unsized;
    CHECK_MSG(clearance.Map(unsized, 3).CellCount() == 0, "an unsized map has no class map to make");
}

// --- the cache of class maps -------------------------------------------------

void testAClassMapIsRemadeOnlyWhenTheBaseChanges() {
    NavCostMap map = openMap(20, 20);
    map.SetCost(10, 10, NavCostMap::kBlocked);
    NavClearance clearance;
    const NavCostMap* one = &clearance.Map(map, 1);
    const NavCostMap* two = &clearance.Map(map, 2);
    CHECK_MSG(clearance.Transforms() == 1 && clearance.Erosions() == 2, "two classes, one transform");
    CHECK_MSG(&clearance.Map(map, 1) == one && &clearance.Map(map, 2) == two && clearance.Erosions() == 2, "asking again makes nothing");

    map.SetCost(10, 10, NavCostMap::kNormal);
    map.SetCost(10, 10, NavCostMap::kBlocked);
    clearance.Map(map, 1);
    CHECK_MSG(clearance.Transforms() == 1 && clearance.Erosions() == 2, "changed and changed back is the same content");

    map.SetCost(3, 3, NavCostMap::kBlocked);
    CHECK_MSG(sameCosts(clearance.Map(map, 1), erodedByDefinition(map, 14)), "a new wall is eroded");
    CHECK_MSG(clearance.Transforms() == 2 && clearance.Erosions() == 3, "one transform and one class, not both");
    CHECK_MSG(sameCosts(clearance.Map(map, 2), erodedByDefinition(map, 24)), "the other class when it is asked for");
    CHECK_MSG(clearance.Transforms() == 2 && clearance.Erosions() == 4, "from the transform already made");

    map.SetCost(3, 3, 7);   // the same walls, another cost
    CHECK_MSG(clearance.Map(map, 1).CostAt(3, 3) == 7, "a changed cost reaches the class map");

    map.Resize(12, 12);
    CHECK_MSG(sameCosts(clearance.Map(map, 1), erodedByDefinition(map, 14)), "a map of another size starts again");

    clearance.Clear();
    CHECK_MSG(clearance.Transforms() == 0 && clearance.Erosions() == 0, "Clear forgets the counts");
    CHECK_MSG(sameCosts(clearance.Map(map, 1), erodedByDefinition(map, 14)) && clearance.Transforms() == 1, "and the maps");
}

// The class's map is what a field cache is keyed and judged by: a change the class cannot see leaves its field current.
void testAFieldCacheSeesOnlyTheChangesOfItsClass() {
    NavCostMap map = openMap(30, 30);
    map.SetCost(15, 15, NavCostMap::kBlocked);
    NavClearance clearance;
    FlowFieldCache cache;
    const std::vector<NavCell> goals{ NavCell{ 25, 25 } };
    cache.Request(map, goals, 0, 0);
    cache.Request(clearance.Map(map, 2), goals, 0, 2);
    cache.Step(0xFFFFFFFFu);
    CHECK(cache.Find(clearance.Map(map, 2), goals, 2).current);

    map.SetCost(16, 15, NavCostMap::kBlocked);   // a second wall cell, hidden inside what class 2 could not stand on anyway
    const FlowFieldCache::Result small = cache.Request(map, goals, 1, 0);
    const FlowFieldCache::Result large = cache.Request(clearance.Map(map, 2), goals, 1, 2);
    CHECK_MSG(small.field && !small.current, "class 0 sees the wall move");
    CHECK_MSG(large.field && !large.current, "so does class 2: its clear area shrank along one side");

    cache.Step(0xFFFFFFFFu);
    map.SetCost(15, 16, 3);   // mud beside the walls: class 2 cannot stand there, so its map is what it was
    CHECK_MSG(!cache.Request(map, goals, 2, 0).current, "class 0 sees the mud");
    CHECK_MSG(cache.Request(clearance.Map(map, 2), goals, 2, 2).current, "class 2 does not: nothing it can stand on changed");
}

// --- placement ----------------------------------------------------------------

// Every cell of the map in the spiral's order around `from`, by the key the header states, so that the walk is held to a sort.
std::vector<NavCell> bySpiralKey(const NavCostMap& map, const NavCell& from, bool cornersFirst = false) {
    std::vector<std::pair<std::vector<int64_t>, NavCell>> keyed;
    for (uint32_t y = 0; y < map.Height(); ++y) {
        for (uint32_t x = 0; x < map.Width(); ++x) {
            const int64_t dx = static_cast<int64_t>(x) - from.x;
            const int64_t dy = static_cast<int64_t>(y) - from.y;
            const int64_t ax = dx < 0 ? -dx : dx;
            const int64_t ay = dy < 0 ? -dy : dy;
            const int64_t ring = std::max(ax, ay);
            const int64_t side = std::min(ax, ay);
            keyed.push_back({ { ring, cornersFirst ? -side : side, dy, dx }, NavCell{ x, y } });
        }
    }
    std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<NavCell> cells;
    for (const auto& entry : keyed) cells.push_back(entry.second);
    return cells;
}

bool firstOpen(const NavCostMap& map, const std::vector<NavCell>& order, const NavCell& from, uint32_t maxRing, NavCell& out) {
    for (const NavCell& cell : order) {
        const int64_t dx = std::abs(static_cast<int64_t>(cell.x) - static_cast<int64_t>(from.x));
        const int64_t dy = std::abs(static_cast<int64_t>(cell.y) - static_cast<int64_t>(from.y));
        if (std::max(dx, dy) > static_cast<int64_t>(maxRing) || map.Blocked(cell.x, cell.y)) continue;
        out = cell;
        return true;
    }
    return false;
}

void testTheNearestFreeCellIsTheFirstOfTheSpiral() {
    NavCostMap map = openMap(7, 7);
    map.Fill(NavCostMap::kBlocked);
    const NavCell from{ 3, 3 };
    NavCell found{ 99, 99 };
    CHECK_MSG(!NavNearestFree(map, from, found) && found.x == 99, "nothing open: false, and the answer is not touched");

    map.SetCost(3, 1, 1);   // ring 2, straight north
    map.SetCost(4, 4, 1);   // ring 1, a corner
    CHECK_MSG(NavNearestFree(map, from, found) && found == (NavCell{ 4, 4 }), "the nearer ring first, a corner included");
    map.SetCost(4, 4, 0);
    for (const NavCell& straight : { NavCell{ 1, 3 }, NavCell{ 5, 3 }, NavCell{ 3, 5 }, NavCell{ 4, 1 }, NavCell{ 5, 4 } }) {
        map.SetCost(straight.x, straight.y, 1);
    }
    CHECK_MSG(NavNearestFree(map, from, found) && found == (NavCell{ 3, 1 }), "in a ring: north, then west, east, south");
    map.SetCost(3, 1, 0);
    CHECK(NavNearestFree(map, from, found) && found == (NavCell{ 1, 3 }));
    map.SetCost(1, 3, 0);
    CHECK(NavNearestFree(map, from, found) && found == (NavCell{ 5, 3 }));
    map.SetCost(5, 3, 0);
    CHECK(NavNearestFree(map, from, found) && found == (NavCell{ 3, 5 }));
    map.SetCost(3, 5, 0);
    CHECK_MSG(NavNearestFree(map, from, found) && found == (NavCell{ 4, 1 }), "then one off the middle, row by row");

    map.SetCost(3, 3, 2);
    CHECK_MSG(NavNearestFree(map, from, found) && found == from, "the cell itself is ring 0");
    map.SetCost(3, 3, 0);
    CHECK_MSG(!NavNearestFree(map, from, found, 0), "no rings but the cell itself");
    CHECK_MSG(!NavNearestFree(map, from, found, 1), "nothing within one ring");
    CHECK_MSG(NavNearestFree(map, from, found, 2) && found == (NavCell{ 4, 1 }), "within two");
    CHECK_MSG(!NavNearestFree(map, NavCell{ 7, 3 }, found) && !NavNearestFree(map, NavCell{ 3, 0xFFFFFFFFu }, found),
              "a start outside the map is refused");
    NavCostMap unsized;
    CHECK_MSG(!NavNearestFree(unsized, NavCell{ 0, 0 }, found), "and an unsized map");
}

void testTheSpiralIsASortOfEveryCell() {
    size_t asked = 0;
    size_t wrong = 0;
    for (const Seeded& s : { Seeded{ 13, 7, 4, 80 }, Seeded{ 24, 24, 7, 92 }, Seeded{ 24, 24, 8, 99 }, Seeded{ 5, 37, 12, 97 },
                             Seeded{ 1, 9, 2, 50 }, Seeded{ 9, 1, 3, 50 },
                             Seeded{ 97, 3, 14, 98 }, Seeded{ 3, 97, 15, 98 } }) {
        const NavCostMap map = seeded(s);
        for (uint32_t y = 0; y < map.Height(); ++y) {
            for (uint32_t x = 0; x < map.Width(); ++x) {
                const NavCell from{ x, y };
                const std::vector<NavCell> order = bySpiralKey(map, from);
                for (const uint32_t rings : { kNavAllRings, 3u }) {
                    NavCell walked{ 99, 99 };
                    NavCell sorted{ 99, 99 };
                    const bool a = NavNearestFree(map, from, walked, rings);
                    const bool b = firstOpen(map, order, from, rings, sorted);
                    ++asked;
                    wrong += a != b || !(walked == sorted);
                }
            }
        }
    }
    CHECK_MSG(asked > 2000 && wrong == 0, std::to_string(wrong) + " of " + std::to_string(asked) + " differ");
}

// A long thin map at the cap is walked in a time that its cells bound, not the square of its length.
void testALongThinMapIsNotWalkedInTheSquareOfItsLength() {
    for (const auto& size : { std::pair<uint32_t, uint32_t>{ 65536, 16 }, std::pair<uint32_t, uint32_t>{ 16, 65536 } }) {
        NavCostMap map = openMap(size.first, size.second);
        map.Fill(NavCostMap::kBlocked);
        const NavCell far{ size.first - 1, size.second - 1 };
        map.SetCost(far.x, far.y, 1);
        NavCell found{ 0, 0 };
        uint64_t looked = 0;
        CHECK(NavNearestFree(map, NavCell{ 0, 0 }, found, kNavAllRings, &looked) && found == far);
        CHECK_MSG(looked <= 8 * map.CellCount(), std::to_string(looked) + " cells asked about of " + std::to_string(map.CellCount()));
        CHECK_MSG(looked >= map.CellCount(), "every cell was: " + std::to_string(looked));
    }
}

// CONTROL: corners before sides is a different answer somewhere, so the walk's order is what the test reads.
void testTheSpiralOracleCanTellAnotherOrder() {
    const NavCostMap map = seeded(Seeded{ 24, 24, 7, 92 });
    size_t differ = 0;
    for (uint32_t y = 0; y < map.Height(); ++y) {
        for (uint32_t x = 0; x < map.Width(); ++x) {
            NavCell walked{ 0, 0 };
            NavCell other{ 0, 0 };
            if (!NavNearestFree(map, NavCell{ x, y }, walked)) continue;
            firstOpen(map, bySpiralKey(map, NavCell{ x, y }, true), NavCell{ x, y }, kNavAllRings, other);
            differ += !(walked == other);
        }
    }
    CHECK_MSG(differ > 10, std::to_string(differ));
}

void testAFootprintFitsOnlyInsideTheMapOnOpenCells() {
    NavCostMap map = openMap(8, 6);
    map.SetCost(3, 2, NavCostMap::kBlocked);
    map.SetCost(6, 4, 5);
    CHECK_MSG(NavCanPlace(map, NavFootprint{ 0, 0, 3, 2 }), "open ground");
    CHECK_MSG(NavCanPlace(map, NavFootprint{ 4, 3, 4, 3 }), "to the last column and row, mud and all");
    CHECK_MSG(!NavCanPlace(map, NavFootprint{ 1, 1, 3, 2 }), "a wall under its far corner");
    CHECK_MSG(!NavCanPlace(map, NavFootprint{ 3, 2, 1, 1 }), "or its only cell");
    CHECK_MSG(!NavCanPlace(map, NavFootprint{ 6, 0, 3, 1 }) && !NavCanPlace(map, NavFootprint{ 0, 5, 1, 2 }), "one past an edge");
    CHECK_MSG(!NavCanPlace(map, NavFootprint{ 0, 0, 0, 1 }) && !NavCanPlace(map, NavFootprint{ 0, 0, 1, 0 }), "an empty one");
    CHECK_MSG(!NavCanPlace(map, NavFootprint{ 0xFFFFFFFFu, 0, 2, 1 }) && !NavCanPlace(map, NavFootprint{ 0, 0, 0xFFFFFFFFu, 1 }),
              "a ghost dragged past the left edge (an underflow) and an absurd size do not wrap round");
    NavCostMap unsized;
    CHECK(!NavCanPlace(unsized, NavFootprint{ 0, 0, 1, 1 }));
}

void testPlacingForAClassKeepsItsMargin() {
    NavCostMap map = openMap(20, 20);
    map.SetCost(10, 10, NavCostMap::kBlocked);
    NavClearance clearance;
    CHECK_MSG(clearance.CanPlace(map, NavFootprint{ 11, 9, 2, 2 }, 0), "beside the wall, for a point");
    CHECK_MSG(!clearance.CanPlace(map, NavFootprint{ 11, 9, 2, 2 }, 1), "but not with a clear cell round it");
    CHECK_MSG(clearance.CanPlace(map, NavFootprint{ 12, 9, 2, 2 }, 1), "one column further, it is");
    CHECK_MSG(!clearance.CanPlace(map, NavFootprint{ 12, 9, 2, 2 }, 2), "and not two");

    // The margin is the definition: every cell farther than the threshold from every wall.
    size_t asked = 0;
    size_t wrong = 0;
    size_t classIgnored = 0;   // the control: asking the base map whatever the class is another answer
    for (const Seeded& s : { Seeded{ 24, 24, 6, 5 }, Seeded{ 40, 31, 10, 2 } }) {
        const NavCostMap seededMap = seeded(s);
        NavClearance cache;
        for (const uint32_t radius : { 0u, 1u, 3u }) {
            for (const NavFootprint& shape : { NavFootprint{ 0, 0, 1, 1 }, NavFootprint{ 0, 0, 2, 3 }, NavFootprint{ 0, 0, 3, 2 } }) {
                for (uint32_t y = 0; y < seededMap.Height(); ++y) {
                    for (uint32_t x = 0; x < seededMap.Width(); ++x) {
                        const NavFootprint fp{ x, y, shape.width, shape.height };
                        bool wanted = x + shape.width <= seededMap.Width() && y + shape.height <= seededMap.Height();
                        for (uint32_t cy = y; wanted && cy < y + shape.height; ++cy) {
                            for (uint32_t cx = x; wanted && cx < x + shape.width; ++cx) {
                                wanted = !seededMap.Blocked(cx, cy) &&
                                         (radius == 0 || byEveryWall(seededMap, static_cast<int>(cx), static_cast<int>(cy)) >
                                                             10ull * radius + 4);
                            }
                        }
                        ++asked;
                        wrong += cache.CanPlace(seededMap, fp, radius) != wanted;
                        classIgnored += NavCanPlace(seededMap, fp) != wanted;
                    }
                }
            }
        }
    }
    CHECK_MSG(asked > 10000 && wrong == 0, std::to_string(wrong) + " of " + std::to_string(asked) + " differ");
    CHECK_MSG(classIgnored > 500, std::to_string(classIgnored));
}

// --- dynamic obstacles -----------------------------------------------------

std::vector<uint32_t> indexes(const std::vector<NavCell>& cells, uint32_t width) {
    std::vector<uint32_t> out;
    for (const NavCell& cell : cells) out.push_back(cell.y * width + cell.x);
    return out;
}

// Two buildings overlapping each other, a wall and some mud.
void testTwoBuildingsComeAndGoAndTheGroundComesBack() {
    NavCostMap map = openMap(8, 6);
    map.SetCost(3, 2, NavCostMap::kBlocked);
    map.SetCost(4, 2, 7);
    const std::string original = picture(map);
    NavObstacles buildings;
    std::vector<NavCell> changed;
    const NavFootprint a{ 2, 1, 3, 2 };   // x 2..4, y 1..2: over the wall and the mud
    const NavFootprint b{ 4, 2, 3, 3 };   // x 4..6, y 2..4: overlapping a at (4, 2)

    CHECK(buildings.Stamp(map, a, &changed));
    CHECK_MSG(indexes(changed, 8) == (std::vector<uint32_t>{ 10, 11, 12, 18, 20 }),
              "the cells that changed, in row order: not the wall at 19");
    CHECK(buildings.Stamp(map, b, &changed));
    CHECK_MSG(indexes(changed, 8) == (std::vector<uint32_t>{ 21, 22, 28, 29, 30, 36, 37, 38 }), "not the overlap");
    CHECK_MSG(picture(map) == "\n"
                              "........\n"
                              "..###...\n"
                              "..#####.\n"
                              "....###.\n"
                              "....###.\n"
                              "........\n",
              picture(map));
    CHECK(buildings.Count() == 2 && buildings.CountAt(4, 2) == 2 && buildings.CountAt(3, 2) == 1 && buildings.CountAt(0, 0) == 0 &&
          buildings.CountAt(99, 2) == 0);

    CHECK(buildings.Unstamp(map, a, &changed));
    CHECK_MSG(indexes(changed, 8) == (std::vector<uint32_t>{ 10, 11, 12, 18 }), "not the wall, not the cell b still covers");
    CHECK_MSG(map.Blocked(4, 2) && map.Blocked(3, 2) && !map.Blocked(2, 2), "b's corner and the wall stay");
    CHECK(buildings.Unstamp(map, b, &changed));
    CHECK_MSG(picture(map) == original && map.CostAt(4, 2) == 7, "the ground is what it was:" + picture(map));
    CHECK_MSG(buildings.Count() == 0 && buildings.CountAt(4, 2) == 0, "nothing stands");
}

void testTheSameFootprintTwiceNeedsTwoUnstamps() {
    NavCostMap map = openMap(5, 5);
    NavObstacles buildings;
    const NavFootprint a{ 1, 1, 2, 2 };
    CHECK(buildings.Stamp(map, a) && buildings.Stamp(map, a));
    CHECK(buildings.Unstamp(map, a));
    CHECK_MSG(map.Blocked(1, 1) && buildings.Count() == 1, "one of two is left");
    CHECK(buildings.Unstamp(map, a));
    CHECK_MSG(!map.Blocked(1, 1) && !buildings.Unstamp(map, a), "and none is left to take");
}

void testWhatCannotBeStampedOrUnstampedChangesNothing() {
    NavCostMap map = openMap(6, 4);
    NavObstacles buildings;
    CHECK(buildings.Stamp(map, NavFootprint{ 1, 1, 2, 2 }));
    const uint64_t version = map.Version();
    const uint64_t hash = buildings.Hash();
    std::vector<NavCell> changed{ NavCell{ 9, 9 } };
    CHECK(!buildings.Stamp(map, NavFootprint{ 0, 0, 0, 2 }, &changed));
    CHECK_MSG(changed.empty(), "a refusal changes no cell");
    CHECK(!buildings.Stamp(map, NavFootprint{ 5, 0, 2, 1 }) && !buildings.Stamp(map, NavFootprint{ 0, 3, 1, 2 }));
    CHECK(!buildings.Stamp(map, NavFootprint{ 0xFFFFFFFFu, 0, 2, 1 }));
    CHECK_MSG(!buildings.Unstamp(map, NavFootprint{ 1, 1, 2, 3 }), "another size");
    CHECK_MSG(!buildings.Unstamp(map, NavFootprint{ 2, 1, 2, 2 }), "another place, though it overlaps");
    CHECK_MSG(!buildings.Unstamp(map, NavFootprint{ 1, 1, 1, 1 }), "a part of it");
    CHECK(map.Version() == version && buildings.Hash() == hash && buildings.Count() == 1);

    NavCostMap other = openMap(5, 4);
    CHECK_MSG(!buildings.Stamp(other, NavFootprint{ 0, 0, 1, 1 }) && !buildings.Unstamp(other, NavFootprint{ 1, 1, 2, 2 }),
              "another map's size while something stands");
    CHECK(other.Costs() == openMap(5, 4).Costs());
    CHECK(buildings.Unstamp(map, NavFootprint{ 1, 1, 2, 2 }));
    CHECK_MSG(buildings.Stamp(other, NavFootprint{ 0, 0, 1, 1 }), "with nothing standing, any map");
}

void testObstaclesStandOnANavGridAndItsFieldIsStale() {
    NavGrid grid;
    CHECK(grid.Resize(12, 8));
    CHECK(grid.Build({ NavGrid::Cell{ 11, 4 } }));
    CHECK(grid.FieldIsCurrent());
    NavObstacles buildings;
    CHECK(buildings.Stamp(grid, NavFootprint{ 5, 0, 1, 7 }));
    CHECK_MSG(!grid.FieldIsCurrent() && grid.Blocked(5, 3), "a wall the field did not see");
    FlowFieldCache cache;
    cache.Request(grid.CostMap(), { NavCell{ 11, 4 } }, 0);
    cache.Step(0xFFFFFFFFu);
    const uint32_t round = cache.Find(grid.CostMap(), { NavCell{ 11, 4 } }).field->DistanceAt(0, 4);
    CHECK(buildings.Unstamp(grid, NavFootprint{ 5, 0, 1, 7 }));
    const FlowFieldCache::Result stale = cache.Request(grid.CostMap(), { NavCell{ 11, 4 } }, 1);
    CHECK_MSG(stale.field && !stale.current, "the cache sees the building go");
    cache.Step(0xFFFFFFFFu);
    CHECK_MSG(cache.Find(grid.CostMap(), { NavCell{ 11, 4 } }).field->DistanceAt(0, 4) < round, "the straight way is shorter");
}

// Seeded stamps and unstamps against a recount of the footprints that stand: the model is the definition.
struct Standing {
    std::vector<NavFootprint> list;
    uint32_t coveredAt(uint32_t x, uint32_t y) const {
        uint32_t n = 0;
        for (const NavFootprint& f : list) n += x >= f.x && x < f.x + f.width && y >= f.y && y < f.y + f.height;
        return n;
    }
};

void testObstaclesAgreeWithARecount() {
    size_t compared = 0;
    size_t wrong = 0;
    size_t controlDiffers = 0;   // a model that puts the ground back at every unstamp, covered or not
    for (const uint64_t seed : { 11ull, 12ull, 13ull, 14ull }) {
        const NavCostMap base = seeded(Seeded{ 14, 11, seed, 12 });
        NavCostMap map = base;
        NavCostMap wrongModel = base;
        NavObstacles buildings;
        Standing standing;
        SplitMix64 rng{ seed * 977 };
        for (int step = 0; step < 120; ++step) {
            std::vector<NavCell> changed;
            const std::vector<NavCostMap::Cost> before = map.Costs();
            if (!standing.list.empty() && rng.below(2) == 0) {
                const size_t which = rng.below(static_cast<uint32_t>(standing.list.size()));
                const NavFootprint gone = standing.list[which];
                standing.list.erase(standing.list.begin() + static_cast<std::ptrdiff_t>(which));
                CHECK(buildings.Unstamp(map, gone, &changed));
                for (uint32_t y = gone.y; y < gone.y + gone.height; ++y) {
                    for (uint32_t x = gone.x; x < gone.x + gone.width; ++x) wrongModel.SetCost(x, y, base.CostAt(x, y));
                }
            } else {
                const NavFootprint put{ rng.below(14), rng.below(11), 1 + rng.below(4), 1 + rng.below(4) };
                const bool inside = put.x + put.width <= 14 && put.y + put.height <= 11;
                CHECK(buildings.Stamp(map, put, &changed) == inside);
                if (inside) {
                    standing.list.push_back(put);
                    for (uint32_t y = put.y; y < put.y + put.height; ++y) {
                        for (uint32_t x = put.x; x < put.x + put.width; ++x) wrongModel.SetCost(x, y, NavCostMap::kBlocked);
                    }
                }
            }
            std::vector<uint32_t> expected;
            for (uint32_t y = 0; y < 11; ++y) {
                for (uint32_t x = 0; x < 14; ++x) {
                    const uint32_t n = standing.coveredAt(x, y);
                    const NavCostMap::Cost want = n > 0 ? NavCostMap::kBlocked : base.CostAt(x, y);
                    ++compared;
                    wrong += map.CostAt(x, y) != want || buildings.CountAt(x, y) != n;
                    if (map.CostAt(x, y) != before[y * 14 + x]) expected.push_back(y * 14 + x);
                }
            }
            wrong += indexes(changed, 14) != expected;
            wrong += buildings.Count() != standing.list.size();
            controlDiffers += !sameCosts(map, wrongModel);
        }
    }
    CHECK_MSG(compared > 50000 && wrong == 0, std::to_string(wrong) + " of " + std::to_string(compared));
    CHECK_MSG(controlDiffers > 20, "restoring under a building still standing is another answer: " + std::to_string(controlDiffers));
}

// Any order of stamping and of taking away: the same map and the same obstacles.
void testTheOrderOfStampsDoesNotShow() {
    const NavCostMap base = seeded(Seeded{ 16, 12, 21, 10 });
    const std::vector<NavFootprint> shapes{ { 1, 1, 4, 3 }, { 3, 2, 3, 3 }, { 8, 8, 2, 2 }, { 0, 9, 5, 2 }, { 3, 2, 3, 3 } };
    std::vector<size_t> order{ 0, 1, 2, 3, 4 };
    NavCostMap first = base;
    NavObstacles firstBuildings;
    for (const NavFootprint& s : shapes) CHECK(firstBuildings.Stamp(first, s));
    SplitMix64 rng{ 5 };
    for (int trial = 0; trial < 30; ++trial) {
        for (size_t i = order.size() - 1; i > 0; --i) std::swap(order[i], order[rng.below(static_cast<uint32_t>(i + 1))]);
        NavCostMap map = base;
        NavObstacles buildings;
        for (size_t i : order) CHECK(buildings.Stamp(map, shapes[i]));
        CHECK(sameCosts(map, first) && buildings.Hash() == firstBuildings.Hash());
        for (size_t i = order.size() - 1; i > 0; --i) std::swap(order[i], order[rng.below(static_cast<uint32_t>(i + 1))]);
        for (size_t i : order) CHECK(buildings.Unstamp(map, shapes[i]));
        CHECK(sameCosts(map, base) && buildings.Hash() == NavObstacles{}.Hash());
    }
}

void testTheHashIsOfWhatAnUnstampWillRead() {
    const auto stamped = [](const std::vector<NavFootprint>& shapes, NavCostMap::Cost under) {
        NavCostMap map = openMap(10, 10);
        map.SetCost(2, 2, under);
        NavObstacles buildings;
        for (const NavFootprint& s : shapes) buildings.Stamp(map, s);
        return buildings.Hash();
    };
    const uint64_t one = stamped({ { 1, 1, 3, 3 } }, 1);
    CHECK_MSG(one != 0 && NavObstacles{}.Hash() != 0, "never zero");
    CHECK_MSG(one != NavObstacles{}.Hash(), "a building shows");
    CHECK_MSG(one != stamped({ { 1, 1, 3, 3 } }, 4), "the same footprints over other ground: it will be put back differently");
    CHECK_MSG(one != stamped({ { 1, 1, 3, 3 }, { 1, 1, 3, 3 } }, 1), "twice is not once");
    // The same cells covered, once each, by other footprints: Unstamp takes different ones.
    CHECK_MSG(stamped({ { 1, 1, 2, 1 }, { 3, 1, 1, 1 } }, 1) != stamped({ { 1, 1, 1, 1 }, { 2, 1, 2, 1 } }, 1),
              "which footprints stand is in it");

    NavCostMap map = openMap(10, 10);
    NavObstacles buildings;
    buildings.Stamp(map, NavFootprint{ 1, 1, 3, 3 });
    buildings.Clear();
    CHECK_MSG(map.Blocked(2, 2) && buildings.Hash() == NavObstacles{}.Hash() && buildings.Count() == 0 && buildings.CountAt(2, 2) == 0,
              "Clear forgets and does not touch the map");
}

void testObstaclesPublishWithTheirGrid() {
    entt::registry registry;
    const std::string name = "test.navmap.buildings";
    CHECK(NavSystem::RegisterContributor(name));
    const uint64_t nothing = StateHash::Compute(registry);
    NavCostMap map = openMap(10, 10);
    NavSystem::PublishCostMap(registry, name, &map);
    const uint64_t mapped = StateHash::Compute(registry);
    NavObstacles buildings;
    NavSystem::PublishObstacles(registry, name, &buildings);
    CHECK(NavSystem::PublishedObstacles(registry, name) == &buildings);
    const uint64_t published = StateHash::Compute(registry);
    CHECK_MSG(published != mapped, "obstacles add to the fold");
    buildings.Stamp(map, NavFootprint{ 1, 1, 2, 2 });
    const uint64_t built = StateHash::Compute(registry);
    CHECK_MSG(built != published, "and a building moves it");
    NavSystem::PublishCostMap(registry, name, nullptr);
    CHECK_MSG(StateHash::Compute(registry) != built && StateHash::Compute(registry) != nothing, "obstacles alone are state too");
    NavSystem::PublishObstacles(registry, name, nullptr);
    CHECK_MSG(StateHash::Compute(registry) == nothing && NavSystem::PublishedObstacles(registry, name) == nullptr,
              "withdrawn, the world hashes as it did");
}

// --- terrain ------------------------------------------------------------------

// A terrain of w x d vertices, one unit apart and centred as the collider is: local x runs from -w/2 to w/2 - 1.
Heightfield makeField(uint32_t w, uint32_t d, const std::function<float(uint32_t, uint32_t)>& height) {
    std::vector<float> heights;
    for (uint32_t z = 0; z < d; ++z) {
        for (uint32_t x = 0; x < w; ++x) heights.push_back(height(x, z));
    }
    Heightfield field;
    CHECK(field.Build(w, d, 4.0f, std::move(heights)));
    return field;
}

// The grid whose cell (i, j) is the terrain's cell (i, j), for a terrain at the origin and unscaled.
NavBounds alignedBounds(uint32_t w, uint32_t d, float cellSize = 1.0f) {
    NavBounds bounds;
    bounds.origin = glm::vec3(-static_cast<float>(w) * 0.5f * cellSize, 0.0f, -static_cast<float>(d) * 0.5f * cellSize);
    bounds.cellSize = cellSize;
    return bounds;
}

NavGrid openGrid(uint32_t width, uint32_t height) {
    NavGrid grid;
    CHECK(grid.Resize(width, height));
    return grid;
}

uint32_t blockedCells(const NavGrid& grid) {
    return static_cast<uint32_t>(std::count(grid.CostMap().Costs().begin(), grid.CostMap().Costs().end(), 0));
}

uint32_t stampFresh(const Heightfield& field, const NavBounds& bounds, uint32_t width, uint32_t height,
                    const NavTerrainOptions& options, const glm::mat4& world = glm::mat4(1.0f), NavGrid* out = nullptr) {
    NavGrid grid = openGrid(width, height);
    const uint32_t blocked = NavSystem::StampHeightfield(bounds, field, world, grid, options);
    CHECK_EQ(blocked, blockedCells(grid));
    if (out) *out = std::move(grid);
    return blocked;
}

NavTerrainOptions slopeLimit(uint32_t thousandths) {
    NavTerrainOptions options;
    options.slopeLimitThousandths = thousandths;
    return options;
}

NavTerrainOptions waterAt(int32_t mm) {
    NavTerrainOptions options;
    options.waterLevelMm = mm;
    return options;
}

void testFlatGroundAndWater() {
    const Heightfield flat = makeField(9, 7, [](uint32_t, uint32_t) { return 0.0f; });
    const NavBounds bounds = alignedBounds(9, 7);
    CHECK_MSG(stampFresh(flat, bounds, 8, 6, NavTerrainOptions{}) == 0, "nothing is too steep or wet by default");
    CHECK_MSG(stampFresh(flat, bounds, 8, 6, slopeLimit(0)) == 0, "flat ground is walkable with no slope allowed");
    CHECK_MSG(stampFresh(flat, bounds, 8, 6, waterAt(0)) == 0, "at the water level is not below it");
    CHECK_MSG(stampFresh(flat, bounds, 8, 6, waterAt(1)) == 48, "a millimetre under, everywhere");
    NavGrid grid = openGrid(8, 6);
    CHECK(NavSystem::StampHeightfield(bounds, flat, glm::mat4(1.0f), grid, waterAt(1)) == 48);
    CHECK_MSG(NavSystem::StampHeightfield(bounds, flat, glm::mat4(1.0f), grid, waterAt(1)) == 0, "a wall is not blocked again");
}

void testABasinBlocksTheCellsThatReachIntoTheWater() {
    // One vertex at -1 m: the four cells that meet there, and no other.
    const Heightfield dip = makeField(7, 7, [](uint32_t x, uint32_t z) { return x == 3 && z == 2 ? -1.0f : 0.0f; });
    NavGrid grid = openGrid(6, 6);
    CHECK(NavSystem::StampHeightfield(alignedBounds(7, 7), dip, glm::mat4(1.0f), grid, waterAt(-500)) == 4);
    CHECK_MSG(grid.Blocked(2, 1) && grid.Blocked(3, 1) && grid.Blocked(2, 2) && grid.Blocked(3, 2),
              "the cells around vertex (3, 2):" + picture(grid.CostMap()));
}

void testTheSlopeLimitIsExactAndOfTheGradient() {
    // A ramp rising half a metre a metre in x: the slope is 0.5.
    const Heightfield ramp = makeField(9, 9, [](uint32_t x, uint32_t) { return 0.5f * static_cast<float>(x); });
    const NavBounds bounds = alignedBounds(9, 9);
    CHECK_MSG(stampFresh(ramp, bounds, 8, 8, slopeLimit(500)) == 0, "at the limit it can be walked");
    CHECK_MSG(stampFresh(ramp, bounds, 8, 8, slopeLimit(499)) == 64, "a thousandth steeper than allowed cannot");

    // 0.3 along x and 0.4 along z is 0.5 up the gradient, though no edge is steeper than 0.4.
    const Heightfield tilt = makeField(9, 9, [](uint32_t x, uint32_t z) {
        return 0.3f * static_cast<float>(x) + 0.4f * static_cast<float>(z);
    });
    CHECK(stampFresh(tilt, bounds, 8, 8, slopeLimit(500)) == 0);
    CHECK(stampFresh(tilt, bounds, 8, 8, slopeLimit(499)) == 64);
    CHECK_MSG(stampFresh(tilt, bounds, 8, 8, slopeLimit(450)) == 64, "a rule by the steepest edge would let it pass");
}

void testHeightsAreWholeMillimetres() {
    const auto ramp = [](float rise) {
        return makeField(2, 2, [rise](uint32_t x, uint32_t) { return x == 1 ? rise : 0.0f; });
    };
    const NavBounds bounds = alignedBounds(2, 2);
    CHECK_MSG(stampFresh(ramp(0.9996f), bounds, 1, 1, slopeLimit(999)) == 1, "0.9996 m is 1000 mm");
    CHECK_MSG(stampFresh(ramp(0.9994f), bounds, 1, 1, slopeLimit(999)) == 0, "0.9994 m is 999 mm");
    const auto level = [](float h) { return makeField(2, 2, [h](uint32_t, uint32_t) { return h; }); };
    CHECK_MSG(stampFresh(level(-0.0004f), bounds, 1, 1, waterAt(0)) == 0, "-0.4 mm is 0");
    CHECK_MSG(stampFresh(level(-0.0006f), bounds, 1, 1, waterAt(0)) == 1, "-0.6 mm is -1");

    // Rises and limits at the far end of what the integers hold: exact still.
    const Heightfield cliff = makeField(2, 2, [](uint32_t x, uint32_t) { return x == 1 ? 1.0e20f : -1.0e20f; });
    CHECK_MSG(stampFresh(cliff, bounds, 1, 1, slopeLimit(1999999999u)) == 1, "clamped to 2,000,000 m over 1 m");
    CHECK_MSG(stampFresh(cliff, bounds, 1, 1, slopeLimit(2000000000u)) == 0, "exactly that steep");
    CHECK_MSG(stampFresh(cliff, bounds, 1, 1, slopeLimit(0xFFFFFFFEu)) == 0, "and the largest limit");
}

void testATerrainThatIsMovedAndScaled() {
    const Heightfield dip = makeField(5, 5, [](uint32_t x, uint32_t z) { return x == 2 && z == 2 ? -1.0f : 0.0f; });
    glm::mat4 world(1.0f);
    world[0][0] = 2.0f;
    world[1][1] = 2.0f;
    world[2][2] = 2.0f;
    world[3] = glm::vec4(10.0f, 5.0f, -3.0f, 1.0f);
    NavBounds bounds = alignedBounds(5, 5, 2.0f);
    bounds.origin += glm::vec3(10.0f, 0.0f, -3.0f);
    CHECK_MSG(stampFresh(dip, bounds, 4, 4, waterAt(3000), world) == 0, "the dip is at 5 - 2 = 3 m: not below 3000");
    NavGrid grid = openGrid(4, 4);
    CHECK(NavSystem::StampHeightfield(bounds, dip, world, grid, waterAt(3001)) == 4);
    CHECK(grid.Blocked(1, 1) && grid.Blocked(2, 1) && grid.Blocked(1, 2) && grid.Blocked(2, 2));
    CHECK_MSG(stampFresh(dip, bounds, 4, 4, slopeLimit(999), world) > 0 && stampFresh(dip, bounds, 4, 4, slopeLimit(1415), world) == 0,
              "a uniform scale does not change the slope");
}

void testATurnedTerrain() {
    // A quarter turn: local x goes to world -z and local z to world x. One dip at local vertex (0, 0).
    const Heightfield dip = makeField(5, 3, [](uint32_t x, uint32_t z) { return x == 0 && z == 0 ? -1.0f : 0.0f; });
    glm::mat4 turned(1.0f);
    turned[0] = glm::vec4(0.0f, 0.0f, -1.0f, 0.0f);
    turned[2] = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
    NavBounds bounds;
    bounds.origin = glm::vec3(-1.5f, 0.0f, -1.5f);
    NavGrid grid = openGrid(2, 4);
    CHECK_EQ(NavSystem::StampHeightfield(bounds, dip, turned, grid, waterAt(-500)), 1u);
    CHECK_MSG(grid.Blocked(0, 3), "local (-2.5, -1.5) is world x -1.5, z 2.5:" + picture(grid.CostMap()));
}

// A quarter turn made with sines and cosines is not exact, and the terrain's edge must not fall off it for a few hundred-millionths.
void testATerrainTurnedWithSinesKeepsItsEdge() {
    const Heightfield flat = makeField(9, 9, [](uint32_t, uint32_t) { return 0.0f; });
    const NavBounds bounds = alignedBounds(9, 9);
    for (const float degrees : { 90.0f, 180.0f, 270.0f }) {
        const glm::mat4 turned = glm::rotate(glm::mat4(1.0f), glm::radians(degrees), glm::vec3(0.0f, 1.0f, 0.0f));
        NavBounds where = bounds;
        // The turned footprint: local x runs -4.5 to 3.5, so after a quarter turn z runs -3.5 to 4.5, and so on.
        const glm::vec3 a(turned * glm::vec4(-4.5f, 0.0f, -4.5f, 1.0f));
        const glm::vec3 b(turned * glm::vec4(3.5f, 0.0f, 3.5f, 1.0f));
        where.origin = glm::vec3(std::floor(std::min(a.x, b.x) * 2.0f + 0.5f) / 2.0f, 0.0f,
                                 std::floor(std::min(a.z, b.z) * 2.0f + 0.5f) / 2.0f);
        NavGrid grid = openGrid(8, 8);
        CHECK_MSG(NavSystem::StampHeightfield(where, flat, turned, grid, waterAt(1)) == 64,
                  std::to_string(static_cast<int>(degrees)) + " degrees:" + picture(grid.CostMap()));
    }
}

void testATiltedTerrainIsRefused() {
    const Heightfield flat = makeField(5, 5, [](uint32_t, uint32_t) { return 0.0f; });
    const float c = std::cos(0.17f);
    const float s = std::sin(0.17f);
    glm::mat4 tilted(1.0f);
    tilted[1] = glm::vec4(0.0f, c, s, 0.0f);
    tilted[2] = glm::vec4(0.0f, -s, c, 0.0f);
    CHECK_MSG(stampFresh(flat, alignedBounds(5, 5), 4, 4, waterAt(100000), tilted) == 0, "not an upright ground");
    glm::mat4 mirrored(1.0f);
    mirrored[1][1] = -1.0f;
    CHECK(stampFresh(flat, alignedBounds(5, 5), 4, 4, waterAt(100000), mirrored) == 0);
    // Mirrored in the ground plane the columns are still level and square to one another, and the surface is another one.
    for (const glm::vec3 scale : { glm::vec3(-1.0f, 1.0f, 1.0f), glm::vec3(1.0f, 1.0f, -1.0f) }) {
        const glm::mat4 across = glm::scale(glm::mat4(1.0f), scale);
        CHECK_MSG(stampFresh(flat, alignedBounds(5, 5), 4, 4, waterAt(100000), across) == 0,
                  "mirrored by " + std::to_string(scale.x) + ", " + std::to_string(scale.z));
    }
    // Both at once is half a turn and no mirror.
    NavBounds turned = alignedBounds(5, 5);
    turned.origin = glm::vec3(-1.5f, 0.0f, -1.5f);
    CHECK_MSG(stampFresh(flat, turned, 4, 4, waterAt(100000), glm::scale(glm::mat4(1.0f), glm::vec3(-1.0f, 1.0f, -1.0f))) == 16,
              "half a turn is upright ground");
    NavBounds flat2d = alignedBounds(5, 5);
    flat2d.plane = NavBounds::Plane::XY;
    CHECK_MSG(stampFresh(flat, flat2d, 4, 4, waterAt(100000)) == 0, "an XY grid has no ground");
    NavBounds nothing = alignedBounds(5, 5);
    nothing.cellSize = 0.0f;
    CHECK(stampFresh(flat, nothing, 4, 4, waterAt(100000)) == 0);
}

void testCellsOffTheTerrainAreLeftAlone() {
    const Heightfield flat = makeField(3, 3, [](uint32_t, uint32_t) { return 0.0f; });
    NavBounds bounds;
    bounds.origin = glm::vec3(-3.5f, 0.0f, -3.5f);
    NavGrid grid = openGrid(6, 6);
    CHECK_MSG(NavSystem::StampHeightfield(bounds, flat, glm::mat4(1.0f), grid, waterAt(10000)) == 4,
              "only the four cells on it, not the ones touching its edge:" + picture(grid.CostMap()));
    CHECK(grid.Blocked(2, 2) && grid.Blocked(3, 2) && grid.Blocked(2, 3) && grid.Blocked(3, 3));

    // Half a cell out: a half-covered cell has no whole square at one sample a side, and has two at two.
    bounds.origin = glm::vec3(-3.0f, 0.0f, -3.0f);
    NavGrid one = openGrid(6, 6);
    CHECK_EQ(NavSystem::StampHeightfield(bounds, flat, glm::mat4(1.0f), one, waterAt(10000)), 1u);
    NavTerrainOptions two = waterAt(10000);
    two.samplesPerCell = 2;
    NavGrid halves = openGrid(6, 6);
    CHECK_EQ(NavSystem::StampHeightfield(bounds, flat, glm::mat4(1.0f), halves, two), 9u);
}

void testEnoughSamplesAreTakenNotToStepOverTheGround() {
    // A narrow trench one vertex wide, read by cells four units across.
    const Heightfield trench = makeField(17, 5, [](uint32_t x, uint32_t) { return x == 2 ? -1.0f : 0.0f; });
    NavBounds bounds;
    bounds.origin = glm::vec3(-8.5f, 0.0f, -2.5f);
    bounds.cellSize = 4.0f;
    NavGrid grid = openGrid(4, 1);
    CHECK_EQ(NavSystem::StampHeightfield(bounds, trench, glm::mat4(1.0f), grid, waterAt(-500)), 1u);
    CHECK(grid.Blocked(0, 0));
    NavTerrainOptions coarse = waterAt(-500);
    coarse.samplesPerCell = 1;
    CHECK_MSG(stampFresh(trench, bounds, 4, 1, coarse) == 0, "one square a cell steps over it: the control");
    NavTerrainOptions huge = waterAt(-500);
    huge.samplesPerCell = 100000;
    CHECK_MSG(stampFresh(trench, bounds, 4, 1, huge) == 1, "capped at sixteen, which is still enough here");
}

// The lattice a cell is read in is anchored at the nav grid and the terrain's samples at the terrain: with an offset between the
// two, no lattice point may fall on a sample. The samples are not stepped over for that.
void testASampleBetweenTheLatticePointsIsNotSteppedOver() {
    const Heightfield pit = makeField(9, 9, [](uint32_t x, uint32_t z) { return x == 4 && z == 4 ? -10.0f : 0.0f; });
    const auto at = [&](float origin, const NavTerrainOptions& options, NavGrid* out = nullptr) {
        NavBounds bounds;
        bounds.origin = glm::vec3(origin, 0.0f, origin);
        return stampFresh(pit, bounds, 8, 8, options, glm::mat4(1.0f), out);
    };
    CHECK_MSG(at(-4.5f, waterAt(-6000)) == 4, "lined up, the four cells that meet at the pit");
    // The pit is at local (-0.5, -0.5), in the middle of a cell half a unit off.
    NavGrid middle;
    CHECK_MSG(at(-4.0f, waterAt(-6000), &middle) == 1 && middle.Blocked(3, 3), "the one cell that holds it:" + picture(middle.CostMap()));
    // A quarter off: below -6 m reaches 0.4 around the pit, into the cell and two of its neighbours, not the diagonal one.
    NavGrid quarter;
    CHECK_MSG(at(-4.25f, waterAt(-6000), &quarter) == 3 && quarter.Blocked(3, 3) && quarter.Blocked(4, 3) && quarter.Blocked(3, 4),
              "the cells with ground under the water:" + picture(quarter.CostMap()));
    CHECK_MSG(at(-4.5f, slopeLimit(8000)) == 4, "the walls rise ten in one");
    CHECK_MSG(at(-4.0f, slopeLimit(8000)) == 7, "every cell that holds some of a wall");
    NavTerrainOptions coarse = waterAt(-6000);
    coarse.samplesPerCell = 1;
    CHECK_MSG(at(-4.0f, coarse) == 0, "a caller who asks for one square a cell gets it: the control");
    CHECK_MSG(at(-4.0f, waterAt(-9000)) == 1, "the sample itself is below -9 m");
    NavTerrainOptions thirds = waterAt(-9000);
    thirds.samplesPerCell = 3;
    CHECK_MSG(at(-4.0f, thirds) == 0, "and a caller who asks for three gets three, which step over it");
}

// The oracle: what the solver collides under a cell that is wholly on the terrain, read point by point through HeightAt and
// TriangleAt, on any offset between the two grids, any cell size and the four quarter turns.
void testACellOnTheTerrainIsJudgedByWhatTheSolverCollides() {
    struct Turn {
        glm::vec3 x, z;   // where the local x and z axes point
    };
    const Turn turns[] = { { { 1, 0, 0 }, { 0, 0, 1 } }, { { 0, 0, -1 }, { 1, 0, 0 } }, { { -1, 0, 0 }, { 0, 0, -1 } },
                           { { 0, 0, 1 }, { -1, 0, 0 } } };
    constexpr float kLimit = 1.5f;     // gradients of heights 0, -1 and -2 are 0, 1, 1.41, 2, 2.24 and 2.83
    constexpr float kWater = -1.1f;    // and no point at a quarter of a unit is within 0.1 of it
    uint32_t compared = 0;
    uint32_t wrong = 0;
    uint32_t stopped = 0;
    uint32_t missed = 0;       // points the oracle asked about and found no terrain under
    std::string first;
    SplitMix64 rng{ 77 };
    for (int run = 0; run < 96; ++run) {
        const Heightfield field = makeField(11, 9, [&rng](uint32_t, uint32_t) {
            const uint32_t draw = static_cast<uint32_t>(rng.below(12));
            return draw == 0 ? -2.0f : draw == 1 ? -1.0f : 0.0f;
        });
        const Turn& turn = turns[run % 4];
        const float cellSize = run % 3 == 0 ? 1.0f : run % 3 == 1 ? 1.5f : 2.5f;
        const bool slopes = run % 2 == 0;
        glm::mat4 world(1.0f);
        world[0] = glm::vec4(turn.x, 0.0f);
        world[2] = glm::vec4(turn.z, 0.0f);
        // Every other set of four turned with sines and cosines, which are not exact: an edge met within a float is still met.
        if (run % 8 >= 4) {
            world = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f * static_cast<float>(run % 4)), glm::vec3(0.0f, 1.0f, 0.0f));
        }
        NavBounds bounds;
        bounds.cellSize = cellSize;
        // z drawn first: see tools/draw_order.py.
        const float originZ = -8.0f + 0.25f * static_cast<float>(rng.below(8));
        bounds.origin = glm::vec3(-8.0f + 0.25f * static_cast<float>(rng.below(8)), 0.0f, originZ);
        NavGrid grid = openGrid(12, 12);
        NavSystem::StampHeightfield(bounds, field, world, grid, slopes ? slopeLimit(1500) : waterAt(-1100));

        const auto local = [&](float wx, float wz) {
            const glm::vec3 p(wx, 0.0f, wz);
            return glm::vec2(glm::dot(p, turn.x), glm::dot(p, turn.z));
        };
        for (uint32_t y = 0; y < 12; ++y) {
            for (uint32_t x = 0; x < 12; ++x) {
                const float x0 = bounds.origin.x + static_cast<float>(x) * cellSize;
                const float z0 = bounds.origin.z + static_cast<float>(y) * cellSize;
                const glm::vec2 a = local(x0, z0);
                const glm::vec2 b = local(x0 + cellSize, z0 + cellSize);
                if (std::min(a.x, b.x) < -5.5f || std::max(a.x, b.x) > 4.5f || std::min(a.y, b.y) < -4.5f ||
                    std::max(a.y, b.y) > 3.5f) {
                    continue;   // not wholly on the terrain
                }
                bool wanted = false;
                if (slopes) {
                    // Inside every piece of the cell: sixteenths of a unit, off every terrain edge.
                    for (float dz = 0.023f; dz < cellSize; dz += 0.0625f) {
                        for (float dx = 0.037f; dx < cellSize; dx += 0.0625f) {
                            const glm::vec2 p = local(x0 + dx, z0 + dz);
                            glm::vec3 corners[3];
                            glm::vec3 normal(0.0f, 1.0f, 0.0f);
                            missed += !field.TriangleAt(p.x, p.y, corners, normal);
                            wanted = wanted || std::hypot(normal.x, normal.z) / normal.y > kLimit;
                        }
                    }
                } else {
                    // The lowest point of the cell is a terrain vertex or a crossing with its edge, all on quarters.
                    const int quarters = static_cast<int>(cellSize * 4.0f + 0.5f);
                    for (int j = 0; j <= quarters; ++j) {
                        for (int i = 0; i <= quarters; ++i) {
                            const glm::vec2 p = local(x0 + std::clamp(0.25f * static_cast<float>(i), 0.001f, cellSize - 0.001f),
                                                      z0 + std::clamp(0.25f * static_cast<float>(j), 0.001f, cellSize - 0.001f));
                            float height = 0.0f;
                            missed += !field.HeightAt(p.x, p.y, height);
                            wanted = wanted || height < kWater;
                        }
                    }
                }
                ++compared;
                stopped += wanted;
                if (grid.Blocked(x, y) != wanted) {
                    if (wrong == 0) {
                        first = "run " + std::to_string(run) + " cell " + std::to_string(x) + ", " + std::to_string(y) +
                                (wanted ? " is open" : " is blocked") + picture(grid.CostMap());
                    }
                    ++wrong;
                }
            }
        }
    }
    CHECK_EQ(missed, 0u);
    CHECK_MSG(compared > 2000 && stopped > 200 && stopped + 200 < compared,
              "a mix of both: " + std::to_string(stopped) + " of " + std::to_string(compared));
    CHECK_MSG(wrong == 0, std::to_string(wrong) + " of " + std::to_string(compared) + " differ, first " + first);
}

// The normals of the terrain's own triangles, as the solver gives them, at each nav cell of an aligned grid.
struct ByNormals {
    uint32_t blocked{0};
    uint32_t ties{0};
    std::vector<uint8_t> cells;
};

ByNormals byNormals(const Heightfield& field, uint32_t width, uint32_t height, double limit, bool steepestEdge = false) {
    ByNormals out;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            bool steep = false;
            const float x0 = static_cast<float>(x) - static_cast<float>(field.width()) * 0.5f;
            const float z0 = static_cast<float>(y) - static_cast<float>(field.depth()) * 0.5f;
            for (const glm::vec2 centroid : { glm::vec2(x0 + 0.25f, z0 + 0.25f), glm::vec2(x0 + 0.75f, z0 + 0.75f) }) {
                glm::vec3 corners[3];
                glm::vec3 normal(0.0f);
                CHECK(field.TriangleAt(centroid.x, centroid.y, corners, normal));
                double slope = std::sqrt(static_cast<double>(normal.x) * normal.x + static_cast<double>(normal.z) * normal.z) /
                               std::fabs(static_cast<double>(normal.y));
                if (steepestEdge) {
                    slope = 0.0;
                    for (int e = 0; e < 3; ++e) {
                        const glm::vec3 edge = corners[(e + 1) % 3] - corners[e];
                        const double run = std::sqrt(static_cast<double>(edge.x) * edge.x + static_cast<double>(edge.z) * edge.z);
                        if (run < 1.2) slope = std::max(slope, std::fabs(static_cast<double>(edge.y)) / run);
                    }
                }
                out.ties += std::fabs(slope - limit) < 1e-3;
                steep = steep || slope > limit;
            }
            out.cells.push_back(steep ? 0 : 1);
            out.blocked += steep;
        }
    }
    return out;
}

void testTheSlopeTestAgreesWithTheTerrainsNormals() {
    uint32_t compared = 0;
    uint32_t wrong = 0;
    uint32_t edgeRuleDiffers = 0;
    for (const uint64_t seed : { 31ull, 32ull, 33ull, 34ull }) {
        SplitMix64 rng{ seed };
        const Heightfield field = makeField(20, 17, [&rng](uint32_t, uint32_t) { return 0.125f * static_cast<float>(rng.below(9)); });
        for (const uint32_t limit : { 110u, 333u, 610u, 905u }) {
            NavGrid grid = openGrid(19, 16);
            NavSystem::StampHeightfield(alignedBounds(20, 17), field, glm::mat4(1.0f), grid, slopeLimit(limit));
            const ByNormals wanted = byNormals(field, 19, 16, limit / 1000.0);
            const ByNormals edges = byNormals(field, 19, 16, limit / 1000.0, true);
            CHECK_MSG(wanted.ties == 0, "a slope on the limit would make the oracle a guess: " + std::to_string(wanted.ties));
            for (uint32_t y = 0; y < 16; ++y) {
                for (uint32_t x = 0; x < 19; ++x) {
                    ++compared;
                    wrong += grid.Blocked(x, y) != (wanted.cells[y * 19 + x] == 0);
                    edgeRuleDiffers += grid.Blocked(x, y) != (edges.cells[y * 19 + x] == 0);
                }
            }
        }
    }
    CHECK_MSG(compared == 4864 && wrong == 0, std::to_string(wrong) + " of " + std::to_string(compared));
    CHECK_MSG(edgeRuleDiffers > 100, "the edge rule is another answer: " + std::to_string(edgeRuleDiffers));
}

void testTheRegistryStampsWhatTheSolverWouldCollide() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    HeightfieldColliderComponent collider;
    collider.width = 17;
    collider.depth = 13;
    collider.heightScale = 3.0f;
    registry.emplace<HeightfieldColliderComponent>(ground, collider);
    TransformComponent transform;
    transform.position = glm::vec3(4.0f, 1.0f, -2.0f);
    registry.emplace<TransformComponent>(ground, transform);
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds = alignedBounds(17, 13);
    bounds.origin += glm::vec3(4.0f, 0.0f, -2.0f);
    NavTerrainOptions options = slopeLimit(250);
    options.waterLevelMm = 1000;
    NavGrid byRegistry = openGrid(16, 12);
    const uint32_t blocked = NavSystem::StampHeightfields(registry, bounds, byRegistry, options);
    CHECK_MSG(blocked > 0 && blocked < 16 * 12, "some ground is steep or wet and some is not: " + std::to_string(blocked));

    const Heightfield* read = HeightfieldCache::For(registry).Read(registry.get<HeightfieldColliderComponent>(ground));
    CHECK(read != nullptr);
    if (read) {
        NavGrid direct = openGrid(16, 12);
        NavSystem::StampHeightfield(bounds, *read, registry.get<WorldTransformComponent>(ground).matrix, direct, options);
        CHECK(sameCosts(byRegistry.CostMap(), direct.CostMap()));
    }

    const auto stamps = [&](const NavTerrainOptions& asked) {
        NavGrid grid = openGrid(16, 12);
        return NavSystem::StampHeightfields(registry, bounds, grid, asked);
    };
    registry.get<HeightfieldColliderComponent>(ground).isTrigger = true;
    CHECK_MSG(stamps(options) == 0, "a trigger is not ground");
    registry.get<HeightfieldColliderComponent>(ground).isTrigger = false;
    NavTerrainOptions otherLayer = options;
    otherLayer.layerMask = ~registry.get<HeightfieldColliderComponent>(ground).layer;
    CHECK(stamps(otherLayer) == 0);
    Activation::SetActive(registry, ground, false);
    CHECK_MSG(stamps(options) == 0, "switched off is not there");
    Activation::SetActive(registry, ground, true);
    registry.emplace<BoxColliderComponent>(ground);
    CHECK_MSG(stamps(options) == 0, "the solver collides an entity with a box as a box");
    registry.remove<BoxColliderComponent>(ground);
    CHECK_EQ(stamps(options), blocked);
}

// --- pins -------------------------------------------------------------------

void testThePinnedTerrain() {
    Fnv fold;
    for (const uint64_t seed : { 41ull, 42ull }) {
        SplitMix64 rng{ seed };
        const Heightfield field = makeField(33, 29, [&rng](uint32_t, uint32_t) { return 0.0625f * static_cast<float>(rng.below(21)); });
        NavTerrainOptions options = slopeLimit(700);
        options.waterLevelMm = 250;
        NavGrid grid = openGrid(32, 28);
        const uint32_t blocked = NavSystem::StampHeightfield(alignedBounds(33, 29), field, glm::mat4(1.0f), grid, options);
        CHECK_MSG(blocked > 50 && blocked < 32 * 28 - 50, "a pin of a mixed map says more: " + std::to_string(blocked));
        fold.u32(blocked);
        for (const NavCostMap::Cost cost : grid.CostMap().Costs()) fold.u32(cost);
    }
    CHECK_MSG(fold.hash == 4840626328574191645ull, "terrain folds " + std::to_string(fold.hash));
}

void testThePinnedClassMaps() {
    Fnv fold;
    for (const Seeded& s : kSeeded) {
        const NavCostMap map = seeded(s);
        NavClearance clearance;
        for (uint32_t radius : { 1u, 2u, 3u, 5u }) {
            const NavCostMap& made = clearance.Map(map, radius);
            fold.u32(radius);
            for (const NavCostMap::Cost cost : made.Costs()) fold.u32(cost);
        }
    }
    CHECK_MSG(fold.hash == 13752641732286126303ull, "class maps fold " + std::to_string(fold.hash));
}

void runTests() {
    testDistancesOnAnOpenMapCountFromTheEdge();
    testDistancesAreTenAStraightStepAndFourteenADiagonal();
    testDistancesAreWhatEveryWallGives();
    testRadiusZeroIsTheBaseItself();
    testRadiusOneKeepsTheThreeByThreeClear();
    testAPassageNeedsTwiceTheRadiusAndOne();
    testClassMapsAreWhatTheDefinitionGives();
    testTheOracleCanTellAWrongClearance();
    testAHugeRadiusBlocksEverythingAndDoesNotWrap();
    testAClassMapIsRemadeOnlyWhenTheBaseChanges();
    testAFieldCacheSeesOnlyTheChangesOfItsClass();
    testTheNearestFreeCellIsTheFirstOfTheSpiral();
    testTheSpiralIsASortOfEveryCell();
    testALongThinMapIsNotWalkedInTheSquareOfItsLength();
    testTheSpiralOracleCanTellAnotherOrder();
    testAFootprintFitsOnlyInsideTheMapOnOpenCells();
    testPlacingForAClassKeepsItsMargin();
    testTwoBuildingsComeAndGoAndTheGroundComesBack();
    testTheSameFootprintTwiceNeedsTwoUnstamps();
    testWhatCannotBeStampedOrUnstampedChangesNothing();
    testObstaclesStandOnANavGridAndItsFieldIsStale();
    testObstaclesAgreeWithARecount();
    testTheOrderOfStampsDoesNotShow();
    testTheHashIsOfWhatAnUnstampWillRead();
    testObstaclesPublishWithTheirGrid();
    testFlatGroundAndWater();
    testABasinBlocksTheCellsThatReachIntoTheWater();
    testTheSlopeLimitIsExactAndOfTheGradient();
    testHeightsAreWholeMillimetres();
    testATerrainThatIsMovedAndScaled();
    testATurnedTerrain();
    testATerrainTurnedWithSinesKeepsItsEdge();
    testATiltedTerrainIsRefused();
    testCellsOffTheTerrainAreLeftAlone();
    testEnoughSamplesAreTakenNotToStepOverTheGround();
    testASampleBetweenTheLatticePointsIsNotSteppedOver();
    testACellOnTheTerrainIsJudgedByWhatTheSolverCollides();
    testTheSlopeTestAgreesWithTheTerrainsNormals();
    testTheRegistryStampsWhatTheSolverWouldCollide();
    testThePinnedClassMaps();
    testThePinnedTerrain();
}

} // namespace

TEST_MAIN("test_navmap", 40)
