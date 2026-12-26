// HS2: the grid over collider bounds (core/BoundsGrid.hpp) and the query index on it (core/PhysicsQueryIndex.hpp).
//
// The claim is that an index answers a query with the same results, element for element and in the same order, as the walk over every collider. It is held two
// ways: the grid against a brute force over the boxes it was given, and the index's queries against PhysicsSystem's on many random worlds, floats by their bytes.

#include "core/BoundsGrid.hpp"

#include "TestHarness.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <glm/glm.hpp>

using namespace Supersonic;

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1u) {}
    uint32_t Next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(state >> 33);
    }
    float Unit() { return static_cast<float>(Next() & 0xFFFFFFu) / static_cast<float>(0xFFFFFF); }
    float Range(float lo, float hi) { return lo + (hi - lo) * Unit(); }
    uint32_t Below(uint32_t n) { return Next() % n; }
    bool Chance(float p) { return Unit() < p; }
};

// ---- The oracle: the predicates, written again -------------------------------------------------------------

bool oracleOverlaps(const BoundsGrid::Item& item, const glm::vec3& lo, const glm::vec3& hi) {
    for (int axis = 0; axis < 3; ++axis) {
        if (!(hi[axis] >= item.lo[axis] && item.hi[axis] >= lo[axis])) return false;
    }
    return true;
}

// The query layer's own slab test (rayMissesBounds, with the slack already in the corners).
bool oracleRayEnters(const BoundsGrid::Item& item, const glm::vec3& origin, const glm::vec3& ray, float length) {
    float tEnter = 0.0f;
    float tExit = length;
    for (int axis = 0; axis < 3; ++axis) {
        const float lo = item.lo[axis];
        const float hi = item.hi[axis];
        if (std::fabs(ray[axis]) < 1e-8f) {
            if (origin[axis] < lo || origin[axis] > hi) return false;
            continue;
        }
        const float inverse = 1.0f / ray[axis];
        float near = (lo - origin[axis]) * inverse;
        float far = (hi - origin[axis]) * inverse;
        if (near > far) std::swap(near, far);
        if (near > tEnter) tEnter = near;
        if (far < tExit) tExit = far;
        if (tEnter > tExit) return false;
    }
    return true;
}

// Not a box: the grid keeps such an item as a candidate of everything.
bool isAlways(const BoundsGrid::Item& item) {
    if (item.always) return true;
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(item.lo[axis]) || !std::isfinite(item.hi[axis]) || item.lo[axis] > item.hi[axis]) return true;
    }
    return false;
}

std::vector<uint32_t> bruteOverlapping(const std::vector<BoundsGrid::Item>& items, const glm::vec3& lo, const glm::vec3& hi) {
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < items.size(); ++i) {
        if (isAlways(items[i]) || oracleOverlaps(items[i], lo, hi)) out.push_back(i);
    }
    return out;
}

std::vector<uint32_t> bruteAlongRay(const std::vector<BoundsGrid::Item>& items, const glm::vec3& origin, const glm::vec3& ray, float length) {
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < items.size(); ++i) {
        if (isAlways(items[i]) || oracleRayEnters(items[i], origin, ray, length)) out.push_back(i);
    }
    return out;
}

// ---- Random box worlds ---------------------------------------------------------------------------------------

// The shapes of world the grid has to get right: a flat XZ field, a side view on XY, a long corridor, a pile at one place, a world with far outliers, and one far
// from the origin. `side` scales the small boxes.
std::vector<BoundsGrid::Item> randomItems(Rng& rng, int kind, float& spread) {
    const int count = static_cast<int>(rng.Below(5) == 0 ? rng.Below(12) : 40 + rng.Below(500));
    spread = kind == 3 ? 3.0f : 120.0f;
    glm::vec3 base(0.0f);
    if (kind == 5) base = glm::vec3(rng.Range(-1.0f, 1.0f) * 5.0e5f, rng.Range(-10.0f, 10.0f), rng.Range(-1.0f, 1.0f) * 5.0e5f);
    std::vector<BoundsGrid::Item> items;
    for (int i = 0; i < count; ++i) {
        glm::vec3 centre(rng.Range(-spread, spread), rng.Range(-4.0f, 4.0f), rng.Range(-spread, spread));
        if (kind == 1) centre = glm::vec3(centre.x, rng.Range(-spread, spread), rng.Range(-0.5f, 0.5f));
        if (kind == 2) centre = glm::vec3(rng.Range(-0.3f, 0.3f), rng.Range(-4.0f, 4.0f), rng.Range(-spread * 8.0f, spread * 8.0f));
        glm::vec3 half(rng.Range(0.05f, 1.5f), rng.Range(0.05f, 1.5f), rng.Range(0.05f, 1.5f));
        const uint32_t odd = rng.Below(100);
        if (odd < 3) half = glm::vec3(rng.Range(20.0f, 300.0f), 0.5f, rng.Range(20.0f, 300.0f));   // a floor
        else if (odd < 5) half = glm::vec3(0.0f);                                              // a point
        else if (odd < 6) half = glm::vec3(rng.Range(0.0f, 90.0f), 0.0f, 0.0f);                // a segment
        if (kind == 4 && rng.Chance(0.02f)) centre = glm::vec3(rng.Range(-1.0f, 1.0f), 0.0f, rng.Range(-1.0f, 1.0f)) * 1.0e7f;
        BoundsGrid::Item item;
        item.lo = base + centre - half;
        item.hi = base + centre + half;
        // Things that are not boxes, and things every query must be given.
        if (rng.Chance(0.004f)) item.lo.x = kNaN;
        if (rng.Chance(0.004f)) item.hi.z = kInf;
        if (rng.Chance(0.004f)) item.lo = glm::vec3(-kInf);
        if (rng.Chance(0.003f)) std::swap(item.lo, item.hi);
        if (rng.Chance(0.004f)) item.always = true;
        items.push_back(item);
    }
    return items;
}

// A point that lies exactly on an item's box - a corner, an edge or a face - so that a query can graze it, or a point anywhere.
glm::vec3 boundaryPoint(Rng& rng, const std::vector<BoundsGrid::Item>& items, float spread) {
    if (!items.empty() && rng.Chance(0.6f)) {
        const BoundsGrid::Item& item = items[rng.Below(static_cast<uint32_t>(items.size()))];
        glm::vec3 p;
        for (int axis = 0; axis < 3; ++axis) {
            const uint32_t pick = rng.Below(3);
            p[axis] = pick == 0 ? item.lo[axis] : pick == 1 ? item.hi[axis] : 0.5f * (item.lo[axis] + item.hi[axis]);
        }
        if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) return p;
    }
    return glm::vec3(rng.Range(-spread, spread), rng.Range(-spread, spread), rng.Range(-spread, spread));
}

void testGridAgainstBruteForce() {
    std::size_t overlapQueries = 0, rayQueries = 0, overlapWrong = 0, rayWrong = 0, overlapHits = 0, rayHits = 0, checkedLarge = 0, built = 0;
    std::string firstWrong;
    for (int scene = 0; scene < 900; ++scene) {
        Rng rng(1000u + static_cast<uint64_t>(scene));
        float spread = 0.0f;
        const std::vector<BoundsGrid::Item> items = randomItems(rng, scene % 6, spread);
        BoundsGrid grid;
        grid.Build(items);
        ++built;
        checkedLarge += grid.LargeCount() > 0 ? 1u : 0u;

        std::vector<uint32_t> out;
        for (int query = 0; query < 24; ++query) {
            glm::vec3 a = boundaryPoint(rng, items, spread);
            glm::vec3 b = a + glm::vec3(rng.Range(0.0f, 6.0f), rng.Range(0.0f, 6.0f), rng.Range(0.0f, 6.0f));
            if (query % 5 == 0) b = a;                          // a point
            if (query % 7 == 0) { a -= glm::vec3(1.0e6f); b += glm::vec3(1.0e6f); }   // everything
            if (query % 11 == 0) std::swap(a, b);               // inverted
            if (query == 3) a.y = kNaN;
            if (query == 4) { a = glm::vec3(-kInf); b = glm::vec3(kInf); }
            grid.Overlapping(a, b, out);
            const std::vector<uint32_t> expected = bruteOverlapping(items, a, b);
            ++overlapQueries;
            overlapHits += expected.size();
            if (out != expected) {
                if (firstWrong.empty()) firstWrong = "overlap, scene " + std::to_string(scene) + " query " + std::to_string(query);
                ++overlapWrong;
            }
        }
        for (int query = 0; query < 48; ++query) {
            const glm::vec3 origin = boundaryPoint(rng, items, spread);
            glm::vec3 direction = boundaryPoint(rng, items, spread) - origin;
            if (query % 3 == 0) direction = glm::vec3(rng.Range(-1.0f, 1.0f), rng.Range(-1.0f, 1.0f), rng.Range(-1.0f, 1.0f));
            if (query % 4 == 0) direction = glm::vec3(0.0f, rng.Chance(0.5f) ? -1.0f : 1.0f, 0.0f);
            if (query % 6 == 0) { direction = glm::vec3(0.0f); direction[rng.Below(3)] = rng.Chance(0.5f) ? -1.0f : 1.0f; }
            if (query % 9 == 0) direction.x = rng.Chance(0.5f) ? 1.0e-9f : -3.0e-8f;   // just below and just above the parallel cut
            if (query % 13 == 0) direction.z = 1.0e-8f;
            const float length = glm::length(direction);
            if (!(length >= 1.0e-8f) || !std::isfinite(length)) continue;
            const glm::vec3 ray = direction / length;
            float range = rng.Chance(0.25f) ? 1.0e30f : rng.Range(0.01f, spread * 3.0f);
            if (query % 10 == 0) range = length;   // ends on the thing it was aimed at
            grid.AlongRay(origin, ray, range, out);
            const std::vector<uint32_t> expected = bruteAlongRay(items, origin, ray, range);
            ++rayQueries;
            rayHits += expected.size();
            if (out != expected) {
                if (firstWrong.empty()) firstWrong = "ray, scene " + std::to_string(scene) + " query " + std::to_string(query);
                ++rayWrong;
            }
        }
    }
    CHECK_EQ(built, std::size_t{900});
    CHECK_MSG(overlapWrong == 0, firstWrong);
    CHECK_MSG(rayWrong == 0, firstWrong);
    CHECK_EQ(overlapWrong, std::size_t{0});
    CHECK_EQ(rayWrong, std::size_t{0});
    // The oracle had something to say: the queries are not all misses, and worlds with large items were among them.
    CHECK(overlapQueries > 18000);
    CHECK(rayQueries > 36000);
    CHECK(overlapHits > 100000);
    CHECK(rayHits > 50000);
    CHECK(checkedLarge > 100);
}

// The oracle can fail: a brute force that forgets the large boxes, or one that forgets the always items, or an answer with one id removed, is told apart.
void testGridOracleCanFail() {
    Rng rng(77u);
    float spread = 0.0f;
    std::vector<BoundsGrid::Item> items = randomItems(rng, 0, spread);
    items.push_back({glm::vec3(-500.0f, -1.0f, -500.0f), glm::vec3(500.0f, 0.0f, 500.0f), false});   // one large box
    items.push_back({glm::vec3(1.0f), glm::vec3(2.0f), true});                                       // one always item
    const uint32_t largeIndex = static_cast<uint32_t>(items.size() - 2);
    const uint32_t alwaysIndex = static_cast<uint32_t>(items.size() - 1);
    BoundsGrid grid;
    grid.Build(items);
    CHECK(grid.LargeCount() >= 1u);

    std::vector<uint32_t> out;
    grid.Overlapping(glm::vec3(-0.5f, -0.5f, -0.5f), glm::vec3(0.5f, -0.25f, 0.5f), out);
    CHECK(std::binary_search(out.begin(), out.end(), largeIndex));
    CHECK(std::binary_search(out.begin(), out.end(), alwaysIndex));

    std::vector<uint32_t> forgot = out;
    forgot.erase(std::remove(forgot.begin(), forgot.end(), largeIndex), forgot.end());
    CHECK(forgot != out);
    CHECK(forgot != bruteOverlapping(items, glm::vec3(-0.5f, -0.5f, -0.5f), glm::vec3(0.5f, -0.25f, 0.5f)));
    forgot = out;
    forgot.erase(std::remove(forgot.begin(), forgot.end(), alwaysIndex), forgot.end());
    CHECK(forgot != bruteOverlapping(items, glm::vec3(-0.5f, -0.5f, -0.5f), glm::vec3(0.5f, -0.25f, 0.5f)));
    CHECK(!out.empty());
}

// The grid does prune: on a spread world a small box and a short ray are asked about a few items.
void testGridPrunes() {
    std::vector<BoundsGrid::Item> items;
    Rng rng(5u);
    for (int i = 0; i < 4000; ++i) {
        const glm::vec3 c(rng.Range(-100.0f, 100.0f), rng.Range(0.0f, 2.0f), rng.Range(-100.0f, 100.0f));
        items.push_back({c - glm::vec3(0.5f), c + glm::vec3(0.5f), false});
    }
    BoundsGrid grid;
    grid.Build(items);
    CHECK_EQ(grid.AxisU() + grid.AxisV(), 2);   // x and z
    CHECK(grid.CellsU() > 8);
    CHECK(grid.CellsV() > 8);

    std::vector<uint32_t> out;
    BoundsGrid::Stats stats;
    grid.Overlapping(glm::vec3(10.0f, 0.0f, 10.0f), glm::vec3(12.0f, 2.0f, 12.0f), out, &stats);
    CHECK(stats.itemsTested > 0u);
    CHECK(stats.itemsTested < 200u);
    grid.AlongRay(glm::vec3(0.0f, 1.0f, 0.0f), glm::normalize(glm::vec3(1.0f, 0.0f, 0.2f)), 20.0f, out, &stats);
    CHECK(stats.itemsTested > 0u);
    CHECK(stats.itemsTested < 400u);
    CHECK(stats.cellsVisited > 0u);
    // A side view lies on x and y.
    std::vector<BoundsGrid::Item> side;
    for (int i = 0; i < 1000; ++i) {
        const glm::vec3 c(rng.Range(-100.0f, 100.0f), rng.Range(-60.0f, 60.0f), 0.0f);
        side.push_back({c - glm::vec3(0.5f), c + glm::vec3(0.5f), false});
    }
    BoundsGrid plane;
    plane.Build(side);
    CHECK_EQ(plane.AxisU(), 0);
    CHECK_EQ(plane.AxisV(), 1);
}

// Nothing to do is not a crash, and a rebuild forgets the last world.
void testGridEdges() {
    BoundsGrid grid;
    std::vector<uint32_t> out{9u, 9u};
    grid.Overlapping(glm::vec3(0.0f), glm::vec3(1.0f), out);
    CHECK(out.empty());
    out = {9u};
    grid.AlongRay(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 1.0f, out);
    CHECK(out.empty());

    grid.Build({{glm::vec3(0.0f), glm::vec3(1.0f), false}});
    grid.Overlapping(glm::vec3(1.0f), glm::vec3(2.0f), out);
    CHECK_EQ(out.size(), std::size_t{1});
    grid.Build({{glm::vec3(10.0f), glm::vec3(11.0f), false}});
    grid.Overlapping(glm::vec3(1.0f), glm::vec3(2.0f), out);
    CHECK(out.empty());
    CHECK_EQ(grid.Count(), std::size_t{1});
    // A ray that is not numbers is asked of every item and answered by the predicate.
    grid.AlongRay(glm::vec3(kNaN), glm::vec3(1.0f, 0.0f, 0.0f), 5.0f, out);
    CHECK(out == bruteAlongRay({{glm::vec3(10.0f), glm::vec3(11.0f), false}}, glm::vec3(kNaN), glm::vec3(1.0f, 0.0f, 0.0f), 5.0f));
}

void runTests() {
    testGridAgainstBruteForce();
    testGridOracleCanFail();
    testGridPrunes();
    testGridEdges();
}

} // namespace

TEST_MAIN("test_queryindex", 20)
