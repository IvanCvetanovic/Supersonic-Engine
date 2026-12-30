// VISIBILITY AND FOG OF WAR (HS12, core/VisionGrid.hpp): the line of sight against two oracles (NavGrid::LineOfSight on flat ground with walls, and a brute force over every cell's
// square on random height maps), the shapes it exists for (slopes, crests, low and high walls, a building looking out of itself), symmetry, the disc, the counters. The store
// (core/VisionSystem.hpp): who is seen and when the events say so, the turns, the blockers, the incremental counters against a recomputation, the hash, scene loads and saves, the
// terrain as ground. The presentation (core/VisionPresentation.hpp): hidden units, the fog picture, the overlay mesh.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Effects.hpp"
#include "core/EffectsWorld.hpp"
#include "core/Light2D.hpp"
#include "core/LightSelection.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RenderSystem.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SelectionDraw.hpp"
#include "core/UICanvas.hpp"
#include "core/UISystem.hpp"
#include "core/WeaponEffects.hpp"
#include "core/WorldShapes.hpp"
#include "core/EntityIds.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/NavGrid.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StateHash.hpp"
#include "core/VisionGrid.hpp"
#include "core/VisionPresentation.hpp"
#include "core/VisionSystem.hpp"
#include "editor/InspectorPanel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include <imgui.h>
#include <imgui_internal.h>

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

// ---- the store ----------------------------------------------------------------------------------------------------------------------

namespace {

glm::vec3 at(int x, int y) { return glm::vec3(float(x) + 0.5f, 0.0f, float(y) + 0.5f); }   // a cell's middle, on the XZ grid of config()

VisionConfig config(uint32_t width = 32, uint32_t height = 24, uint32_t period = 4) {
    VisionConfig c;
    c.width = width;
    c.height = height;
    c.period = period;
    return c;
}

entt::entity unit(entt::registry& registry, const glm::vec3& position, uint32_t team, float range = 4.0f, float eye = 1.7f) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = position;
    registry.emplace<VisionComponent>(e, VisionComponent{team, range, eye});
    EntityIds::Assign(registry, e);
    return e;
}

entt::entity building(entt::registry& registry, const glm::vec3& position, const glm::vec2& half, float height) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = position;
    registry.emplace<VisionBlockerComponent>(e, VisionBlockerComponent{half, height});
    EntityIds::Assign(registry, e);
    return e;
}

// CHECK_EQ prints numbers only.
#define CHECK_TEXT(got, expected)                                                   \
    do {                                                                            \
        const std::string _got = (got);                                             \
        const std::string _expected = (expected);                                   \
        CHECK_MSG(_got == _expected, "got '" + _got + "', expected '" + _expected + "'"); \
    } while (false)

void step(entt::registry& registry, int updates) {
    for (int i = 0; i < updates; ++i) VisionSystem::Update(registry);
}

std::string describe(const std::vector<VisionEvent>& events) {
    std::string out;
    for (const VisionEvent& e : events) {
        out += std::to_string(e.team) + (e.entered ? "+" : "-") + std::to_string(e.key);
        out += e.entity == entt::null ? "(gone) " : " ";
    }
    return out;
}

std::string entered(uint32_t team, const entt::registry& registry, entt::entity e) { return std::to_string(team) + "+" + std::to_string(SpatialKey(registry, e)) + " "; }
std::string left(uint32_t team, uint64_t key, bool gone = false) { return std::to_string(team) + "-" + std::to_string(key) + (gone ? "(gone) " : " "); }

// The counters a store should hold, worked out from the components alone: the footprints of the blockers and each watcher's disc looked at from where it stands now.
int countsThatDiffer(const entt::registry& registry, const VisionState& state, uint32_t* solidDiffer = nullptr,
                     const std::vector<std::pair<int, int>>& walls = {}) {
    const VisionConfig& c = state.Config();
    VisionGrid fresh;
    fresh.Reset(c.width, c.height, c.teams);
    for (int y = 0; y < int(c.height); ++y)
        for (int x = 0; x < int(c.width); ++x) fresh.SetGround(x, y, state.Grid().GroundAt(x, y));
    for (const auto& [x, y] : walls) fresh.SetSolid(x, y, 2500);
    std::vector<std::pair<entt::entity, VisionGrid::Rect>> footprints;
    for (const entt::entity e : registry.view<const VisionBlockerComponent, const TransformComponent>()) {
        if (Activation::Any(registry) && !Activation::IsActive(registry, e)) continue;
        const auto& blocker = registry.get<VisionBlockerComponent>(e);
        const glm::vec3 p = registry.get<TransformComponent>(e).position;
        // On each axis the cells whose middle is within the half extent, or the one under the position when none is; clipped to the grid.
        const auto axis = [](float middle, float half, int cells) {
            std::vector<int> found;
            for (int i = -200; i < cells + 200; ++i)
                if (std::fabs(float(i) + 0.5f - middle) <= half) found.push_back(i);
            if (found.empty()) found.push_back(int(std::floor(middle)));
            std::vector<int> onGrid;
            for (const int i : found)
                if (i >= 0 && i < cells) onGrid.push_back(i);
            return onGrid;
        };
        const std::vector<int> xs = axis(p.x, blocker.halfExtent.x, int(c.width));
        const std::vector<int> ys = axis(p.z, blocker.halfExtent.y, int(c.height));
        if (xs.empty() || ys.empty()) continue;
        const VisionGrid::Rect rect{xs.front(), ys.front(), xs.back(), ys.back()};
        for (const int y : ys)
            for (const int x : xs) fresh.SetSolid(x, y, std::max(fresh.SolidAt(x, y), int32_t(std::floor(double(blocker.height) * 1000.0 + 0.5))));
        footprints.push_back({e, rect});
    }
    uint32_t wrongSolid = 0;
    for (int y = 0; y < int(c.height); ++y)
        for (int x = 0; x < int(c.width); ++x) wrongSolid += fresh.SolidAt(x, y) != state.Grid().SolidAt(x, y);
    if (solidDiffer != nullptr) *solidDiffer = wrongSolid;

    for (const entt::entity e : registry.view<const VisionComponent, const TransformComponent>()) {
        if (Activation::Any(registry) && !Activation::IsActive(registry, e)) continue;
        const auto& v = registry.get<VisionComponent>(e);
        const glm::vec3 p = registry.get<TransformComponent>(e).position;
        if (v.team >= c.teams || !(v.sightRange > 0.0f) || !(p.x >= 0 && p.z >= 0 && p.x < float(c.width) && p.z < float(c.height))) continue;
        VisionGrid::Rect own{};
        for (const auto& [b, rect] : footprints)
            if (b == e) own = rect;
        const uint32_t radius = uint32_t(std::min(64.0, std::floor(double(v.sightRange) + 0.5)));
        std::vector<uint64_t> bits;
        fresh.Look(int(p.x), int(p.z), radius, int32_t(std::floor(double(v.eyeHeight) * 1000.0 + 0.5)), own, bits);
        fresh.Add(v.team, int(p.x), int(p.z), radius, bits);
    }
    int differ = 0;
    for (uint32_t team = 0; team < c.teams; ++team)
        for (int y = 0; y < int(c.height); ++y)
            for (int x = 0; x < int(c.width); ++x) differ += fresh.Count(team, x, y) != state.Grid().Count(team, x, y);
    return differ;
}

} // namespace

static void testConfiguringAStore() {
    entt::registry registry;
    EntityIds::Attach(registry);
    VisionSystem::Update(registry);   // nothing to do, nothing to fall over
    CHECK(VisionSystem::Find(registry) == nullptr);
    CHECK(!VisionSystem::IsVisible(registry, 0, 0, 0));
    CHECK(!VisionSystem::SetWall(registry, 0, 0, 1.0f));

    for (int bad = 0; bad < 8; ++bad) {
        VisionConfig c = config();
        if (bad == 0) c.bounds.cellSize = 0.0f;
        if (bad == 1) c.bounds.origin.x = std::nanf("");
        if (bad == 2) c.width = 0;
        if (bad == 3) { c.width = 2048; c.height = 1024; }
        if (bad == 4) c.teams = 0;
        if (bad == 5) c.teams = VisionGrid::kMaxTeams + 1;
        if (bad == 6) c.period = 0;
        if (bad == 7) c.period = VisionSystem::kMaxPeriod + 1;
        CHECK_MSG(!VisionSystem::Configure(registry, c), "case " + std::to_string(bad));
        CHECK(VisionSystem::Find(registry) == nullptr);
    }
    CHECK(VisionSystem::Configure(registry, config()));
    CHECK(VisionSystem::Find(registry) != nullptr);
    step(registry, 3);
    CHECK_EQ(VisionSystem::Find(registry)->Updates(), uint64_t{3});
    CHECK(VisionSystem::Configure(registry, config()));
    CHECK_MSG(VisionSystem::Find(registry)->Updates() == 3u, "the same configuration keeps the store");
    CHECK(VisionSystem::Configure(registry, config(32, 24, 2)));
    CHECK_MSG(VisionSystem::Find(registry)->Updates() == 0u, "a different one starts it over");
    VisionSystem::Remove(registry);
    CHECK(VisionSystem::Find(registry) == nullptr);
}

static void testWhoIsSeenAndTheEvents() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config()));
    const entt::entity a = unit(registry, at(2, 2), 0, 3.0f);
    const entt::entity b = unit(registry, at(4, 2), 1, 3.0f);
    const entt::entity c = unit(registry, at(20, 2), 1, 3.0f);
    CHECK(!VisionSystem::Sees(registry, 0, b));
    VisionSystem::Update(registry);
    CHECK_TEXT(describe(VisionSystem::Events(registry)), entered(0, registry, b) + entered(1, registry, a));
    CHECK(VisionSystem::Sees(registry, 0, b));
    CHECK(!VisionSystem::Sees(registry, 0, c));
    CHECK(VisionSystem::Sees(registry, 1, a));
    CHECK_MSG(VisionSystem::Sees(registry, 0, a), "its own");
    CHECK(VisionSystem::IsVisible(registry, 0, 2, 2));
    CHECK(VisionSystem::IsVisible(registry, 0, 5, 2));
    CHECK(!VisionSystem::IsVisible(registry, 0, 20, 2));
    CHECK(VisionSystem::IsVisible(registry, 1, 20, 2));
    CHECK(VisionSystem::IsExplored(registry, 0, 5, 2));
    CHECK(VisionSystem::IsVisibleAt(registry, 0, glm::vec3(4.5f, 7.0f, 2.5f)));
    CHECK(VisionSystem::IsExploredAt(registry, 0, at(4, 2)));
    CHECK(!VisionSystem::IsVisibleAt(registry, 0, glm::vec3(-1.0f, 0.0f, 2.5f)));
    CHECK(!VisionSystem::IsVisible(registry, 9, 2, 2));
    step(registry, 2);   // past b's turn (its key is 2, the period 4), so that the next update is not it
    CHECK_TEXT(describe(VisionSystem::Events(registry)), std::string());

    // Moved out of sight: the target is gone at once; what it saw from there stays until its turn.
    registry.get<TransformComponent>(b).position = at(20, 5);
    VisionSystem::Update(registry);
    CHECK_TEXT(describe(VisionSystem::Events(registry)), left(0, SpatialKey(registry, b)));
    CHECK_MSG(!VisionSystem::Sees(registry, 0, c), "c is still far");
    step(registry, 4);
    CHECK_MSG(!VisionSystem::Sees(registry, 1, a), "b looks from its new place after its turn");
    CHECK(VisionSystem::IsExplored(registry, 1, 4, 2));
    CHECK(!VisionSystem::IsVisible(registry, 1, 4, 2));

    // Back, then destroyed: the event says it is gone.
    registry.get<TransformComponent>(b).position = at(4, 2);
    step(registry, 4);
    CHECK(VisionSystem::Sees(registry, 0, b));
    const uint64_t key = SpatialKey(registry, b);
    registry.destroy(b);
    VisionSystem::Update(registry);
    CHECK_TEXT(describe(VisionSystem::Events(registry)), left(0, key, true) + left(1, SpatialKey(registry, a)));   // a destroyed watcher gives back at once
}

static void testAMovedWatcherLooksAgainOnItsTurn() {
    for (const uint32_t period : {1u, 4u, 7u}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        CHECK(VisionSystem::Configure(registry, config(32, 24, period)));
        const entt::entity a = unit(registry, at(2, 2), 0, 2.0f);
        const entt::entity b = unit(registry, at(2, 12), 0, 2.0f);
        VisionSystem::Update(registry);   // update 0
        registry.get<TransformComponent>(a).position = at(20, 2);
        registry.get<TransformComponent>(b).position = at(20, 12);
        int turnA = -1;
        int turnB = -1;
        for (int u = 1; u <= 8; ++u) {
            VisionSystem::Update(registry);
            if (turnA < 0 && VisionSystem::IsVisible(registry, 0, 20, 2)) turnA = u;
            if (turnB < 0 && VisionSystem::IsVisible(registry, 0, 20, 12)) turnB = u;
            CHECK_EQ(VisionSystem::IsVisible(registry, 0, 2, 2), turnA < 0);
        }
        const auto expected = [&](entt::entity e) {
            for (int u = 1;; ++u)
                if ((SpatialKey(registry, e) + uint64_t(u)) % period == 0) return u;
        };
        CHECK_EQ(turnA, expected(a));
        CHECK_EQ(turnB, expected(b));
        if (period > 1) CHECK_MSG(turnA != turnB, "their turns differ");
    }
}

static void testWhatChangesAtOnce() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config(32, 24, 64)));
    const entt::entity a = unit(registry, at(5, 5), 0, 3.0f);
    const entt::entity t = unit(registry, at(11, 5), 1, 0.0f);
    VisionSystem::Update(registry);
    CHECK(!VisionSystem::Sees(registry, 0, t));
    CHECK_MSG(!VisionSystem::Sees(registry, 1, a), "range 0 sees nothing");
    CHECK_MSG(!VisionSystem::IsVisible(registry, 1, 11, 5), "not even its own cell");
    registry.get<VisionComponent>(a).sightRange = 8.0f;
    VisionSystem::Update(registry);
    CHECK(VisionSystem::Sees(registry, 0, t));
    CHECK(VisionSystem::IsVisible(registry, 0, 13, 5));

    registry.get<VisionComponent>(a).team = 1;
    VisionSystem::Update(registry);
    CHECK(!VisionSystem::IsVisible(registry, 0, 5, 5));
    CHECK(VisionSystem::IsVisible(registry, 1, 5, 5));
    registry.get<VisionComponent>(a).team = 0;

    // A neutral: seen by all, seeing nothing.
    const entt::entity n = unit(registry, at(8, 5), 7, 8.0f);
    VisionSystem::Update(registry);
    CHECK(VisionSystem::Sees(registry, 0, n));
    CHECK(!VisionSystem::Sees(registry, 1, n));

    // Switched off: gives back at once, and is no target.
    Activation::SetActive(registry, a, false);
    VisionSystem::Update(registry);
    CHECK(!VisionSystem::IsVisible(registry, 0, 5, 5));
    CHECK(!VisionSystem::Sees(registry, 0, n));
    CHECK(!VisionSystem::Sees(registry, 1, a));
    Activation::SetActive(registry, a, true);
    VisionSystem::Update(registry);
    CHECK(VisionSystem::IsVisible(registry, 0, 5, 5));

    // Component removed: dark at once.
    registry.remove<VisionComponent>(a);
    VisionSystem::Update(registry);
    CHECK(!VisionSystem::IsVisible(registry, 0, 5, 5));
    CHECK_EQ(countsThatDiffer(registry, *VisionSystem::Find(registry)), 0);
}

static void testOffTheGridSeesNothing() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config(16, 16, 1)));
    const entt::entity a = unit(registry, at(1, 1), 0, 4.0f);
    const entt::entity b = unit(registry, at(2, 1), 1, 4.0f);
    VisionSystem::Update(registry);
    CHECK(VisionSystem::Sees(registry, 1, a));
    registry.get<TransformComponent>(a).position = glm::vec3(-3.0f, 0.0f, 1.0f);
    VisionSystem::Update(registry);
    CHECK(!VisionSystem::IsVisible(registry, 0, 1, 1));
    CHECK(!VisionSystem::Sees(registry, 1, a));
    CHECK(VisionSystem::Sees(registry, 1, b));
    registry.get<TransformComponent>(a).position = at(1, 1);
    VisionSystem::Update(registry);
    CHECK(VisionSystem::IsVisible(registry, 0, 1, 1));
}

static void testBuildingsAndWalls() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config(20, 11, 3)));
    const entt::entity watcher = unit(registry, at(2, 5), 0, 10.0f);
    const entt::entity target = unit(registry, at(9, 5), 1, 0.0f);
    VisionSystem::Update(registry);
    CHECK(VisionSystem::Sees(registry, 0, target));

    const entt::entity house = building(registry, at(5, 5), glm::vec2(0.4f, 2.0f), 5.0f);
    step(registry, 3);
    CHECK(!VisionSystem::Sees(registry, 0, target));
    CHECK_EQ(VisionSystem::Find(registry)->Blockers().size(), size_t{1});
    const VisionRect cells = VisionSystem::Find(registry)->Blockers()[0].cells;
    CHECK(cells.minX == 5 && cells.maxX == 5 && cells.minY == 3 && cells.maxY == 7);
    CHECK(VisionSystem::IsVisible(registry, 0, 5, 5));   // the wall itself is seen

    // A building that is also a watcher and a target: seen by any of its cells, and it sees out.
    registry.emplace<VisionComponent>(house, VisionComponent{1, 6.0f, 1.7f});
    VisionSystem::Update(registry);
    CHECK(VisionSystem::Sees(registry, 0, house));
    CHECK_MSG(VisionSystem::Sees(registry, 1, watcher), "it looks out of itself, across its own cells");
    CHECK_EQ(countsThatDiffer(registry, *VisionSystem::Find(registry)), 0);

    registry.destroy(house);
    step(registry, 3);
    CHECK(VisionSystem::Sees(registry, 0, target));

    // A wall of the game's own.
    for (uint32_t y = 0; y < 11; ++y) CHECK(VisionSystem::SetWall(registry, 7, y, 3.0f));
    step(registry, 3);
    CHECK(!VisionSystem::Sees(registry, 0, target));
    // A lower building on a wall adds nothing, and taking the building away leaves the wall.
    const entt::entity shed = building(registry, at(7, 5), glm::vec2(0.1f), 1.0f);
    step(registry, 3);
    CHECK_EQ(VisionSystem::Find(registry)->Grid().SolidAt(7, 5), 3000);
    registry.destroy(shed);
    step(registry, 3);
    CHECK_EQ(VisionSystem::Find(registry)->Grid().SolidAt(7, 5), 3000);
    CHECK(!VisionSystem::Sees(registry, 0, target));
    for (uint32_t y = 0; y < 11; ++y) CHECK(VisionSystem::SetWall(registry, 7, y, 0.0f));
    step(registry, 3);
    CHECK(VisionSystem::Sees(registry, 0, target));
    CHECK(!VisionSystem::SetWall(registry, 20, 0, 1.0f));

    // A tiny footprint is the cell under it; one off the grid is nothing.
    building(registry, at(4, 2), glm::vec2(0.05f), 2.0f);
    building(registry, glm::vec3(-8.0f, 0.0f, 2.0f), glm::vec2(1.0f), 2.0f);
    VisionSystem::Update(registry);
    CHECK_EQ(VisionSystem::Find(registry)->Blockers().size(), size_t{1});
    CHECK_EQ(VisionSystem::Find(registry)->Grid().SolidAt(4, 2), 2000);
}

static void testIncrementalCountsEqualARecomputation() {
    entt::registry registry;
    EntityIds::Attach(registry);
    VisionConfig c = config(40, 30, 3);
    c.teams = 3;
    CHECK(VisionSystem::Configure(registry, c));
    Lcg random{99};
    std::vector<std::pair<int, int>> walls;
    for (int y = 0; y < 30; ++y)
        for (int x = 0; x < 40; ++x)
            if (random.next(100) < 4 && VisionSystem::SetWall(registry, uint32_t(x), uint32_t(y), 2.5f)) walls.push_back({x, y});
    CHECK(walls.size() > 20);

    std::vector<entt::entity> units;
    std::vector<entt::entity> houses;
    int rounds = 0;
    int differing = 0;
    int solid = 0;
    int stale = 0;
    for (int round = 0; round < 60; ++round) {
        for (int change = 0; change < 6; ++change) {
            const uint32_t what = random.next(8);
            // Here and below, one draw a statement, the last argument first: see tools/draw_order.py.
            const float z = float(random.next(340)) / 10.0f - 2.0f;
            const float x = float(random.next(440)) / 10.0f - 2.0f;
            const glm::vec3 where(x, 0.0f, z);
            if (what == 0 || units.size() < 20) {
                const float b = float(random.next(40)) / 10.0f;
                const float a = float(random.next(70)) / 10.0f;
                const uint32_t team = random.next(4);
                units.push_back(unit(registry, where, team, a, b));
            } else if (what == 1) {
                const size_t i = random.next(uint32_t(units.size()));
                registry.destroy(units[i]);
                units.erase(units.begin() + std::ptrdiff_t(i));
            } else if (what == 2) {
                const float tall = float(random.next(60)) / 10.0f;
                const float deep = float(random.next(30)) / 10.0f;
                const float wide = float(random.next(30)) / 10.0f;
                houses.push_back(building(registry, where, glm::vec2(wide, deep), tall));
            } else if (what == 3 && !houses.empty()) {
                const size_t i = random.next(uint32_t(houses.size()));
                if (random.next(2) == 0) {
                    registry.destroy(houses[i]);
                    houses.erase(houses.begin() + std::ptrdiff_t(i));
                } else {
                    registry.get<TransformComponent>(houses[i]).position = where;
                }
            } else if (what == 4) {
                auto& v = registry.get<VisionComponent>(units[random.next(uint32_t(units.size()))]);
                v.sightRange = float(random.next(70)) / 10.0f;
                v.team = random.next(4);
            } else {
                registry.get<TransformComponent>(units[random.next(uint32_t(units.size()))]).position = where;
            }
        }
        VisionSystem::Update(registry);
        const VisionState& state = *VisionSystem::Find(registry);
        stale += countsThatDiffer(registry, state, nullptr, walls) != 0;   // moved watchers have not all looked again yet: the comparison can see it
        step(registry, 3);
        uint32_t wrongSolid = 0;
        differing += countsThatDiffer(registry, *VisionSystem::Find(registry), &wrongSolid, walls);
        solid += int(wrongSolid);
        ++rounds;
    }
    CHECK_EQ(rounds, 60);
    CHECK_EQ(differing, 0);
    CHECK_EQ(solid, 0);
    CHECK_MSG(stale > 20, "control: before the turns come the counters are not those of where things are");
    CHECK(units.size() > 10);
    CHECK(!houses.empty());
}

static void testTheHash() {
    const auto build = [](entt::registry& registry, bool reversed, float range = 4.0f) {
        EntityIds::Attach(registry);
        std::vector<entt::entity> made;
        for (int i = 0; i < 6; ++i) made.push_back(registry.create());
        for (int n = 0; n < 6; ++n) {
            const int i = reversed ? 5 - n : n;
            registry.emplace<TransformComponent>(made[size_t(i)]).position = at(3 + i * 4, 5);
            registry.emplace<VisionComponent>(made[size_t(i)], VisionComponent{uint32_t(i % 2), range, 1.7f});
            registry.emplace<IdComponent>(made[size_t(i)]).value = uint64_t(100 + i);
        }
    };
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity e = registry.create();
        registry.emplace<TransformComponent>(e);
        const uint64_t plain = StateHash::Compute(registry);
        registry.emplace<VisionComponent>(e);
        CHECK_MSG(StateHash::Compute(registry) == plain, "a component with no store changes nothing");
        CHECK(VisionSystem::Configure(registry, config()));
        const uint64_t withStore = StateHash::Compute(registry);
        CHECK_MSG(withStore != plain, "the store is state");
        VisionSystem::Update(registry);
        CHECK(StateHash::Compute(registry) != withStore);
        VisionSystem::Remove(registry);
        CHECK_MSG(StateHash::Compute(registry) == plain, "taken away, the hash is as before");
    }
    const auto run = [&](bool reversed, const VisionConfig& c, float range, bool visitAndBack) {
        entt::registry registry;
        build(registry, reversed, range);
        VisionSystem::Configure(registry, c);
        VisionSystem::Update(registry);
        if (visitAndBack) {
            entt::entity first = entt::null;
            for (const entt::entity e : registry.view<IdComponent>())
                if (registry.get<IdComponent>(e).value == 100) first = e;
            registry.get<TransformComponent>(first).position = at(3, 18);
            for (int i = 0; i < 4; ++i) VisionSystem::Update(registry);
            registry.get<TransformComponent>(first).position = at(3, 5);
            for (int i = 0; i < 4; ++i) VisionSystem::Update(registry);
        } else {
            for (int i = 0; i < 8; ++i) VisionSystem::Update(registry);
        }
        return StateHash::Compute(registry);
    };
    const uint64_t base = run(false, config(), 4.0f, false);
    CHECK_MSG(run(true, config(), 4.0f, false) == base, "made in another order, the same");
    CHECK(run(false, config(), 4.0f, false) == base);
    CHECK(run(false, config(), 5.0f, false) != base);
    CHECK(run(false, config(32, 25), 4.0f, false) != base);
    CHECK_MSG(run(false, config(), 4.0f, true) != base, "what has been explored is state, though nothing else differs");
}

static void testAReplacingLoadRemovesTheStore() {
    entt::registry registry;
    EntityIds::Attach(registry);
    unit(registry, at(2, 2), 0);
    CHECK(VisionSystem::Configure(registry, config()));
    VisionSystem::Update(registry);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, snapshot, 1, "additive").ok);
    CHECK_MSG(VisionSystem::Find(registry) != nullptr, "an additive load keeps it");
    VisionSystem::Update(registry);
    CHECK_EQ(VisionSystem::Find(registry)->Updates(), uint64_t{2});
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    CHECK_MSG(VisionSystem::Find(registry) == nullptr, "a replacing one does not");
}

static void testWhatAnObserverCanSee() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config(20, 11, 1)));
    const entt::entity observer = unit(registry, at(2, 5), 0, 8.0f);
    const entt::entity target = unit(registry, at(8, 5), 1, 0.0f);
    const entt::entity crate = registry.create();
    registry.emplace<TransformComponent>(crate).position = at(8, 6);
    const entt::entity ally = unit(registry, at(4, 5), 0, 0.0f);
    VisionSystem::Update(registry);
    CHECK(VisionSystem::CanSee(registry, observer, target));
    CHECK_MSG(VisionSystem::CanSee(registry, observer, crate), "not only targets");
    CHECK_MSG(VisionSystem::CanSee(registry, observer, ally), "teams are not asked");
    CHECK_MSG(!VisionSystem::CanSee(registry, crate, target), "an observer needs eyes");
    registry.get<TransformComponent>(target).position = at(11, 5);
    CHECK_MSG(!VisionSystem::CanSee(registry, observer, target), "out of range, from where it is now");
    registry.get<TransformComponent>(target).position = at(8, 5);
    VisionSystem::SetWall(registry, 5, 5, 4.0f);
    CHECK(!VisionSystem::CanSee(registry, observer, target));
    VisionSystem::SetWall(registry, 5, 5, 0.0f);
    CHECK(VisionSystem::CanSee(registry, observer, target));
    Activation::SetActive(registry, target, false);
    CHECK(!VisionSystem::CanSee(registry, observer, target));
    CHECK(!VisionSystem::CanSee(registry, observer, entt::null));
}

// A game that sets its walls again (after a restore, or a level change that keeps the store) changes nothing when they are as they were: no watcher is put down to look again.
static void testAWallSetToWhatItIsChangesNothing() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config()));
    CHECK(VisionSystem::SetWall(registry, 6, 5, 3.0f));
    unit(registry, at(4, 5), 0, 8.0f);
    step(registry, 20);
    const uint64_t settled = StateHash::Compute(registry);
    CHECK(VisionSystem::SetWall(registry, 6, 5, 3.0f));
    CHECK_MSG(StateHash::Compute(registry) == settled, "the same height again changes nothing");
    CHECK(VisionSystem::SetWall(registry, 9, 9, 0.0f));
    CHECK_MSG(StateHash::Compute(registry) == settled, "no wall where there is none changes nothing");
    CHECK(VisionSystem::SetWall(registry, 6, 5, 2.0f));
    CHECK_MSG(StateHash::Compute(registry) != settled, "CONTROL: another height is seen");
}

static void testTheComponentsAreSaved() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity watcher = unit(registry, at(2, 2), 3, 12.5f, 2.2500002f);
    registry.emplace<VisionBlockerComponent>(watcher, VisionBlockerComponent{glm::vec2(1.2500001f, 0.5f), 4.0f});
    const entt::entity plain = registry.create();
    registry.emplace<TransformComponent>(plain);
    EntityIds::Assign(registry, plain);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, snapshot).ok);
    CHECK_EQ(loaded.view<VisionComponent>().size(), size_t{1});
    CHECK_EQ(loaded.view<VisionBlockerComponent>().size(), size_t{1});
    for (const entt::entity e : loaded.view<VisionComponent>()) {
        const auto& v = loaded.get<VisionComponent>(e);
        CHECK(v.team == 3 && v.sightRange == 12.5f && v.eyeHeight == 2.2500002f);
        CHECK(loaded.all_of<VisionBlockerComponent>(e));
        const auto& b = loaded.get<VisionBlockerComponent>(e);
        CHECK(b.halfExtent.x == 1.2500001f && b.halfExtent.y == 0.5f && b.height == 4.0f);
    }
    CHECK_MSG(SceneSerializer::SerializeSnapshot(loaded) == snapshot, "written again, the same");

    registry.remove<VisionComponent>(watcher);
    registry.remove<VisionBlockerComponent>(watcher);
    CHECK_MSG(SceneSerializer::SerializeSnapshot(registry).find("Vision") == std::string::npos, "control: written only when present");

    // Members left out take the component's own defaults.
    std::string bare = snapshot;
    const size_t from = bare.find("\"Vision\":");
    CHECK(from != std::string::npos);
    const size_t open = bare.find('{', from);
    const size_t close = bare.find('}', open);
    bare.erase(open + 1, close - open - 1);
    entt::registry defaults;
    CHECK(SceneSerializer::DeserializeFromString(defaults, bare).ok);
    for (const entt::entity e : defaults.view<VisionComponent>()) {
        const auto& v = defaults.get<VisionComponent>(e);
        CHECK(v.team == 0 && v.sightRange == VisionComponent{}.sightRange && v.eyeHeight == VisionComponent{}.eyeHeight);
    }
    CHECK_EQ(defaults.view<VisionComponent>().size(), size_t{1});

    // An additive load's watchers join the store's.
    entt::registry world;
    EntityIds::Attach(world);
    unit(world, at(2, 2), 0);
    CHECK(VisionSystem::Configure(world, config()));
    VisionSystem::Update(world);
    const std::string one = SceneSerializer::SerializeSnapshot(world);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(world, one, 1, "additive").ok);
    VisionSystem::Update(world);
    CHECK_EQ(VisionSystem::Find(world)->Watchers().size(), size_t{2});
}

// The inspector's section, drawn by the real panel with a pointer fed to ImGui by hand (no window, no device; the sweep test_feedback makes). A widget is found by
// its ImGui id: the window's, then the entity, then the label.
struct InspectorFrames {
    InspectorFrames(entt::registry& world, entt::entity picked) : registry(world), entity(picked) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~InspectorFrames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    // Points at the widget with this label, sweeping down the panel; false when no row is it.
    bool pointAt(const char* label) {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        const ImGuiID id = ImHashStr(label, 0, ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0));
        for (float y = 5.0f; y < 3800.0f; y += 3.0f) {
            ImGui::GetIO().AddMousePosEvent(30.0f, y);
            frame();
            if (hovered == id) return true;
        }
        return false;
    }
    void click() {
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    }
    entt::registry& registry;
    entt::entity entity;
    InspectorPanel panel;
    ImGuiID hovered{0};
};

static void testTheInspectorShowsVisionAndBlocker() {
    const struct {
        const char* row;
        bool vision;
    } rows[] = {{"Range##vision", true}, {"Height##visionblocker", false}};
    for (const auto& row : rows) {
        for (const bool has : {true, false}) {
            entt::registry registry;
            EntityIds::Attach(registry);
            const entt::entity entity = registry.create();
            registry.emplace<TagComponent>(entity, TagComponent{"Tower"});
            registry.emplace<TransformComponent>(entity);
            if (has && row.vision) registry.emplace<VisionComponent>(entity);
            if (has && !row.vision) registry.emplace<VisionBlockerComponent>(entity);
            InspectorFrames inspector(registry, entity);
            for (int i = 0; i < 3; ++i) inspector.frame();
            CHECK_MSG(inspector.pointAt(row.row) == has, std::string(row.row) + (has ? " draws" : " is absent without the component"));
        }
    }
}

static void testTheStoreAsBytes() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config()));
    const entt::entity a = unit(registry, at(5, 5), 0);
    unit(registry, at(8, 5), 1);
    building(registry, at(12, 8), glm::vec2(1.0f, 1.0f), 3.0f);
    VisionSystem::SetWall(registry, 3, 3, 2.5f);
    VisionSystem::Update(registry);
    registry.get<TransformComponent>(a).position = at(20, 12);
    VisionSystem::Update(registry);
    const std::string bytes = VisionSystem::Find(registry)->ToBytes();
    VisionState read;
    CHECK(read.FromBytes(bytes));
    CHECK(read.ToBytes() == bytes);
    CHECK_EQ(read.Updates(), uint64_t{2});
    CHECK_EQ(read.Watchers().size(), VisionSystem::Find(registry)->Watchers().size());
    int differing = 0;
    for (uint32_t team = 0; team < 2; ++team)
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 32; ++x) {
                const VisionGrid& was = VisionSystem::Find(registry)->Grid();
                differing += was.Count(team, x, y) != read.Grid().Count(team, x, y) || was.Explored(team, x, y) != read.Grid().Explored(team, x, y);
            }
    CHECK_EQ(differing, 0);

    // The hash's term is not in the bytes: the walls' digest and the grid's are worked out again on reading, and must come to the same.
    const auto folded = [](const VisionState& state) {
        StateHash::Mixer mixer(0);
        state.FoldInto(mixer);
        return mixer.Value();
    };
    CHECK_EQ(folded(read), folded(*VisionSystem::Find(registry)));
    VisionSystem::SetWall(registry, 3, 3, 4.0f);
    CHECK_MSG(folded(read) != folded(*VisionSystem::Find(registry)), "CONTROL: a wall of another height is told apart");

    // What does not read leaves the store as it was.
    const std::string before = read.ToBytes();
    CHECK(!read.FromBytes(std::string()));
    int cut = 0;
    for (size_t size = 0; size < bytes.size(); size += 7) cut += read.FromBytes(bytes.substr(0, size)) ? 1 : 0;
    CHECK_EQ(cut, 0);
    CHECK_MSG(!read.FromBytes(bytes + "x"), "a byte too many");
    std::string magic = bytes;
    magic[0] ^= 1;
    CHECK_MSG(!read.FromBytes(magic), "not a vision store");
    std::string teams = bytes;
    teams[29] = char(33);   // the team count, past what a grid holds
    CHECK_MSG(!read.FromBytes(teams), "33 teams");
    CHECK(read.ToBytes() == before);
}

static entt::entity terrain(entt::registry& registry, const glm::vec3& position, float heightScale, uint32_t width = 17, uint32_t depth = 13) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = position;
    HeightfieldColliderComponent collider;
    collider.width = width;
    collider.depth = depth;
    collider.heightScale = heightScale;
    registry.emplace<HeightfieldColliderComponent>(e, collider);
    EntityIds::Assign(registry, e);
    return e;
}

// What a cell's ground should be: the terrain's own surface under the cell's middle, asked of the collision field directly; 0 where there is no surface.
static int32_t expectedGround(entt::registry& registry, entt::entity e, int x, int y, bool& covered) {
    const auto& transform = registry.get<TransformComponent>(e);
    const Heightfield* field = HeightfieldCache::For(registry).Read(registry.get<HeightfieldColliderComponent>(e));
    const float scale = transform.scale.x;
    const float localX = (static_cast<float>(x) + 0.5f - transform.position.x) / scale;
    const float localZ = (static_cast<float>(y) + 0.5f - transform.position.z) / scale;
    float height = 0.0f;
    covered = field != nullptr && field->HeightAt(localX, localZ, height);
    return covered ? static_cast<int32_t>(std::floor(double(transform.position.y + scale * height) * 1000.0 + 0.5)) : 0;
}

static void testTheTerrainIsTheGround() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config(32, 24, 1)));
    const entt::entity low = terrain(registry, glm::vec3(10.0f, 0.5f, 8.0f), 6.0f);
    CHECK(VisionSystem::StampTerrain(registry) > 100);
    const VisionState* state = VisionSystem::Find(registry);
    int wrong = 0;
    int raised = 0;
    for (int y = 0; y < 24; ++y)
        for (int x = 0; x < 32; ++x) {
            bool covered = false;
            const int32_t want = expectedGround(registry, low, x, y, covered);
            wrong += state->Grid().GroundAt(x, y) != want;
            raised += want > 1000;
        }
    CHECK_EQ(wrong, 0);
    CHECK_MSG(raised > 40, "control: the terrain is not flat: " + std::to_string(raised));

    // A scale, and a second terrain over the first: the highest wins.
    registry.get<TransformComponent>(low).scale = glm::vec3(2.0f);
    const entt::entity high = terrain(registry, glm::vec3(20.0f, 3.0f, 10.0f), 2.0f, 9, 9);
    CHECK(VisionSystem::StampTerrain(registry) > 200);
    state = VisionSystem::Find(registry);
    int both = 0;
    wrong = 0;
    for (int y = 0; y < 24; ++y)
        for (int x = 0; x < 32; ++x) {
            bool a = false;
            bool b = false;
            const int32_t first = expectedGround(registry, low, x, y, a);
            const int32_t second = expectedGround(registry, high, x, y, b);
            const int32_t want = a && b ? std::max(first, second) : (a ? first : second);
            both += a && b;
            wrong += state->Grid().GroundAt(x, y) != want;
        }
    CHECK_EQ(wrong, 0);
    CHECK_MSG(both > 20, "the two overlap: " + std::to_string(both));

    // What the solver does not collide as ground is not ground: the grid is flat again.
    registry.destroy(high);
    const auto flat = [&] {
        const uint32_t under = VisionSystem::StampTerrain(registry);
        const VisionState* now = VisionSystem::Find(registry);
        int nonzero = 0;
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 32; ++x) nonzero += now->Grid().GroundAt(x, y) != 0;
        return under == 0 && nonzero == 0;
    };
    registry.get<HeightfieldColliderComponent>(low).isTrigger = true;
    CHECK_MSG(flat(), "a trigger");
    registry.get<HeightfieldColliderComponent>(low).isTrigger = false;
    CHECK_EQ(VisionSystem::StampTerrain(registry, ~registry.get<HeightfieldColliderComponent>(low).layer), uint32_t{0});
    Activation::SetActive(registry, low, false);
    CHECK_MSG(flat(), "switched off");
    Activation::SetActive(registry, low, true);
    registry.emplace<SphereColliderComponent>(low);
    CHECK_MSG(flat(), "an entity with a sphere is a sphere");
    registry.remove<SphereColliderComponent>(low);
    registry.get<TransformComponent>(low).rotation = glm::vec3(0.4f, 0.0f, 0.0f);
    CHECK_MSG(flat(), "a tilted terrain is not stamped");
    registry.get<TransformComponent>(low).rotation = glm::vec3(0.0f);
    CHECK_MSG(!flat(), "control: and level again it is");

    entt::registry plane;
    VisionConfig xy = config();
    xy.bounds.plane = NavBounds::Plane::XY;
    CHECK(VisionSystem::Configure(plane, xy));
    terrain(plane, glm::vec3(10.0f, 0.0f, 8.0f), 6.0f);
    CHECK_MSG(VisionSystem::StampTerrain(plane) == 0, "a top-down 2D game has no heights");
    entt::registry none;
    CHECK(VisionSystem::StampTerrain(none) == 0);
}

// Hills hide what flat ground showed, and the watchers that were already there look again.
static void testHillsHide() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config(32, 24, 1)));
    unit(registry, at(4, 8), 0, 24.0f, 1.0f);
    VisionSystem::Update(registry);
    const auto visible = [&] {
        int n = 0;
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 32; ++x) n += VisionSystem::IsVisible(registry, 0, x, y);
        return n;
    };
    const int before = visible();
    const uint64_t flatHash = StateHash::Compute(registry);
    terrain(registry, glm::vec3(10.0f, 0.0f, 8.0f), 9.0f, 21, 17);
    CHECK(VisionSystem::StampTerrain(registry) > 0);
    CHECK_MSG(StateHash::Compute(registry) != flatHash, "the ground is state");
    CHECK_EQ(visible(), before);   // until the update
    VisionSystem::Update(registry);
    CHECK_MSG(visible() < before - 20, "hills hide: " + std::to_string(visible()) + " of " + std::to_string(before));
    VisionState read;
    CHECK(read.FromBytes(VisionSystem::Find(registry)->ToBytes()));
    int differing = 0;
    for (int y = 0; y < 24; ++y)
        for (int x = 0; x < 32; ++x) differing += read.Grid().GroundAt(x, y) != VisionSystem::Find(registry)->Grid().GroundAt(x, y);
    CHECK_EQ(differing, 0);
}

static entt::entity drawn(entt::registry& registry, entt::entity e, entt::entity parent = entt::null, bool visible = true) {
    if (!registry.all_of<TransformComponent>(e)) registry.emplace<TransformComponent>(e);
    registry.emplace<RenderableComponent>(e).isVisible = visible;
    if (parent != entt::null) registry.emplace<HierarchyComponent>(e, HierarchyComponent{parent});
    return e;
}

static bool shown(const entt::registry& registry, entt::entity e) { return registry.get<RenderableComponent>(e).isVisible; }

static void testUnseenUnitsAreHidden() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config(32, 24, 1)));
    const entt::entity mine = drawn(registry, unit(registry, at(4, 4), 0, 6.0f), entt::null, false);   // left hidden by an earlier save
    const entt::entity near = drawn(registry, unit(registry, at(7, 4), 1));
    const entt::entity far = drawn(registry, unit(registry, at(24, 16), 1));
    const entt::entity turret = drawn(registry, registry.create(), far);
    const entt::entity flag = drawn(registry, registry.create(), turret);
    const entt::entity stowed = drawn(registry, registry.create(), far, false);   // hidden by the game
    const entt::entity crate = drawn(registry, registry.create());
    VisionSystem::Update(registry);

    FogHider hider;
    hider.Apply(registry, 0);
    CHECK(shown(registry, mine) && shown(registry, near) && shown(registry, crate));
    CHECK(!shown(registry, far) && !shown(registry, turret) && !shown(registry, flag) && !shown(registry, stowed));
    CHECK_EQ(hider.HiddenCount(), size_t{3});
    hider.Apply(registry, 0);
    CHECK_EQ(hider.HiddenCount(), size_t{3});

    registry.get<TransformComponent>(far).position = at(6, 6);
    VisionSystem::Update(registry);
    hider.Apply(registry, 0);
    CHECK(shown(registry, far) && shown(registry, turret) && shown(registry, flag));
    CHECK_MSG(!shown(registry, stowed), "what the game hid stays hidden");
    CHECK_EQ(hider.HiddenCount(), size_t{0});

    // From the other side: its own units, and what it sees.
    registry.get<TransformComponent>(far).position = at(24, 16);
    VisionSystem::Update(registry);
    hider.Apply(registry, 1);
    CHECK(shown(registry, far) && shown(registry, mine) == VisionSystem::Sees(registry, 1, mine));
    hider.Apply(registry, 0);
    CHECK(!shown(registry, far));

    // A save written while something is hidden is put right by the next hider's first call once it is seen; a spectator and Restore show everything again.
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, snapshot).ok);
    CHECK(VisionSystem::Configure(loaded, config(32, 24, 1)));
    VisionSystem::Update(loaded);
    int saved = 0;
    for (const entt::entity e : loaded.view<VisionComponent>()) saved += loaded.get<RenderableComponent>(e).isVisible ? 0 : 1;
    CHECK_MSG(saved == 1, "control: the save holds the hidden unit: " + std::to_string(saved));
    FogHider fresh;
    fresh.Apply(loaded, 1);   // its own team: nothing of it stays hidden
    int wrong = 0;
    for (const entt::entity e : loaded.view<VisionComponent>()) {
        wrong += loaded.get<RenderableComponent>(e).isVisible != VisionSystem::Sees(loaded, 1, e);
        wrong += loaded.get<VisionComponent>(e).team == 1 && !loaded.get<RenderableComponent>(e).isVisible;
    }
    CHECK_EQ(wrong, 0);

    hider.Apply(registry, 0);
    hider.Apply(registry, 9);
    CHECK(shown(registry, far) && shown(registry, turret));
    CHECK_EQ(hider.HiddenCount(), size_t{0});
    hider.Apply(registry, 0);
    hider.Restore(registry);
    CHECK(shown(registry, far) && shown(registry, turret) && !shown(registry, stowed));
    hider.Apply(registry, 0);
    VisionSystem::Remove(registry);
    hider.Apply(registry, 0);
    CHECK_MSG(shown(registry, far) && shown(registry, turret), "no store: no fog");

    // A destroyed entity's identifier given to another is not shown by mistake.
    CHECK(VisionSystem::Configure(registry, config(32, 24, 1)));
    VisionSystem::Update(registry);
    hider.Apply(registry, 0);
    registry.destroy(flag);
    const entt::entity other = drawn(registry, registry.create(), entt::null, false);
    EntityIds::Assign(registry, other);
    hider.Restore(registry);
    CHECK(!shown(registry, other) && shown(registry, far));
}

static void testTheFogPicture() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, config(32, 24, 1)));
    const entt::entity scout = unit(registry, at(5, 6), 0, 5.0f);
    building(registry, at(8, 6), glm::vec2(0.4f, 1.0f), 4.0f);
    VisionSystem::Update(registry);
    registry.get<TransformComponent>(scout).position = at(14, 14);
    VisionSystem::Update(registry);
    const VisionState& state = *VisionSystem::Find(registry);

    FogColours colours;
    colours.unexplored = {10, 20, 30, 255};
    colours.explored = {40, 50, 60, 140};
    colours.visible = {70, 80, 90, 0};
    FogImage hard;
    CHECK(ComposeFog(state, 0, colours, false, hard));
    CHECK(hard.width == 32 && hard.height == 24 && hard.rgba.size() == size_t{32} * 24 * 4);
    if (hard.rgba.size() != size_t{32} * 24 * 4) return;
    int wrong = 0;
    int kinds[3] = {0, 0, 0};
    for (int y = 0; y < 24; ++y)
        for (int x = 0; x < 32; ++x) {
            const bool visible = VisionSystem::IsVisible(registry, 0, x, y);
            const bool explored = VisionSystem::IsExplored(registry, 0, x, y);
            ++kinds[visible ? 2 : (explored ? 1 : 0)];
            const std::array<uint8_t, 4>& want = visible ? colours.visible : (explored ? colours.explored : colours.unexplored);
            for (int c = 0; c < 4; ++c) wrong += hard.rgba[size_t(y * 32 + x) * 4 + c] != want[c];
        }
    CHECK_EQ(wrong, 0);
    CHECK_MSG(kinds[0] > 100 && kinds[1] > 20 && kinds[2] > 40, "all three states are there");

    // Smooth: twice the size, each pixel the rounded mean of the nine around it in the doubled hard picture.
    FogImage soft;
    CHECK(ComposeFog(state, 0, colours, true, soft));
    CHECK(soft.width == 64 && soft.height == 48 && soft.rgba.size() == size_t{64} * 48 * 4);
    if (soft.rgba.size() != size_t{64} * 48 * 4) return;
    wrong = 0;
    int between = 0;
    for (int y = 0; y < 48; ++y)
        for (int x = 0; x < 64; ++x)
            for (int c = 0; c < 4; ++c) {
                int sum = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int sx = std::clamp(x + dx, 0, 63) / 2;
                        const int sy = std::clamp(y + dy, 0, 47) / 2;
                        sum += hard.rgba[size_t(sy * 32 + sx) * 4 + c];
                    }
                const int got = soft.rgba[size_t(y * 64 + x) * 4 + c];
                wrong += got != (sum + 4) / 9;
                between += c == 3 && got != 0 && got != 140 && got != 255;
            }
    CHECK_EQ(wrong, 0);
    CHECK_MSG(between > 40, "the edges are soft");
    FogImage none;
    CHECK(!ComposeFog(state, 2, colours, true, none) && none.width == 0 && none.rgba.empty());
}

// ---- what else the fog hides when a game asks (FogExtras): particles, beams, lights and the world's UI ----------------------------------------------------------------------------

static void addOneParticle(entt::registry& registry, entt::entity e) {
    ParticleEmitterComponent& emitter = registry.emplace<ParticleEmitterComponent>(e);
    emitter.emitRate = 0.0f;
    Particle particle;
    particle.position = glm::vec3(0.0f);
    particle.lifetime = 100.0f;
    particle.maxLifetime = 100.0f;
    particle.active = true;
    emitter.particles.push_back(particle);
}

static void addABeam(entt::registry& registry, entt::entity e) {
    BeamComponent& beam = registry.emplace<BeamComponent>(e);
    beam.start = glm::vec3(4.0f, 1.0f, 4.0f);
    beam.end = glm::vec3(6.0f, 1.0f, 4.0f);
}

// The colour of one red thing in the HUD of one frame: how many pure red vertices there are.
static size_t redVertices(entt::registry& registry, const glm::mat4& viewProj) {
    const UIRect view{glm::vec2(0.0f), glm::vec2(1600.0f, 900.0f)};
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1600.0f, 900.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f, -4000.0f);
    UISystem::Render(registry, view, pointer, UICanvas::UIKeyboard{}, viewProj);
    ImGui::End();
    ImGui::Render();
    size_t red = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        for (const ImDrawVert& v : data->CmdLists[list]->VtxBuffer) red += v.col == IM_COL32(255, 0, 0, 255) ? 1 : 0;
    }
    return red;
}

struct FogScene {
    entt::registry registry;
    entt::entity mine{}, far{}, child{}, stray{};
    FogHider hider;

    FogScene() {
        EntityIds::Attach(registry);
        CHECK(VisionSystem::Configure(registry, config(32, 24, 1)));
        mine = drawn(registry, unit(registry, at(4, 4), 0, 6.0f));
        far = drawn(registry, unit(registry, at(24, 16), 1));
        child = drawn(registry, registry.create(), far);
        stray = drawn(registry, registry.create());
        VisionSystem::Update(registry);
    }

    void apply(const FogExtras& extras) {
        hider.extras = extras;
        hider.Apply(registry, 0);
    }
};

static void testNothingElseIsHiddenUntilAGameAsks() {
    FogScene scene;
    scene.apply(FogExtras{});
    CHECK(FogHides(scene.registry, scene.child));
    for (const entt::entity e : {scene.far, scene.child}) {
        CHECK(!FogHidesPart(scene.registry, e, &FogExtras::particles));
        CHECK(!FogHidesPart(scene.registry, e, &FogExtras::beams));
        CHECK(!FogHidesPart(scene.registry, e, &FogExtras::lights));
        CHECK(!FogHidesPart(scene.registry, e, &FogExtras::worldUi));
    }
    // Each part is its own switch, and it is about what the fog hides: a unit the team sees, and a thing that is nobody's, stay.
    for (bool FogExtras::*part : {&FogExtras::particles, &FogExtras::beams, &FogExtras::lights, &FogExtras::worldUi}) {
        FogExtras one;
        one.*part = true;
        scene.apply(one);
        CHECK(FogHidesPart(scene.registry, scene.far, part) && FogHidesPart(scene.registry, scene.child, part));
        CHECK(!FogHidesPart(scene.registry, scene.mine, part) && !FogHidesPart(scene.registry, scene.stray, part));
        int others = 0;
        for (bool FogExtras::*other : {&FogExtras::particles, &FogExtras::beams, &FogExtras::lights, &FogExtras::worldUi}) {
            if (other != part && FogHidesPart(scene.registry, scene.child, other)) ++others;
        }
        CHECK_EQ(others, 0);
    }
    FogExtras all;
    all.particles = all.beams = all.lights = all.worldUi = true;
    scene.apply(all);
    CHECK(FogHidesPart(scene.registry, scene.child, &FogExtras::particles));
    scene.hider.Restore(scene.registry);
    CHECK(!FogHidesPart(scene.registry, scene.child, &FogExtras::particles));
    scene.apply(all);
    scene.hider.Apply(scene.registry, 9);   // a spectator sees everything
    CHECK(!FogHidesPart(scene.registry, scene.child, &FogExtras::particles));
}

static void testTheFogHidesParticlesBeamsAndLights() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    addOneParticle(registry, scene.child);
    addOneParticle(registry, scene.mine);
    addABeam(registry, scene.far);
    addABeam(registry, scene.mine);
    registry.emplace<LightComponent>(scene.child).type = static_cast<int>(LightType::Point);
    registry.emplace<LightComponent>(scene.mine).type = static_cast<int>(LightType::Point);

    const glm::vec3 eye(16.0f, 30.0f, 12.5f);
    const glm::mat4 view = glm::lookAtRH(eye, glm::vec3(16.0f, 0.0f, 12.0f), glm::vec3(0.0f, 0.0f, -1.0f));
    const Frustum frustum = Frustum::FromMatrix(glm::perspectiveRH_ZO(1.5f, 1.0f, 0.1f, 200.0f) * view);
    std::vector<RenderSystem::ParticleDraw> draws;
    std::vector<glm::mat4> models;
    const auto gather = [&]() {
        RenderSystem::GatherEffectDraws(registry, frustum, eye, draws, models);
        size_t beams = 0;
        for (const RenderSystem::ParticleDraw& draw : draws) beams += draw.model >= 0 ? 1 : 0;
        return std::pair<size_t, size_t>(draws.size() - beams, beams);
    };

    scene.apply(FogExtras{});
    CHECK(gather() == (std::pair<size_t, size_t>(2, 2)));   // the control: today, a hidden unit's particles and beam are drawn
    CHECK_EQ(SelectLights(registry, eye, 8).size(), size_t{2});

    FogExtras extras;
    extras.particles = true;
    scene.apply(extras);
    CHECK(gather() == (std::pair<size_t, size_t>(1, 2)));
    extras.particles = false;
    extras.beams = true;
    scene.apply(extras);
    CHECK(gather() == (std::pair<size_t, size_t>(2, 1)));
    CHECK_EQ(SelectLights(registry, eye, 8).size(), size_t{2});
    extras.lights = true;
    scene.apply(extras);
    const std::vector<entt::entity> lights = SelectLights(registry, eye, 8);
    CHECK(lights == std::vector<entt::entity>{scene.mine});
    // A hidden light takes no slot: with room for one, the seen one is chosen.
    CHECK(SelectLights(registry, at(24, 16), 1) == std::vector<entt::entity>{scene.mine});
    // A 2D light is a light: one on a hidden unit lights no sprite.
    registry.emplace<Light2DComponent>(scene.far);
    std::vector<GpuLight2D> packed;
    CHECK_EQ(Light2D::GatherLights2D(registry, packed, 8), 0u);
    scene.apply(FogExtras{});
    CHECK_EQ(Light2D::GatherLights2D(registry, packed, 8), 1u);   // the control

    // Once seen, all of it is back.
    registry.get<TransformComponent>(scene.far).position = at(6, 6);
    VisionSystem::Update(registry);
    scene.hider.Apply(registry, 0);
    CHECK(gather() == (std::pair<size_t, size_t>(2, 2)));
    CHECK_EQ(SelectLights(registry, eye, 8).size(), size_t{2});
}

static void testTheFogHidesEffectsThatFollowOrBelongToAHiddenUnit() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    EffectsWorld& effects = EffectsWorld::For(registry);
    const glm::vec3 eye(16.0f, 30.0f, 12.5f);
    const glm::mat4 view = glm::lookAtRH(eye, glm::vec3(16.0f, 0.0f, 12.0f), glm::vec3(0.0f, 0.0f, -1.0f));
    const Frustum frustum = Frustum::FromMatrix(glm::perspectiveRH_ZO(1.5f, 1.0f, 0.1f, 200.0f) * view);

    BeamComponent style;
    const entt::entity followed = effects.Tracer(at(1, 1), at(3, 1), 0.001f, style);   // follows the far unit
    const entt::entity owned = effects.Tracer(at(1, 2), at(3, 2), 0.001f, style);      // only belongs to it
    const entt::entity loose = effects.Tracer(at(1, 3), at(3, 3), 0.001f, style);      // nobody's
    CHECK(followed != entt::null && owned != entt::null && loose != entt::null);
    CHECK(effects.Follow(registry, followed, scene.far));
    CHECK(effects.SetOwner(registry, owned, scene.child));
    CHECK(!effects.SetOwner(registry, entt::null, scene.far));
    EffectsWorld::Advance(registry, 0.01f);
    for (const entt::entity root : {followed, owned, loose}) {
        addOneParticle(effects.Registry(), root);
        LightComponent& light = effects.Registry().emplace<LightComponent>(root);
        light.type = static_cast<int>(LightType::Point);
    }

    std::vector<RenderSystem::ParticleDraw> draws;
    std::vector<glm::mat4> models;
    const auto gather = [&]() {
        RenderSystem::GatherEffectDraws(registry, frustum, eye, draws, models, &effects.Registry());
        size_t beams = 0;
        for (const RenderSystem::ParticleDraw& draw : draws) beams += draw.model >= 0 ? 1 : 0;
        return std::pair<size_t, size_t>(draws.size() - beams, beams);
    };

    scene.apply(FogExtras{});
    CHECK(gather() == (std::pair<size_t, size_t>(3, 3)));   // the control
    CHECK(effects.HiddenByFog(registry, &FogExtras::particles).empty());
    CHECK_EQ(effects.Lights(8).size(), size_t{3});

    FogExtras extras;
    extras.particles = true;
    scene.apply(extras);
    CHECK(gather() == (std::pair<size_t, size_t>(1, 3)));
    extras.particles = false;
    extras.beams = true;
    scene.apply(extras);
    CHECK(gather() == (std::pair<size_t, size_t>(3, 1)));
    extras.lights = true;
    scene.apply(extras);
    const std::vector<entt::entity> hidden = effects.HiddenByFog(registry, &FogExtras::lights);
    CHECK_EQ(hidden.size(), size_t{2});
    const std::vector<entt::entity> lights = effects.Lights(8, &hidden);
    CHECK(lights == std::vector<entt::entity>{loose});
    CHECK(effects.Lights(1, &hidden) == std::vector<entt::entity>{loose});   // a hidden one takes no room

    registry.get<TransformComponent>(scene.far).position = at(6, 6);
    VisionSystem::Update(registry);
    scene.hider.Apply(registry, 0);
    CHECK(gather() == (std::pair<size_t, size_t>(3, 3)));

    // A unit that dies unseen leaves its effect hidden where it was, for the parts asked for and no others; one seen die leaves it shown.
    registry.get<TransformComponent>(scene.far).position = at(24, 16);
    VisionSystem::Update(registry);
    scene.hider.Apply(registry, 0);
    EffectsWorld::Advance(registry, 0.01f);
    registry.destroy(scene.child);
    registry.destroy(scene.far);
    CHECK((effects.HiddenByFog(registry, &FogExtras::lights) == std::vector<entt::entity>{followed, owned}));
    CHECK(effects.HiddenByFog(registry, &FogExtras::particles).empty());
    CHECK(effects.Follow(registry, followed, scene.mine));
    CHECK(effects.HiddenByFog(registry, &FogExtras::lights) == std::vector<entt::entity>{owned});
    EffectsWorld::Advance(registry, 0.01f);
    registry.destroy(scene.mine);
    CHECK(effects.HiddenByFog(registry, &FogExtras::lights) == std::vector<entt::entity>{owned});
}

// A unit that dies between the tick that made its effect and the next Advance (a killing hit, a shooter that dies as it fires) leaves its effect unseen too: the fog is asked when the
// owner or the target is given, not only at an Advance.
static void testAnEffectOfAUnitThatDiesBeforeTheNextAdvanceStaysUnseen() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    EffectsWorld& effects = EffectsWorld::For(registry);
    FogExtras extras;
    extras.particles = true;
    scene.apply(extras);

    BeamComponent style;
    const entt::entity followed = effects.Tracer(at(1, 1), at(3, 1), 0.001f, style);   // follows the far unit
    const entt::entity owned = effects.Tracer(at(1, 2), at(3, 2), 0.001f, style);      // only belongs to it
    const entt::entity ofMine = effects.Tracer(at(1, 3), at(3, 3), 0.001f, style);     // the control: a seen unit's
    CHECK(effects.Follow(registry, followed, scene.far));
    CHECK(effects.SetOwner(registry, owned, scene.child));
    CHECK(effects.SetOwner(registry, ofMine, scene.mine));
    registry.destroy(scene.child);
    registry.destroy(scene.far);
    registry.destroy(scene.mine);
    CHECK((effects.HiddenByFog(registry, &FogExtras::particles) == std::vector<entt::entity>{followed, owned}));
    EffectsWorld::Advance(registry, 0.01f);
    scene.hider.Apply(registry, 0);
    CHECK((effects.HiddenByFog(registry, &FogExtras::particles) == std::vector<entt::entity>{followed, owned}));
}

// An ejected casing is its shooter's too: it is drawn as a beam, so a hidden shooter's casing goes with its beams.
static void testAnEjectedCasingBelongsToItsShooter() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_vision";
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / "shell.prefab";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "{\n \"Version\": 2, \"Tag\": \"shell\",\n"
            << " \"Transform\": {\"Position\": [0,0,0], \"Rotation\": [0,0,0], \"Scale\": [1,1,1]},\n"
            << " \"Script\": {\"Name\": \"TimedDestroyScript\", \"Enabled\": true, \"Parameters\": {\"Lifetime\": 5}},\n"
            << " \"Beam\": {\"Start\": [-0.015,0,0], \"End\": [0.015,0,0], \"Width\": 0.012},\n"
            << " \"HasRenderable\": false\n}\n";
    }
    const entt::entity shot = registry.create();
    registry.emplace<TransformComponent>(shot).position = at(24, 16);
    ProjectileComponent& projectile = registry.emplace<ProjectileComponent>(shot);
    projectile.velocity = glm::vec3(10.0f, 0.0f, 0.0f);
    projectile.owner = EntityRef{EntityIds::Of(registry, scene.far)};
    registry.emplace<WeaponFeedbackComponent>(shot).casingPrefab = path.generic_string();
    EntityIds::Assign(registry, shot);
    WeaponEffects::BeforeProjectiles(registry, 1.0f / 60.0f);

    EffectsWorld* effects = EffectsWorld::Find(registry);
    CHECK(effects != nullptr);
    if (effects == nullptr) return;
    CHECK_EQ(effects->Live(), size_t{1});
    FogExtras extras;
    extras.beams = true;
    scene.apply(extras);
    CHECK_EQ(effects->HiddenByFog(registry, &FogExtras::beams).size(), size_t{1});
    registry.get<TransformComponent>(scene.far).position = at(6, 6);
    VisionSystem::Update(registry);
    scene.hider.Apply(registry, 0);
    CHECK(effects->HiddenByFog(registry, &FogExtras::beams).empty());
}

static void testAMuzzleFlashBelongsToItsShooter() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_vision";
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / "flash.prefab";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "{\n \"Version\": 2, \"Tag\": \"flash\",\n"
            << " \"Transform\": {\"Position\": [0,0,0], \"Rotation\": [0,0,0], \"Scale\": [1,1,1]},\n"
            << " \"Script\": {\"Name\": \"TimedDestroyScript\", \"Enabled\": true, \"Parameters\": {\"Lifetime\": 5}},\n"
            << " \"HasRenderable\": false\n}\n";
    }
    const entt::entity shot = registry.create();
    registry.emplace<TransformComponent>(shot).position = at(24, 16);
    ProjectileComponent& projectile = registry.emplace<ProjectileComponent>(shot);
    projectile.velocity = glm::vec3(10.0f, 0.0f, 0.0f);
    projectile.owner = EntityRef{EntityIds::Of(registry, scene.far)};
    registry.emplace<WeaponFeedbackComponent>(shot).muzzlePrefab = path.generic_string();
    EntityIds::Assign(registry, shot);
    WeaponEffects::BeforeProjectiles(registry, 1.0f / 60.0f);

    EffectsWorld* effects = EffectsWorld::Find(registry);
    CHECK(effects != nullptr);
    if (effects == nullptr) return;
    CHECK_EQ(effects->Live(), size_t{1});
    FogExtras extras;
    extras.particles = true;
    scene.apply(extras);
    CHECK_EQ(effects->HiddenByFog(registry, &FogExtras::particles).size(), size_t{1});
    registry.get<TransformComponent>(scene.far).position = at(6, 6);
    VisionSystem::Update(registry);
    scene.hider.Apply(registry, 0);
    CHECK(effects->HiddenByFog(registry, &FogExtras::particles).empty());

    // A hit on a unit the fog hides is hidden with it; a hit on the ground is not.
    registry.get<TransformComponent>(scene.far).position = at(24, 16);
    VisionSystem::Update(registry);
    scene.hider.Apply(registry, 0);
    const std::filesystem::path table = folder / "hit.surfaces";
    {
        std::ofstream out(table, std::ios::binary | std::ios::trunc);
        out << "{\"Version\": 1, \"Surfaces\": [{\"Id\": 0, \"Name\": \"any\", \"ImpactEffect\": \"" << path.generic_string() << "\"}]}\n";
    }
    WeaponEffects::ImpactSite site;
    site.point = at(24, 16);
    site.table = table.generic_string();
    site.on = scene.far;
    const entt::entity onUnit = WeaponEffects::Impact(registry, site);
    site.on = entt::null;
    const entt::entity onGround = WeaponEffects::Impact(registry, site);
    CHECK(onUnit != entt::null && onGround != entt::null);
    const std::vector<entt::entity> hidden = effects->HiddenByFog(registry, &FogExtras::particles);
    CHECK(std::find(hidden.begin(), hidden.end(), onUnit) != hidden.end());
    CHECK(std::find(hidden.begin(), hidden.end(), onGround) == hidden.end());

    // A shooter that dies on the tick it fires, and a unit that the hit kills in that tick, both before the effects world has advanced once: neither effect is shown.
    FogScene dying;
    dying.apply(extras);   // the last frame's: the far unit is hidden
    const entt::entity second = dying.registry.create();
    dying.registry.emplace<TransformComponent>(second).position = at(24, 16);
    ProjectileComponent& again = dying.registry.emplace<ProjectileComponent>(second);
    again.velocity = glm::vec3(10.0f, 0.0f, 0.0f);
    again.owner = EntityRef{EntityIds::Of(dying.registry, dying.far)};
    dying.registry.emplace<WeaponFeedbackComponent>(second).muzzlePrefab = path.generic_string();
    EntityIds::Assign(dying.registry, second);
    WeaponEffects::BeforeProjectiles(dying.registry, 1.0f / 60.0f);
    site.on = dying.far;
    const entt::entity killed = WeaponEffects::Impact(dying.registry, site);
    site.on = entt::null;
    const entt::entity spared = WeaponEffects::Impact(dying.registry, site);
    dying.registry.destroy(dying.far);
    EffectsWorld* theirs = EffectsWorld::Find(dying.registry);
    CHECK(theirs != nullptr && killed != entt::null && spared != entt::null);
    if (theirs == nullptr) return;
    CHECK_EQ(theirs->Live(), size_t{3});
    const std::vector<entt::entity> left = theirs->HiddenByFog(dying.registry, &FogExtras::particles);
    CHECK_EQ(left.size(), size_t{2});   // the flash and the hit on the unit
    CHECK(std::find(left.begin(), left.end(), killed) != left.end());
    CHECK(std::find(left.begin(), left.end(), spared) == left.end());
}

// A limb of a ragdoll (HP8) is a body of its own with no parent: a shot that strikes it strikes the unit, so what comes of it goes with the unit, hidden or seen, and after the
// bodies are gone.
static void testAHitOnARagdollLimbOfAHiddenUnitIsHidden() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    // The bodies as RagdollSystem makes them: a transform, the bone's component with its owner, and no HierarchyComponent.
    const auto limbOf = [&](entt::entity owner, const glm::vec3& where) {
        const entt::entity body = registry.create();
        registry.emplace<TransformComponent>(body).position = where;
        registry.emplace<RagdollBoneComponent>(body, owner, 0u);
        return body;
    };
    const entt::entity theirs = limbOf(scene.far, at(24, 16));
    const entt::entity ours = limbOf(scene.mine, at(4, 4));
    const entt::entity arrow = drawn(registry, registry.create(), theirs);   // stuck in the arm: drawn, and hidden with the unit

    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_vision";
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / "flash.prefab";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "{\n \"Version\": 2, \"Tag\": \"flash\",\n"
            << " \"Transform\": {\"Position\": [0,0,0], \"Rotation\": [0,0,0], \"Scale\": [1,1,1]},\n"
            << " \"Script\": {\"Name\": \"TimedDestroyScript\", \"Enabled\": true, \"Parameters\": {\"Lifetime\": 5}},\n"
            << " \"HasRenderable\": false\n}\n";
    }
    const std::filesystem::path table = folder / "hit.surfaces";
    {
        std::ofstream out(table, std::ios::binary | std::ios::trunc);
        out << "{\"Version\": 1, \"Surfaces\": [{\"Id\": 0, \"Name\": \"any\", \"ImpactEffect\": \"" << path.generic_string() << "\"}]}\n";
    }

    FogExtras extras;
    extras.particles = true;
    scene.apply(extras);
    CHECK_MSG(FogHides(registry, theirs), "a limb of a hidden unit is hidden");
    CHECK(!FogHides(registry, ours));
    CHECK_MSG(!shown(registry, arrow), "and so is what hangs from it");

    WeaponEffects::ImpactSite site;
    site.point = at(24, 16);
    site.table = table.generic_string();
    site.on = theirs;
    const entt::entity onTheirs = WeaponEffects::Impact(registry, site);
    site.on = ours;
    const entt::entity onOurs = WeaponEffects::Impact(registry, site);
    EffectsWorld* effects = EffectsWorld::Find(registry);
    CHECK(effects != nullptr && onTheirs != entt::null && onOurs != entt::null);
    if (effects == nullptr) return;
    const auto hidden = [&](entt::entity effect) {
        const std::vector<entt::entity> all = effects->HiddenByFog(registry, &FogExtras::particles);
        return std::find(all.begin(), all.end(), effect) != all.end();
    };
    CHECK_MSG(hidden(onTheirs), "a hit on a hidden unit's limb is hidden");
    CHECK(!hidden(onOurs));

    // The partial ragdoll is let go, and its bodies with it: the effect is the unit's, and follows it out of the fog and into it again.
    registry.destroy(theirs);
    registry.destroy(ours);
    const auto moveFar = [&](int x, int z) {
        registry.get<TransformComponent>(scene.far).position = at(x, z);
        VisionSystem::Update(registry);
        scene.hider.Apply(registry, 0);
        EffectsWorld::Advance(registry, 0.01f);
    };
    moveFar(6, 6);
    CHECK_MSG(!hidden(onTheirs), "seen now, shown");
    moveFar(24, 16);
    CHECK_MSG(hidden(onTheirs), "and hidden again");
    CHECK(!hidden(onOurs));
}

static void testTheFogHidesWorldUi() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1600.0f, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.IniFilename = nullptr;
    {
        FogScene scene;
        entt::registry& registry = scene.registry;
        // The grid's x and z onto the screen: x 0..32 across, z 0..24 down.
        glm::mat4 viewProj(0.0f);
        viewProj[0] = glm::vec4(1.0f / 16.0f, 0.0f, 0.0f, 0.0f);
        viewProj[2] = glm::vec4(0.0f, 1.0f / 12.0f, 0.0f, 0.0f);
        viewProj[3] = glm::vec4(-1.0f, -1.0f, 0.5f, 1.0f);

        const auto ring = [&](entt::entity e) {
            UIShapeComponent& shape = registry.emplace<UIShapeComponent>(e);
            shape.kind = UIShapeComponent::Kind::Disc;
            shape.worldSpace = true;
            shape.radius = 10.0f;
            shape.color = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
        };
        const auto label = [&](entt::entity e) {
            UITextComponent& text = registry.emplace<UITextComponent>(e);
            text.text = "III";
            text.worldSpace = true;
            text.shadow = false;
            text.color = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
        };
        ring(scene.child);
        label(scene.far);
        FogExtras extras;
        scene.apply(extras);
        CHECK(redVertices(registry, viewProj) > 0);   // the control: today it is drawn
        extras.worldUi = true;
        scene.apply(extras);
        CHECK_EQ(redVertices(registry, viewProj), size_t{0});
        ring(scene.mine);
        const size_t mine = redVertices(registry, viewProj);
        CHECK(mine > 0);                              // what the team sees keeps its bar
        registry.get<TransformComponent>(scene.far).position = at(6, 6);
        VisionSystem::Update(registry);
        scene.hider.Apply(registry, 0);
        CHECK(redVertices(registry, viewProj) > mine);
    }
    ImGui::DestroyContext();
}

static void testTheFogHidesSelectionRingsAndUnitHealthBars() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    const std::vector<entt::entity> selected{scene.mine, scene.far};
    CameraComponent camera;
    camera.position = glm::vec3(16.0f, 30.0f, 12.0f);
    camera.pitch = -89.0f;
    camera.yaw = -90.0f;
    camera.farPlane = 200.0f;
    camera.updateCameraVectors();
    const UIRect view{glm::vec2(0.0f), glm::vec2(1600.0f, 900.0f)};
    const auto ringVertices = [&]() {
        WorldShapes shapes;
        SelectionDraw::Rings(shapes, registry, selected);
        return shapes.Vertices().size();
    };
    const auto bar = [&](entt::entity e) {
        ScreenOverlay overlay;
        const bool drew = SelectionDraw::HealthBar(overlay, registry, camera, view, e, at(16, 12), 0.5f);
        CHECK(drew == !overlay.Quads().empty());
        return drew;
    };

    scene.apply(FogExtras{});
    const size_t both = ringVertices();
    CHECK(both > 0);
    CHECK(bar(scene.mine) && bar(scene.far));   // the control: today both are drawn

    FogExtras extras;
    extras.worldUi = true;
    scene.apply(extras);
    CHECK_EQ(ringVertices(), both / 2);
    CHECK(bar(scene.mine) && !bar(scene.far));
    CHECK(!bar(scene.child));
}

// ---- an effect that belongs to a unit (script ABI 14.19, effects->setOwner; Effects::SetOwner) --------------------------------------------------------------------------------

static void testAnEffectThatBelongsToAUnitIsHiddenWithIt() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    const entt::entity effect = drawn(registry, registry.create());
    const entt::entity spark = drawn(registry, registry.create(), effect);
    const entt::entity ofMine = drawn(registry, registry.create());
    const entt::entity ofTurret = drawn(registry, registry.create());
    addOneParticle(registry, effect);

    const uint64_t before = StateHash::Compute(registry);
    CHECK(Effects::SetOwner(registry, effect, scene.far));
    CHECK(Effects::SetOwner(registry, ofMine, scene.mine));
    CHECK(Effects::SetOwner(registry, ofTurret, scene.child));   // a unit's child goes with its unit
    CHECK_MSG(StateHash::Compute(registry) == before, "who an effect belongs to is presentation");

    // Renderables are always hidden with the unit; particles only when the game asks that of its FogHider.
    scene.apply(FogExtras{});
    CHECK(!shown(registry, effect) && !shown(registry, spark) && !shown(registry, ofTurret) && shown(registry, ofMine));
    CHECK(FogHides(registry, effect) && FogHides(registry, spark) && !FogHides(registry, ofMine));
    CHECK(!FogHidesPart(registry, effect, &FogExtras::particles));
    FogExtras extras;
    extras.particles = true;
    scene.apply(extras);
    CHECK(FogHidesPart(registry, effect, &FogExtras::particles) && !FogHidesPart(registry, ofMine, &FogExtras::particles));
    CHECK_EQ(scene.hider.HiddenCount(), size_t{5});   // far, its child, and the three renderables of the two effects of the hidden unit

    // Seen again: all of it is back.
    registry.get<TransformComponent>(scene.far).position = at(6, 6);
    VisionSystem::Update(registry);
    scene.apply(extras);
    CHECK(shown(registry, effect) && shown(registry, spark) && shown(registry, ofTurret) && !FogHidesPart(registry, effect, &FogExtras::particles));

    // Hidden again, then taken from its owner: seen.
    registry.get<TransformComponent>(scene.far).position = at(24, 16);
    VisionSystem::Update(registry);
    scene.apply(extras);
    CHECK(!shown(registry, effect));
    CHECK(Effects::SetOwner(registry, effect, entt::null));
    CHECK(!registry.all_of<FogOwnerComponent>(effect));
    scene.apply(extras);
    CHECK(shown(registry, effect) && shown(registry, spark) && !shown(registry, ofTurret));

    // Restore (before a save) shows it too, and a spectator sees everything.
    scene.hider.Restore(registry);
    CHECK(shown(registry, ofTurret));
    scene.apply(extras);
    scene.hider.Apply(registry, 9);
    CHECK(shown(registry, ofTurret) && !FogHides(registry, ofTurret));

    // Refused: a gone effect, and an owner that is named and gone. Neither changes what is there.
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    CHECK(!Effects::SetOwner(registry, gone, scene.far));
    CHECK(!Effects::SetOwner(registry, effect, gone));
    CHECK(!registry.all_of<FogOwnerComponent>(effect));
    CHECK(!Effects::SetOwner(registry, entt::null, scene.far));
}

// The answer is taken when the owner is set and kept once the owner is gone: a unit's death effect is unseen when the unit was.
static void testAnEffectKeepsTheFogsAnswerAfterItsOwnerDies() {
    FogScene scene;
    entt::registry& registry = scene.registry;
    scene.apply(FogExtras{});
    const entt::entity dying = drawn(registry, registry.create());
    const entt::entity dyingMine = drawn(registry, registry.create());
    CHECK(Effects::SetOwner(registry, dying, scene.far));        // unseen: taken at once
    CHECK(Effects::SetOwner(registry, dyingMine, scene.mine));   // seen
    CHECK(registry.get<FogOwnerComponent>(dying).unseen && !registry.get<FogOwnerComponent>(dyingMine).unseen);
    registry.destroy(scene.child);
    registry.destroy(scene.far);
    registry.destroy(scene.mine);
    VisionSystem::Update(registry);
    scene.apply(FogExtras{});
    CHECK(!shown(registry, dying) && shown(registry, dyingMine));
    scene.apply(FogExtras{});
    CHECK(!shown(registry, dying) && shown(registry, dyingMine));
}

// A script's playEffect and setOwner in one tick (effects->setOwner, ABI 14.19): applied after the spawns, before the destroys, so an effect of the unit that dies in the same tick is unseen with it.
static void testAScriptGivesAnEffectItsOwner() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_vision";
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / "puff.prefab";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "{\n \"Version\": 2, \"Tag\": \"puff\",\n"
            << " \"Transform\": {\"Position\": [0,0,0], \"Rotation\": [0,0,0], \"Scale\": [1,1,1]},\n"
            << " \"HasRenderable\": false\n}\n";
    }
    const auto run = [&](bool own, bool dies) {
        FogScene scene;
        entt::registry& registry = scene.registry;
        scene.apply(FogExtras{});
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        const float where[3] = {0.0f, 1.0f, 0.0f};
        const SupersonicEntity effect = blocks.effects.playEffect(blocks.effects.opaque, path.generic_string().c_str(), where, nullptr);
        CHECK(effect != SUPERSONIC_ENTITY_NONE);
        const SupersonicEntity owner = ScriptEngine::TokenOf(registry, scene.far);
        if (own) CHECK_EQ(blocks.effects.setOwner(blocks.effects.opaque, effect, owner), 1);
        if (dies) blocks.world.destroyEntity(blocks.world.opaque, owner);
        ScriptEngine::ApplyPendingCommands(registry);
        const entt::entity made = ScriptEngine::EntityOf(registry, effect);
        CHECK(made != entt::null);
        if (made == entt::null) return uint64_t{0};
        drawn(registry, made);
        VisionSystem::Update(registry);
        scene.apply(FogExtras{});
        CHECK_EQ(registry.valid(scene.far), !dies);
        CHECK_MSG(shown(registry, made) == !own, "an effect of a unit that is not seen is not seen");
        return StateHash::Compute(registry);
    };
    for (const bool dies : {false, true}) {
        const uint64_t owned = run(true, dies);
        const uint64_t unowned = run(false, dies);
        CHECK_MSG(owned != 0 && owned == unowned, "and the simulation is the same with and without the call");
    }
}

static void testTheOverlayMesh() {
    for (const bool flat2d : {false, true}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        VisionConfig c = config(6, 4, 1);
        c.bounds.cellSize = 2.0f;
        c.bounds.origin = glm::vec3(1.0f, flat2d ? 20.0f : 0.0f, flat2d ? 0.5f : 3.0f);
        c.bounds.plane = flat2d ? NavBounds::Plane::XY : NavBounds::Plane::XZ;
        CHECK(VisionSystem::Configure(registry, c));
        if (!flat2d) {
            terrain(registry, glm::vec3(6.0f, 0.0f, 7.0f), 5.0f, 9, 7);
            CHECK(VisionSystem::StampTerrain(registry) > 0);
        }
        const VisionState& state = *VisionSystem::Find(registry);
        MeshData mesh;
        BuildFogOverlayMesh(state, 0.25f, mesh);
        CHECK_EQ(mesh.vertices.size(), size_t{7 * 5});
        CHECK_EQ(mesh.indices.size(), size_t{6 * 4 * 6});
        if (mesh.vertices.size() != 35) continue;
        int wrong = 0;
        float highest = 0.0f;
        for (int j = 0; j <= 4; ++j)
            for (int i = 0; i <= 6; ++i) {
                const Vertex& v = mesh.vertices[size_t(j * 7 + i)];
                int32_t ground = -1'000'000;
                for (int y = j - 1; y <= j; ++y)
                    for (int x = i - 1; x <= i; ++x)
                        if (x >= 0 && x < 6 && y >= 0 && y < 4) ground = std::max(ground, state.Grid().GroundAt(x, y));
                const float height = float(ground) / 1000.0f + 0.25f;
                const glm::vec3 want = flat2d ? glm::vec3(1.0f + 2.0f * i, 20.0f - 2.0f * j, 0.75f) : glm::vec3(1.0f + 2.0f * i, height, 3.0f + 2.0f * j);
                wrong += glm::length(v.pos - want) > 1e-4f;
                wrong += glm::length(v.texCoord - glm::vec2(float(i) / 6.0f, float(j) / 4.0f)) > 1e-5f;
                highest = std::max(highest, v.pos.y);
            }
        CHECK_EQ(wrong, 0);
        if (!flat2d) CHECK_MSG(highest > 1.0f, "control: the ground is not flat");
        int facing = 0;
        const glm::vec3 up = flat2d ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
        for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const glm::vec3 a = mesh.vertices[mesh.indices[t]].pos;
            facing += glm::dot(glm::cross(mesh.vertices[mesh.indices[t + 1]].pos - a, mesh.vertices[mesh.indices[t + 2]].pos - a), up) > 0.0f;
        }
        CHECK_EQ(facing, 48);
        CHECK(mesh.boundsMax.x == 13.0f && mesh.boundsMin.x == 1.0f);
    }
}

namespace {

void runTests() {
    const ::test::OwnTempFolder ownTemp("vision");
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
    testConfiguringAStore();
    testWhoIsSeenAndTheEvents();
    testAMovedWatcherLooksAgainOnItsTurn();
    testWhatChangesAtOnce();
    testOffTheGridSeesNothing();
    testBuildingsAndWalls();
    testIncrementalCountsEqualARecomputation();
    testTheHash();
    testAReplacingLoadRemovesTheStore();
    testWhatAnObserverCanSee();
    testTheTerrainIsTheGround();
    testHillsHide();
    testTheStoreAsBytes();
    testAWallSetToWhatItIsChangesNothing();
    testTheComponentsAreSaved();
    testUnseenUnitsAreHidden();
    testNothingElseIsHiddenUntilAGameAsks();
    testTheFogHidesParticlesBeamsAndLights();
    testTheFogHidesEffectsThatFollowOrBelongToAHiddenUnit();
    testAnEffectOfAUnitThatDiesBeforeTheNextAdvanceStaysUnseen();
    testAnEjectedCasingBelongsToItsShooter();
    testAMuzzleFlashBelongsToItsShooter();
    testAHitOnARagdollLimbOfAHiddenUnitIsHidden();
    testTheFogHidesWorldUi();
    testTheFogHidesSelectionRingsAndUnitHealthBars();
    testAnEffectThatBelongsToAUnitIsHiddenWithIt();
    testAnEffectKeepsTheFogsAnswerAfterItsOwnerDies();
    testAScriptGivesAnEffectItsOwner();
    testTheFogPicture();
    testTheOverlayMesh();
    testTheInspectorShowsVisionAndBlocker();
}

} // namespace

TEST_MAIN("test_vision", 7000)
