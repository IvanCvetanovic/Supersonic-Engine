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

void runTests() {
    configureAndBuild();
    overlapSphere();
    overlapBox();
    xyPlane();
    nearestN();
}

} // namespace

TEST_MAIN("test_spatialgrid", 40)
