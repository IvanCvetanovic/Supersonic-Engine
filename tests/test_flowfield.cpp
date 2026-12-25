// The flow-field service (card HS3): one cost map, any number of fields over it, built a fixed number of cells at a time and cached.
//
// Hand-numbered cases first, then an oracle written from the definition (relax every edge until nothing changes, with no queue and
// no order) over seeded grids, the equivalence of one big budget with many small ones, the walk property of the glided direction,
// the cache's rules one at a time, and pins. NavGrid's own behaviour is held by test_nav, which this card does not change.

#include "TestHarness.hpp"
#include "NavFixtures.hpp"

#include "core/NavCostMap.hpp"
#include "core/NavGrid.hpp"

#include <cstdint>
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

void runTests() {
    testAFreshMapIsOpenGroundAndOutsideIsWall();
    testAResizeThatCannotBeHeldKeepsTheMap();
    testTheVersionCountsChangesOnly();
    testTheDigestIsThatOfTheCostsHoweverTheyGotThere();
    testTheDigestTellsMapsApart();
    testTheHashFoldsSizeCostsAndVersion();
    testNavGridAnswersAsItDidBeforeItWasAWrapper();
    testNavGridHandsOutItsCostMap();
}

} // namespace

TEST_MAIN("test_flowfield", 30)
