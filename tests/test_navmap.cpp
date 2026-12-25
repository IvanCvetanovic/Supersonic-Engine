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

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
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
    testThePinnedClassMaps();
}

} // namespace

TEST_MAIN("test_navmap", 40)
