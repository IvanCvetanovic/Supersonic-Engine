// Nav map features (card HS4): size classes, placement queries, dynamic obstacles and terrain.
//
// Each part is held to an oracle written from its definition, and each oracle to a control that must fail: a chamfer distance by
// every wall cell against the two passes, a sort of every cell against the spiral, a recount of the live footprints against the
// obstacle counts, and the terrain's own triangle normals against the integer slope test. test_nav and test_flowfield hold what
// this card does not change.

#include "TestHarness.hpp"
#include "NavFixtures.hpp"

#include "core/FlowField.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/NavClearance.hpp"
#include "core/NavCostMap.hpp"
#include "core/NavGrid.hpp"
#include "core/NavObstacles.hpp"
#include "core/NavSystem.hpp"
#include "core/StateHash.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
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
                             Seeded{ 1, 9, 2, 50 }, Seeded{ 9, 1, 3, 50 } }) {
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

// --- pins -------------------------------------------------------------------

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
    testThePinnedClassMaps();
}

} // namespace

TEST_MAIN("test_navmap", 40)
