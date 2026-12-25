// The spatial grid (card HS1): who is near, without walking everything.
//
// Hand-numbered cases for each query first: the answer of each is worked out in a comment above it. Then the oracle (a brute force
// written from the definition, with no cells), the insertion-order permutations, the counts, a pinned hash of a seeded workload's
// answers, and the registry adapter.

#include "TestHarness.hpp"

#include "core/SpatialGrid.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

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

void runTests() {
    configureAndBuild();
    overlapSphere();
    overlapBox();
    xyPlane();
    nearestN();
    raycastAll();
    cellWalk();
}

} // namespace

TEST_MAIN("test_spatialgrid", 40)
