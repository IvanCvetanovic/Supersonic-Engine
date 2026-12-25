// VISIBILITY AND FOG OF WAR (HS12, core/VisionGrid.hpp): the line of sight against two oracles (NavGrid::LineOfSight on flat ground with walls, and a brute force over every cell's
// square on random height maps), the shapes it exists for (slopes, crests, low and high walls, a building looking out of itself), symmetry, the disc, the counters.

#include "TestHarness.hpp"

#include "core/NavGrid.hpp"
#include "core/VisionGrid.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

// A small fixed generator: no library random, so every machine sees the same maps.
struct Lcg {
    uint64_t state;
    uint32_t next(uint32_t bound) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>((state >> 33) % bound);
    }
};

// ---- THE BRUTE FORCE: the same rule, worked a different way -------------------------------------------------------------------------
//
// Ground: the line crossing each column of the longer axis, interpolated in floating point. Solid cells: every cell of the box between the two, its square tested against the
// segment by the cross products of its corners (exact integers, in doubled coordinates), not by walking.
bool bruteSight(const VisionGrid& grid, int sx, int sy, int tx, int ty, int eyeMm, const VisionGrid::Rect& own) {
    if (sx == tx && sy == ty) return true;
    const double eye = double(grid.GroundAt(sx, sy)) + eyeMm;
    const double aim = double(grid.GroundAt(tx, ty)) + (own.Contains(tx, ty) ? 0 : grid.SolidAt(tx, ty)) + eyeMm;
    const int dx = tx - sx;
    const int dy = ty - sy;
    const bool xMajor = std::abs(dx) >= std::abs(dy);
    const int n = xMajor ? std::abs(dx) : std::abs(dy);
    for (int k = 1; k < n; ++k) {
        const double t = double(k) / n;
        const double minor = double(xMajor ? sy : sx) + double(xMajor ? dy : dx) * t;
        const int low = static_cast<int>(std::floor(minor + 1e-9));
        const double f = minor - low;
        const int major = (xMajor ? sx : sy) + ((xMajor ? dx : dy) > 0 ? k : -k);
        const auto ground = [&](int m) { return double(xMajor ? grid.GroundAt(major, m) : grid.GroundAt(m, major)); };
        double height = ground(low) * (1.0 - (f > 1e-9 ? f : 0.0));
        if (f > 1e-9) height += ground(low + 1) * f;
        if (height > eye + (aim - eye) * t + 1e-6) return false;
    }
    const double lengthSquared = double(dx) * dx + double(dy) * dy;
    for (int cy = std::min(sy, ty); cy <= std::max(sy, ty); ++cy) {
        for (int cx = std::min(sx, tx); cx <= std::max(sx, tx); ++cx) {
            if ((cx == sx && cy == sy) || (cx == tx && cy == ty)) continue;
            if (grid.SolidAt(cx, cy) <= 0 || own.Contains(cx, cy)) continue;
            bool below = false;
            bool above = false;
            for (const int ox : {-1, 1}) {
                for (const int oy : {-1, 1}) {
                    const int64_t cross = int64_t(2 * dx) * ((2 * cy + oy) - 2 * sy) - int64_t(2 * dy) * ((2 * cx + ox) - 2 * sx);
                    below = below || cross <= 0;
                    above = above || cross >= 0;
                }
            }
            if (!(below && above)) continue;
            const double t = (double(cx - sx) * dx + double(cy - sy) * dy) / lengthSquared;
            const double top = double(grid.GroundAt(cx, cy)) + grid.SolidAt(cx, cy);
            if (top > eye + (aim - eye) * t + 1e-6) return false;
        }
    }
    return true;
}

// A random height map with some cells standing above it.
VisionGrid randomGrid(uint32_t width, uint32_t height, uint64_t seed, int reliefMm, int solidPercent) {
    Lcg random{seed};
    VisionGrid grid;
    grid.Reset(width, height, 2);
    for (int y = 0; y < int(height); ++y) {
        for (int x = 0; x < int(width); ++x) {
            grid.SetGround(x, y, static_cast<int32_t>(random.next(uint32_t(reliefMm) + 1)) - reliefMm / 4);
            if (static_cast<int>(random.next(100)) < solidPercent) grid.SetSolid(x, y, static_cast<int32_t>(random.next(4000)) + 1);
        }
    }
    return grid;
}

std::string picture(const VisionGrid& grid, int sx, int sy, uint32_t radius, int eyeMm) {
    std::vector<uint64_t> bits;
    grid.Look(sx, sy, radius, eyeMm, VisionGrid::Rect{}, bits);
    VisionGrid shown = grid;
    shown.Add(0, sx, sy, radius, bits);
    std::string out;
    for (int y = 0; y < int(grid.Height()); ++y) {
        for (int x = 0; x < int(grid.Width()); ++x) {
            char c = shown.Visible(0, x, y) ? 'v' : '.';
            if (grid.SolidAt(x, y) > 0) c = shown.Visible(0, x, y) ? 'W' : '#';
            if (x == sx && y == sy) c = '@';
            out += c;
        }
        out += '\n';
    }
    return out;
}

uint32_t bitCount(const std::vector<uint64_t>& bits) {
    uint32_t count = 0;
    for (uint64_t word : bits)
        for (; word != 0; word &= word - 1) ++count;
    return count;
}

} // namespace

static void testTheGridRefusesWhatItCannotHold() {
    VisionGrid grid;
    CHECK(!grid.Reset(0, 4, 2));
    CHECK(!grid.Reset(4, 0, 2));
    CHECK(!grid.Reset(4, 4, 0));
    CHECK(!grid.Reset(4, 4, VisionGrid::kMaxTeams + 1));
    CHECK(!grid.Reset(2048, 1024, 2));
    CHECK_EQ(grid.CellCount(), size_t{0});
    CHECK(grid.Reset(1024, 1024, VisionGrid::kMaxTeams));
    CHECK(grid.Reset(8, 5, 2));
    CHECK_EQ(grid.Width(), 8u);
    CHECK_EQ(grid.Height(), 5u);
    CHECK_EQ(grid.Teams(), 2u);
    grid.SetGround(3, 2, 1500);
    grid.SetSolid(3, 2, -7);
    CHECK_EQ(grid.GroundAt(3, 2), 1500);
    CHECK_MSG(grid.SolidAt(3, 2) == 0, "nothing stands below the ground");
    grid.SetGround(3, 2, 2'000'000'000);
    CHECK_EQ(grid.GroundAt(3, 2), VisionGrid::kMaxHeightMm);
    grid.SetGround(8, 0, 5);
    grid.SetGround(-1, 0, 5);
    CHECK_EQ(grid.GroundAt(8, 0), 0);
    CHECK_EQ(grid.GroundAt(-1, 0), 0);
}

static void testTheDisc() {
    CHECK_EQ(VisionGrid::DiscSize(0), 1u);
    CHECK_EQ(VisionGrid::DiscSize(1), 9u);
    CHECK_EQ(VisionGrid::DiscSize(2), 21u);
    for (uint32_t r = 0; r <= 20; ++r) {
        uint32_t counted = 0;
        for (int dy = -int(r); dy <= int(r); ++dy) {
            for (int dx = -int(r); dx <= int(r); ++dx) {
                const bool in = dx * dx + dy * dy <= int(r * r + r);
                if (in) ++counted;
                if (dx >= 0) CHECK_EQ(in, dx <= VisionGrid::DiscHalfWidth(r, dy));
            }
        }
        CHECK_EQ(VisionGrid::DiscSize(r), counted);
    }
    CHECK_EQ(VisionGrid::DiscSize(VisionGrid::kMaxRadius + 10), VisionGrid::DiscSize(VisionGrid::kMaxRadius));
}

static void testFlatGroundWithWallsAgreesWithTheNavigationGrid() {
    const uint32_t width = 28;
    const uint32_t height = 22;
    Lcg random{7};
    NavGrid nav;
    nav.Resize(width, height);
    VisionGrid grid;
    grid.Reset(width, height, 1);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            if (random.next(100) < 12) {
                nav.SetCost(x, y, NavGrid::kBlocked);
                grid.SetSolid(int(x), int(y), 50'000);   // far above the eyes
            }
        }
    }
    int pairs = 0;
    int wrong = 0;
    int clear = 0;
    VisionGrid flipped = grid;
    flipped.SetSolid(13, 11, flipped.SolidAt(13, 11) > 0 ? 0 : 50'000);
    int flippedDiffers = 0;
    for (uint32_t a = 0; a < width * height; ++a) {
        for (uint32_t b = 0; b < width * height; ++b) {
            const NavGrid::Cell from{a % width, a / width};
            const NavGrid::Cell to{b % width, b / width};
            if (nav.Blocked(from.x, from.y) || nav.Blocked(to.x, to.y)) continue;
            const bool expected = nav.LineOfSight(from, to);
            const bool got = grid.LineOfSight(int(from.x), int(from.y), int(to.x), int(to.y), 1000);
            ++pairs;
            if (expected != got) ++wrong;
            if (expected) ++clear;
            if (flipped.LineOfSight(int(from.x), int(from.y), int(to.x), int(to.y), 1000) != expected) ++flippedDiffers;
        }
    }
    CHECK(pairs > 200'000);
    CHECK_EQ(wrong, 0);
    CHECK_MSG(clear > pairs / 20 && clear < pairs * 19 / 20, "the walls hide some of the pairs and not all");
    CHECK_MSG(flippedDiffers > 0, "the comparison sees one wall flipped");
}

static void testRandomHeightMapsAgreeWithABruteForce() {
    int pairs = 0;
    int wrong = 0;
    int seen = 0;
    for (const uint64_t seed : {1ull, 2ull, 3ull}) {
        const VisionGrid grid = randomGrid(19, 15, seed, seed == 3 ? 40 : 3000, seed == 2 ? 0 : 9);
        for (const int eye : {0, 900, 1700}) {
            for (int a = 0; a < 19 * 15; ++a) {
                for (int b = 0; b < 19 * 15; ++b) {
                    const bool expected = bruteSight(grid, a % 19, a / 19, b % 19, b / 19, eye, VisionGrid::Rect{});
                    const bool got = grid.LineOfSight(a % 19, a / 19, b % 19, b / 19, eye);
                    ++pairs;
                    if (expected != got) ++wrong;
                    if (got) ++seen;
                }
            }
        }
    }
    CHECK(pairs > 700'000);
    CHECK_EQ(wrong, 0);
    CHECK_MSG(seen > pairs / 20 && seen < pairs * 19 / 20, "the relief hides some of the pairs and not all");

    // With a footprint of the watcher's own.
    const VisionGrid grid = randomGrid(17, 13, 9, 2000, 30);
    const VisionGrid::Rect own{6, 5, 9, 7};
    int ownWrong = 0;
    int differsWithout = 0;
    for (int b = 0; b < 17 * 13; ++b) {
        const bool expected = bruteSight(grid, 7, 6, b % 17, b / 17, 1700, own);
        const bool got = grid.LineOfSight(7, 6, b % 17, b / 17, 1700, own);
        if (expected != got) ++ownWrong;
        if (grid.LineOfSight(7, 6, b % 17, b / 17, 1700) != got) ++differsWithout;
    }
    CHECK_EQ(ownWrong, 0);
    CHECK_MSG(differsWithout > 0, "the footprint matters on this map");
}

static void testASlopeIsSeenAndACrestHides() {
    VisionGrid grid;
    grid.Reset(12, 7, 1);
    // A plane rising in both directions.
    for (int y = 0; y < 7; ++y)
        for (int x = 0; x < 12; ++x) grid.SetGround(x, y, 700 * x + 250 * y);
    int hidden = 0;
    for (int b = 0; b < 12 * 7; ++b) {
        if (!grid.LineOfSight(0, 0, b % 12, b / 12, 0)) ++hidden;
        if (!grid.LineOfSight(11, 6, b % 12, b / 12, 0)) ++hidden;
        if (!grid.LineOfSight(3, 6, b % 12, b / 12, 0)) ++hidden;
    }
    CHECK_MSG(hidden == 0, "a plane never hides itself, from the bottom, the top or the side, even with eyes on the ground");

    // A crest at column 5.
    grid.Reset(12, 7, 1);
    for (int y = 0; y < 7; ++y) grid.SetGround(5, y, 4000);
    CHECK(grid.LineOfSight(1, 3, 5, 3, 1700));
    CHECK(!grid.LineOfSight(1, 3, 6, 3, 1700));
    CHECK(!grid.LineOfSight(1, 3, 11, 3, 1700));
    CHECK(grid.LineOfSight(1, 3, 3, 3, 1700));
    CHECK_MSG(grid.LineOfSight(1, 3, 11, 3, 4500), "eyes above the crest see over it");
    CHECK_MSG(!grid.LineOfSight(1, 3, 6, 3, 3000), "control: not at 3 m");

    // A low wall is looked over and a high one is not, and the wall itself is seen.
    grid.Reset(12, 7, 1);
    for (int y = 0; y < 7; ++y) grid.SetSolid(5, y, 1000);
    CHECK(grid.LineOfSight(1, 3, 11, 3, 1700));
    CHECK(grid.LineOfSight(1, 3, 5, 3, 1700));
    for (int y = 0; y < 7; ++y) grid.SetSolid(5, y, 3000);
    CHECK(!grid.LineOfSight(1, 3, 6, 3, 1700));
    CHECK(!grid.LineOfSight(1, 3, 11, 0, 1700));
    CHECK(grid.LineOfSight(1, 3, 5, 3, 1700));
    CHECK_MSG(grid.LineOfSight(1, 3, 4, 3, 1700), "control: the near side of the wall");

    // A diagonal wall has no leak through its corners.
    grid.Reset(8, 8, 1);
    for (int i = 0; i < 8; ++i) grid.SetSolid(i, 7 - i, 3000);
    int through = 0;
    for (int a = 0; a < 64; ++a)
        for (int b = 0; b < 64; ++b)
            if (a % 8 + a / 8 < 7 && b % 8 + b / 8 > 7 && grid.LineOfSight(a % 8, a / 8, b % 8, b / 8, 1700)) ++through;
    CHECK_EQ(through, 0);
}

static void testABuildingLooksOutOfItself() {
    VisionGrid grid;
    grid.Reset(11, 11, 1);
    const VisionGrid::Rect building{4, 4, 6, 6};
    for (int y = 4; y <= 6; ++y)
        for (int x = 4; x <= 6; ++x) grid.SetSolid(x, y, 6000);
    std::vector<uint64_t> bits;
    grid.Look(5, 5, 4, 1700, building, bits);
    CHECK_EQ(bitCount(bits), VisionGrid::DiscSize(4));
    grid.Look(5, 5, 4, 1700, VisionGrid::Rect{}, bits);
    CHECK_MSG(bitCount(bits) < VisionGrid::DiscSize(4) / 2, "control: without its footprint it is walled in");
}

static void testSightIsTheSameBothWays() {
    const VisionGrid grid = randomGrid(21, 17, 5, 2500, 7);
    int checked = 0;
    int asymmetric = 0;
    int unequalDiffers = 0;
    for (int a = 0; a < 21 * 17; ++a) {
        for (int b = 0; b < a; ++b) {
            if (grid.SolidAt(a % 21, a / 21) > 0 || grid.SolidAt(b % 21, b / 21) > 0) continue;
            ++checked;
            if (grid.LineOfSight(a % 21, a / 21, b % 21, b / 21, 1700) != grid.LineOfSight(b % 21, b / 21, a % 21, a / 21, 1700)) ++asymmetric;
            if (grid.LineOfSight(a % 21, a / 21, b % 21, b / 21, 300) != grid.LineOfSight(b % 21, b / 21, a % 21, a / 21, 4000)) ++unequalDiffers;
        }
    }
    CHECK(checked > 30'000);
    CHECK_EQ(asymmetric, 0);
    CHECK_MSG(unequalDiffers > 0, "control: watchers of different heights need not see each other alike");
}

static void testLookCountersAndExplored() {
    VisionGrid grid;
    grid.Reset(16, 12, 2);
    std::vector<uint64_t> near;
    std::vector<uint64_t> far;
    grid.Look(2, 2, 3, 1700, VisionGrid::Rect{}, near);
    grid.Look(14, 10, 3, 1700, VisionGrid::Rect{}, far);
    uint32_t onGrid = 0;                                 // open, flat ground: every cell of the disc that is on the grid
    for (int dy = -3; dy <= 3; ++dy)
        for (int dx = -3; dx <= 3; ++dx) onGrid += dx * dx + dy * dy <= 12 && 2 + dx >= 0 && 2 + dy >= 0;
    CHECK_EQ(VisionGrid::DiscSize(3), 37u);
    CHECK_EQ(onGrid, 31u);
    CHECK_EQ(bitCount(near), onGrid);
    CHECK_MSG(bitCount(far) < 37u, "clipped at the grid's far corner");
    grid.Add(0, 2, 2, 3, near);
    CHECK(grid.Visible(0, 2, 2));
    CHECK(grid.Visible(0, 5, 2));
    CHECK(!grid.Visible(0, 6, 2));
    CHECK_MSG(!grid.Visible(1, 2, 2), "the other team sees nothing of it");
    CHECK(grid.Explored(0, 2, 2));
    grid.Add(0, 2, 2, 3, near);
    CHECK_EQ(grid.Count(0, 2, 2), 2u);
    grid.Remove(0, 2, 2, 3, near);
    CHECK_EQ(grid.Count(0, 2, 2), 1u);
    grid.Remove(0, 2, 2, 3, near);
    CHECK(!grid.Visible(0, 2, 2));
    CHECK_MSG(grid.Explored(0, 2, 2), "what has been seen stays explored");
    CHECK(!grid.Explored(1, 2, 2));
    grid.Add(7, 2, 2, 3, near);   // no such team
    CHECK(!grid.Visible(7, 2, 2));
    CHECK(!grid.Explored(7, 2, 2));
}

static void testThePinnedPicture() {
    // A hill (a bump of ground), a wall and a building, seen from the left.
    VisionGrid grid;
    grid.Reset(16, 9, 1);
    for (int y = 1; y <= 3; ++y)
        for (int x = 5; x <= 7; ++x) grid.SetGround(x, y, (x == 6 && y == 2) ? 3500 : 2000);
    for (int y = 4; y <= 8; ++y) grid.SetSolid(6, y, 3000);
    for (int y = 1; y <= 2; ++y)
        for (int x = 11; x <= 12; ++x) grid.SetSolid(x, y, 8000);
    // Read off once and checked by eye against the rule: the hill's cells are seen and most of what lies behind them is not, the wall (rows 4 to 8 of column 6) is seen and
    // hides what is behind it, the tall building stands out over both, and (9, 3) is seen through the hill's low shoulder while (8, 3), which lies under it, is not.
    const std::string expected =
        "vvvvvvv.........\n"
        "vvvvvvvv...WW...\n"
        "vvvvvvvv...WW...\n"
        "vvvvvvvv.v......\n"
        "v@vvvvW.........\n"
        "vvvvvvW.........\n"
        "vvvvvvW.........\n"
        "vvvvvvW.........\n"
        "vvvvvvW.........\n";
    const std::string got = picture(grid, 1, 4, 12, 1700);
    CHECK_MSG(got == expected, "\n" + got);
}

static void testTheLayersDigestAndTravel() {
    VisionGrid a = randomGrid(23, 9, 11, 3000, 20);
    VisionGrid b = a;
    CHECK_EQ(a.GroundDigest(), b.GroundDigest());
    CHECK_EQ(a.SolidDigest(), b.SolidDigest());
    b.SetGround(4, 4, b.GroundAt(4, 4) + 1);
    CHECK(a.GroundDigest() != b.GroundDigest());
    b.SetGround(4, 4, a.GroundAt(4, 4));
    CHECK_EQ(a.GroundDigest(), b.GroundDigest());
    b.SetSolid(3, 3, 123);
    CHECK(a.SolidDigest() != b.SolidDigest());
    b.SetExplored(1, 3, 3);
    CHECK(b.ExploredDigest(1) != a.ExploredDigest(1));
    CHECK_EQ(b.ExploredDigest(0), a.ExploredDigest(0));
    b.SetExplored(1, 22, 8);

    std::string bytes = "head";
    b.Write(bytes);
    bytes += "tail";
    VisionGrid c;
    c.Reset(23, 9, 2);
    size_t at = 4;
    CHECK(c.Read(bytes, at));
    CHECK_EQ(at, bytes.size() - 4);
    int differ = 0;
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 23; ++x)
            differ += c.GroundAt(x, y) != b.GroundAt(x, y) || c.SolidAt(x, y) != b.SolidAt(x, y) || c.Explored(1, x, y) != b.Explored(1, x, y);
    CHECK_EQ(differ, 0);
    CHECK_EQ(c.GroundDigest(), b.GroundDigest());
    CHECK_EQ(c.SolidDigest(), b.SolidDigest());
    CHECK_EQ(c.ExploredDigest(1), b.ExploredDigest(1));

    // Cut short, or of another size: refused, and nothing changes.
    VisionGrid d;
    d.Reset(23, 9, 2);
    d.SetGround(0, 0, 42);
    for (size_t length = 4; length < bytes.size() - 4; length += 7) {
        size_t p = 4;
        CHECK(!d.Read(bytes.substr(0, length), p));
    }
    CHECK_EQ(d.GroundAt(0, 0), 42);
    VisionGrid e;
    e.Reset(9, 23, 2);
    size_t p = 4;
    CHECK(!e.Read(bytes, p));
}

namespace {

void runTests() {
    testTheGridRefusesWhatItCannotHold();
    testTheDisc();
    testFlatGroundWithWallsAgreesWithTheNavigationGrid();
    testRandomHeightMapsAgreeWithABruteForce();
    testASlopeIsSeenAndACrestHides();
    testABuildingLooksOutOfItself();
    testSightIsTheSameBothWays();
    testLookCountersAndExplored();
    testThePinnedPicture();
    testTheLayersDigestAndTravel();
}

} // namespace

TEST_MAIN("test_vision", 100)
