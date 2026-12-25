// The spatial grid (card HS1): who is near, without walking everything.
//
// Hand-numbered cases for each query first: the answer of each is worked out in a comment above it. Then the oracle (a brute force
// written from the definition, with no cells), the insertion-order permutations, the counts, a pinned hash of a seeded workload's
// answers, and the registry adapter.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/SpatialGrid.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StateHash.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

// The pinned workload's answers (pinned() below).
constexpr uint64_t kAnswersPin = 661676469517806785ull;
constexpr uint64_t kRaysPin = 7513490717351842174ull;

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

using Ids = std::vector<uint64_t>;

std::string text(const Ids& ids) {
    std::string out = "{";
    for (const uint64_t id : ids) out += std::to_string(id) + " ";
    return out + "}";
}

#define CHECK_IDS(actual, ...) \
    do { \
        const Ids _a = (actual); \
        const Ids _e = Ids{__VA_ARGS__}; \
        CHECK_MSG(_a == _e, "got " + text(_a) + ", expected " + text(_e)); \
    } while (false)

SpatialGrid::Config square(uint32_t side, float cellSize = 1.0f, glm::vec3 origin = glm::vec3(0.0f),
                           NavBounds::Plane plane = NavBounds::Plane::XZ) {
    SpatialGrid::Config config;
    config.bounds.origin = origin;
    config.bounds.cellSize = cellSize;
    config.bounds.plane = plane;
    config.width = side;
    config.height = side;
    return config;
}

SpatialGrid::Entry at(uint64_t id, float x, float y, float z, float radius = 0.0f, uint32_t mask = SpatialGrid::kAllMasks) {
    SpatialGrid::Entry entry;
    entry.id = id;
    entry.position = glm::vec3(x, y, z);
    entry.radius = radius;
    entry.mask = mask;
    entry.handle = static_cast<uint32_t>(id) + 1000u;
    return entry;
}

template <typename Answer>
Ids idsOf(const std::vector<Answer>& found) {
    Ids ids;
    for (const auto& one : found) ids.push_back(one.id);
    return ids;
}

Ids sphere(const SpatialGrid& grid, const glm::vec3& centre, float radius, const SpatialGrid::Filter& filter = {}) {
    std::vector<SpatialGrid::Found> found;
    grid.OverlapSphere(centre, radius, filter, found);
    return idsOf(found);
}

Ids box(const SpatialGrid& grid, const glm::vec3& centre, const glm::vec3& half, const SpatialGrid::Filter& filter = {}) {
    std::vector<SpatialGrid::Found> found;
    grid.OverlapBox(centre, half, filter, found);
    return idsOf(found);
}

// The hand scene of the sphere and box cases: a 10 by 10 grid of 1 metre cells on XZ, cell (0, 0) at the origin.
//   id 1 at (-3, 0, 2.5), left of the grid
//   id 2 at (15, 0, 15), past its far corner
//   id 3 at (4.5, 7, 2.5), radius 0.5, high up (y is not on the plane)
//   id 5 at (2.5, 0, 2.5)
//   id 7 at (3.5, 0, 3.5), mask 2
//   id 9 at (2.5, 0, 6.5)
std::vector<SpatialGrid::Entry> handScene() {
    return {at(9, 2.5f, 0.0f, 6.5f), at(2, 15.0f, 0.0f, 15.0f), at(5, 2.5f, 0.0f, 2.5f), at(1, -3.0f, 0.0f, 2.5f),
            at(3, 4.5f, 7.0f, 2.5f, 0.5f), at(7, 3.5f, 0.0f, 3.5f, 0.0f, 2u)};
}

void configureAndBuild() {
    SpatialGrid grid;
    // An unconfigured grid answers nothing and takes nothing.
    CHECK_EQ(grid.Build({at(1, 0.0f, 0.0f, 0.0f)}).refused, size_t{1});
    CHECK_EQ(grid.Size(), size_t{0});
    CHECK_IDS(sphere(grid, glm::vec3(0.0f), kInf));

    CHECK(grid.Configure(square(10)));
    const auto report = grid.Build(handScene());
    CHECK_EQ(report.inserted, size_t{6});
    CHECK_EQ(report.refused, size_t{0});
    CHECK_EQ(grid.Size(), size_t{6});

    // Refusals leave the grid as it was, entries included.
    SpatialGrid::Config bad = square(0);
    CHECK(!grid.Configure(bad));
    bad = square(10);
    bad.height = 0;
    CHECK(!grid.Configure(bad));
    bad = square(1025);
    bad.height = 1024;  // 1,049,600 cells, past the cap of 1,048,576
    CHECK(!grid.Configure(bad));
    bad = square(65536);  // 2^32 cells: zero in 32 bits, the size_t of a 32-bit build, so the cap must be judged in 64
    CHECK_MSG(!grid.Configure(bad), "a product that wraps 32 bits is still too big");
    bad = square(10);
    bad.bounds.origin.z = kNaN;
    CHECK(!grid.Configure(bad));
    for (const float size : {0.0f, -1.0f, kInf, kNaN}) {
        bad = square(10, size);
        CHECK(!grid.Configure(bad));
    }
    CHECK_EQ(grid.Size(), size_t{6});
    CHECK_EQ(grid.Configuration().width, uint32_t{10});
    SpatialGrid::Config atCap = square(1024);
    CHECK(grid.Configure(atCap));
    // A new configuration drops the entries: their cells would be the old grid's.
    CHECK_EQ(grid.Size(), size_t{0});

    // A Build replaces everything.
    CHECK(grid.Configure(square(10)));
    grid.Build(handScene());
    grid.Build({at(4, 1.0f, 0.0f, 1.0f)});
    CHECK_EQ(grid.Size(), size_t{1});
    CHECK_IDS(sphere(grid, glm::vec3(0.0f), kInf), 4);

    // NaN and infinite positions (on the ignored axis too) and bad radii are refused at Build, and counted.
    const auto refused = grid.Build({at(1, kNaN, 0.0f, 0.0f), at(2, 0.0f, kInf, 0.0f), at(3, 0.0f, 0.0f, -kInf), at(4, 0.0f, 0.0f, 0.0f, -0.5f),
                                     at(5, 0.0f, 0.0f, 0.0f, kNaN), at(6, 0.0f, 0.0f, 0.0f, kInf), at(7, 1.0f, 0.0f, 1.0f, 0.0f)});
    CHECK_EQ(refused.refused, size_t{6});
    CHECK_EQ(refused.inserted, size_t{1});
    CHECK_IDS(sphere(grid, glm::vec3(0.0f), kInf), 7);
}

void overlapSphere() {
    SpatialGrid grid;
    grid.Configure(square(10));
    grid.Build(handScene());

    // Radius 1.5 about id 5: id 7 is sqrt(2) away, id 3 is 2 away and has radius 0.5, so 1.5 + 0.5 = 2 touches it. y = 7 is ignored.
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 1.5f), 3, 5, 7);
    // A hair smaller and the touch is gone.
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 1.49f), 5, 7);

    // layerMask is (mask & entry.mask) != 0: id 7 is on mask 2.
    SpatialGrid::Filter filter;
    filter.layerMask = 1u;
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 1.5f, filter), 3, 5);
    filter.layerMask = 2u;
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 1.5f, filter), 3, 5, 7);  // the others are on every bit
    filter.layerMask = 0u;
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 1.5f, filter));
    SpatialGrid::Filter ignoring;
    ignoring.ignore = 5;
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 1.5f, ignoring), 3, 7);
    // Ignored by handle too (the handle of id 7 is 1007): the two switches are independent, and no handle ignores nobody.
    ignoring.ignoreHandle = 1007u;
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 1.5f, ignoring), 3);
    ignoring.ignore = 0;
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 1.5f, ignoring), 3, 5);
    CHECK_EQ(SpatialGrid::Filter{}.ignoreHandle, SpatialGrid::kNoHandle);

    // From (0, 0, 2.5), radius 5.5 reaches id 1 outside the grid (3 away), 5 (2.5), 3 (4.5), 7 (3.64) and 9 (4.72), not id 2.
    CHECK_IDS(sphere(grid, glm::vec3(0.0f, 0.0f, 2.5f), 5.5f), 1, 3, 5, 7, 9);
    // Entries beyond the far corner are filed in it and found there.
    CHECK_IDS(sphere(grid, glm::vec3(15.0f, 0.0f, 15.0f), 0.25f), 2);
    // And a query far outside the grid finds only what it reaches, not the edge cell's whole content.
    CHECK_IDS(sphere(grid, glm::vec3(1000.0f, 0.0f, 1000.0f), 10.0f));

    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), 0.0f));
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), -1.0f));
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), kNaN));
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), -kInf));
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 0.0f, 2.5f), kInf), 1, 2, 3, 5, 7, 9);
    CHECK_IDS(sphere(grid, glm::vec3(kNaN, 0.0f, 2.5f), 3.0f));

    // Appends, sorting only what it appended, and reports the squared planar distance and the handle.
    std::vector<SpatialGrid::Found> found{SpatialGrid::Found{99u, 5u, 1.0}};
    grid.OverlapSphere(glm::vec3(2.5f, 0.0f, 2.5f), 1.5f, {}, found);
    CHECK_IDS(idsOf(found), 99, 3, 5, 7);
    CHECK_EQ(found.size(), size_t{4});
    if (found.size() == 4) {
        CHECK_EQ(found[1].distanceSquared, 4.0);
        CHECK_EQ(found[1].handle, uint32_t{1003});
        CHECK_EQ(found[2].distanceSquared, 0.0);
    }
}

void overlapBox() {
    SpatialGrid grid;
    grid.Configure(square(10));
    grid.Build(handScene());

    // The rectangle x [2, 4], z [2, 4]: id 5 and 7 inside, id 3 half a metre to the right of it with radius 0.5.
    CHECK_IDS(box(grid, glm::vec3(3.0f, 0.0f, 3.0f), glm::vec3(1.0f, 100.0f, 1.0f)), 3, 5, 7);
    CHECK_IDS(box(grid, glm::vec3(3.0f, 0.0f, 3.0f), glm::vec3(1.0f, 0.0f, 1.0f)), 3, 5, 7);  // y is not on the plane
    CHECK_IDS(box(grid, glm::vec3(3.0f, 0.0f, 3.0f), glm::vec3(0.99f, 0.0f, 1.0f)), 5, 7);
    // A zero half extent is a point, and a point on an entry's centre finds it.
    CHECK_IDS(box(grid, glm::vec3(2.5f, 0.0f, 2.5f), glm::vec3(0.0f)), 5);
    // Near a corner: id 9 at (2.5, 6.5) is sqrt(0.5) from the corner (2, 6) of x [0, 2], z [4, 6], and it has radius 0.
    CHECK_IDS(box(grid, glm::vec3(1.0f, 0.0f, 5.0f), glm::vec3(1.0f, 0.0f, 1.0f)));
    CHECK_IDS(box(grid, glm::vec3(1.5f, 0.0f, 5.5f), glm::vec3(1.0f, 0.0f, 1.0f)), 9);  // x [0.5, 2.5], z [4.5, 6.5]
    CHECK_IDS(box(grid, glm::vec3(3.0f, 0.0f, 3.0f), glm::vec3(-1.0f, 0.0f, 1.0f)));
    CHECK_IDS(box(grid, glm::vec3(3.0f, 0.0f, 3.0f), glm::vec3(1.0f, 0.0f, kNaN)));
    CHECK_IDS(box(grid, glm::vec3(3.0f, 0.0f, 3.0f), glm::vec3(kInf, 0.0f, 1.0f)), 1, 3, 5, 7);  // the strip z [2, 4]

    SpatialGrid::Filter ignoring;
    ignoring.ignore = 3;
    CHECK_IDS(box(grid, glm::vec3(3.0f, 0.0f, 3.0f), glm::vec3(1.0f, 0.0f, 1.0f), ignoring), 5, 7);
}

// The 2D lane: the XY plane, whose second cell axis runs DOWN from the origin, as NavBounds' does. z is ignored.
void xyPlane() {
    SpatialGrid grid;
    grid.Configure(square(10, 1.0f, glm::vec3(0.0f, 10.0f, 0.0f), NavBounds::Plane::XY));
    grid.Build({at(1, 2.5f, 7.5f, 99.0f), at(2, 2.5f, -3.0f, 0.0f), at(3, 8.5f, 7.5f, 0.0f, 1.0f)});
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, 7.5f, -5.0f), 0.1f), 1);
    CHECK_IDS(sphere(grid, glm::vec3(2.5f, -3.0f, 0.0f), 0.1f), 2);  // below the grid, filed in its bottom row
    CHECK_IDS(sphere(grid, glm::vec3(7.0f, 7.5f, 0.0f), 0.5f), 3);
    CHECK_IDS(box(grid, glm::vec3(5.0f, 7.5f, 0.0f), glm::vec3(2.5f, 0.5f, 0.0f)), 1, 3);  // z's half extent is not read
    CHECK_IDS(box(grid, glm::vec3(5.0f, 7.5f, 0.0f), glm::vec3(2.5f, 0.0f, 100.0f)), 1, 3);
}

Ids nearest(const SpatialGrid& grid, const glm::vec3& centre, size_t k, float maxRadius = kInf, const SpatialGrid::Filter& filter = {}) {
    std::vector<SpatialGrid::Found> found;
    grid.NearestN(centre, k, maxRadius, filter, found);
    return idsOf(found);
}

void nearestN() {
    SpatialGrid grid;
    grid.Configure(square(10));
    grid.Build(handScene());
    const glm::vec3 five(2.5f, 0.0f, 2.5f);

    // From id 5: id 7 sqrt(2), id 3 2, id 9 4, id 1 5.5, id 2 about 17.7.
    CHECK_IDS(nearest(grid, five, 1), 5);
    CHECK_IDS(nearest(grid, five, 3), 5, 7, 3);
    CHECK_IDS(nearest(grid, five, 100), 5, 7, 3, 9, 1, 2);
    CHECK_IDS(nearest(grid, five, 0));
    // maxRadius is OverlapSphere's: id 3 is 2 away but its radius of 0.5 reaches a disc of 1.5.
    CHECK_IDS(nearest(grid, five, 10, 1.5f), 5, 7, 3);
    CHECK_IDS(nearest(grid, five, 2, 1.5f), 5, 7);
    CHECK_IDS(nearest(grid, five, 10, 0.0f));
    CHECK_IDS(nearest(grid, five, 10, -2.0f));
    CHECK_IDS(nearest(grid, five, 10, kNaN));
    CHECK_IDS(nearest(grid, glm::vec3(kNaN), 1));
    // Far outside the grid: id 2, past the far corner, is the nearest; then id 9 (1,982,048.5) before id 7 (1,986,024.5).
    CHECK_IDS(nearest(grid, glm::vec3(1000.0f, 0.0f, 1000.0f), 2), 2, 9);

    SpatialGrid::Filter filter;
    filter.ignore = 5;
    CHECK_IDS(nearest(grid, five, 2, kInf, filter), 7, 3);
    filter.layerMask = 1u;
    CHECK_IDS(nearest(grid, five, 2, kInf, filter), 3, 9);

    // Appends, ordering only what it appended.
    std::vector<SpatialGrid::Found> found{SpatialGrid::Found{99u, 0u, 7.0}};
    grid.NearestN(five, 2, kInf, {}, found);
    CHECK_IDS(idsOf(found), 99, 5, 7);
    CHECK_EQ(found.size(), size_t{3});
    if (found.size() == 3) CHECK_EQ(found[2].distanceSquared, 2.0);

    // Equal distances go by id, then by handle.
    SpatialGrid::Entry twin = at(4, -1.0f, 0.0f, 0.0f);
    twin.handle = 7u;
    grid.Build({at(8, 1.0f, 0.0f, 0.0f), at(4, 0.0f, 0.0f, 1.0f), twin});
    std::vector<SpatialGrid::Found> ties;
    grid.NearestN(glm::vec3(0.0f), 3, kInf, {}, ties);
    CHECK_IDS(idsOf(ties), 4, 4, 8);
    CHECK_EQ(ties.size(), size_t{3});
    if (ties.size() == 3) {
        CHECK_EQ(ties[0].handle, uint32_t{7});
        CHECK_EQ(ties[1].handle, uint32_t{1004});
    }
    CHECK_IDS(nearest(grid, glm::vec3(0.0f), 1), 4);

    // An empty grid answers nothing, however far it is asked to look.
    grid.Build({});
    CHECK_IDS(nearest(grid, glm::vec3(0.0f), 3));
}

std::vector<SpatialGrid::Hit> ray(const SpatialGrid& grid, const glm::vec3& origin, const glm::vec3& direction, float range = 100.0f,
                                  const SpatialGrid::Filter& filter = {}, size_t maxHits = 0) {
    std::vector<SpatialGrid::Hit> hits;
    grid.RaycastAll(origin, direction, range, filter, hits, maxHits);
    return hits;
}

void raycastAll() {
    SpatialGrid grid;
    grid.Configure(square(10));
    grid.Build({at(1, 5.0f, 0.0f, 1.0f, 1.0f), at(2, 3.0f, 0.0f, 0.0f, 0.5f), at(3, 8.0f, 0.0f, 0.0f, 1.0f), at(4, -2.0f, 0.0f, 0.0f, 0.5f),
                at(6, 0.0f, 0.0f, 0.25f, 0.5f), at(7, 20.0f, 0.0f, 0.0f, 0.5f)});
    const glm::vec3 origin(0.0f);
    const glm::vec3 east(1.0f, 0.0f, 0.0f);

    // Along z = 0: id 6 holds the origin (0), id 2 at 2.5, id 1 is touched by the tangent at exactly 5, id 3 at 7, id 7 outside the
    // grid at 19.5. Id 4 is behind.
    std::vector<SpatialGrid::Hit> hits = ray(grid, origin, east);
    CHECK_IDS(idsOf(hits), 6, 2, 1, 3, 7);
    CHECK_EQ(hits.size(), size_t{5});
    if (hits.size() == 5) {
        CHECK_EQ(hits[0].distance, 0.0);
        CHECK(hits[0].startsInside);
        CHECK_EQ(hits[1].distance, 2.5);
        CHECK(!hits[1].startsInside);
        CHECK_EQ(hits[2].distance, 5.0);
        CHECK_EQ(hits[3].distance, 7.0);
        CHECK_EQ(hits[4].distance, 19.5);
        CHECK_EQ(hits[1].handle, uint32_t{1002});
        CHECK_EQ(hits[1].centre.x, 3.0f);
        CHECK_EQ(hits[1].centre.z, 0.0f);
    }

    // A hit at exactly the range counts; a hair short does not. +infinity is unbounded.
    CHECK_IDS(idsOf(ray(grid, origin, east, 7.0f)), 6, 2, 1, 3);
    CHECK_IDS(idsOf(ray(grid, origin, east, 6.999f)), 6, 2, 1);
    CHECK_IDS(idsOf(ray(grid, origin, east, kInf)), 6, 2, 1, 3, 7);
    CHECK_IDS(idsOf(ray(grid, origin, east, 100.0f, {}, 2)), 6, 2);
    SpatialGrid::Filter outsideOnly;
    outsideOnly.hitFromInside = false;
    CHECK_IDS(idsOf(ray(grid, origin, east, 100.0f, outsideOnly)), 2, 1, 3, 7);
    SpatialGrid::Filter ignoring;
    ignoring.ignore = 2;
    CHECK_IDS(idsOf(ray(grid, origin, east, 100.0f, ignoring)), 6, 1, 3, 7);

    // The direction need not be a unit, and its vertical part is not on the plane: the distance is along the planar ray.
    CHECK_IDS(idsOf(ray(grid, origin, glm::vec3(2.0f, 0.0f, 0.0f))), 6, 2, 1, 3, 7);
    hits = ray(grid, origin, glm::vec3(1.0f, 5.0f, 0.0f));
    CHECK_IDS(idsOf(hits), 6, 2, 1, 3, 7);
    if (hits.size() == 5) CHECK_EQ(hits[1].distance, 2.5);

    CHECK_IDS(idsOf(ray(grid, origin, glm::vec3(0.0f, 1.0f, 0.0f))));  // no planar direction
    CHECK_IDS(idsOf(ray(grid, origin, glm::vec3(0.0f))));
    CHECK_IDS(idsOf(ray(grid, origin, glm::vec3(kNaN, 0.0f, 0.0f))));
    CHECK_IDS(idsOf(ray(grid, origin, glm::vec3(kInf, 0.0f, 0.0f))));
    CHECK_IDS(idsOf(ray(grid, glm::vec3(kNaN), east)));
    CHECK_IDS(idsOf(ray(grid, origin, east, 0.0f)));
    CHECK_IDS(idsOf(ray(grid, origin, east, -1.0f)));
    CHECK_IDS(idsOf(ray(grid, origin, east, kNaN)));

    // Westwards from (10, 0, 0): id 3 at 1, id 1 (tangent) 5, id 2 6.5, id 6 about 9.567, id 4 11.5, and not id 7 behind.
    CHECK_IDS(idsOf(ray(grid, glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f))), 3, 1, 2, 6, 4);
    // From far outside the grid, back into it.
    CHECK_IDS(idsOf(ray(grid, glm::vec3(-30.0f, 0.0f, 0.0f), east, 100.0f, {}, 2)), 4, 6);

    // A diagonal across the grid to an entry past its far corner.
    grid.Build({at(2, 15.0f, 0.0f, 15.0f, 0.5f), at(9, 7.0f, 0.0f, 7.0f, 0.25f)});
    hits = ray(grid, origin, glm::vec3(1.0f, 0.0f, 1.0f), kInf);
    CHECK_IDS(idsOf(hits), 9, 2);
    if (hits.size() == 2) {
        CHECK_NEAR(static_cast<float>(hits[0].distance), 9.64949f);  // sqrt(98) - 0.25
        CHECK_NEAR(static_cast<float>(hits[1].distance), 20.71320f);  // sqrt(450) - 0.5
    }

    // Ties go by id.
    grid.Build({at(12, 4.0f, 0.0f, 0.0f, 0.5f), at(11, 4.0f, 0.0f, 0.0f, 0.5f)});
    CHECK_IDS(idsOf(ray(grid, origin, east)), 11, 12);

    // Appends, ordering and cutting only what it appended.
    std::vector<SpatialGrid::Hit> appended{SpatialGrid::Hit{99u, 0u, 50.0, false}};
    grid.RaycastAll(origin, east, 100.0f, {}, appended, 1);
    CHECK_IDS(idsOf(appended), 99, 11);

    grid.Build({});
    CHECK_IDS(idsOf(ray(grid, origin, east, kInf)));
}

// A point (radius 0) exactly on the ray is met. Its discriminant is zero, which in doubles comes out a hair below as often as
// above, since a diagonal direction cannot be a unit exactly. From two origins, on both planes.
void raysMeetPointsOnThem() {
    for (const NavBounds::Plane plane : {NavBounds::Plane::XZ, NavBounds::Plane::XY}) {
        const bool xy = plane == NavBounds::Plane::XY;
        const auto on = [xy](float u, float v) { return xy ? glm::vec3(u, -v, 0.0f) : glm::vec3(u, 0.0f, v); };
        SpatialGrid grid;
        grid.Configure(square(64, 1.0f, glm::vec3(0.0f), plane));
        size_t met = 0, total = 0, offMet = 0, farOff = 0;
        for (const float from : {0.0f, 3.25f}) {
            for (int dx = 1; dx <= 8; ++dx) {
                for (int dz = -8; dz <= 8; ++dz) {
                    for (int k = 1; k <= 6; ++k) {
                        const float u = from + static_cast<float>(dx * k);
                        const float v = from + static_cast<float>(dz * k);
                        SpatialGrid::Entry entry = at(1, 0.0f, 0.0f, 0.0f, 0.0f);
                        entry.position = on(u, v);
                        grid.Build({entry});
                        const std::vector<SpatialGrid::Hit> hits =
                            ray(grid, on(from, from), on(static_cast<float>(dx), static_cast<float>(dz)), kInf);
                        const double expected = std::sqrt(static_cast<double>(dx * dx + dz * dz)) * k;
                        met += hits.size() == 1 && std::fabs(hits[0].distance - expected) < 1e-6 && !hits[0].startsInside ? 1 : 0;
                        ++total;
                        // A sixteenth of a unit off the line is not on it.
                        entry.position = on(u, v + 0.0625f);
                        grid.Build({entry});
                        offMet += ray(grid, on(from, from), on(static_cast<float>(dx), static_cast<float>(dz)), kInf).size();
                        ++farOff;
                    }
                }
            }
        }
        CHECK_MSG(met == total, std::to_string(total - met) + " of " + std::to_string(total) + " points on a ray not met");
        CHECK_MSG(offMet == 0 && farOff == total, std::to_string(offMet) + " points beside a ray met");
    }
}

using Cells = std::vector<std::pair<uint32_t, uint32_t>>;

Cells walk(const SpatialGrid& grid, const glm::vec3& from, const glm::vec3& to) {
    std::vector<NavGrid::Cell> cells{NavGrid::Cell{77u, 77u}};  // replaced, not appended to
    grid.CellWalk(from, to, cells);
    Cells out;
    for (const NavGrid::Cell& cell : cells) out.emplace_back(cell.x, cell.y);
    return out;
}

std::string text(const Cells& cells) {
    std::string out;
    for (const auto& cell : cells) out += "(" + std::to_string(cell.first) + "," + std::to_string(cell.second) + ")";
    return out;
}

#define CHECK_CELLS(actual, ...) \
    do { \
        const Cells _a = (actual); \
        const Cells _e = Cells{__VA_ARGS__}; \
        CHECK_MSG(_a == _e, "got " + text(_a) + ", expected " + text(_e)); \
    } while (false)

void cellWalk() {
    SpatialGrid grid;
    grid.Configure(square(10));
    CHECK_CELLS(walk(grid, glm::vec3(0.5f, 0.0f, 0.5f), glm::vec3(3.5f, 9.0f, 0.5f)), {0, 0}, {1, 0}, {2, 0}, {3, 0});
    CHECK_CELLS(walk(grid, glm::vec3(3.5f, 0.0f, 0.5f), glm::vec3(0.5f, 0.0f, 0.5f)), {3, 0}, {2, 0}, {1, 0}, {0, 0});
    // Through the corners exactly: both side cells, the first axis's first, then the diagonal one.
    CHECK_CELLS(walk(grid, glm::vec3(0.5f, 0.0f, 0.5f), glm::vec3(2.5f, 0.0f, 2.5f)), {0, 0}, {1, 0}, {0, 1}, {1, 1}, {2, 1}, {1, 2}, {2, 2});
    CHECK_CELLS(walk(grid, glm::vec3(2.5f, 0.0f, 2.5f), glm::vec3(1.5f, 0.0f, 1.5f)), {2, 2}, {1, 2}, {2, 1}, {1, 1});
    CHECK_CELLS(walk(grid, glm::vec3(0.5f, 0.0f, 0.5f), glm::vec3(2.5f, 0.0f, 1.5f)), {0, 0}, {1, 0}, {1, 1}, {2, 1});
    // Clipped to the grid, entering and leaving.
    CHECK_CELLS(walk(grid, glm::vec3(-5.0f, 0.0f, 0.5f), glm::vec3(2.5f, 0.0f, 0.5f)), {0, 0}, {1, 0}, {2, 0});
    CHECK_CELLS(walk(grid, glm::vec3(8.5f, 0.0f, 0.5f), glm::vec3(15.0f, 0.0f, 0.5f)), {8, 0}, {9, 0});
    CHECK_EQ(walk(grid, glm::vec3(-1.0f, 0.0f, 4.5f), glm::vec3(11.0f, 0.0f, 4.5f)).size(), size_t{10});
    CHECK_CELLS(walk(grid, glm::vec3(-5.0f, 0.0f, -5.0f), glm::vec3(-1.0f, 0.0f, 20.0f)));
    CHECK_CELLS(walk(grid, glm::vec3(20.0f, 0.0f, 2.0f), glm::vec3(30.0f, 0.0f, 3.0f)));
    CHECK_CELLS(walk(grid, glm::vec3(4.5f, 0.0f, 4.5f), glm::vec3(4.5f, 0.0f, 4.5f)), {4, 4});
    // Along a grid line: the far side of it (floor).
    CHECK_CELLS(walk(grid, glm::vec3(0.5f, 0.0f, 3.0f), glm::vec3(2.5f, 0.0f, 3.0f)), {0, 3}, {1, 3}, {2, 3});
    CHECK_CELLS(walk(grid, glm::vec3(kNaN, 0.0f, 0.0f), glm::vec3(2.5f, 0.0f, 3.0f)));
    CHECK_CELLS(walk(grid, glm::vec3(0.5f, 0.0f, 0.5f), glm::vec3(0.0f, 0.0f, kInf)));

    // XY: the second cell axis runs down from the origin, as NavBounds' does, and the answers are NavBounds::CellAt's cells.
    grid.Configure(square(10, 1.0f, glm::vec3(0.0f, 10.0f, 0.0f), NavBounds::Plane::XY));
    CHECK_CELLS(walk(grid, glm::vec3(0.5f, 9.5f, 0.0f), glm::vec3(0.5f, 7.5f, 0.0f)), {0, 0}, {0, 1}, {0, 2});
    uint32_t x = 0;
    uint32_t y = 0;
    CHECK(grid.Configuration().bounds.CellAt(glm::vec3(0.5f, 7.5f, 0.0f), 10, 10, x, y));
    CHECK_EQ(y, uint32_t{2});

    CHECK_CELLS(walk(SpatialGrid{}, glm::vec3(0.0f), glm::vec3(1.0f)));
}

// ---- A walk between cell middles against the cells the segment touches ----------------------------------
//
// From the definition, in integers: in units of half a cell a middle is (2 x + 1, 2 y + 1) and a cell is the closed square of side
// two at (2 x, 2 y). A cell is on the walk when the closed segment meets it: their bounding boxes overlap, and its four corners are
// not all strictly on one side of the line. `closed` off asks for the squares' insides only, which leaves the corner cells out.

std::set<std::pair<int, int>> touchedCells(int ax, int ay, int bx, int by, int side, bool closed) {
    std::set<std::pair<int, int>> out;
    const int x0 = 2 * ax + 1, y0 = 2 * ay + 1, x1 = 2 * bx + 1, y1 = 2 * by + 1;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            if (2 * x + 2 < std::min(x0, x1) || 2 * x > std::max(x0, x1)) continue;
            if (2 * y + 2 < std::min(y0, y1) || 2 * y > std::max(y0, y1)) continue;
            int left = 0, right = 0, on = 0;
            for (int corner = 0; corner < 4; ++corner) {
                const int cx = 2 * x + 2 * (corner & 1);
                const int cy = 2 * y + 2 * (corner >> 1);
                const int cross = (x1 - x0) * (cy - y0) - (y1 - y0) * (cx - x0);
                left += cross > 0;
                right += cross < 0;
                on += cross == 0;
            }
            const bool meets = closed ? left < 4 && right < 4 : (left > 0 && right > 0) || (x0 == x1 && y0 == y1 && on < 4);
            if (meets) out.emplace(x, y);
        }
    }
    return out;
}

// A cell size or an origin that binary cannot hold puts the middles a last bit off the lattice; a corner is still a corner.
void cellWalkBetweenMiddles() {
    struct Placed {
        float cell;
        glm::vec3 origin;
        NavBounds::Plane plane;
    };
    const Placed placed[] = {
        {1.0f, glm::vec3(0.0f), NavBounds::Plane::XZ},
        {0.1f, glm::vec3(0.0f), NavBounds::Plane::XZ},
        {0.3f, glm::vec3(0.0f), NavBounds::Plane::XZ},
        {0.32f, glm::vec3(0.0f), NavBounds::Plane::XZ},
        {1.6f, glm::vec3(0.0f), NavBounds::Plane::XZ},
        {1.0f, glm::vec3(-3.3f, 0.0f, 0.7f), NavBounds::Plane::XZ},
        {0.1f, glm::vec3(-3.3f, 0.0f, 12.1f), NavBounds::Plane::XZ},
        {1.0f, glm::vec3(1000.3f, 0.0f, -999.7f), NavBounds::Plane::XZ},
        {0.1f, glm::vec3(-3.3f, 2.2f, 0.0f), NavBounds::Plane::XY},
    };
    constexpr int kSide = 12;
    size_t pairs = 0;
    size_t withoutCorners = 0;
    for (const Placed& at : placed) {
        SpatialGrid grid;
        grid.Configure(square(kSide, at.cell, at.origin, at.plane));
        const NavBounds bounds = grid.Configuration().bounds;
        std::vector<NavGrid::Cell> cells;
        std::string first;
        size_t wrong = 0;
        for (int a = 0; a < kSide * kSide; ++a) {
            for (int b = 0; b < kSide * kSide; ++b) {
                const int ax = a % kSide, ay = a / kSide, bx = b % kSide, by = b / kSide;
                grid.CellWalk(bounds.CellCenter(ax, ay), bounds.CellCenter(bx, by), cells);
                std::set<std::pair<int, int>> got;
                for (const NavGrid::Cell& cell : cells) got.emplace(cell.x, cell.y);
                const bool ends = !cells.empty() && cells.front().x == static_cast<uint32_t>(ax) && cells.front().y == static_cast<uint32_t>(ay) &&
                                  cells.back().x == static_cast<uint32_t>(bx) && cells.back().y == static_cast<uint32_t>(by);
                if (!ends || got != touchedCells(ax, ay, bx, by, kSide, true) || got.size() != cells.size()) {
                    if (wrong++ == 0) first = "(" + std::to_string(ax) + "," + std::to_string(ay) + ") to (" + std::to_string(bx) + "," + std::to_string(by) + ")";
                }
                withoutCorners += got != touchedCells(ax, ay, bx, by, kSide, false);
                ++pairs;
            }
        }
        CHECK_MSG(wrong == 0, "cell " + std::to_string(at.cell) + " at " + std::to_string(at.origin.x) + ": " + std::to_string(wrong) +
                                  " pairs differ, first " + first);
    }
    CHECK_MSG(pairs > 100000 && withoutCorners > 1000, "control: the oracle tells corner cells apart: " + std::to_string(withoutCorners));
}

// ---- The oracle ----------------------------------------------------------------------------------------
//
// A brute force written from the definition: no cells, no ranges, no clamping. Every coordinate the scenes use is a multiple of
// 1/16 of moderate size, so the differences, squares and sums in it are exact and the comparison is bit for bit. A control must be
// able to fail, so the oracle takes switches that break it on purpose.

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 1u) {}
    uint32_t next() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<uint32_t>(state >> 16);
    }
    uint32_t below(uint32_t n) { return next() % n; }
    // A multiple of 1/16 in [-span, span].
    float coordinate(int span) { return static_cast<float>(static_cast<int>(below(static_cast<uint32_t>(span) * 32u + 1u)) - span * 16) / 16.0f; }
};

// One draw per statement: C++ leaves the order of a call's arguments unspecified (GCC and Clang pick opposite ones), and two
// compilers would build two different scenes.
glm::vec3 drawPoint(Rng& rng, int span) {
    const float x = rng.coordinate(span);
    const float y = rng.coordinate(span);
    const float z = rng.coordinate(span);
    return glm::vec3(x, y, z);
}

// The same on the XZ ground (y = 0).
glm::vec3 drawGround(Rng& rng, int span) {
    const float x = rng.coordinate(span);
    const float z = rng.coordinate(span);
    return glm::vec3(x, 0.0f, z);
}

struct Scene {
    SpatialGrid::Config config;
    std::vector<SpatialGrid::Entry> entries;
};

bool insideGrid(const SpatialGrid::Config& config, const glm::vec3& p) {
    const double side = static_cast<double>(config.width) * config.bounds.cellSize;
    const double u = static_cast<double>(p.x) - config.bounds.origin.x;
    const double v = config.bounds.plane == NavBounds::Plane::XY ? static_cast<double>(config.bounds.origin.y) - p.y
                                                                 : static_cast<double>(p.z) - config.bounds.origin.z;
    return u >= 0.0 && u < side && v >= 0.0 && v < side;
}

struct Broken {
    bool insideOnly{false};  // forgets the entries outside the grid
    bool strictTouch{false};  // a touch does not count
};

double planeV(const SpatialGrid::Config& config, const glm::vec3& p) {
    return config.bounds.plane == NavBounds::Plane::XY ? static_cast<double>(p.y) : static_cast<double>(p.z);
}

bool seen(const SpatialGrid::Filter& filter, const SpatialGrid::Entry& entry) {
    return (filter.layerMask & entry.mask) != 0u && (filter.ignore == 0u || entry.id != filter.ignore);
}

std::vector<SpatialGrid::Found> bruteSphere(const Scene& scene, const glm::vec3& centre, float radius, const SpatialGrid::Filter& filter,
                                            const Broken& broken = {}) {
    std::vector<SpatialGrid::Found> found;
    if (!(radius > 0.0f)) return found;
    for (const SpatialGrid::Entry& e : scene.entries) {
        if (!seen(filter, e) || (broken.insideOnly && !insideGrid(scene.config, e.position))) continue;
        const double du = static_cast<double>(e.position.x) - centre.x;
        const double dv = planeV(scene.config, e.position) - planeV(scene.config, centre);
        const double d2 = du * du + dv * dv;
        const double sum = static_cast<double>(radius) + e.radius;
        if (broken.strictTouch ? d2 < sum * sum : d2 <= sum * sum) found.push_back({e.id, e.handle, d2});
    }
    std::sort(found.begin(), found.end(), [](const SpatialGrid::Found& a, const SpatialGrid::Found& b) {
        return std::tie(a.id, a.handle, a.distanceSquared) < std::tie(b.id, b.handle, b.distanceSquared);
    });
    return found;
}

std::vector<SpatialGrid::Found> bruteBox(const Scene& scene, const glm::vec3& centre, const glm::vec3& half,
                                         const SpatialGrid::Filter& filter, const Broken& broken = {}) {
    std::vector<SpatialGrid::Found> found;
    const double halfU = half.x;
    const double halfV = planeV(scene.config, half);
    if (!(halfU >= 0.0) || !(halfV >= 0.0)) return found;
    for (const SpatialGrid::Entry& e : scene.entries) {
        if (!seen(filter, e) || (broken.insideOnly && !insideGrid(scene.config, e.position))) continue;
        const double du = static_cast<double>(e.position.x) - centre.x;
        const double dv = planeV(scene.config, e.position) - planeV(scene.config, centre);
        const double outU = std::max(std::fabs(du) - halfU, 0.0);
        const double outV = std::max(std::fabs(dv) - halfV, 0.0);
        const double reach = static_cast<double>(e.radius) * e.radius;
        const double d2 = outU * outU + outV * outV;
        if (broken.strictTouch ? d2 < reach : d2 <= reach) found.push_back({e.id, e.handle, du * du + dv * dv});
    }
    std::sort(found.begin(), found.end(), [](const SpatialGrid::Found& a, const SpatialGrid::Found& b) {
        return std::tie(a.id, a.handle, a.distanceSquared) < std::tie(b.id, b.handle, b.distanceSquared);
    });
    return found;
}

std::vector<SpatialGrid::Found> bruteNearest(const Scene& scene, const glm::vec3& centre, size_t k, float maxRadius,
                                             const SpatialGrid::Filter& filter) {
    std::vector<SpatialGrid::Found> found = bruteSphere(scene, centre, maxRadius, filter);
    std::sort(found.begin(), found.end(), [](const SpatialGrid::Found& a, const SpatialGrid::Found& b) {
        return std::tie(a.distanceSquared, a.id, a.handle) < std::tie(b.distanceSquared, b.id, b.handle);
    });
    if (found.size() > k) found.resize(k);
    return found;
}

// The first touch of each disc along the planar ray. WHO IS MET is decided in exact integers (every coordinate, radius and direction
// of these scenes is a multiple of 1/16): the line passes within the radius, |across|^2 <= r^2 |direction|^2, and the centre is ahead.
// How far is the quadratic, whose arithmetic is not the grid's (which divides the other way round), so a distance agrees to a few
// ulps and not to the bit: the comparison is on who is met and how far within 1e-9.
std::vector<SpatialGrid::Hit> bruteRay(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction, float range,
                                       const SpatialGrid::Filter& filter) {
    std::vector<SpatialGrid::Hit> hits;
    double du = direction.x;
    double dv = planeV(scene.config, direction);
    const double length = std::sqrt(du * du + dv * dv);
    if (!(length > 0.0) || !(range > 0.0f)) return hits;
    du /= length;
    dv /= length;
    for (const SpatialGrid::Entry& e : scene.entries) {
        if (!seen(filter, e)) continue;
        const double mu = static_cast<double>(origin.x) - e.position.x;
        const double mv = planeV(scene.config, origin) - planeV(scene.config, e.position);
        const double outside = mu * mu + mv * mv - static_cast<double>(e.radius) * e.radius;
        if (outside <= 0.0) {
            if (filter.hitFromInside) hits.push_back({e.id, e.handle, 0.0, true});
            continue;
        }
        const auto sixteenths = [](double value) { return static_cast<int64_t>(std::llround(value * 16.0)); };
        const int64_t mx = sixteenths(mu), my = sixteenths(mv), r = sixteenths(e.radius);
        const int64_t dx = sixteenths(direction.x), dy = sixteenths(planeV(scene.config, direction));
        const int64_t across = mx * dy - my * dx;
        if (mx * dx + my * dy >= 0 || across * across > r * r * (dx * dx + dy * dy)) continue;
        const double towards = mu * du + mv * dv;
        const double t = -towards - std::sqrt(std::max(towards * towards - outside, 0.0));
        if (t <= range) hits.push_back({e.id, e.handle, t, false});
    }
    return hits;
}

bool same(const std::vector<SpatialGrid::Found>& a, const std::vector<SpatialGrid::Found>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].id != b[i].id || a[i].handle != b[i].handle || a[i].distanceSquared != b[i].distanceSquared) return false;
    return true;
}

// The grid's hits against the brute force's: the same discs met, each at the same distance, and the grid's own order.
bool sameHits(const std::vector<SpatialGrid::Hit>& grid, std::vector<SpatialGrid::Hit> brute) {
    if (grid.size() != brute.size()) return false;
    for (size_t i = 1; i < grid.size(); ++i)
        if (std::tie(grid[i].distance, grid[i].id, grid[i].handle) < std::tie(grid[i - 1].distance, grid[i - 1].id, grid[i - 1].handle))
            return false;
    std::vector<SpatialGrid::Hit> byWho = grid;
    const auto who = [](const SpatialGrid::Hit& a, const SpatialGrid::Hit& b) { return std::tie(a.id, a.handle) < std::tie(b.id, b.handle); };
    std::sort(byWho.begin(), byWho.end(), who);
    std::sort(brute.begin(), brute.end(), who);
    for (size_t i = 0; i < brute.size(); ++i) {
        if (byWho[i].id != brute[i].id || byWho[i].handle != brute[i].handle || byWho[i].startsInside != brute[i].startsInside) return false;
        if (std::fabs(byWho[i].distance - brute[i].distance) > 1e-9 * (1.0 + brute[i].distance)) return false;
    }
    return true;
}

Scene makeScene(uint32_t index) {
    Rng rng(index + 11u);
    Scene scene;
    const uint32_t sides[] = {1u, 4u, 10u, 32u, 64u};
    const float cells[] = {0.5f, 1.0f, 2.5f};
    const uint32_t side = sides[rng.below(5)];
    const float cell = cells[rng.below(3)];
    const glm::vec3 origin = drawPoint(rng, 10);
    scene.config = square(side, cell, origin, index % 2u == 0u ? NavBounds::Plane::XZ : NavBounds::Plane::XY);
    const float radii[] = {0.0f, 0.0f, 0.25f, 0.5f, 1.0f, 3.0f, 20.0f};
    const uint32_t count = rng.below(201);
    for (uint32_t i = 0; i < count; ++i) {
        SpatialGrid::Entry e;
        e.id = 1u + rng.below(150);  // some ids repeat, so the handle decides
        e.position = drawPoint(rng, 40);
        // Big radii are rare, so most cells stay worth skipping.
        e.radius = radii[rng.below(rng.below(20) == 0u ? 7u : 6u)];
        e.mask = rng.below(4) == 0u ? rng.below(8) : SpatialGrid::kAllMasks;
        e.handle = i;
        scene.entries.push_back(e);
    }
    return scene;
}

SpatialGrid::Filter makeFilter(Rng& rng) {
    SpatialGrid::Filter filter;
    if (rng.below(3) == 0u) filter.layerMask = rng.below(8);
    if (rng.below(3) == 0u) filter.ignore = 1u + rng.below(150);
    filter.hitFromInside = rng.below(4) != 0u;
    return filter;
}

struct OracleTally {
    size_t queries{0};
    size_t answers{0};
    size_t outside{0};  // entries outside their grid
    size_t insideOnlyDiffers{0};
    size_t strictDiffers{0};
    size_t rangeEnds{0};  // ray hits at exactly the range
    std::string firstMismatch;
};

void oracle() {
    OracleTally tally;
    for (uint32_t s = 0; s < 250; ++s) {
        const Scene scene = makeScene(s);
        SpatialGrid grid;
        CHECK(grid.Configure(scene.config));
        CHECK_EQ(grid.Build(scene.entries).inserted, scene.entries.size());
        for (const auto& e : scene.entries)
            if (!insideGrid(scene.config, e.position)) ++tally.outside;

        Rng rng(5000u + s);
        for (int q = 0; q < 24; ++q) {
            glm::vec3 centre = drawPoint(rng, 45);
            const SpatialGrid::Filter filter = makeFilter(rng);
            float radius = rng.below(10) == 0u ? kInf : static_cast<float>(1u + rng.below(400)) / 16.0f;

            // Every fourth query is built to touch exactly: to the right of one entry, the disc's edge (or the box's side, or the
            // ray's range) on the entry's edge. Random coordinates almost never land on a boundary.
            float touch = 0.0f;
            if (q % 4 == 0 && !scene.entries.empty()) {
                const SpatialGrid::Entry& target = scene.entries[rng.below(static_cast<uint32_t>(scene.entries.size()))];
                touch = static_cast<float>(1u + rng.below(64)) / 8.0f;
                centre = target.position + glm::vec3(touch + target.radius, 0.0f, 0.0f);
                radius = touch;
            }
            const auto note = [&](const char* what) {
                if (tally.firstMismatch.empty())
                    tally.firstMismatch = std::string(what) + " in scene " + std::to_string(s) + ", query " + std::to_string(q);
            };

            std::vector<SpatialGrid::Found> found;
            grid.OverlapSphere(centre, radius, filter, found);
            const auto sphereTruth = bruteSphere(scene, centre, radius, filter);
            if (!same(found, sphereTruth)) note("OverlapSphere");
            tally.answers += found.size();
            if (!same(sphereTruth, bruteSphere(scene, centre, radius, filter, Broken{true, false}))) ++tally.insideOnlyDiffers;
            if (!same(sphereTruth, bruteSphere(scene, centre, radius, filter, Broken{false, true}))) ++tally.strictDiffers;

            const float hx = static_cast<float>(rng.below(200)) / 16.0f;
            const float hy = static_cast<float>(rng.below(200)) / 16.0f;
            const float hz = static_cast<float>(rng.below(200)) / 16.0f;
            glm::vec3 half(hx, hy, hz);
            if (touch > 0.0f) half.x = touch;
            found.clear();
            grid.OverlapBox(centre, half, filter, found);
            if (!same(found, bruteBox(scene, centre, half, filter))) note("OverlapBox");

            const size_t k = 1u + rng.below(12);
            const float maxRadius = rng.below(3) == 0u ? kInf : static_cast<float>(1u + rng.below(600)) / 16.0f;
            found.clear();
            grid.NearestN(centre, k, maxRadius, filter, found);
            if (!same(found, bruteNearest(scene, centre, k, maxRadius, filter))) note("NearestN");

            glm::vec3 direction = drawPoint(rng, 4);
            float range = rng.below(5) == 0u ? kInf : static_cast<float>(1u + rng.below(2000)) / 16.0f;
            // A ray from `centre` straight back onto the touched entry, with the range ending exactly at its edge.
            if (touch > 0.0f) {
                direction = glm::vec3(-1.0f, 0.0f, 0.0f);
                range = touch;
            }
            std::vector<SpatialGrid::Hit> hits;
            grid.RaycastAll(centre, direction, range, filter, hits);
            if (!sameHits(hits, bruteRay(scene, centre, direction, range, filter))) note("RaycastAll");
            for (const SpatialGrid::Hit& hit : hits)
                if (touch > 0.0f && hit.distance == static_cast<double>(range)) ++tally.rangeEnds;
            // maxHits keeps the nearest of the same answer.
            std::vector<SpatialGrid::Hit> cut;
            grid.RaycastAll(centre, direction, range, filter, cut, 3);
            if (cut.size() != std::min<size_t>(hits.size(), 3) || !std::equal(cut.begin(), cut.end(), hits.begin(), [](const auto& a, const auto& b) {
                    return a.id == b.id && a.handle == b.handle && a.distance == b.distance;
                }))
                note("RaycastAll maxHits");
            tally.queries += 5;
        }
    }
    CHECK_MSG(tally.firstMismatch.empty(), "the grid disagrees with the brute force: " + tally.firstMismatch);
    CHECK_EQ(tally.queries, size_t{30000});
    // The scenes are worth something: many answers, many entries outside their grid, and touches on the boundary.
    CHECK(tally.answers > 20000u);
    CHECK(tally.outside > 5000u);

    // Controls: a brute force that forgets entries outside the grid, or one where a touch does not count, disagrees with the truth
    // somewhere (so the scenes exercise the clamp and the boundary), and the comparison rejects a changed answer.
    CHECK(tally.insideOnlyDiffers > 100u);
    CHECK(tally.strictDiffers > 100u);
    CHECK(tally.rangeEnds > 100u);
    const std::vector<SpatialGrid::Found> three{{1u, 1u, 1.0}, {2u, 2u, 2.0}, {3u, 3u, 3.0}};
    std::vector<SpatialGrid::Found> tampered = three;
    tampered.pop_back();
    CHECK(!same(three, tampered));
    tampered = three;
    std::swap(tampered[0], tampered[1]);
    CHECK(!same(three, tampered));
    tampered = three;
    tampered[1].distanceSquared = 2.5;
    CHECK(!same(three, tampered));
    const std::vector<SpatialGrid::Hit> near{{1u, 1u, 1.0, false}, {2u, 2u, 2.0, false}};
    CHECK(sameHits(near, near));
    CHECK(!sameHits({near[1], near[0]}, near));  // out of order
    CHECK(!sameHits(near, {near[0], {2u, 2u, 2.001, false}}));
    CHECK(!sameHits(near, {near[0]}));
}

// ---- Insertion order ------------------------------------------------------------------------------------

void append(std::string& bytes, const void* data, size_t size) { bytes.append(static_cast<const char*>(data), size); }

std::string serialise(const std::vector<SpatialGrid::Found>& found) {
    std::string bytes;
    for (const auto& f : found) {
        append(bytes, &f.id, sizeof f.id);
        append(bytes, &f.handle, sizeof f.handle);
        append(bytes, &f.distanceSquared, sizeof f.distanceSquared);
    }
    return bytes + '|';
}

std::string serialise(const std::vector<SpatialGrid::Hit>& hits) {
    std::string bytes;
    for (const auto& h : hits) {
        append(bytes, &h.id, sizeof h.id);
        append(bytes, &h.handle, sizeof h.handle);
        append(bytes, &h.distance, sizeof h.distance);
        bytes += h.startsInside ? 'i' : 'o';
    }
    return bytes + '|';
}

std::string workload(const SpatialGrid& grid) {
    std::string bytes;
    Rng rng(77u);
    for (int q = 0; q < 40; ++q) {
        const glm::vec3 centre = drawPoint(rng, 40);
        std::vector<SpatialGrid::Found> found;
        grid.OverlapSphere(centre, 6.0f, {}, found);
        bytes += serialise(found);
        found.clear();
        grid.OverlapBox(centre, glm::vec3(5.0f), {}, found);
        bytes += serialise(found);
        found.clear();
        grid.NearestN(centre, 7, kInf, {}, found);
        bytes += serialise(found);
        std::vector<SpatialGrid::Hit> hits;
        grid.RaycastAll(centre, drawGround(rng, 3), kInf, {}, hits);
        bytes += serialise(hits);
    }
    return bytes;
}

std::string inputOrder(const std::vector<SpatialGrid::Entry>& entries) {
    std::string bytes;
    for (const auto& e : entries) {
        append(bytes, &e.id, sizeof e.id);
        append(bytes, &e.handle, sizeof e.handle);
        append(bytes, &e.position, sizeof e.position);
    }
    return bytes;
}

void permutations() {
    Scene scene;
    scene.config = square(32, 2.5f, glm::vec3(-40.0f, 0.0f, -40.0f));
    Rng rng(3u);
    for (uint32_t i = 0; i < 500; ++i) {
        const glm::vec3 place = drawPoint(rng, 40);
        const float radius = rng.below(2) == 0u ? 0.0f : 0.5f;
        SpatialGrid::Entry e = at(1u + i, place.x, place.y, place.z, radius);
        // Some entries stand on top of each other, and some pairs are the same (id, handle) in the same place.
        if (i % 25u == 1u) e.position = scene.entries.back().position;
        if (i % 50u == 3u) {
            e = scene.entries.back();
        }
        scene.entries.push_back(e);
    }
    SpatialGrid grid;
    CHECK(grid.Configure(scene.config));
    grid.Build(scene.entries);
    const std::string expected = workload(grid);
    CHECK(expected.size() > 1000u);

    size_t orders = 0;
    std::string previousInput = inputOrder(scene.entries);
    std::vector<SpatialGrid::Entry> shuffled = scene.entries;
    Rng order(4u);
    for (int run = 0; run < 50; ++run) {
        for (size_t i = shuffled.size() - 1; i > 0; --i) std::swap(shuffled[i], shuffled[order.below(static_cast<uint32_t>(i) + 1u)]);
        const std::string input = inputOrder(shuffled);
        if (input != previousInput) ++orders;
        previousInput = input;
        SpatialGrid other;
        CHECK(other.Configure(scene.config));
        other.Build(shuffled);
        CHECK_MSG(workload(other) == expected, "order " + std::to_string(run) + " answers differently");
    }
    CHECK_EQ(orders, size_t{50});  // the control: each of the 50 is a different order
}

// ---- Counts ----------------------------------------------------------------------------------------------

void counts() {
    SpatialGrid grid;
    CHECK(grid.Configure(square(10)));
    std::vector<SpatialGrid::Entry> entries;
    for (uint32_t i = 0; i < 100; ++i) entries.push_back(at(1u + i, static_cast<float>(i % 10u) + 0.5f, 0.0f, static_cast<float>(i / 10u) + 0.5f));
    grid.Build(entries);

    SpatialGrid::Stats stats;
    std::vector<SpatialGrid::Found> found;
    grid.OverlapSphere(glm::vec3(5.5f, 0.0f, 5.5f), 1.0f, {}, found, &stats);
    CHECK_EQ(found.size(), size_t{5});
    CHECK_EQ(stats.cellsVisited, uint32_t{9});  // cells 4 to 6 each way
    CHECK_EQ(stats.candidatesTested, uint32_t{9});
    // Stats are added to, never reset.
    grid.OverlapSphere(glm::vec3(5.5f, 0.0f, 5.5f), 1.0f, {}, found, &stats);
    CHECK_EQ(stats.cellsVisited, uint32_t{18});

    stats = {};
    std::vector<SpatialGrid::Hit> hits;
    grid.RaycastAll(glm::vec3(0.0f, 0.0f, 5.5f), glm::vec3(1.0f, 0.0f, 0.0f), kInf, {}, hits, 0, &stats);
    CHECK_EQ(hits.size(), size_t{10});
    CHECK_EQ(stats.cellsVisited, uint32_t{10});  // one row
    CHECK_EQ(stats.candidatesTested, uint32_t{10});

    stats = {};
    found.clear();
    grid.NearestN(glm::vec3(5.5f, 0.0f, 5.5f), 1, kInf, {}, found, &stats);
    CHECK_EQ(stats.cellsVisited, uint32_t{9});  // the first disc, of one cell size, is enough

    // A query of a spread-out scene tests a small part of it: 5,000 entries over 200 by 200 metres in 2 metre cells.
    CHECK(grid.Configure(square(100, 2.0f, glm::vec3(-100.0f, 0.0f, -100.0f))));
    Rng rng(9u);
    std::vector<SpatialGrid::Entry> many;
    for (uint32_t i = 0; i < 5000; ++i) {
        const glm::vec3 place = drawGround(rng, 100);
        many.push_back(at(1u + i, place.x, place.y, place.z, 0.5f));
    }
    grid.Build(many);
    stats = {};
    found.clear();
    grid.OverlapSphere(glm::vec3(3.0f, 0.0f, 3.0f), 6.0f, {}, found, &stats);
    CHECK(!found.empty());
    CHECK(stats.candidatesTested < 500u);
    CHECK(stats.cellsVisited <= 64u);  // the disc of 6.5 is 13 metres wide: 8 cells of 2
    stats = {};
    hits.clear();
    grid.RaycastAll(glm::vec3(-100.0f, 0.0f, -100.0f), glm::vec3(1.0f, 0.0f, 1.0f), kInf, {}, hits, 0, &stats);
    CHECK(!hits.empty());
    CHECK(stats.candidatesTested < 1500u);
    stats = {};
    found.clear();
    grid.NearestN(glm::vec3(3.0f, 0.0f, 3.0f), 8, kInf, {}, found, &stats);
    CHECK_EQ(found.size(), size_t{8});
    CHECK(stats.candidatesTested < 500u);
}

// ---- A pinned workload ------------------------------------------------------------------------------------

uint64_t fnv(const std::string& bytes) {
    uint64_t hash = 14695981039346656037ull;
    for (const char c : bytes) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    return hash;
}

// The answers of one scene: the same from GCC, Clang and MSVC, because every operation in them is an IEEE basic one. The ray answers
// are the grid's own (the brute force's differ from them in the last bits); the other three are the brute force's too.
std::string pinnedAnswers(const Scene& scene, bool brute) {
    SpatialGrid grid;
    grid.Configure(scene.config);
    grid.Build(scene.entries);
    std::string bytes;
    Rng rng(123u);
    for (int q = 0; q < 50; ++q) {
        const glm::vec3 centre = drawPoint(rng, 40);
        std::vector<SpatialGrid::Found> found;
        if (brute) found = bruteSphere(scene, centre, 8.0f, {});
        else grid.OverlapSphere(centre, 8.0f, {}, found);
        bytes += serialise(found);
        found.clear();
        if (brute) found = bruteBox(scene, centre, glm::vec3(4.0f), {});
        else grid.OverlapBox(centre, glm::vec3(4.0f), {}, found);
        bytes += serialise(found);
        found.clear();
        if (brute) found = bruteNearest(scene, centre, 6, kInf, {});
        else grid.NearestN(centre, 6, kInf, {}, found);
        bytes += serialise(found);
    }
    return bytes;
}

std::string pinnedRays(const Scene& scene) {
    SpatialGrid grid;
    grid.Configure(scene.config);
    grid.Build(scene.entries);
    std::string bytes;
    Rng rng(321u);
    for (int q = 0; q < 50; ++q) {
        const glm::vec3 origin = drawPoint(rng, 40);
        std::vector<SpatialGrid::Hit> hits;
        grid.RaycastAll(origin, drawPoint(rng, 7), 200.0f, {}, hits);
        bytes += serialise(hits);
    }
    return bytes;
}

void pinned() {
    const Scene scene = makeScene(1000u);
    CHECK(scene.entries.size() > 50u);
    CHECK_EQ(fnv(pinnedAnswers(scene, false)), fnv(pinnedAnswers(scene, true)));
    CHECK_EQ(fnv(pinnedAnswers(scene, false)), kAnswersPin);
    CHECK_EQ(fnv(pinnedRays(scene)), kRaysPin);
    // The control: one entry one step aside, and both move.
    Scene moved = scene;
    moved.entries.front().position.x += 0.0625f;
    CHECK(fnv(pinnedAnswers(moved, false)) != kAnswersPin);
    CHECK(fnv(pinnedRays(moved)) != kRaysPin);
}

// ---- The registry adapter ----------------------------------------------------------------------------------

struct Unit {
    float radius{0.0f};
    uint32_t mask{kQueryAllLayers};
};

std::optional<SpatialShape> unitShape(const entt::registry& registry, entt::entity entity) {
    const auto* unit = registry.try_get<Unit>(entity);
    if (unit == nullptr) return std::nullopt;
    return SpatialShape{unit->radius, unit->mask};
}

SpatialGrid::BuildReport rebuild(SpatialIndex& index, const entt::registry& registry) {
    return index.Rebuild(registry, registry.view<Unit>(), [&](entt::entity e) { return unitShape(registry, e); });
}

entt::entity unit(entt::registry& registry, const glm::vec3& position, float radius = 0.0f, uint32_t mask = kQueryAllLayers) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = position;
    registry.emplace<Unit>(e, Unit{radius, mask});
    EntityIds::AssignIfInUse(registry, e);
    return e;
}

SpatialIndex worldIndex(NavBounds::Plane plane = NavBounds::Plane::XZ) {
    SpatialIndex index;
    index.Configure(square(32, 2.0f, glm::vec3(-32.0f, plane == NavBounds::Plane::XY ? 32.0f : 0.0f, -32.0f), plane));
    return index;
}

std::vector<entt::entity> around(const SpatialIndex& index, const glm::vec3& centre, float radius, const QueryFilter& filter = {}) {
    std::vector<entt::entity> out;
    index.OverlapSphere(centre, radius, out, filter);
    return out;
}

void stableOrder() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity a = unit(registry, glm::vec3(1.0f, 0.0f, 0.0f));
    const entt::entity b = unit(registry, glm::vec3(2.0f, 0.0f, 0.0f));
    const entt::entity c = unit(registry, glm::vec3(3.0f, 0.0f, 0.0f));
    registry.destroy(b);
    const entt::entity d = unit(registry, glm::vec3(4.0f, 0.0f, 0.0f));
    // The control of the test itself: d took b's index, so index order (a, d, c) is not id order (a, c, d).
    CHECK(entt::to_entity(d) < entt::to_entity(c));
    CHECK_EQ(SpatialKey(registry, a), uint64_t{1});
    CHECK_EQ(SpatialKey(registry, d), uint64_t{4});

    SpatialIndex index = worldIndex();
    CHECK_EQ(rebuild(index, registry).inserted, size_t{3});
    CHECK(around(index, glm::vec3(0.0f), 10.0f) == (std::vector<entt::entity>{a, c, d}));

    std::vector<entt::entity> out;
    index.NearestN(glm::vec3(4.0f, 0.0f, 0.0f), 2, kInf, out);
    CHECK(out == (std::vector<entt::entity>{d, c}));
    out.clear();
    index.OverlapBox(glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(1.5f, 0.0f, 1.0f), out);
    CHECK(out == (std::vector<entt::entity>{a, c}));
    // Appends.
    index.OverlapBox(glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(0.0f), out);
    CHECK(out == (std::vector<entt::entity>{a, c, d}));

    // An entity without an id comes after every id, by index.
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = glm::vec3(0.5f, 0.0f, 0.0f);
    registry.emplace<Unit>(e);
    CHECK_EQ(SpatialKey(registry, e), (uint64_t{1} << 63) | entt::to_entity(e));
    CHECK(EntityIds::Before(registry, a, e));
    rebuild(index, registry);
    CHECK(around(index, glm::vec3(0.0f), 10.0f) == (std::vector<entt::entity>{a, c, d, e}));
    // A value past kMax is no id.
    registry.emplace<IdComponent>(e, IdComponent{EntityIds::kMax + 1u});
    CHECK_EQ(SpatialKey(registry, e), (uint64_t{1} << 63) | entt::to_entity(e));
}

// The same world built in two orders answers alike by id, and without ids it does not (the control).
void creationOrder() {
    const auto build = [](entt::registry& registry, bool reversed, bool ids) {
        if (ids) EntityIds::Attach(registry);
        for (int n = 0; n < 40; ++n) {
            const int i = reversed ? 39 - n : n;
            const entt::entity e = registry.create();
            registry.emplace<TransformComponent>(e).position = glm::vec3(static_cast<float>(i % 5), 0.0f, static_cast<float>(i % 3));
            registry.emplace<Unit>(e, Unit{0.25f, kQueryAllLayers});
            if (ids) CHECK(EntityIds::AssignExact(registry, e, static_cast<uint64_t>(i) + 1u));
        }
    };
    const auto answers = [](const entt::registry& registry) {
        SpatialIndex index = worldIndex();
        rebuild(index, registry);
        std::string bytes;
        std::vector<entt::entity> out;
        index.OverlapSphere(glm::vec3(2.0f, 0.0f, 1.0f), 1.5f, out);
        index.NearestN(glm::vec3(2.0f, 0.0f, 1.0f), 9, kInf, out);
        for (const entt::entity e : out) {
            const glm::vec3 p = registry.get<TransformComponent>(e).position;
            bytes += std::to_string(EntityIds::Of(registry, e)) + "@" + std::to_string(p.x) + "," + std::to_string(p.z) + ";";
        }
        return bytes;
    };
    entt::registry forward;
    entt::registry backward;
    build(forward, false, true);
    build(backward, true, true);
    CHECK_MSG(answers(forward) == answers(backward), answers(forward) + " vs " + answers(backward));
    CHECK(answers(forward).size() > 50u);

    entt::registry plainForward;
    entt::registry plainBackward;
    build(plainForward, false, false);
    build(plainBackward, true, false);
    CHECK(answers(plainForward) != answers(plainBackward));
}

void leftOut() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity kept = unit(registry, glm::vec3(1.0f, 0.0f, 1.0f));
    const entt::entity off = unit(registry, glm::vec3(1.0f, 0.0f, 1.0f));
    const entt::entity parent = unit(registry, glm::vec3(0.0f));
    const entt::entity child = unit(registry, glm::vec3(1.0f, 0.0f, 1.0f));
    registry.emplace<HierarchyComponent>(child, HierarchyComponent{parent});
    const entt::entity bare = registry.create();  // no transform
    registry.emplace<Unit>(bare);
    unit(registry, glm::vec3(kNaN, 0.0f, 0.0f));
    const entt::entity plain = registry.create();  // no Unit: shapeOf says no
    registry.emplace<TransformComponent>(plain).position = glm::vec3(1.0f, 0.0f, 1.0f);

    SpatialIndex index = worldIndex();
    SpatialGrid::BuildReport report = rebuild(index, registry);
    CHECK_EQ(report.inserted, size_t{4});
    CHECK_EQ(report.refused, size_t{1});

    CHECK(Activation::SetActive(registry, off, false));
    CHECK(Activation::SetActive(registry, parent, false));
    CHECK_EQ(rebuild(index, registry).inserted, size_t{1});
    CHECK(around(index, glm::vec3(1.0f, 0.0f, 1.0f), 5.0f) == std::vector<entt::entity>{kept});

    // A range that names a destroyed entity, a vector here, leaves it out.
    const std::vector<entt::entity> range{kept, plain, bare, off};
    registry.destroy(bare);
    const auto report2 = index.Rebuild(registry, range, [](entt::entity) { return std::optional<SpatialShape>(SpatialShape{}); });
    CHECK_EQ(report2.inserted, size_t{2});  // kept and plain; off is switched off, bare is gone
    CHECK(around(index, glm::vec3(1.0f, 0.0f, 1.0f), 5.0f) == (std::vector<entt::entity>{kept, plain}));
}

// A parented unit is where its parents put it now, without waiting for the frame's transform pass.
void parented() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent).position = glm::vec3(10.0f, 0.0f, 0.0f);
    const entt::entity child = unit(registry, glm::vec3(1.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, HierarchyComponent{parent});

    SpatialIndex index = worldIndex();
    rebuild(index, registry);
    CHECK(around(index, glm::vec3(11.0f, 0.0f, 0.0f), 0.5f) == std::vector<entt::entity>{child});
    CHECK(around(index, glm::vec3(1.0f, 0.0f, 0.0f), 0.5f).empty());
    registry.get<TransformComponent>(parent).position.x = 20.0f;
    rebuild(index, registry);
    CHECK(around(index, glm::vec3(21.0f, 0.0f, 0.0f), 0.5f) == std::vector<entt::entity>{child});
}

void filtersAndRays() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity one = unit(registry, glm::vec3(3.0f, 0.0f, 0.0f), 0.5f, 1u);
    const entt::entity two = unit(registry, glm::vec3(6.0f, 0.0f, 0.0f), 1.0f, 2u);
    const entt::entity self = unit(registry, glm::vec3(0.0f), 0.5f);

    SpatialIndex index = worldIndex();
    rebuild(index, registry);

    QueryFilter filter;
    filter.ignore = self;
    CHECK(around(index, glm::vec3(0.0f), 10.0f, filter) == (std::vector<entt::entity>{one, two}));
    filter.layerMask = 2u;
    CHECK(around(index, glm::vec3(0.0f), 10.0f, filter) == std::vector<entt::entity>{two});
    // A stale handle of the same index ignores nobody.
    const entt::entity stale = entt::entity{entt::to_integral(self) ^ 0x100000u};
    QueryFilter other;
    other.ignore = stale;
    CHECK_EQ(around(index, glm::vec3(0.0f), 10.0f, other).size(), size_t{3});

    std::vector<PhysicsSystem::RayHit> hits;
    index.RaycastAll(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f, {}, hits);
    CHECK_EQ(hits.size(), size_t{3});
    if (hits.size() == 3) {
        CHECK(hits[0].entity == self && hits[1].entity == one && hits[2].entity == two);
        CHECK(hits[0].startsInside && hits[0].hit && hits[0].distance == 0.0f);
        CHECK_EQ(hits[0].normal.x, -1.0f);
        CHECK_EQ(hits[1].distance, 2.5f);
        CHECK(!hits[1].startsInside && !hits[1].isTrigger);
        CHECK_EQ(hits[1].point.x, 2.5f);
        CHECK_EQ(hits[1].normal.x, -1.0f);
        CHECK_EQ(hits[1].normal.z, 0.0f);
        CHECK_EQ(hits[2].distance, 5.0f);
    }
    // A ray with a vertical part: the distance is planar and the point is on the ray. A hit's normal is from the centre in the plane.
    hits.clear();
    QueryFilter outside;
    outside.hitFromInside = false;
    index.RaycastAll(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, -0.5f, 0.0f), 100.0f, outside, hits, 1);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK(hits[0].entity == one);
        CHECK_EQ(hits[0].distance, 2.5f);
        CHECK_EQ(hits[0].point.x, 2.5f);
        CHECK_NEAR(hits[0].point.y, -0.25f);
        CHECK_EQ(hits[0].normal.y, 0.0f);
    }
    // From inside a disc but off its centre, the normal still faces the ray, not away from the centre.
    hits.clear();
    index.RaycastAll(glm::vec3(0.25f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f, {}, hits, 1);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK(hits[0].entity == self && hits[0].startsInside);
        CHECK_EQ(hits[0].distance, 0.0f);
        CHECK_EQ(hits[0].point.x, 0.25f);
        CHECK_EQ(hits[0].normal.x, -1.0f);
    }
    // A point entry met dead on has no centre-to-point direction: the normal faces the ray.
    registry.get<Unit>(one).radius = 0.0f;
    rebuild(index, registry);
    filter.layerMask = kQueryAllLayers;
    hits.clear();
    index.RaycastAll(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f, filter, hits, 1);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK(hits[0].entity == one);
        CHECK_EQ(hits[0].normal.x, -1.0f);
    }

    // The 2D lane: an XY grid ignores z, and the normal is in the XY plane.
    entt::registry flat;
    EntityIds::Attach(flat);
    const entt::entity above = unit(flat, glm::vec3(0.0f, 5.0f, 40.0f), 1.0f);
    SpatialIndex upright = worldIndex(NavBounds::Plane::XY);
    rebuild(upright, flat);
    hits.clear();
    upright.RaycastAll(glm::vec3(0.0f, 0.0f, -3.0f), glm::vec3(0.0f, 1.0f, 0.0f), 100.0f, {}, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK(hits[0].entity == above);
        CHECK_EQ(hits[0].distance, 4.0f);
        CHECK_EQ(hits[0].point.y, 4.0f);
        CHECK_EQ(hits[0].normal.y, -1.0f);
    }
}

// Rebuild and queries read hashed state and write none of it; an entity gone after Rebuild is still in the answers.
void stateAndSnapshot() {
    entt::registry registry;
    EntityIds::Attach(registry);
    std::vector<entt::entity> units;
    for (int i = 0; i < 20; ++i) units.push_back(unit(registry, glm::vec3(static_cast<float>(i), 0.0f, 0.0f), 0.5f));
    const uint64_t before = StateHash::Compute(registry);
    SpatialIndex index = worldIndex();
    rebuild(index, registry);
    std::vector<entt::entity> out = around(index, glm::vec3(5.0f, 0.0f, 0.0f), 3.0f);
    index.NearestN(glm::vec3(0.0f), 3, kInf, out);
    std::vector<PhysicsSystem::RayHit> hits;
    index.RaycastAll(glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), kInf, {}, hits);
    CHECK(!out.empty() && !hits.empty());
    CHECK_EQ(StateHash::Compute(registry), before);
    registry.get<TransformComponent>(units[3]).position.y += 1.0f;  // the control: the hash does see the world
    CHECK(StateHash::Compute(registry) != before);

    registry.destroy(units[5]);
    const std::vector<entt::entity> stale = around(index, glm::vec3(5.0f, 0.0f, 0.0f), 0.1f);
    CHECK(stale == std::vector<entt::entity>{units[5]});
    rebuild(index, registry);
    CHECK(around(index, glm::vec3(5.0f, 0.0f, 0.0f), 0.1f).empty());
}

void runTests() {
    configureAndBuild();
    overlapSphere();
    overlapBox();
    xyPlane();
    nearestN();
    raycastAll();
    raysMeetPointsOnThem();
    cellWalk();
    cellWalkBetweenMiddles();
    oracle();
    permutations();
    counts();
    pinned();
    stableOrder();
    creationOrder();
    leftOut();
    parented();
    filtersAndRays();
    stateAndSnapshot();
}

} // namespace

TEST_MAIN("test_spatialgrid", 40)
