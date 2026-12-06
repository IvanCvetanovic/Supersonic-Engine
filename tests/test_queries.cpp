// The query layer (S3): exact shapes, multi-hit rays, overlap by shape, point queries.
//
// What this holds, in the order it is written:
//
//  1. RayGeometry, the pure ray tests, with numbers that can be checked by hand: a diamond,
//     a capsule's shoulder, a prism's hypotenuse. No registry.
//  2. The registry cases the card names. Each is a hand-placed scene whose answer is worked out
//     in the comment above it; the ones that were wrong before S3 say what the old code answered.
//  3. THE ORACLE (namespace oracle): an independent implementation of what a query should answer,
//     written from the definition of each shape and sharing no code with the engine's - no
//     CollisionSAT, no RayGeometry, no placement from PhysicsSystem, no Heightfield. A ray is
//     found as the first root of a CONVEX function along it (ternary search for the bottom of
//     the bowl, then bisection), an overlap is a GJK distance, and a point is the shape's own
//     distance function. It is run over a few hundred seeded random scenes that mix every collider
//     kind, rotated, scaled and parented, with rays that start inside, graze and miss.
//     Because the engine works in float and the oracle in double, and because a ray that grazes a
//     surface is decided by the last bit, every comparison is a SANDWICH: the oracle answers for
//     the shape grown by a margin and for the shape shrunk by it, and the engine's answer has to
//     lie between the two. A disagreement the margin cannot excuse is a bug in one of them.
//  4. The solver differential: a probe against every collider kind on a pose grid, held against a
//     real PhysicsSystem::Update contact list - the guard against the query path's copy of the
//     solver's placement drifting from the solver.
//  5. That a query is a READ: it leaves the registry's components, the state hash and every
//     transform bit for bit as it found them, and answers the same on a warm memo and a cold one.

#include "TestHarness.hpp"

#include "core/CollisionHull.hpp"
#include "core/Components.hpp"
#include "core/ConvexDecomposition.hpp"
#include "core/ConvexHull.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RayGeometry.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/norm.hpp>

using namespace Supersonic;

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) {
    return bitsOf(a.x) == bitsOf(b.x) && bitsOf(a.y) == bitsOf(b.y) && bitsOf(a.z) == bitsOf(b.z);
}

bool nearVec(const glm::vec3& a, const glm::vec3& b, float eps = 1e-4f) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps && std::fabs(a.z - b.z) <= eps;
}

// FNV-1a over raw bytes, the same hash the engine's own determinism suites use for "every bit".
struct Fnv {
    uint64_t value{1469598103934665603ull};
    void bytes(const void* data, size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) { value ^= p[i]; value *= 1099511628211ull; }
    }
    void f(float x) { bytes(&x, sizeof(x)); }
    void v(const glm::vec3& x) { f(x.x); f(x.y); f(x.z); }
    void u(uint32_t x) { bytes(&x, sizeof(x)); }
};

// A deterministic generator that is OURS. std::uniform_real_distribution is implementation-defined, and a
// test whose scenes differ between libraries would be a test whose failures cannot be reproduced.
struct Lcg {
    uint64_t state;
    explicit Lcg(uint64_t seed) : state(seed * 6364136223846793005ull + 1442695040888963407ull) { next(); next(); }
    uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(state >> 33);
    }
    // [0, 1)
    double unit() { return static_cast<double>(next()) / 2147483648.0; }
    double range(double lo, double hi) { return lo + (hi - lo) * unit(); }
    int integer(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
    // Three draws IN ORDER, x then y then z. A call `glm::vec3(f(rng), f(rng), f(rng))` evaluates its arguments in an order the language leaves
    // open - right to left on GCC, left to right on Clang - so the same seed built two different scenes on two compilers, which is exactly
    // what a number compared between a cloud and a laptop must not do.
    glm::vec3 vec3(double loX, double hiX, double loY, double hiY, double loZ, double hiZ) {
        const double x = range(loX, hiX);
        const double y = range(loY, hiY);
        const double z = range(loZ, hiZ);
        return glm::vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
    }
    bool chance(double p) { return unit() < p; }
};

// ---- Building scenes -----------------------------------------------------------------------

entt::entity makeBox(entt::registry& registry, const glm::vec3& position,
                     const glm::vec3& size = glm::vec3(1.0f),
                     const glm::vec3& rotation = glm::vec3(0.0f),
                     const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    transform.scale = scale;
    registry.emplace<BoxColliderComponent>(entity).size = size;
    return entity;
}

entt::entity makeCapsule(entt::registry& registry, const glm::vec3& position, float radius,
                         float height, const glm::vec3& rotation = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    auto& capsule = registry.emplace<CapsuleColliderComponent>(entity);
    capsule.radius = radius;
    capsule.height = height;
    return entity;
}

entt::entity makeSphere(entt::registry& registry, const glm::vec3& position, float radius) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<SphereColliderComponent>(entity).radius = radius;
    return entity;
}

// A prism: the ring in the local xy plane extruded `depth` along z, as an OBJ in the system's temp
// directory. (The same shape of file test_physics writes for the ramp tests.)
std::string prismObj(const std::vector<glm::vec2>& ring, float depth) {
    const size_t n = ring.size();
    const float half = depth * 0.5f;
    std::string obj = "# a collision prism\n";
    char line[96];
    for (const float z : {half, -half}) {
        for (const glm::vec2& p : ring) {
            std::snprintf(line, sizeof line, "v %.9g %.9g %.9g\n", p.x, p.y, z);
            obj += line;
        }
    }
    const auto face = [&](size_t a, size_t b, size_t c) {
        std::snprintf(line, sizeof line, "f %zu %zu %zu\n", a, b, c);
        obj += line;
    };
    for (size_t i = 1; i + 1 < n; ++i) face(1, 1 + i, 2 + i);
    for (size_t i = 1; i + 1 < n; ++i) face(n + 1, n + 2 + i, n + 1 + i);
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        face(1 + i, n + 1 + j, 1 + j);
        face(1 + i, n + 1 + i, n + 1 + j);
    }
    return obj;
}

std::vector<std::string> g_tempFiles;

// A tag no other process shares: two copies of this suite running at once (a mutation harness runs several: S3's and X1's, which found that two of them
// writing, reading and deleting one file name each other's hulls out from under them and killed mutants for the wrong reason) must not touch the same
// files. The clock's ticks at the first call, which two processes do not start in the same nanosecond. (test_shapecast has the same function.)
const std::string& processTag() {
    static const std::string tag = std::to_string(static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()));
    return tag;
}

std::string writePrism(const std::string& name, const std::vector<glm::vec2>& ring, float depth) {
    const std::string path =
        (std::filesystem::temp_directory_path() / ("supersonic_test_queries_" + processTag() + "_" + name + ".obj")).string();
    std::ofstream out(path);
    out << prismObj(ring, depth);
    out.close();
    g_tempFiles.push_back(path);
    return path;
}

entt::entity makeHull(entt::registry& registry, const std::string& path, const glm::vec3& position,
                      const glm::vec3& rotation = glm::vec3(0.0f),
                      const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    transform.scale = scale;
    registry.emplace<ConvexHullColliderComponent>(entity).sourcePath = path;
    return entity;
}

const std::vector<glm::vec2> kTriangle = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}};

// A 2 x 2 square with its four corners cut by 0.5: an octagon.
const std::vector<glm::vec2> kChamfered = {{-1.0f, -0.5f}, {-0.5f, -1.0f}, {0.5f, -1.0f}, {1.0f, -0.5f},
                                           {1.0f, 0.5f},   {0.5f, 1.0f},   {-0.5f, 1.0f}, {-1.0f, 0.5f}};

// An L: the one concave shape in this file, which the decomposition has to cut in two.
const std::vector<glm::vec2> kL = {{0.0f, 0.0f}, {2.0f, 0.0f}, {2.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 2.0f}, {0.0f, 2.0f}};

const glm::vec3 kPlusX(1.0f, 0.0f, 0.0f);
const glm::vec3 kMinusY(0.0f, -1.0f, 0.0f);
const glm::vec3 kPlusZ(0.0f, 0.0f, 1.0f);

QueryFilter withTriggers() {
    QueryFilter filter;
    filter.includeTriggers = true;
    return filter;
}

QueryFilter old() {
    QueryFilter filter;
    filter.approximateShapes = true;
    return filter;
}

// ================================================================================================
// 1. RayGeometry
// ================================================================================================

// A unit box turned 45 degrees about z, as axes: a diamond whose corners are 0.7071 from the centre.
glm::mat3 aboutZ(float angle) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    return glm::mat3(glm::vec3(c, s, 0.0f), glm::vec3(-s, c, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
}

void testRayObbHandNumbers() {
    const float diag = std::sqrt(0.5f);   // 0.70710678: half the diamond's width
    const glm::mat3 diamond = aboutZ(glm::quarter_pi<float>());
    const glm::vec3 half(0.5f);

    // A ray along +x at y = 0.5: the diamond's edge is |x| + |y| = 0.7071, so it is entered at
    // x = -(0.7071 - 0.5) = -0.2071, which from x = -5 is 4.7929. The box's world bounds would say 4.2929.
    const RayGeometry::Hit hit = RayGeometry::RayObb(glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, 100.0f,
                                                     glm::vec3(0.0f), diamond, half);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 5.0f - (diag - 0.5f));
    CHECK_MSG(!hit.startsInside, "it begins outside");
    // The edge it crosses faces up and to the left.
    CHECK_NEAR(hit.normal.x, -diag);
    CHECK_NEAR(hit.normal.y, diag);
    CHECK_NEAR(hit.normal.z, 0.0f);

    // A ray along the line y = x + 0.9 is parallel to that edge and 0.19 above it (0.9 against 0.7071): it
    // misses the diamond, where the bounds would have been entered at x = -0.7071.
    const glm::vec3 slant = glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f));
    CHECK_MSG(!RayGeometry::RayObb(glm::vec3(-3.0f, -2.1f, 0.0f), slant, 100.0f, glm::vec3(0.0f), diamond, half).hit,
              "a ray beside the diamond's edge misses it");
    // The same ray 0.1 lower is inside the band the diamond fills.
    CHECK(RayGeometry::RayObb(glm::vec3(-3.0f, -2.3f, 0.0f), slant, 100.0f, glm::vec3(0.0f), diamond, half).hit);
}

void testRayObbConventions() {
    const glm::mat3 axes(1.0f);
    const glm::vec3 half(1.0f, 2.0f, 3.0f);

    // Axis aligned, from -x onto the face at x = -1: distance 4 from x = -5, normal -x.
    RayGeometry::Hit hit = RayGeometry::RayObb(glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 100.0f, glm::vec3(0.0f), axes, half);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.0f);
    CHECK(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));

    // A box that is not at the origin: the centre is subtracted first.
    hit = RayGeometry::RayObb(glm::vec3(-5.0f, 10.0f, 0.0f), kPlusX, 100.0f, glm::vec3(0.0f, 10.0f, 0.0f), axes, half);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.0f);

    // Range: a face exactly at maxDistance still counts, one beyond it does not.
    CHECK(RayGeometry::RayObb(glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 4.0f, glm::vec3(0.0f), axes, half).hit);
    CHECK(!RayGeometry::RayObb(glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 3.99f, glm::vec3(0.0f), axes, half).hit);

    // Parallel to a slab: outside it a miss, inside it unconstrained.
    CHECK(!RayGeometry::RayObb(glm::vec3(-5.0f, 2.5f, 0.0f), kPlusX, 100.0f, glm::vec3(0.0f), axes, half).hit);
    CHECK(RayGeometry::RayObb(glm::vec3(-5.0f, 1.9f, 0.0f), kPlusX, 100.0f, glm::vec3(0.0f), axes, half).hit);

    // Pointing away, or past: no hit.
    CHECK(!RayGeometry::RayObb(glm::vec3(-5.0f, 0.0f, 0.0f), -kPlusX, 100.0f, glm::vec3(0.0f), axes, half).hit);
    CHECK(!RayGeometry::RayObb(glm::vec3(5.0f, 0.0f, 0.0f), kPlusX, 100.0f, glm::vec3(0.0f), axes, half).hit);

    // Inside: distance 0, normal opposite the ray, flagged - whichever way the ray points.
    for (const glm::vec3& direction : {kPlusX, -kPlusX, kMinusY, glm::normalize(glm::vec3(1.0f, 2.0f, 3.0f))}) {
        hit = RayGeometry::RayObb(glm::vec3(0.2f, -0.3f, 0.4f), direction, 100.0f, glm::vec3(0.0f), axes, half);
        CHECK(hit.hit && hit.startsInside);
        CHECK_NEAR(hit.t, 0.0f);
        CHECK(sameBits(hit.normal, -direction));
    }

    // On the surface is inside (the box is a closed solid).
    hit = RayGeometry::RayObb(glm::vec3(-1.0f, 0.0f, 0.0f), kPlusX, 100.0f, glm::vec3(0.0f), axes, half);
    CHECK(hit.hit && hit.startsInside);
}

void testRayGeometryRefusesNonFiniteInput() {
    const glm::mat3 axes(1.0f);
    const glm::vec3 half(1.0f);
    const glm::vec3 good(-5.0f, 0.0f, 0.0f);
    CHECK(RayGeometry::RayObb(good, kPlusX, 100.0f, glm::vec3(0.0f), axes, half).hit);

    CHECK(!RayGeometry::RayObb(glm::vec3(kNaN, 0.0f, 0.0f), kPlusX, 100.0f, glm::vec3(0.0f), axes, half).hit);
    CHECK(!RayGeometry::RayObb(good, glm::vec3(kNaN, 0.0f, 0.0f), 100.0f, glm::vec3(0.0f), axes, half).hit);
    CHECK(!RayGeometry::RayObb(good, kPlusX, kNaN, glm::vec3(0.0f), axes, half).hit);
    CHECK_MSG(!RayGeometry::RayObb(good, kPlusX, kInf, glm::vec3(0.0f), axes, half).hit,
              "the registry layer clamps +infinity to a large number; this layer does not take it");
    CHECK(!RayGeometry::RayObb(good, kPlusX, 100.0f, glm::vec3(kInf, 0.0f, 0.0f), axes, half).hit);
    CHECK(!RayGeometry::RayObb(good, kPlusX, 100.0f, glm::vec3(0.0f), axes, glm::vec3(kNaN, 1.0f, 1.0f)).hit);
    CHECK(!RayGeometry::RayObb(good, kPlusX, 100.0f, glm::vec3(0.0f), axes, glm::vec3(-1.0f, 1.0f, 1.0f)).hit);
    glm::mat3 broken = axes;
    broken[1][1] = kNaN;
    CHECK(!RayGeometry::RayObb(good, kPlusX, 100.0f, glm::vec3(0.0f), broken, half).hit);

    CHECK(!RayGeometry::RayCapsule(glm::vec3(kNaN), kPlusX, 100.0f, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.5f).hit);
    CHECK(!RayGeometry::RayCapsule(good, kPlusX, 100.0f, glm::vec3(0.0f), glm::vec3(0.0f, kNaN, 0.0f), 0.5f).hit);
    CHECK(!RayGeometry::RayCapsule(good, kPlusX, 100.0f, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), kNaN).hit);
    CHECK(!RayGeometry::RayCapsule(good, kPlusX, 100.0f, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), -0.5f).hit);
    CHECK(!RayGeometry::RayCapsule(good, kPlusX, kNaN, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.5f).hit);
}

void testRayCapsuleHandNumbers() {
    // Radius 0.5, total height 2: the straight section is 1 long and the cap centres are at y = +-0.5.
    const glm::vec3 a(0.0f, -0.5f, 0.0f);
    const glm::vec3 b(0.0f, 0.5f, 0.0f);

    // Along +x at y = 0.9: it meets the upper cap at dy = 0.4, dx = sqrt(0.25 - 0.16) = 0.3, so from x = -5 the
    // distance is 4.7. The box that holds the capsule would say 4.5.
    RayGeometry::Hit hit = RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.9f, 0.0f), kPlusX, 100.0f, a, b, 0.5f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.7f);
    // The normal is the cap's, from the cap centre to the hit point (-0.3, 0.4, 0) / 0.5.
    CHECK_NEAR(hit.normal.x, -0.6f);
    CHECK_NEAR(hit.normal.y, 0.8f);

    // At y = 0.9, z = 0.4 the cap centre is sqrt(0.4^2 + 0.4^2) = 0.566 from the ray, past the radius: a MISS,
    // where the box (|z| <= 0.5, |y| <= 1) would have been hit at 4.5.
    CHECK_MSG(!RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.9f, 0.4f), kPlusX, 100.0f, a, b, 0.5f).hit,
              "off the shoulder");

    // Through the straight side: y = 0 meets the cylinder at x = -0.5.
    hit = RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 100.0f, a, b, 0.5f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.5f);
    CHECK(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));

    // Down onto the top cap: y = 1 at the axis.
    hit = RayGeometry::RayCapsule(glm::vec3(0.0f, 5.0f, 0.0f), kMinusY, 100.0f, a, b, 0.5f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.0f);
    CHECK(nearVec(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f)));

    // Up from underneath, along the axis: the bottom cap, y = -1.
    hit = RayGeometry::RayCapsule(glm::vec3(0.0f, -5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 100.0f, a, b, 0.5f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.0f);

    // A tilted ray that meets the cylinder part-way along it, at a height between the ends: from (-5, 0.25, 0),
    // direction +x: x = -0.5 + ... the cylinder is at distance 0.5 from the axis, so x = -0.5, t = 4.5.
    hit = RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.25f, 0.0f), kPlusX, 100.0f, a, b, 0.5f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.5f);

    // Past either end of the straight section the cylinder does not count: at y = 0.75 the ray is above the
    // cylinder (which ends at y = 0.5) and meets the cap instead: dy = 0.25, dx = sqrt(0.25 - 0.0625) = 0.433.
    hit = RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.75f, 0.0f), kPlusX, 100.0f, a, b, 0.5f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 5.0f - std::sqrt(0.1875f));

    // Range, inclusive: exactly the distance hits, one ulp less does not.
    hit = RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 100.0f, a, b, 0.5f);
    CHECK(RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, hit.t, a, b, 0.5f).hit);
    CHECK(!RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, std::nextafter(hit.t, 0.0f), a, b, 0.5f).hit);

    // Tangent: a ray at z = 0.5 just touches the cylinder (0 discriminant, still a hit), at z = 0.51 it misses.
    CHECK(RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.0f, 0.4999f), kPlusX, 100.0f, a, b, 0.5f).hit);
    CHECK(!RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.0f, 0.51f), kPlusX, 100.0f, a, b, 0.5f).hit);

    // Pointing away.
    CHECK(!RayGeometry::RayCapsule(glm::vec3(-5.0f, 0.0f, 0.0f), -kPlusX, 100.0f, a, b, 0.5f).hit);
}

void testRayCapsuleIsASphereWhenItsEndsMeet() {
    const glm::vec3 centre(0.0f, 0.0f, -4.0f);
    // A sphere of radius 1 at z = -4: from the origin along -z it is entered at z = -3.
    RayGeometry::Hit hit = RayGeometry::RayCapsule(glm::vec3(0.0f), -kPlusZ, 100.0f, centre, centre, 1.0f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 3.0f);
    CHECK(nearVec(hit.normal, kPlusZ));

    // Grazing: at x = 0.6 the chord is 0.8 long and the entry is at z = -4 + 0.8 = -3.2.
    hit = RayGeometry::RayCapsule(glm::vec3(0.6f, 0.0f, 0.0f), -kPlusZ, 100.0f, centre, centre, 1.0f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 3.2f);

    // Beside it, behind it, and out of range.
    CHECK(!RayGeometry::RayCapsule(glm::vec3(1.1f, 0.0f, 0.0f), -kPlusZ, 100.0f, centre, centre, 1.0f).hit);
    CHECK(!RayGeometry::RayCapsule(glm::vec3(0.0f), kPlusZ, 100.0f, centre, centre, 1.0f).hit);
    CHECK(!RayGeometry::RayCapsule(glm::vec3(0.0f), -kPlusZ, 2.9f, centre, centre, 1.0f).hit);

    // Inside, from any direction: distance 0, normal opposite the ray.
    for (const glm::vec3& direction : {kPlusX, -kPlusZ, glm::normalize(glm::vec3(1.0f, -1.0f, 2.0f))}) {
        hit = RayGeometry::RayCapsule(centre + glm::vec3(0.1f, 0.2f, -0.3f), direction, 100.0f, centre, centre, 1.0f);
        CHECK(hit.hit && hit.startsInside);
        CHECK_NEAR(hit.t, 0.0f);
        CHECK(sameBits(hit.normal, -direction));
    }
}

void testRayCapsuleInsideAndAlongTheAxis() {
    const glm::vec3 a(0.0f, -0.5f, 0.0f);
    const glm::vec3 b(0.0f, 0.5f, 0.0f);

    // Inside the straight section, inside a cap, and on the surface (closed).
    for (const glm::vec3& origin : {glm::vec3(0.1f, 0.0f, 0.1f), glm::vec3(0.0f, 0.9f, 0.0f), glm::vec3(0.5f, 0.0f, 0.0f)}) {
        const RayGeometry::Hit hit = RayGeometry::RayCapsule(origin, kPlusX, 100.0f, a, b, 0.5f);
        CHECK(hit.hit && hit.startsInside);
        CHECK_NEAR(hit.t, 0.0f);
    }

    // Outside, inside the infinite cylinder, beyond the end and looking down the axis: the cap meets it.
    const RayGeometry::Hit hit = RayGeometry::RayCapsule(glm::vec3(0.1f, 5.0f, 0.0f), kMinusY, 100.0f, a, b, 0.5f);
    CHECK(hit.hit);
    // The cap's surface at x = 0.1: y = 0.5 + sqrt(0.25 - 0.01).
    CHECK_NEAR(hit.t, 5.0f - (0.5f + std::sqrt(0.24f)));

    // Parallel to the axis and beside it: nothing.
    CHECK(!RayGeometry::RayCapsule(glm::vec3(0.6f, 5.0f, 0.0f), kMinusY, 100.0f, a, b, 0.5f).hit);

    // A capsule lying on its side (axis along x): the ray comes down onto the cylinder.
    const RayGeometry::Hit side = RayGeometry::RayCapsule(glm::vec3(0.3f, 5.0f, 0.0f), kMinusY, 100.0f,
                                                          glm::vec3(-2.0f, 0.0f, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f), 0.5f);
    CHECK(side.hit);
    CHECK_NEAR(side.t, 4.5f);
    CHECK(nearVec(side.normal, glm::vec3(0.0f, 1.0f, 0.0f)));
}

// The convex piece of a hull, built from the points of a prism, placed by hand.
struct PlacedPiece {
    ConvexHull hull;
    CollisionHull::Instance instance;
};

bool placePrism(PlacedPiece& out, const std::vector<glm::vec2>& ring, float depth, const glm::vec3& origin,
                const glm::mat3& basis) {
    std::vector<glm::vec3> points;
    for (const float z : {depth * 0.5f, -depth * 0.5f}) {
        for (const glm::vec2& p : ring) points.emplace_back(p.x, p.y, z);
    }
    if (!out.hull.Build(points)) return false;
    return CollisionHull::MakeInstance(out.hull, origin, basis, out.instance);
}

void testRayConvexPieceHandNumbers() {
    // The triangle prism (-1,-1) (1,-1) (1,1), depth 2. A ray along +x at y = 0.5 meets the hypotenuse y = x at
    // x = 0.5, so from x = -5 the distance is 5.5; the bounds would say 4.0.
    PlacedPiece triangle;
    CHECK(placePrism(triangle, kTriangle, 2.0f, glm::vec3(0.0f), glm::mat3(1.0f)));
    RayGeometry::Hit hit = RayGeometry::RayConvexPiece(glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, 100.0f, triangle.instance);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 5.5f);
    CHECK_NEAR(hit.normal.x, -std::sqrt(0.5f));
    CHECK_NEAR(hit.normal.y, std::sqrt(0.5f));

    // Down onto the top... the triangle's high point is the corner (1, 1): a ray down at x = 0.5 meets the
    // hypotenuse y = 0.5 from y = 5: distance 4.5.
    hit = RayGeometry::RayConvexPiece(glm::vec3(0.5f, 5.0f, 0.0f), kMinusY, 100.0f, triangle.instance);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.5f);

    // Along z through the end cap: depth 2, so the cap is at z = 1: from z = 5 that is 4, normal +z.
    hit = RayGeometry::RayConvexPiece(glm::vec3(0.5f, 0.0f, 5.0f), -kPlusZ, 100.0f, triangle.instance);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.0f);
    CHECK(nearVec(hit.normal, kPlusZ));

    // From underneath, onto the flat bottom at y = -1: distance 4, normal -y.
    hit = RayGeometry::RayConvexPiece(glm::vec3(0.0f, -5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 100.0f, triangle.instance);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.0f);
    CHECK(nearVec(hit.normal, glm::vec3(0.0f, -1.0f, 0.0f)));

    // At y = -0.9 the triangle starts at x = -0.9 (the hypotenuse again): 4.1 from x = -5.
    hit = RayGeometry::RayConvexPiece(glm::vec3(-5.0f, -0.9f, 0.0f), kPlusX, 100.0f, triangle.instance);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 4.1f);

    // Over the top of it: y = 1.5 misses.
    CHECK(!RayGeometry::RayConvexPiece(glm::vec3(-5.0f, 1.5f, 0.0f), kPlusX, 100.0f, triangle.instance).hit);

    // Range, inclusive: a range of exactly the distance still hits, one ulp less does not.
    hit = RayGeometry::RayConvexPiece(glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, 100.0f, triangle.instance);
    CHECK(RayGeometry::RayConvexPiece(glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, hit.t, triangle.instance).hit);
    CHECK(!RayGeometry::RayConvexPiece(glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, std::nextafter(hit.t, 0.0f), triangle.instance).hit);

    // From inside: distance 0, opposite the ray.
    hit = RayGeometry::RayConvexPiece(glm::vec3(0.4f, -0.2f, 0.1f), kPlusX, 100.0f, triangle.instance);
    CHECK(hit.hit && hit.startsInside);
    CHECK_NEAR(hit.t, 0.0f);
    CHECK(sameBits(hit.normal, -kPlusX));
}

void testRayConvexPieceCarriesScaleAndTranslation() {
    // Scaled (2, 1, 1): the hypotenuse becomes y = x / 2, so the ray at y = 0.5 meets it at x = 1 and the
    // distance from x = -5 is 6 - a WORLD distance, though the ray was carried into the hull's own space.
    PlacedPiece squashed;
    CHECK(placePrism(squashed, kTriangle, 2.0f, glm::vec3(0.0f), glm::mat3(glm::vec3(2.0f, 0.0f, 0.0f),
                                                                           glm::vec3(0.0f, 1.0f, 0.0f),
                                                                           glm::vec3(0.0f, 0.0f, 1.0f))));
    RayGeometry::Hit hit = RayGeometry::RayConvexPiece(glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, 100.0f, squashed.instance);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 6.0f);
    // The face normal through the inverse transpose, renormalised: (-0.5, 1, 0) / |..|.
    const float length = std::sqrt(0.25f + 1.0f);
    CHECK_NEAR(hit.normal.x, -0.5f / length);
    CHECK_NEAR(hit.normal.y, 1.0f / length);
    CHECK_NEAR(glm::length(hit.normal), 1.0f);

    // Moved by (10, 0, 0) and turned a quarter about z: the prism's x axis points along world y. A ray along +y
    // at x = 10 - 0.5... the local point (x, y) maps to (10 - y, x): the hypotenuse y = x becomes the world line
    // x_w = 10 - y_l = 10 - x_l = 10 - y_w. A ray up from (9.5, -5, 0) meets y_w = 0.5 at distance 5.5.
    PlacedPiece turned;
    CHECK(placePrism(turned, kTriangle, 2.0f, glm::vec3(10.0f, 0.0f, 0.0f), aboutZ(glm::half_pi<float>())));
    hit = RayGeometry::RayConvexPiece(glm::vec3(9.5f, -5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 100.0f, turned.instance);
    CHECK(hit.hit);
    CHECK_NEAR(hit.t, 5.5f);
}

void testRayConvexPieceRefusesWhatItCannotUse() {
    PlacedPiece triangle;
    CHECK(placePrism(triangle, kTriangle, 2.0f, glm::vec3(0.0f), glm::mat3(1.0f)));
    const glm::vec3 origin(-5.0f, 0.5f, 0.0f);
    CHECK(RayGeometry::RayConvexPiece(origin, kPlusX, 100.0f, triangle.instance).hit);

    CHECK(!RayGeometry::RayConvexPiece(glm::vec3(kNaN, 0.5f, 0.0f), kPlusX, 100.0f, triangle.instance).hit);
    CHECK(!RayGeometry::RayConvexPiece(origin, glm::vec3(0.0f, kNaN, 0.0f), 100.0f, triangle.instance).hit);
    CHECK(!RayGeometry::RayConvexPiece(origin, kPlusX, kNaN, triangle.instance).hit);
    CHECK(!RayGeometry::RayConvexPiece(origin, kPlusX, -1.0f, triangle.instance).hit);

    CollisionHull::Instance unset;   // no hull
    CHECK(!RayGeometry::RayConvexPiece(origin, kPlusX, 100.0f, unset).hit);

    CollisionHull::Instance broken = triangle.instance;
    broken.origin.x = kNaN;
    CHECK(!RayGeometry::RayConvexPiece(origin, kPlusX, 100.0f, broken).hit);
    broken = triangle.instance;
    broken.basis[0][0] = kInf;
    CHECK(!RayGeometry::RayConvexPiece(origin, kPlusX, 100.0f, broken).hit);

    // A placement whose inverse is nothing (its normal basis zero) carries every ray into a zero vector: no direction, so no hit - and not
    // the "inside" a ray with nowhere to go would otherwise read as.
    broken = triangle.instance;
    broken.normalBasis = glm::mat3(0.0f);
    CHECK(!RayGeometry::RayConvexPiece(origin, kPlusX, 100.0f, broken).hit);
    CHECK(!RayGeometry::RayConvexPiece(glm::vec3(0.0f), kPlusX, 100.0f, broken).hit);
}

void testEveryShapeReportsAnInsideOriginTheSameWay() {
    // The one convention the old tests did not share: a sphere gave the far root, a box distance 0 with +X.
    const glm::vec3 origin(0.05f, -0.1f, 0.02f);
    const glm::vec3 direction = glm::normalize(glm::vec3(0.3f, 0.9f, -0.2f));

    PlacedPiece triangle;
    CHECK(placePrism(triangle, kChamfered, 2.0f, glm::vec3(0.0f), glm::mat3(1.0f)));
    const RayGeometry::Hit hits[] = {
        RayGeometry::RayObb(origin, direction, 50.0f, glm::vec3(0.0f), glm::mat3(1.0f), glm::vec3(1.0f)),
        RayGeometry::RayCapsule(origin, direction, 50.0f, glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.8f),
        RayGeometry::RayCapsule(origin, direction, 50.0f, glm::vec3(0.0f), glm::vec3(0.0f), 0.8f),
        RayGeometry::RayConvexPiece(origin, direction, 50.0f, triangle.instance),
    };
    for (const RayGeometry::Hit& hit : hits) {
        CHECK(hit.hit);
        CHECK(hit.startsInside);
        CHECK(bitsOf(hit.t) == bitsOf(0.0f));
        CHECK(sameBits(hit.normal, -direction));
    }
}


// ================================================================================================
// 2. The registry: Raycast, RaycastAll and the old answers
// ================================================================================================

// A box turned 45 degrees about z is a diamond. The numbers are RayObb's, through the registry: the
// placement (the entity's transform, the collider's size) is what is new here.
void testARotatedBoxIsHitAsTheBoxNotItsBounds() {
    entt::registry registry;
    const entt::entity diamond = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(0.0f, 0.0f, glm::quarter_pi<float>()));
    const float diag = std::sqrt(0.5f);

    const glm::vec3 origin(-5.0f, 0.5f, 0.0f);
    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, origin, kPlusX, 100.0f);
    CHECK(hit.hit);
    CHECK(hit.entity == diamond);
    CHECK_NEAR(hit.distance, 5.0f - (diag - 0.5f));   // 4.7929
    CHECK_NEAR(hit.normal.x, -diag);
    CHECK_NEAR(hit.normal.y, diag);
    CHECK_MSG(nearVec(hit.point, origin + kPlusX * hit.distance, 1e-5f), "the point is where the distance says");
    CHECK(!hit.startsInside);
    CHECK(!hit.isTrigger);

    // What today's code answers, and what the switch gives back: the AABB's entry, 4.2929.
    const PhysicsSystem::RayHit approximate = PhysicsSystem::Raycast(registry, origin, kPlusX, 100.0f, old());
    CHECK(approximate.hit);
    CHECK_NEAR(approximate.distance, 5.0f - diag);

    // The line y = x + 0.9 beside the diamond's upper-left edge: a miss now, a hit at the AABB's corner before.
    const glm::vec3 slant = glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f));
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(-3.0f, -2.1f, 0.0f), slant, 100.0f).hit);
    CHECK(PhysicsSystem::Raycast(registry, glm::vec3(-3.0f, -2.1f, 0.0f), slant, 100.0f, old()).hit);

    // Scale and a parent are part of the shape: a 2 x 1 x 1 box scaled by (1, 3, 1) and turned a quarter about z
    // is 3 wide and 2 tall, so a ray along +x at y = 0 meets it at x = -1.5.
    entt::registry scaled;
    makeBox(scaled, glm::vec3(0.0f), glm::vec3(2.0f, 1.0f, 1.0f), glm::vec3(0.0f, 0.0f, glm::half_pi<float>()), glm::vec3(1.0f, 3.0f, 1.0f));
    const PhysicsSystem::RayHit wide = PhysicsSystem::Raycast(scaled, glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 100.0f);
    CHECK(wide.hit);
    CHECK_NEAR(wide.distance, 3.5f);
}

void testACapsuleIsHitAsACapsuleNotItsBox() {
    entt::registry registry;
    const entt::entity capsule = makeCapsule(registry, glm::vec3(0.0f), 0.5f, 2.0f);

    // At y = 0.9 the ray meets the upper cap at dx = 0.3: 4.7, where the box that holds the capsule says 4.5.
    PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.9f, 0.0f), kPlusX, 100.0f);
    CHECK(hit.hit && hit.entity == capsule);
    CHECK_NEAR(hit.distance, 4.7f);
    hit = PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.9f, 0.0f), kPlusX, 100.0f, old());
    CHECK(hit.hit);
    CHECK_NEAR(hit.distance, 4.5f);

    // At y = 0.9, z = 0.4 the exact test misses (the cap centre is 0.566 from the ray) and the box hits at 4.5:
    // the failing-first shoulder case.
    CHECK_MSG(!PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.9f, 0.4f), kPlusX, 100.0f).hit, "past the shoulder");
    hit = PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.9f, 0.4f), kPlusX, 100.0f, old());
    CHECK(hit.hit);
    CHECK_NEAR(hit.distance, 4.5f);

    // Placed with a rotation: lying along x (a quarter about z), the cap is at the end: from y = 0, along -x from the
    // far side, the tip is at x = 1 so the distance from x = 5 is 4.
    entt::registry lying;
    makeCapsule(lying, glm::vec3(0.0f), 0.5f, 2.0f, glm::vec3(0.0f, 0.0f, glm::half_pi<float>()));
    hit = PhysicsSystem::Raycast(lying, glm::vec3(5.0f, 0.0f, 0.0f), -kPlusX, 100.0f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.distance, 4.0f);

    // A capsule shorter than twice its radius is a sphere: radius 0.5, height 0.6.
    entt::registry stubby;
    makeCapsule(stubby, glm::vec3(0.0f), 0.5f, 0.6f);
    hit = PhysicsSystem::Raycast(stubby, glm::vec3(0.0f, 5.0f, 0.0f), kMinusY, 100.0f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.distance, 4.5f);
}

void testAHullIsHitAsItsFacesNotItsBounds() {
    const std::string triangle = writePrism("triangle", kTriangle, 2.0f);
    const std::string chamfered = writePrism("chamfered", kChamfered, 2.0f);

    {
        entt::registry registry;
        const entt::entity prism = makeHull(registry, triangle, glm::vec3(0.0f));
        // The hypotenuse y = x at y = 0.5: x = 0.5, so 5.5 from x = -5 where the bounds say 4.0.
        PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, 100.0f);
        CHECK(hit.hit && hit.entity == prism);
        CHECK_NEAR(hit.distance, 5.5f);
        hit = PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, 100.0f, old());
        CHECK(hit.hit);
        CHECK_NEAR(hit.distance, 4.0f);
    }
    {
        // Scale (2, 1, 1): the hypotenuse is y = x / 2, so the same ray enters at x = 1, 6 from x = -5.
        entt::registry registry;
        makeHull(registry, triangle, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(2.0f, 1.0f, 1.0f));
        const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, 100.0f);
        CHECK(hit.hit);
        CHECK_NEAR(hit.distance, 6.0f);
    }
    {
        // The chamfered box: a ray along y = x + 1.7 passes through the cut corner (it is above the chamfer's line
        // y = x + 1.5) and misses the prism, where the bounds are entered at x = -1.
        entt::registry registry;
        makeHull(registry, chamfered, glm::vec3(0.0f));
        const glm::vec3 slant = glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f));
        const glm::vec3 origin(-3.0f, -1.3f, 0.0f);
        CHECK_MSG(!PhysicsSystem::Raycast(registry, origin, slant, 100.0f).hit, "through the cut corner");
        const PhysicsSystem::RayHit boxed = PhysicsSystem::Raycast(registry, origin, slant, 100.0f, old());
        CHECK(boxed.hit);
        CHECK_NEAR(boxed.distance, 2.0f * std::sqrt(2.0f));

        // Down at x = -0.9 the chamfer is at y = 0.6, so 2.4 from y = 3; the bounds say the top, y = 1: 2.0.
        const PhysicsSystem::RayHit down = PhysicsSystem::Raycast(registry, glm::vec3(-0.9f, 3.0f, 0.0f), kMinusY, 100.0f);
        CHECK(down.hit);
        CHECK_NEAR(down.distance, 2.4f);
    }
    {
        // Moved and turned: the prism a quarter about z at (10, 0, 0): its hypotenuse is x = 10 - y; a ray up from
        // (9.5, -5, 0) meets y = 0.5 after 5.5.
        entt::registry registry;
        makeHull(registry, triangle, glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, glm::half_pi<float>()));
        const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(9.5f, -5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 100.0f);
        CHECK(hit.hit);
        CHECK_NEAR(hit.distance, 5.5f);
    }
}

void testATwoPieceHullAnswersOnceForTheEntity() {
    const std::string path = writePrism("ell", kL, 1.0f);

    // The premise: the decomposition cuts the L in at least two.
    ConvexDecomposition decomposition;
    {
        std::vector<glm::vec3> positions;
        std::vector<uint32_t> indices;
        // The same mesh the OBJ holds, built by hand: 12 vertices, ring x depth.
        for (const float z : {0.5f, -0.5f}) for (const glm::vec2& p : kL) positions.emplace_back(p.x, p.y, z);
        const uint32_t n = static_cast<uint32_t>(kL.size());
        const auto tri = [&](uint32_t a, uint32_t b, uint32_t c) { indices.insert(indices.end(), {a, b, c}); };
        for (uint32_t i = 1; i + 1 < n; ++i) tri(0, i, i + 1);
        for (uint32_t i = 1; i + 1 < n; ++i) tri(n, n + i + 1, n + i);
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t j = (i + 1) % n;
            tri(i, n + j, j);
            tri(i, n + i, n + j);
        }
        CHECK(decomposition.Build(positions, indices));
    }
    CHECK_MSG(decomposition.pieces().size() >= 2, "the L is concave and is cut");

    entt::registry registry;
    const entt::entity ell = makeHull(registry, path, glm::vec3(11.0f, 0.0f, 0.0f));

    // Along +x at y = 0.5 the ray passes through the whole of the lower arm, which both pieces share between
    // them: ONE hit for the entity, at the nearest entry (the arm's end at x = 11).
    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(registry, glm::vec3(0.0f, 0.5f, 0.0f), kPlusX, 100.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK(hits[0].entity == ell);
        CHECK_NEAR(hits[0].distance, 11.0f);
    }

    // And down through the vertical arm and through the lower arm's end: the first thing met is the vertical arm's
    // top (y = 2 at x = 11.5), then nothing else of this entity is reported.
    hits.clear();
    PhysicsSystem::RaycastAll(registry, glm::vec3(11.5f, 6.0f, 0.0f), kMinusY, 100.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) CHECK_NEAR(hits[0].distance, 4.0f);

    // The notch of the L (x in 1..2, y in 1..2 locally) is empty: from above at x = 12.5 the arm top is y = 1.
    const PhysicsSystem::RayHit notch = PhysicsSystem::Raycast(registry, glm::vec3(12.5f, 6.0f, 0.0f), kMinusY, 100.0f);
    CHECK(notch.hit);
    CHECK_NEAR(notch.distance, 5.0f);
}

void testAnOriginInsideASolidReportsDistanceZeroForEveryKind() {
    const std::string chamfered = writePrism("chamfered", kChamfered, 2.0f);
    const glm::vec3 direction = glm::normalize(glm::vec3(0.3f, -0.2f, -0.9f));
    const glm::vec3 inside(0.1f, 0.05f, -0.1f);

    // Box, capsule, sphere, hull, one at a time at the origin, the ray begins in each.
    const auto check = [&](entt::registry& registry, entt::entity solid, const char* what) {
        const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, inside, direction, 100.0f);
        CHECK_MSG(hit.hit && hit.entity == solid, what);
        CHECK_MSG(hit.startsInside, what);
        CHECK_MSG(bitsOf(hit.distance) == bitsOf(0.0f), what);
        CHECK_MSG(sameBits(hit.normal, -direction), what);
        CHECK_MSG(sameBits(hit.point, inside), what);
    };
    {
        entt::registry registry;
        const entt::entity box = makeBox(registry, glm::vec3(0.0f), glm::vec3(2.0f));
        check(registry, box, "a box");
        // Today it is distance 0 with a +x normal, whatever the direction.
        const PhysicsSystem::RayHit approximate = PhysicsSystem::Raycast(registry, inside, direction, 100.0f, old());
        CHECK(approximate.hit);
        CHECK_NEAR(approximate.normal.x, 1.0f);
    }
    {
        entt::registry registry;
        check(registry, makeCapsule(registry, glm::vec3(0.0f), 0.5f, 2.0f), "a capsule");
    }
    {
        entt::registry registry;
        const entt::entity sphere = makeSphere(registry, glm::vec3(0.0f), 1.0f);
        check(registry, sphere, "a sphere");
        // Today a sphere answers the FAR surface: the root at +1 along a ray from its centre.
        const PhysicsSystem::RayHit approximate = PhysicsSystem::Raycast(registry, glm::vec3(0.0f), kPlusX, 100.0f, old());
        CHECK(approximate.hit);
        CHECK_NEAR(approximate.distance, 1.0f);
        const PhysicsSystem::RayHit exact = PhysicsSystem::Raycast(registry, glm::vec3(0.0f), kPlusX, 100.0f);
        CHECK(exact.hit && exact.startsInside);
        CHECK_NEAR(exact.distance, 0.0f);
    }
    {
        entt::registry registry;
        check(registry, makeHull(registry, chamfered, glm::vec3(0.0f)), "a hull");
    }

    // hitFromInside = false skips the enclosing solid and finds the next one.
    entt::registry registry;
    const entt::entity room = makeBox(registry, glm::vec3(0.0f), glm::vec3(20.0f));
    const entt::entity wall = makeBox(registry, glm::vec3(0.0f, 0.0f, -4.0f), glm::vec3(4.0f, 4.0f, 1.0f));
    QueryFilter outside;
    outside.hitFromInside = false;
    const glm::vec3 down = glm::vec3(0.0f, 0.0f, -1.0f);
    PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(0.0f), down, 100.0f, outside);
    CHECK(hit.hit && hit.entity == wall);
    CHECK_NEAR(hit.distance, 3.5f);
    hit = PhysicsSystem::Raycast(registry, glm::vec3(0.0f), down, 100.0f);
    CHECK_MSG(hit.hit && hit.entity != wall && hit.startsInside, "by default the first solid met is the one it begins in");
    (void)room;

    // IsGrounded forces the default: a foot 4 mm into the floor is still standing on it, with the switch off too.
    entt::registry floor;
    makeBox(floor, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(10.0f, 1.0f, 10.0f));   // top surface at y = 0
    CHECK(PhysicsSystem::IsGrounded(floor, glm::vec3(0.0f, -0.004f, 0.0f), 0.05f));
    CHECK(PhysicsSystem::IsGrounded(floor, glm::vec3(0.0f, -0.004f, 0.0f), 0.05f, outside));
    CHECK(!PhysicsSystem::IsGrounded(floor, glm::vec3(0.0f, 0.2f, 0.0f), 0.05f, outside));

    // Terrain has no inside: whatever the cell march finds, it is never reported as one a ray began in.
    entt::registry terrain;
    const entt::entity ground = terrain.create();
    terrain.emplace<TransformComponent>(ground);
    terrain.emplace<HeightfieldColliderComponent>(ground);
    const PhysicsSystem::RayHit from = PhysicsSystem::Raycast(terrain, glm::vec3(0.0f, 50.0f, 0.0f), kMinusY, 100.0f);
    CHECK(from.hit);
    CHECK(!from.startsInside);
    // An unbounded ray over terrain: the march ends at the grid, not at the range.
    const PhysicsSystem::RayHit unbounded = PhysicsSystem::Raycast(terrain, glm::vec3(0.0f, 50.0f, 0.0f), kMinusY, kInf);
    CHECK(unbounded.hit);
    CHECK(bitsOf(unbounded.distance) == bitsOf(from.distance));
}

void testAnExactTieGoesToTheEarlierColliderInGatherOrder() {
    entt::registry registry;
    // Two boxes sharing the face x = 0, the same size and height.
    const entt::entity left = makeBox(registry, glm::vec3(-0.5f, 0.0f, 0.0f));
    const entt::entity right = makeBox(registry, glm::vec3(0.5f, 0.0f, 0.0f));

    // Which was gathered first is read off the overlap query, which lists in gather order: a point on the shared
    // face is in both.
    std::vector<entt::entity> order;
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f), order, QueryFilter{});
    CHECK_EQ(order.size(), size_t{2});
    if (order.size() != 2) return;
    const entt::entity earlier = order[0];
    const entt::entity later = order[1];
    CHECK((earlier == left && later == right) || (earlier == right && later == left));

    // A ray down the shared face plane (x = 0) reaches both front faces at exactly 4.5.
    const glm::vec3 origin(0.0f, 0.0f, -5.0f);
    const PhysicsSystem::RayHit exact = PhysicsSystem::Raycast(registry, origin, kPlusZ, 100.0f);
    CHECK(exact.hit);
    CHECK_NEAR(exact.distance, 4.5f);
    CHECK_MSG(exact.entity == earlier, "an exact tie goes to the collider gathered first");

    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(registry, origin, kPlusZ, 100.0f, QueryFilter{}, all);
    CHECK_EQ(all.size(), size_t{2});
    if (all.size() == 2) {
        CHECK(all[0].entity == earlier);
        CHECK(all[1].entity == later);
        CHECK(bitsOf(all[0].distance) == bitsOf(all[1].distance));
    }

    // Today the later collider wins.
    CHECK_MSG(PhysicsSystem::Raycast(registry, origin, kPlusZ, 100.0f, old()).entity == later, "the old rule");

    // Range is inclusive at the face: a box whose front face is exactly at maxDistance is hit.
    entt::registry ranged;
    const entt::entity target = makeBox(ranged, glm::vec3(0.0f, 0.0f, 5.0f));
    PhysicsSystem::RayHit atRange = PhysicsSystem::Raycast(ranged, glm::vec3(0.0f), kPlusZ, 4.5f);
    CHECK(atRange.hit && atRange.entity == target);
    CHECK(!PhysicsSystem::Raycast(ranged, glm::vec3(0.0f), kPlusZ, 4.4999f).hit);
    all.clear();
    PhysicsSystem::RaycastAll(ranged, glm::vec3(0.0f), kPlusZ, 4.5f, QueryFilter{}, all);
    CHECK_EQ(all.size(), size_t{1});
}

// A line of things along +x at y = 0.5, in a registry whose gather order is not the order along the ray, and one
// of them a trigger, one of them on another layer, one of them an L.
struct Line {
    entt::registry registry;
    entt::entity a{entt::null}, b{entt::null}, c{entt::null}, trigger{entt::null}, ell{entt::null};
};

void buildLine(Line& line) {
    const std::string path = writePrism("ell", kL, 1.0f);
    const glm::vec3 size(1.0f);
    // Created in a scrambled order so that distance order and creation order differ.
    line.c = makeBox(line.registry, glm::vec3(9.0f, 0.5f, 0.0f), size);                 // enters at 8.5
    line.a = makeBox(line.registry, glm::vec3(3.0f, 0.5f, 0.0f), size);                 // 2.5
    line.ell = makeHull(line.registry, path, glm::vec3(11.0f, 0.0f, 0.0f));             // 11.0
    line.b = makeBox(line.registry, glm::vec3(6.0f, 0.5f, 0.0f), size);                 // 5.5
    line.trigger = makeBox(line.registry, glm::vec3(4.5f, 0.5f, 0.0f), glm::vec3(0.4f));   // 4.3
    line.registry.get<BoxColliderComponent>(line.trigger).isTrigger = true;
}

void testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest() {
    Line line;
    buildLine(line);
    const glm::vec3 origin(0.0f, 0.5f, 0.0f);

    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, QueryFilter{}, hits);
    const entt::entity solidOrder[] = {line.a, line.b, line.c, line.ell};
    CHECK_EQ(hits.size(), size_t{4});
    for (size_t i = 0; i < hits.size() && i < 4; ++i) CHECK(hits[i].entity == solidOrder[i]);
    const float distances[] = {2.5f, 5.5f, 8.5f, 11.0f};
    for (size_t i = 0; i < hits.size() && i < 4; ++i) {
        CHECK_NEAR(hits[i].distance, distances[i]);
        CHECK(hits[i].hit);
        CHECK(!hits[i].isTrigger);
        CHECK(!hits[i].startsInside);
        CHECK_MSG(nearVec(hits[i].point, origin + kPlusX * hits[i].distance, 1e-5f), "point");
    }

    // Triggers only on request, and flagged.
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, withTriggers(), hits);
    CHECK_EQ(hits.size(), size_t{5});
    if (hits.size() == 5) {
        CHECK(hits[1].entity == line.trigger);
        CHECK(hits[1].isTrigger);
        CHECK_NEAR(hits[1].distance, 4.3f);
        CHECK(!hits[0].isTrigger && !hits[2].isTrigger);
    }

    // Truncation keeps the NEAREST n, in order.
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, QueryFilter{}, hits, 2);
    CHECK_EQ(hits.size(), size_t{2});
    if (hits.size() == 2) CHECK(hits[0].entity == line.a && hits[1].entity == line.b);
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, withTriggers(), hits, 3);
    CHECK_EQ(hits.size(), size_t{3});
    if (hits.size() == 3) CHECK(hits[0].entity == line.a && hits[1].entity == line.trigger && hits[2].entity == line.b);

    // Appends: what the caller already holds is kept, in front.
    hits.assign(1, PhysicsSystem::RayHit{});
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, QueryFilter{}, hits, 1);
    CHECK_EQ(hits.size(), size_t{2});

    // Range: only what is within it.
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 6.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{2});

    // ignore, layerMask.
    QueryFilter filter;
    filter.ignore = line.b;
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, filter, hits);
    CHECK_EQ(hits.size(), size_t{3});
    if (hits.size() == 3) CHECK(hits[0].entity == line.a && hits[1].entity == line.c && hits[2].entity == line.ell);

    line.registry.get<BoxColliderComponent>(line.c).layer = 2u;
    filter = QueryFilter{};
    filter.layerMask = 1u;
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, filter, hits);
    CHECK_EQ(hits.size(), size_t{3});
    for (const auto& h : hits) CHECK(h.entity != line.c);
    filter.layerMask = 2u;
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, filter, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (!hits.empty()) CHECK(hits[0].entity == line.c);
    line.registry.get<BoxColliderComponent>(line.c).layer = 1u;

    // A direction that is not unit length, and the degenerate ones.
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX * 7.3f, 100.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{4});
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, glm::vec3(0.0f), 100.0f, QueryFilter{}, hits);
    CHECK(hits.empty());
    // A direction too short to mean anything (under 1e-8 long) is refused as a zero one always was, though it would normalise to a fine ray.
    PhysicsSystem::RaycastAll(line.registry, origin, glm::vec3(1e-9f, 0.0f, 0.0f), 100.0f, QueryFilter{}, hits);
    CHECK(hits.empty());
    CHECK(!PhysicsSystem::Raycast(line.registry, origin, glm::vec3(1e-9f, 0.0f, 0.0f), 100.0f).hit);
    CHECK(PhysicsSystem::Raycast(line.registry, origin, glm::vec3(1e-7f, 0.0f, 0.0f), 100.0f).hit);
    PhysicsSystem::RaycastAll(line.registry, origin, glm::vec3(kNaN, 0.0f, 0.0f), 100.0f, QueryFilter{}, hits);
    CHECK(hits.empty());
    PhysicsSystem::RaycastAll(line.registry, glm::vec3(kNaN, 0.5f, 0.0f), kPlusX, 100.0f, QueryFilter{}, hits);
    CHECK(hits.empty());
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, kNaN, QueryFilter{}, hits);
    CHECK(hits.empty());
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 0.0f, QueryFilter{}, hits);
    CHECK(hits.empty());
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, -1.0f, QueryFilter{}, hits);
    CHECK(hits.empty());
    // +infinity is an unbounded ray.
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, kInf, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{4});
    CHECK(PhysicsSystem::Raycast(line.registry, origin, kPlusX, kInf).hit);
    CHECK(!PhysicsSystem::Raycast(line.registry, origin, kPlusX, kNaN).hit);
    CHECK(!PhysicsSystem::Raycast(line.registry, glm::vec3(kInf, 0.5f, 0.0f), kPlusX, 100.0f).hit);

    // Beginning inside the first box: reported first at distance 0, flagged; and dropped by hitFromInside = false.
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, glm::vec3(3.0f, 0.5f, 0.0f), kPlusX, 100.0f, QueryFilter{}, hits);
    CHECK(hits.size() >= 1);
    if (!hits.empty()) {
        CHECK(hits[0].entity == line.a);
        CHECK(hits[0].startsInside);
        CHECK_NEAR(hits[0].distance, 0.0f);
    }
    filter = QueryFilter{};
    filter.hitFromInside = false;
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, glm::vec3(3.0f, 0.5f, 0.0f), kPlusX, 100.0f, filter, hits);
    CHECK_EQ(hits.size(), size_t{3});
    if (!hits.empty()) CHECK(hits[0].entity == line.b);

    // With the old shapes: the same one-per-entity, ordered result.
    hits.clear();
    PhysicsSystem::RaycastAll(line.registry, origin, kPlusX, 100.0f, old(), hits);
    CHECK_EQ(hits.size(), size_t{4});
    for (size_t i = 1; i < hits.size(); ++i) CHECK(hits[i - 1].distance <= hits[i].distance);
}

// The two-sided mask rule the solver applies, through ForMover.
void testForMoverAppliesTheSolversTwoSidedRule() {
    entt::registry registry;
    // The mover sits on layer 2 and collides with layers 4 and 8.
    const entt::entity mover = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
    {
        auto& collider = registry.get<BoxColliderComponent>(mover);
        collider.layer = 2u;
        collider.collidesWith = 4u | 8u;
    }
    const auto target = [&](float x, uint32_t layer, uint32_t collidesWith) {
        const entt::entity e = makeBox(registry, glm::vec3(x, 0.0f, 0.0f), glm::vec3(1.0f));
        auto& collider = registry.get<BoxColliderComponent>(e);
        collider.layer = layer;
        collider.collidesWith = collidesWith;
        return e;
    };
    const entt::entity seen = target(3.0f, 4u, kQueryAllLayers);        // the mover collides with it and it with the mover
    const entt::entity oneWay = target(6.0f, 4u, 1u);                   // the mover collides with it, but it does not collide back
    const entt::entity otherLayer = target(9.0f, 16u, kQueryAllLayers); // not in the mover's mask
    const entt::entity alsoSeen = target(12.0f, 8u, 2u);                // both agree

    const QueryFilter filter = QueryFilter::ForMover(registry, mover);
    CHECK_EQ(filter.layerMask, uint32_t{4u | 8u});
    CHECK_EQ(filter.moverLayer, uint32_t{2u});
    CHECK(filter.ignore == mover);

    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(registry, glm::vec3(1.0f, 0.0f, 0.0f), kPlusX, 100.0f, filter, hits);
    CHECK_EQ(hits.size(), size_t{2});
    if (hits.size() == 2) CHECK(hits[0].entity == seen && hits[1].entity == alsoSeen);
    (void)oneWay; (void)otherLayer;

    // The same rule on a single ray and on the overlaps.
    CHECK(PhysicsSystem::Raycast(registry, glm::vec3(1.0f, 0.0f, 0.0f), kPlusX, 100.0f, filter).entity == seen);
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(7.0f, 0.0f, 0.0f), glm::mat3(1.0f), glm::vec3(8.0f, 1.0f, 1.0f)),
                                found, filter);
    CHECK_EQ(found.size(), size_t{2});

    // A mover with no collider sees every layer and only ignores itself.
    entt::registry bare;
    const entt::entity ghost = bare.create();
    bare.emplace<TransformComponent>(ghost);
    const QueryFilter any = QueryFilter::ForMover(bare, ghost);
    CHECK_EQ(any.layerMask, kQueryAllLayers);
    CHECK_EQ(any.moverLayer, uint32_t{0});
    CHECK(any.ignore == ghost);
}


// ================================================================================================
// 3. The registry: overlaps, points, one gather per entity, NaN, the old answers
// ================================================================================================

bool contains(const std::vector<entt::entity>& list, entt::entity entity) {
    return std::find(list.begin(), list.end(), entity) != list.end();
}

std::vector<entt::entity> sphereOverlaps(entt::registry& registry, const glm::vec3& centre, float radius,
                                         const QueryFilter& filter = withTriggers()) {
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapSphere(registry, centre, radius, found, filter);
    return found;
}

void testOverlapSphereIsExactAgainstARotatedBoxACapsuleAndAPrism() {
    const std::string triangle = writePrism("triangle", kTriangle, 2.0f);

    entt::registry registry;
    const entt::entity diamond = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(0.0f, 0.0f, glm::quarter_pi<float>()));
    const entt::entity capsule = makeCapsule(registry, glm::vec3(20.0f, 0.0f, 0.0f), 0.5f, 2.0f);
    const entt::entity prism = makeHull(registry, triangle, glm::vec3(40.0f, 0.0f, 0.0f));

    // In the corner of the diamond's bounding box, 0.35 from its edge: no longer reported (0.1 reach).
    CHECK_MSG(sphereOverlaps(registry, glm::vec3(0.6f, 0.6f, 0.0f), 0.1f).empty(), "the corner of the diamond's bounds");
    CHECK_MSG(contains(sphereOverlaps(registry, glm::vec3(0.6f, 0.6f, 0.0f), 0.1f, old()), diamond), "and today's answer");
    // One that really touches the edge is: the point (0.35, 0.35) is 0.0 from... |x|+|y| = 0.7 < 0.7071, inside.
    CHECK(contains(sphereOverlaps(registry, glm::vec3(0.35f, 0.35f, 0.0f), 0.1f), diamond));
    CHECK(contains(sphereOverlaps(registry, glm::vec3(0.5f, 0.5f, 0.0f), 0.3f), diamond));   // 0.2 from the edge, reach 0.3

    // The capsule: a probe in the corner of the box that holds it (0.28 from the cap), and one on the shoulder.
    CHECK(sphereOverlaps(registry, glm::vec3(20.45f, 0.95f, 0.45f), 0.1f).empty());
    CHECK(contains(sphereOverlaps(registry, glm::vec3(20.45f, 0.95f, 0.45f), 0.1f, old()), capsule));
    CHECK(contains(sphereOverlaps(registry, glm::vec3(20.0f, 1.05f, 0.0f), 0.1f), capsule));   // reaches 0.05 into the cap (its top is y = 1)
    CHECK(sphereOverlaps(registry, glm::vec3(20.0f, 1.15f, 0.0f), 0.1f).empty());                // stops 0.05 short of it

    // The prism's cut corner: the point (-0.5, 0.5) is 0.707 from the hypotenuse.
    CHECK(sphereOverlaps(registry, glm::vec3(39.5f, 0.5f, 0.0f), 0.1f).empty());
    CHECK(contains(sphereOverlaps(registry, glm::vec3(39.5f, 0.5f, 0.0f), 0.1f, old()), prism));
    CHECK(contains(sphereOverlaps(registry, glm::vec3(40.5f, 0.0f, 0.0f), 0.1f), prism));          // inside
    CHECK(contains(sphereOverlaps(registry, glm::vec3(40.0f, 0.25f, 0.0f), 0.3f), prism));          // 0.177 from the hypotenuse, reach 0.3
    CHECK(sphereOverlaps(registry, glm::vec3(40.0f, 0.75f, 0.0f), 0.3f).empty());                   // 0.53 from it
}

void testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases() {
    const std::string triangle = writePrism("triangle", kTriangle, 2.0f);

    entt::registry registry;
    const entt::entity box = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
    const entt::entity capsule = makeCapsule(registry, glm::vec3(10.0f, 0.0f, 0.0f), 0.5f, 2.0f);
    const entt::entity prism = makeHull(registry, triangle, glm::vec3(20.0f, 0.0f, 0.0f));

    // A box probe 0.1 into the unit box from the +x side: overlap, depth 0.1, pushed out along +x.
    std::vector<PhysicsSystem::OverlapHit> hits;
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeBox(glm::vec3(0.9f, 0.0f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f)),
                                    hits, QueryFilter{});
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK(hits[0].entity == box);
        CHECK_NEAR(hits[0].depth, 0.1f);
        CHECK(nearVec(hits[0].normal, glm::vec3(1.0f, 0.0f, 0.0f), 1e-4f));
        CHECK(!hits[0].isTrigger);
    }
    // 0.1 clear of it: nothing.
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(1.1f, 0.0f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f)),
                                found, QueryFilter{});
    CHECK(found.empty());

    // A capsule probe standing on the box: radius 0.3, total height 1.4, so the lower cap's centre is 0.4 below
    // its middle. Centred at y = 1.15 the cap centre is at 0.75, 0.25 above the top face: overlap by 0.05, up.
    hits.clear();
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeCapsule(glm::vec3(0.0f, 1.15f, 0.0f), glm::mat3(1.0f), 0.3f, 1.4f),
                                    hits, QueryFilter{});
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK_NEAR(hits[0].depth, 0.05f);
        CHECK(nearVec(hits[0].normal, glm::vec3(0.0f, 1.0f, 0.0f), 1e-4f));
    }
    // Lying along x (a quarter about z), pointing at the capsule collider's axis at x = 10: the probe's segment ends
    // 0.4 from its centre, so a centre at 8.9 leaves 0.7 between the two axes against radii that add to 0.8 (0.1 in),
    // and one at 8.7 leaves 0.9 (0.1 clear).
    found.clear();
    const glm::mat3 lying = aboutZ(glm::half_pi<float>());
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeCapsule(glm::vec3(8.9f, 0.0f, 0.0f), lying, 0.3f, 1.4f), found, QueryFilter{});
    CHECK_MSG(contains(found, capsule), "end on, 0.1 in");
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeCapsule(glm::vec3(8.7f, 0.0f, 0.0f), lying, 0.3f, 1.4f), found, QueryFilter{});
    CHECK_MSG(!contains(found, capsule), "end on, 0.1 clear");

    // Sphere probes are capsules with no length.
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(10.0f, 1.05f, 0.0f), 0.1f), found, QueryFilter{});
    CHECK(contains(found, capsule));    // the cap's top is y = 1.0 and this reaches down to 0.95
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(10.0f, 1.2f, 0.0f), 0.1f), found, QueryFilter{});
    CHECK(!contains(found, capsule));   // and this reaches down only to 1.1

    // The prism, as a box probe: the cut corner above the hypotenuse is empty, the body is not.
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(19.5f, 0.6f, 0.0f), glm::mat3(1.0f), glm::vec3(0.2f)), found, QueryFilter{});
    CHECK_MSG(found.empty(), "the corner above the hypotenuse");
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(20.5f, 0.0f, 0.0f), glm::mat3(1.0f), glm::vec3(0.2f)), found, QueryFilter{});
    CHECK(contains(found, prism));

    // OverlapPoint: on the surface counts, a hair outside does not.
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.4f, 0.4f, 0.4f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});
    CHECK(contains(found, box));
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.5f, 0.0f, 0.0f), found, QueryFilter{});
    CHECK_MSG(contains(found, box), "on the face");
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.5001f, 0.0f, 0.0f), found, QueryFilter{});
    CHECK(found.empty());
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(10.45f, 0.9f, 0.0f), found, QueryFilter{});   // inside the upper cap? 0.45, 0.4 from the centre (0.5): 0.60 > 0.5
    CHECK(found.empty());
    PhysicsSystem::OverlapPoint(registry, glm::vec3(10.3f, 0.8f, 0.0f), found, QueryFilter{});    // 0.3, 0.3 from (10, 0.5): 0.42 < 0.5
    CHECK(contains(found, capsule));
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(20.5f, 0.0f, 0.0f), found, QueryFilter{});
    CHECK(contains(found, prism));
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(19.5f, 0.5f, 0.0f), found, QueryFilter{});   // above the hypotenuse
    CHECK(found.empty());
    // NaN and infinity are in nothing.
    PhysicsSystem::OverlapPoint(registry, glm::vec3(kNaN, 0.0f, 0.0f), found, QueryFilter{});
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, kInf, 0.0f), found, QueryFilter{});
    CHECK(found.empty());
}

void testAnEntityWithSeveralCollidersIsReportedOnce() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<BoxColliderComponent>(entity);
    registry.emplace<CapsuleColliderComponent>(entity);
    registry.emplace<SphereColliderComponent>(entity);
    registry.get<SphereColliderComponent>(entity).radius = 3.0f;   // would reach far beyond the box if it counted

    std::vector<entt::entity> found;
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f), 0.1f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});
    // The box wins: the sphere's 3.0 reach is not the entity's shape.
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(2.0f, 0.0f, 0.0f), found, QueryFilter{});
    CHECK(found.empty());
    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(registry, glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 100.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (!hits.empty()) CHECK_NEAR(hits[0].distance, 4.5f);

    // Capsule and sphere: the capsule wins.
    registry.remove<BoxColliderComponent>(entity);
    registry.get<CapsuleColliderComponent>(entity).radius = 0.25f;
    registry.get<CapsuleColliderComponent>(entity).height = 1.0f;
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.4f, 0.0f, 0.0f), found, QueryFilter{});
    CHECK(found.empty());
}

float terrainHeightAt(entt::registry& registry, entt::entity entity, float x, float z) {
    const auto& transform = registry.get<TransformComponent>(entity);
    const Heightfield* field = HeightfieldCache::For(registry).Get(registry.get<HeightfieldColliderComponent>(entity));
    float height = 0.0f;
    if (!field || !field->HeightAt((x - transform.position.x) / transform.scale.x,
                                   (z - transform.position.z) / transform.scale.x, height)) {
        return 0.0f;
    }
    return transform.position.y + height * transform.scale.x;
}

void testAnEntityWithAHullAndATerrainIsGatheredOnceAsTerrain() {
    const std::string chamfered = writePrism("chamfered", kChamfered, 2.0f);

    entt::registry registry;
    const entt::entity both = registry.create();
    registry.emplace<TransformComponent>(both);
    registry.emplace<ConvexHullColliderComponent>(both).sourcePath = chamfered;
    registry.emplace<HeightfieldColliderComponent>(both);

    const float surface = terrainHeightAt(registry, both, 0.0f, 0.0f);
    CHECK_MSG(surface > -1.0f && surface < 0.9f, "the premise: the surface at the origin is inside the hull's height range");

    // Down onto the origin from y = 10: the terrain's surface, not the hull's flat top at y = 1.
    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(registry, glm::vec3(0.0f, 10.0f, 0.0f), kMinusY, 100.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK(hits[0].entity == both);
        CHECK_NEAR(hits[0].distance, 10.0f - surface);
    }
    const PhysicsSystem::RayHit single = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 10.0f, 0.0f), kMinusY, 100.0f);
    CHECK(single.hit);
    CHECK_NEAR(single.distance, 10.0f - surface);

    // A point inside the hull but ABOVE the surface is not in the entity (it is the terrain); one below is.
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, surface + 0.2f, 0.0f), found, QueryFilter{});
    CHECK_MSG(found.empty(), "above the surface, inside the hull the entity is not gathered as");
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, surface - 0.2f, 0.0f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});

    // Once by every overlap.
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f, surface - 0.2f, 0.0f), 0.1f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});
    std::vector<PhysicsSystem::OverlapHit> overlaps;
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f, surface - 0.2f, 0.0f), 0.1f), overlaps, QueryFilter{});
    CHECK_EQ(overlaps.size(), size_t{1});
    // The terrain's way out is up.
    if (overlaps.size() == 1) CHECK(overlaps[0].normal.y > 0.5f);
}

void testANonFiniteColliderIsInvisibleToTheExactQueries() {
    entt::registry registry;
    const entt::entity bad = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
    registry.get<TransformComponent>(bad).position.x = kNaN;
    const entt::entity infinite = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
    registry.get<TransformComponent>(infinite).position.y = kInf;
    const entt::entity good = makeBox(registry, glm::vec3(0.0f, 0.0f, -6.0f), glm::vec3(1.0f));
    const entt::entity ball = makeSphere(registry, glm::vec3(0.0f, 0.0f, 8.0f), 1.0f);
    registry.get<TransformComponent>(ball).position.z = kNaN;
    const entt::entity pill = makeCapsule(registry, glm::vec3(0.0f, 0.0f, 12.0f), 0.5f, 2.0f);
    registry.get<TransformComponent>(pill).rotation.y = kNaN;

    const glm::vec3 origin(0.0f, 0.0f, 0.0f);
    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, origin, -kPlusZ, 100.0f);
    CHECK(hit.hit);
    CHECK_MSG(hit.entity == good, "the finite neighbour is found, and not at distance 0");
    CHECK_NEAR(hit.distance, 5.5f);

    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(registry, origin, -kPlusZ, 100.0f, QueryFilter{}, all);
    CHECK_EQ(all.size(), size_t{1});
    if (!all.empty()) CHECK(all[0].entity == good);

    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(0.0f), glm::mat3(1.0f), glm::vec3(100.0f)), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});
    if (!found.empty()) CHECK(found[0] == good);
    std::vector<PhysicsSystem::OverlapHit> overlaps;
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f), 100.0f), overlaps, QueryFilter{});
    CHECK_EQ(overlaps.size(), size_t{1});
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f), found, QueryFilter{});
    CHECK(found.empty());
    CHECK(!PhysicsSystem::IsGrounded(registry, glm::vec3(0.0f, 0.2f, 0.0f), 1.0f));

    // With the old shapes the NaN box is still hit by every ray, at distance 0 - the switch is faithful. (On a
    // scene of its own: a sphere at NaN was hit at a NaN distance by the old code, and which of several broken
    // colliders answered last depended on the walk.)
    entt::registry stale;
    const entt::entity broken = makeBox(stale, glm::vec3(0.0f), glm::vec3(1.0f));
    stale.get<TransformComponent>(broken).position.x = kNaN;
    makeBox(stale, glm::vec3(0.0f, 0.0f, -6.0f), glm::vec3(1.0f));
    const PhysicsSystem::RayHit old = PhysicsSystem::Raycast(stale, origin, -kPlusZ, 100.0f, ::old());
    CHECK(old.hit);
    CHECK(old.entity == broken);
    CHECK_NEAR(old.distance, 0.0f);
    (void)bad;
}

void testApproximateShapesRestoresTheOldAnswers() {
    const std::string chamfered = writePrism("chamfered", kChamfered, 2.0f);

    // Through the filter overloads of all three old queries.
    entt::registry diamond;
    makeBox(diamond, glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(0.0f, 0.0f, glm::quarter_pi<float>()));
    CHECK_NEAR(PhysicsSystem::Raycast(diamond, glm::vec3(-5.0f, 0.5f, 0.0f), kPlusX, 100.0f, old()).distance, 5.0f - std::sqrt(0.5f));

    entt::registry capsule;
    makeCapsule(capsule, glm::vec3(0.0f), 0.5f, 2.0f);
    CHECK_NEAR(PhysicsSystem::Raycast(capsule, glm::vec3(-5.0f, 0.9f, 0.4f), kPlusX, 100.0f, old()).distance, 4.5f);

    entt::registry prism;
    const entt::entity cut = makeHull(prism, chamfered, glm::vec3(0.0f));
    CHECK(contains(sphereOverlaps(prism, glm::vec3(-0.95f, 0.95f, 0.0f), 0.05f, old()), cut));
    CHECK(sphereOverlaps(prism, glm::vec3(-0.95f, 0.95f, 0.0f), 0.05f).empty());

    // IsGrounded over the chamfered prism's cut corner answers as the box: a foot at (-0.9, 1.05) with 0.3 to look.
    // The chamfer is at y = 0.6 there, 0.45 below the foot: not grounded; the box top is 0.05 below: grounded.
    QueryFilter filter;
    filter.approximateShapes = true;
    CHECK(PhysicsSystem::IsGrounded(prism, glm::vec3(-0.9f, 1.05f, 0.0f), 0.3f, filter));
    CHECK(!PhysicsSystem::IsGrounded(prism, glm::vec3(-0.9f, 1.05f, 0.0f), 0.3f, QueryFilter{}));
    // Over the flat top both agree.
    CHECK(PhysicsSystem::IsGrounded(prism, glm::vec3(0.0f, 1.05f, 0.0f), 0.3f, filter));
    CHECK(PhysicsSystem::IsGrounded(prism, glm::vec3(0.0f, 1.05f, 0.0f), 0.3f, QueryFilter{}));

    // The old body answers ONCE: a sphere that truly touches a plain box is one entry (and not the old answer and the exact one, both).
    entt::registry plain;
    makeBox(plain, glm::vec3(0.0f), glm::vec3(1.0f));
    CHECK_EQ(sphereOverlaps(plain, glm::vec3(0.0f), 0.3f, old()).size(), size_t{1});
    CHECK_EQ(sphereOverlaps(plain, glm::vec3(0.0f), 0.3f).size(), size_t{1});

    // An exact tie, and the NaN, are covered where they are made (the tie and the non-finite cases above).
}

void testOldSignaturesKeepTheirDefaults() {
    entt::registry registry;
    const entt::entity solid = makeBox(registry, glm::vec3(0.0f, 0.0f, -10.0f));
    const entt::entity trigger = makeBox(registry, glm::vec3(0.0f, 0.0f, -5.0f));
    registry.get<BoxColliderComponent>(trigger).isTrigger = true;
    const entt::entity self = makeBox(registry, glm::vec3(0.0f, 0.0f, -2.0f));

    // The old Raycast skips triggers by default; the filter overload with the same defaults agrees.
    const PhysicsSystem::RayHit oldCall = PhysicsSystem::Raycast(registry, glm::vec3(0.0f), -kPlusZ, 100.0f, self);
    CHECK(oldCall.hit && oldCall.entity == solid);
    QueryFilter filter;
    filter.ignore = self;
    const PhysicsSystem::RayHit newCall = PhysicsSystem::Raycast(registry, glm::vec3(0.0f), -kPlusZ, 100.0f, filter);
    CHECK(newCall.hit && newCall.entity == oldCall.entity);
    CHECK(bitsOf(newCall.distance) == bitsOf(oldCall.distance));
    CHECK(PhysicsSystem::Raycast(registry, glm::vec3(0.0f), -kPlusZ, 100.0f, self, /*includeTriggers=*/true).entity == trigger);

    // The old OverlapSphere includes triggers by default.
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.2f, found);
    CHECK_EQ(found.size(), size_t{1});
    CHECK(found[0] == trigger);
    found.clear();
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.2f, found, entt::null, /*includeTriggers=*/false);
    CHECK(found.empty());
    // The old signature's ignore and its layer mask (the trigger is on layer 1).
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.2f, found, trigger);
    CHECK(found.empty());
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.2f, found, entt::null, true, 2u);
    CHECK(found.empty());
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.2f, found, entt::null, true, 1u);
    CHECK_EQ(found.size(), size_t{1});
    found.clear();
    // The filter overload says what it wants: a default filter does NOT include triggers.
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.2f, found, QueryFilter{});
    CHECK(found.empty());
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.2f, found, withTriggers());
    CHECK_EQ(found.size(), size_t{1});

    // An entt::entity as the fourth argument picks the old overload, for IsGrounded as for Raycast.
    entt::registry floor;
    const entt::entity ground = makeBox(floor, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(10.0f, 1.0f, 10.0f));
    CHECK(PhysicsSystem::IsGrounded(floor, glm::vec3(0.0f, 0.05f, 0.0f), 0.2f));
    CHECK(PhysicsSystem::IsGrounded(floor, glm::vec3(0.0f, 0.05f, 0.0f), 0.2f, entt::null));
    CHECK(!PhysicsSystem::IsGrounded(floor, glm::vec3(0.0f, 0.05f, 0.0f), 0.2f, ground));
    CHECK(PhysicsSystem::IsGrounded(floor, glm::vec3(0.0f, 0.05f, 0.0f), 0.2f, entt::null, 1u));
    CHECK(!PhysicsSystem::IsGrounded(floor, glm::vec3(0.0f, 0.05f, 0.0f), 0.2f, entt::null, 2u));

    // The ground plane is IsGrounded's alone, as before: a ray, an overlap and a point do not see it.
    entt::registry plane;
    PhysicsSettings settings;
    settings.hasGroundPlane = true;
    plane.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    CHECK(PhysicsSystem::IsGrounded(plane, glm::vec3(0.0f, 0.05f, 0.0f), 0.2f));
    CHECK(PhysicsSystem::IsGrounded(plane, glm::vec3(0.0f, 0.05f, 0.0f), 0.2f, QueryFilter{}));
    CHECK(!PhysicsSystem::Raycast(plane, glm::vec3(0.0f, 5.0f, 0.0f), kMinusY, 100.0f).hit);
    CHECK(sphereOverlaps(plane, glm::vec3(0.0f), 1.0f).empty());
}

void testPhysicsShapeOfEntityIsTheEntitysPlacedCollider() {
    entt::registry registry;
    const entt::entity box = registry.create();
    {
        auto& transform = registry.emplace<TransformComponent>(box);
        transform.position = glm::vec3(1.0f, 2.0f, 3.0f);
        transform.rotation = glm::vec3(0.0f, 0.0f, glm::half_pi<float>());
        transform.scale = glm::vec3(1.0f, 2.0f, 1.0f);
        auto& collider = registry.emplace<BoxColliderComponent>(box);
        collider.size = glm::vec3(2.0f, 1.0f, 1.0f);
        collider.center = glm::vec3(0.5f, 0.0f, 0.0f);
    }
    PhysicsShape shape;
    CHECK(PhysicsShape::OfEntity(registry, box, shape));
    CHECK(shape.kind == PhysicsShape::Kind::Box);
    // The half extents (1, 0.5, 0.5) through the scale (1, 2, 1); the offset (0.5, 0, 0) turned onto +y.
    CHECK(nearVec(shape.halfExtent, glm::vec3(1.0f, 1.0f, 0.5f)));
    CHECK(nearVec(shape.centre, glm::vec3(1.0f, 2.5f, 3.0f)));
    CHECK(nearVec(shape.orientation[0], glm::vec3(0.0f, 1.0f, 0.0f)));
    CHECK(nearVec(shape.orientation[1], glm::vec3(-1.0f, 0.0f, 0.0f)));
    CHECK(nearVec(shape.orientation[2], glm::vec3(0.0f, 0.0f, 1.0f)));

    const entt::entity capsule = makeCapsule(registry, glm::vec3(0.0f), 0.4f, 2.0f);
    registry.get<TransformComponent>(capsule).scale = glm::vec3(2.0f);
    CHECK(PhysicsShape::OfEntity(registry, capsule, shape));
    CHECK(shape.kind == PhysicsShape::Kind::Capsule);
    CHECK_NEAR(shape.radius, 0.8f);
    CHECK_NEAR(shape.height, 4.0f);   // the straight part 2.4 and two caps of 0.8

    const entt::entity sphere = makeSphere(registry, glm::vec3(4.0f, 0.0f, 0.0f), 0.5f);
    registry.get<TransformComponent>(sphere).scale = glm::vec3(3.0f);
    CHECK(PhysicsShape::OfEntity(registry, sphere, shape));
    CHECK(shape.kind == PhysicsShape::Kind::Sphere);
    CHECK_NEAR(shape.radius, 1.5f);
    CHECK(nearVec(shape.centre, glm::vec3(4.0f, 0.0f, 0.0f)));

    // The solver's precedence: a box beats a capsule beats a sphere.
    registry.emplace<CapsuleColliderComponent>(box);
    CHECK(PhysicsShape::OfEntity(registry, box, shape));
    CHECK(shape.kind == PhysicsShape::Kind::Box);
    registry.emplace<SphereColliderComponent>(capsule);
    CHECK(PhysicsShape::OfEntity(registry, capsule, shape));
    CHECK(shape.kind == PhysicsShape::Kind::Capsule);

    // A hull is not a PhysicsShape, and nor is nothing, and nor is a collider with no transform.
    const std::string triangle = writePrism("triangle", kTriangle, 2.0f);
    const entt::entity hull = makeHull(registry, triangle, glm::vec3(0.0f));
    CHECK(!PhysicsShape::OfEntity(registry, hull, shape));
    const entt::entity bare = registry.create();
    CHECK(!PhysicsShape::OfEntity(registry, bare, shape));
    const entt::entity noTransform = registry.create();
    registry.emplace<BoxColliderComponent>(noTransform);
    CHECK(!PhysicsShape::OfEntity(registry, noTransform, shape));
    CHECK(!PhysicsShape::OfEntity(registry, entt::null, shape));

    // The constructors fill every member, and the defaults are the colliders' own.
    const PhysicsShape defaults;
    CHECK(defaults.kind == PhysicsShape::Kind::Sphere);
    CHECK_NEAR(defaults.radius, 0.5f);
    CHECK_NEAR(defaults.height, 2.0f);
    const PhysicsShape made = PhysicsShape::MakeCapsule(glm::vec3(1.0f, 2.0f, 3.0f), glm::mat3(1.0f), 0.25f, 1.5f);
    CHECK(made.kind == PhysicsShape::Kind::Capsule && made.centre == glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK_NEAR(made.radius, 0.25f);
    CHECK_NEAR(made.height, 1.5f);
}

// A shape that cannot be asked about finds nothing, and does not poison the walk.
void testAnUnaskableShapeFindsNothing() {
    entt::registry registry;
    makeBox(registry, glm::vec3(0.0f), glm::vec3(100.0f));
    const std::vector<PhysicsShape> bad = {
        PhysicsShape::MakeSphere(glm::vec3(kNaN, 0.0f, 0.0f), 1.0f),
        PhysicsShape::MakeSphere(glm::vec3(0.0f), kNaN),
        PhysicsShape::MakeSphere(glm::vec3(0.0f), 0.0f),
        PhysicsShape::MakeSphere(glm::vec3(0.0f), -1.0f),
        PhysicsShape::MakeSphere(glm::vec3(0.0f), kInf),
        PhysicsShape::MakeCapsule(glm::vec3(0.0f), glm::mat3(1.0f), 0.0f, 2.0f),
        PhysicsShape::MakeCapsule(glm::vec3(0.0f), glm::mat3(1.0f), 0.5f, kNaN),
        PhysicsShape::MakeBox(glm::vec3(0.0f), glm::mat3(1.0f), glm::vec3(1.0f, -1.0f, 1.0f)),
        PhysicsShape::MakeBox(glm::vec3(0.0f), glm::mat3(1.0f), glm::vec3(1.0f, kNaN, 1.0f)),
    };
    for (const PhysicsShape& shape : bad) {
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapShape(registry, shape, found, QueryFilter{});
        CHECK(found.empty());
        std::vector<PhysicsSystem::OverlapHit> hits;
        PhysicsSystem::OverlapShapeHits(registry, shape, hits, QueryFilter{});
        CHECK(hits.empty());
    }
    // The old signature's own rule: a radius that is not positive finds nothing.
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f), 0.0f, found);
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f), -1.0f, found);
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f), kNaN, found);
    CHECK(found.empty());
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f), 1.0f, found);
    CHECK_EQ(found.size(), size_t{1});
}


// What the mutation sweep found nothing to stop (docs/planning/2026-12-05-s3-mutants/README.md): each of these is a behaviour of the
// exact path that no oracle scene, differential pose or earlier hand case happened to need.

// Terrain at NaN, and a ray that cannot be asked of terrain. The finite check on a placement is the only thing between the cell march
// and a NaN grid origin, and a zero direction or a NaN range the only thing between it and a NaN ray (the box and the capsule tests
// refuse non-finite input themselves, which is why the rest of this file could not tell).
void testATerrainAtNaNIsInvisibleAndABadRayFindsNoTerrain() {
    entt::registry registry;
    const entt::entity good = registry.create();
    registry.emplace<TransformComponent>(good);
    registry.emplace<HeightfieldColliderComponent>(good);
    const entt::entity bad = registry.create();
    registry.emplace<TransformComponent>(bad).position.x = kNaN;
    registry.emplace<HeightfieldColliderComponent>(bad);
    const float surface = terrainHeightAt(registry, good, 0.0f, 0.0f);

    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(registry, glm::vec3(0.0f, 50.0f, 0.0f), kMinusY, 100.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) CHECK(hits[0].entity == good);
    const PhysicsSystem::RayHit single = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 50.0f, 0.0f), kMinusY, 100.0f);
    CHECK(single.hit && single.entity == good);
    CHECK_NEAR(single.distance, 50.0f - surface);

    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f, surface - 0.3f, 0.0f), 0.2f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});
    std::vector<PhysicsSystem::OverlapHit> overlaps;
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f, surface - 0.3f, 0.0f), 0.2f), overlaps, QueryFilter{});
    CHECK_EQ(overlaps.size(), size_t{1});
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, surface - 0.3f, 0.0f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});

    // Over a healthy terrain a ray with no direction, a NaN direction, a NaN origin or a NaN or zero range finds nothing.
    const glm::vec3 above(0.0f, 50.0f, 0.0f);
    CHECK(!PhysicsSystem::Raycast(registry, above, glm::vec3(0.0f), 100.0f).hit);
    CHECK(!PhysicsSystem::Raycast(registry, above, glm::vec3(0.0f, kNaN, 0.0f), 100.0f).hit);
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(kNaN, 50.0f, 0.0f), kMinusY, 100.0f).hit);
    CHECK(!PhysicsSystem::Raycast(registry, above, kMinusY, kNaN).hit);
    CHECK(!PhysicsSystem::Raycast(registry, above, kMinusY, 0.0f).hit);
    hits.clear();
    PhysicsSystem::RaycastAll(registry, above, glm::vec3(0.0f), 100.0f, QueryFilter{}, hits);
    PhysicsSystem::RaycastAll(registry, above, kMinusY, kNaN, QueryFilter{}, hits);
    CHECK(hits.empty());
}

// A capsule shorter than its diameter is a sphere to EVERY query, and the box that holds it is shorter than the sphere: radius 0.5,
// height 0.6 is 0.3 tall about its middle as a box and 0.5 as the sphere it is. A probe or a point in the cap's pole is outside that box.
void testASquatCapsuleIsASphereToEveryQuery() {
    entt::registry registry;
    const entt::entity squat = makeCapsule(registry, glm::vec3(0.0f), 0.5f, 0.6f);

    const PhysicsSystem::RayHit down = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 5.0f, 0.0f), kMinusY, 100.0f);
    CHECK(down.hit && down.entity == squat);
    CHECK_NEAR(down.distance, 4.5f);   // the sphere's top; its box would say 4.7

    // A sphere probe and a box probe that touch only the pole (the capsule's top is y = 0.5, its box's is 0.3).
    CHECK(contains(sphereOverlaps(registry, glm::vec3(0.0f, 0.55f, 0.0f), 0.1f), squat));
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(0.0f, 0.55f, 0.0f), glm::mat3(1.0f), glm::vec3(0.1f)), found, QueryFilter{});
    CHECK(contains(found, squat));
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeCapsule(glm::vec3(0.0f, 0.75f, 0.0f), glm::mat3(1.0f), 0.3f, 0.7f), found, QueryFilter{});
    CHECK(contains(found, squat));
    // A point inside the sphere and outside the box, and one outside both.
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, 0.45f, 0.0f), found, QueryFilter{});
    CHECK(contains(found, squat));
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, 0.55f, 0.0f), found, QueryFilter{});
    CHECK(found.empty());
    // And the same as OfEntity says it: a sphere's worth of capsule.
    PhysicsShape shape;
    CHECK(PhysicsShape::OfEntity(registry, squat, shape));
    CHECK_NEAR(shape.radius, 0.5f);
    CHECK_NEAR(shape.height, 1.0f);   // the straight part is nothing: two caps
}

// A capsule has one radius, so two lateral scales collapse to the larger (the solver's rule): radius 0.5 scaled (2, 1, 1) is 1.0 across.
void testACapsuleWithUnevenLateralScaleTakesTheLargerRadius() {
    entt::registry registry;
    const entt::entity wide = makeCapsule(registry, glm::vec3(0.0f), 0.5f, 4.0f);
    registry.get<TransformComponent>(wide).scale = glm::vec3(2.0f, 1.0f, 1.0f);

    // From -x at z = 0.8: a radius of 1.0 is met at x = -sqrt(1 - 0.64) = -0.6, 4.4 away; a radius of 0.5 would be missed.
    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.0f, 0.8f), kPlusX, 100.0f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.distance, 4.4f);
    PhysicsShape shape;
    CHECK(PhysicsShape::OfEntity(registry, wide, shape));
    CHECK_NEAR(shape.radius, 1.0f);
    CHECK_NEAR(shape.height, 4.0f);   // half the height is 2 (the y scale is 1): the straight part is 2 and the caps 1 each
}

// An L is two pieces and a point query asks every one of them; and a hull whose basis is flattened to nothing has no outside, as the
// solver's MakeInstance has it, so it is not there to any query.
void testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere() {
    const std::string ell = writePrism("ell", kL, 1.0f);
    entt::registry registry;
    const entt::entity entity = makeHull(registry, ell, glm::vec3(11.0f, 0.0f, 0.0f));

    const struct { glm::vec3 point; bool inside; const char* what; } cases[] = {
        {glm::vec3(11.5f, 0.5f, 0.0f), true, "the corner both arms share"},
        {glm::vec3(12.5f, 0.5f, 0.0f), true, "the lower arm's end"},
        {glm::vec3(11.5f, 1.5f, 0.0f), true, "the vertical arm's top"},
        {glm::vec3(12.5f, 1.5f, 0.0f), false, "the notch"},
    };
    for (const auto& c : cases) {
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapPoint(registry, c.point, found, QueryFilter{});
        CHECK_MSG(contains(found, entity) == c.inside, c.what);
    }

    // A hull a million million times too large is still a hull, with a unit normal (the inverse transpose's normal is 1 / scale long, which
    // an absolute 1e-12 floor on it refused); one so large that its basis's determinant overflows a float (scale 7e12 on every axis) has no
    // inverse a ray could be carried by, and is not there.
    {
        entt::registry huge;
        const std::string path = writePrism("triangle", kTriangle, 2.0f);
        makeHull(huge, path, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1e12f));
        const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(huge, glm::vec3(-5e12f, 0.5e12f, 0.0f), kPlusX, kInf);
        CHECK(hit.hit);
        CHECK_MSG(std::fabs(hit.distance - 5.5e12f) < 1e8f, "the hypotenuse, scaled");
        CHECK_NEAR(glm::length(hit.normal), 1.0f);
        CHECK_NEAR(hit.normal.y, std::sqrt(0.5f));
        entt::registry beyond;
        makeHull(beyond, path, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1e19f));
        CHECK(!PhysicsSystem::Raycast(beyond, glm::vec3(-5e19f, 0.5e19f, 0.0f), kPlusX, kInf).hit);
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapPoint(beyond, glm::vec3(0.0f), found, QueryFilter{});
        CHECK(found.empty());
    }

    entt::registry flat;
    const std::string triangle = writePrism("triangle", kTriangle, 2.0f);
    makeHull(flat, triangle, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 1.0f));
    CHECK(!PhysicsSystem::Raycast(flat, glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 100.0f).hit);
    CHECK(!PhysicsSystem::Raycast(flat, glm::vec3(0.0f, 5.0f, 0.0f), kMinusY, 100.0f).hit);
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapPoint(flat, glm::vec3(0.0f), found, QueryFilter{});
    PhysicsSystem::OverlapShape(flat, PhysicsShape::MakeBox(glm::vec3(0.0f), glm::mat3(1.0f), glm::vec3(2.0f)), found, QueryFilter{});
    PhysicsSystem::OverlapShape(flat, PhysicsShape::MakeSphere(glm::vec3(0.0f), 2.0f), found, QueryFilter{});
    CHECK(found.empty());
}

// WHICH WAY OUT. The oracle checks that the normals are unit length and that a ray's normal is the outward one; a probe's way out of each
// kind of collider is held here, one pair at a time, by the direction and the depth the narrowphase's own geometry gives by hand.
void testTheWayOutOfEveryKindOfColliderIsTheWayTheProbeLeaves() {
    const std::string triangle = writePrism("triangle", kTriangle, 2.0f);
    entt::registry registry;
    const entt::entity sphere = makeSphere(registry, glm::vec3(0.0f), 1.0f);
    const entt::entity pill = makeCapsule(registry, glm::vec3(20.0f, 0.0f, 0.0f), 0.5f, 2.0f);
    const entt::entity box = makeBox(registry, glm::vec3(40.0f, 0.0f, 0.0f), glm::vec3(1.0f));
    const entt::entity prism = makeHull(registry, triangle, glm::vec3(60.0f, 0.0f, 0.0f));

    const auto wayOut = [&](const PhysicsShape& probe, entt::entity target, glm::vec3& normal, float& depth) {
        std::vector<PhysicsSystem::OverlapHit> hits;
        PhysicsSystem::OverlapShapeHits(registry, probe, hits, QueryFilter{});
        for (const auto& h : hits) {
            if (h.entity == target) { normal = h.normal; depth = h.depth; return true; }
        }
        return false;
    };
    glm::vec3 normal(0.0f);
    float depth = 0.0f;

    // Sphere against sphere: along the line between the centres, 1 + 0.5 - 1.2 deep.
    CHECK(wayOut(PhysicsShape::MakeSphere(glm::vec3(1.2f, 0.0f, 0.0f), 0.5f), sphere, normal, depth));
    CHECK(nearVec(normal, glm::vec3(1.0f, 0.0f, 0.0f), 1e-4f));
    CHECK_NEAR(depth, 0.3f);
    CHECK(wayOut(PhysicsShape::MakeSphere(glm::vec3(0.0f, -1.2f, 0.0f), 0.5f), sphere, normal, depth));
    CHECK(nearVec(normal, glm::vec3(0.0f, -1.0f, 0.0f), 1e-4f));

    // Capsule against capsule, standing side by side: the axes 0.7 apart against radii of 0.8 together.
    CHECK(wayOut(PhysicsShape::MakeCapsule(glm::vec3(20.7f, 0.0f, 0.0f), glm::mat3(1.0f), 0.3f, 1.0f), pill, normal, depth));
    CHECK(nearVec(normal, glm::vec3(1.0f, 0.0f, 0.0f), 1e-4f));
    CHECK_NEAR(depth, 0.1f);
    CHECK(wayOut(PhysicsShape::MakeCapsule(glm::vec3(19.3f, 0.0f, 0.0f), glm::mat3(1.0f), 0.3f, 1.0f), pill, normal, depth));
    CHECK(nearVec(normal, glm::vec3(-1.0f, 0.0f, 0.0f), 1e-4f));

    // A round probe against a box, from the +x face and from below; and a box probe against a capsule, on top of it.
    CHECK(wayOut(PhysicsShape::MakeSphere(glm::vec3(40.7f, 0.0f, 0.0f), 0.3f), box, normal, depth));
    CHECK(nearVec(normal, glm::vec3(1.0f, 0.0f, 0.0f), 1e-4f));
    CHECK_NEAR(depth, 0.1f);
    CHECK(wayOut(PhysicsShape::MakeCapsule(glm::vec3(40.0f, -1.0f, 0.0f), glm::mat3(1.0f), 0.3f, 1.0f), box, normal, depth));
    CHECK(nearVec(normal, glm::vec3(0.0f, -1.0f, 0.0f), 1e-4f));
    CHECK(wayOut(PhysicsShape::MakeBox(glm::vec3(20.0f, 1.2f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f)), pill, normal, depth));
    CHECK(normal.y > 0.9f);
    CHECK(wayOut(PhysicsShape::MakeBox(glm::vec3(20.0f, -1.2f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f)), pill, normal, depth));
    CHECK(normal.y < -0.9f);

    // Against a hull: a sphere and a box on the triangle prism's flat +x face (x = 1).
    CHECK(wayOut(PhysicsShape::MakeSphere(glm::vec3(61.2f, -0.5f, 0.0f), 0.3f), prism, normal, depth));
    CHECK(nearVec(normal, glm::vec3(1.0f, 0.0f, 0.0f), 1e-3f));
    CHECK_NEAR(depth, 0.1f);
    CHECK(wayOut(PhysicsShape::MakeBox(glm::vec3(61.1f, -0.5f, 0.0f), glm::mat3(1.0f), glm::vec3(0.2f)), prism, normal, depth));
    CHECK(nearVec(normal, glm::vec3(1.0f, 0.0f, 0.0f), 1e-3f));
    CHECK_NEAR(depth, 0.1f);
}

// What the statement-deletion sweep found nothing to stop in PhysicsQueries.cpp (docs/planning/2026-12-05-s3-mutants/README.md): the walk's
// own guards, the precedence a terrain has against the other collider kinds, a terrain's filters and bounds, the old bodies over terrain,
// a collider changed in kind on the same entity, and the probes that cannot be asked about.

// A collider that cannot be placed or built is not there: no transform to place it by, a hull asset that is not a file, a terrain of one
// vertex. The walk reaches into a pointer for each, and a deleted guard is a crash.
void testAColliderThatCannotBePlacedOrBuiltIsNotThere() {
    entt::registry registry;
    const entt::entity good = makeBox(registry, glm::vec3(0.0f, 0.0f, -6.0f), glm::vec3(1.0f));

    const entt::entity noTransformBox = registry.create();
    registry.emplace<BoxColliderComponent>(noTransformBox);
    const entt::entity noTransformCapsule = registry.create();
    registry.emplace<CapsuleColliderComponent>(noTransformCapsule);
    const entt::entity noTransformSphere = registry.create();
    registry.emplace<SphereColliderComponent>(noTransformSphere);
    const entt::entity noTransformHull = registry.create();
    registry.emplace<ConvexHullColliderComponent>(noTransformHull).sourcePath = writePrism("triangle", kTriangle, 2.0f);
    const entt::entity noTransformTerrain = registry.create();
    registry.emplace<HeightfieldColliderComponent>(noTransformTerrain);
    const entt::entity missingHull = registry.create();
    registry.emplace<TransformComponent>(missingHull);
    registry.emplace<ConvexHullColliderComponent>(missingHull).sourcePath = "tests/there_is_no_such_hull.obj";
    const entt::entity tinyTerrain = registry.create();
    registry.emplace<TransformComponent>(tinyTerrain);
    auto& tiny = registry.emplace<HeightfieldColliderComponent>(tinyTerrain);
    tiny.width = 1;
    tiny.depth = 1;

    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(0.0f), -kPlusZ, 100.0f);
    CHECK(hit.hit && hit.entity == good);
    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(registry, glm::vec3(0.0f), -kPlusZ, 100.0f, QueryFilter{}, all);
    CHECK_EQ(all.size(), size_t{1});
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f), 50.0f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f), found, QueryFilter{});
    CHECK(found.empty());
    for (const entt::entity e : {noTransformBox, noTransformCapsule, noTransformSphere, noTransformHull, noTransformTerrain, missingHull, tinyTerrain}) {
        CHECK(e != hit.entity);
    }
    PhysicsShape shape;
    CHECK(!PhysicsShape::OfEntity(registry, noTransformBox, shape));
}

// Terrain against the other kinds: an entity that also holds a box, a capsule or a sphere is THAT, once (the terrain loop skips it), where a
// hull and a terrain on one entity is terrain (testAnEntityWithAHullAndATerrain...).
void testAnEntityWithATerrainAndAnotherColliderIsTheOtherCollider() {
    for (int kind = 0; kind < 3; ++kind) {
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = glm::vec3(0.0f, -20.0f, 0.0f);
        registry.emplace<HeightfieldColliderComponent>(entity);
        switch (kind) {
        case 0: registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(2.0f); break;
        case 1: registry.emplace<CapsuleColliderComponent>(entity).radius = 1.0f; break;
        default: registry.emplace<SphereColliderComponent>(entity).radius = 1.0f; break;
        }
        std::vector<PhysicsSystem::RayHit> all;
        PhysicsSystem::RaycastAll(registry, glm::vec3(0.0f, 10.0f, 0.0f), kMinusY, 100.0f, QueryFilter{}, all);
        CHECK_EQ(all.size(), size_t{1});
        // The shape is a unit-ish solid at y = -20 (a box 2 wide, a capsule or a sphere of radius 1), not the landscape (which spans -32..31 about it and
        // would be hit near y = -20 + 0.6).
        if (all.size() == 1) CHECK_MSG(std::fabs(all[0].distance - 29.0f) < 0.02f, "the other collider (29 away), not the terrain (29.4)");
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, -20.0f, 0.0f), found, QueryFilter{});
        CHECK_EQ(found.size(), size_t{1});
        found.clear();
        // Inside the landscape's slab but far from the small solid: not in the entity.
        PhysicsSystem::OverlapPoint(registry, glm::vec3(10.0f, -20.2f, 10.0f), found, QueryFilter{});
        CHECK_MSG(found.empty(), "the terrain is not what this entity is");
    }
}

// A terrain honours the filter like any collider: layer, mask, trigger, ignore and the mover's mask, and says it is a trigger.
void testATerrainHonoursTheFilterAndFlagsATrigger() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground);
    auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
    collider.layer = 2u;
    collider.collidesWith = 1u;
    const glm::vec3 above(0.0f, 50.0f, 0.0f);

    CHECK(PhysicsSystem::Raycast(registry, above, kMinusY, 100.0f).hit);
    QueryFilter filter;
    filter.layerMask = 1u;
    CHECK_MSG(!PhysicsSystem::Raycast(registry, above, kMinusY, 100.0f, filter).hit, "another layer");
    filter = QueryFilter{};
    filter.ignore = ground;
    CHECK_MSG(!PhysicsSystem::Raycast(registry, above, kMinusY, 100.0f, filter).hit, "ignored");
    filter = QueryFilter{};
    filter.moverLayer = 4u;   // the terrain collides with layer 1 only
    CHECK_MSG(!PhysicsSystem::Raycast(registry, above, kMinusY, 100.0f, filter).hit, "the mover's layer is not one the terrain collides with");
    filter.moverLayer = 1u;
    CHECK(PhysicsSystem::Raycast(registry, above, kMinusY, 100.0f, filter).hit);

    collider.isTrigger = true;
    CHECK_MSG(!PhysicsSystem::Raycast(registry, above, kMinusY, 100.0f).hit, "a trigger volume is skipped");
    const PhysicsSystem::RayHit seen = PhysicsSystem::Raycast(registry, above, kMinusY, 100.0f, withTriggers());
    CHECK(seen.hit);
    CHECK(seen.isTrigger);
    std::vector<PhysicsSystem::OverlapHit> overlaps;
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f, 0.0f, 0.0f), 0.5f), overlaps, withTriggers());
    CHECK_EQ(overlaps.size(), size_t{1});
    if (overlaps.size() == 1) CHECK(overlaps[0].isTrigger);
}

// The edge of the grid is inside the terrain's bounds: they are centred on the middle of the grid (-32 to +31), and an offset that was lost
// leaves half a cell at one edge outside them, where the overlaps' pre-reject would not look.
void testTheEdgeOfATerrainIsInsideItsBounds() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground);
    registry.emplace<HeightfieldColliderComponent>(ground);
    const float x = -31.9f;
    const float surface = terrainHeightAt(registry, ground, x, 0.0f);
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(x, surface - 0.3f, 0.0f), 0.2f), found, QueryFilter{});
    CHECK(contains(found, ground));
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(x, surface - 0.3f, 0.0f), found, QueryFilter{});
    CHECK(contains(found, ground));
    const float far = 30.9f;
    const float farSurface = terrainHeightAt(registry, ground, far, 0.0f);
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(far, farSurface - 0.3f, 0.0f), found, QueryFilter{});
    CHECK(contains(found, ground));
}

// The old bodies reach terrain too: the march, and the sphere test against the surface.
void testTheOldBodiesAnswerForTerrainAsTheExactOnesDo() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground);
    registry.emplace<HeightfieldColliderComponent>(ground);
    const float surface = terrainHeightAt(registry, ground, 0.0f, 0.0f);

    const PhysicsSystem::RayHit exact = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 50.0f, 0.0f), kMinusY, 100.0f);
    const PhysicsSystem::RayHit approximate = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 50.0f, 0.0f), kMinusY, 100.0f, old());
    CHECK(exact.hit && approximate.hit);
    CHECK_NEAR(approximate.distance, 50.0f - surface);
    CHECK(bitsOf(approximate.distance) == bitsOf(exact.distance));
    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(registry, glm::vec3(0.0f, 50.0f, 0.0f), kMinusY, 100.0f, old(), all);
    CHECK_EQ(all.size(), size_t{1});
    if (all.size() == 1) CHECK(bitsOf(all[0].distance) == bitsOf(exact.distance));
    CHECK(contains(sphereOverlaps(registry, glm::vec3(0.0f, surface - 0.3f, 0.0f), 0.2f, old()), ground));
    CHECK(sphereOverlaps(registry, glm::vec3(0.0f, surface + 3.0f, 0.0f), 0.2f, old()).empty());
}

// A collider changed in kind on the same entity is seen on the next query, though nothing else about it changed: a box of side 2 and a sphere
// of radius 1 have the same extents and the same transform, and only the kind the memo is keyed on tells the slot they differ.
void testAColliderChangedInKindIsSeenOnTheNextQuery() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(2.0f);

    // A corner-on ray at the box's top corner region is long for a box and short for a sphere.
    const glm::vec3 origin(-5.0f, 0.9f, 0.9f);
    PhysicsSystem::RayHit box = PhysicsSystem::Raycast(registry, origin, kPlusX, 100.0f);
    CHECK(box.hit);
    CHECK_NEAR(box.distance, 4.0f);   // the box's face at x = -1
    // And a ray at z = 0.6, which the box answers at its face (x = -1) and a sphere of radius 1 at x = -0.8.
    const glm::vec3 beside(-5.0f, 0.0f, 0.6f);
    CHECK_NEAR(PhysicsSystem::Raycast(registry, beside, kPlusX, 100.0f).distance, 4.0f);

    registry.remove<BoxColliderComponent>(entity);
    registry.emplace<SphereColliderComponent>(entity).radius = 1.0f;
    const PhysicsSystem::RayHit sphere = PhysicsSystem::Raycast(registry, origin, kPlusX, 100.0f);
    CHECK_MSG(!sphere.hit, "(0.9, 0.9) is outside the unit sphere's silhouette, where the box it replaced was hit");
    const PhysicsSystem::RayHit rounded = PhysicsSystem::Raycast(registry, beside, kPlusX, 100.0f);
    CHECK_MSG(rounded.hit, "a sphere is there, not a box's leftovers");
    CHECK_NEAR(rounded.distance, 5.0f - std::sqrt(1.0f - 0.36f));

    registry.remove<SphereColliderComponent>(entity);
    registry.emplace<CapsuleColliderComponent>(entity).radius = 1.0f;
    registry.get<CapsuleColliderComponent>(entity).height = 2.0f;   // a sphere of radius 1: the same extents again
    CHECK(!PhysicsSystem::Raycast(registry, origin, kPlusX, 100.0f).hit);
    CHECK_NEAR(PhysicsSystem::Raycast(registry, beside, kPlusX, 100.0f).distance, 5.0f - std::sqrt(1.0f - 0.36f));
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.9f, 0.9f, 0.0f), found, QueryFilter{});
    CHECK_MSG(found.empty(), "(0.9, 0.9, 0) is inside the box it was and outside the sphere it is");
}

// A probe that touches terrain at several points is pushed out the way the DEEPEST contact says, which is not always the first one the
// narrowphase listed: a capsule lying along x with its two ends on different slopes is the case, checked against the heightfield's own manifold.
void testTheWayOutOfTerrainIsTheDeepestContactsNormal() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground);
    registry.emplace<HeightfieldColliderComponent>(ground);
    const Heightfield* field = HeightfieldCache::For(registry).Get(registry.get<HeightfieldColliderComponent>(ground));
    CHECK(field != nullptr);
    if (!field) return;

    const glm::mat3 lying = aboutZ(glm::half_pi<float>());   // the capsule's axis is -x
    const glm::vec3 axis = lying[1];
    int checked = 0;
    for (int i = 0; i < 120; ++i) {
        const float x = -18.0f + 0.3f * static_cast<float>(i);
        float surface = 0.0f;
        if (!field->HeightAt(x, 0.0f, surface)) continue;
        const glm::vec3 centre(x, surface + 0.1f, 0.0f);
        const float radius = 0.4f;
        const Heightfield::Manifold m = field->CollideCapsule(centre - axis * 1.1f, centre + axis * 1.1f, radius, 0.0f);
        if (m.count < 2) continue;
        int deepest = 0;
        for (int k = 1; k < m.count; ++k) if (m.points[k].penetration > m.points[deepest].penetration) deepest = k;
        if (deepest == 0 || glm::dot(m.points[deepest].normal, m.points[0].normal) > 0.999f) continue;   // the first is the answer too

        std::vector<PhysicsSystem::OverlapHit> hits;
        PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeCapsule(centre, lying, radius, 3.0f), hits, QueryFilter{});
        CHECK_EQ(hits.size(), size_t{1});
        if (hits.size() == 1) {
            CHECK(nearVec(hits[0].normal, m.points[deepest].normal, 1e-4f));
            ++checked;
        }
    }
    CHECK_MSG(checked >= 3, "the premise: there are poses whose deepest contact is not the first");
}

// A sphere has one radius, and under an uneven scale it is the LARGEST of the three (the solver's rule), whichever axis it is on.
void testASphereWithUnevenScaleTakesTheLargestScaleAsItsRadius() {
    entt::registry registry;
    const entt::entity ball = makeSphere(registry, glm::vec3(0.0f), 0.5f);
    registry.get<TransformComponent>(ball).scale = glm::vec3(1.0f, 3.0f, 2.0f);
    PhysicsShape shape;
    CHECK(PhysicsShape::OfEntity(registry, ball, shape));
    CHECK_NEAR(shape.radius, 1.5f);
    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(-5.0f, 0.0f, 0.0f), kPlusX, 100.0f);
    CHECK(hit.hit);
    CHECK_NEAR(hit.distance, 3.5f);
    // And the overlaps' pre-reject is the sphere's, not the box that radius 0.5 would be before the scale: a probe touching it from the side
    // (1.5 out on x; the unscaled box is 0.5 out) and a point inside it, 1.4 out.
    CHECK(contains(sphereOverlaps(registry, glm::vec3(-1.6f, 0.0f, 0.0f), 0.2f), ball));
    CHECK(contains(sphereOverlaps(registry, glm::vec3(0.0f, 0.0f, 1.6f), 0.2f), ball));
    CHECK(sphereOverlaps(registry, glm::vec3(-1.8f, 0.0f, 0.0f), 0.2f).empty());
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapPoint(registry, glm::vec3(1.4f, 0.0f, 0.0f), found, QueryFilter{});
    CHECK(contains(found, ball));
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(1.6f, 0.0f, 0.0f), found, QueryFilter{});
    CHECK(found.empty());
}

// More shapes nobody can ask about: a NaN orientation, a capsule of negative height, a box of infinite extent.
void testMoreUnaskableShapesFindNothing() {
    entt::registry registry;
    makeBox(registry, glm::vec3(0.0f), glm::vec3(100.0f));
    glm::mat3 turned(1.0f);
    turned[1][1] = kNaN;
    const std::vector<PhysicsShape> bad = {
        PhysicsShape::MakeBox(glm::vec3(0.0f), turned, glm::vec3(1.0f)),
        PhysicsShape::MakeCapsule(glm::vec3(0.0f), turned, 0.5f, 2.0f),
        PhysicsShape::MakeCapsule(glm::vec3(0.0f), glm::mat3(1.0f), 0.5f, -1.0f),
        PhysicsShape::MakeBox(glm::vec3(0.0f), glm::mat3(1.0f), glm::vec3(kInf, 1.0f, 1.0f)),
        PhysicsShape::MakeBox(glm::vec3(kInf, 0.0f, 0.0f), glm::mat3(1.0f), glm::vec3(1.0f)),
    };
    for (const PhysicsShape& shape : bad) {
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapShape(registry, shape, found, QueryFilter{});
        CHECK(found.empty());
    }
    // And a good one is found in the same world.
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeCapsule(glm::vec3(0.0f), glm::mat3(1.0f), 0.5f, 2.0f), found, QueryFilter{});
    CHECK_EQ(found.size(), size_t{1});
}

// The factories fill every member, and a probe's orientation is part of it. (The oracle describes a probe from the PhysicsShape it is handed,
// so a factory that dropped the orientation would drop it for both sides and no random scene could tell.)
void testThePhysicsShapeFactoriesFillEveryMemberAndATurnedBoxProbeIsTurned() {
    const glm::mat3 turned = aboutZ(glm::quarter_pi<float>());
    const PhysicsShape box = PhysicsShape::MakeBox(glm::vec3(1.0f, 2.0f, 3.0f), turned, glm::vec3(0.1f, 0.2f, 0.3f));
    CHECK(box.kind == PhysicsShape::Kind::Box);
    CHECK(box.centre == glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(box.orientation == turned);
    CHECK(box.halfExtent == glm::vec3(0.1f, 0.2f, 0.3f));
    const PhysicsShape capsule = PhysicsShape::MakeCapsule(glm::vec3(4.0f, 5.0f, 6.0f), turned, 0.7f, 1.9f);
    CHECK(capsule.kind == PhysicsShape::Kind::Capsule);
    CHECK(capsule.centre == glm::vec3(4.0f, 5.0f, 6.0f));
    CHECK(capsule.orientation == turned);
    CHECK_NEAR(capsule.radius, 0.7f);
    CHECK_NEAR(capsule.height, 1.9f);
    const PhysicsShape sphere = PhysicsShape::MakeSphere(glm::vec3(7.0f, 8.0f, 9.0f), 0.4f);
    CHECK(sphere.kind == PhysicsShape::Kind::Sphere);
    CHECK(sphere.centre == glm::vec3(7.0f, 8.0f, 9.0f));
    CHECK_NEAR(sphere.radius, 0.4f);

    // A unit box at the origin and a box probe turned 45 degrees about z beside it: the probe's corner reaches 0.7071 from its centre, so a
    // centre at x = 1.15 puts the corner at 0.4429, inside the box's face at 0.5; the same probe not turned spans 0.65 to 1.65 and misses.
    entt::registry registry;
    const entt::entity target = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(1.15f, 0.0f, 0.0f), turned, glm::vec3(0.5f)), found, QueryFilter{});
    CHECK(contains(found, target));
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(1.15f, 0.0f, 0.0f), glm::mat3(1.0f), glm::vec3(0.5f)), found, QueryFilter{});
    CHECK(found.empty());
}

// OfEntity carries a capsule's and a sphere's own offset through the world matrix, as it does a box's.
void testOfEntityCarriesEveryKindsOffset() {
    entt::registry registry;
    const entt::entity capsule = makeCapsule(registry, glm::vec3(1.0f, 2.0f, 3.0f), 0.5f, 2.0f, glm::vec3(0.0f, 0.0f, glm::half_pi<float>()));
    registry.get<CapsuleColliderComponent>(capsule).center = glm::vec3(0.0f, 1.0f, 0.0f);   // along its own y: onto -x once turned
    const entt::entity sphere = makeSphere(registry, glm::vec3(4.0f, 5.0f, 6.0f), 0.5f);
    registry.get<SphereColliderComponent>(sphere).center = glm::vec3(0.0f, 0.0f, 2.0f);
    registry.get<TransformComponent>(sphere).scale = glm::vec3(2.0f);
    PhysicsShape shape;
    CHECK(PhysicsShape::OfEntity(registry, capsule, shape));
    CHECK(nearVec(shape.centre, glm::vec3(0.0f, 2.0f, 3.0f)));
    CHECK(PhysicsShape::OfEntity(registry, sphere, shape));
    CHECK(nearVec(shape.centre, glm::vec3(4.0f, 5.0f, 10.0f)));
}

// The old bodies keep their old refusals: a zero direction and a range that is not positive hit nothing (a direction that long normalises to
// a NaN), and a sphere overlap of radius 0 finds nothing even with its centre in a box.
void testTheOldBodiesKeepTheirOldRefusals() {
    entt::registry registry;
    makeBox(registry, glm::vec3(0.0f, 0.0f, -5.0f));
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(0.0f), glm::vec3(0.0f), 100.0f, old()).hit);
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(0.0f), glm::vec3(1e-9f, 0.0f, 0.0f), 100.0f, old()).hit);
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(0.0f), -kPlusZ, 0.0f, old()).hit);
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(0.0f), -kPlusZ, -2.0f, old()).hit);
    CHECK(PhysicsSystem::Raycast(registry, glm::vec3(0.0f), -kPlusZ, 100.0f, old()).hit);
    // The centre is inside the box; a radius of nothing touches nothing, as the old query always said.
    CHECK(sphereOverlaps(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.0f, old()).empty());
    CHECK(sphereOverlaps(registry, glm::vec3(0.0f, 0.0f, -5.0f), -1.0f, old()).empty());
    CHECK(!sphereOverlaps(registry, glm::vec3(0.0f, 0.0f, -5.0f), 0.1f, old()).empty());
}

// A mover that is not an entity any more has no collider to take a mask from, and asking is not an error.
void testForMoverOfNothingIsTheDefaultFilter() {
    entt::registry registry;
    const entt::entity gone = makeBox(registry, glm::vec3(0.0f));
    registry.destroy(gone);
    const QueryFilter filter = QueryFilter::ForMover(registry, gone);
    CHECK_EQ(filter.layerMask, kQueryAllLayers);
    CHECK_EQ(filter.moverLayer, uint32_t{0});
    const QueryFilter none = QueryFilter::ForMover(registry, entt::null);
    CHECK_EQ(none.layerMask, kQueryAllLayers);
    CHECK(none.ignore == entt::null);
}

// ================================================================================================
// 2b. The review and fix pass
// ================================================================================================
//
// What three reviewers found in the first version of this card, each held where it was fixed. A case here that was
// written before its fix says in its comment what the unfixed code answered.

// A unit direction from three draws taken in order.
glm::vec3 unitDirection(Lcg& rng) {
    for (;;) {
        const glm::vec3 v = rng.vec3(-1.0, 1.0, -1.0, 1.0, -1.0, 1.0);
        const float length = glm::length(v);
        if (length > 0.1f && length <= 1.0f) return v / length;
    }
}

// Terrain is the surface at the LARGEST axis scale, as the old bodies always took it, and a bound is not allowed to cut that surface off.
// A terrain scaled (1, 3, 1) lies far outside the world AABB of its own non-uniform matrix, and the exact path's pre-reject answered for the
// AABB: 3683 of 4000 vertical rays the old body hit were rejected before the surface was asked (reviewers' probe). Rays, overlaps, points and
// IsGrounded must all answer as the old bodies did, for every scale.
void testATerrainUnderAnUnevenScaleIsAnsweredAsTheOldBodiesAnsweredIt() {
    int rays = 0;
    int spheres = 0;
    int points = 0;
    for (const glm::vec3& scale : {glm::vec3(1.0f, 3.0f, 1.0f), glm::vec3(2.0f, 1.0f, 0.5f), glm::vec3(1.0f, 0.5f, 1.0f), glm::vec3(1.5f)}) {
        entt::registry registry;
        const entt::entity ground = registry.create();
        auto& transform = registry.emplace<TransformComponent>(ground);
        transform.position = glm::vec3(3.0f, -2.0f, -1.0f);
        transform.rotation = glm::vec3(0.1f, 0.6f, -0.2f);
        transform.scale = scale;
        registry.emplace<HeightfieldColliderComponent>(ground);

        Lcg rng(77);
        for (int i = 0; i < 400; ++i) {
            const glm::vec3 origin = rng.vec3(-100.0, 100.0, -10.0, 80.0, -100.0, 100.0);
            const glm::vec3 direction = unitDirection(rng);
            const PhysicsSystem::RayHit exact = PhysicsSystem::Raycast(registry, origin, direction, 400.0f);
            const PhysicsSystem::RayHit approximate = PhysicsSystem::Raycast(registry, origin, direction, 400.0f, old());
            CHECK_EQ(exact.hit, approximate.hit);
            if (exact.hit && approximate.hit) {
                CHECK_MSG(bitsOf(exact.distance) == bitsOf(approximate.distance), "the same surface, the same distance");
                ++rays;
                // A point just under what the ray hit is in the terrain (inside its slab).
                std::vector<entt::entity> found;
                PhysicsSystem::OverlapPoint(registry, exact.point - exact.normal * 0.01f, found, QueryFilter{});
                CHECK_MSG(contains(found, ground), "a point just under the surface the old ray hit");
                ++points;
                // And a sphere resting on it overlaps it, as the old sphere test said.
                const glm::vec3 centre = exact.point + exact.normal * 0.1f;
                const std::vector<entt::entity> oldSphere = sphereOverlaps(registry, centre, 0.3f, old());
                const std::vector<entt::entity> newSphere = sphereOverlaps(registry, centre, 0.3f);
                CHECK_MSG(contains(oldSphere, ground), "the old sphere test finds the terrain it rests on");
                CHECK_MSG(contains(newSphere, ground), "so does the exact one");
                ++spheres;
            }
        }
        // A foot 0.05 above the surface under a ray from above is grounded, both ways.
        const PhysicsSystem::RayHit below = PhysicsSystem::Raycast(registry, glm::vec3(3.0f, 80.0f, -1.0f), kMinusY, 400.0f, old());
        if (below.hit) {
            const glm::vec3 foot = below.point + glm::vec3(0.0f, 0.05f, 0.0f);
            CHECK(PhysicsSystem::IsGrounded(registry, foot, 0.15f, old()));
            CHECK(PhysicsSystem::IsGrounded(registry, foot, 0.15f, QueryFilter{}));
        }
    }
    CHECK_MSG(rays > 150 && spheres == rays && points == rays, "the scenes were not empty (the equalities above say nothing otherwise)");
    if (!(rays > 150 && spheres == rays && points == rays)) std::printf("  rays %d, spheres %d, points %d\n", rays, spheres, points);
}

// A round shape beyond what a float can square. A sphere or a capsule twenty billion billion units away has a squared distance past the
// largest float, and the discriminant of the quadratic was inf - inf = NaN: not less than zero, so no early out, and a NaN `t` is neither
// below zero nor above the best, so it was ACCEPTED as the nearest hit. Through the registry it shadowed every collider gathered after it
// (reviewers' probe: a sphere flung to 1e20 answered `distance = nan` and the real one at x = 5 was never reported).
void testAShapeBeyondWhatAFloatCanSquareIsAMissAndNeverANaNHit() {
    for (const float far : {2.0e19f, 1.0e20f, 1.0e25f}) {
        const RayGeometry::Hit sphere = RayGeometry::RayCapsule(glm::vec3(0.0f), kPlusX, 1.0e30f, glm::vec3(far, 0.0f, 0.0f), glm::vec3(far, 0.0f, 0.0f), 0.5f);
        CHECK_MSG(!sphere.hit || (std::isfinite(sphere.t) && sphere.t >= 0.0f), "a sphere that far is a miss or a finite hit");
        const RayGeometry::Hit capsule = RayGeometry::RayCapsule(glm::vec3(0.0f), kPlusX, 1.0e30f, glm::vec3(far, -1.0f, 0.0f), glm::vec3(far, 1.0f, 0.0f), 0.5f);
        CHECK_MSG(!capsule.hit || (std::isfinite(capsule.t) && capsule.t >= 0.0f), "so is a capsule");
        const RayGeometry::Hit behind = RayGeometry::RayCapsule(glm::vec3(far, 0.0f, 0.0f), -kPlusX, 1.0e30f, glm::vec3(0.0f), glm::vec3(0.0f), 0.5f);
        CHECK_MSG(!behind.hit || (std::isfinite(behind.t) && behind.t >= 0.0f), "and so is the ray that starts that far from the shape");
    }

    entt::registry registry;
    const entt::entity real = makeSphere(registry, glm::vec3(5.0f, 0.0f, 0.0f), 0.5f);
    const entt::entity runaway = makeSphere(registry, glm::vec3(1.0e20f, 0.0f, 0.0f), 0.5f);
    const entt::entity runawayPill = makeCapsule(registry, glm::vec3(2.0e20f, 0.0f, 0.0f), 0.5f, 2.0f);
    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(0.0f), kPlusX, kInf);
    CHECK(hit.hit);
    CHECK_MSG(hit.entity == real, "the nearby sphere is the nearest hit, whatever was flung out after it");
    CHECK_NEAR(hit.distance, 4.5f);
    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(registry, glm::vec3(0.0f), kPlusX, kInf, QueryFilter{}, all);
    CHECK(!all.empty());
    for (const PhysicsSystem::RayHit& each : all) CHECK_MSG(std::isfinite(each.distance) && std::isfinite(each.point.x), "no hit carries a NaN");
    if (!all.empty()) CHECK(all[0].entity == real);
    (void)runaway;
    (void)runawayPill;
}

// An origin within a rounding error of a capsule's surface, heading in, is a hit at distance ~0 and never a miss. The two halves of the
// test used different arithmetic - "inside" by the distance to the segment, the roots by the cylinder's and the sphere's own quadratics - so
// an origin that one called outside and the other inside was a MISS, or a hit at a point inside the capsule (reviewers' two exact cases below,
// found by a long-double oracle; about one in twenty surface origins).
void testACapsuleHitFromWithinARoundingErrorOfItsSurfaceIsNeverAMissOrAnInteriorPoint() {
    struct Case { glm::vec3 a, b; float radius; glm::vec3 origin, direction; };
    const Case cases[] = {
        {glm::vec3(0x1.9f0fe8p+0f, -0x1.1fd5dap+1f, -0x1.01995ep+2f), glm::vec3(0x1.0ea558p+2f, -0x1.21c8ccp+2f, -0x1.58bca2p+2f), 0x1.ddb18ap-2f,
         glm::vec3(0x1.286514p+1f, -0x1.81b094p+1f, -0x1.f8c594p+1f), glm::vec3(-0x1.954c16p-4f, 0x1.b2a3e8p-2f, -0x1.ccd056p-1f)},
        {glm::vec3(-0x1.289b8p+2f, 0x1.07cc86p+2f, -0x1.f388a2p+0f), glm::vec3(-0x1.4f4b34p+2f, 0x1.12a5d6p+2f, -0x1.fda972p-1f), 0x1.576144p-1f,
         glm::vec3(-0x1.33e0eap+2f, 0x1.cb4cf6p+1f, -0x1.3e6d72p+0f), glm::vec3(-0x1.b73e6ep-3f, 0x1.dbd6c6p-1f, -0x1.33a7acp-2f)},
    };
    for (const Case& c : cases) {
        const RayGeometry::Hit hit = RayGeometry::RayCapsule(c.origin, c.direction, 100.0f, c.a, c.b, c.radius);
        CHECK_MSG(hit.hit, "an origin that is inside by a few ten-millionths is a hit");
        CHECK_MSG(hit.hit && hit.t < 1.0e-4f, "at distance about zero, and not at an interior point further along");
    }

    // The same, in bulk: surface origins grown and shrunk by a few ulps, rays heading well inward.
    Lcg rng(4242);
    int checked = 0;
    int bad = 0;
    for (int i = 0; i < 20000; ++i) {
        const glm::vec3 a = rng.vec3(-5.0, 5.0, -5.0, 5.0, -5.0, 5.0);
        const glm::vec3 b = rng.vec3(-5.0, 5.0, -5.0, 5.0, -5.0, 5.0);
        const float radius = static_cast<float>(rng.range(0.1, 1.2));
        const glm::vec3 axis = b - a;
        const glm::vec3 unit = axis / glm::length(axis);
        glm::vec3 normal = unitDirection(rng);
        glm::vec3 base;
        if (rng.chance(0.5)) {
            base = a + axis * static_cast<float>(rng.unit());
            normal -= unit * glm::dot(normal, unit);   // a point of the straight section: the normal is across the axis
            if (glm::length(normal) < 0.1f) continue;
            normal = glm::normalize(normal);
        } else {
            const bool atB = rng.chance(0.5);
            base = atB ? b : a;
            if (glm::dot(normal, atB ? unit : -unit) < 0.0f) normal = -normal;   // a point of a cap: outward from the end
        }
        const float grow = static_cast<float>(rng.range(-1.0, 1.0)) * 1.0e-7f;
        const glm::vec3 origin = base + normal * (radius + grow);
        glm::vec3 direction = unitDirection(rng);
        if (glm::dot(direction, normal) > -0.3f) direction = -normal * 0.6f + direction * 0.4f;
        direction = glm::normalize(direction);
        if (glm::dot(direction, normal) > -0.3f) continue;
        ++checked;
        const RayGeometry::Hit hit = RayGeometry::RayCapsule(origin, direction, 100.0f, a, b, radius);
        if (!hit.hit || hit.t > 2.0e-5f) ++bad;
    }
    CHECK(checked > 15000);
    CHECK_MSG(bad == 0, "no surface origin of 20000 misses or comes back at an interior point");
    if (bad != 0) std::printf("  %d of %d surface origins answered wrongly\n", bad, checked);
}

// The roots of a round shape were found as -b - sqrt(b*b - c) with c = |offset|^2 - r^2, which at a range of a thousand times the radius
// is the difference of two numbers a float cannot tell apart: a ray aimed well inside a sphere of radius 0.1 from 1000 units away missed 18
// times in 100, and the hits that did come back were up to half a unit out (reviewers' measurement; the old sphere test had the same
// cancellation). The discriminant now comes from the perpendicular distance of the line from the shape's axis.
void testARayFromAFarStillFindsARoundShapeItClearlyHitsAndPutsTheHitWhereItIs() {
    Lcg rng(909);
    int missed = 0;
    int tried = 0;
    double worst = 0.0;
    for (const double range : {100.0, 1000.0, 4000.0}) {
        for (int i = 0; i < 400; ++i) {
            const double radius = 0.1;
            const glm::vec3 centre = rng.vec3(-3.0, 3.0, -3.0, 3.0, -3.0, 3.0);
            glm::vec3 side = unitDirection(rng);
            const glm::vec3 toward = unitDirection(rng);
            side -= toward * glm::dot(side, toward);
            if (glm::length(side) < 0.2f) continue;
            side = glm::normalize(side);
            const glm::vec3 origin = centre - toward * static_cast<float>(range) + side * static_cast<float>(radius * rng.range(0.0, 0.9));
            const glm::vec3 direction = glm::normalize(centre - origin);

            // The truth, in double, for the floats the engine was actually handed.
            const glm::dvec3 offset = glm::dvec3(origin) - glm::dvec3(centre);
            // The direction the engine is handed is a float and not exactly unit; the line it describes is the one in the truth.
            const glm::dvec3 d = glm::normalize(glm::dvec3(direction));
            const double b = glm::dot(offset, d);
            const double h2 = glm::dot(offset, offset) - b * b;
            const double disc = radius * radius - h2;
            if (!(disc > 0.01 * radius * radius)) continue;   // the double oracle agrees it is a clear hit
            const double truth = -b - std::sqrt(disc);

            ++tried;
            const RayGeometry::Hit sphere = RayGeometry::RayCapsule(origin, direction, 1.0e5f, centre, centre, static_cast<float>(radius));
            if (!sphere.hit) { ++missed; continue; }
            worst = std::max(worst, std::fabs(static_cast<double>(sphere.t) - truth));
        }
    }
    CHECK(tried > 800);
    CHECK_MSG(missed == 0, "a ray aimed well inside the sphere hits it, from any range");
    CHECK_MSG(worst < 2.0e-3, "and the hit is where the sphere is");
    if (missed != 0 || worst >= 2.0e-3) std::printf("  %d of %d clear hits missed; worst error %g\n", missed, tried, worst);

    // A capsule on its side, from a long way off, the ray across it.
    int pillMissed = 0;
    int pillTried = 0;
    for (const double range : {100.0, 1000.0, 4000.0}) {
        for (int i = 0; i < 200; ++i) {
            const double radius = 0.1;
            const glm::vec3 a(-1.0f, 0.0f, 0.0f);
            const glm::vec3 b(1.0f, 0.0f, 0.0f);
            const glm::vec3 aim(static_cast<float>(rng.range(-0.8, 0.8)), 0.0f, 0.0f);
            const glm::vec3 origin = aim + glm::vec3(0.0f, static_cast<float>(radius * rng.range(-0.9, 0.9)), static_cast<float>(range));
            const glm::vec3 direction = glm::normalize(aim - origin);
            ++pillTried;
            const RayGeometry::Hit hit = RayGeometry::RayCapsule(origin, direction, 1.0e5f, a, b, static_cast<float>(radius));
            if (!hit.hit) ++pillMissed;
        }
    }
    CHECK_MSG(pillMissed == 0, "and a capsule on its side");
    if (pillMissed != 0) std::printf("  %d of %d capsule rays missed\n", pillMissed, pillTried);
}

// OverlapSphere with an infinite radius found nothing since S3 (the probe refuses a non-finite radius), where the old signature found
// everything (`radius <= 0` was its only refusal, and inf * inf is inf). +infinity is an unbounded sphere as it is an unbounded ray; a NaN
// radius and -infinity are still nothing.
void testAnOverlapSphereOfInfiniteRadiusFindsEverythingAsItDid() {
    entt::registry registry;
    makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
    makeSphere(registry, glm::vec3(1000.0f, 0.0f, 0.0f), 1.0f);
    makeCapsule(registry, glm::vec3(0.0f, -500.0f, 0.0f), 0.5f, 2.0f);
    makeBox(registry, glm::vec3(0.0f, 0.0f, 1.0e6f), glm::vec3(1.0f));
    CHECK_EQ(sphereOverlaps(registry, glm::vec3(0.0f), kInf).size(), size_t{4});
    CHECK_EQ(sphereOverlaps(registry, glm::vec3(0.0f), kInf, old()).size(), size_t{4});
    CHECK_EQ(sphereOverlaps(registry, glm::vec3(0.0f), 1.0e30f).size(), size_t{4});
    CHECK(sphereOverlaps(registry, glm::vec3(0.0f), -kInf).empty());
    CHECK(sphereOverlaps(registry, glm::vec3(0.0f), kNaN).empty());
    CHECK(sphereOverlaps(registry, glm::vec3(kNaN, 0.0f, 0.0f), kInf).empty());
    // A shape probe is as strict as it was: a non-finite radius there is a probe nobody can ask about.
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f), kInf), found, QueryFilter{});
    CHECK(found.empty());
}

// A mover on layer 0 collides with nothing: the solver pairs two bodies only when each one's collidesWith meets the other's layer, and
// nothing meets layer 0. ForMover wrote moverLayer = 0, which the filter reads as "no restriction", so the filter of a body that touches
// nothing saw everything.
void testAMoverOnLayerZeroSeesNothing() {
    entt::registry registry;
    const entt::entity mover = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
    {
        auto& collider = registry.get<BoxColliderComponent>(mover);
        collider.layer = 0u;
        collider.collidesWith = kQueryAllLayers;
    }
    makeBox(registry, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(1.0f));
    const QueryFilter filter = QueryFilter::ForMover(registry, mover);
    CHECK(filter.ignore == mover);
    CHECK_MSG(!PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 0.0f, 0.0f), kPlusX, 100.0f, filter).hit, "a ray from a body that collides with nothing hits nothing");
    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(registry, glm::vec3(0.0f), kPlusX, 100.0f, filter, all);
    CHECK(all.empty());
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(5.0f, 0.0f, 0.0f), 2.0f), found, filter);
    CHECK(found.empty());

    // And the same body on layer 1 sees what the solver would let it touch.
    registry.get<BoxColliderComponent>(mover).layer = 1u;
    CHECK(PhysicsSystem::Raycast(registry, glm::vec3(0.0f), kPlusX, 100.0f, QueryFilter::ForMover(registry, mover)).hit);
}

// A box probe with no thickness, or less than a ten-thousandth of a unit of it, found a box and a capsule and a sphere and never a hull:
// CollisionHull::MakeInstance refuses a basis whose determinant is under 1e-12, so the probe could not be placed as a hull and the hull
// branch skipped it. (This case used to say a flat probe finds nothing against a hull, which pinned the hole and not the rule.) A box probe's
// half extents are now held to at least 1e-4 on every axis, for every kind of collider alike.
void testAFlatOrTinyBoxProbeFindsAHullAsItFindsABox() {
    const std::string triangle = writePrism("triangle", kTriangle, 2.0f);
    entt::registry registry;
    const entt::entity hull = makeHull(registry, triangle, glm::vec3(0.0f));
    const entt::entity box = makeBox(registry, glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(2.0f));

    const auto count = [&](const glm::vec3& centre, const glm::vec3& half, entt::entity wanted) {
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(centre, glm::mat3(1.0f), half), found, QueryFilter{});
        return contains(found, wanted) ? 1 : 0;
    };
    // The triangle's far corner is (1, 1): inside it, at (0.5, 0, 0), a plate and a speck.
    CHECK_EQ(count(glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 1.0f), hull), 1);
    CHECK_EQ(count(glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.2f, 1.0f, 1.0f), hull), 1);
    CHECK_EQ(count(glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(1.0e-6f), hull), 1);
    CHECK_EQ(count(glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(5.0e-5f), hull), 1);
    CHECK_EQ(count(glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.0f), hull), 1);
    // The same probes find the box collider, which never had the hole.
    CHECK_EQ(count(glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 1.0f), box), 1);
    CHECK_EQ(count(glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(1.0e-6f), box), 1);
    // And a plate that is nowhere near either finds nothing: the floor grows a probe by a tenth of a millimetre, not by a unit.
    CHECK_EQ(count(glm::vec3(0.5f, 5.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f), hull), 0);
    CHECK_EQ(count(glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 1.0f), hull), 0);
    // A negative extent is still no probe.
    CHECK_EQ(count(glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(-0.1f, 1.0f, 1.0f), hull), 0);
    CHECK_EQ(count(glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(1.0f, -1.0e-9f, 1.0f), box), 0);
}

// A box collider with a negative size, and a sphere or a capsule with a negative radius, are empty to a ray and to a point and to a small
// probe, and a big enough probe used to find them anyway: the narrowphase adds the radii and the extents, so a negative one was the same
// as a small positive one that happened to be nearby. One rule: a collider that is not a solid is not there, for every query.
void testAnInvalidColliderIsEmptyToOverlapsAsToRays() {
    entt::registry registry;
    const entt::entity negativeBox = makeBox(registry, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(-2.0f, 2.0f, 2.0f));
    const entt::entity negativeSphere = makeSphere(registry, glm::vec3(10.0f, 0.0f, 0.0f), -1.0f);
    const entt::entity negativeCapsule = makeCapsule(registry, glm::vec3(20.0f, 0.0f, 0.0f), -0.5f, 2.0f);
    const entt::entity flatPlate = makeBox(registry, glm::vec3(30.0f, 0.0f, 0.0f), glm::vec3(2.0f, 0.0f, 2.0f));
    const entt::entity good = makeBox(registry, glm::vec3(40.0f, 0.0f, 0.0f), glm::vec3(2.0f));

    for (const float x : {0.0f, 10.0f, 20.0f}) {
        CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(x, 0.0f, -5.0f), kPlusZ, 100.0f).hit);
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapPoint(registry, glm::vec3(x, 0.0f, 0.0f), found, QueryFilter{});
        CHECK(found.empty());
        found.clear();
        PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(x, 0.0f, 0.0f), 0.1f), found, QueryFilter{});
        CHECK(found.empty());
        found.clear();
        PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(x, 0.0f, 0.0f), 3.0f), found, QueryFilter{});
        CHECK_MSG(!contains(found, negativeBox) && !contains(found, negativeSphere) && !contains(found, negativeCapsule),
                  "a probe big enough to reach what a negative size would have been does not find it");
        found.clear();
        PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(glm::vec3(x, 0.0f, 0.0f), glm::mat3(1.0f), glm::vec3(3.0f)), found, QueryFilter{});
        CHECK(!contains(found, negativeBox) && !contains(found, negativeSphere) && !contains(found, negativeCapsule));
    }
    // A plate (zero thickness) is a solid, as it always was: a ray from above hits it and a big probe finds it.
    CHECK(PhysicsSystem::Raycast(registry, glm::vec3(30.0f, 5.0f, 0.0f), kMinusY, 100.0f).hit);
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(30.0f, 0.0f, 0.0f), 0.5f), found, QueryFilter{});
    CHECK(contains(found, flatPlate));
    found.clear();
    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(40.0f, 0.0f, 0.0f), 0.5f), found, QueryFilter{});
    CHECK(contains(found, good));
}

// A capsule whose straight section is a few millimetres long is a capsule, and a point near its far end is in it. The point test asked
// CollisionSAT::ClosestPointOnSegment, which calls any segment under 1e-5 SQUARED length (3.2 mm) a point at its first end, so the far end
// of such a capsule was missing by up to 1.6 mm.
void testAPointInTheFarEndOfAVeryShortCapsuleIsInIt() {
    entt::registry registry;
    // radius 2 mm, total height 2 * (1 mm + 2 mm): a straight section of 2 mm along y.
    const entt::entity pill = makeCapsule(registry, glm::vec3(0.0f), 0.002f, 0.006f);
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, 0.0029f, 0.0f), found, QueryFilter{});
    CHECK_MSG(contains(found, pill), "1.9 mm from the top end of the segment, inside the 2 mm radius");
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, -0.0029f, 0.0f), found, QueryFilter{});
    CHECK_MSG(contains(found, pill), "and from the bottom");
    found.clear();
    PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f, 0.0031f, 0.0f), found, QueryFilter{});
    CHECK_MSG(found.empty(), "past the cap is out");
}

// Axis-aligned faces: a box probe against a prism hull whose faces are parallel to it, which the SAT reports as colliding and the clipper
// then finds no points for (CollideHullHull returns colliding with pointCount 0 when the reference face's clip leaves nothing). The
// probe was dropped as no overlap: 2833 of the 93312 axis-aligned pairs a grid of boxes made with a triangular prism. The pair asked the
// other way round finds its points.
void testAnAxisAlignedBoxProbeAgainstAPrismIsNotDroppedForWantOfContactPoints() {
    const std::string triangle = writePrism("triangle", kTriangle, 2.0f);
    entt::registry registry;
    const entt::entity hull = makeHull(registry, triangle, glm::vec3(0.0f));
    int overlapping = 0;
    int found = 0;
    int dropped = 0;
    // The box probe spans [cx-hx, cx+hx] x [cy-hy, cy+hy] x [cz-hz, cz+hz]; the triangle is x >= y, x <= 1, y >= -1, |z| <= 1. A probe
    // overlaps it when some point of both exists, which for these grid values is when the probe's lowest y-x corner reaches the wedge.
    for (int ix = -12; ix <= 12; ++ix) {
        for (int iy = -12; iy <= 12; ++iy) {
            for (int iz = -4; iz <= 4; ++iz) {
                for (int sx = 1; sx <= 6; ++sx) {
                    const glm::vec3 centre(static_cast<float>(ix) * 0.25f, static_cast<float>(iy) * 0.25f, static_cast<float>(iz) * 0.25f);
                    const glm::vec3 half(static_cast<float>(sx) * 0.25f, 0.25f, 0.5f);
                    // A hand-made truth with margin: the probe's x range reaches x >= y somewhere with more than 0.01 to spare, and the other
                    // slabs overlap by more than 0.01.
                    const float xLo = std::max(centre.x - half.x, -1.0f);
                    const float xHi = std::min(centre.x + half.x, 1.0f);
                    const float yLo = std::max(centre.y - half.y, -1.0f);
                    const float yHi = std::min(centre.y + half.y, 1.0f);
                    const float zLo = std::max(centre.z - half.z, -1.0f);
                    const float zHi = std::min(centre.z + half.z, 1.0f);
                    if (!(xHi - xLo > 0.01f && yHi - yLo > 0.01f && zHi - zLo > 0.01f)) continue;
                    // the wedge x >= y meets the rectangle [xLo,xHi] x [yLo,yHi] with an area, not a corner, when the rectangle's top-left reaches it
                    if (!(xHi - yLo > 0.01f)) continue;
                    ++overlapping;
                    std::vector<entt::entity> list;
                    PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(centre, glm::mat3(1.0f), half), list, QueryFilter{});
                    if (contains(list, hull)) ++found; else ++dropped;
                }
            }
        }
    }
    CHECK(overlapping > 3000);
    CHECK_MSG(dropped == 0, "every box that truly overlaps the prism is found");
    if (dropped != 0) std::printf("  %d of %d overlapping axis-aligned boxes were dropped\n", dropped, overlapping);
    CHECK_EQ(found, overlapping);

    // And the way out it reports is a unit vector that moves the probe off the hull, with a depth that is not negative.
    std::vector<PhysicsSystem::OverlapHit> hits;
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeBox(glm::vec3(-0.25f, 0.75f, -0.75f), glm::mat3(1.0f), glm::vec3(1.5f, 0.25f, 0.5f)), hits, QueryFilter{});
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK_NEAR(glm::length(hits[0].normal), 1.0f);
        CHECK(hits[0].depth >= 0.0f);
    }
}

// Three behaviours the documentation states and no case held (found by mutation: a build with each one broken passed every suite).
void testRaycastAllAndIsGroundedHonourWhatTheyDocument() {
    // RaycastAll with approximateShapes answers with the OLD shape tests: the diamond is its bounding box.
    entt::registry diamond;
    const entt::entity rotated = makeBox(diamond, glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(0.0f, 0.0f, glm::quarter_pi<float>()));
    std::vector<PhysicsSystem::RayHit> hits;
    PhysicsSystem::RaycastAll(diamond, glm::vec3(-5.0f, 0.69f, 0.0f), kPlusX, 100.0f, old(), hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) {
        CHECK(hits[0].entity == rotated);
        CHECK_NEAR(hits[0].distance, 5.0f - std::sqrt(0.5f));   // the bounding box's face, not the diamond's edge
    }
    hits.clear();
    PhysicsSystem::RaycastAll(diamond, glm::vec3(-5.0f, 0.69f, 0.0f), kPlusX, 100.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) CHECK_NEAR(hits[0].distance, 5.0f - (std::sqrt(0.5f) - 0.69f));   // the diamond's own edge

    // With the old shapes a collider at NaN is still hit at distance 0, by RaycastAll as by Raycast: the switch is faithful on both.
    entt::registry stale;
    const entt::entity broken = makeBox(stale, glm::vec3(0.0f), glm::vec3(1.0f));
    stale.get<TransformComponent>(broken).position.x = kNaN;
    const entt::entity sound = makeBox(stale, glm::vec3(0.0f, 0.0f, -6.0f), glm::vec3(1.0f));
    hits.clear();
    PhysicsSystem::RaycastAll(stale, glm::vec3(0.0f), -kPlusZ, 100.0f, old(), hits);
    CHECK(!hits.empty());
    if (!hits.empty()) {
        CHECK(hits[0].entity == broken);
        CHECK_NEAR(hits[0].distance, 0.0f);
    }
    hits.clear();
    PhysicsSystem::RaycastAll(stale, glm::vec3(0.0f), -kPlusZ, 100.0f, QueryFilter{}, hits);
    CHECK_EQ(hits.size(), size_t{1});
    if (hits.size() == 1) CHECK(hits[0].entity == sound);

    // IsGrounded's filter overload honours includeTriggers: a trigger under the foot is ground to a filter that asks for it, and nothing to the
    // old signature and to a filter that does not.
    entt::registry pad;
    const entt::entity trigger = makeBox(pad, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(4.0f, 1.0f, 4.0f));
    pad.get<BoxColliderComponent>(trigger).isTrigger = true;
    const glm::vec3 foot(0.0f, 0.05f, 0.0f);
    CHECK(!PhysicsSystem::IsGrounded(pad, foot, 0.2f));
    CHECK(!PhysicsSystem::IsGrounded(pad, foot, 0.2f, QueryFilter{}));
    CHECK(PhysicsSystem::IsGrounded(pad, foot, 0.2f, withTriggers()));
    CHECK(PhysicsSystem::IsGrounded(pad, foot, 0.2f, [] { QueryFilter f; f.includeTriggers = true; f.approximateShapes = true; return f; }()));

    // The world ground plane is closed: a foot whose reach ends exactly on it is standing on it.
    entt::registry plane;
    PhysicsSettings settings;
    settings.hasGroundPlane = true;
    settings.groundPlaneY = 0.0f;
    plane.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    CHECK(PhysicsSystem::IsGrounded(plane, glm::vec3(0.0f, 0.25f, 0.0f), 0.25f));
    CHECK(!PhysicsSystem::IsGrounded(plane, glm::vec3(0.0f, 0.2501f, 0.0f), 0.25f));
}

// The ray's early-out against a collider's bound is grown by 1e-4 so that rounding in the slab cannot reject a ray the exact test would have hit.
// Held in both directions: a ray that grazes a rotated box's corner, a few ulps either side of where the bound's own edge is, is answered by the
// exact test and not by the bound (so the bound is a superset of the shape, to the last bit), and a ray 5e-5 outside the shape is still a miss.
void testTheBoundOfAColliderNeverRejectsARayTheExactTestAccepts() {
    entt::registry registry;
    const entt::entity diamond = makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(0.0f, 0.0f, glm::quarter_pi<float>()));
    PhysicsShape placed;
    CHECK(PhysicsShape::OfEntity(registry, diamond, placed));
    const glm::vec3 half = placed.halfExtent;
    int graze = 0;
    // Down the y axis at x = the diamond's corner (+ a number of ulps): the corner is where the world AABB's own edge is, to rounding.
    float x = half.x * 0.0f + std::sqrt(0.5f);
    for (int i = 0; i < 40; ++i) x = std::nextafter(x, 0.0f);
    for (int i = 0; i < 80; ++i) {
        x = std::nextafter(x, 2.0f);
        const glm::vec3 origin(x, 5.0f, 0.0f);
        const RayGeometry::Hit direct = RayGeometry::RayObb(origin, kMinusY, 100.0f, placed.centre, placed.orientation, placed.halfExtent);
        const PhysicsSystem::RayHit through = PhysicsSystem::Raycast(registry, origin, kMinusY, 100.0f);
        CHECK_MSG(!direct.hit || through.hit, "the registry's answer is the exact test's, to the last ulp");
        if (direct.hit) ++graze;
    }
    CHECK(graze > 0);
    // A ray 5e-5 off the corner is outside, exactly as the exact test says, not pulled in by the bound's margin.
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(std::sqrt(0.5f) + 5.0e-5f, 5.0f, 0.0f), kMinusY, 100.0f).hit);
    CHECK(PhysicsSystem::Raycast(registry, glm::vec3(std::sqrt(0.5f) - 5.0e-5f, 5.0f, 0.0f), kMinusY, 100.0f).hit);
}

// ================================================================================================
// 3. The oracle
// ================================================================================================
//
// Written from the DEFINITION of each shape, in double, and sharing no code with the engine: not
// CollisionSAT, not RayGeometry, not CollisionHull, not the placement in PhysicsQueries.cpp. It knows
// only the engine's CONVENTIONS, which are the specification: Euler angles compose as Rx * Ry * Rz,
// a collider's `center` is carried by the whole world matrix, a capsule is a segment along the local y
// axis whose height is TOTAL (and is a sphere when shorter than its diameter), and an entity with
// several colliders is the first of box, capsule, sphere.
//
// Every shape is convex, so every question about one is the question of a convex function:
//   f(p) <= 0   <=>   p is in the shape
//   box      f = max(|q_i| - half_i),  q the point in the box's own frame
//   capsule  f = distance to the segment - radius
//   prism    f = max over its face planes of (n . p - h)
// Along a ray f is convex in the distance, so the first point inside is found by ternary search for
// the bottom of the bowl and then bisection - an algorithm with nothing in common with a slab test, a
// quadratic or a clip. Overlap between two shapes is the GJK distance between their cores.
namespace oracle {

using V3 = glm::dvec3;
using M3 = glm::dmat3;

constexpr double kMargin = 2e-3;       // the sandwich: shapes grown and shrunk by this much (a world distance)
constexpr double kTolerance = 3e-4;    // what float arithmetic may add to a distance on top of that

M3 rotationOf(const glm::vec3& euler) {
    const double cx = std::cos(euler.x), sx = std::sin(euler.x);
    const double cy = std::cos(euler.y), sy = std::sin(euler.y);
    const double cz = std::cos(euler.z), sz = std::sin(euler.z);
    const M3 rx(V3(1, 0, 0), V3(0, cx, sx), V3(0, -sx, cx));
    const M3 ry(V3(cy, 0, -sy), V3(0, 1, 0), V3(sy, 0, cy));
    const M3 rz(V3(cz, sz, 0), V3(-sz, cz, 0), V3(0, 0, 1));
    return rx * ry * rz;
}

// ---- GJK: the distance between the convex hulls of two point sets ---------------------------------

V3 supportOf(const std::vector<V3>& points, const V3& direction) {
    size_t best = 0;
    double bestDot = glm::dot(points[0], direction);
    for (size_t i = 1; i < points.size(); ++i) {
        const double d = glm::dot(points[i], direction);
        if (d > bestDot) { bestDot = d; best = i; }
    }
    return points[best];
}

// The point of the convex hull of `simplex` (at most four points) nearest the origin, with the subset
// of the points that carries it left in `kept`. Every subset is tried: the weights that minimise the
// distance to the origin on its affine hull come from one small linear system, and the answer is the
// nearest of those whose weights are all non-negative.
V3 nearestToOrigin(const std::vector<V3>& simplex, std::vector<V3>& kept, bool& containsOrigin) {
    const size_t n = simplex.size();
    double bestSquared = std::numeric_limits<double>::infinity();
    V3 best(0.0);
    std::vector<V3> bestKept;
    containsOrigin = false;

    for (unsigned mask = 1; mask < (1u << n); ++mask) {
        std::vector<V3> pts;
        for (size_t i = 0; i < n; ++i) if (mask & (1u << i)) pts.push_back(simplex[i]);
        const size_t m = pts.size();

        // [ G 1 ; 1^T 0 ] [ lambda ; mu ] = [ 0 ; 1 ]
        double a[5][6] = {};
        for (size_t i = 0; i < m; ++i) {
            for (size_t j = 0; j < m; ++j) a[i][j] = glm::dot(pts[i], pts[j]);
            a[i][m] = 1.0;
            a[m][i] = 1.0;
        }
        a[m][m + 1] = 1.0;
        const size_t size = m + 1;
        bool singular = false;
        for (size_t col = 0; col < size && !singular; ++col) {
            size_t pivot = col;
            for (size_t row = col + 1; row < size; ++row) if (std::fabs(a[row][col]) > std::fabs(a[pivot][col])) pivot = row;
            if (std::fabs(a[pivot][col]) < 1e-12) { singular = true; break; }
            for (size_t k = 0; k <= size; ++k) std::swap(a[col][k], a[pivot][k]);
            for (size_t row = 0; row < size; ++row) {
                if (row == col) continue;
                const double factor = a[row][col] / a[col][col];
                for (size_t k = col; k <= size; ++k) a[row][k] -= factor * a[col][k];
            }
        }
        if (singular) continue;

        bool valid = true;
        V3 point(0.0);
        for (size_t i = 0; i < m; ++i) {
            const double weight = a[i][m + 1] / a[i][i];
            if (weight < -1e-12) { valid = false; break; }
            point += pts[i] * weight;
        }
        if (!valid) continue;
        const double squared = glm::dot(point, point);
        if (squared < bestSquared) {
            bestSquared = squared;
            best = point;
            bestKept = pts;
            if (m == 4) containsOrigin = true;
        }
    }
    if (bestKept.empty()) { bestKept.push_back(simplex[0]); best = simplex[0]; }
    // `containsOrigin` is only meaningful when the winning subset was the whole tetrahedron.
    if (bestKept.size() != 4) containsOrigin = false;
    kept = bestKept;
    return best;
}

double gjkDistance(const std::vector<V3>& a, const std::vector<V3>& b) {
    std::vector<V3> simplex;
    V3 v = a[0] - b[0];
    simplex.push_back(v);
    for (int iteration = 0; iteration < 256; ++iteration) {
        const double vv = glm::dot(v, v);
        if (vv < 1e-24) return 0.0;
        const V3 w = supportOf(a, -v) - supportOf(b, v);
        if (vv - glm::dot(v, w) <= 1e-12 * vv) break;
        bool repeated = false;
        for (const V3& s : simplex) if (glm::dot(s - w, s - w) < 1e-24) repeated = true;
        if (repeated) break;
        simplex.push_back(w);
        std::vector<V3> kept;
        bool inside = false;
        v = nearestToOrigin(simplex, kept, inside);
        if (inside) return 0.0;
        simplex = kept;
    }
    return glm::length(v);
}

// ---- What a collider is ---------------------------------------------------------------------------

struct Obj {
    entt::entity entity{entt::null};
    int group{0};                 // the gather group: 0 box, 1 capsule, 2 sphere, 3 hull
    bool trigger{false};
    uint32_t layer{1}, collidesWith{~0u};

    // Box: its own frame.
    V3 centre{0.0};
    M3 axes{1.0};
    V3 half{0.5};

    // Capsule and sphere: the segment's ends (equal for a sphere) and the radius.
    V3 a{0.0}, b{0.0};
    double radius{0.0};

    // Prism: its world vertices and face planes (unit normal, offset), and how it was made, for shrinking it.
    std::vector<V3> verts;
    std::vector<glm::dvec4> planes;
    std::vector<glm::dvec2> ring;
    double depth{1.0};
    M3 linear{1.0};
    V3 translation{0.0};
    double maxScale{1.0};
};

double distanceToSegment(const V3& p, const V3& a, const V3& b) {
    const V3 ab = b - a;
    const double length2 = glm::dot(ab, ab);
    const double t = length2 > 0.0 ? std::min(std::max(glm::dot(p - a, ab) / length2, 0.0), 1.0) : 0.0;
    return glm::length(p - (a + ab * t));
}

// Negative or zero inside.
double fOf(const Obj& o, const V3& p) {
    switch (o.group) {
    case 0: {
        const V3 q = glm::transpose(o.axes) * (p - o.centre);
        return std::max({std::fabs(q.x) - o.half.x, std::fabs(q.y) - o.half.y, std::fabs(q.z) - o.half.z});
    }
    case 1:
    case 2:
        return distanceToSegment(p, o.a, o.b) - o.radius;
    default: {
        double worst = -std::numeric_limits<double>::infinity();
        for (const glm::dvec4& plane : o.planes) worst = std::max(worst, glm::dot(V3(plane), p) - plane.w);
        return worst;
    }
    }
}

// The smallest t in [0, maxT] with f(origin + t * direction) <= level, if there is one.
bool firstEntry(const Obj& o, const V3& origin, const V3& direction, double maxT, double level, double& out) {
    const auto g = [&](double t) { return fOf(o, origin + direction * t) - level; };
    if (g(0.0) <= 0.0) { out = 0.0; return true; }
    double lo = 0.0, hi = maxT;
    for (int i = 0; i < 100; ++i) {
        const double m1 = lo + (hi - lo) / 3.0;
        const double m2 = hi - (hi - lo) / 3.0;
        if (g(m1) < g(m2)) hi = m2; else lo = m1;
    }
    const double bottom = 0.5 * (lo + hi);
    if (g(bottom) > 0.0) return false;
    lo = 0.0;
    hi = bottom;
    for (int i = 0; i < 100; ++i) {
        const double mid = 0.5 * (lo + hi);
        if (g(mid) <= 0.0) hi = mid; else lo = mid;
    }
    out = hi;
    return true;
}

// ---- Shapes as point sets, for GJK ------------------------------------------------------------------

struct Core {
    std::vector<V3> points;
    double radius{0.0};
};

std::vector<V3> boxCorners(const V3& centre, const M3& axes, const V3& half) {
    std::vector<V3> out;
    for (int i = 0; i < 8; ++i) {
        out.push_back(centre + axes[0] * ((i & 1) ? half.x : -half.x) + axes[1] * ((i & 2) ? half.y : -half.y) +
                      axes[2] * ((i & 4) ? half.z : -half.z));
    }
    return out;
}

// The polygon moved inward by `amount` along every edge's normal: each corner is where two moved edges meet.
std::vector<glm::dvec2> shrunkRing(const std::vector<glm::dvec2>& ring, double amount) {
    const size_t n = ring.size();
    std::vector<glm::dvec2> out;
    for (size_t i = 0; i < n; ++i) {
        const glm::dvec2 p0 = ring[(i + n - 1) % n], p1 = ring[i], p2 = ring[(i + 1) % n];
        const glm::dvec2 e0 = glm::normalize(p1 - p0), e1 = glm::normalize(p2 - p1);
        const glm::dvec2 n0(-e0.y, e0.x), n1(-e1.y, e1.x);   // inward for a counter-clockwise ring
        // The point q with (q - p1) . n0 = amount and (q - p1) . n1 = amount.
        const double det = n0.x * n1.y - n0.y * n1.x;
        out.push_back(p1 + glm::dvec2((amount * n1.y - amount * n0.y) / det, (n0.x * amount - n1.x * amount) / det));
    }
    return out;
}

std::vector<V3> prismPoints(const Obj& o, double shrink) {
    const double local = shrink / o.maxScale;
    const std::vector<glm::dvec2> ring = shrink > 0.0 ? shrunkRing(o.ring, local) : o.ring;
    const double half = o.depth * 0.5 - (shrink > 0.0 ? local : 0.0);
    std::vector<V3> out;
    for (const double z : {half, -half}) {
        for (const glm::dvec2& p : ring) out.push_back(o.translation + o.linear * V3(p.x, p.y, z));
    }
    return out;
}

Core coreOf(const Obj& o, double shrink) {
    Core core;
    switch (o.group) {
    case 0: core.points = boxCorners(o.centre, o.axes, o.half - V3(shrink)); break;
    case 1:
    case 2:
        core.points.push_back(o.a);
        if (glm::dot(o.b - o.a, o.b - o.a) > 0.0) core.points.push_back(o.b);
        core.radius = o.radius - shrink;
        break;
    default: core.points = prismPoints(o, shrink); break;
    }
    return core;
}

// Whether two shapes (as cores) meet, the first grown by `grow`.
bool coresMeet(const Core& x, const Core& y, double grow) {
    return gjkDistance(x.points, y.points) <= x.radius + y.radius + grow;
}

bool overlapOuter(const Obj& probe, const Obj& target) {
    return coresMeet(coreOf(probe, 0.0), coreOf(target, 0.0), kMargin);
}
bool overlapInner(const Obj& probe, const Obj& target) {
    return coresMeet(coreOf(probe, kMargin), coreOf(target, kMargin), 1e-9);
}

// ---- Scenes -----------------------------------------------------------------------------------------

struct Spec {
    int kind{0};                  // 0 box, 1 capsule, 2 sphere, 3 prism
    int ring{0};                  // which prism
    glm::vec3 position{0.0f}, rotation{0.0f}, scale{1.0f};
    glm::vec3 size{1.0f}, center{0.0f};
    float radius{0.5f}, height{2.0f};
    bool trigger{false};
    uint32_t layer{1u}, collidesWith{~0u};
    bool parented{false};
    glm::vec3 parentPosition{0.0f}, parentRotation{0.0f};
    float parentScale{1.0f};
    bool alsoCapsule{false}, alsoSphere{false};   // extra collider components the precedence must ignore
};

const std::vector<glm::vec2>& ringOf(int which) {
    static const std::vector<glm::vec2> pentagon = {{1.0f, 0.0f}, {0.31f, 0.95f}, {-0.81f, 0.59f}, {-0.81f, -0.59f}, {0.31f, -0.95f}};
    switch (which) {
    case 0: return kTriangle;
    case 1: return kChamfered;
    default: return pentagon;
    }
}

Spec randomSpec(Lcg& rng, int kind) {
    Spec s;
    s.kind = kind;
    s.position = rng.vec3(-5.0, 5.0, -3.0, 3.0, -5.0, 5.0);
    s.rotation = rng.vec3(-3.1, 3.1, -3.1, 3.1, -3.1, 3.1);
    if (rng.chance(0.25)) s.rotation = glm::vec3(0.0f);   // some are not turned at all
    const float uniform = static_cast<float>(rng.range(0.8, 1.3));
    switch (kind) {
    case 0:
        s.size = rng.vec3(0.5, 2.0, 0.5, 2.0, 0.5, 2.0);
        s.scale = rng.vec3(0.7, 1.6, 0.7, 1.6, 0.7, 1.6);
        break;
    case 1:
        s.radius = static_cast<float>(rng.range(0.25, 0.7));
        s.height = rng.chance(0.15) ? static_cast<float>(rng.range(0.5, 1.2)) : static_cast<float>(rng.range(1.0, 2.6));
        s.scale = glm::vec3(uniform);
        break;
    case 2:
        // A sphere's radius is the largest of its three scales, so the oracle can take an uneven one.
        s.radius = static_cast<float>(rng.range(0.3, 1.0));
        s.scale = rng.chance(0.5) ? glm::vec3(uniform) : rng.vec3(0.8, 1.4, 0.8, 1.4, 0.8, 1.4);
        break;
    default:
        s.ring = rng.integer(0, 2);
        s.scale = rng.vec3(0.8, 1.6, 0.8, 1.6, 0.8, 1.6);
        break;
    }
    if (kind != 3 && rng.chance(0.3)) {
        s.center = rng.vec3(-0.5, 0.5, -0.5, 0.5, -0.5, 0.5);
    }
    s.trigger = rng.chance(0.2);
    const uint32_t layers[] = {1u, 1u, 2u, 4u};
    s.layer = layers[rng.integer(0, 3)];
    const uint32_t masks[] = {~0u, ~0u, 1u | 2u, 4u | 1u};
    s.collidesWith = masks[rng.integer(0, 3)];
    if (rng.chance(0.25)) {
        s.parented = true;
        s.parentPosition = rng.vec3(-2.0, 2.0, -1.0, 1.0, -2.0, 2.0);
        s.parentRotation = rng.vec3(-3.1, 3.1, -3.1, 3.1, -3.1, 3.1);
        s.parentScale = static_cast<float>(rng.range(0.7, 1.4));
    }
    if (kind == 0 && rng.chance(0.15)) (rng.chance(0.5) ? s.alsoCapsule : s.alsoSphere) = true;
    if (kind == 1 && rng.chance(0.15)) s.alsoSphere = true;
    return s;
}

// The engine's entity for a spec.
entt::entity build(entt::registry& registry, const Spec& s, const std::vector<std::string>& prisms) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = s.position;
    transform.rotation = s.rotation;
    transform.scale = s.scale;
    switch (s.kind) {
    case 0: {
        auto& c = registry.emplace<BoxColliderComponent>(entity);
        c.size = s.size; c.center = s.center; c.isTrigger = s.trigger; c.layer = s.layer; c.collidesWith = s.collidesWith;
        break;
    }
    case 1: {
        auto& c = registry.emplace<CapsuleColliderComponent>(entity);
        c.radius = s.radius; c.height = s.height; c.center = s.center; c.isTrigger = s.trigger; c.layer = s.layer; c.collidesWith = s.collidesWith;
        break;
    }
    case 2: {
        auto& c = registry.emplace<SphereColliderComponent>(entity);
        c.radius = s.radius; c.center = s.center; c.isTrigger = s.trigger; c.layer = s.layer; c.collidesWith = s.collidesWith;
        break;
    }
    default: {
        auto& c = registry.emplace<ConvexHullColliderComponent>(entity);
        c.sourcePath = prisms[static_cast<size_t>(s.ring)]; c.isTrigger = s.trigger; c.layer = s.layer; c.collidesWith = s.collidesWith;
        break;
    }
    }
    // Colliders the precedence must not see: wildly different from the real one, so that being seen would show.
    if (s.alsoCapsule) { auto& c = registry.emplace<CapsuleColliderComponent>(entity); c.radius = 2.5f; c.height = 6.0f; c.layer = s.layer; }
    if (s.alsoSphere) { auto& c = registry.emplace<SphereColliderComponent>(entity); c.radius = 3.0f; c.layer = s.layer; }

    if (s.parented) {
        const entt::entity parent = registry.create();
        auto& pt = registry.emplace<TransformComponent>(parent);
        pt.position = s.parentPosition;
        pt.rotation = s.parentRotation;
        pt.scale = glm::vec3(s.parentScale);
        registry.emplace<HierarchyComponent>(entity, parent);
    }
    return entity;
}

// The oracle's description of the same collider, from the spec alone.
Obj describe(const Spec& s, entt::entity entity) {
    Obj o;
    o.entity = entity;
    o.trigger = s.trigger;
    o.layer = s.layer;
    o.collidesWith = s.collidesWith;

    const M3 local = rotationOf(s.rotation) * M3(V3(s.scale.x, 0, 0), V3(0, s.scale.y, 0), V3(0, 0, s.scale.z));
    M3 linear = local;
    V3 translation(s.position);
    if (s.parented) {
        const M3 parentLinear = rotationOf(s.parentRotation) * static_cast<double>(s.parentScale);
        linear = parentLinear * local;
        translation = V3(s.parentPosition) + parentLinear * V3(s.position);
    }
    const double uniform = glm::length(linear[0]);   // for the round shapes, all three columns are this long
    o.linear = linear;
    o.translation = translation;

    switch (s.kind) {
    case 0: {
        o.group = 0;
        for (int i = 0; i < 3; ++i) {
            const double length = glm::length(linear[i]);
            o.axes[i] = linear[i] / length;
            o.half[i] = 0.5 * s.size[i] * length;
        }
        o.centre = translation + linear * V3(s.center);
        break;
    }
    case 1:
    case 2: {
        o.group = s.kind;
        const V3 middle = translation + linear * V3(s.center);
        // A sphere is as large as its largest scale; a capsule's are equal.
        const double largest = std::max({glm::length(linear[0]), glm::length(linear[1]), glm::length(linear[2])});
        o.radius = s.radius * (s.kind == 2 ? largest : uniform);
        double halfSegment = 0.0;
        if (s.kind == 1) halfSegment = std::max(0.5 * s.height * uniform - o.radius, 0.0);
        const V3 axis = glm::normalize(linear[1]);
        o.a = middle - axis * halfSegment;
        o.b = middle + axis * halfSegment;
        break;
    }
    default: {
        o.group = 3;
        for (const glm::vec2& p : ringOf(s.ring)) o.ring.emplace_back(p.x, p.y);
        o.depth = 2.0;
        o.maxScale = std::max({glm::length(linear[0]), glm::length(linear[1]), glm::length(linear[2])});
        o.verts = prismPoints(o, 0.0);

        // The face planes, each from three of its world vertices and turned to face away from the middle.
        V3 middle(0.0);
        for (const V3& v : o.verts) middle += v;
        middle /= static_cast<double>(o.verts.size());
        const size_t n = o.ring.size();
        const auto addPlane = [&](const V3& p0, const V3& p1, const V3& p2) {
            V3 normal = glm::normalize(glm::cross(p1 - p0, p2 - p0));
            if (glm::dot(normal, p0 - middle) < 0.0) normal = -normal;
            o.planes.emplace_back(normal, glm::dot(normal, p0));
        };
        for (size_t i = 0; i < n; ++i) addPlane(o.verts[i], o.verts[(i + 1) % n], o.verts[n + i]);
        addPlane(o.verts[0], o.verts[1], o.verts[2]);
        addPlane(o.verts[n], o.verts[n + 1], o.verts[n + 2]);
        break;
    }
    }
    return o;
}

// A probe the engine is asked about and the oracle describes.
Obj describeProbe(const PhysicsShape& shape) {
    Obj o;
    o.centre = V3(shape.centre);
    for (int i = 0; i < 3; ++i) o.axes[i] = glm::normalize(V3(shape.orientation[i]));
    switch (shape.kind) {
    case PhysicsShape::Kind::Box:
        o.group = 0;
        o.half = V3(shape.halfExtent);
        break;
    case PhysicsShape::Kind::Capsule: {
        o.group = 1;
        o.radius = shape.radius;
        const double halfSegment = std::max(0.5 * shape.height - o.radius, 0.0);
        o.a = o.centre - o.axes[1] * halfSegment;
        o.b = o.centre + o.axes[1] * halfSegment;
        break;
    }
    case PhysicsShape::Kind::Sphere:
        o.group = 2;
        o.radius = shape.radius;
        o.a = o.b = o.centre;
        break;
    }
    return o;
}

struct Scene {
    entt::registry registry;
    std::vector<Spec> specs;
    std::vector<Obj> objs;   // by spec index
};

void buildScene(Scene& scene, uint64_t seed, const std::vector<std::string>& prisms) {
    Lcg rng(seed);
    const int count = rng.integer(7, 13);
    for (int i = 0; i < count; ++i) {
        const int kinds[] = {0, 0, 1, 1, 2, 3, 3};
        scene.specs.push_back(randomSpec(rng, kinds[rng.integer(0, 6)]));
    }
    std::vector<entt::entity> entities;
    for (const Spec& spec : scene.specs) entities.push_back(build(scene.registry, spec, prisms));
    TransformSystem::UpdateWorldTransforms(scene.registry);
    for (size_t i = 0; i < scene.specs.size(); ++i) scene.objs.push_back(describe(scene.specs[i], entities[i]));
}

// ---- Rays --------------------------------------------------------------------------------------------

struct RayEdges {
    bool innerHit{false}, outerHit{false};
    double tInner{0.0}, tOuter{0.0};
    bool innerInside{false}, outerInside{false};   // the origin is inside the shrunk / the grown shape
};

RayEdges edgesOf(const Obj& o, const V3& origin, const V3& direction, double maxT) {
    RayEdges e;
    e.innerHit = firstEntry(o, origin, direction, maxT, -kMargin, e.tInner);
    e.outerHit = firstEntry(o, origin, direction, maxT, +kMargin, e.tOuter);
    e.innerInside = fOf(o, origin) <= -kMargin;
    e.outerInside = fOf(o, origin) <= kMargin;
    return e;
}

bool passes(const Obj& o, const QueryFilter& filter) {
    if (o.entity == filter.ignore) return false;
    if (o.trigger && !filter.includeTriggers) return false;
    if ((filter.layerMask & o.layer) == 0) return false;
    if (filter.moverLayer != 0 && (o.collidesWith & filter.moverLayer) == 0) return false;
    return true;
}

struct Counters {
    int rays{0}, rayHits{0}, rayInside{0}, rayMisses{0}, rayAmbiguous{0};
    int probes{0}, probeHits{0}, probeSkipped{0};
    int points{0}, pointHits{0};
    int failures{0};
};

} // namespace oracle


// ================================================================================================
// 3 (continued). Holding the engine to the oracle
// ================================================================================================

std::vector<std::string> oraclePrisms() {
    static std::vector<std::string> paths;
    if (paths.empty()) {
        paths.push_back(writePrism("oracle_triangle", kTriangle, 2.0f));
        paths.push_back(writePrism("oracle_chamfered", kChamfered, 2.0f));
        paths.push_back(writePrism("oracle_pentagon", oracle::ringOf(2), 2.0f));
    }
    return paths;
}

glm::vec3 randomDirection(Lcg& rng) {
    // Uniform on the sphere by the z-and-angle method, in double and rounded once.
    const double z = rng.range(-1.0, 1.0);
    const double angle = rng.range(0.0, 6.283185307179586);
    const double r = std::sqrt(std::max(0.0, 1.0 - z * z));
    return glm::vec3(static_cast<float>(r * std::cos(angle)), static_cast<float>(r * std::sin(angle)), static_cast<float>(z));
}

void checkOneRay(oracle::Scene& scene, Lcg& rng, oracle::Counters& counters) {
    using oracle::V3;

    // An origin: anywhere, or near one of the shapes (often inside it), or on a line aimed at one.
    glm::vec3 origin;
    glm::vec3 direction;
    const oracle::Obj& aimed = scene.objs[static_cast<size_t>(rng.integer(0, static_cast<int>(scene.objs.size()) - 1))];
    const glm::vec3 aimedAt = glm::vec3(aimed.group == 3 ? aimed.translation : (aimed.group == 0 ? aimed.centre : 0.5 * (aimed.a + aimed.b)));
    switch (rng.integer(0, 2)) {
    case 0:
        origin = rng.vec3(-8, 8, -8, 8, -8, 8);
        direction = randomDirection(rng);
        break;
    case 1:
        origin = aimedAt + rng.vec3(-0.8, 0.8, -0.8, 0.8, -0.8, 0.8);
        direction = randomDirection(rng);
        break;
    default:
        const glm::vec3 away = randomDirection(rng);
        const float reachAway = static_cast<float>(rng.range(2.0, 9.0));
        origin = aimedAt + away * reachAway;
        direction = aimedAt + rng.vec3(-0.5, 0.5, -0.5, 0.5, -0.5, 0.5) - origin;
        break;
    }
    const glm::vec3 ray = glm::normalize(direction);
    // The direction handed over need not be unit.
    const glm::vec3 handed = ray * static_cast<float>(rng.range(0.2, 4.0));
    const float ranges[] = {3.0f, 12.0f, 100.0f, kInf};
    const float maxDistance = ranges[rng.integer(0, 3)];

    QueryFilter filter;
    filter.includeTriggers = rng.chance(0.5);
    const uint32_t masks[] = {kQueryAllLayers, kQueryAllLayers, 1u, 2u, 4u, 3u, 6u};
    filter.layerMask = masks[rng.integer(0, 6)];
    if (rng.chance(0.3)) filter.ignore = scene.objs[static_cast<size_t>(rng.integer(0, static_cast<int>(scene.objs.size()) - 1))].entity;
    if (rng.chance(0.2)) filter.moverLayer = rng.chance(0.5) ? 2u : 4u;
    filter.hitFromInside = rng.chance(0.75);

    // The oracle: every passing shape's entry into the shrunk and into the grown shape.
    const double limit = std::min(static_cast<double>(maxDistance), 200.0);
    const V3 o(origin);
    const V3 d(ray);
    struct Entry { const oracle::Obj* obj; oracle::RayEdges edges; };
    std::vector<Entry> entries;
    bool ambiguous = false;
    for (const oracle::Obj& obj : scene.objs) {
        if (!oracle::passes(obj, filter)) continue;
        const oracle::RayEdges edges = oracle::edgesOf(obj, o, d, limit);
        if (!filter.hitFromInside) {
            // A solid the ray begins inside is skipped. Beginning within the margin of the surface is a
            // case the two sides may rightly answer differently: leave the ray out.
            if (edges.innerInside) continue;
            if (edges.outerInside) { ambiguous = true; break; }
        }
        entries.push_back({&obj, edges});
    }
    ++counters.rays;
    if (ambiguous) { ++counters.rayAmbiguous; return; }

    double lower = std::numeric_limits<double>::infinity();   // nothing can be nearer than this
    double upper = std::numeric_limits<double>::infinity();   // and something certainly is at least this near
    for (const Entry& e : entries) {
        if (e.edges.outerHit) lower = std::min(lower, e.edges.tOuter);
        if (e.edges.innerHit) upper = std::min(upper, e.edges.tInner);
    }

    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(scene.registry, origin, handed, maxDistance, filter);
    const auto fail = [&](const char* what) {
        ++counters.failures;
        if (counters.failures <= 12) {
            std::printf("    ORACLE DISAGREES (ray): %s\n      origin (%g %g %g) dir (%g %g %g) range %g mask %u ignore %d triggers %d inside %d | engine hit %d t %g | lower %g upper %g\n",
                        what, origin.x, origin.y, origin.z, ray.x, ray.y, ray.z, maxDistance, filter.layerMask,
                        filter.ignore == entt::null ? 0 : 1, filter.includeTriggers, filter.hitFromInside, hit.hit, hit.distance, lower, upper);
        }
    };

    if (std::isfinite(upper)) {
        if (!hit.hit) fail("a ray certainly meets a shape and the engine missed");
    } else if (!std::isfinite(lower)) {
        if (hit.hit) fail("no shape can be met and the engine hit");
    }
    if (hit.hit) {
        ++counters.rayHits;
        if (hit.startsInside) ++counters.rayInside;
        if (hit.distance < lower - oracle::kTolerance) fail("nearer than anything can be");
        if (std::isfinite(upper) && hit.distance > upper + oracle::kTolerance) fail("farther than something certainly is");
        if (hit.distance > static_cast<double>(maxDistance) + 1e-4) fail("beyond the range");
        if (!nearVec(hit.point, origin + ray * hit.distance, 2e-4f)) fail("the point is not where the distance puts it");
        if (std::fabs(glm::length(hit.normal) - 1.0f) > 1e-3f) fail("the normal is not a unit vector");
        // The entity it names must be a shape that can be met at that distance.
        const Entry* named = nullptr;
        for (const Entry& e : entries) if (e.obj->entity == hit.entity) named = &e;
        if (!named) {
            fail("the entity is not one the filter lets through");
        } else {
            if (!named->edges.outerHit) fail("the entity named cannot be met by this ray");
            else {
                if (hit.distance < named->edges.tOuter - oracle::kTolerance) fail("nearer than the entity's own surface");
                if (named->edges.innerHit && hit.distance > named->edges.tInner + oracle::kTolerance) fail("farther than the entity's own surface");
            }
            if (named->edges.innerInside && !(hit.startsInside && hit.distance == 0.0f)) fail("begins inside the shape and is not reported so");
            // The normal of a surface hit faces the ray, and it is the OUTWARD one: moving a little along it leaves the shape's
            // distance function larger than moving the same way back (the oracle's own f, not the engine's normal).
            if (!hit.startsInside) {
                if (glm::dot(hit.normal, ray) > 1e-3f) fail("the normal of a hit faces away from the ray");
                const V3 point(hit.point);
                const V3 n(hit.normal);
                if (!(oracle::fOf(*named->obj, point + n * 5e-3) > oracle::fOf(*named->obj, point - n * 5e-3))) fail("the normal of a hit is not outward");
            }
            if (hit.startsInside && !named->edges.outerInside) fail("reports starting inside a shape the origin is outside of");
            // The normal is the negated unit direction; compared as a vector because the engine normalises the one it was handed.
            if (hit.startsInside && !(hit.distance == 0.0f && nearVec(hit.normal, -ray, 1e-5f))) {
                fail("a ray from inside reports distance 0 with the normal opposite it");
            }
        }
    } else {
        ++counters.rayMisses;
    }

    // RaycastAll: one per entity, ascending, between the same bounds, and the first of them is the single hit's distance.
    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(scene.registry, origin, handed, maxDistance, filter, all);
    for (size_t i = 1; i < all.size(); ++i) {
        if (all[i - 1].distance > all[i].distance) fail("RaycastAll is not ascending");
    }
    for (const Entry& e : entries) {
        const PhysicsSystem::RayHit* found = nullptr;
        int times = 0;
        for (const auto& h : all) if (h.entity == e.obj->entity) { found = &h; ++times; }
        if (times > 1) fail("an entity was reported twice");
        if (e.edges.innerHit && !found) fail("RaycastAll missed a shape the ray certainly meets");
        if (found) {
            if (!e.edges.outerHit) fail("RaycastAll reported a shape the ray cannot meet");
            else {
                if (found->distance < e.edges.tOuter - oracle::kTolerance) fail("RaycastAll: nearer than the shape's surface");
                if (e.edges.innerHit && found->distance > e.edges.tInner + oracle::kTolerance) fail("RaycastAll: farther than the shape's surface");
            }
        }
    }
    for (const auto& h : all) {
        bool known = false;
        for (const Entry& e : entries) if (e.obj->entity == h.entity) known = true;
        if (!known) fail("RaycastAll reported an entity the filter excludes");
    }
    if (hit.hit && !all.empty() && bitsOf(all[0].distance) != bitsOf(hit.distance)) fail("RaycastAll[0] is not Raycast's answer");
    if (hit.hit && !all.empty() && all[0].entity != hit.entity) fail("RaycastAll[0] names another entity than Raycast");
    if (hit.hit != !all.empty()) fail("Raycast and RaycastAll disagree about whether anything was met");

    // Truncation is a prefix of the whole.
    const size_t keep = static_cast<size_t>(rng.integer(1, 3));
    std::vector<PhysicsSystem::RayHit> prefix;
    PhysicsSystem::RaycastAll(scene.registry, origin, handed, maxDistance, filter, prefix, keep);
    if (prefix.size() != std::min(keep, all.size())) fail("maxHits did not cut to the nearest n");
    for (size_t i = 0; i < prefix.size() && i < all.size(); ++i) {
        if (prefix[i].entity != all[i].entity || bitsOf(prefix[i].distance) != bitsOf(all[i].distance)) fail("the cut list is not a prefix of the whole one");
    }
}

glm::mat3 randomOrientation(Lcg& rng) {
    const oracle::M3 r = oracle::rotationOf(rng.vec3(-3.1, 3.1, -3.1, 3.1, -3.1, 3.1));
    glm::mat3 out;
    for (int i = 0; i < 3; ++i) out[i] = glm::vec3(static_cast<float>(r[i].x), static_cast<float>(r[i].y), static_cast<float>(r[i].z));
    return out;
}

PhysicsShape randomProbe(Lcg& rng, const oracle::Scene& scene) {
    const oracle::Obj& near = scene.objs[static_cast<size_t>(rng.integer(0, static_cast<int>(scene.objs.size()) - 1))];
    const glm::vec3 around = glm::vec3(near.group == 3 ? near.translation : (near.group == 0 ? near.centre : 0.5 * (near.a + near.b)));
    const glm::vec3 centre = rng.chance(0.75)
        ? around + rng.vec3(-1.6, 1.6, -1.6, 1.6, -1.6, 1.6)
        : rng.vec3(-6, 6, -4, 4, -6, 6);
    switch (rng.integer(0, 2)) {
    case 0: return PhysicsShape::MakeSphere(centre, static_cast<float>(rng.range(0.15, 1.0)));
    case 1: {
        const glm::mat3 orientation = randomOrientation(rng);
        const float radius = static_cast<float>(rng.range(0.15, 0.6));
        const float height = static_cast<float>(rng.range(0.3, 2.5));
        return PhysicsShape::MakeCapsule(centre, orientation, radius, height);
    }
    default: {
        const glm::mat3 orientation = randomOrientation(rng);
        const glm::vec3 half = rng.vec3(0.15, 1.0, 0.15, 1.0, 0.15, 1.0);
        return PhysicsShape::MakeBox(centre, orientation, half);
    }
    }
}

int gatherGroupOf(const oracle::Scene& scene, entt::entity entity) {
    for (const oracle::Obj& o : scene.objs) if (o.entity == entity) return o.group;
    return -1;
}

void checkOneProbe(oracle::Scene& scene, Lcg& rng, oracle::Counters& counters) {
    const PhysicsShape shape = randomProbe(rng, scene);
    const oracle::Obj probe = oracle::describeProbe(shape);

    QueryFilter filter;
    filter.includeTriggers = rng.chance(0.6);
    const uint32_t masks[] = {kQueryAllLayers, kQueryAllLayers, 1u, 2u, 4u, 6u};
    filter.layerMask = masks[rng.integer(0, 5)];
    if (rng.chance(0.25)) filter.ignore = scene.objs[static_cast<size_t>(rng.integer(0, static_cast<int>(scene.objs.size()) - 1))].entity;
    if (rng.chance(0.2)) filter.moverLayer = 2u;

    ++counters.probes;
    const auto fail = [&](const char* what, entt::entity entity) {
        ++counters.failures;
        if (counters.failures <= 12) {
            std::printf("    ORACLE DISAGREES (overlap): %s [entity %u] probe kind %d at (%g %g %g)\n", what,
                        static_cast<unsigned>(entt::to_integral(entity)), static_cast<int>(shape.kind), shape.centre.x, shape.centre.y, shape.centre.z);
        }
    };

    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(scene.registry, shape, found, filter);
    std::vector<PhysicsSystem::OverlapHit> hits;
    PhysicsSystem::OverlapShapeHits(scene.registry, shape, hits, filter);

    // The two agree, entity for entity and in the same order.
    if (found.size() != hits.size()) fail("OverlapShape and OverlapShapeHits disagree on how many", entt::null);
    for (size_t i = 0; i < found.size() && i < hits.size(); ++i) {
        if (found[i] != hits[i].entity) fail("OverlapShape and OverlapShapeHits disagree on the order", found[i]);
    }

    // The sandwich: certainly overlapping is in, certainly clear is out.
    for (const oracle::Obj& target : scene.objs) {
        const bool listed = contains(found, target.entity);
        if (!oracle::passes(target, filter)) {
            if (listed) fail("a collider the filter excludes was reported", target.entity);
            continue;
        }
        if (oracle::overlapInner(probe, target) && !listed) fail("a shape that certainly overlaps was missed", target.entity);
        if (!oracle::overlapOuter(probe, target) && listed) fail("a shape that cannot overlap was reported", target.entity);
    }
    {
        std::vector<entt::entity> sorted = found;
        std::sort(sorted.begin(), sorted.end());
        if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) fail("an entity was reported twice", entt::null);
    }
    // The solver's gather order, by group: boxes, capsules, spheres, hulls.
    int lastGroup = 0;
    for (const entt::entity e : found) {
        const int group = gatherGroupOf(scene, e);
        if (group < lastGroup) fail("out of the solver's gather order (box, capsule, sphere, hull)", e);
        lastGroup = std::max(lastGroup, group);
    }
    for (const auto& h : hits) {
        if (std::fabs(glm::length(h.normal) - 1.0f) > 1e-3f) fail("an overlap normal that is not a unit vector", h.entity);
        if (!(h.depth >= -1e-4f)) fail("a negative depth", h.entity);
        // The trigger flag is the collider's own.
        for (const oracle::Obj& t : scene.objs) if (t.entity == h.entity && t.trigger != h.isTrigger) fail("the trigger flag is wrong", h.entity);
    }
    if (!found.empty()) ++counters.probeHits;
}

void checkOnePoint(oracle::Scene& scene, Lcg& rng, oracle::Counters& counters) {
    const oracle::Obj& near = scene.objs[static_cast<size_t>(rng.integer(0, static_cast<int>(scene.objs.size()) - 1))];
    const glm::vec3 around = glm::vec3(near.group == 3 ? near.translation : (near.group == 0 ? near.centre : 0.5 * (near.a + near.b)));
    const glm::vec3 point = around + rng.vec3(-1.3, 1.3, -1.3, 1.3, -1.3, 1.3);

    QueryFilter filter;
    filter.includeTriggers = rng.chance(0.6);
    const uint32_t masks[] = {kQueryAllLayers, kQueryAllLayers, 1u, 2u, 4u};
    filter.layerMask = masks[rng.integer(0, 4)];
    if (rng.chance(0.2)) filter.ignore = near.entity;

    ++counters.points;
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapPoint(scene.registry, point, found, filter);
    for (const oracle::Obj& target : scene.objs) {
        const bool listed = contains(found, target.entity);
        const double f = oracle::fOf(target, oracle::V3(point));
        if (!oracle::passes(target, filter)) {
            if (listed) { ++counters.failures; std::printf("    ORACLE DISAGREES (point): a collider the filter excludes was reported\n"); }
            continue;
        }
        if (f <= -oracle::kMargin && !listed) {
            ++counters.failures;
            if (counters.failures <= 12) std::printf("    ORACLE DISAGREES (point): inside by %g and not reported (kind %d)\n", -f, target.group);
        }
        if (f > oracle::kMargin && listed) {
            ++counters.failures;
            if (counters.failures <= 12) std::printf("    ORACLE DISAGREES (point): outside by %g and reported (kind %d)\n", f, target.group);
        }
    }
    {
        std::vector<entt::entity> sorted = found;
        std::sort(sorted.begin(), sorted.end());
        if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) { ++counters.failures; std::printf("    ORACLE DISAGREES (point): twice\n"); }
    }
    if (!found.empty()) ++counters.pointHits;
}

void testQueriesEqualABruteForceLoopOverRandomScenes() {
    const std::vector<std::string> prisms = oraclePrisms();
    oracle::Counters counters;
    constexpr int kScenes = 140;
    for (int seed = 1; seed <= kScenes; ++seed) {
        oracle::Scene scene;
        oracle::buildScene(scene, static_cast<uint64_t>(seed) * 7919u, prisms);
        Lcg rng(static_cast<uint64_t>(seed) * 104729u + 5u);
        for (int i = 0; i < 28; ++i) checkOneRay(scene, rng, counters);
        for (int i = 0; i < 10; ++i) checkOneProbe(scene, rng, counters);
        for (int i = 0; i < 12; ++i) checkOnePoint(scene, rng, counters);
    }
    std::printf("  oracle: %d scenes, %d rays (%d hit, %d began inside, %d missed, %d left out as ambiguous), %d probes (%d found something), %d points (%d inside something), %d disagreement(s)\n",
                kScenes, counters.rays, counters.rayHits, counters.rayInside, counters.rayMisses, counters.rayAmbiguous,
                counters.probes, counters.probeHits, counters.points, counters.pointHits, counters.failures);
    CHECK_MSG(counters.failures == 0, "the engine and the oracle agree on every query of every scene");

    // The run must have exercised what it claims to: rays that hit, that began inside, that missed; probes and points that found things.
    CHECK_MSG(counters.rayHits > counters.rays / 6, "a good share of the rays hit something");
    CHECK_MSG(counters.rayInside > counters.rays / 40, "and some began inside a solid");
    CHECK_MSG(counters.rayMisses > counters.rays / 10, "and some missed everything");
    CHECK_MSG(counters.rayAmbiguous < counters.rays / 20, "few were left out for beginning within the margin of a surface");
    CHECK_MSG(counters.probeHits > counters.probes / 5, "a good share of the probes touched something");
    CHECK_MSG(counters.pointHits > counters.points / 12, "and a good share of the points were inside something");
}


// ================================================================================================
// 4. The solver differential
// ================================================================================================
//
// The query path places every collider with a COPY of the solver's arithmetic (the solver's own gather is
// not shared, because an edit there risks the pinned hash), and two implementations of placement have
// drifted before: the old query path ignored a box's axes. This is the guard. A probe is put against a
// collider of every kind on a grid of poses from our own generator, and the question "do they touch?" is
// put to OverlapShape and to a real PhysicsSystem::Update - gravity zero, no ground plane, the probe a
// dynamic body (two immovable bodies are never paired), the target static - and the two have to agree
// except within a millimetre of the boundary, where one float may round either way.

enum class TargetKind { Box, RotatedBox, Capsule, Sphere, Hull, Terrain, ScaledTerrain };

struct Differential {
    int compared{0};
    int touching{0};
    int banded{0};
    int mismatches{0};
};

entt::entity makeTarget(entt::registry& registry, TargetKind kind, const std::string& prism) {
    switch (kind) {
    case TargetKind::Box: return makeBox(registry, glm::vec3(0.0f), glm::vec3(1.6f, 1.0f, 2.0f));
    case TargetKind::RotatedBox: return makeBox(registry, glm::vec3(0.0f), glm::vec3(1.6f, 1.0f, 2.0f), glm::vec3(0.6f, -0.9f, 0.4f));
    case TargetKind::Capsule: return makeCapsule(registry, glm::vec3(0.0f), 0.5f, 2.2f, glm::vec3(0.4f, 0.0f, 0.7f));
    case TargetKind::Sphere: return makeSphere(registry, glm::vec3(0.0f), 0.8f);
    case TargetKind::Hull: return makeHull(registry, prism, glm::vec3(0.0f), glm::vec3(0.3f, 0.5f, -0.4f), glm::vec3(1.2f, 0.9f, 1.1f));
    case TargetKind::Terrain: {
        const entt::entity ground = registry.create();
        registry.emplace<TransformComponent>(ground);
        registry.emplace<HeightfieldColliderComponent>(ground);
        return ground;
    }
    case TargetKind::ScaledTerrain: {
        // Twice the size, turned about y and not at the origin: the grid's frame is nothing like the world's.
        const entt::entity ground = registry.create();
        auto& transform = registry.emplace<TransformComponent>(ground);
        transform.position = glm::vec3(3.0f, -1.0f, 2.0f);
        transform.rotation = glm::vec3(0.0f, 0.5f, 0.0f);
        transform.scale = glm::vec3(2.0f);
        registry.emplace<HeightfieldColliderComponent>(ground);
        return ground;
    }
    }
    return entt::null;
}

// The probe as a body the solver will pair with a static target: dynamic, weightless, awake.
entt::entity makeProbeBody(entt::registry& registry, PhysicsShape::Kind kind, const glm::vec3& position,
                           const glm::vec3& rotation, float a, float b, const glm::vec3& half) {
    entt::entity entity = entt::null;
    switch (kind) {
    case PhysicsShape::Kind::Sphere: entity = makeSphere(registry, position, a); break;
    case PhysicsShape::Kind::Capsule: entity = makeCapsule(registry, position, a, b, rotation); break;
    case PhysicsShape::Kind::Box: entity = makeBox(registry, position, half * 2.0f, rotation); break;
    }
    registry.get<TransformComponent>(entity).rotation = rotation;
    auto& body = registry.emplace<RigidBodyComponent>(entity);
    body.mass = 1.0f;
    body.useGravity = false;
    body.allowSleep = false;
    return entity;
}

bool queryTouches(entt::registry& registry, const PhysicsShape& shape, entt::entity target, bool approximateSphere) {
    std::vector<entt::entity> found;
    if (approximateSphere) {
        QueryFilter filter = withTriggers();
        filter.approximateShapes = true;
        PhysicsSystem::OverlapSphere(registry, shape.centre, shape.radius, found, filter);
    } else {
        PhysicsSystem::OverlapShape(registry, shape, found, withTriggers());
    }
    return contains(found, target);
}

Differential runDifferential(PhysicsShape::Kind probe, TargetKind target, int poses, uint64_t seed, bool approximateSphere) {
    const std::string prism = writePrism("differential_prism", kTriangle, 2.0f);
    Differential result;
    Lcg rng(seed);

    // One world per combination: the target is static and stays, the probe is made and removed for every pose.
    entt::registry registry;
    PhysicsSettings settings;
    settings.gravity = glm::vec3(0.0f);
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    const entt::entity targetEntity = makeTarget(registry, target, prism);

    // How far from the target's middle a pose may be: about its reach and the probe's together, so that a useful
    // share of the grid touches and a useful share does not.
    double reach = 2.2;
    switch (target) {
    case TargetKind::Capsule: reach = 1.7; break;
    case TargetKind::Sphere: reach = 1.4; break;
    case TargetKind::Hull: reach = 1.9; break;
    default: break;
    }

    for (int i = 0; i < poses; ++i) {
        // Where: around the target. Over terrain, around the surface.
        glm::vec3 position = rng.vec3(-reach, reach, -reach, reach, -reach, reach);
        if (target == TargetKind::Terrain) {
            const float x = static_cast<float>(rng.range(-8.0, 8.0));
            const float z = static_cast<float>(rng.range(-8.0, 8.0));
            position = glm::vec3(x, terrainHeightAt(registry, targetEntity, x, z) + static_cast<float>(rng.range(-0.6, 1.3)), z);
        } else if (target == TargetKind::ScaledTerrain) {
            // The surface here is within about 2.4 of the entity's height, whichever way it is turned.
            position = rng.vec3(-8.0, 12.0, -3.8, 2.0, -8.0, 12.0);
        }
        const glm::vec3 rotation = rng.vec3(-3.1, 3.1, -3.1, 3.1, -3.1, 3.1);
        const float radius = static_cast<float>(rng.range(0.2, 0.8));
        const float height = static_cast<float>(rng.range(0.5, 2.0));
        const glm::vec3 half = rng.vec3(0.2, 0.8, 0.2, 0.8, 0.2, 0.8);

        const entt::entity body = makeProbeBody(registry, probe, position, rotation, probe == PhysicsShape::Kind::Capsule ? std::min(radius, 0.5f) : radius, height, half);
        PhysicsShape shape;
        if (!PhysicsShape::OfEntity(registry, body, shape)) { ++result.mismatches; registry.destroy(body); continue; }

        // The band: the answer must not change when the probe is a millimetre bigger or smaller.
        PhysicsShape grown = shape, shrunk = shape;
        switch (shape.kind) {
        case PhysicsShape::Kind::Box: grown.halfExtent += glm::vec3(1e-3f); shrunk.halfExtent -= glm::vec3(1e-3f); break;
        default: grown.radius += 1e-3f; shrunk.radius -= 1e-3f; if (shape.kind == PhysicsShape::Kind::Capsule) { grown.height += 2e-3f; shrunk.height -= 2e-3f; } break;
        }
        const bool atShape = queryTouches(registry, shape, targetEntity, approximateSphere);
        const bool atGrown = queryTouches(registry, grown, targetEntity, approximateSphere);
        const bool atShrunk = queryTouches(registry, shrunk, targetEntity, approximateSphere);
        if (atGrown != atShrunk) { ++result.banded; registry.destroy(body); continue; }

        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
        bool solverTouches = false;
        for (const auto& c : contacts) {
            if ((c.a == body && c.b == targetEntity) || (c.b == body && c.a == targetEntity)) solverTouches = true;
        }
        ++result.compared;
        if (solverTouches) ++result.touching;
        if (solverTouches != atShape) ++result.mismatches;
        registry.destroy(body);
    }
    return result;
}

const char* probeName(PhysicsShape::Kind kind) {
    return kind == PhysicsShape::Kind::Sphere ? "sphere" : (kind == PhysicsShape::Kind::Capsule ? "capsule" : "box");
}
const char* targetName(TargetKind kind) {
    switch (kind) {
    case TargetKind::Box: return "box";
    case TargetKind::RotatedBox: return "rotated box";
    case TargetKind::Capsule: return "capsule";
    case TargetKind::Sphere: return "sphere";
    case TargetKind::Hull: return "hull";
    case TargetKind::Terrain: return "terrain";
    case TargetKind::ScaledTerrain: return "scaled terrain";
    }
    return "?";
}

void testQueriesAgreeWithTheSolverAboutWhatTouches() {
    const PhysicsShape::Kind probes[] = {PhysicsShape::Kind::Sphere, PhysicsShape::Kind::Capsule, PhysicsShape::Kind::Box};
    const TargetKind targets[] = {TargetKind::Box, TargetKind::RotatedBox, TargetKind::Capsule, TargetKind::Sphere, TargetKind::Hull, TargetKind::Terrain,
                                  TargetKind::ScaledTerrain};
    uint64_t seed = 11;
    for (const PhysicsShape::Kind probe : probes) {
        for (const TargetKind target : targets) {
            const int poses = (target == TargetKind::Terrain || target == TargetKind::ScaledTerrain) ? 90 : 150;
            const Differential d = runDifferential(probe, target, poses, seed += 101, /*approximateSphere=*/false);
            std::printf("  differential: %-7s probe against %-11s: %3d compared, %3d touching, %2d in the band, %d mismatch(es)\n",
                        probeName(probe), targetName(target), d.compared, d.touching, d.banded, d.mismatches);
            CHECK_MSG(d.mismatches == 0, std::string(probeName(probe)) + " against " + targetName(target));
            // A grid that never touched, or always did, would say nothing.
            CHECK_MSG(d.touching > d.compared / 10 && d.touching < d.compared * 9 / 10,
                      std::string("a useful share of the poses touch: ") + probeName(probe) + " against " + targetName(target));
        }
    }

    // The control: the old sphere query against a rotated box DOES disagree with the solver - this is what the
    // differential exists to see - so a grid that agreed because it could not tell would show here.
    const Differential legacy = runDifferential(PhysicsShape::Kind::Sphere, TargetKind::RotatedBox, 200, 4242, /*approximateSphere=*/true);
    std::printf("  differential control: the old sphere query against a rotated box: %d compared, %d mismatch(es)\n", legacy.compared, legacy.mismatches);
    CHECK_MSG(legacy.mismatches > 5, "the differential can see the old approximation");
}

// ================================================================================================
// 5. Cold and warm, a read, and the same bits every time
// ================================================================================================

struct MemoScene {
    entt::registry registry;
    entt::entity box{entt::null}, capsule{entt::null}, hull{entt::null}, sphere{entt::null}, child{entt::null}, parent{entt::null};
};

void buildMemoScene(MemoScene& scene, const std::string& prism) {
    entt::registry& r = scene.registry;
    scene.box = makeBox(r, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.4f, 1.0f, 0.8f), glm::vec3(0.3f, 0.5f, -0.2f), glm::vec3(1.2f, 1.0f, 0.9f));
    r.get<BoxColliderComponent>(scene.box).center = glm::vec3(0.2f, -0.1f, 0.0f);
    scene.capsule = makeCapsule(r, glm::vec3(-3.0f, 0.5f, 1.0f), 0.45f, 2.0f, glm::vec3(0.2f, 0.0f, 0.9f));
    scene.hull = makeHull(r, prism, glm::vec3(3.5f, 0.0f, -2.0f), glm::vec3(0.0f, 0.7f, 0.2f), glm::vec3(1.1f, 0.8f, 1.3f));
    scene.sphere = makeSphere(r, glm::vec3(0.0f, 1.8f, -3.0f), 0.8f);
    scene.parent = r.create();
    {
        auto& t = r.emplace<TransformComponent>(scene.parent);
        t.position = glm::vec3(0.0f, 0.0f, 3.0f);
        t.rotation = glm::vec3(0.1f, 0.6f, 0.0f);
        t.scale = glm::vec3(1.3f);
    }
    scene.child = makeCapsule(r, glm::vec3(0.5f, 0.3f, 0.2f), 0.4f, 1.6f, glm::vec3(0.0f, 0.0f, 0.5f));
    r.emplace<HierarchyComponent>(scene.child, scene.parent);
    TransformSystem::UpdateWorldTransforms(r);
}

// Every query kind, a fixed bundle of them, folded into one hash of the bits.
uint64_t bundleHash(entt::registry& registry, bool approximate) {
    Fnv fnv;
    QueryFilter filter = withTriggers();
    filter.approximateShapes = approximate;
    const glm::vec3 targets[] = {glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-3.0f, 0.5f, 1.0f), glm::vec3(3.5f, 0.0f, -2.0f),
                                 glm::vec3(0.0f, 1.8f, -3.0f), glm::vec3(0.4f, 0.3f, 3.2f), glm::vec3(0.0f, 0.0f, 0.0f)};
    int salt = 0;
    for (const glm::vec3& target : targets) {
        for (const glm::vec3& from : {glm::vec3(0.0f, 7.0f, 0.1f), glm::vec3(9.0f, 0.4f, 0.3f), glm::vec3(-8.0f, 1.0f, 6.0f)}) {
            const glm::vec3 jitter(0.05f * static_cast<float>(salt % 5), 0.03f * static_cast<float>(salt % 7), 0.02f * static_cast<float>(salt % 3));
            ++salt;
            std::vector<PhysicsSystem::RayHit> hits;
            PhysicsSystem::RaycastAll(registry, from, target + jitter - from, 100.0f, filter, hits);
            fnv.u(static_cast<uint32_t>(hits.size()));
            for (const auto& h : hits) {
                fnv.u(entt::to_integral(h.entity));
                fnv.f(h.distance);
                fnv.v(h.point);
                fnv.v(h.normal);
                fnv.u((h.startsInside ? 1u : 0u) | (h.isTrigger ? 2u : 0u));
            }
            const auto single = PhysicsSystem::Raycast(registry, from, target + jitter - from, 100.0f, filter);
            fnv.u(single.hit ? entt::to_integral(single.entity) : 0xFFFFFFFFu);
            fnv.f(single.distance);
        }
    }
    const PhysicsShape shapes[] = {
        PhysicsShape::MakeSphere(glm::vec3(1.0f, 0.2f, 0.1f), 0.9f),
        PhysicsShape::MakeCapsule(glm::vec3(-2.6f, 0.9f, 1.0f), glm::mat3(1.0f), 0.5f, 1.8f),
        PhysicsShape::MakeBox(glm::vec3(3.2f, 0.1f, -1.8f), glm::mat3(1.0f), glm::vec3(0.7f, 0.5f, 0.6f)),
        PhysicsShape::MakeCapsule(glm::vec3(0.2f, 1.0f, 3.0f), aboutZ(0.4f), 0.35f, 1.3f),
        PhysicsShape::MakeSphere(glm::vec3(0.0f, 1.0f, -3.0f), 0.7f),
    };
    for (const PhysicsShape& shape : shapes) {
        std::vector<PhysicsSystem::OverlapHit> hits;
        PhysicsSystem::OverlapShapeHits(registry, shape, hits, filter);
        fnv.u(static_cast<uint32_t>(hits.size()));
        for (const auto& h : hits) {
            fnv.u(entt::to_integral(h.entity));
            fnv.v(h.normal);
            fnv.f(h.depth);
        }
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapSphere(registry, shape.centre, shape.radius, found, filter);
        fnv.u(static_cast<uint32_t>(found.size()));
        for (const auto e : found) fnv.u(entt::to_integral(e));
    }
    for (const glm::vec3& p : targets) {
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapPoint(registry, p, found, filter);
        fnv.u(static_cast<uint32_t>(found.size()));
        for (const auto e : found) fnv.u(entt::to_integral(e));
    }
    return fnv.value;
}

void testAQueryAnswersTheSameOnAMemoHitAndAMiss() {
    const std::string prism = writePrism("memo_prism", kTriangle, 2.0f);

    MemoScene cold;
    buildMemoScene(cold, prism);
    const uint64_t first = bundleHash(cold.registry, false);          // every slot missed
    const uint64_t second = bundleHash(cold.registry, false);         // every slot hit
    CHECK_MSG(first == second, "a warm memo gives the bits a cold one did");
    CHECK_MSG(bundleHash(cold.registry, false) == first, "and again");

    // A slot first filled by a query with the old shapes is complete for one with the exact ones.
    MemoScene legacyFirst;
    buildMemoScene(legacyFirst, prism);
    const uint64_t approximate = bundleHash(legacyFirst.registry, true);
    CHECK_MSG(bundleHash(legacyFirst.registry, false) == first, "the memo a legacy query filled serves an exact one");
    CHECK_MSG(approximate != first, "(the old and the exact answers do differ on this scene, so the check above is not vacuous)");
    CHECK_MSG(bundleHash(legacyFirst.registry, true) == approximate, "and the legacy answer is the same warm");

    // A moved transform, an edited size, a new rotation, a moved parent: each is seen on the next query, and the
    // answer is the one a registry built that way from the start gives.
    const auto agrees = [&](const char* what, auto&& edit) {
        MemoScene live;
        buildMemoScene(live, prism);
        bundleHash(live.registry, false);                       // warm every slot first
        edit(live);
        TransformSystem::UpdateWorldTransforms(live.registry);
        const uint64_t afterEdit = bundleHash(live.registry, false);
        // The same edit made before the first query: nothing warm to be stale.
        MemoScene fresh;
        buildMemoScene(fresh, prism);
        edit(fresh);
        TransformSystem::UpdateWorldTransforms(fresh.registry);
        CHECK_MSG(afterEdit == bundleHash(fresh.registry, false), what);
        CHECK_MSG(afterEdit != first, std::string("the edit moved an answer: ") + what);
    };
    agrees("a moved capsule", [](MemoScene& s) { s.registry.get<TransformComponent>(s.capsule).position.x += 0.37f; });
    agrees("an edited box size", [](MemoScene& s) { s.registry.get<BoxColliderComponent>(s.box).size.x = 2.1f; });
    agrees("an edited box centre", [](MemoScene& s) { s.registry.get<BoxColliderComponent>(s.box).center.y = 0.4f; });
    agrees("an edited capsule radius", [](MemoScene& s) { s.registry.get<CapsuleColliderComponent>(s.capsule).radius = 0.7f; });
    agrees("an edited capsule height", [](MemoScene& s) { s.registry.get<CapsuleColliderComponent>(s.capsule).height = 3.2f; });
    agrees("a turned hull", [](MemoScene& s) { s.registry.get<TransformComponent>(s.hull).rotation.z += 0.8f; });
    agrees("a scaled hull", [](MemoScene& s) { s.registry.get<TransformComponent>(s.hull).scale = glm::vec3(2.0f, 0.6f, 1.0f); });
    agrees("a moved sphere", [](MemoScene& s) { s.registry.get<TransformComponent>(s.sphere).position.y -= 0.4f; });
    agrees("a turned box", [](MemoScene& s) { s.registry.get<TransformComponent>(s.box).rotation.y += 0.9f; });
    agrees("a moved parent", [](MemoScene& s) { s.registry.get<TransformComponent>(s.parent).position.x += 0.6f; });
    agrees("a turned parent", [](MemoScene& s) { s.registry.get<TransformComponent>(s.parent).rotation.y -= 0.5f; });

    // A recycled entity index is a miss, not somebody else's shape: the capsule goes, a sphere takes its slot.
    MemoScene recycled;
    buildMemoScene(recycled, prism);
    bundleHash(recycled.registry, false);
    const uint32_t index = entt::to_entity(recycled.capsule);
    recycled.registry.destroy(recycled.capsule);
    const entt::entity replacement = makeSphere(recycled.registry, glm::vec3(-3.0f, 0.5f, 1.0f), 0.3f);
    CHECK_MSG(entt::to_entity(replacement) == index, "the premise: the new entity took the old index");
    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(recycled.registry, glm::vec3(-9.0f, 0.5f, 1.0f), kPlusX, 100.0f);
    CHECK(hit.hit && hit.entity == replacement);
    CHECK_NEAR(hit.distance, 5.7f);   // the sphere's near side, x = -3.3: a capsule of radius 0.45 would be at 5.55
}

// A read: the registry, the hash and every transform as they were, after every kind of query.
uint64_t snapshotOf(entt::registry& registry) {
    Fnv fnv;
    fnv.u(static_cast<uint32_t>(registry.storage<TransformComponent>().size()));
    fnv.u(static_cast<uint32_t>(registry.storage<WorldTransformComponent>().size()));
    fnv.u(static_cast<uint32_t>(registry.storage<BoxColliderComponent>().size()));
    fnv.u(static_cast<uint32_t>(registry.storage<CapsuleColliderComponent>().size()));
    fnv.u(static_cast<uint32_t>(registry.storage<SphereColliderComponent>().size()));
    fnv.u(static_cast<uint32_t>(registry.storage<ConvexHullColliderComponent>().size()));
    fnv.u(static_cast<uint32_t>(registry.storage<HeightfieldColliderComponent>().size()));
    for (const auto [entity, t] : registry.view<TransformComponent>().each()) {
        fnv.u(entt::to_integral(entity));
        fnv.v(t.position); fnv.v(t.rotation); fnv.v(t.scale);
    }
    for (const auto [entity, w] : registry.view<WorldTransformComponent>().each()) {
        for (int c = 0; c < 4; ++c) { fnv.v(glm::vec3(w.matrix[c])); fnv.f(w.matrix[c].w); }
    }
    for (const auto [entity, b] : registry.view<BoxColliderComponent>().each()) { fnv.v(b.size); fnv.v(b.center); fnv.u(b.layer); fnv.u(b.collidesWith); fnv.u(b.isTrigger); }
    for (const auto [entity, c] : registry.view<CapsuleColliderComponent>().each()) { fnv.f(c.radius); fnv.f(c.height); fnv.v(c.center); fnv.u(c.layer); }
    for (const auto [entity, s] : registry.view<SphereColliderComponent>().each()) { fnv.f(s.radius); fnv.v(s.center); fnv.u(s.layer); }
    for (const auto [entity, b] : registry.view<RigidBodyComponent>().each()) { fnv.v(b.velocity); fnv.v(b.angularVelocity); fnv.f(b.mass); fnv.u(b.isSleeping); fnv.f(b.sleepTimer); }
    const uint64_t hash = StateHash::Compute(registry);
    fnv.bytes(&hash, sizeof(hash));
    return fnv.value;
}

void testEveryQueryLeavesTheWorldBitIdentical() {
    const std::string prism = writePrism("const_prism", kChamfered, 2.0f);
    MemoScene scene;
    buildMemoScene(scene, prism);
    // Terrain, a dynamic body, a trigger and a layered collider: the things a query might be tempted to touch.
    const entt::entity ground = scene.registry.create();
    scene.registry.emplace<TransformComponent>(ground).position = glm::vec3(0.0f, -3.0f, 0.0f);
    scene.registry.emplace<HeightfieldColliderComponent>(ground);
    const entt::entity falling = makeSphere(scene.registry, glm::vec3(2.0f, 4.0f, 2.0f), 0.5f);
    scene.registry.emplace<RigidBodyComponent>(falling).mass = 2.0f;
    const entt::entity trigger = makeBox(scene.registry, glm::vec3(-1.0f, 0.0f, -1.0f), glm::vec3(2.0f));
    scene.registry.get<BoxColliderComponent>(trigger).isTrigger = true;
    PhysicsSystem::Update(scene.registry, 1.0f / 60.0f);   // some real state: velocities, a sleep timer
    TransformSystem::UpdateWorldTransforms(scene.registry);

    const uint64_t before = snapshotOf(scene.registry);

    for (const bool approximate : {false, true}) {
        QueryFilter filter = withTriggers();
        filter.approximateShapes = approximate;
        for (int i = 0; i < 40; ++i) {
            const glm::vec3 from(static_cast<float>(i % 7) - 3.0f, 6.0f - static_cast<float>(i % 5), static_cast<float>(i % 4) - 1.5f);
            const glm::vec3 to(0.3f * static_cast<float>(i % 9) - 1.0f, -2.0f, 0.2f * static_cast<float>(i % 11) - 1.0f);
            PhysicsSystem::Raycast(scene.registry, from, to - from, 50.0f, filter);
            std::vector<PhysicsSystem::RayHit> hits;
            PhysicsSystem::RaycastAll(scene.registry, from, to - from, 50.0f, filter, hits, static_cast<size_t>(i % 4));
            std::vector<entt::entity> found;
            PhysicsSystem::OverlapSphere(scene.registry, to, 0.4f + 0.1f * static_cast<float>(i % 5), found, filter);
            PhysicsSystem::OverlapPoint(scene.registry, to, found, filter);
            PhysicsSystem::OverlapShape(scene.registry, PhysicsShape::MakeBox(to, aboutZ(0.1f * static_cast<float>(i)), glm::vec3(0.5f)), found, filter);
            std::vector<PhysicsSystem::OverlapHit> overlaps;
            PhysicsSystem::OverlapShapeHits(scene.registry, PhysicsShape::MakeCapsule(to, glm::mat3(1.0f), 0.4f, 1.5f), overlaps, filter);
            PhysicsSystem::IsGrounded(scene.registry, to, 0.5f, filter);
            PhysicsShape shape;
            PhysicsShape::OfEntity(scene.registry, scene.box, shape);
            QueryFilter::ForMover(scene.registry, scene.box);
        }
        PhysicsSystem::IsGrounded(scene.registry, glm::vec3(0.0f, 0.05f, 0.0f), 0.2f);
    }
    CHECK_MSG(snapshotOf(scene.registry) == before, "no query changed a transform, a collider, a body or the state hash");
}

// 600 ticks of a world with things moving in it, a fan of rays and a moving probe every tick: two fresh
// registries make the same bits, and the queries are not in the state hash (the world stepped without them
// hashes the same).
struct Trail {
    uint64_t stateHash{0};
    uint64_t queries{0};
    uint32_t hits{0};
};

Trail runTheScriptedWorld(const std::string& prism, bool withQueries) {
    entt::registry registry;
    makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
    makeHull(registry, prism, glm::vec3(4.0f, 0.5f, 0.0f), glm::vec3(0.0f, 0.4f, 0.0f));
    Lcg rng(99);
    for (int i = 0; i < 12; ++i) {
        const float whereX = static_cast<float>(rng.range(-5.0, 5.0));
        const float whereZ = static_cast<float>(rng.range(-5.0, 5.0));
        const glm::vec3 where(whereX, 1.5f + 1.2f * static_cast<float>(i), whereZ);
        entt::entity body = entt::null;
        switch (i % 3) {
        case 0: body = makeBox(registry, where, glm::vec3(1.0f), glm::vec3(0.1f * static_cast<float>(i), 0.0f, 0.2f)); break;
        case 1: body = makeSphere(registry, where, 0.5f); break;
        default: body = makeCapsule(registry, where, 0.4f, 1.6f, glm::vec3(0.3f, 0.0f, 0.1f * static_cast<float>(i))); break;
        }
        registry.emplace<RigidBodyComponent>(body).mass = 1.0f + 0.1f * static_cast<float>(i);
    }

    Trail trail;
    Fnv fnv;
    for (int tick = 0; tick < 600; ++tick) {
        PhysicsSystem::Update(registry, 1.0f / 60.0f);
        if (!withQueries) continue;

        // A fan of rays from a fixed point, and a probe walked along a line: no libm in the path, so the value is
        // the same on every machine that gets the same world.
        const glm::vec3 eye(0.0f, 9.0f, 0.0f);
        std::vector<PhysicsSystem::RayHit> hits;
        for (int ray = 0; ray < 8; ++ray) {
            const glm::vec3 to(static_cast<float>(ray - 4) * 1.5f, 0.0f, static_cast<float>((tick % 16) - 8) * 0.7f);
            hits.clear();
            PhysicsSystem::RaycastAll(registry, eye, to - eye, 60.0f, withTriggers(), hits);
            fnv.u(static_cast<uint32_t>(hits.size()));
            for (const auto& h : hits) { fnv.u(entt::to_integral(h.entity)); fnv.f(h.distance); fnv.v(h.normal); }
            trail.hits += static_cast<uint32_t>(hits.size());
        }
        const glm::vec3 probe(static_cast<float>(tick % 40) * 0.25f - 5.0f, 1.0f + static_cast<float>(tick % 9) * 0.3f, static_cast<float>((tick / 3) % 20) * 0.4f - 4.0f);
        std::vector<PhysicsSystem::OverlapHit> overlaps;
        PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeCapsule(probe, glm::mat3(1.0f), 0.5f, 1.8f), overlaps, withTriggers());
        fnv.u(static_cast<uint32_t>(overlaps.size()));
        for (const auto& o : overlaps) { fnv.u(entt::to_integral(o.entity)); fnv.v(o.normal); fnv.f(o.depth); }
        std::vector<entt::entity> found;
        PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeBox(probe, glm::mat3(1.0f), glm::vec3(0.6f)), found, withTriggers());
        PhysicsSystem::OverlapPoint(registry, probe, found, withTriggers());
        fnv.u(static_cast<uint32_t>(found.size()));
        trail.hits += static_cast<uint32_t>(overlaps.size());
    }
    trail.queries = fnv.value;
    trail.stateHash = StateHash::Compute(registry);
    return trail;
}

void testExactQueriesAreReproducibleBitForBit() {
    const std::string prism = writePrism("trail_prism", kChamfered, 2.0f);
    const Trail a = runTheScriptedWorld(prism, true);
    const Trail b = runTheScriptedWorld(prism, true);
    CHECK_MSG(a.queries == b.queries, "two fresh worlds return the same bits from every query of 600 ticks");
    CHECK_MSG(a.stateHash == b.stateHash, "and hash the same");
    CHECK_MSG(a.hits > 600, "the queries found things (otherwise the equality says little)");

    const Trail withoutQueries = runTheScriptedWorld(prism, false);
    CHECK_MSG(a.stateHash == withoutQueries.stateHash, "the same world with no queries hashes the same: a query is not in the hash");

    // For the cloud-versus-laptop comparison: the two numbers, printed, never pinned here. A value pinned from one
    // machine would be a golden that says nothing until a second one agrees (docs/planning/2026-12-05-s3-local-handoff.md).
    std::printf("  S3 query trail (600 ticks): state hash %016llx, query bits %016llx, %u hits\n",
                static_cast<unsigned long long>(a.stateHash), static_cast<unsigned long long>(a.queries), a.hits);
}

} // namespace

static void runTests() {
    // 1. RayGeometry
    testRayObbHandNumbers();
    testRayObbConventions();
    testRayGeometryRefusesNonFiniteInput();
    testRayCapsuleHandNumbers();
    testRayCapsuleIsASphereWhenItsEndsMeet();
    testRayCapsuleInsideAndAlongTheAxis();
    testRayConvexPieceHandNumbers();
    testRayConvexPieceCarriesScaleAndTranslation();
    testRayConvexPieceRefusesWhatItCannotUse();
    testEveryShapeReportsAnInsideOriginTheSameWay();

    // 2. The registry
    testARotatedBoxIsHitAsTheBoxNotItsBounds();
    testACapsuleIsHitAsACapsuleNotItsBox();
    testAHullIsHitAsItsFacesNotItsBounds();
    testATwoPieceHullAnswersOnceForTheEntity();
    testAnOriginInsideASolidReportsDistanceZeroForEveryKind();
    testAnExactTieGoesToTheEarlierColliderInGatherOrder();
    testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest();
    testForMoverAppliesTheSolversTwoSidedRule();
    testOverlapSphereIsExactAgainstARotatedBoxACapsuleAndAPrism();
    testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases();
    testAnEntityWithSeveralCollidersIsReportedOnce();
    testAnEntityWithAHullAndATerrainIsGatheredOnceAsTerrain();
    testANonFiniteColliderIsInvisibleToTheExactQueries();
    testApproximateShapesRestoresTheOldAnswers();
    testOldSignaturesKeepTheirDefaults();
    testPhysicsShapeOfEntityIsTheEntitysPlacedCollider();
    testAnUnaskableShapeFindsNothing();
    testATerrainAtNaNIsInvisibleAndABadRayFindsNoTerrain();
    testASquatCapsuleIsASphereToEveryQuery();
    testACapsuleWithUnevenLateralScaleTakesTheLargerRadius();
    testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere();
    testTheWayOutOfEveryKindOfColliderIsTheWayTheProbeLeaves();
    testTheWayOutOfTerrainIsTheDeepestContactsNormal();
    testAColliderThatCannotBePlacedOrBuiltIsNotThere();
    testAnEntityWithATerrainAndAnotherColliderIsTheOtherCollider();
    testATerrainHonoursTheFilterAndFlagsATrigger();
    testTheEdgeOfATerrainIsInsideItsBounds();
    testTheOldBodiesAnswerForTerrainAsTheExactOnesDo();
    testAColliderChangedInKindIsSeenOnTheNextQuery();
    testASphereWithUnevenScaleTakesTheLargestScaleAsItsRadius();
    testMoreUnaskableShapesFindNothing();
    testThePhysicsShapeFactoriesFillEveryMemberAndATurnedBoxProbeIsTurned();
    testOfEntityCarriesEveryKindsOffset();
    testTheOldBodiesKeepTheirOldRefusals();
    testForMoverOfNothingIsTheDefaultFilter();
    testATerrainUnderAnUnevenScaleIsAnsweredAsTheOldBodiesAnsweredIt();
    testAShapeBeyondWhatAFloatCanSquareIsAMissAndNeverANaNHit();
    testACapsuleHitFromWithinARoundingErrorOfItsSurfaceIsNeverAMissOrAnInteriorPoint();
    testARayFromAFarStillFindsARoundShapeItClearlyHitsAndPutsTheHitWhereItIs();
    testAnOverlapSphereOfInfiniteRadiusFindsEverythingAsItDid();
    testAMoverOnLayerZeroSeesNothing();
    testAFlatOrTinyBoxProbeFindsAHullAsItFindsABox();
    testAnInvalidColliderIsEmptyToOverlapsAsToRays();
    testAPointInTheFarEndOfAVeryShortCapsuleIsInIt();
    testAnAxisAlignedBoxProbeAgainstAPrismIsNotDroppedForWantOfContactPoints();
    testRaycastAllAndIsGroundedHonourWhatTheyDocument();
    testTheBoundOfAColliderNeverRejectsARayTheExactTestAccepts();

    // 3 to 5. The oracle, the solver, the memo, a read, the same bits
    testQueriesEqualABruteForceLoopOverRandomScenes();
    testQueriesAgreeWithTheSolverAboutWhatTouches();
    testAQueryAnswersTheSameOnAMemoHitAndAMiss();
    testEveryQueryLeavesTheWorldBitIdentical();
    testExactQueriesAreReproducibleBitForBit();

    for (const std::string& path : g_tempFiles) std::remove(path.c_str());
}

TEST_MAIN("test_queries", 3050)
