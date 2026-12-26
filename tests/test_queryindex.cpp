// HS2: the grid over collider bounds (core/BoundsGrid.hpp) and the query index on it (core/PhysicsQueryIndex.hpp).
//
// The claim is that an index answers a query with the same results, element for element and in the same order, as the walk over every collider. It is held two
// ways: the grid against a brute force over the boxes it was given, and the index's queries against PhysicsSystem's on many random worlds, floats by their bytes.

#include "core/BoundsGrid.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/PhysicsQueryIndex.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"

#include "TestHarness.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include <entt/entt.hpp>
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
    // Three draws as a vector: z's first, then y's, then x's, one a statement. Written as three arguments of one constructor the compiler would choose the order
    // (GCC takes the last first, Clang the first), and one seed would be two worlds.
    glm::vec3 Vec(float xLo, float xHi, float yLo, float yHi, float zLo, float zHi) {
        const float z = Range(zLo, zHi);
        const float y = Range(yLo, yHi);
        const float x = Range(xLo, xHi);
        return {x, y, z};
    }
    glm::vec3 Cube(float lo, float hi) { return Vec(lo, hi, lo, hi, lo, hi); }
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
    if (kind == 5) {
        base = rng.Vec(-1.0f, 1.0f, -10.0f, 10.0f, -1.0f, 1.0f);
        base.x *= 5.0e5f;
        base.z *= 5.0e5f;
    }
    std::vector<BoundsGrid::Item> items;
    for (int i = 0; i < count; ++i) {
        glm::vec3 centre = rng.Vec(-spread, spread, -4.0f, 4.0f, -spread, spread);
        if (kind == 1) {
            centre.z = rng.Range(-0.5f, 0.5f);
            centre.y = rng.Range(-spread, spread);
        }
        if (kind == 2) centre = rng.Vec(-0.3f, 0.3f, -4.0f, 4.0f, -spread * 8.0f, spread * 8.0f);
        glm::vec3 half = rng.Cube(0.05f, 1.5f);
        const uint32_t odd = rng.Below(100);
        if (odd < 3) {                                                                         // a floor
            half.z = rng.Range(20.0f, 300.0f);
            half.x = rng.Range(20.0f, 300.0f);
            half.y = 0.5f;
        }
        else if (odd < 5) half = glm::vec3(0.0f);                                              // a point
        else if (odd < 6) half = glm::vec3(rng.Range(0.0f, 90.0f), 0.0f, 0.0f);                // a segment
        if (kind == 4 && rng.Chance(0.02f)) {
            const float z = rng.Range(-1.0f, 1.0f);
            const float x = rng.Range(-1.0f, 1.0f);
            centre = glm::vec3(x, 0.0f, z) * 1.0e7f;
        }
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
    return rng.Cube(-spread, spread);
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
            glm::vec3 b = a + rng.Cube(0.0f, 6.0f);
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
            if (query % 3 == 0) direction = rng.Cube(-1.0f, 1.0f);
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
        const glm::vec3 c = rng.Vec(-100.0f, 100.0f, 0.0f, 2.0f, -100.0f, 100.0f);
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
        const float y = rng.Range(-60.0f, 60.0f);
        const float x = rng.Range(-100.0f, 100.0f);
        const glm::vec3 c(x, y, 0.0f);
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

// ---- The differential: the index's answers are the walk's ------------------------------------------------------

// Every byte of an answer, so that two answers are the same only when they are bit for bit the same.
struct Bytes {
    std::string text;
    template <typename T>
    void put(const T& value) {
        text.append(reinterpret_cast<const char*>(&value), sizeof(T));
    }
    void put(const glm::vec3& v) { put(v.x); put(v.y); put(v.z); }
};

void write(Bytes& b, const PhysicsSystem::RayHit& h) {
    b.put(h.hit); b.put(h.entity); b.put(h.distance); b.put(h.point); b.put(h.normal); b.put(h.startsInside); b.put(h.isTrigger); b.put(h.surface); b.put(h.part);
}
void write(Bytes& b, const ShapeCastHit& h) {
    b.put(h.hit); b.put(h.entity); b.put(h.fraction); b.put(h.distance); b.put(h.point); b.put(h.normal); b.put(h.startsOverlapping); b.put(h.penetration);
    b.put(h.isTrigger); b.put(h.converged); b.put(h.iterations); b.put(h.part); b.put(h.surface);
}
void write(Bytes& b, const PhysicsSystem::OverlapHit& h) {
    b.put(h.entity); b.put(h.normal); b.put(h.depth); b.put(h.isTrigger); b.put(h.part); b.put(h.surface);
}
template <typename T>
void write(Bytes& b, const std::vector<T>& list) {
    b.put(static_cast<uint32_t>(list.size()));
    for (const T& item : list) write(b, item);
}
void write(Bytes& b, const std::vector<entt::entity>& list) {
    b.put(static_cast<uint32_t>(list.size()));
    for (const entt::entity e : list) b.put(e);
}

// The accept hooks a cast asks: what they were asked, in order, and a yes or no that depends only on the candidate.
struct HookLog {
    Bytes asked;
    uint32_t calls{0};
    static bool Accept(void* user, const ShapeCastHit& candidate) {
        auto& log = *static_cast<HookLog*>(user);
        ++log.calls;
        write(log.asked, candidate);
        return (static_cast<uint32_t>(candidate.entity) + candidate.part) % 3u != 0u;
    }
    static bool Part(void* user, const ShapeCastHit& candidate) {
        auto& log = *static_cast<HookLog*>(user);
        ++log.calls;
        write(log.asked, candidate);
        return candidate.part % 2u != 0u;
    }
};

struct WorldOptions {
    float extent{8.0f};    // half the side of the square the colliders are put in
    int entities{30};
    bool snap{false};      // positions on a half grid and quarter turns: ties
    float offset{0.0f};    // how far the whole world is from the origin
    bool canonical{false};
    bool ids{false};
};

glm::vec3 randomPoint(Rng& rng, const WorldOptions& o) {
    glm::vec3 p = rng.Vec(-o.extent, o.extent, -2.0f, 4.0f, -o.extent, o.extent);
    if (o.snap) p = glm::vec3(std::round(p.x * 2.0f), std::round(p.y * 2.0f), std::round(p.z * 2.0f)) * 0.5f;
    return p + glm::vec3(o.offset, 0.0f, -o.offset);
}

uint32_t randomLayer(Rng& rng) { return 1u << rng.Below(3); }
uint32_t randomMask(Rng& rng) { return rng.Chance(0.8f) ? CollisionLayer::kAll : rng.Below(8); }

void fillTilemap(Rng& rng, entt::registry& registry, entt::entity e) {
    TilemapComponent map;
    map.atlasColumns = 3;
    const uint32_t w = 2 + rng.Below(6), h = 2 + rng.Below(4);
    map.Resize(w, h);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            if (rng.Chance(0.55f)) {
                const bool flipY = rng.Chance(0.2f);
                const bool flipX = rng.Chance(0.2f);
                const uint32_t tile = rng.Below(3);
                map.Set(x, y, TilemapComponent::MakeCell(tile, flipX, flipY));
            }
        }
    }
    registry.emplace<TilemapComponent>(e, map);
    TilemapColliderComponent collider;
    collider.layer = randomLayer(rng);
    collider.collidesWith = randomMask(rng);
    collider.isTrigger = rng.Chance(0.08f);
    if (rng.Chance(0.5f)) collider.shapes = {static_cast<uint8_t>(0), static_cast<uint8_t>(rng.Below(4)), static_cast<uint8_t>(rng.Below(4))};
    registry.emplace<TilemapColliderComponent>(e, collider);
}

entt::entity makeCollider(Rng& rng, entt::registry& registry, const WorldOptions& o, int& kindOut) {
    const entt::entity e = registry.create();
    auto& t = registry.emplace<TransformComponent>(e);
    t.position = randomPoint(rng, o);
    if (o.snap) t.rotation = glm::vec3(0.0f, static_cast<float>(rng.Below(4)) * 1.5707963f, 0.0f);
    else if (rng.Chance(0.7f)) t.rotation = rng.Cube(-3.0f, 3.0f);
    const uint32_t scale = rng.Below(20);
    if (scale < 3) t.scale = glm::vec3(rng.Range(0.3f, 3.0f));
    else if (scale < 6) t.scale = rng.Cube(0.3f, 3.0f);
    else if (scale == 6) t.scale = glm::vec3(-1.0f, 1.0f, 1.0f);
    else if (scale == 7 && rng.Chance(0.3f)) t.scale = glm::vec3(0.0f, 1.0f, 1.0f);
    if (rng.Chance(0.012f)) t.position.x = kNaN;
    if (rng.Chance(0.006f)) t.position.y = kInf;
    if (rng.Chance(0.006f)) t.scale = glm::vec3(kInf);

    const uint32_t pick = rng.Below(100);
    const uint32_t layer = randomLayer(rng), mask = randomMask(rng);
    const bool trigger = rng.Chance(0.1f);
    int kind = 0;
    if (pick < 26) {
        auto& box = registry.emplace<BoxColliderComponent>(e);
        box.size = o.snap ? glm::vec3(1.0f) : rng.Cube(0.1f, 3.0f);
        if (rng.Chance(0.02f)) box.size.x = -1.0f;
        if (rng.Chance(0.02f)) box.size = glm::vec3(50.0f, 0.5f, 50.0f);
        if (rng.Chance(0.1f)) box.center = rng.Cube(-1.0f, 1.0f);
        box.isTrigger = trigger; box.layer = layer; box.collidesWith = mask;
        kind = 1;
    } else if (pick < 40) {
        auto& sphere = registry.emplace<SphereColliderComponent>(e);
        sphere.radius = o.snap ? 0.5f : rng.Range(0.1f, 2.0f);
        if (rng.Chance(0.02f)) sphere.radius = -0.5f;
        sphere.isTrigger = trigger; sphere.layer = layer; sphere.collidesWith = mask;
        kind = 2;
    } else if (pick < 54) {
        auto& capsule = registry.emplace<CapsuleColliderComponent>(e);
        capsule.radius = rng.Range(0.1f, 1.0f);
        capsule.height = rng.Range(0.0f, 3.0f);
        capsule.isTrigger = trigger; capsule.layer = layer; capsule.collidesWith = mask;
        kind = 3;
    } else if (pick < 62) {
        auto& hull = registry.emplace<ConvexHullColliderComponent>(e);
        hull.sourcePrimitive = rng.Chance(0.9f) ? "Cube" : "Sphere";
        hull.isTrigger = trigger; hull.layer = layer; hull.collidesWith = mask;
        kind = 4;
    } else if (pick < 68) {
        auto& mesh = registry.emplace<MeshColliderComponent>(e);
        mesh.sourcePrimitive = rng.Chance(0.6f) ? "Cube" : "Plane";
        mesh.doubleSided = rng.Chance(0.5f);
        mesh.isTrigger = trigger; mesh.layer = layer; mesh.collidesWith = mask;
        kind = 5;
    } else if (pick < 80) {
        CompoundColliderComponent compound;
        const int parts = 1 + static_cast<int>(rng.Below(3));
        for (int i = 0; i < parts; ++i) {
            ColliderPart part;
            part.shape = static_cast<ColliderPart::Shape>(rng.Below(3));
            part.center = o.snap ? glm::vec3(0.0f) : rng.Cube(-1.0f, 1.0f);
            part.size = glm::vec3(rng.Range(0.2f, 1.5f));
            part.radius = rng.Range(0.1f, 0.8f);
            part.height = rng.Range(0.2f, 2.0f);
            part.isTrigger = rng.Chance(0.2f);
            part.layer = randomLayer(rng);
            part.collidesWith = randomMask(rng);
            part.surface = rng.Chance(0.3f) ? static_cast<SurfaceId>(rng.Below(4)) : kDefaultSurface;
            compound.parts.push_back(part);
        }
        registry.emplace<CompoundColliderComponent>(e, compound);
        kind = 6;
    } else if (pick < 88) {
        fillTilemap(rng, registry, e);
        kind = 7;
    } else if (pick < 91) {
        HeightfieldColliderComponent terrain;
        terrain.width = 4 + rng.Below(8);
        terrain.depth = 4 + rng.Below(8);
        terrain.heightScale = rng.Range(0.1f, 1.5f);
        terrain.isTrigger = trigger; terrain.layer = layer; terrain.collidesWith = mask;
        registry.emplace<HeightfieldColliderComponent>(e, terrain);
        kind = 8;
    } else if (pick < 95) {
        // Two colliders on one entity: the gather's precedence.
        registry.emplace<BoxColliderComponent>(e).layer = layer;
        registry.emplace<SphereColliderComponent>(e).radius = 1.5f;
        kind = 9;
    }
    if (rng.Chance(0.15f)) registry.emplace<PhysicsMaterialComponent>(e).surface = static_cast<SurfaceId>(rng.Below(4));
    kindOut = kind;
    return e;
}

struct World {
    std::vector<entt::entity> entities;
    std::vector<int> kinds;
};

void buildWorld(Rng& rng, entt::registry& registry, World& world, const WorldOptions& o) {
    for (int i = 0; i < o.entities; ++i) {
        int kind = 0;
        world.entities.push_back(makeCollider(rng, registry, o, kind));
        world.kinds.push_back(kind);
    }
    // A history: some destroyed and made again, so that the view's order is not the order of the list.
    for (int i = 0; i < o.entities / 8; ++i) {
        const std::size_t at = rng.Below(static_cast<uint32_t>(world.entities.size()));
        registry.destroy(world.entities[at]);
        world.entities[at] = makeCollider(rng, registry, o, world.kinds[at]);
    }
    // A few parents, each carrying a world matrix the children are placed under.
    for (std::size_t i = 1; i < world.entities.size(); ++i) {
        if (!rng.Chance(0.05f)) continue;
        const entt::entity parent = world.entities[rng.Below(static_cast<uint32_t>(i))];
        glm::mat4 matrix(1.0f);
        matrix[0][0] = rng.Range(0.5f, 2.0f);
        matrix[3] = glm::vec4(rng.Vec(-2.0f, 2.0f, -1.0f, 1.0f, -2.0f, 2.0f), 1.0f);
        registry.emplace_or_replace<WorldTransformComponent>(parent).matrix = matrix;
        registry.emplace_or_replace<HierarchyComponent>(world.entities[i]).parent = parent;
    }
    for (const entt::entity e : world.entities) {
        if (rng.Chance(0.04f)) Activation::SetActive(registry, e, false);
    }
    if (o.ids) {
        EntityIds::Attach(registry);
        for (std::size_t i = 0; i < world.entities.size(); ++i) {
            EntityIds::AssignExact(registry, world.entities[i], static_cast<EntityIds::Id>(world.entities.size() - i));
        }
    }
    auto& settings = registry.ctx().emplace<PhysicsSettings>();
    settings.canonicalOrder = o.canonical;
    settings.hasGroundPlane = rng.Chance(0.3f);
    settings.groundPlaneY = rng.Range(-2.0f, 0.0f);
}

QueryFilter randomFilter(Rng& rng, const World& world, bool mayApproximate) {
    QueryFilter f;
    if (rng.Chance(0.2f)) f.layerMask = rng.Below(8);
    if (rng.Chance(0.15f) && !world.entities.empty()) f.ignore = world.entities[rng.Below(static_cast<uint32_t>(world.entities.size()))];
    f.includeTriggers = rng.Chance(0.5f);
    if (rng.Chance(0.1f)) f.moverLayer = randomLayer(rng);
    f.approximateShapes = mayApproximate && rng.Chance(0.1f);
    f.hitFromInside = rng.Chance(0.6f);
    return f;
}

// A point in the world, more often than not near a collider.
glm::vec3 queryPoint(Rng& rng, const entt::registry& registry, const World& world, const WorldOptions& o) {
    if (!world.entities.empty() && rng.Chance(0.65f)) {
        const entt::entity e = world.entities[rng.Below(static_cast<uint32_t>(world.entities.size()))];
        if (const auto* t = registry.try_get<TransformComponent>(e)) {
            if (std::isfinite(t->position.x) && std::isfinite(t->position.y)) {
                glm::vec3 p = t->position;
                if (rng.Chance(0.7f)) p += rng.Cube(-1.5f, 1.5f);
                if (o.snap) p = glm::vec3(std::round(p.x * 2.0f), std::round(p.y * 2.0f), std::round(p.z * 2.0f)) * 0.5f;
                return p;
            }
        }
    }
    return randomPoint(rng, o);
}

glm::mat3 randomBasis(Rng& rng) {
    if (rng.Chance(0.4f)) return glm::mat3(1.0f);
    TransformComponent t;
    t.rotation = rng.Cube(-3.0f, 3.0f);
    return glm::mat3(t.getModelMatrix());
}

PhysicsShape randomShape(Rng& rng, const glm::vec3& at) {
    const uint32_t kind = rng.Below(3);
    if (kind == 0) {
        float radius = rng.Range(0.05f, 2.0f);
        if (rng.Chance(0.03f)) radius = 60.0f;
        return PhysicsShape::MakeSphere(at, radius);
    }
    if (kind == 1) {
        const float height = rng.Range(0.0f, 3.0f);
        const float radius = rng.Range(0.05f, 0.8f);
        const glm::mat3 basis = randomBasis(rng);
        return PhysicsShape::MakeCapsule(at, basis, radius, height);
    }
    const glm::vec3 half = rng.Vec(0.0f, 1.5f, 0.05f, 1.5f, 0.05f, 1.5f);
    const glm::mat3 basis = randomBasis(rng);
    return PhysicsShape::MakeBox(at, basis, half);
}

struct Witness {
    std::size_t queries{0}, different{0};
    std::size_t rayHits{0}, rayAllHits{0}, ties{0}, overlapFound{0}, shapeHits{0}, pointFound{0}, castHits{0}, grounded{0}, hookCalls{0}, approximate{0};
    std::size_t hitKinds[10]{};
    std::string firstDifference;
};

// One world, `count` queries of every kind, each asked of the walk and of the index. `indexFirst` asks the index before the walk has warmed any cache.
void compareWorld(Rng& rng, entt::registry& registry, const World& world, const WorldOptions& o, PhysicsQueryIndex& index, int count, bool indexFirst,
                  const std::string& label, Witness& witness) {
    const auto kindOf = [&](entt::entity e) {
        for (std::size_t i = 0; i < world.entities.size(); ++i) {
            if (world.entities[i] == e) return world.kinds[i];
        }
        return 0;
    };
    const auto compare = [&](const char* what, int query, const std::function<void(Bytes&, bool)>& run) {
        Bytes walk, grid;
        if (indexFirst) { run(grid, true); run(walk, false); }
        else { run(walk, false); run(grid, true); }
        ++witness.queries;
        if (walk.text != grid.text) {
            ++witness.different;
            if (witness.firstDifference.empty()) witness.firstDifference = label + ": " + what + ", query " + std::to_string(query);
        }
    };

    for (int q = 0; q < count; ++q) {
        const glm::vec3 origin = queryPoint(rng, registry, world, o);
        glm::vec3 direction = queryPoint(rng, registry, world, o) - origin;
        if (rng.Chance(0.2f)) direction = rng.Cube(-1.0f, 1.0f);
        if (rng.Chance(0.15f)) { direction = glm::vec3(0.0f); direction[rng.Below(3)] = rng.Chance(0.5f) ? -1.0f : 1.0f; }
        if (rng.Chance(0.05f)) direction.x = 1.0e-9f;
        if (rng.Chance(0.02f)) direction = glm::vec3(0.0f);
        float range = rng.Range(0.1f, o.extent * 3.0f);
        if (rng.Chance(0.1f)) range = kInf;
        if (rng.Chance(0.02f)) range = -1.0f;
        const QueryFilter filter = randomFilter(rng, world, true);
        witness.approximate += filter.approximateShapes ? 1 : 0;

        compare("Raycast", q, [&](Bytes& b, bool indexed) {
            const PhysicsSystem::RayHit hit = indexed ? index.Raycast(origin, direction, range, filter) : PhysicsSystem::Raycast(registry, origin, direction, range, filter);
            if (!indexed && hit.hit) { ++witness.rayHits; ++witness.hitKinds[kindOf(hit.entity)]; }
            write(b, hit);
        });
        const size_t maxHits = rng.Chance(0.5f) ? 0 : 1 + rng.Below(3);
        compare("RaycastAll", q, [&](Bytes& b, bool indexed) {
            std::vector<PhysicsSystem::RayHit> hits{PhysicsSystem::RayHit{}};   // appended to, never cleared
            if (indexed) index.RaycastAll(origin, direction, range, filter, hits, maxHits);
            else PhysicsSystem::RaycastAll(registry, origin, direction, range, filter, hits, maxHits);
            if (!indexed) {
                witness.rayAllHits += hits.size() - 1;
                for (std::size_t i = 2; i < hits.size(); ++i) witness.ties += hits[i].distance == hits[i - 1].distance ? 1 : 0;
            }
            write(b, hits);
        });

        float radius = rng.Range(0.05f, 3.0f);
        if (rng.Chance(0.05f)) radius = kInf;
        if (rng.Chance(0.03f)) radius = o.extent * 4.0f;
        if (rng.Chance(0.02f)) radius = -1.0f;
        compare("OverlapSphere", q, [&](Bytes& b, bool indexed) {
            std::vector<entt::entity> found;
            if (indexed) index.OverlapSphere(origin, radius, found, filter);
            else PhysicsSystem::OverlapSphere(registry, origin, radius, found, filter);
            if (!indexed) witness.overlapFound += found.size();
            write(b, found);
        });

        const PhysicsShape shape = randomShape(rng, origin);
        compare("OverlapShape", q, [&](Bytes& b, bool indexed) {
            std::vector<entt::entity> found;
            if (indexed) index.OverlapShape(shape, found, filter);
            else PhysicsSystem::OverlapShape(registry, shape, found, filter);
            write(b, found);
        });
        compare("OverlapShapeHits", q, [&](Bytes& b, bool indexed) {
            std::vector<PhysicsSystem::OverlapHit> found;
            if (indexed) index.OverlapShapeHits(shape, found, filter);
            else PhysicsSystem::OverlapShapeHits(registry, shape, found, filter);
            if (!indexed) witness.shapeHits += found.size();
            write(b, found);
        });
        compare("OverlapPoint", q, [&](Bytes& b, bool indexed) {
            std::vector<entt::entity> found;
            if (indexed) index.OverlapPoint(origin, found, filter);
            else PhysicsSystem::OverlapPoint(registry, origin, found, filter);
            if (!indexed) witness.pointFound += found.size();
            write(b, found);
        });

        compare("IsGrounded", q, [&](Bytes& b, bool indexed) {
            const float below = 0.05f + 0.1f * static_cast<float>(q % 7);
            const bool grounded = indexed ? index.IsGrounded(origin, below, filter) : PhysicsSystem::IsGrounded(registry, origin, below, filter);
            if (!indexed) witness.grounded += grounded ? 1 : 0;
            b.put(grounded);
        });

        glm::vec3 motion = rng.Cube(-1.0f, 1.0f);
        motion *= rng.Range(0.0f, o.extent * 2.0f);
        if (rng.Chance(0.05f)) motion = glm::vec3(0.0f);
        ShapeCastOptions options;
        options.reportInitialOverlap = rng.Chance(0.7f);
        if (rng.Chance(0.3f)) options.initialOverlapDepth = rng.Chance(0.5f) ? 0.0f : 0.5f;
        const bool hooked = rng.Chance(0.3f);
        const bool partHooked = rng.Chance(0.25f);
        const size_t castHits = rng.Chance(0.5f) ? 0 : 1 + rng.Below(3);
        compare("ShapeCastAll", q, [&](Bytes& b, bool indexed) {
            HookLog log;
            ShapeCastOptions asked = options;
            asked.acceptUser = &log;
            if (hooked) asked.accept = &HookLog::Accept;
            if (partHooked) asked.acceptPart = &HookLog::Part;
            std::vector<ShapeCastHit> found;
            if (indexed) index.ShapeCastAll(shape, motion, filter, asked, found, castHits);
            else PhysicsSystem::ShapeCastAll(registry, shape, motion, filter, asked, found, castHits);
            if (!indexed) { witness.castHits += found.size(); witness.hookCalls += log.calls; }
            write(b, found);
            b.put(log.calls);
            b.text += log.asked.text;
        });
        compare("ShapeCast", q, [&](Bytes& b, bool indexed) {
            const ShapeCastHit hit = indexed ? index.ShapeCast(shape, motion, filter, options) : PhysicsSystem::ShapeCast(registry, shape, motion, filter, options);
            write(b, hit);
        });
    }
}

void testDifferential() {
    Witness witness;
    const int scenes = 1400;
    for (int scene = 0; scene < scenes; ++scene) {
        Rng rng(5000u + static_cast<uint64_t>(scene));
        WorldOptions o;
        o.extent = scene % 4 == 0 ? 2.0f : scene % 4 == 1 ? 8.0f : scene % 4 == 2 ? 30.0f : 12.0f;
        o.entities = scene % 9 == 0 ? static_cast<int>(rng.Below(4)) : scene % 100 == 7 ? 300 : 4 + static_cast<int>(rng.Below(46));
        o.snap = scene % 3 == 0;
        o.offset = scene % 13 == 5 ? 4096.0f : scene % 31 == 6 ? 1.0e5f : 0.0f;
        o.canonical = scene % 5 == 1 || scene % 5 == 2;
        o.ids = scene % 2 == 0;
        entt::registry registry;
        World world;
        buildWorld(rng, registry, world, o);
        PhysicsQueryIndex index;
        index.Build(registry);
        compareWorld(rng, registry, world, o, index, 6, scene % 2 == 1, "scene " + std::to_string(scene), witness);
    }
    CHECK_MSG(witness.different == 0, witness.firstDifference);
    CHECK_EQ(witness.different, std::size_t{0});
    CHECK(witness.queries > 60000);
    // Every kind of answer happened, or the comparison proved nothing about it.
    CHECK(witness.rayHits > 1500);
    CHECK(witness.rayAllHits > 3000);
    CHECK(witness.ties > 30);
    CHECK(witness.overlapFound > 3000);
    CHECK(witness.shapeHits > 3000);
    CHECK(witness.pointFound > 400);
    CHECK(witness.castHits > 3000);
    CHECK(witness.grounded > 800);
    CHECK(witness.hookCalls > 1000);
    CHECK(witness.approximate > 300);
    for (int kind = 1; kind <= 9; ++kind) CHECK_MSG(witness.hitKinds[kind] > 0, "a ray never hit collider kind " + std::to_string(kind));
}

// Controls: the comparison sees a difference when there is one, ties are real, and the canonical flag is honoured.
void testDifferentialCanFail() {
    // A collider moved after Build (which the contract forbids): the walk sees it, the index does not.
    {
        entt::registry registry;
        const entt::entity e = registry.create();
        registry.emplace<TransformComponent>(e).position = glm::vec3(0.0f);
        registry.emplace<BoxColliderComponent>(e);
        PhysicsQueryIndex index;
        index.Build(registry);
        registry.get<TransformComponent>(e).position = glm::vec3(40.0f, 0.0f, 0.0f);
        const QueryFilter filter;
        const PhysicsSystem::RayHit walk = PhysicsSystem::Raycast(registry, {40.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, filter);
        const PhysicsSystem::RayHit stale = index.Raycast({40.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, filter);
        CHECK(walk.hit);
        CHECK(!stale.hit);
        Bytes a, b;
        write(a, walk);
        write(b, stale);
        CHECK(a.text != b.text);
        index.Build(registry);
        CHECK(index.Raycast({40.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, filter).hit);
    }
    // Two colliders at one place: the first of the walk wins, so the order they are walked in is what the answer is. The view walks the newest first; `canonicalOrder`
    // walks by stable id, and the ids here are given so that the two orders pick different winners.
    for (const bool canonical : {false, true}) {
        entt::registry registry;
        const entt::entity older = registry.create(), newer = registry.create();
        for (const entt::entity e : {older, newer}) {
            registry.emplace<TransformComponent>(e);
            registry.emplace<BoxColliderComponent>(e);
        }
        EntityIds::Attach(registry);
        EntityIds::AssignExact(registry, older, 1);
        EntityIds::AssignExact(registry, newer, 2);
        registry.ctx().emplace<PhysicsSettings>().canonicalOrder = canonical;
        PhysicsQueryIndex index;
        index.Build(registry);
        const QueryFilter filter;
        const PhysicsSystem::RayHit walk = PhysicsSystem::Raycast(registry, {0.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, filter);
        const PhysicsSystem::RayHit found = index.Raycast({0.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, filter);
        CHECK(walk.hit);
        CHECK(walk.entity == (canonical ? older : newer));
        CHECK(found.entity == walk.entity);
    }
}

// A cast's tolerance grows with the largest coordinate of the pair, so a very large collider whose centre is far away is touched from further off. The box the index
// asks the grid with must grow by as much, or it leaves out a collider the walk hits.
void testCastToleranceOfAFarTarget() {
    entt::registry registry;
    const entt::entity wall = registry.create();
    auto& t = registry.emplace<TransformComponent>(wall);
    t.position = glm::vec3(500010.5f, 0.0f, 0.0f);   // its near face at x = 10.5
    registry.emplace<BoxColliderComponent>(wall).size = glm::vec3(1.0e6f, 4.0f, 4.0f);
    PhysicsQueryIndex index;
    index.Build(registry);

    const QueryFilter filter;
    const PhysicsShape sphere = PhysicsShape::MakeSphere(glm::vec3(0.0f), 0.5f);
    const glm::vec3 motion(9.5f, 0.0f, 0.0f);   // the sweep ends half a unit short of the face
    const ShapeCastHit walk = PhysicsSystem::ShapeCast(registry, sphere, motion, filter);
    CHECK(walk.hit);   // the premise: the walk's tolerance reaches it
    Bytes a, b;
    write(a, walk);
    write(b, index.ShapeCast(sphere, motion, filter));
    CHECK(a.text == b.text);
}

// The index does prune: a short ray and a small overlap in a wide world are asked about a few of its colliders.
void testIndexPrunes() {
    entt::registry registry;
    Rng rng(91u);
    for (int i = 0; i < 2000; ++i) {
        const entt::entity e = registry.create();
        const float z = rng.Range(-100.0f, 100.0f);
        const float x = rng.Range(-100.0f, 100.0f);
        registry.emplace<TransformComponent>(e).position = glm::vec3(x, 0.0f, z);
        registry.emplace<BoxColliderComponent>(e);
    }
    PhysicsQueryIndex index;
    index.Build(registry);
    CHECK_EQ(index.Size(), std::size_t{2000});
    const QueryFilter filter;
    std::vector<entt::entity> found;
    index.OverlapSphere({10.0f, 0.0f, 10.0f}, 3.0f, found, filter);
    CHECK(index.LastStats().candidates < 100u);
    index.Raycast({0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.3f}, 20.0f, filter);
    CHECK(index.LastStats().candidates < 100u);
    index.ShapeCast(PhysicsShape::MakeSphere({5.0f, 0.0f, 5.0f}, 0.5f), {6.0f, 0.0f, 0.0f}, filter);
    CHECK(index.LastStats().candidates < 100u);
    // And a query over everything is handed everything.
    index.OverlapSphere({0.0f, 0.0f, 0.0f}, kInf, found, filter);
    CHECK_EQ(index.LastStats().candidates, std::size_t{2000});
}

// What is gone after Build is left out, not answered for and not a crash. An index that was never built finds nothing.
void testStale() {
    PhysicsQueryIndex empty;
    const QueryFilter filter;
    std::vector<entt::entity> found;
    empty.OverlapSphere(glm::vec3(0.0f), 10.0f, found, filter);
    CHECK(found.empty());
    CHECK(!empty.Raycast(glm::vec3(0.0f), {0.0f, -1.0f, 0.0f}, 10.0f, filter).hit);
    CHECK(!empty.ShapeCast(PhysicsShape::MakeSphere(glm::vec3(0.0f), 1.0f), {1.0f, 0.0f, 0.0f}, filter).hit);
    CHECK(!empty.IsGrounded(glm::vec3(0.0f), 1.0f, filter));
    CHECK_EQ(empty.Size(), std::size_t{0});

    entt::registry registry;
    std::vector<entt::entity> made;
    for (int i = 0; i < 6; ++i) {
        const entt::entity e = registry.create();
        registry.emplace<TransformComponent>(e).position = glm::vec3(static_cast<float>(i) * 3.0f, 0.0f, 0.0f);
        if (i % 3 == 0) registry.emplace<BoxColliderComponent>(e);
        else if (i % 3 == 1) registry.emplace<ConvexHullColliderComponent>(e).sourcePrimitive = "Cube";
        else registry.emplace<HeightfieldColliderComponent>(e).width = 4;
        made.push_back(e);
    }
    PhysicsQueryIndex index;
    index.Build(registry);
    registry.destroy(made[0]);
    registry.remove<ConvexHullColliderComponent>(made[1]);
    registry.destroy(made[2]);
    const entt::entity recycled = registry.create();   // takes one of the destroyed slots with a new version
    registry.emplace<TransformComponent>(recycled);
    registry.emplace<BoxColliderComponent>(recycled);
    Activation::SetActive(registry, made[3], false);
    index.OverlapSphere(glm::vec3(8.0f, 0.0f, 0.0f), kInf, found, filter);
    // The walk's answer, less what was made after Build.
    std::vector<entt::entity> walk;
    PhysicsSystem::OverlapSphere(registry, glm::vec3(8.0f, 0.0f, 0.0f), kInf, walk, filter);
    CHECK(std::find(walk.begin(), walk.end(), recycled) != walk.end());
    walk.erase(std::remove(walk.begin(), walk.end(), recycled), walk.end());
    CHECK(!walk.empty());
    CHECK(found == walk);
    // The terrain that is left still answers.
    CHECK(index.Raycast({15.0f, 20.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 60.0f, filter).entity == made[5]);
    CHECK(!index.Raycast({0.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, filter).hit);
    index.Clear();
    CHECK_EQ(index.Size(), std::size_t{0});
    found.clear();
    index.OverlapSphere(glm::vec3(8.0f, 0.0f, 0.0f), kInf, found, filter);
    CHECK(found.empty());
}

void runTests() {
    testDifferential();
    testDifferentialCanFail();
    testCastToleranceOfAFarTarget();
    testIndexPrunes();
    testStale();
    testGridAgainstBruteForce();
    testGridOracleCanFail();
    testGridPrunes();
    testGridEdges();
}

} // namespace

// Nothing here depends on the machine, the layers or a device.
TEST_MAIN("test_queryindex", 84)
