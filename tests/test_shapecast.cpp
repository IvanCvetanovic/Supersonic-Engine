// Shape casts (X1): PhysicsSystem::ShapeCast and ShapeCastAll, and the pure module under them, core/ShapeSweep.
//
// What this holds, in the order it is written:
//
//  1. Hand numbers (closed forms) through the registry: a sphere, a capsule and a box cast at a sphere, a box, a capsule and a hull, the
//     hit's fraction, normal and point; touching, grazing and separating; a thin wall in a fan of directions; initial overlap and the resting
//     band; ShapeCastAll's order and filters; the accept hook; the 2D platformer scenario; terrain in the solver's model, and its tolerance
//     following a grid's scale; a world 500 m from the origin; the terrain cache's lifetime; bad input; and that a cast is a READ.
//  2. THE SETTLED-BODY CASE: a box, a capsule and a sphere settled for 300 ticks by PhysicsSystem::Update on a box, a rotated box, a hull and
//     terrain. It measures how deep the solver lets a body rest in what it stands on (kSlop is 5 mm) and prints it; kShapeCastRestDepth is
//     held to be at least twice that, and a cast from the settled pose must call it touching and not overlapping.
//  3. THE CORPUS: seeded random poses of every cast shape against every collider kind (a box, a rotated box, a capsule, a sphere, a prism,
//     a rounded prism, an L cut into two pieces, the unit hull), held against TWO references that share nothing with the engine's sweep:
//       a. brute-force sub-stepping through OverlapShapeHits at 2048 samples - the solver's own narrowphase, asked the question the
//          cast answers - which is the "do the cast and the solver agree about contact" guard and the tunnelling guard;
//       b. an independent oracle in double precision (namespace oracle): GJK distance between the shapes, whose first contact time along a
//          translation is the first root of a CONVEX function (ternary search for the bottom of the bowl, then bisection) - nothing in common
//          with conservative advancement, a separating axis or a clip.
//     Every comparison is a SANDWICH, as in S3's oracle: the cast fraction must lie between the first time the shapes come within a few
//     tolerances of touching and the first time they are inside each other by more than the tolerance; where the oracle's two times
//     disagree the shapes graze and either answer is right. The corpus also prints the largest iteration and bisection counts it saw and
//     a hash of every hit's bits, which the laptops compare and nothing pins (the card: pinned only after they agree).
//  4. The pure sweeps (core/ShapeSweep) against an independent terrain oracle over random grids.

#include "TestHarness.hpp"

#include "core/CollisionHull.hpp"
#include "core/CollisionSAT.hpp"
#include "core/Components.hpp"
#include "core/ConvexDecomposition.hpp"
#include "core/ConvexHull.hpp"
#include "core/DetMath.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ShapeSweep.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

using namespace Supersonic;

// CHECK_NEAR takes no tolerance, and most of these are in metres.
#define CHECK_CLOSE(a, b, eps) \
    do { \
        const double _closeA = static_cast<double>(a); \
        const double _closeB = static_cast<double>(b); \
        const double _closeE = static_cast<double>(eps); \
        ::test::report(std::fabs(_closeA - _closeB) <= _closeE, #a " ~= " #b, __FILE__, __LINE__, \
                       "got " + std::to_string(_closeA) + ", expected " + std::to_string(_closeB) + " (within " + std::to_string(_closeE) + ")"); \
    } while (false)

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

// FNV-1a over raw bytes, the hash the engine's own determinism suites use for "every bit".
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

// A deterministic generator that is OURS (std::uniform_real_distribution is implementation-defined, and a corpus that differs between
// libraries is one whose failures cannot be reproduced). Same generator as test_queries, and for the same reason every multi-draw
// expression is in a STATED order: `glm::vec3(f(rng), f(rng), f(rng))` leaves the order open and GCC and Clang disagree.
struct Lcg {
    uint64_t state;
    explicit Lcg(uint64_t seed) : state(seed * 6364136223846793005ull + 1442695040888963407ull) { next(); next(); }
    uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(state >> 33);
    }
    double unit() { return static_cast<double>(next()) / 2147483648.0; }                  // [0, 1)
    double range(double lo, double hi) { return lo + (hi - lo) * unit(); }
    int integer(int lo, int hi) { return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1)); }
    glm::vec3 vec3(double loX, double hiX, double loY, double hiY, double loZ, double hiZ) {
        const double x = range(loX, hiX);
        const double y = range(loY, hiY);
        const double z = range(loZ, hiZ);
        return glm::vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
    }
    bool chance(double p) { return unit() < p; }
};

// ---- Building scenes -----------------------------------------------------------------------

entt::entity makeBox(entt::registry& registry, const glm::vec3& position, const glm::vec3& size = glm::vec3(1.0f),
                     const glm::vec3& rotation = glm::vec3(0.0f), const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    transform.scale = scale;
    registry.emplace<BoxColliderComponent>(entity).size = size;
    return entity;
}

entt::entity makeCapsule(entt::registry& registry, const glm::vec3& position, float radius, float height,
                         const glm::vec3& rotation = glm::vec3(0.0f)) {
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

// A prism: the ring in the local xy plane extruded `depth` along z, as an OBJ in the system's temp directory (the shape of file
// test_physics and test_queries write).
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

// A tag no other process shares: two copies of this suite running at once (a mutation harness runs several) must not write, read and delete the same
// files. (The clock's ticks at the first call, which two processes do not start in the same nanosecond; the address of a function would do on a system
// that randomises them and not on one that does not.)
const std::string& processTag() {
    static const std::string tag = std::to_string(static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()));
    return tag;
}

std::string writePrism(const std::string& name, const std::vector<glm::vec2>& ring, float depth) {
    const std::string path = (std::filesystem::temp_directory_path() / ("supersonic_test_shapecast_" + processTag() + "_" + name + ".obj")).string();
    std::ofstream out(path);
    out << prismObj(ring, depth);
    out.close();
    g_tempFiles.push_back(path);
    return path;
}

entt::entity makeHull(entt::registry& registry, const std::string& path, const glm::vec3& position,
                      const glm::vec3& rotation = glm::vec3(0.0f), const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    transform.scale = scale;
    registry.emplace<ConvexHullColliderComponent>(entity).sourcePath = path;
    return entity;
}

// The rings every test here uses. The triangle's hypotenuse runs (-1,-1) to (1,1): its outward normal is (-0.7071, 0.7071, 0).
const std::vector<glm::vec2> kTriangle = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}};
const std::vector<glm::vec2> kChamfered = {{-1.0f, -0.5f}, {-0.5f, -1.0f}, {0.5f, -1.0f}, {1.0f, -0.5f},
                                           {1.0f, 0.5f},   {0.5f, 1.0f},   {-0.5f, 1.0f}, {-1.0f, 0.5f}};
// An L: the one concave ring, which the decomposition cuts in two (and so the one a "two-piece hull" is).
const std::vector<glm::vec2> kL = {{0.0f, 0.0f}, {2.0f, 0.0f}, {2.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 2.0f}, {0.0f, 2.0f}};
const std::vector<glm::vec2> kSquare = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};

const glm::vec3 kPlusX(1.0f, 0.0f, 0.0f);
const glm::vec3 kMinusX(-1.0f, 0.0f, 0.0f);
const glm::vec3 kPlusY(0.0f, 1.0f, 0.0f);

QueryFilter everything() { return QueryFilter{}; }

QueryFilter withTriggers() {
    QueryFilter filter;
    filter.includeTriggers = true;
    return filter;
}

// ---- The shapes to cast ----------------------------------------------------------------------

PhysicsShape sphere(const glm::vec3& centre, float radius) { return PhysicsShape::MakeSphere(centre, radius); }
PhysicsShape capsule(const glm::vec3& centre, float radius, float height, const glm::mat3& orientation = glm::mat3(1.0f)) {
    return PhysicsShape::MakeCapsule(centre, orientation, radius, height);
}
PhysicsShape box(const glm::vec3& centre, const glm::vec3& half, const glm::mat3& orientation = glm::mat3(1.0f)) {
    return PhysicsShape::MakeBox(centre, orientation, half);
}

glm::mat3 aboutZ(float angle) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    return glm::mat3(glm::vec3(c, s, 0.0f), glm::vec3(-s, c, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
}

glm::mat3 aboutX(float angle) {
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    return glm::mat3(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, c, s), glm::vec3(0.0f, -s, c));
}

ShapeCastHit cast(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion,
                  const QueryFilter& filter = QueryFilter{}) {
    return PhysicsSystem::ShapeCast(registry, shape, motion, filter);
}

PhysicsShape movedTo(PhysicsShape shape, const glm::vec3& centre) {
    shape.centre = centre;
    return shape;
}

// The slack a hit's fraction is allowed against a hand number: the tolerance (at the metre scale of these cases) over the motion.
float fractionSlack(float length) { return 3.0e-4f / length; }

// ================================================================================================
// 1. Hand numbers
// ================================================================================================

// A sphere r=0.5 at the origin moving +10 along x at a sphere r=1 at x=5: the centres meet at 1.5, a travel of 3.5, fraction 0.35. The
// same distance to a box face at x=4, and from a box and a capsule cast at the same targets. Every normal points from the target toward
// the cast shape and every point is ON the target.
void testSphereCastClosedForms() {
    {
        entt::registry registry;
        const entt::entity target = makeSphere(registry, glm::vec3(5.0f, 0.0f, 0.0f), 1.0f);
        const ShapeCastHit hit = cast(registry, sphere(glm::vec3(0.0f), 0.5f), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK(hit.entity == target);
        CHECK_CLOSE(hit.fraction, 0.35f, fractionSlack(10.0f));
        CHECK_CLOSE(hit.distance, 3.5f, 3.0e-4f);
        CHECK(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));
        CHECK_MSG(nearVec(hit.point, glm::vec3(4.0f, 0.0f, 0.0f), 3.0e-4f), "the point is on the target's surface, the sphere's near pole");
        CHECK(!hit.startsOverlapping);
        CHECK_CLOSE(hit.penetration, 0.0f, 0.0f);
        CHECK(hit.converged);
        CHECK(hit.iterations >= 1 && hit.iterations <= 8);
    }
    {
        // Onto a box face: exact.
        entt::registry registry;
        makeBox(registry, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(2.0f));
        const ShapeCastHit hit = cast(registry, sphere(glm::vec3(0.0f), 0.5f), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(hit.fraction, 0.35f, fractionSlack(10.0f));
        CHECK(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));
        CHECK(nearVec(hit.point, glm::vec3(4.0f, 0.0f, 0.0f), 3.0e-4f));
    }
    {
        // A box onto a box face: the near face is at 0.5, the target's at 4, a gap of 3.5.
        entt::registry registry;
        makeBox(registry, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(2.0f));
        const ShapeCastHit hit = cast(registry, box(glm::vec3(0.0f), glm::vec3(0.5f)), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(hit.fraction, 0.35f, fractionSlack(10.0f));
        CHECK(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));
        // Face on face: the point is the centroid of the box's near face, moved onto the target.
        CHECK_MSG(nearVec(hit.point, glm::vec3(4.0f, 0.0f, 0.0f), 3.0e-4f), "the centroid of the support face, on the target");
    }
    {
        // A capsule r=0.5, height 2 (a segment of 1 between two caps) standing at y=3 over a floor whose top is y=0: its foot is at y=2, so
        // it meets the floor after the centre has dropped by 2 - half of a drop of 4.
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
        const ShapeCastHit hit = cast(registry, capsule(glm::vec3(0.0f, 3.0f, 0.0f), 0.5f, 2.0f), glm::vec3(0.0f, -4.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(hit.fraction, 0.5f, fractionSlack(4.0f));
        CHECK_CLOSE(hit.distance, 2.0f, 3.0e-4f);
        CHECK(nearVec(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f)));
        CHECK(nearVec(hit.point, glm::vec3(0.0f, 0.0f, 0.0f), 3.0e-4f));
    }
    {
        // Capsule against capsule, both upright: the surfaces are a radius out from each axis, so the gap is 5 - 0.5 - 0.5 = 4.
        entt::registry registry;
        makeCapsule(registry, glm::vec3(5.0f, 0.0f, 0.0f), 0.5f, 2.0f);
        const ShapeCastHit hit = cast(registry, capsule(glm::vec3(0.0f), 0.5f, 2.0f), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(hit.fraction, 0.4f, fractionSlack(10.0f));
        CHECK(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));
    }
    {
        // A box onto a sphere target (the box is the capsule oracle's other argument) and a box onto a capsule target.
        entt::registry registry;
        makeSphere(registry, glm::vec3(5.0f, 0.0f, 0.0f), 1.0f);
        const ShapeCastHit hit = cast(registry, box(glm::vec3(0.0f), glm::vec3(0.5f)), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(hit.fraction, 0.35f, fractionSlack(10.0f));
        CHECK(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));
        CHECK(nearVec(hit.point, glm::vec3(4.0f, 0.0f, 0.0f), 3.0e-4f));

        entt::registry other;
        makeCapsule(other, glm::vec3(5.0f, 0.0f, 0.0f), 0.5f, 3.0f);
        const ShapeCastHit second = cast(other, box(glm::vec3(0.0f), glm::vec3(0.5f)), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(second.hit);
        CHECK_CLOSE(second.fraction, 0.4f, fractionSlack(10.0f));
        CHECK(nearVec(second.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));
    }
    {
        // Onto a hull (a unit square prism, a box as a hull): the face at x = 4.
        const std::string square = writePrism("square_closed_form", kSquare, 2.0f);
        entt::registry registry;
        makeHull(registry, square, glm::vec3(5.0f, 0.0f, 0.0f));
        const ShapeCastHit hit = cast(registry, sphere(glm::vec3(0.0f), 0.5f), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(hit.fraction, 0.35f, fractionSlack(10.0f));
        CHECK(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f)));
        CHECK(nearVec(hit.point, glm::vec3(4.0f, 0.0f, 0.0f), 3.0e-4f));
        const ShapeCastHit boxHit = cast(registry, box(glm::vec3(0.0f), glm::vec3(0.5f)), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(boxHit.hit);
        CHECK_CLOSE(boxHit.fraction, 0.35f, fractionSlack(10.0f));
        const ShapeCastHit capsuleHit = cast(registry, capsule(glm::vec3(0.0f), 0.5f, 2.0f), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(capsuleHit.hit);
        CHECK_CLOSE(capsuleHit.fraction, 0.35f, fractionSlack(10.0f));
    }
    {
        // A miss: the motion stops short, and one that passes beside.
        entt::registry registry;
        makeSphere(registry, glm::vec3(5.0f, 0.0f, 0.0f), 1.0f);
        CHECK(!cast(registry, sphere(glm::vec3(0.0f), 0.5f), glm::vec3(3.0f, 0.0f, 0.0f)).hit);
        CHECK(!cast(registry, sphere(glm::vec3(0.0f, 2.0f, 0.0f), 0.5f), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
        // Just short and just enough: the target's near surface is 3.5 away.
        CHECK(!cast(registry, sphere(glm::vec3(0.0f), 0.5f), glm::vec3(3.4f, 0.0f, 0.0f)).hit);
        const ShapeCastHit atTheEnd = cast(registry, sphere(glm::vec3(0.0f), 0.5f), glm::vec3(3.5f + 5.0e-5f, 0.0f, 0.0f));
        CHECK_MSG(atTheEnd.hit, "a touch at the very end of the motion is a hit");
        CHECK_CLOSE(atTheEnd.fraction, 1.0f, 1.0e-4f);
    }
}

// Touching is not overlapping, and a shape that touches only hits what it moves INTO. An axis-aligned floor first (exact), then a floor
// that rises toward +x at 0.3 rad: along its tangent is grazing (the motion's component along the normal is float noise, below
// kGrazingCos), a horizontal cast uphill approaches at sin(0.3) and hits at distance 0, one downhill separates.
void testTouchingGrazingAndSeparatingAreNotHits() {
    {
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
        const PhysicsShape resting = sphere(glm::vec3(0.0f, 0.5f, 0.0f), 0.5f);
        CHECK_MSG(!cast(registry, resting, glm::vec3(2.0f, 0.0f, 0.0f)).hit, "casting along a surface it touches is not a hit");
        CHECK_MSG(!cast(registry, resting, glm::vec3(0.0f, 2.0f, 0.0f)).hit, "casting away from it is not a hit");
        CHECK(!cast(registry, resting, glm::vec3(1.0f, 1.0f, 0.0f)).hit);
        const ShapeCastHit down = cast(registry, resting, glm::vec3(0.0f, -2.0f, 0.0f));
        CHECK_MSG(down.hit, "casting into it is");
        CHECK_CLOSE(down.fraction, 0.0f, 1.0e-4f);
        CHECK_CLOSE(down.distance, 0.0f, 3.0e-4f);
        CHECK(!down.startsOverlapping);
        CHECK(nearVec(down.normal, kPlusY));
        // The same from a box and a capsule, each touching the floor.
        const PhysicsShape restingBox = box(glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f));
        CHECK(!cast(registry, restingBox, glm::vec3(2.0f, 0.0f, 0.0f)).hit);
        CHECK(!cast(registry, restingBox, glm::vec3(0.0f, 2.0f, 0.0f)).hit);
        CHECK(cast(registry, restingBox, glm::vec3(0.0f, -2.0f, 0.0f)).hit);
        const PhysicsShape restingCapsule = capsule(glm::vec3(0.0f, 1.0f, 0.0f), 0.5f, 2.0f);
        CHECK(!cast(registry, restingCapsule, glm::vec3(2.0f, 0.0f, 0.0f)).hit);
        CHECK(!cast(registry, restingCapsule, glm::vec3(0.0f, 2.0f, 0.0f)).hit);
        CHECK(cast(registry, restingCapsule, glm::vec3(0.0f, -2.0f, 0.0f)).hit);
    }
    {
        // A floor turned 0.3 rad about z: its top face has the normal (-sin, cos, 0) and passes 0.5 along it from the centre. A sphere of
        // radius 0.5 at 1.0 along the normal touches it.
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f), glm::vec3(20.0f, 1.0f, 20.0f), glm::vec3(0.0f, 0.0f, 0.3f));
        const float s = std::sin(0.3f);
        const float c = std::cos(0.3f);
        const glm::vec3 normal(-s, c, 0.0f);
        const PhysicsShape resting = sphere(normal * 1.0f, 0.5f);
        const glm::vec3 tangent(c, s, 0.0f);
        CHECK_MSG(!cast(registry, resting, tangent * 3.0f).hit, "along the tilted floor's tangent: grazing, not a hit");
        CHECK_MSG(!cast(registry, resting, -tangent * 3.0f).hit, "along it the other way");
        const ShapeCastHit uphill = cast(registry, resting, glm::vec3(2.0f, 0.0f, 0.0f));
        CHECK_MSG(uphill.hit, "horizontally uphill the motion approaches the surface at sin(0.3): a hit, at distance 0");
        CHECK_CLOSE(uphill.distance, 0.0f, 3.0e-4f);
        CHECK(!uphill.startsOverlapping);
        CHECK(nearVec(uphill.normal, normal, 2.0e-4f));
        CHECK_MSG(!cast(registry, resting, glm::vec3(-2.0f, 0.0f, 0.0f)).hit, "horizontally downhill the shape separates");
        // The grazing threshold itself, kGrazingCos = 1e-4: a motion that leans into the surface by 5e-5 radians is a slide, one that leans by 2e-4 is
        // an approach (a shallow one), in both directions along the tangent.
        for (const float lean : {5.0e-5f, -5.0e-5f}) {
            const glm::vec3 slide = (tangent * std::cos(lean) - normal * std::sin(lean)) * 3.0f;
            CHECK_MSG(!cast(registry, resting, slide).hit, "leaning 5e-5 radians into the surface: still a slide");
            CHECK_MSG(!cast(registry, resting, -slide).hit, "and the other way along it");
        }
        const glm::vec3 shallow = (tangent * std::cos(2.0e-4f) - normal * std::sin(2.0e-4f)) * 3.0f;
        const ShapeCastHit shallowHit = cast(registry, resting, shallow);
        CHECK_MSG(shallowHit.hit && shallowHit.distance < 3.0e-4f, "leaning 2e-4 radians into it: an approach, and it is touching");
    }
}

// A box that is just inside the solver's resting band is touching; one deeper is overlapping; and every depth in between is the option's.
void testInitialOverlapIsReportedAtZeroOrSkipped() {
    {
        // A box of half 1 at the origin, and a sphere of radius 0.5 buried 0.1 in its +x face.
        entt::registry registry;
        const entt::entity wall = makeBox(registry, glm::vec3(0.0f), glm::vec3(2.0f));
        const entt::entity farther = makeBox(registry, glm::vec3(6.0f, 0.0f, 0.0f), glm::vec3(2.0f));
        const PhysicsShape buried = sphere(glm::vec3(1.4f, 0.0f, 0.0f), 0.5f);

        const ShapeCastHit hit = cast(registry, buried, glm::vec3(2.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK(hit.entity == wall);
        CHECK(hit.startsOverlapping);
        CHECK_CLOSE(hit.fraction, 0.0f, 0.0f);
        CHECK_CLOSE(hit.distance, 0.0f, 0.0f);
        CHECK_CLOSE(hit.penetration, 0.1f, 1.0e-3f);
        CHECK_MSG(nearVec(hit.normal, kPlusX, 1.0e-3f), "the push-out direction, from the box toward the sphere");
        CHECK(hit.converged);

        // reportInitialOverlap = false skips the wall the shape is inside and goes on to the next one: the second box's face is at x = 5, so the
        // centre has to reach 4.5, a travel of 3.1.
        ShapeCastOptions skip;
        skip.reportInitialOverlap = false;
        const ShapeCastHit past = PhysicsSystem::ShapeCast(registry, buried, glm::vec3(10.0f, 0.0f, 0.0f), everything(), skip);
        CHECK(past.hit);
        CHECK(past.entity == farther);
        CHECK(!past.startsOverlapping);
        CHECK_CLOSE(past.distance, 3.1f, 1.0e-3f);
    }
    {
        // Inside the band: buried 0.003 is resting. Moving into the face hits at distance 0 without startsOverlapping; along it and away do not.
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f), glm::vec3(2.0f));
        const PhysicsShape resting = sphere(glm::vec3(1.497f, 0.0f, 0.0f), 0.5f);
        const ShapeCastHit into = cast(registry, resting, glm::vec3(-1.0f, 0.0f, 0.0f));
        CHECK(into.hit);
        CHECK(!into.startsOverlapping);
        CHECK_CLOSE(into.distance, 0.0f, 3.0e-4f);
        CHECK_CLOSE(into.penetration, 0.0f, 0.0f);
        CHECK(!cast(registry, resting, glm::vec3(1.0f, 0.0f, 0.0f)).hit);
        CHECK(!cast(registry, resting, glm::vec3(0.0f, 1.0f, 0.0f)).hit);
        CHECK(!cast(registry, resting, glm::vec3(0.0f, 0.0f, 3.0f)).hit);

        // The option moves the line: with a band of 0 the same 3 mm is an overlap.
        ShapeCastOptions strict;
        strict.initialOverlapDepth = 0.0f;
        const ShapeCastHit overlapping = PhysicsSystem::ShapeCast(registry, resting, glm::vec3(1.0f, 0.0f, 0.0f), everything(), strict);
        CHECK(overlapping.hit);
        CHECK(overlapping.startsOverlapping);
        CHECK_CLOSE(overlapping.penetration, 0.003f, 1.0e-3f);
        // And a wide one calls 0.1 resting.
        ShapeCastOptions wide;
        wide.initialOverlapDepth = 0.2f;
        const ShapeCastHit deepRest = PhysicsSystem::ShapeCast(registry, sphere(glm::vec3(1.4f, 0.0f, 0.0f), 0.5f),
                                                               glm::vec3(1.0f, 0.0f, 0.0f), everything(), wide);
        CHECK(!deepRest.hit);
    }
    {
        // Under terrain within its thickness reports the same way: the default grid, a sphere whose centre is 0.2 under the surface.
        entt::registry registry;
        const entt::entity ground = registry.create();
        registry.emplace<TransformComponent>(ground);
        const auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
        const Heightfield* field = HeightfieldCache::For(registry).Get(collider);
        CHECK(field != nullptr);
        if (field != nullptr) {
            float surface = 0.0f;
            CHECK(field->HeightAt(0.0f, 0.0f, surface));
            const ShapeCastHit hit = cast(registry, sphere(glm::vec3(0.0f, surface - 0.2f, 0.0f), 0.5f), glm::vec3(0.0f, 2.0f, 0.0f));
            CHECK(hit.hit);
            CHECK(hit.entity == ground);
            CHECK(hit.startsOverlapping);
            CHECK_CLOSE(hit.fraction, 0.0f, 0.0f);
            CHECK_CLOSE(hit.penetration, 0.7f, 2.0e-2f);
            CHECK_MSG(hit.normal.y > 0.8f, "up, out of the top of the hill");
        }
    }
}

// ---- ShapeCastAll, the filters and the accept hook ----------------------------------------------

struct Recorder {
    std::vector<entt::entity> seen;
    std::vector<float> fractions;
    entt::entity rejected{entt::null};
    bool rejectFirst{false};
};

bool recordAndReject(void* user, const ShapeCastHit& candidate) {
    auto* recorder = static_cast<Recorder*>(user);
    recorder->seen.push_back(candidate.entity);
    recorder->fractions.push_back(candidate.fraction);
    if (recorder->rejectFirst && recorder->seen.size() == 1) {
        recorder->rejected = candidate.entity;
        return false;
    }
    return recorder->rejected != candidate.entity;
}

void testShapeCastAllIsSortedOnceEachAndHonoursFilters() {
    const std::string ell = writePrism("L_for_cast_all", kL, 2.0f);
    entt::registry registry;
    // Created in a scrambled order, so the order of the answer is the fractions' and not the creation's. x = 3, 6, 9 are boxes; the L (two
    // pieces) is at x = 12, its near face at x = 12 (the ring runs 0..2 in x and y).
    const entt::entity c = makeBox(registry, glm::vec3(9.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    const entt::entity a = makeBox(registry, glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    const entt::entity l = makeHull(registry, ell, glm::vec3(12.0f, -0.5f, 0.0f));
    const entt::entity b = makeBox(registry, glm::vec3(6.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    const PhysicsShape shape = sphere(glm::vec3(0.0f), 0.25f);
    const glm::vec3 motion(20.0f, 0.0f, 0.0f);

    std::vector<ShapeCastHit> hits;
    PhysicsSystem::ShapeCastAll(registry, shape, motion, everything(), ShapeCastOptions{}, hits);
    CHECK_EQ(hits.size(), size_t{4});
    if (hits.size() == 4) {
        CHECK(hits[0].entity == a);
        CHECK(hits[1].entity == b);
        CHECK(hits[2].entity == c);
        CHECK_MSG(hits[3].entity == l, "a two-piece hull answers once, as one entity");
        for (size_t i = 1; i < hits.size(); ++i) CHECK_MSG(hits[i - 1].fraction <= hits[i].fraction, "ascending fraction");
        CHECK_CLOSE(hits[0].distance, 1.75f, 1.0e-3f);   // the near face is at x = 2, minus the radius
        CHECK_CLOSE(hits[1].distance, 4.75f, 1.0e-3f);
        CHECK_CLOSE(hits[2].distance, 7.75f, 1.0e-3f);
        CHECK_CLOSE(hits[3].distance, 11.75f, 1.0e-3f);
    }

    // It APPENDS, as RaycastAll does.
    std::vector<ShapeCastHit> appended(1);
    PhysicsSystem::ShapeCastAll(registry, shape, motion, everything(), ShapeCastOptions{}, appended);
    CHECK_EQ(appended.size(), size_t{5});

    // maxHits keeps the NEAREST n, and the single cast is the first of them, whatever order the entities were made in.
    std::vector<ShapeCastHit> two;
    PhysicsSystem::ShapeCastAll(registry, shape, motion, everything(), ShapeCastOptions{}, two, 2);
    CHECK_EQ(two.size(), size_t{2});
    if (two.size() == 2 && hits.size() == 4) CHECK(two[0].entity == hits[0].entity && two[1].entity == hits[1].entity);
    const ShapeCastHit first = cast(registry, shape, motion);
    CHECK(first.hit);
    CHECK(first.entity == a);
    if (!hits.empty()) CHECK_EQ(bitsOf(first.fraction), bitsOf(hits[0].fraction));

    // A one-way-platform style re-cast: ignore the first and the next is found.
    QueryFilter ignoreFirst;
    ignoreFirst.ignore = a;
    const ShapeCastHit second = cast(registry, shape, motion, ignoreFirst);
    CHECK(second.entity == b);

    // A trigger volume is skipped unless asked for, and flagged when it is.
    registry.get<BoxColliderComponent>(b).isTrigger = true;
    const ShapeCastHit skipsTrigger = cast(registry, shape, motion, ignoreFirst);
    CHECK(skipsTrigger.entity == c);
    const ShapeCastHit seesTrigger = cast(registry, shape, motion, [&] { QueryFilter f = withTriggers(); f.ignore = a; return f; }());
    CHECK(seesTrigger.entity == b);
    CHECK(seesTrigger.isTrigger);
    registry.get<BoxColliderComponent>(b).isTrigger = false;

    // layerMask: the second box is on layer 2 only.
    registry.get<BoxColliderComponent>(b).layer = 2u;
    QueryFilter layer1;
    layer1.layerMask = 1u;
    layer1.ignore = a;
    CHECK(cast(registry, shape, motion, layer1).entity == c);
    QueryFilter layer2;
    layer2.layerMask = 2u;
    CHECK(cast(registry, shape, motion, layer2).entity == b);
    QueryFilter nothing;
    nothing.layerMask = 0u;
    CHECK_MSG(!cast(registry, shape, motion, nothing).hit, "a mask of 0 sees nothing");
    registry.get<BoxColliderComponent>(b).layer = 1u;

    // ForMover's two-sided rule: a mover on layer 4 that collides with layer 1 sees the boxes (they collide with everything) but not a box
    // that collides with layer 1 only.
    registry.get<BoxColliderComponent>(a).collidesWith = 1u;
    const entt::entity mover = registry.create();
    registry.emplace<TransformComponent>(mover);
    auto& moverBox = registry.emplace<BoxColliderComponent>(mover);
    moverBox.layer = 4u;
    moverBox.collidesWith = 1u;
    const QueryFilter forMover = QueryFilter::ForMover(registry, mover);
    const ShapeCastHit asMover = cast(registry, shape, motion, forMover);
    CHECK_MSG(asMover.hit && asMover.entity == b, "the first box does not collide with the mover's layer, so the mover's cast passes it");
    registry.get<BoxColliderComponent>(a).collidesWith = CollisionLayer::kAll;
}

// Two hits at exactly the same fraction go to the collider gathered FIRST (the solver's walk: boxes, then capsules, then spheres, then hulls), in both
// ShapeCastAll's order and ShapeCast's answer: a strict total order, so the same on every machine and library.
void testEqualFractionsGoToTheColliderGatheredFirst() {
    entt::registry registry;
    // Three boxes at one place, created in an order that is not their gather order (a sphere before a box): the boxes are gathered first, in creation order.
    const entt::entity ball = makeSphere(registry, glm::vec3(5.0f, 0.0f, 0.0f), 1.0f);
    const entt::entity first = makeBox(registry, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    const entt::entity second = makeBox(registry, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    // The sphere reaches its surface later (x = 4 for the boxes, 4 for the ball's near pole: the same), so all three tie when the ball's radius is 1.
    const PhysicsShape shape = sphere(glm::vec3(0.0f), 0.25f);
    // The gather order is the solver's own, and EnTT walks a pool from its newest member to its oldest: the walk itself says which box is first.
    std::vector<entt::entity> gathered;
    PhysicsSystem::OverlapShape(registry, sphere(glm::vec3(5.0f, 0.0f, 0.0f), 20.0f), gathered, everything());
    CHECK_EQ(gathered.size(), size_t{3});
    std::vector<entt::entity> boxes;
    for (const entt::entity e : gathered) if (e == first || e == second) boxes.push_back(e);
    CHECK_EQ(boxes.size(), size_t{2});
    std::vector<ShapeCastHit> hits;
    PhysicsSystem::ShapeCastAll(registry, shape, glm::vec3(10.0f, 0.0f, 0.0f), everything(), ShapeCastOptions{}, hits);
    CHECK_EQ(hits.size(), size_t{3});
    if (hits.size() == 3 && boxes.size() == 2) {
        CHECK_MSG(bitsOf(hits[0].fraction) == bitsOf(hits[1].fraction), "the boxes tie to the bit");
        CHECK_MSG(hits[0].entity == boxes[0] && hits[1].entity == boxes[1], "a tie goes to the collider the walk reached first");
        CHECK_MSG(hits[2].entity == ball, "the sphere is gathered after the boxes, and its fraction is the same or later");
    }
    if (boxes.size() == 2) CHECK(cast(registry, shape, glm::vec3(10.0f, 0.0f, 0.0f)).entity == boxes[0]);
}

// The accept hook (S2's controller and S35's one-way platforms). A rejected candidate is skipped and the cast goes on to the next, in
// order, nearest first.
void testARejectedHitContinuesToTheNextHit() {
    entt::registry registry;
    const entt::entity a = makeBox(registry, glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    const entt::entity b = makeBox(registry, glm::vec3(6.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    const entt::entity c = makeBox(registry, glm::vec3(9.0f, 0.0f, 0.0f), glm::vec3(2.0f));
    const PhysicsShape shape = sphere(glm::vec3(0.0f), 0.25f);
    const glm::vec3 motion(20.0f, 0.0f, 0.0f);

    Recorder recorder;
    recorder.rejectFirst = true;
    ShapeCastOptions options;
    options.accept = recordAndReject;
    options.acceptUser = &recorder;

    const ShapeCastHit hit = PhysicsSystem::ShapeCast(registry, shape, motion, everything(), options);
    CHECK(hit.hit);
    CHECK_MSG(hit.entity == b, "the first candidate was rejected: the cast continues past it");
    CHECK_EQ(recorder.seen.size(), size_t{2});
    if (recorder.seen.size() == 2) {
        CHECK(recorder.seen[0] == a);
        CHECK(recorder.seen[1] == b);
        CHECK_MSG(recorder.fractions[0] <= recorder.fractions[1], "candidates are offered nearest first");
    }

    // ShapeCastAll offers every target once, in order, and keeps the accepted ones.
    Recorder all;
    all.rejectFirst = true;
    ShapeCastOptions allOptions;
    allOptions.accept = recordAndReject;
    allOptions.acceptUser = &all;
    std::vector<ShapeCastHit> hits;
    PhysicsSystem::ShapeCastAll(registry, shape, motion, everything(), allOptions, hits);
    CHECK_EQ(hits.size(), size_t{2});
    CHECK_EQ(all.seen.size(), size_t{3});
    if (hits.size() == 2) CHECK(hits[0].entity == b && hits[1].entity == c);

    // maxHits counts the ACCEPTED hits: the nearest one that was accepted, and not the nearest one that was offered.
    Recorder cut;
    cut.rejectFirst = true;
    ShapeCastOptions cutOptions;
    cutOptions.accept = recordAndReject;
    cutOptions.acceptUser = &cut;
    std::vector<ShapeCastHit> one;
    PhysicsSystem::ShapeCastAll(registry, shape, motion, everything(), cutOptions, one, 1);
    CHECK_EQ(one.size(), size_t{1});
    if (one.size() == 1) CHECK(one[0].entity == b);
    CHECK_EQ(cut.seen.size(), size_t{2});   // it stopped asking once it had what it was asked for

    // Rejecting everything is no hit; accepting everything is the plain cast.
    struct Always { static bool no(void*, const ShapeCastHit&) { return false; } };
    ShapeCastOptions rejectAll;
    rejectAll.accept = &Always::no;
    const ShapeCastHit none = PhysicsSystem::ShapeCast(registry, shape, motion, everything(), rejectAll);
    CHECK(!none.hit);
    CHECK_MSG(none.fraction == 1.0f && none.entity == entt::entity{entt::null} && none.distance == 0.0f && !none.startsOverlapping && none.converged,
              "no hit is the default record: fraction 1, no entity, nothing else set");
    CHECK(PhysicsSystem::ShapeCast(registry, shape, motion, everything(), ShapeCastOptions{}).entity == a);
}

// A character of a 2D game on this 3D solver: a 0.3 x 0.6 box locked to the plane z = 0, against the 45-degree prism Magic Portals writes
// its slopes as, then a floor and a wall, then a capsule into a chamfered corner. The normals are what a controller slides along.
void testAPlaneLockedPlatformerCharacterCast() {
    const std::string slope = writePrism("platformer_slope", kTriangle, 1.0f);
    const std::string octagon = writePrism("platformer_octagon", kChamfered, 1.0f);
    {
        // The hypotenuse runs (-1,-1) to (1,1); its outward normal is (-0.7071, 0.7071, 0). The character starts up and to the left of it
        // and moves straight down onto it: it lands on the corner that is lowest along -normal, the bottom right.
        entt::registry registry;
        makeHull(registry, slope, glm::vec3(0.0f));
        const entt::entity character = registry.create();
        registry.emplace<TransformComponent>(character).position = glm::vec3(-0.5f, 1.5f, 0.0f);
        registry.emplace<BoxColliderComponent>(character).size = glm::vec3(0.3f, 0.6f, 1.0f);
        auto& body = registry.emplace<RigidBodyComponent>(character);
        body.lockPosition = glm::bvec3(false, false, true);
        body.freezeRotation = true;

        PhysicsShape shape;
        CHECK(PhysicsShape::OfEntity(registry, character, shape));
        QueryFilter filter = QueryFilter::ForMover(registry, character);
        const ShapeCastHit hit = cast(registry, shape, glm::vec3(0.0f, -4.0f, 0.0f), filter);
        CHECK(hit.hit);
        CHECK_MSG(nearVec(hit.normal, glm::vec3(-0.70710678f, 0.70710678f, 0.0f), 1.0e-4f), "the slope's normal");
        // The bottom-right corner (x + 0.15, y - 0.3) meets the plane y = x: 1.5 - d - 0.3 = -0.5 + 0.15 -> d = 1.5 - 0.3 + 0.35 = 1.55.
        CHECK_CLOSE(hit.distance, 1.55f, 1.0e-3f);
        CHECK_MSG(nearVec(hit.point, glm::vec3(-0.35f, -0.35f, 0.0f), 2.0e-3f), "the corner's contact, on the slope");
    }
    {
        // Down onto a floor, then horizontally into a wall: the two normals, each exact.
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 1.0f));
        makeBox(registry, glm::vec3(5.0f, 2.0f, 0.0f), glm::vec3(1.0f, 4.0f, 1.0f));
        const PhysicsShape character = box(glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.15f, 0.3f, 0.5f));
        const ShapeCastHit landing = cast(registry, character, glm::vec3(0.0f, -5.0f, 0.0f));
        CHECK(landing.hit);
        CHECK(nearVec(landing.normal, kPlusY));
        CHECK_CLOSE(landing.distance, 1.7f, 1.0e-3f);
        const ShapeCastHit walking = cast(registry, movedTo(character, glm::vec3(0.0f, 0.3f, 0.0f)), glm::vec3(8.0f, 0.0f, 0.0f));
        CHECK(walking.hit);
        CHECK(nearVec(walking.normal, kMinusX));
        CHECK_CLOSE(walking.distance, 4.5f - 0.15f, 1.0e-3f);   // the wall's face is at x = 4.5, the box's own at +0.15
    }
    {
        // A capsule (a sphere of 0.2 here, a capsule of height 0.4) walks into the lower left chamfer of an octagon: the face between
        // (-1,-0.5) and (-0.5,-1), outward normal (-0.7071,-0.7071). It meets the face line x + y = -1.5 where the centre is r away from it.
        entt::registry registry;
        makeHull(registry, octagon, glm::vec3(0.0f));
        const ShapeCastHit hit = cast(registry, capsule(glm::vec3(-3.0f, -0.9f, 0.0f), 0.2f, 0.4f), glm::vec3(4.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        const float meet = -0.6f - 0.2f * std::sqrt(2.0f);
        CHECK_CLOSE(hit.distance, meet + 3.0f, 1.0e-3f);
        CHECK(nearVec(hit.normal, glm::vec3(-0.70710678f, -0.70710678f, 0.0f), 2.0e-4f));
    }
}

// ---- Thin walls ----------------------------------------------------------------------------

// A wall 0.01 m thick and a motion of 12 m: a sphere, a capsule and a box each stop at the wall's face for every direction in a fan, and
// the same fan through a thin hull turned a quarter turn. (A conservative step is bounded by the gap, never the motion, which is the whole
// of why nothing tunnels; the corpus holds it for the general case.)
void testNothingTunnelsThroughAThinWall() {
    const std::string thin = writePrism("thin_wall", {{-0.005f, -2.0f}, {0.005f, -2.0f}, {0.005f, 2.0f}, {-0.005f, 2.0f}}, 4.0f);
    for (int hull = 0; hull < 2; ++hull) {
        entt::registry registry;
        const entt::entity wall = hull == 0 ? makeBox(registry, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(0.01f, 4.0f, 4.0f))
                                            : makeHull(registry, thin, glm::vec3(5.0f, 0.0f, 0.0f));
        for (int kind = 0; kind < 3; ++kind) {
            for (int step = -2; step <= 2; ++step) {
                const float angle = static_cast<float>(step) * glm::radians(10.0f);
                const glm::vec3 motion = 12.0f * glm::vec3(std::cos(angle), 0.0f, std::sin(angle));
                const PhysicsShape shape = kind == 0   ? sphere(glm::vec3(0.0f), 0.2f)
                                           : kind == 1 ? capsule(glm::vec3(0.0f), 0.2f, 1.0f)
                                                       : box(glm::vec3(0.0f), glm::vec3(0.2f));
                const ShapeCastHit hit = cast(registry, shape, motion);
                CHECK_MSG(hit.hit, "the wall is hit, however the fan leans");
                if (!hit.hit) continue;
                CHECK(hit.entity == wall);
                // The wall's face is x = 4.995 and every shape is 0.2 wide in x: the centre reaches 4.795, along a ray that leans by `angle`.
                CHECK_CLOSE(hit.distance, 4.795f / std::cos(angle), 2.0e-3f);
                CHECK(nearVec(hit.normal, kMinusX, 1.0e-3f));
            }
        }
    }
    {
        // A diagonal pass at a hull's EDGE: a square prism turned 45 degrees about y shows the shape an edge, and a sphere that is aimed at
        // the edge stops there and one aimed a hair to the side of it, past the silhouette, does not.
        const std::string square = writePrism("diagonal_edge", kSquare, 2.0f);
        entt::registry registry;
        makeHull(registry, square, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(0.0f, glm::quarter_pi<float>(), 0.0f));
        // The hull's half diagonal is sqrt(2): the edge nearest the sphere is at x = 5 - sqrt(2) = 3.5858, at z = 0.
        const ShapeCastHit onTheEdge = cast(registry, sphere(glm::vec3(0.0f), 0.1f), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(onTheEdge.hit);
        CHECK_CLOSE(onTheEdge.distance, 5.0f - std::sqrt(2.0f) - 0.1f, 1.0e-3f);
        CHECK(nearVec(onTheEdge.normal, kMinusX, 2.0e-3f));
        // Aimed past the silhouette (the diamond is sqrt(2) + the radius from the centre line), a sphere at z = 2.2 misses it.
        CHECK(!cast(registry, sphere(glm::vec3(0.0f, 0.0f, 2.2f), 0.1f), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    }
}

// ---- A world 500 m from the origin ---------------------------------------------------------

// The closed forms again with every coordinate offset by (500, 0, 500). One float step there is 6e-5 m: an absolute tolerance of 1e-4 sits
// at about two ulps and a loop that wants a gap under it stops converging. The tolerance is scale-aware (about 1e-3 m at 500 m), so the
// casts still converge, in a handful of steps, to within it of the hand number.
void testACastAtFiveHundredMetresStillConverges() {
    const glm::vec3 offset(500.0f, 0.0f, 500.0f);
    CHECK_MSG(ShapeSweep::Tolerance(500.0f) > 5.0e-4f && ShapeSweep::Tolerance(500.0f) < 2.0e-3f, "about 1 mm at 500 m");
    CHECK_MSG(ShapeSweep::Tolerance(1000.0f) > 1.0e-3f && ShapeSweep::Tolerance(1000.0f) < 4.0e-3f, "about 2 mm at 1000 m");
    CHECK_CLOSE(ShapeSweep::Tolerance(0.0f), kShapeCastTolerance, 0.0f);
    CHECK_CLOSE(ShapeSweep::Tolerance(3.0f), kShapeCastTolerance, 0.0f);

    struct Case { PhysicsShape shape; float expected; };
    const Case sphereCase{sphere(offset, 0.5f), 3.5f};
    const Case boxCase{box(offset, glm::vec3(0.5f)), 3.5f};
    const Case capsuleCase{capsule(offset, 0.5f, 2.0f), 3.5f};
    for (const Case* c : {&sphereCase, &boxCase, &capsuleCase}) {
        {
            entt::registry registry;
            makeBox(registry, offset + glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(2.0f));
            const ShapeCastHit hit = cast(registry, c->shape, glm::vec3(10.0f, 0.0f, 0.0f));
            CHECK(hit.hit);
            CHECK(hit.converged);
            CHECK(hit.iterations <= 8);
            CHECK_CLOSE(hit.distance, c->expected, 3.0e-3f);
            CHECK(nearVec(hit.normal, kMinusX, 1.0e-3f));
        }
        {
            entt::registry registry;
            makeSphere(registry, offset + glm::vec3(5.0f, 0.0f, 0.0f), 1.0f);
            const ShapeCastHit hit = cast(registry, c->shape, glm::vec3(10.0f, 0.0f, 0.0f));
            CHECK(hit.hit);
            CHECK(hit.converged);
            CHECK(hit.iterations <= 8);
            // A capsule or a box against a sphere: the gap is 5 - 1 - the shape's half extent along x, which is 0.5 for all three.
            CHECK_CLOSE(hit.distance, 3.5f, 3.0e-3f);
        }
    }
    {
        // The settled-floor case: a capsule dropped onto a floor 500 m out.
        entt::registry registry;
        makeBox(registry, offset + glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
        const ShapeCastHit hit = cast(registry, capsule(offset + glm::vec3(0.0f, 3.0f, 0.0f), 0.5f, 2.0f), glm::vec3(0.0f, -4.0f, 0.0f));
        CHECK(hit.hit);
        CHECK(hit.converged);
        CHECK_CLOSE(hit.distance, 2.0f, 3.0e-3f);
    }
}

// ---- Terrain through the registry ---------------------------------------------------------------

// The terrain model of the solver, in the default grid (64 x 64, two flat triangles a cell, the surface of HeightAt, not the analytic sine).
void testSweepAgainstTerrainThroughTheRegistry() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground);
    const auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
    const Heightfield* field = HeightfieldCache::For(registry).Get(collider);
    CHECK(field != nullptr);
    if (field == nullptr) return;

    // A sphere dropped on the hills: the centre stops where its distance from the triangle's plane is the radius, which on a slope of unit
    // normal n is r / n.y above the surface straight below it (the foot of the perpendicular is a little downhill of that). Taken only where
    // that foot lies in the same triangle, so the plane is the right one to measure against.
    int checked = 0;
    for (const glm::vec2 xz : {glm::vec2(0.31f, 0.27f), glm::vec2(4.4f, -3.1f), glm::vec2(-6.2f, 7.4f), glm::vec2(10.1f, 2.3f), glm::vec2(-12.7f, -9.6f),
                               glm::vec2(15.3f, 11.2f), glm::vec2(-3.4f, 14.6f), glm::vec2(7.7f, -13.3f)}) {
        float height = 0.0f;
        glm::vec3 corners[3];
        glm::vec3 normal(0.0f);
        if (!field->HeightAt(xz.x, xz.y, height) || !field->TriangleAt(xz.x, xz.y, corners, normal)) continue;
        const float radius = 0.4f;
        // The sphere's contact point is on the plane at the centre minus normal * radius; it must sit in the same triangle.
        const glm::vec3 centreAtContact = glm::vec3(xz.x, height + radius / normal.y, xz.y);
        const glm::vec3 contact = centreAtContact - normal * radius;
        glm::vec3 other[3];
        glm::vec3 otherNormal(0.0f);
        if (!field->TriangleAt(contact.x, contact.z, other, otherNormal) || !nearVec(other[0], corners[0], 1.0e-6f) ||
            !nearVec(other[1], corners[1], 1.0e-6f) || !nearVec(other[2], corners[2], 1.0e-6f)) {
            continue;
        }
        const float startY = height + 5.0f;
        const ShapeCastHit hit = cast(registry, sphere(glm::vec3(xz.x, startY, xz.y), radius), glm::vec3(0.0f, -10.0f, 0.0f));
        CHECK(hit.hit);
        CHECK(hit.entity == ground);
        CHECK_CLOSE(hit.fraction, (startY - (height + radius / normal.y)) / 10.0f, 1.0e-3f);
        CHECK_MSG(nearVec(hit.normal, normal, 1.0e-3f), "the face's normal, not an edge's");
        CHECK_MSG(nearVec(hit.point, contact, 2.0e-3f), "the contact is on the surface, below the centre by the radius along the normal");
        CHECK(!hit.startsOverlapping);
        ++checked;
    }
    CHECK_MSG(checked >= 4, "the spots chosen put the foot in the triangle often enough to be worth the case");
}

// The pure sweeps against a grid built by hand, where every number is a plane or a vertex. Width 5: the vertices are at x = i - 2.5, so
// column 2 is the ridge at x = -0.5, one unit high, and the cell between columns 1 and 2 is the plane y = x + 1.5 (normal (-1, 1, 0)/sqrt 2).
Heightfield ridgeField() {
    std::vector<float> heights(25, 0.0f);
    for (int z = 0; z < 5; ++z) heights[static_cast<size_t>(z) * 5 + 2] = 1.0f;
    Heightfield field;
    CHECK(field.Build(5, 5, 4.0f, std::move(heights)));
    return field;
}

Heightfield peakField() {
    std::vector<float> heights(49, 0.0f);
    heights[3 * 7 + 3] = 1.0f;   // the vertex at (-0.5, 1, -0.5)
    Heightfield field;
    CHECK(field.Build(7, 7, 4.0f, std::move(heights)));
    return field;
}

ShapeSweep::Caster casterOf(const PhysicsShape& shape) {
    ShapeSweep::Caster caster;
    switch (shape.kind) {
    case PhysicsShape::Kind::Sphere:
        caster.endA = caster.endB = shape.centre;
        caster.radius = shape.radius;
        break;
    case PhysicsShape::Kind::Capsule: {
        const float halfSegment = std::max(std::max(shape.height * 0.5f, shape.radius) - shape.radius, 0.0f);
        const glm::vec3 half = glm::normalize(shape.orientation[1]) * halfSegment;
        caster.endA = shape.centre - half;
        caster.endB = shape.centre + half;
        caster.radius = shape.radius;
        break;
    }
    case PhysicsShape::Kind::Box:
        caster.box = true;
        caster.obb.centre = shape.centre;
        caster.obb.halfExtent = shape.halfExtent;
        caster.obb.axes = shape.orientation;
        break;
    }
    return caster;
}

void testSweepAgainstTerrain() {
    const float tolerance = ShapeSweep::Tolerance(4.0f);
    {
        // A ridge approached sideways hits the ridge's slope and not the flat beside it: the centre meets the plane y = x + 1.5 when it is r
        // away from it, at x = -1 - r * sqrt 2, a travel of 0.7757 from x = -2.2 along a motion of 4.
        const Heightfield field = ridgeField();
        const float r = 0.3f;
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(casterOf(sphere(glm::vec3(-2.2f, 0.5f, 0.0f), r)), glm::vec3(4.0f, 0.0f, 0.0f), field, tolerance);
        CHECK(hit.hit);
        CHECK_CLOSE(hit.t, (-1.0f - r * std::sqrt(2.0f) + 2.2f) / 4.0f, 1.0e-4f);
        CHECK_MSG(nearVec(hit.normal, glm::vec3(-0.70710678f, 0.70710678f, 0.0f), 1.0e-4f), "the ridge's slope, not its neighbour's flat");
        CHECK(hit.faceContact);
        CHECK(hit.converged);

        // A capsule hits by its LOWER END sphere: upright at x = -2 (over the flat), its foot sphere is at y = 1.1 and meets the ground when
        // that centre is at 0.3, after a travel of 0.8.
        const ShapeSweep::Result standing = ShapeSweep::SweepTerrain(casterOf(capsule(glm::vec3(-2.0f, 1.5f, 0.0f), 0.3f, 1.4f)), glm::vec3(0.0f, -2.0f, 0.0f), field, tolerance);
        CHECK(standing.hit);
        CHECK_CLOSE(standing.t, 0.8f / 2.0f, 1.0e-4f);
        CHECK(nearVec(standing.normal, kPlusY, 1.0e-4f));

        // A capsule LYING across the ridge touches neither end and is not hit by the crest it is inside: the solver's documented limit
        // (Heightfield.hpp). It falls until an end sphere reaches the flat beside the ridge: 0.65 from y = 0.75 to the radius, 0.1.
        const glm::mat3 alongX = aboutZ(-glm::half_pi<float>());
        const ShapeSweep::Result lying = ShapeSweep::SweepTerrain(casterOf(capsule(glm::vec3(-0.5f, 0.75f, 0.0f), 0.1f, 2.6f, alongX)), glm::vec3(0.0f, -1.0f, 0.0f), field, tolerance);
        CHECK(lying.hit);
        CHECK_MSG(std::fabs(lying.t - 0.65f) < 1.0e-3f, "stopped by the two end spheres on the flat, never by the crest through its middle");
        CHECK(nearVec(lying.normal, kPlusY, 1.0e-3f));
        // And the solver agrees: at the start the segment passes through the crest and Heightfield::CollideCapsule reports nothing.
        const glm::vec3 half = glm::vec3(1.2f, 0.0f, 0.0f);
        CHECK_EQ(field.CollideCapsule(glm::vec3(-0.5f, 0.75f, 0.0f) - half, glm::vec3(-0.5f, 0.75f, 0.0f) + half, 0.1f, 0.0f).count, 0);

        // A box above the slope meets it by a CORNER: x in [-2.4, -1.4], its lower right corner (-1.4, y) meets y = x + 1.5 = 0.1 at a centre of 0.6.
        const ShapeSweep::Result corner = ShapeSweep::SweepTerrain(casterOf(box(glm::vec3(-1.9f, 1.5f, 0.0f), glm::vec3(0.5f))), glm::vec3(0.0f, -3.0f, 0.0f), field, tolerance);
        CHECK(corner.hit);
        CHECK_CLOSE(corner.t, 0.9f / 3.0f, 1.0e-4f);
        CHECK(nearVec(corner.normal, glm::vec3(-0.70710678f, 0.70710678f, 0.0f), 1.0e-3f));
        // Two corners (z = +-0.5) tie; either is the contact.
        CHECK_MSG(std::fabs(corner.point.x + 1.4f) < 1.0e-3f && std::fabs(corner.point.y - 0.1f) < 1.0e-3f, "a corner, on the surface");
    }
    {
        // A box above a single peak is met by the SURFACE VERTEX entering its underside: the peak (-0.5, 1, -0.5) reaches the bottom face at a
        // centre of 1.5, a travel of 1 from 2.5. Corners alone would have let the peak through the box.
        const Heightfield field = peakField();
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(casterOf(box(glm::vec3(-0.5f, 2.5f, -0.5f), glm::vec3(0.5f))), glm::vec3(0.0f, -3.0f, 0.0f), field, tolerance);
        CHECK(hit.hit);
        CHECK_CLOSE(hit.t, 1.0f / 3.0f, 1.0e-4f);
        CHECK(nearVec(hit.normal, kPlusY, 1.0e-4f));
        CHECK_MSG(nearVec(hit.point, glm::vec3(-0.5f, 1.0f, -0.5f), 1.0e-3f), "the vertex");
        // A sphere over the same peak: its centre meets the peak vertex when it is r above it.
        const ShapeSweep::Result ball = ShapeSweep::SweepTerrain(casterOf(sphere(glm::vec3(-0.5f, 3.0f, -0.5f), 0.4f)), glm::vec3(0.0f, -3.0f, 0.0f), field, tolerance);
        CHECK(ball.hit);
        CHECK_CLOSE(ball.t, (3.0f - 1.4f) / 3.0f, 1.0e-3f);
        CHECK(nearVec(ball.normal, kPlusY, 1.0e-3f));
    }
    {
        // Flat ground gives a vertical normal wherever a sphere lands, seams included: every landing is on a face, and the sweep says so.
        std::vector<float> heights(64, 0.0f);
        Heightfield flat;
        CHECK(flat.Build(8, 8, 4.0f, std::move(heights)));
        Lcg rng(77);
        for (int i = 0; i < 40; ++i) {
            const glm::vec3 where = rng.vec3(-3.0, 3.0, 1.0, 2.0, -3.0, 3.0);
            const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(casterOf(sphere(where, 0.3f)), glm::vec3(0.0f, -4.0f, 0.0f), flat, tolerance);
            CHECK(hit.hit);
            CHECK_MSG(hit.normal.y > 0.9999f && std::fabs(hit.normal.x) < 1.0e-3f && std::fabs(hit.normal.z) < 1.0e-3f, "a seam is not an edge");
            CHECK_CLOSE(hit.t, (where.y - 0.3f) / 4.0f, 1.0e-4f);
        }
    }
    {
        // Front faces only, and the slab is not swept. A sphere below the surface moving up passes through it: the grid sees it from behind.
        std::vector<float> heights(64, 0.0f);
        Heightfield flat;
        CHECK(flat.Build(8, 8, 4.0f, std::move(heights)));
        const ShapeSweep::Result fromBelow = ShapeSweep::SweepTerrain(casterOf(sphere(glm::vec3(0.0f, -6.0f, 0.0f), 0.3f)), glm::vec3(0.0f, 10.0f, 0.0f), flat, tolerance);
        CHECK_MSG(!fromBelow.hit, "a surface seen from behind is not there, and below the slab there is nothing to push out of");
    }
}

// What the vertex half of a box's terrain sweep reports when the vertex meets an EDGE of the box and when it starts INSIDE the box, which the
// sphere and corner cases above do not reach. peakField's vertex is at (-0.5, 1, -0.5), the triangles around it fall away at 45 degrees.
void testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne() {
    const float tolerance = ShapeSweep::Tolerance(4.0f);
    const Heightfield field = peakField();
    {
        // A unit cube whose lower right EDGE (along z, the peak in the middle of it) starts 3 cm to the left of the peak and 3 cm above it, moving down and
        // to the right at it, at a tolerance of 5 cm: the vertex is outside the box in x AND in y, 4.2 cm from it, within the tolerance, so it is hit at
        // once in the pose it started in, and the normal leans both ways (the box is up and to the left of the vertex), where a vertex ON or INSIDE the box
        // has one face's normal. (Landed on exactly, a vertex at an edge is on the box and takes the face the tie falls to: the diagonal is the case of a
        // pose that is hit while still outside, and a coarse tolerance is how a test gets one.)
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(casterOf(box(glm::vec3(-1.03f, 1.53f, -0.5f), glm::vec3(0.5f))), glm::vec3(2.0f, -1.5f, 0.0f), field, 0.05f);
        CHECK(hit.hit);
        CHECK_CLOSE(hit.t, 0.0f, 1.0e-6f);
        CHECK_MSG(nearVec(hit.normal, glm::vec3(-0.70710678f, 0.70710678f, 0.0f), 1.0e-3f), "leaning both ways: the edge meets the vertex, a face does not");
        CHECK_CLOSE(hit.gap, 0.03f * 1.41421356f, 1.0e-4f);
        CHECK(nearVec(hit.point, glm::vec3(-0.5f, 1.0f, -0.5f), 1.0e-3f));
        CHECK_MSG(hit.iterations >= 1 && hit.iterations <= ShapeSweep::kMaxIterations, "the sweep says how many oracle calls it made");
    }
    {
        // The vertex starts INSIDE the box, 0.1 from its +z face (and 0.25 from the bottom, 0.5 from the sides): it leaves that way, so a box moving +z
        // is moving the way the vertex would be pushed out (toward the vertex), which is a hit at 0, 0.1 deep, with the normal from the vertex toward
        // the box, -z. Moving along x it is a slide.
        const glm::vec3 centre(-0.5f, 1.25f, -0.9f);
        const ShapeSweep::Result into = ShapeSweep::SweepTerrain(casterOf(box(centre, glm::vec3(0.5f))), glm::vec3(0.0f, 0.0f, 0.05f), field, tolerance);
        CHECK(into.hit);
        CHECK_CLOSE(into.t, 0.0f, 1.0e-6f);
        CHECK_CLOSE(into.gap, -0.1f, 1.0e-4f);
        CHECK_MSG(nearVec(into.normal, glm::vec3(0.0f, 0.0f, -1.0f), 1.0e-4f), "the face the vertex is nearest to leaving by, z, and not the nearer-looking x or y");
        CHECK(into.iterations >= 1);
        const ShapeSweep::Result along = ShapeSweep::SweepTerrain(casterOf(box(centre, glm::vec3(0.5f))), glm::vec3(0.05f, 0.0f, 0.0f), field, tolerance);
        CHECK_MSG(!along.hit, "the vertex is leaving through z: moving along x is a slide, not a hit");
        // And through the x and y faces, each of the three axes the choice is made between: the vertex 0.1 from the -x face, from the +y face.
        const ShapeSweep::Result sideways = ShapeSweep::SweepTerrain(casterOf(box(glm::vec3(-0.1f, 1.25f, -0.5f), glm::vec3(0.5f))), glm::vec3(-0.05f, 0.0f, 0.0f), field, tolerance);
        CHECK(sideways.hit);
        CHECK_CLOSE(sideways.gap, -0.1f, 1.0e-4f);
        CHECK_MSG(nearVec(sideways.normal, glm::vec3(1.0f, 0.0f, 0.0f), 1.0e-4f), "x: from the vertex toward the box, which is on the +x side of it");
        const ShapeSweep::Result below = ShapeSweep::SweepTerrain(casterOf(box(glm::vec3(-0.5f, 0.6f, -0.5f), glm::vec3(0.5f))), glm::vec3(0.0f, 0.05f, 0.0f), field, tolerance);
        CHECK(below.hit);
        CHECK_CLOSE(below.gap, -0.1f, 1.0e-4f);
        CHECK_MSG(nearVec(below.normal, glm::vec3(0.0f, -1.0f, 0.0f), 1.0e-4f), "y: the vertex is 0.1 under the box's top, so the box is below it");
    }
    {
        // A grid that was never built has no surface: nothing is hit and nothing is read.
        const Heightfield none;
        CHECK(!none.valid());
        CHECK(!ShapeSweep::SweepTerrain(casterOf(sphere(glm::vec3(0.0f, 1.0f, 0.0f), 0.3f)), glm::vec3(0.0f, -2.0f, 0.0f), none, tolerance).hit);
    }
}

// The point a hit reports is on the TARGET's surface, and is so whatever the tolerance: at a coarse one the pose is up to that far from touching, and
// the point is the target's surface nearest the shape's support and not the shape's own (which is the tolerance away from it). Cast at a tolerance of 5 cm
// every kind of cast shape at the box, the round shape and the hull piece, from directions that meet an edge or a curve, and measure the distance from the
// point to the target with a clamp and a segment distance that share nothing with the sweep.
void testTheContactPointIsOnTheTargetsSurfaceWhateverTheTolerance() {
    const float tolerance = 0.05f;
    CollisionSAT::Obb boxTarget;
    boxTarget.centre = glm::vec3(4.2f, 0.6f, 0.3f);
    boxTarget.halfExtent = glm::vec3(0.5f, 0.6f, 0.4f);
    boxTarget.axes = aboutZ(0.5f);
    const CollisionHull::Instance hullTarget = CollisionHull::InstanceFromObb(boxTarget);
    CHECK(hullTarget.hull != nullptr);
    const glm::vec3 segA(4.0f, -1.0f, 0.2f);
    const glm::vec3 segB(4.3f, 1.2f, 0.4f);
    const float segRadius = 0.4f;

    const auto distanceToBox = [&](const glm::vec3& p) {
        const glm::dvec3 relative = glm::dvec3(p) - glm::dvec3(boxTarget.centre);
        const glm::dvec3 local(glm::dot(relative, glm::dvec3(boxTarget.axes[0])), glm::dot(relative, glm::dvec3(boxTarget.axes[1])), glm::dot(relative, glm::dvec3(boxTarget.axes[2])));
        const glm::dvec3 outside = local - glm::clamp(local, -glm::dvec3(boxTarget.halfExtent), glm::dvec3(boxTarget.halfExtent));
        return glm::length(outside);
    };
    const auto distanceToRound = [&](const glm::vec3& p) {
        const glm::dvec3 a(segA), b(segB), q(p);
        const glm::dvec3 along = b - a;
        const double s = std::min(std::max(glm::dot(q - a, along) / glm::dot(along, along), 0.0), 1.0);
        return std::fabs(glm::length(q - (a + along * s)) - static_cast<double>(segRadius));
    };

    std::vector<ShapeSweep::Caster> casters;
    casters.push_back(casterOf(sphere(glm::vec3(0.0f, 0.0f, 0.0f), 0.3f)));
    casters.push_back(casterOf(capsule(glm::vec3(0.0f, 0.1f, 0.0f), 0.25f, 1.0f, aboutZ(0.4f))));
    casters.push_back(casterOf(box(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.3f, 0.2f, 0.25f), aboutZ(0.7f))));
    const glm::vec3 motions[] = {glm::vec3(6.0f, 1.0f, 0.5f), glm::vec3(6.0f, 0.2f, -0.3f), glm::vec3(6.0f, 1.8f, 0.9f), glm::vec3(6.0f, -0.4f, 0.2f)};

    int compared = 0;
    int coarse = 0;   // hits that stopped more than a millimetre from touching: the cases in which the shape's own point and the target's differ
    for (const ShapeSweep::Caster& caster : casters) {
        for (const glm::vec3& motion : motions) {
            for (int kind = 0; kind < 3; ++kind) {
                ShapeSweep::Result hit;
                if (kind == 0) hit = ShapeSweep::SweepObb(caster, motion, boxTarget, tolerance);
                if (kind == 1) hit = ShapeSweep::SweepRound(caster, motion, segA, segB, segRadius, tolerance);
                if (kind == 2) hit = ShapeSweep::SweepHullPiece(caster, motion, hullTarget, tolerance);
                if (!hit.hit) continue;
                ++compared;
                if (hit.gap > 1.0e-3f) ++coarse;
                const double off = kind == 1 ? distanceToRound(hit.point) : distanceToBox(hit.point);
                CHECK_MSG(off < 2.0e-4, "the contact point is on the target's surface, not on the shape that is up to the tolerance away from it");
            }
        }
    }
    CHECK_MSG(compared >= 24, "enough casts hit for the case to mean something");
    CHECK_MSG(coarse >= 8, "and enough of them stopped short of touching (a plane is landed on exactly at any tolerance)");
    std::printf("  contact at a coarse tolerance: %d hits, %d of them stopped more than 1 mm from touching\n", compared, coarse);
}

// A box with no thickness (half extent 0 on an axis) cannot be placed as a hull: the hull piece's oracle answers nothing for it and does not read a hull
// that is not there.
void testAFlatBoxIsNotCastAtAHullPiece() {
    CollisionSAT::Obb target;
    target.centre = glm::vec3(3.0f, 0.0f, 0.0f);
    target.halfExtent = glm::vec3(0.5f);
    target.axes = glm::mat3(1.0f);
    const CollisionHull::Instance piece = CollisionHull::InstanceFromObb(target);
    CHECK(piece.hull != nullptr);
    ShapeSweep::Caster flat;
    flat.box = true;
    flat.obb.centre = glm::vec3(0.0f);
    flat.obb.halfExtent = glm::vec3(0.5f, 0.0f, 0.5f);
    flat.obb.axes = glm::mat3(1.0f);
    CHECK_MSG(CollisionHull::InstanceFromObb(flat.obb).hull == nullptr, "the premise: a box of no thickness is not a hull");
    CHECK(!ShapeSweep::SweepHullPiece(flat, glm::vec3(6.0f, 0.0f, 0.0f), piece, 1.0e-4f).hit);
}

// A terrain that is moved, turned about y and doubled is swept in ITS OWN space and the answer taken back out: the fraction is the same in both, the
// normal is turned, the point is scaled. Worked here from the grid's own HeightAt and TriangleAt, mapped by hand.
void testATerrainUnderATransformIsSweptInItsOwnSpace() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    auto& transform = registry.emplace<TransformComponent>(ground);
    transform.position = glm::vec3(3.0f, -1.0f, 2.0f);
    transform.rotation = glm::vec3(0.0f, 0.5f, 0.0f);
    transform.scale = glm::vec3(2.0f);
    const auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
    const Heightfield* field = HeightfieldCache::For(registry).Get(collider);
    CHECK(field != nullptr);
    if (field == nullptr) return;

    const float c = std::cos(0.5f);
    const float s = std::sin(0.5f);
    const auto toWorld = [&](const glm::vec3& local) {
        const glm::vec3 scaled = local * 2.0f;
        return glm::vec3(3.0f + scaled.x * c + scaled.z * s, -1.0f + scaled.y, 2.0f - scaled.x * s + scaled.z * c);
    };
    const auto turn = [&](const glm::vec3& v) { return glm::vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c); };

    int checked = 0;
    for (const glm::vec2 xz : {glm::vec2(0.31f, 0.27f), glm::vec2(4.4f, -3.1f), glm::vec2(-6.2f, 7.4f), glm::vec2(10.1f, 2.3f), glm::vec2(-12.7f, -9.6f),
                               glm::vec2(15.3f, 11.2f), glm::vec2(-3.4f, 14.6f), glm::vec2(7.7f, -13.3f)}) {
        float height = 0.0f;
        glm::vec3 corners[3];
        glm::vec3 normal(0.0f);
        if (!field->HeightAt(xz.x, xz.y, height) || !field->TriangleAt(xz.x, xz.y, corners, normal)) continue;
        const float radius = 0.4f;   // in the world: 0.2 in the grid's own space
        const float localRadius = radius / 2.0f;
        const glm::vec3 localContact = glm::vec3(xz.x, height + localRadius / normal.y, xz.y) - normal * localRadius;
        glm::vec3 other[3];
        glm::vec3 otherNormal(0.0f);
        if (!field->TriangleAt(localContact.x, localContact.z, other, otherNormal) || !nearVec(other[0], corners[0], 1.0e-6f) ||
            !nearVec(other[1], corners[1], 1.0e-6f) || !nearVec(other[2], corners[2], 1.0e-6f)) {
            continue;
        }
        const glm::vec3 above = toWorld(glm::vec3(xz.x, height + 4.0f, xz.y));
        const glm::vec3 centreAtContact = toWorld(glm::vec3(xz.x, height + localRadius / normal.y, xz.y));
        const float drop = 12.0f;
        const ShapeCastHit hit = cast(registry, sphere(above, radius), glm::vec3(0.0f, -drop, 0.0f));
        CHECK(hit.hit);
        CHECK(hit.entity == ground);
        CHECK_CLOSE(hit.distance, above.y - centreAtContact.y, 2.0e-3f);
        CHECK_CLOSE(hit.fraction, (above.y - centreAtContact.y) / drop, 2.0e-4f);
        CHECK_MSG(nearVec(hit.normal, glm::normalize(turn(normal)), 2.0e-3f), "the grid's normal, turned with it");
        CHECK_MSG(nearVec(hit.point, toWorld(localContact), 4.0e-3f), "the contact on the surface, doubled and turned");
        ++checked;
    }
    CHECK_MSG(checked >= 4, "enough of the spots put the foot in the triangle to be worth the case");
}

// The tolerance is in WORLD metres and a scaled grid is swept in its own units, so the registry divides it by the scale: a grid of scale 4 stops a sphere
// within 1e-4 / 4 of the grid's own surface, which is 1e-4 of the world's. Held by the pure sweep: the same pose handed to SweepTerrain in the grid's
// units (every number divided by a power of two, so exactly) must come back at the same fraction, and at the tolerance undivided (what an unscaled
// tolerance would be) it must not, on enough of the poses for the case to be able to tell. A plane is landed on in one step whatever the tolerance, so
// the poses are the ones where the first contact is curved (a vertex or an edge), which is why there are many of them and only some tell.
void testTheTerrainToleranceFollowsTheGridsScale() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    auto& transform = registry.emplace<TransformComponent>(ground);
    transform.scale = glm::vec3(4.0f);
    auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
    collider.width = 9;
    collider.depth = 9;
    collider.heightScale = 2.0f;
    collider.thickness = 1.0f;
    const Heightfield* field = HeightfieldCache::For(registry).Get(collider);
    CHECK(field != nullptr);
    if (field == nullptr) return;

    const float radius = 1.5f;
    const float tolerance = ShapeSweep::kToleranceFloor;   // the grid is 32 m across: its largest coordinate is far below the 52 m where 16 ulps pass 1e-4
    Lcg rng(0x7e44a1u);
    int compared = 0;
    int curved = 0;
    int sensitive = 0;
    for (int i = 0; i < 400; ++i) {
        const glm::vec3 start = rng.vec3(-10.0, 10.0, 12.0, 16.0, -10.0, 10.0);
        const glm::vec3 motion = rng.vec3(-4.0, 4.0, -26.0, -20.0, -4.0, 4.0);
        const ShapeCastHit hit = cast(registry, sphere(start, radius), motion);
        const ShapeSweep::Caster inGrid = casterOf(sphere(start * 0.25f, radius * 0.25f));
        const ShapeSweep::Result right = ShapeSweep::SweepTerrain(inGrid, motion * 0.25f, *field, tolerance * 0.25f);
        const ShapeSweep::Result unscaled = ShapeSweep::SweepTerrain(inGrid, motion * 0.25f, *field, tolerance);
        CHECK_MSG(hit.hit == right.hit, "the registry and the pure sweep agree that the sphere reaches the terrain");
        if (!right.hit || !hit.hit) continue;
        ++compared;
        CHECK_CLOSE(hit.fraction, right.t, 1.0e-6f);
        if (!right.faceContact) ++curved;
        if (std::fabs(unscaled.t - right.t) * glm::length(motion) > 1.0e-5f) ++sensitive;
    }
    CHECK_MSG(compared >= 300, "enough of the poses reach the terrain");
    CHECK_MSG(sensitive >= 6, "enough of them stop at a place a tolerance four times too large would move: the case can tell");
    std::printf("  terrain tolerance: %d of 400 poses reach a grid of scale 4, %d of them on an edge or a vertex, %d stop where an unscaled tolerance would not\n", compared, curved, sensitive);
}

// The same grid, moved, turned and doubled, with the other two kinds of cast shape: a capsule's two ends and a box's centre, orientation and extents are all
// taken into the grid's space (a sphere has only a centre). The expected answer is the pure sweep, in the grid's own units, of the pose mapped by hand
// (the inverse of the transform, written out here and not taken from the engine's own code), the fraction the same and the normal and the point taken back.
void testACapsuleAndABoxOverATransformedTerrainAreSweptInItsOwnSpaceToo() {
    entt::registry registry;
    const entt::entity ground = registry.create();
    auto& transform = registry.emplace<TransformComponent>(ground);
    transform.position = glm::vec3(3.0f, -1.0f, 2.0f);
    transform.rotation = glm::vec3(0.0f, 0.5f, 0.0f);
    transform.scale = glm::vec3(2.0f);
    const auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
    const Heightfield* field = HeightfieldCache::For(registry).Get(collider);
    CHECK(field != nullptr);
    if (field == nullptr) return;

    const float c = std::cos(0.5f);
    const float s = std::sin(0.5f);
    const auto toWorld = [&](const glm::vec3& local) {
        const glm::vec3 scaled = local * 2.0f;
        return glm::vec3(3.0f + scaled.x * c + scaled.z * s, -1.0f + scaled.y, 2.0f - scaled.x * s + scaled.z * c);
    };
    const auto turnOut = [&](const glm::vec3& v) { return glm::vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c); };
    const auto turnIn = [&](const glm::vec3& v) { return glm::vec3(v.x * c - v.z * s, v.y, v.x * s + v.z * c); };
    const auto intoGrid = [&](const glm::vec3& world) { return turnIn(world - glm::vec3(3.0f, -1.0f, 2.0f)) * 0.5f; };
    const glm::mat3 gridOfWorld(turnIn(glm::vec3(1.0f, 0.0f, 0.0f)), turnIn(glm::vec3(0.0f, 1.0f, 0.0f)), turnIn(glm::vec3(0.0f, 0.0f, 1.0f)));
    const float tolerance = ShapeSweep::kToleranceFloor * 0.5f;

    int checked = 0;
    for (const glm::vec2 xz : {glm::vec2(0.31f, 0.27f), glm::vec2(4.4f, -3.1f), glm::vec2(-6.2f, 7.4f), glm::vec2(10.1f, 2.3f), glm::vec2(-12.7f, -9.6f),
                               glm::vec2(15.3f, 11.2f)}) {
        float height = 0.0f;
        if (!field->HeightAt(xz.x, xz.y, height)) continue;
        const glm::vec3 start = toWorld(glm::vec3(xz.x, height + 4.0f, xz.y));
        const glm::vec3 motion(0.6f, -12.0f, 0.4f);
        const glm::vec3 gridMotion = turnIn(motion) * 0.5f;
        // A capsule nearly upright (its lower end meets the ground first), one turned over (its OTHER end is the lower one, so a second end that was not
        // taken into the grid's space would show), and a tilted box.
        const glm::mat3 tilts[3] = {aboutZ(0.3f), aboutZ(1.74f), aboutZ(0.3f)};
        for (int kind = 0; kind < 3; ++kind) {
            const glm::mat3 tilt = tilts[kind];
            const PhysicsShape world = kind < 2 ? capsule(start, 0.4f, 1.6f, tilt) : box(start, glm::vec3(0.5f, 0.3f, 0.4f), tilt);
            const PhysicsShape grid = kind < 2 ? capsule(intoGrid(start), 0.2f, 0.8f, gridOfWorld * tilt)
                                               : box(intoGrid(start), glm::vec3(0.25f, 0.15f, 0.2f), gridOfWorld * tilt);
            const ShapeCastHit hit = cast(registry, world, motion);
            const ShapeSweep::Result expected = ShapeSweep::SweepTerrain(casterOf(grid), gridMotion, *field, tolerance);
            CHECK_MSG(hit.hit == expected.hit, kind < 2 ? "a capsule over the moved terrain" : "a box over the moved terrain");
            if (!hit.hit || !expected.hit) continue;
            ++checked;
            CHECK_CLOSE(hit.fraction, expected.t, 3.0e-5f);
            CHECK_MSG(nearVec(hit.normal, turnOut(expected.normal), 1.0e-3f), "the grid's normal, turned with it");
            CHECK_MSG(nearVec(hit.point, toWorld(expected.point), 4.0e-3f), "the contact in the grid, doubled and turned");
        }
    }
    CHECK_MSG(checked >= 14, "enough of the poses reach the terrain");
}

// The two refusals that are arithmetic, not input: a cast whose end overflows the float (the tolerance is scaled by the largest coordinate and an infinite
// one would call everything touching), and a motion that is a real length in the world but under 1e-8 in a terrain's own units (a grid of scale 100 divides
// it by 100) and so is no motion for the sweep.
void testArithmeticThatOverflowsOrVanishesIsRefused() {
    {
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f), glm::vec3(2.0f));
        // A sphere at 3e38 moving 3e38 further: both finite, the end of the motion is not. A box at the origin is 3e38 away.
        const ShapeCastHit hit = cast(registry, sphere(glm::vec3(3.0e38f, 0.0f, 0.0f), 0.5f), glm::vec3(3.0e38f, 0.0f, 0.0f));
        CHECK_MSG(!hit.hit, "an end that is not a finite coordinate has no tolerance, and is not touching everything");
        // A motion this long is refused before any target is asked (its length is not a float).
        CHECK(!cast(registry, sphere(glm::vec3(3.0e38f, 0.0f, 0.0f), 0.5f), glm::vec3(-3.0e38f, 0.0f, 0.0f)).hit);
    }
    {
        // The overflow that does reach a target: a box at 3e38 that reaches 1e38 either side of it has a far edge that is not a float, so the tolerance
        // for the pair (16 ulps of the largest coordinate) is not either. A sphere at its centre is inside it and, with a tolerance of infinity, would be
        // touching everything: the pair is refused instead, and it is not reported as an overlap of a size no float holds.
        entt::registry registry;
        makeBox(registry, glm::vec3(3.0e38f, 0.0f, 0.0f), glm::vec3(2.0e38f));
        const ShapeCastHit hit = cast(registry, sphere(glm::vec3(3.0e38f, 0.0f, 0.0f), 0.5f), glm::vec3(1.0f, 0.0f, 0.0f));
        CHECK_MSG(!hit.hit, "a pair whose coordinates overflow the tolerance is not cast");
    }
    {
        entt::registry registry;
        const entt::entity ground = registry.create();
        registry.emplace<TransformComponent>(ground).scale = glm::vec3(100.0f);
        auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
        collider.heightScale = 0.0f;   // flat at y = 0
        const PhysicsShape resting = sphere(glm::vec3(0.0f, 0.50001f, 0.0f), 0.5f);
        CHECK_MSG(cast(registry, resting, glm::vec3(0.0f, -1.0f, 0.0f)).hit, "the premise: a real motion into the surface is a hit");
        CHECK_MSG(!cast(registry, resting, glm::vec3(0.0f, -5.0e-7f, 0.0f)).hit, "5e-7 m is 5e-9 in the grid's units: under 1e-8, so no motion");
    }
}

// ---- The terrain cache's lifetime ----------------------------------------------------------

// HeightfieldCache::Trim clears everything once 32 descriptors are held, and does it at the top of forEachShape's terrain loop: a cast that
// called a second walk from inside its own would free the grid it is holding. Forty terrains of distinct descriptors, a cast that hits one
// of them, and the same cast against three: the answers are the same bits (and under ASan, which the orchestrator runs, no use after free).
void testManyTerrainDescriptorsDoNotInvalidateACastInFlight() {
    const auto build = [](entt::registry& registry, int count) {
        entt::entity target = entt::null;
        for (int i = 0; i < count; ++i) {
            const entt::entity ground = registry.create();
            registry.emplace<TransformComponent>(ground).position = glm::vec3(80.0f * static_cast<float>(i), 0.0f, 0.0f);
            auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
            collider.heightScale = 0.4f + 0.01f * static_cast<float>(i);   // each its own descriptor
            if (i == 20) target = ground;
        }
        return target;
    };

    entt::registry many;
    const entt::entity manyTarget = build(many, 40);
    entt::registry few;
    // The three: terrains 0, 20 and 39's descriptors, placed where 20's is in the other scene.
    const entt::entity ground = few.create();
    few.emplace<TransformComponent>(ground).position = glm::vec3(80.0f * 20.0f, 0.0f, 0.0f);
    few.emplace<HeightfieldColliderComponent>(ground).heightScale = 0.4f + 0.01f * 20.0f;
    for (const int i : {0, 39}) {
        const entt::entity other = few.create();
        few.emplace<TransformComponent>(other).position = glm::vec3(80.0f * static_cast<float>(i), 0.0f, 0.0f);
        few.emplace<HeightfieldColliderComponent>(other).heightScale = 0.4f + 0.01f * static_cast<float>(i);
    }

    const PhysicsShape shape = sphere(glm::vec3(80.0f * 20.0f + 3.2f, 6.0f, 2.1f), 0.4f);
    const glm::vec3 motion(0.0f, -12.0f, 0.0f);
    const ShapeCastHit a = cast(many, shape, motion);
    const ShapeCastHit b = cast(few, shape, motion);
    CHECK(a.hit && b.hit);
    CHECK(a.entity == manyTarget);
    CHECK_EQ(bitsOf(a.fraction), bitsOf(b.fraction));
    CHECK(sameBits(a.normal, b.normal));
    CHECK(sameBits(a.point, b.point));

    // Again, after the cache has been cleared underneath a walk by 40 descriptors: the answer is the same, and a buried shape (the initial
    // overlap path is the one that asks the narrowphase about terrain mid-walk) is too.
    const ShapeCastHit again = cast(many, shape, motion);
    CHECK(sameBits(again.point, a.point) && bitsOf(again.fraction) == bitsOf(a.fraction));
    float surface = 0.0f;
    const auto* collider = many.try_get<HeightfieldColliderComponent>(manyTarget);
    CHECK(collider != nullptr);
    if (collider != nullptr) {
        const Heightfield* field = HeightfieldCache::For(many).Get(*collider);
        CHECK(field != nullptr);
        if (field != nullptr && field->HeightAt(3.2f, 2.1f, surface)) {
            const ShapeCastHit buried = cast(many, sphere(glm::vec3(80.0f * 20.0f + 3.2f, surface - 0.3f, 2.1f), 0.4f), motion);
            CHECK(buried.hit);
            CHECK(buried.startsOverlapping);
            CHECK(buried.entity == manyTarget);
        }
    }
}

// ---- Bad input, reproducibility and that a cast is a READ ---------------------------------------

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

void testACastIsAReadAndLeavesTheWorldBitIdentical() {
    const std::string prism = writePrism("read_prism", kChamfered, 2.0f);
    entt::registry registry;
    makeBox(registry, glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(2.0f), glm::vec3(0.2f, 0.4f, 0.1f));
    makeCapsule(registry, glm::vec3(6.0f, 0.5f, 1.0f), 0.5f, 2.0f, glm::vec3(0.3f, 0.0f, 0.5f));
    makeSphere(registry, glm::vec3(9.0f, 0.0f, 0.0f), 1.0f);
    makeHull(registry, prism, glm::vec3(12.0f, 0.0f, 0.0f), glm::vec3(0.1f, 0.5f, 0.0f));
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground).position = glm::vec3(0.0f, -3.0f, 0.0f);
    registry.emplace<HeightfieldColliderComponent>(ground);
    const entt::entity falling = makeSphere(registry, glm::vec3(2.0f, 4.0f, 2.0f), 0.5f);
    registry.emplace<RigidBodyComponent>(falling).mass = 2.0f;
    const entt::entity trigger = makeBox(registry, glm::vec3(-1.0f, 0.0f, -1.0f), glm::vec3(2.0f));
    registry.get<BoxColliderComponent>(trigger).isTrigger = true;
    PhysicsSystem::Update(registry, 1.0f / 60.0f);   // some real state: velocities, a sleep timer
    TransformSystem::UpdateWorldTransforms(registry);

    const uint64_t before = snapshotOf(registry);
    for (int i = 0; i < 60; ++i) {
        const glm::vec3 from(static_cast<float>(i % 7) - 3.0f, 2.0f - 0.3f * static_cast<float>(i % 5), static_cast<float>(i % 4) - 1.5f);
        const glm::vec3 motion(14.0f - static_cast<float>(i % 3), -0.4f * static_cast<float>(i % 6), 0.3f * static_cast<float>(i % 4));
        const PhysicsShape shapes[3] = {sphere(from, 0.4f), capsule(from, 0.4f, 1.6f, aboutZ(0.1f * static_cast<float>(i))), box(from, glm::vec3(0.4f), aboutZ(0.05f * static_cast<float>(i)))};
        for (const PhysicsShape& shape : shapes) {
            cast(registry, shape, motion, withTriggers());
            std::vector<ShapeCastHit> hits;
            PhysicsSystem::ShapeCastAll(registry, shape, motion, withTriggers(), ShapeCastOptions{}, hits, static_cast<size_t>(i % 4));
        }
    }
    CHECK_MSG(snapshotOf(registry) == before, "a cast changed a transform, a collider, a body or the state hash");
}

void testCastsAreReproducibleAndRejectBadInput() {
    const std::string prism = writePrism("repro_prism", kTriangle, 2.0f);
    // The same scene made in two different orders: no two hits tie, so the answers are bit for bit the same.
    const auto build = [&](entt::registry& registry, bool reversed) {
        std::vector<std::function<void()>> makers;
        makers.push_back([&] { makeBox(registry, glm::vec3(3.0f, 0.2f, 0.0f), glm::vec3(1.0f, 2.0f, 2.0f), glm::vec3(0.0f, 0.3f, 0.2f)); });
        makers.push_back([&] { makeCapsule(registry, glm::vec3(6.0f, 0.5f, 0.3f), 0.5f, 2.0f); });
        makers.push_back([&] { makeSphere(registry, glm::vec3(8.7f, -0.2f, 0.1f), 1.0f); });
        makers.push_back([&] { makeHull(registry, prism, glm::vec3(11.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.5f, 0.0f)); });
        if (reversed) std::reverse(makers.begin(), makers.end());
        for (auto& make : makers) make();
    };
    entt::registry first;
    entt::registry second;
    build(first, false);
    build(second, true);
    for (const PhysicsShape& shape : {sphere(glm::vec3(0.0f), 0.3f), capsule(glm::vec3(0.0f), 0.3f, 1.2f), box(glm::vec3(0.0f), glm::vec3(0.3f))}) {
        const glm::vec3 motion(16.0f, 0.1f, 0.05f);
        std::vector<ShapeCastHit> a;
        std::vector<ShapeCastHit> b;
        std::vector<ShapeCastHit> cold;
        PhysicsSystem::ShapeCastAll(first, shape, motion, everything(), ShapeCastOptions{}, cold);
        PhysicsSystem::ShapeCastAll(first, shape, motion, everything(), ShapeCastOptions{}, a);
        PhysicsSystem::ShapeCastAll(second, shape, motion, everything(), ShapeCastOptions{}, b);
        CHECK_EQ(a.size(), cold.size());
        CHECK_EQ(a.size(), b.size());
        for (size_t i = 0; i < std::min(a.size(), std::min(b.size(), cold.size())); ++i) {
            CHECK_MSG(bitsOf(a[i].fraction) == bitsOf(cold[i].fraction) && sameBits(a[i].point, cold[i].point) && sameBits(a[i].normal, cold[i].normal), "cold and warm");
            CHECK_MSG(bitsOf(a[i].fraction) == bitsOf(b[i].fraction) && sameBits(a[i].point, b[i].point) && sameBits(a[i].normal, b[i].normal), "two creation orders");
        }
        CHECK(!a.empty());
    }

    // Bad input: no hit, no crash.
    entt::registry registry;
    makeBox(registry, glm::vec3(0.0f), glm::vec3(2.0f));
    const PhysicsShape good = sphere(glm::vec3(-5.0f, 0.0f, 0.0f), 0.5f);
    CHECK(cast(registry, good, glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, good, glm::vec3(0.0f)).hit);
    CHECK(!cast(registry, good, glm::vec3(1.0e-9f, 0.0f, 0.0f)).hit);
    {
        // No motion is no cast, even for a shape that is buried in what it is cast at: the overlap is OverlapShapeHits' to report.
        const PhysicsShape buried = sphere(glm::vec3(0.0f), 0.5f);
        CHECK_MSG(cast(registry, buried, glm::vec3(1.0f, 0.0f, 0.0f)).startsOverlapping, "with a motion, a buried shape is reported");
        CHECK_MSG(!cast(registry, buried, glm::vec3(0.0f)).hit, "with none it is not");
        CHECK(!cast(registry, buried, glm::vec3(1.0e-9f, 0.0f, 0.0f)).hit);
        std::vector<ShapeCastHit> none;
        PhysicsSystem::ShapeCastAll(registry, buried, glm::vec3(0.0f), everything(), ShapeCastOptions{}, none);
        CHECK(none.empty());
    }
    CHECK(!cast(registry, good, glm::vec3(kNaN, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, good, glm::vec3(kInf, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, good, glm::vec3(10.0f, 0.0f, -kInf)).hit);
    CHECK(!cast(registry, sphere(glm::vec3(kNaN, 0.0f, 0.0f), 0.5f), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, sphere(glm::vec3(-5.0f, kInf, 0.0f), 0.5f), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    CHECK_MSG(!cast(registry, sphere(glm::vec3(-5.0f, 0.0f, 0.0f), 0.0f), glm::vec3(10.0f, 0.0f, 0.0f)).hit, "a zero-radius shape is nothing");
    CHECK(!cast(registry, sphere(glm::vec3(-5.0f, 0.0f, 0.0f), -1.0f), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, sphere(glm::vec3(-5.0f, 0.0f, 0.0f), kNaN), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, capsule(glm::vec3(-5.0f, 0.0f, 0.0f), 0.5f, -1.0f), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, capsule(glm::vec3(-5.0f, 0.0f, 0.0f), kNaN, 2.0f), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, box(glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(0.5f, -0.5f, 0.5f)), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    CHECK(!cast(registry, box(glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(0.5f, kNaN, 0.5f)), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    glm::mat3 broken(1.0f);
    broken[1][1] = kNaN;
    CHECK(!cast(registry, box(glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(0.5f), broken), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    std::vector<ShapeCastHit> none;
    PhysicsSystem::ShapeCastAll(registry, good, glm::vec3(kNaN), everything(), ShapeCastOptions{}, none);
    CHECK(none.empty());
    // A collider with no solid shape is not a target: a box of negative size, a hull flattened to nothing on an axis.
    {
        entt::registry odd;
        makeBox(odd, glm::vec3(0.0f), glm::vec3(2.0f, -2.0f, 2.0f));
        makeHull(odd, prism, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(1.0f, 1.0e-13f, 1.0f));
        CHECK_MSG(!cast(odd, good, glm::vec3(10.0f, 0.0f, 0.0f)).hit, "a negative box and a hull flattened below what can be placed (a determinant under 1e-12) are nothing");
        CHECK_MSG(!cast(odd, sphere(glm::vec3(-5.0f, 0.0f, 0.0f), 0.3f), glm::vec3(10.0f, 0.0f, 0.0f)).hit, "...whatever the shape that is cast at the sheet");
        // The narrowphase would ADD a negative extent to the cast shape's reach, so it is a shape big enough to reach into the mirrored box that tells a
        // collider that is refused from one that is merely missed: a sphere of radius 3 and a box of half 3 cast through the middle of a box of size -2.
        CHECK_MSG(!cast(odd, sphere(glm::vec3(-5.0f, 0.0f, 0.0f), 3.0f), glm::vec3(10.0f, 0.0f, 0.0f)).hit,
                  "a sphere big enough to reach the mirrored box still finds nothing: the collider is refused, not missed");
        CHECK(!cast(odd, box(glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(3.0f)), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
        CHECK(!cast(odd, capsule(glm::vec3(-5.0f, 0.0f, 0.0f), 3.0f, 8.0f), glm::vec3(10.0f, 0.0f, 0.0f)).hit);
        std::vector<ShapeCastHit> every;
        PhysicsSystem::ShapeCastAll(odd, sphere(glm::vec3(-5.0f, 0.0f, 0.0f), 3.0f), glm::vec3(10.0f, 0.0f, 0.0f), everything(), ShapeCastOptions{}, every);
        CHECK(every.empty());
    }
    // A trigger a shape starts inside is reported as one.
    {
        entt::registry volumes;
        const entt::entity volume = makeBox(volumes, glm::vec3(0.0f), glm::vec3(2.0f));
        volumes.get<BoxColliderComponent>(volume).isTrigger = true;
        CHECK(!cast(volumes, sphere(glm::vec3(0.0f), 0.3f), glm::vec3(5.0f, 0.0f, 0.0f)).hit);
        const ShapeCastHit inside = cast(volumes, sphere(glm::vec3(0.0f), 0.3f), glm::vec3(5.0f, 0.0f, 0.0f), withTriggers());
        CHECK(inside.hit && inside.startsOverlapping && inside.isTrigger);
    }
    // A collider at NaN is not a target; an empty world has nothing; a huge motion that is finite works.
    makeBox(registry, glm::vec3(kNaN, 0.0f, 0.0f), glm::vec3(2.0f));
    CHECK(cast(registry, good, glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    entt::registry empty;
    CHECK(!cast(empty, good, glm::vec3(10.0f, 0.0f, 0.0f)).hit);
    // A finite motion far beyond the supported world is nonsense in, but not a crash.
    cast(registry, good, glm::vec3(1.0e7f, 0.0f, 0.0f));
}

// ================================================================================================
// 2. The settled body: how deep the solver lets a body rest
// ================================================================================================

// A box, a capsule and a sphere settled for 300 ticks by PhysicsSystem::Update on a box, a rotated box, a hull and flat terrain: the deepest
// PhysicsSystem::OverlapShapeHits depth over the last 100 ticks is the resting band the cast has to call touching (kSlop is 5 mm, and the
// solver works off only the excess). It is printed, kShapeCastRestDepth is held to be at least twice it, and a cast from the settled pose
// into the floor hits at distance 0 without overlapping, along it and away from it does not.
void testASettledBodyIsAtRestNotInsideWhatItStandsOn() {
    const std::string slab = writePrism("settled_slab", {{-10.0f, -0.5f}, {10.0f, -0.5f}, {10.0f, 0.5f}, {-10.0f, 0.5f}}, 20.0f);
    float deepest = 0.0f;
    float highest = 0.0f;   // how far a body rests ABOVE the floor it touches, at most (a gap the cast would have to cross)
    int cases = 0;
    for (int floorKind = 0; floorKind < 4; ++floorKind) {
        for (int bodyKind = 0; bodyKind < 3; ++bodyKind) {
            entt::registry registry;
            entt::entity floor = entt::null;
            switch (floorKind) {
            case 0: floor = makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f)); break;
            case 1: floor = makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f), glm::vec3(0.0f, 0.6f, 0.0f)); break;
            case 2: floor = makeHull(registry, slab, glm::vec3(0.0f, -0.5f, 0.0f)); break;
            default: {
                // Terrain with no hills: a height scale of 0 is a flat grid at y = 0.
                floor = registry.create();
                registry.emplace<TransformComponent>(floor);
                registry.emplace<HeightfieldColliderComponent>(floor).heightScale = 0.0f;
                break;
            }
            }
            entt::entity body = entt::null;
            switch (bodyKind) {
            case 0: body = makeBox(registry, glm::vec3(0.3f, 0.8f, -0.2f), glm::vec3(1.0f), glm::vec3(0.0f, 0.3f, 0.0f)); break;
            case 1: body = makeCapsule(registry, glm::vec3(0.3f, 1.2f, -0.2f), 0.4f, 1.6f); break;
            default: body = makeSphere(registry, glm::vec3(0.3f, 1.0f, -0.2f), 0.5f); break;
            }
            registry.emplace<RigidBodyComponent>(body);

            float deepestHere = 0.0f;
            QueryFilter self;
            self.ignore = body;
            for (int tick = 0; tick < 300; ++tick) {
                PhysicsSystem::Update(registry, 1.0f / 60.0f);
                if (tick < 200) continue;
                PhysicsShape shape;
                CHECK(PhysicsShape::OfEntity(registry, body, shape));
                std::vector<PhysicsSystem::OverlapHit> overlaps;
                PhysicsSystem::OverlapShapeHits(registry, shape, overlaps, self);
                for (const PhysicsSystem::OverlapHit& overlap : overlaps) {
                    if (overlap.entity == floor) deepestHere = std::max(deepestHere, overlap.depth);
                }
            }
            deepest = std::max(deepest, deepestHere);
            ++cases;
            const std::string what = std::string(bodyKind == 0 ? "a box" : bodyKind == 1 ? "a capsule" : "a sphere") + " settled on " +
                                     (floorKind == 0 ? "a box" : floorKind == 1 ? "a rotated box" : floorKind == 2 ? "a hull" : "terrain");
            std::printf("    settled on %s: %s, deepest %.6f m\n", floorKind == 0 ? "a box" : floorKind == 1 ? "a rotated box" : floorKind == 2 ? "a hull" : "terrain",
                        bodyKind == 0 ? "a box" : bodyKind == 1 ? "a capsule" : "a sphere", deepestHere);
            // The case holds something only if the body is really in the floor: a body that came to rest above it, or a floor that
            // OverlapShapeHits does not report, would leave deepestHere 0 and the "twice the deepest" check below true of anything.
            CHECK_MSG(deepestHere > 0.0025f, what + ": the settled body was measured inside the floor (the case is not vacuous)");

            PhysicsShape settled;
            CHECK(PhysicsShape::OfEntity(registry, body, settled));
            const ShapeCastHit down = cast(registry, settled, glm::vec3(0.0f, -1.0f, 0.0f), self);
            CHECK_MSG(down.hit && down.entity == floor, what + ": cast down, it meets the floor");
            CHECK_MSG(!down.startsOverlapping, what + ": as touching, not as overlapping");
            CHECK_MSG(down.distance < 2.0e-3f, what + ": at distance 0 (to a tolerance and a hair)");
            highest = std::max(highest, down.distance);
            const ShapeCastHit along = cast(registry, settled, glm::vec3(1.0f, 0.0f, 0.5f), self);
            if (floorKind == 3 && bodyKind == 0) {
                // The solver's model, not the cast's: CollideObb's second half treats a surface vertex that is inside the box as a contact, and a box
                // resting its 5.7 mm in the ground has the grid's vertices (at the surface) inside its side faces as it slides: the first 5.7 mm of each
                // is a contact along the SIDE face's normal. A box sliding on terrain is stopped by that at every vertex, in the solver and in the cast
                // alike; a character that wants to slide uses a capsule (its end spheres see a flat surface).
                CHECK_MSG(along.hit && std::fabs(along.normal.y) < 0.1f, what + ": a box sliding on terrain meets the grid's vertices at its side, as the solver's contacts do");
            } else {
                CHECK_MSG(!along.hit, what + ": along the floor it rests on: nothing");
            }
            CHECK_MSG(!cast(registry, settled, glm::vec3(0.0f, 1.0f, 0.0f), self).hit, what + ": away from it: nothing");
        }
    }
    std::printf("  settled bodies: %d cases (a box, a capsule and a sphere on a box, a rotated box, a hull and terrain); deepest resting depth over the last 100 of 300 ticks: %.6f m (kSlop 0.005); furthest above the floor: %.6f m; kShapeCastRestDepth %.4f m\n",
                cases, deepest, highest, kShapeCastRestDepth);
    CHECK_EQ(cases, 12);
    CHECK_MSG(kShapeCastRestDepth >= 2.0f * deepest, "the resting band is at least twice the deepest depth a settled body was measured at");
}

// The band is the depth a LONE body rests at. A body that carries a load sinks deeper (the solver works off only what is past kSlop, one
// step at a time, and a stack of equal masses is the worst case: three unit boxes of mass 1 settle with the lowest 14 mm into the floor,
// two of them 9 mm, four 5.7 mm), and a cast from it with the default options reports an overlap, as it must for a depth the band does
// not cover. The caller who stands a body under load (S2's character controller on a moving platform with a crate on it) passes its own
// skin in ShapeCastOptions::initialOverlapDepth, and the same cast is then touching. Held for stacks of one to five boxes: the verdict is
// "overlapping" exactly when the settled depth is past the band, and at least one stack is.
void testALoadedBodyRestsDeeperThanTheBandAndTheOptionMovesIt() {
    int deeperThanTheBand = 0;
    for (int height = 1; height <= 5; ++height) {
        entt::registry registry;
        const entt::entity floor = makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
        entt::entity lowest = entt::null;
        for (int i = 0; i < height; ++i) {
            const entt::entity crate = makeBox(registry, glm::vec3(0.0f, 0.5f + 1.1f * static_cast<float>(i), 0.0f));
            registry.emplace<RigidBodyComponent>(crate);
            if (i == 0) lowest = crate;
        }
        QueryFilter self;
        self.ignore = lowest;
        float depth = 0.0f;
        for (int tick = 0; tick < 900; ++tick) {
            PhysicsSystem::Update(registry, 1.0f / 60.0f);
        }
        PhysicsShape settled;
        CHECK(PhysicsShape::OfEntity(registry, lowest, settled));
        std::vector<PhysicsSystem::OverlapHit> overlaps;
        PhysicsSystem::OverlapShapeHits(registry, settled, overlaps, self);
        for (const PhysicsSystem::OverlapHit& overlap : overlaps) {
            if (overlap.entity == floor) depth = std::max(depth, overlap.depth);
        }
        std::printf("    a stack of %d unit boxes: the lowest rests %.5f m in the floor (the band is %.3f)\n", height, depth, kShapeCastRestDepth);
        const std::string what = "a stack of " + std::to_string(height);
        CHECK_MSG(depth > 0.0025f, what + ": the lowest box is in the floor (the case is not vacuous)");
        CHECK_MSG(depth < 0.03f, what + ": and the solver still holds it well short of 3 cm");
        const ShapeCastHit plain = cast(registry, settled, glm::vec3(0.0f, -1.0f, 0.0f), self);
        CHECK_MSG(plain.hit && plain.entity == floor, what + ": the default cast meets the floor");
        CHECK_EQ(plain.startsOverlapping, depth > kShapeCastRestDepth);
        if (depth > kShapeCastRestDepth) {
            ++deeperThanTheBand;
            CHECK_MSG(plain.penetration > kShapeCastRestDepth, what + ": an overlap reports the depth it found");
        }
        ShapeCastOptions skin;
        skin.initialOverlapDepth = 0.03f;
        const ShapeCastHit skinned = PhysicsSystem::ShapeCast(registry, settled, glm::vec3(0.0f, -1.0f, 0.0f), self, skin);
        CHECK_MSG(skinned.hit && skinned.entity == floor && !skinned.startsOverlapping, what + ": with a skin of 3 cm it is touching the floor");
        CHECK_MSG(skinned.distance < 2.0e-3f, what + ": at distance 0 (to a tolerance and a hair)");
        // Away from the floor it is the crate above that is touched (a stack's boxes rest on each other), never the floor.
        const ShapeCastHit up = PhysicsSystem::ShapeCast(registry, settled, glm::vec3(0.0f, 1.0f, 0.0f), self, skin);
        CHECK_MSG(!up.hit || up.entity != floor, what + ": and away from the floor it is not the floor that is hit");
    }
    CHECK_MSG(deeperThanTheBand >= 1, "at least one stack rests past the band, or this case no longer shows the band's limit (and its comment can lose the caveat)");
}

// The band has an upper edge, and the default options are asked on both sides of it: buried 11.5 mm is resting, 12.5 mm and 3 cm are an overlap, for
// a sphere, a capsule and a box alike. (The settled bodies above sit at 5.7 mm; nothing else held the 12 mm line itself.)
void testTheRestingBandEndsWhereItSays() {
    struct Shape {
        const char* name;
        PhysicsShape (*make)(float);
    };
    // Each shape stands with its lowest point `bury` below the top face (y = 0) of a floor slab, 20 m across.
    const Shape shapes[] = {
        {"a sphere", [](float bury) { return sphere(glm::vec3(0.0f, 0.5f - bury, 0.0f), 0.5f); }},
        {"a capsule", [](float bury) { return capsule(glm::vec3(0.0f, 0.9f - bury, 0.0f), 0.4f, 1.8f); }},
        {"a box", [](float bury) { return box(glm::vec3(0.0f, 0.5f - bury, 0.0f), glm::vec3(0.5f)); }},
    };
    for (const Shape& shape : shapes) {
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
        const std::string name = shape.name;
        const ShapeCastHit resting = cast(registry, shape.make(0.0115f), glm::vec3(0.0f, -1.0f, 0.0f));
        CHECK_MSG(resting.hit && !resting.startsOverlapping, name + " buried 11.5 mm is resting: a hit at distance 0, not an overlap");
        CHECK_MSG(resting.distance < 2.0e-3f, name + " buried 11.5 mm is hit at distance 0");
        CHECK_MSG(!cast(registry, shape.make(0.0115f), glm::vec3(0.0f, 1.0f, 0.0f)).hit, name + " buried 11.5 mm moving away: nothing");
        for (const float bury : {0.0125f, 0.03f}) {
            const ShapeCastHit overlapping = cast(registry, shape.make(bury), glm::vec3(0.0f, 1.0f, 0.0f));
            CHECK_MSG(overlapping.hit && overlapping.startsOverlapping, name + " buried past the band, even moving away from the floor, is an overlap");
            CHECK_MSG(overlapping.fraction == 0.0f && overlapping.distance == 0.0f, name + ": reported at fraction 0");
            CHECK_CLOSE(overlapping.penetration, bury, 2.0e-3f);
            CHECK_MSG(overlapping.normal.y > 0.99f, name + ": with the way out, up");
        }
    }
}

// ================================================================================================
// The band follows the scene (S2, step 0)
// ================================================================================================

// What one settled body measured: the deepest OverlapShapeHits depth over the last 1.5 s of 5, the pose it ended in, and the default cast (the options a
// script's shapeCast is given) from that pose straight down.
struct SettledMeasure {
    float deepest{0.0f};
    ShapeCastHit down;
    ShapeCastHit along;
    entt::entity floor{entt::null};
};

// `bodyKind` 0 a box, 1 a capsule, 2 a sphere; `floorKind` 0 a box, 1 flat terrain. The settings are the scene's: they are set in the registry's context
// and the registry is stepped at the rate they ask for, which is how the app steps a scene that carries them.
SettledMeasure settleUnderSettings(const PhysicsSettings& settings, int bodyKind, int floorKind) {
    SettledMeasure measured;
    entt::registry registry;
    registry.ctx().emplace<PhysicsSettings>(settings);
    entt::entity floor = entt::null;
    if (floorKind == 0) {
        floor = makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    } else {
        floor = registry.create();
        registry.emplace<TransformComponent>(floor);
        registry.emplace<HeightfieldColliderComponent>(floor).heightScale = 0.0f;
    }
    entt::entity body = entt::null;
    switch (bodyKind) {
    case 0: body = makeBox(registry, glm::vec3(0.3f, 0.8f, -0.2f), glm::vec3(1.0f)); break;
    case 1: body = makeCapsule(registry, glm::vec3(0.3f, 1.2f, -0.2f), 0.4f, 1.6f); break;
    default: body = makeSphere(registry, glm::vec3(0.3f, 1.0f, -0.2f), 0.5f); break;
    }
    registry.emplace<RigidBodyComponent>(body);

    const float step = 1.0f / settings.solver.stepHz;
    const int ticks = static_cast<int>(std::lround(5.0f / step));
    const int measuredFrom = static_cast<int>(std::lround(3.5f / step));
    QueryFilter self;
    self.ignore = body;
    for (int tick = 0; tick < ticks; ++tick) {
        PhysicsSystem::Update(registry, step);
        if (tick < measuredFrom) continue;
        PhysicsShape shape;
        CHECK(PhysicsShape::OfEntity(registry, body, shape));
        std::vector<PhysicsSystem::OverlapHit> overlaps;
        PhysicsSystem::OverlapShapeHits(registry, shape, overlaps, self);
        for (const PhysicsSystem::OverlapHit& overlap : overlaps) {
            if (overlap.entity == floor) measured.deepest = std::max(measured.deepest, overlap.depth);
        }
    }
    PhysicsShape settled;
    CHECK(PhysicsShape::OfEntity(registry, body, settled));
    measured.down = cast(registry, settled, glm::vec3(0.0f, -1.0f, 0.0f), self);
    measured.along = cast(registry, settled, glm::vec3(1.0f, 0.0f, 0.5f), self);
    measured.floor = floor;
    return measured;
}

// THE BAND IS THE SCENE'S, NOT A CONSTANT OF THE DEFAULT SETTINGS. kShapeCastRestDepth was measured at the defaults (slop 5 mm, 60 steps a second,
// 9.81 m/s^2), and S32 made all three of those scene settings: a scene whose slop is 2 cm lets a body rest 2 cm in what it stands on, which is past the
// 12 mm band, and the cast with its default options (the script ABI's shapeCast, which has no argument for another) then reports an OVERLAP at fraction
// 0 on every call from a body at rest. This measures the resting depth at slop 0.02, at 30 and 120 steps a second and at three times the gravity, and
// holds the default cast from each settled pose to be touching and not overlapping, floor and terrain, three body kinds. The numbers it prints are the
// ones the formula in PhysicsSystem::RestingBand was fitted to.
void testTheRestingBandFollowsTheScenesSettings() {
    struct Row {
        const char* name;
        float slop;
        float hz;
        float gravity;
    };
    const Row rows[] = {
        {"the defaults", 0.005f, 60.0f, 9.81f},
        {"slop 2 cm", 0.02f, 60.0f, 9.81f},
        {"slop 5 cm", 0.05f, 60.0f, 9.81f},
        {"slop 1 mm", 0.001f, 60.0f, 9.81f},
        {"30 steps a second", 0.005f, 30.0f, 9.81f},
        {"120 steps a second", 0.005f, 120.0f, 9.81f},
        {"240 steps a second", 0.005f, 240.0f, 9.81f},
        {"three times the gravity", 0.005f, 60.0f, 29.43f},
        {"slop 2 cm, 30 steps a second, three times the gravity", 0.02f, 30.0f, 29.43f},
        {"slop 1 mm, 120 steps a second, half the gravity", 0.001f, 120.0f, 4.905f},
    };
    for (const Row& row : rows) {
        PhysicsSettings settings;
        settings.gravity = glm::vec3(0.0f, -row.gravity, 0.0f);
        settings.solver.slop = row.slop;
        settings.solver.stepHz = row.hz;
        float deepestOfRow = 0.0f;
        for (int floorKind = 0; floorKind < 2; ++floorKind) {
            for (int bodyKind = 0; bodyKind < 3; ++bodyKind) {
                const SettledMeasure measured = settleUnderSettings(settings, bodyKind, floorKind);
                deepestOfRow = std::max(deepestOfRow, measured.deepest);
                const std::string what = std::string(row.name) + ", " + (bodyKind == 0 ? "a box" : bodyKind == 1 ? "a capsule" : "a sphere") + " on " +
                                         (floorKind == 0 ? "a box" : "terrain");
                CHECK_MSG(measured.deepest > 0.0005f, what + ": the settled body was measured inside the floor (the case is not vacuous)");
                CHECK_MSG(measured.down.hit && measured.down.entity == measured.floor, what + ": cast down, it meets the floor");
                CHECK_MSG(!measured.down.startsOverlapping, what + ": as touching, not as overlapping (the default options)");
                CHECK_MSG(measured.down.distance < 2.0e-3f, what + ": at distance 0 (to a tolerance and a hair)");
                if (!(floorKind == 1 && bodyKind == 0)) CHECK_MSG(!measured.along.hit, what + ": along the floor it rests on: nothing");
            }
        }
        std::printf("    %-58s deepest resting depth %.6f m\n", row.name, deepestOfRow);

        // The number itself, which the touching test cannot pin where the 12 mm floor covers the depth: twice what was measured, and never less than the constant, to a tenth of a millimetre
        // (the closed form is the measured depth to a few micrometres).
        entt::registry scene;
        scene.ctx().emplace<PhysicsSettings>(settings);
        const float band = PhysicsSystem::RestingBand(scene);
        const float expected = std::max(kShapeCastRestDepth, 2.0f * deepestOfRow);
        CHECK_MSG(std::fabs(band - expected) < 1.0e-4f, std::string(row.name) + ": the band is twice the deepest rest, never less than the constant (" + std::to_string(band) + " against " + std::to_string(expected) + ")");
        CHECK_MSG(band >= 1.99f * deepestOfRow, std::string(row.name) + ": and it covers (all but a few micrometres of) twice what was measured");
    }

    // At the defaults, in a registry with no settings at all, and with a SMALLER slop (a body rests shallower than the constant): the constant, to the bit.
    entt::registry none;
    CHECK_MSG(PhysicsSystem::RestingBand(none) == kShapeCastRestDepth, "a registry with no settings: the constant, to the bit");
    entt::registry defaults;
    defaults.ctx().emplace<PhysicsSettings>();
    CHECK_MSG(PhysicsSystem::RestingBand(defaults) == kShapeCastRestDepth, "the default settings: the constant, to the bit");
    entt::registry tight;
    PhysicsSettings smaller;
    smaller.solver.slop = 0.001f;
    tight.ctx().emplace<PhysicsSettings>(smaller);
    CHECK_MSG(PhysicsSystem::RestingBand(tight) == kShapeCastRestDepth, "a smaller slop does not narrow it below the constant");

    // Unsafe numbers: a NaN gravity is the default's, a correction of 0 is held (the depth has no limit there), a huge slop is capped at a metre, and a NaN slop is the default slop.
    entt::registry odd;
    PhysicsSettings strange;
    strange.gravity = glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
    odd.ctx().emplace<PhysicsSettings>(strange);
    CHECK_MSG(PhysicsSystem::RestingBand(odd) == kShapeCastRestDepth, "a gravity that is not a number reads as the default");
    PhysicsSettings noCorrection;
    noCorrection.solver.correction = 0.0f;
    odd.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings(noCorrection));
    CHECK_MSG(PhysicsSystem::RestingBand(odd) > kShapeCastRestDepth && std::isfinite(PhysicsSystem::RestingBand(odd)), "a correction of 0 widens the band by a bounded factor");
    PhysicsSettings huge;
    huge.solver.slop = 50.0f;
    odd.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings(huge));
    CHECK_MSG(PhysicsSystem::RestingBand(odd) == 1.0f, "a slop of 50 m is a band of 1 m");
    PhysicsSettings notANumber;
    notANumber.solver.slop = std::numeric_limits<float>::quiet_NaN();
    odd.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings(notANumber));
    CHECK_MSG(PhysicsSystem::RestingBand(odd) == kShapeCastRestDepth, "a slop that is not a number is the default slop");

    // A band of the caller's own is used as it is, at any settings: 0 is a band of nothing (every start is an overlap) and 0.012 is the old constant.
    entt::registry wide;
    PhysicsSettings twoCentimetres;
    twoCentimetres.solver.slop = 0.02f;
    wide.ctx().emplace<PhysicsSettings>(twoCentimetres);
    makeBox(wide, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const PhysicsShape buried = sphere(glm::vec3(0.0f, 0.5f - 0.015f, 0.0f), 0.5f);
    ShapeCastOptions own;
    own.initialOverlapDepth = 0.012f;
    CHECK_MSG(PhysicsSystem::ShapeCast(wide, buried, glm::vec3(0.0f, -1.0f, 0.0f), QueryFilter{}, own).startsOverlapping, "a band of 0.012 of the caller's own: 15 mm deep is an overlap at a slop of 2 cm, as it always was");
    CHECK_MSG(!PhysicsSystem::ShapeCast(wide, buried, glm::vec3(0.0f, -1.0f, 0.0f), QueryFilter{}).startsOverlapping, "and the default, which is the scene's, calls it touching");
    ShapeCastOptions nothing;
    nothing.initialOverlapDepth = 0.0f;
    CHECK_MSG(PhysicsSystem::ShapeCast(wide, buried, glm::vec3(0.0f, -1.0f, 0.0f), QueryFilter{}, nothing).startsOverlapping, "and a band of 0 is the caller's: every start deeper than nothing is an overlap");
}

// A sphere that falls on flat ground beside a ridge hits the ground, whichever order the grid hands the triangles over in. Every (feature, triangle) pair is a target of its
// own and the answer is the earliest hit, and a pair that ends without one (an edge the face-over-edge rule dropped, a contact from behind) still carries the fraction it ended
// at: taking it for a candidate loses a hit that another pair, visited earlier, found. The statement-deletion sweep's survivor `if (!candidate.hit) return;` was killed by no
// case, and 2312 of 3 million random casts changed their answer without it (a hit became a miss), so this is the sweep's own: spheres on the flat of ridged grids, each held to
// the closed form of a fall onto a plane. The first three scenes are the ones the random battery printed.
void testAHitIsNotLostToAPairThatEndedWithoutOne() {
    struct Scene {
        uint32_t width;
        uint32_t depth;
        float ridge;
        glm::vec3 centre;
        float radius;
        glm::vec3 motion;
        float maxFraction;
        float tolerance;
    };
    std::vector<Scene> scenes = {
        {7, 10, 0.0718171149f, glm::vec3(1.4590044f, 0.312558115f, 3.09573555f), 0.236917064f, glm::vec3(-0.703606784f, -1.40776408f, -0.416857213f), 0.483305365f, 1.0e-4f},
        {10, 8, 0.397388458f, glm::vec3(-1.51656246f, 0.51795733f, 0.673037052f), 0.497957319f, glm::vec3(-0.405370772f, -0.293371737f, -2.07050586f), 0.869322181f, 1.0e-4f},
        {11, 5, 0.269183844f, glm::vec3(-2.42715383f, 1.27895808f, 0.916320324f), 0.278958112f, glm::vec3(-0.838669002f, -2.2231195f, -0.96480149f), 0.8042292f, 0.00289141876f},
    };
    Lcg rng(0x51de7);
    for (int i = 0; i < 1200; ++i) {
        Scene s;
        s.width = static_cast<uint32_t>(rng.integer(5, 11));
        s.depth = static_cast<uint32_t>(rng.integer(5, 11));
        s.ridge = static_cast<float>(rng.range(0.03, 0.45));
        s.radius = static_cast<float>(rng.range(0.03, 0.5));
        const float side = rng.chance(0.5) ? 1.0f : -1.0f;
        const float ridgeX = static_cast<float>(s.width / 2) - 0.5f * static_cast<float>(s.width);
        const float x = static_cast<float>(rng.range(1.0 + s.radius + 0.3, 0.5 * static_cast<double>(s.width) - 1.0 - s.radius - 0.3));
        const float z = static_cast<float>(rng.range(-0.5 * static_cast<double>(s.depth) + s.radius + 0.3, 0.5 * static_cast<double>(s.depth) - 1.0 - s.radius - 0.3));
        const float height = static_cast<float>(rng.range(0.02, 1.2));
        s.centre = glm::vec3(ridgeX + side * x, s.radius + height, z);
        const float fall = static_cast<float>(rng.range(0.3, 3.0));
        const float toward = static_cast<float>(rng.range(-0.5, 0.5));
        const float along = static_cast<float>(rng.range(-1.0, 1.0));
        s.motion = glm::vec3(-side * toward, -fall, along);
        s.maxFraction = rng.chance(0.5) ? 1.0f : static_cast<float>(rng.range(0.4, 1.0));
        s.tolerance = rng.chance(0.8) ? ShapeSweep::Tolerance(8.0f) : static_cast<float>(rng.range(1.0e-4, 3.0e-3));
        scenes.push_back(s);
    }
    int checked = 0;
    for (const Scene& s : scenes) {
        std::vector<float> heights(static_cast<size_t>(s.width) * s.depth, 0.0f);
        for (uint32_t z = 0; z < s.depth; ++z) heights[static_cast<size_t>(z) * s.width + s.width / 2] = s.ridge;
        Heightfield field;
        CHECK(field.Build(s.width, s.depth, 4.0f, std::move(heights)));
        const float expected = (s.centre.y - s.radius) / -s.motion.y;
        const float length = glm::length(s.motion);
        // The foot of the sphere stays on the flat part: it is over the ridge's flank (and the answer is not the floor's) only if it ends near it.
        const float ridgeX = static_cast<float>(s.width / 2) - 0.5f * static_cast<float>(s.width);
        const float endX = s.centre.x + s.motion.x * expected;
        const float endZ = s.centre.z + s.motion.z * expected;
        // The grid's vertices are at i - width / 2: from -width / 2 to width / 2 - 1, so it is not centred on the origin for an even width.
        const float edge = s.radius + 0.3f;
        const bool onTheGrid = endX > -0.5f * static_cast<float>(s.width) + edge && endX < 0.5f * static_cast<float>(s.width) - 1.0f - edge &&
                               endZ > -0.5f * static_cast<float>(s.depth) + edge && endZ < 0.5f * static_cast<float>(s.depth) - 1.0f - edge;
        if (!(expected < s.maxFraction) || !onTheGrid || std::fabs(endX - ridgeX) < 1.0f + s.radius + 0.1f) continue;
        ShapeSweep::Caster caster;
        caster.endA = caster.endB = s.centre;
        caster.radius = s.radius;
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(caster, s.motion, field, s.tolerance, s.maxFraction);
        CHECK_MSG(hit.hit && std::fabs(hit.t - expected) < 2.0f * s.tolerance / length + 1.0e-5f, "a sphere falling on flat ground is hit where it reaches it");
        CHECK_MSG(hit.hit && hit.normal.y > 0.9999f, "by the ground's face, which is up");
        ++checked;
    }
    CHECK_MSG(checked >= 600, "enough of the scenes are the ones the case is about");
}

// A feature that starts BEHIND the surface within the slab is in the solver's first branch (CollectSphere, "inside the solid"): a contact straight up through the top, with
// the depth it is under. A box's corners and a thin capsule's ends are points of (almost) no radius, and a body at rest has settled 5.7 mm into the ground, so every one of them
// is behind the triangle it rests on, and no triangle sees them from the front. Before this case a box that rested on terrain and was cast down fell through it (found by a
// random battery that held the cast against the solver's own CollideObb along the motion: 34 of 1804 starts in the band, every one of them a box, tunnelled; the statement-deletion
// sweep's survivors were what sent it there). The only starts whose answer is changed are those with a feature in the slab: the cases above and the corpus have none.
void testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt() {
    const float tolerance = ShapeSweep::Tolerance(4.0f);
    // Vertices at the integers, so the centre of the cell (0.5, 0.5) has none within 0.3: the vertex half of a box's sweep has nothing to say here.
    const auto flatField = [](float thickness, float slopeAlongX) {
        std::vector<float> heights(64, 0.0f);
        for (int z = 0; z < 8; ++z) {
            for (int x = 0; x < 8; ++x) heights[static_cast<size_t>(z) * 8 + static_cast<size_t>(x)] = slopeAlongX * static_cast<float>(x);
        }
        Heightfield field;
        CHECK(field.Build(8, 8, thickness, std::move(heights)));
        return field;
    };
    const auto sunkBox = [](float surface, float sink) {
        // A box turned about y, its bottom face `sink` below the surface: four corners behind the plane.
        const glm::mat3 yaw(glm::vec3(std::cos(0.3f), 0.0f, std::sin(0.3f)), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(-std::sin(0.3f), 0.0f, std::cos(0.3f)));
        return box(glm::vec3(0.5f, surface - sink + 0.2f, 0.5f), glm::vec3(0.18f, 0.2f, 0.17f), yaw);
    };

    const Heightfield flat = flatField(4.0f, 0.0f);
    for (const float sink : {0.0005f, 0.004f, 0.0057f, 0.0115f}) {
        const std::string what = "a box with its bottom " + std::to_string(sink * 1000.0f) + " mm into flat ground";
        for (const glm::vec3 motion : {glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.3f, -0.03f, 0.9f), glm::vec3(0.2f, -0.002f, 0.0f)}) {
            const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(casterOf(sunkBox(0.0f, sink)), motion, flat, tolerance);
            CHECK_MSG(hit.hit && hit.t == 0.0f, what + ", moving into the ground: a hit at fraction 0, where the solver already pushes it up");
            CHECK_MSG(nearVec(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f), 1.0e-6f), what + ": out through the top");
            CHECK_MSG(std::fabs(hit.gap + sink) < 1.0e-6f, what + ": the gap is minus the depth it is under");
            CHECK_MSG(hit.faceContact, what + ": a face contact");
            CHECK_MSG(hit.converged && hit.iterations == 1 && hit.bisections == 0, what + ": answered without a search");
        }
        // Along the surface, or away from it, is not a hit: the contact is there and the shape does not close on it.
        CHECK_MSG(!ShapeSweep::SweepTerrain(casterOf(sunkBox(0.0f, sink)), glm::vec3(0.2f, 0.0f, 0.0f), flat, tolerance).hit, what + ", sliding along it: nothing");
        CHECK_MSG(!ShapeSweep::SweepTerrain(casterOf(sunkBox(0.0f, sink)), glm::vec3(0.2f, -1.0e-5f, 0.0f), flat, tolerance).hit, what + ", closing on it at an angle under the grazing cut: nothing");
        CHECK_MSG(!ShapeSweep::SweepTerrain(casterOf(sunkBox(0.0f, sink)), glm::vec3(0.0f, 1.0f, 0.0f), flat, tolerance).hit, what + ", moving up and out: nothing");
        // Just over the grazing cut it is closing on the surface, and says so.
        CHECK_MSG(ShapeSweep::SweepTerrain(casterOf(sunkBox(0.0f, sink)), glm::vec3(0.2f, -4.0e-5f, 0.0f), flat, tolerance).hit, what + ", at 2e-4 under it: a hit");
    }

    // Where the contact is: on the surface straight above the feature, and the point of a hit that is a sphere's.
    {
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(casterOf(sunkBox(0.0f, 0.004f)), glm::vec3(0.0f, -1.0f, 0.0f), flat, tolerance);
        CHECK_MSG(hit.hit && std::fabs(hit.point.y) < 1.0e-6f, "the contact is on the surface");
        CHECK_MSG(std::fabs(hit.point.x - 0.5f) < 0.3f && std::fabs(hit.point.z - 0.5f) < 0.3f, "and straight above one of the corners that is behind it");
    }

    // The slab: a feature below the bottom of it has left the terrain, and one exactly at the bottom has not (the solver's `below <= thickness`).
    {
        const Heightfield thin = flatField(0.01f, 0.0f);
        const glm::vec3 down(0.0f, -0.5f, 0.0f);
        const auto tiny = [](float y) {
            ShapeSweep::Caster c;
            c.endA = c.endB = glm::vec3(0.5f, y, 0.5f);
            c.radius = 0.003f;
            return c;
        };
        CHECK_MSG(ShapeSweep::SweepTerrain(tiny(-0.0099f), down, thin, tolerance).hit, "a sphere of 3 mm 9.9 mm down in a slab of 10: inside it");
        CHECK_MSG(ShapeSweep::SweepTerrain(tiny(-0.01f), down, thin, tolerance).hit, "and exactly at the bottom of the slab: still in it");
        CHECK_MSG(!ShapeSweep::SweepTerrain(tiny(-0.0101f), down, thin, tolerance).hit, "10.1 mm down: it has left the terrain and falls");
        CHECK_MSG(!ShapeSweep::SweepTerrain(tiny(-0.3f), glm::vec3(0.0f, 0.5f, 0.0f), thin, tolerance).hit, "and moving up from below, passes through it");
        // Not behind the surface at all: the centre on it or above it is the front side's business and unchanged.
        CHECK_MSG(ShapeSweep::SweepTerrain(tiny(0.0f), down, thin, tolerance).hit, "a sphere with its centre on the surface is hit moving into it");
        CHECK_MSG(ShapeSweep::SweepTerrain(tiny(0.0f), down, thin, tolerance).t == 0.0f, "at fraction 0");
    }

    // Off the grid there is no column to be in.
    {
        ShapeSweep::Caster c;
        c.endA = c.endB = glm::vec3(100.0f, -0.004f, 0.5f);
        c.radius = 0.003f;
        CHECK_MSG(!ShapeSweep::SweepTerrain(c, glm::vec3(0.0f, -0.5f, 0.0f), flat, tolerance).hit, "a point beside the grid is under nothing");
    }

    // A slope: the contact is along the triangle's normal and the depth is measured along it (the solver's is the vertical one; the cast reports a separation).
    {
        const Heightfield slope = flatField(4.0f, 0.25f);
        float surface = 0.0f;
        glm::vec3 corners[3];
        glm::vec3 normal(0.0f);
        CHECK(slope.HeightAt(0.5f, 0.5f, surface) && slope.TriangleAt(0.5f, 0.5f, corners, normal));
        ShapeSweep::Caster c;
        c.endA = c.endB = glm::vec3(0.5f, surface - 0.004f, 0.5f);
        c.radius = 0.003f;
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(c, glm::vec3(0.0f, -1.0f, 0.0f), slope, tolerance);
        CHECK(hit.hit && hit.t == 0.0f);
        CHECK_MSG(nearVec(hit.normal, normal, 1.0e-5f) && normal.x < -0.15f, "the face's own normal, which leans downhill");
        CHECK_MSG(std::fabs(hit.gap + (0.003f + 0.004f * normal.y)) < 1.0e-6f, "the depth along the normal: the radius and the vertical depth times its cosine");
        CHECK_MSG(std::fabs(hit.point.y - surface) < 1.0e-6f && std::fabs(hit.point.x - 0.5f) < 1.0e-6f, "the contact is on the surface straight above the centre");
        // Uphill-facing motion that does not close on the face is not a hit: the same sphere moving along the slope's own tangent (up it) leaves it.
        const glm::vec3 tangent = glm::normalize(glm::vec3(normal.y, -normal.x, 0.0f));
        CHECK_MSG(!ShapeSweep::SweepTerrain(c, tangent * 0.2f, slope, tolerance).hit, "along the face: nothing");
    }

    // A thin capsule stands with its lower end in the ground and the other in the air: the end in the ground is the contact.
    {
        ShapeSweep::Caster c;
        c.endA = glm::vec3(0.5f, -0.004f, 0.5f);
        c.endB = glm::vec3(0.5f, 0.8f, 0.5f);
        c.radius = 0.005f;
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(c, glm::vec3(0.0f, -1.0f, 0.0f), flat, tolerance);
        CHECK_MSG(hit.hit && hit.t == 0.0f && std::fabs(hit.gap + 0.009f) < 1.0e-6f, "a capsule standing 4 mm into the ground by the centre of its lower end: 9 mm deep, a hit at 0");
    }

    // Through the registry, with the terrain component's own grid (flat, heightScale 0): the contract is the one the other shapes keep in the band.
    {
        entt::registry registry;
        const entt::entity ground = registry.create();
        registry.emplace<TransformComponent>(ground);
        auto& collider = registry.emplace<HeightfieldColliderComponent>(ground);
        collider.heightScale = 0.0f;
        const PhysicsShape resting = sunkBox(0.0f, 0.0057f);
        const ShapeCastHit down = cast(registry, resting, glm::vec3(0.0f, -0.5f, 0.0f));
        CHECK_MSG(down.hit && down.entity == ground && !down.startsOverlapping && down.distance < 1.0e-6f, "a box resting 5.7 mm into terrain, cast down: a hit at distance 0, not an overlap and not a fall through the floor");
        CHECK_MSG(nearVec(down.normal, glm::vec3(0.0f, 1.0f, 0.0f), 1.0e-5f), "with the ground's normal");
        CHECK_MSG(!cast(registry, resting, glm::vec3(0.2f, 0.0f, 0.0f)).hit, "sliding along it: nothing");
        CHECK_MSG(!cast(registry, resting, glm::vec3(0.0f, 0.5f, 0.0f)).hit, "lifting off it: nothing");
        const ShapeCastHit buried = cast(registry, sunkBox(0.0f, 0.0125f), glm::vec3(0.0f, -0.5f, 0.0f));
        CHECK_MSG(buried.hit && buried.startsOverlapping, "and past the band it is an overlap, as before");
    }
}

// ================================================================================================
// 3. The oracle: an independent first-contact time for a translating convex shape
// ================================================================================================
//
// Written from the DEFINITION of each shape, in double, and sharing nothing with the engine's sweep or its narrowphase: not CollisionSAT, not
// CollisionHull, not ShapeSweep, not the placement in PhysicsQueries.cpp. Every shape here is a CORE (the convex hull of a few points) grown by
// a radius: a box and a prism are their corners at radius 0, a capsule its two ends, a sphere one point. The distance between two shapes is the
// GJK distance between their cores less the two radii, and the distance between a translating shape and a fixed one is a CONVEX function of
// how far it has translated, so the first contact is found by ternary search for the bottom of the bowl and then bisection: an algorithm
// with nothing in common with conservative advancement. (The GJK is the one test_queries' oracle uses, copied here: both are test code and
// neither may depend on the other.)
//
// A SANDWICH, as in S3: the engine works in float and the oracle in double, and a cast that grazes is decided by the last bit, so the cast's
// fraction has to lie between T_out, the first time the shapes come within kOut of touching, and T_in, the first time shapes SHRUNK by a margin
// each touch. Where the two disagree the shapes graze and either answer is right.
namespace oracle {

using V3 = glm::dvec3;
using M3 = glm::dmat3;

constexpr double kShrink = 3.0e-4;    // each shape's inset for T_in: the pair is then inside each other by at least 3e-4 where they touch
constexpr double kSlack = 2.0e-4;     // what float placement and float arithmetic may add to a distance on top of the tolerance

// The trig is the engine's own pinned DetMath (the same bits on every machine and C library), which is what makes the corpus the same poses everywhere and
// the hash it prints a number the laptops can compare: with a libm sin and cos, a pose that is built from the oracle's own time of first contact (the
// near, grazing and slide modes) differs in its last bit between C libraries and so does everything after it. What is independent here is the
// convention (Rx * Ry * Rz) and everything the sweep does, not the sine.
M3 rotationOf(const glm::vec3& euler) {
    const double cx = static_cast<double>(DetMath::cos(euler.x)), sx = static_cast<double>(DetMath::sin(euler.x));
    const double cy = static_cast<double>(DetMath::cos(euler.y)), sy = static_cast<double>(DetMath::sin(euler.y));
    const double cz = static_cast<double>(DetMath::cos(euler.z)), sz = static_cast<double>(DetMath::sin(euler.z));
    const M3 rx(V3(1, 0, 0), V3(0, cx, sx), V3(0, -sx, cx));
    const M3 ry(V3(cy, 0, -sy), V3(0, 1, 0), V3(sy, 0, cy));
    const M3 rz(V3(cz, sz, 0), V3(-sz, cz, 0), V3(0, 0, 1));
    return rx * ry * rz;
}

V3 supportOf(const std::vector<V3>& points, const V3& direction) {
    size_t best = 0;
    double bestDot = glm::dot(points[0], direction);
    for (size_t i = 1; i < points.size(); ++i) {
        const double d = glm::dot(points[i], direction);
        if (d > bestDot) { bestDot = d; best = i; }
    }
    return points[best];
}

// The point of the convex hull of `simplex` (at most four points) nearest the origin, and the subset that carries it.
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

struct Core {
    std::vector<V3> points;
    double radius{0.0};
};

// The signed distance between two cores' shapes, translated by `offset` (the first one): negative only when the radii make it so.
double separation(const Core& a, const V3& offset, const Core& b) {
    std::vector<V3> moved = a.points;
    for (V3& p : moved) p += offset;
    return gjkDistance(moved, b.points) - a.radius - b.radius;
}

// The first fraction in [0, 1] at which the translating shape is within `grow` of any of the target's parts, or -1.
double firstTime(const Core& caster, const V3& motion, const std::vector<Core>& parts, double grow) {
    double best = -1.0;
    for (const Core& part : parts) {
        const auto f = [&](double t) { return separation(caster, motion * t, part) - grow; };
        if (f(0.0) <= 0.0) return 0.0;
        double lo = 0.0, hi = 1.0;
        for (int i = 0; i < 48; ++i) {
            const double m1 = lo + (hi - lo) / 3.0;
            const double m2 = hi - (hi - lo) / 3.0;
            if (f(m1) < f(m2)) hi = m2; else lo = m1;
        }
        const double bottom = 0.5 * (lo + hi);
        if (f(bottom) > 0.0) continue;
        lo = 0.0;
        hi = bottom;
        for (int i = 0; i < 48; ++i) {
            const double mid = 0.5 * (lo + hi);
            if (f(mid) <= 0.0) hi = mid; else lo = mid;
        }
        if (best < 0.0 || hi < best) best = hi;
    }
    return best;
}

double distanceToParts(const V3& point, const std::vector<Core>& parts) {
    double best = std::numeric_limits<double>::infinity();
    Core p;
    p.points.push_back(point);
    for (const Core& part : parts) best = std::min(best, separation(p, V3(0.0), part));
    return best;
}

// The polygon moved inward by `amount` along every edge's normal (counter-clockwise rings).
std::vector<glm::dvec2> shrunkRing(const std::vector<glm::dvec2>& ring, double amount) {
    const size_t n = ring.size();
    std::vector<glm::dvec2> out;
    for (size_t i = 0; i < n; ++i) {
        const glm::dvec2 p0 = ring[(i + n - 1) % n], p1 = ring[i], p2 = ring[(i + 1) % n];
        const glm::dvec2 e0 = glm::normalize(p1 - p0), e1 = glm::normalize(p2 - p1);
        const glm::dvec2 n0(-e0.y, e0.x), n1(-e1.y, e1.x);
        const double det = n0.x * n1.y - n0.y * n1.x;
        out.push_back(p1 + glm::dvec2((amount * n1.y - amount * n0.y) / det, (n0.x * amount - n1.x * amount) / det));
    }
    return out;
}

} // namespace oracle

// ---- The things the corpus casts at ---------------------------------------------------------------

enum class TargetKind { Box, RotatedBox, Capsule, Sphere, Prism, Chamfered, TwoPiece, CubeHull };
constexpr int kTargetKinds = 8;
const char* const kTargetNames[kTargetKinds] = {"box", "rotated box", "capsule", "sphere", "prism", "chamfered prism", "two-piece hull", "cube hull"};
const char* const kCasterNames[3] = {"sphere", "capsule", "box"};

struct Hulls {
    std::string prism, chamfered, ell, cube;
};

const Hulls& corpusHulls() {
    static const Hulls hulls = {writePrism("corpus_prism", kTriangle, 2.0f), writePrism("corpus_chamfered", kChamfered, 2.0f),
                                writePrism("corpus_ell", kL, 2.0f), writePrism("corpus_cube", kSquare, 2.0f)};
    return hulls;
}

struct TargetSpec {
    TargetKind kind{TargetKind::Box};
    glm::vec3 position{0.0f}, rotation{0.0f}, scale{1.0f};
    glm::vec3 size{1.0f};
    float radius{0.5f}, height{2.0f};
    glm::vec3 centre{0.0f};   // where to aim: the middle of the thing in the world
};

TargetSpec randomTarget(Lcg& rng, TargetKind kind) {
    TargetSpec s;
    s.kind = kind;
    s.position = rng.vec3(-1.0, 1.0, -0.5, 0.5, -1.0, 1.0);
    const glm::vec3 turned = rng.vec3(-3.1, 3.1, -3.1, 3.1, -3.1, 3.1);
    const float uniform = static_cast<float>(rng.range(0.8, 1.3));
    const glm::vec3 uneven = rng.vec3(0.8, 1.6, 0.8, 1.6, 0.8, 1.6);
    switch (kind) {
    case TargetKind::Box:
        s.size = rng.vec3(0.6, 2.0, 0.6, 2.0, 0.6, 2.0);
        s.centre = s.position;
        break;
    case TargetKind::RotatedBox:
        s.size = rng.vec3(0.6, 2.0, 0.6, 2.0, 0.6, 2.0);
        s.rotation = turned;
        s.scale = uneven;
        s.centre = s.position;
        break;
    case TargetKind::Capsule:
        s.radius = static_cast<float>(rng.range(0.25, 0.7));
        s.height = static_cast<float>(rng.range(1.0, 2.6));
        s.rotation = turned;
        s.scale = glm::vec3(uniform);
        s.centre = s.position;
        break;
    case TargetKind::Sphere:
        s.radius = static_cast<float>(rng.range(0.3, 1.0));
        s.scale = glm::vec3(uniform);
        s.centre = s.position;
        break;
    default:
        s.rotation = turned;
        s.scale = uneven;
        s.centre = s.position;
        break;
    }
    return s;
}

entt::entity buildTarget(entt::registry& registry, const TargetSpec& s) {
    const Hulls& hulls = corpusHulls();
    switch (s.kind) {
    case TargetKind::Box:
    case TargetKind::RotatedBox: return makeBox(registry, s.position, s.size, s.rotation, s.scale);
    case TargetKind::Capsule: {
        const entt::entity e = makeCapsule(registry, s.position, s.radius, s.height, s.rotation);
        registry.get<TransformComponent>(e).scale = s.scale;
        return e;
    }
    case TargetKind::Sphere: {
        const entt::entity e = makeSphere(registry, s.position, s.radius);
        registry.get<TransformComponent>(e).scale = s.scale;
        return e;
    }
    case TargetKind::Prism: return makeHull(registry, hulls.prism, s.position, s.rotation, s.scale);
    case TargetKind::Chamfered: return makeHull(registry, hulls.chamfered, s.position, s.rotation, s.scale);
    case TargetKind::TwoPiece: return makeHull(registry, hulls.ell, s.position, s.rotation, s.scale);
    case TargetKind::CubeHull: return makeHull(registry, hulls.cube, s.position, s.rotation, s.scale);
    }
    return entt::null;
}

// The parts of the target as cores, shrunk by `shrink` (0 for the shape itself).
std::vector<oracle::Core> coresOf(const TargetSpec& s, double shrink) {
    using namespace oracle;
    std::vector<Core> parts;
    const M3 rotation = rotationOf(s.rotation);
    const V3 position(s.position);
    const V3 scale(s.scale);
    const auto prism = [&](const std::vector<glm::dvec2>& ring, double depth) {
        const double maxScale = std::max({scale.x, scale.y, scale.z});
        const double local = shrink / maxScale;
        const std::vector<glm::dvec2> inner = shrink > 0.0 ? shrunkRing(ring, local) : ring;
        const double half = depth * 0.5 - (shrink > 0.0 ? local : 0.0);
        Core core;
        for (const double z : {half, -half}) {
            for (const glm::dvec2& p : inner) core.points.push_back(position + rotation * (scale * V3(p.x, p.y, z)));
        }
        parts.push_back(core);
    };
    const auto ringOf = [](const std::vector<glm::vec2>& ring) {
        std::vector<glm::dvec2> out;
        for (const glm::vec2& p : ring) out.push_back(glm::dvec2(p));
        return out;
    };
    switch (s.kind) {
    case TargetKind::Box:
    case TargetKind::RotatedBox: {
        Core core;
        const V3 half = V3(s.size) * 0.5 * scale - V3(shrink);
        for (int i = 0; i < 8; ++i) {
            const V3 corner((i & 1) ? half.x : -half.x, (i & 2) ? half.y : -half.y, (i & 4) ? half.z : -half.z);
            core.points.push_back(position + rotation * corner);
        }
        parts.push_back(core);
        break;
    }
    case TargetKind::Capsule: {
        // Placed as the solver does: radius = largest lateral scale * radius, a segment of (height / 2 - radius) either side of the centre.
        Core core;
        const double radius = static_cast<double>(s.radius) * scale.x;
        const double halfSegment = std::max(std::max(static_cast<double>(s.height) * 0.5 * scale.y, radius) - radius, 0.0);
        const V3 axis = rotation[1];
        core.points.push_back(position - axis * halfSegment);
        core.points.push_back(position + axis * halfSegment);
        core.radius = radius - shrink;
        parts.push_back(core);
        break;
    }
    case TargetKind::Sphere: {
        Core core;
        core.points.push_back(position);
        core.radius = static_cast<double>(s.radius) * std::max({scale.x, scale.y, scale.z}) - shrink;
        parts.push_back(core);
        break;
    }
    case TargetKind::Prism: prism(ringOf(kTriangle), 2.0); break;
    case TargetKind::Chamfered: prism(ringOf(kChamfered), 2.0); break;
    case TargetKind::CubeHull: prism(ringOf(kSquare), 2.0); break;
    case TargetKind::TwoPiece:
        // The L as two rectangles: its decomposition is exact (the notch is the cut), and any two convex pieces that tile it do as well.
        prism({{0.0, 0.0}, {2.0, 0.0}, {2.0, 1.0}, {0.0, 1.0}}, 2.0);
        prism({{0.0, 1.0}, {1.0, 1.0}, {1.0, 2.0}, {0.0, 2.0}}, 2.0);
        break;
    }
    return parts;
}

oracle::Core coreOfCaster(const PhysicsShape& shape, double shrink) {
    using namespace oracle;
    Core core;
    const V3 centre(shape.centre);
    M3 axes;
    for (int i = 0; i < 3; ++i) axes[i] = glm::normalize(V3(shape.orientation[i]));
    switch (shape.kind) {
    case PhysicsShape::Kind::Sphere:
        core.points.push_back(centre);
        core.radius = static_cast<double>(shape.radius) - shrink;
        break;
    case PhysicsShape::Kind::Capsule: {
        const double halfSegment = std::max(std::max(static_cast<double>(shape.height) * 0.5, static_cast<double>(shape.radius)) - shape.radius, 0.0);
        core.points.push_back(centre - axes[1] * halfSegment);
        core.points.push_back(centre + axes[1] * halfSegment);
        core.radius = static_cast<double>(shape.radius) - shrink;
        break;
    }
    case PhysicsShape::Kind::Box: {
        const V3 half = V3(shape.halfExtent) - V3(shrink);
        for (int i = 0; i < 8; ++i) {
            core.points.push_back(centre + axes[0] * ((i & 1) ? half.x : -half.x) + axes[1] * ((i & 2) ? half.y : -half.y) +
                                  axes[2] * ((i & 4) ? half.z : -half.z));
        }
        break;
    }
    }
    return core;
}

PhysicsShape randomCaster(Lcg& rng, int kind) {
    const glm::vec3 centre(0.0f);
    // An exact rotation built the way the engine builds one (Rx * Ry * Rz of the Euler angles), rounded to float: the columns are unit and
    // orthonormal to float precision, which is what a PhysicsShape's orientation is.
    const glm::vec3 euler = rng.vec3(-3.1, 3.1, -3.1, 3.1, -3.1, 3.1);
    const oracle::M3 turned = oracle::rotationOf(euler);
    glm::mat3 matrix;
    for (int i = 0; i < 3; ++i) matrix[i] = glm::vec3(turned[i]);
    switch (kind) {
    case 0: return PhysicsShape::MakeSphere(centre, static_cast<float>(rng.range(0.2, 0.6)));
    case 1: {
        const float radius = static_cast<float>(rng.range(0.2, 0.5));
        const float height = static_cast<float>(rng.range(0.8, 2.2));
        return PhysicsShape::MakeCapsule(centre, matrix, radius, height);
    }
    default: {
        const glm::vec3 half = rng.vec3(0.2, 0.6, 0.2, 0.6, 0.2, 0.6);
        return PhysicsShape::MakeBox(centre, matrix, half);
    }
    }
}

// Which pairs go through a narrowphase function that is not exact: the capsule's nearest points are found by eight alternating projections
// (CollisionSAT.cpp, CollisionHull.cpp), which have not always converged. A capsule cast against a box or a hull, and a box cast against a
// capsule, can be missed by the solver itself (about one overlapping pair in a thousand: OverlapShape's header says so), and a cast through
// such a pair inherits it. A sphere is a segment of no length, whose projection is exact, and a capsule against a capsule or a sphere is exact.
bool holeProne(int casterKind, TargetKind target) {
    if (casterKind == 1) return target != TargetKind::Capsule && target != TargetKind::Sphere;
    if (casterKind == 2) return target == TargetKind::Capsule;
    return false;
}

// The first sample of `samples` along the motion at which the shape overlaps something, by the solver's own narrowphase: -1 for none.
int firstOverlappingSample(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion, int samples) {
    std::vector<entt::entity> found;
    for (int i = 0; i <= samples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(samples);
        found.clear();
        PhysicsSystem::OverlapShape(registry, movedTo(shape, shape.centre + motion * t), found, everything());
        if (!found.empty()) return i;
    }
    return -1;
}

// ================================================================================================
// 3. The corpus
// ================================================================================================

struct CorpusStats {
    int poses{0}, hits{0}, misses{0}, mustHit{0}, mustHitPoses{0}, mayHit{0}, bruteChecked{0}, bruteOverlapped{0};
    int inheritedHoles{0};          // the oracle says they overlap, the cast missed, and the solver's own narrowphase sees nothing at any sample either
    int solverLate{0};              // the cast hit before the solver's own narrowphase sees an overlap, in a pair whose narrowphase is the inexact kind
    int notConverged{0};
    int maxIterations{0};
    int maxPureIterations{0}, maxBisections{0};
    int bandChecked{0}, tightChecked{0}, tightHoles{0}, pointChecked{0};
    float maxPointOffTarget{0.0f};
    float maxInside{0.0f}, maxApart{0.0f};
    uint64_t hash{0};
    int holesByCell[3][kTargetKinds] = {};
    int posesByCell[3][kTargetKinds] = {};
};

// What the corpus checks of every pose, in one place: the cast against both references, the pose band, the contact point.
void checkPose(CorpusStats& stats, Fnv& fnv, int casterKind, TargetKind targetKind, const TargetSpec& spec, const PhysicsShape& shape,
               const glm::vec3& motion, bool brute, const char* label) {
    using namespace oracle;
    entt::registry registry;
    const entt::entity target = buildTarget(registry, spec);
    const float length = glm::length(motion);
    const double tolerance = static_cast<double>(ShapeSweep::Tolerance(16.0f));
    const double kOut = 4.0 * tolerance + kSlack;
    const double kIn = 1.0e-9;
    const bool prone = holeProne(casterKind, targetKind);

    const Core caster = coreOfCaster(shape, 0.0);
    const Core innerCaster = coreOfCaster(shape, kShrink);
    const std::vector<Core> parts = coresOf(spec, 0.0);
    const std::vector<Core> innerParts = coresOf(spec, kShrink);
    const V3 m(motion);
    const double tOut = firstTime(caster, m, parts, kOut);
    const double tIn = firstTime(innerCaster, m, innerParts, kIn);

    const ShapeCastHit hit = cast(registry, shape, motion);
    ++stats.poses;
    ++stats.posesByCell[casterKind][static_cast<int>(targetKind)];
    fnv.u(hit.hit ? 1u : 0u);
    if (hit.hit) { fnv.f(hit.fraction); fnv.v(hit.point); fnv.v(hit.normal); fnv.u(hit.iterations); }
    stats.maxIterations = std::max<int>(stats.maxIterations, hit.iterations);
    if (hit.hit && !hit.converged) ++stats.notConverged;

    const double epsT = 2.0e-5 / static_cast<double>(length);
    const std::string where(label);
    if (tIn >= 0.0) ++stats.mustHitPoses;
    if (hit.hit) {
        ++stats.hits;
        CHECK_MSG(hit.entity == target, where);
        CHECK_MSG(!hit.startsOverlapping, where);
        if (tOut < 0.0) {
            CHECK_MSG(false, where + ": a hit where the shapes never come within the sandwich's outer margin of touching");
        } else {
            CHECK_MSG(static_cast<double>(hit.fraction) >= tOut - epsT, where + ": the cast hit EARLIER than the shapes come within a few tolerances of touching");
        }
        if (tIn >= 0.0) CHECK_MSG(static_cast<double>(hit.fraction) <= tIn + epsT, where + ": the cast hit LATER than the shapes are inside each other");
    } else {
        ++stats.misses;
        if (tIn >= 0.0) {
            ++stats.mustHit;
            // A miss where the shapes truly overlap is the tunnelling failure, unless the solver's own narrowphase cannot see the overlap at ANY
            // sample either, in a pair whose narrowphase is documented not to be exact: then it is the solver's hole, inherited, and counted.
            if (firstOverlappingSample(registry, shape, motion, 2048) == -1) {
                CHECK_MSG(prone, where + ": the cast missed a pose that overlaps, and the solver sees nothing either, in a pair whose narrowphase is exact");
                ++stats.inheritedHoles;
                ++stats.holesByCell[casterKind][static_cast<int>(targetKind)];
            } else {
                CHECK_MSG(false, where + ": the cast MISSED a pose the solver's narrowphase and the oracle both overlap (tunnelling)");
            }
        } else {
            ++stats.mayHit;
        }
    }

    // The solver's narrowphase, sampled: no pose where it overlaps and the cast misses; the cast never later than its first overlapping
    // sample; and no earlier than that sample less a step and the approach-scaled few tolerances (a motion that meets the surface at a
    // shallow angle closes a gap of a tolerance over a long way).
    if (brute) {
        ++stats.bruteChecked;
        const int first = firstOverlappingSample(registry, shape, motion, 2048);
        if (first >= 0) {
            ++stats.bruteOverlapped;
            CHECK_MSG(hit.hit, where + ": the solver's narrowphase overlaps along the motion and the cast missed");
            if (hit.hit) {
                const double firstT = static_cast<double>(first) / 2048.0;
                const double approach = std::max(static_cast<double>(glm::dot(glm::normalize(motion), -hit.normal)), 1.0e-2);
                CHECK_MSG(static_cast<double>(hit.fraction) <= firstT + epsT, where + ": the cast is later than the first overlapping sample");
                const bool early = static_cast<double>(hit.fraction) < firstT - 1.0 / 2048.0 - kOut / (approach * static_cast<double>(length)) - epsT;
                // Where the solver's narrowphase is the inexact kind it can see an overlap LATE (its two-end manifold for a capsule lying along a face
                // is too large a gap), and the exact cast is then earlier than its first overlapping sample: counted, and allowed only there.
                if (early) {
                    CHECK_MSG(prone, where + ": the cast is earlier than the first overlapping sample less a step and a few tolerances");
                    ++stats.solverLate;
                }
            }
        }
    }

    if (!hit.hit) return;

    // The hit pose is inside the target by at most the tolerance (the solver's own overlap says how deep), and a head-on hit is tight: a few
    // tolerances further along the motion and the solver's narrowphase overlaps.
    {
        const PhysicsShape at = movedTo(shape, shape.centre + motion * hit.fraction);
        std::vector<PhysicsSystem::OverlapHit> overlaps;
        PhysicsSystem::OverlapShapeHits(registry, at, overlaps, everything());
        float depth = 0.0f;
        for (const PhysicsSystem::OverlapHit& overlap : overlaps) depth = std::max(depth, overlap.depth);
        ++stats.bandChecked;
        stats.maxInside = std::max(stats.maxInside, depth);
        CHECK_MSG(depth <= static_cast<float>(tolerance) + 2.0e-4f, where + ": the hit pose is inside the target by more than the tolerance");

        const float approach = glm::dot(glm::normalize(motion), -hit.normal);
        const float beyond = hit.fraction + 8.0f * static_cast<float>(tolerance) / length;
        if (approach >= 0.5f && beyond <= 1.0f) {
            ++stats.tightChecked;
            std::vector<entt::entity> found;
            PhysicsSystem::OverlapShape(registry, movedTo(shape, shape.centre + motion * beyond), found, everything());
            if (found.empty()) {
                CHECK_MSG(prone, where + ": a head-on hit that is not tight (the solver finds nothing 8 tolerances further on)");
                ++stats.tightHoles;
            }
        }
    }

    // The contact point is ON the target: near its surface, found independently.
    {
        ++stats.pointChecked;
        const double off = std::fabs(distanceToParts(V3(hit.point), parts));
        stats.maxPointOffTarget = std::max(stats.maxPointOffTarget, static_cast<float>(off));
        CHECK_MSG(off <= 8.0 * tolerance + kSlack, where + ": the contact point is not on the target's surface");
    }
    CHECK_MSG(std::fabs(glm::length(hit.normal) - 1.0f) < 1.0e-4f, where + ": the normal is not a unit vector");
    CHECK_MSG(glm::dot(glm::normalize(motion), hit.normal) < 0.0f, where + ": the normal does not face the motion");
}

// The poses: for each cast shape and each target, a seeded run of aimed casts, and four special modes that make the cases the card names
// (a start that is near, a graze of an edge or a corner, a slide along a face, a touch at the very end of the motion).
void runCorpus(CorpusStats& stats, int posesPerCell, int bruteEvery) {
    Fnv fnv;
    uint64_t seed = 1000;
    for (int casterKind = 0; casterKind < 3; ++casterKind) {
        for (int targetIndex = 0; targetIndex < kTargetKinds; ++targetIndex) {
            const TargetKind targetKind = static_cast<TargetKind>(targetIndex);
            Lcg rng(++seed * 7919 + static_cast<uint64_t>(casterKind) * 131 + static_cast<uint64_t>(targetIndex));
            int made = 0;
            int attempts = 0;
            while (made < posesPerCell && attempts < posesPerCell * 40) {
                ++attempts;
                const TargetSpec spec = randomTarget(rng, targetKind);
                PhysicsShape shape = randomCaster(rng, casterKind);
                // From a random direction at 2 to 4.5 away, aimed at a point inside the target's reach, over 0.6 to 1.8 of the way.
                const glm::vec3 direction = glm::normalize(rng.vec3(-1.0, 1.0, -1.0, 1.0, -1.0, 1.0) + glm::vec3(0.0f, 0.001f, 0.0f));
                const double distance = rng.range(2.0, 4.5);
                shape.centre = spec.centre + direction * static_cast<float>(distance);
                const glm::vec3 aim = spec.centre + rng.vec3(-1.0, 1.0, -1.0, 1.0, -1.0, 1.0) * 1.7f;
                const float along = static_cast<float>(rng.range(0.35, 1.6));
                glm::vec3 motion = (aim - shape.centre) * along;
                const int mode = made % 6;   // 0..2 aimed, 3 near+graze, 4 slide, 5 at the end

                // Start clear of the target by 0.03 at least: the band of an initial overlap is another case's.
                const oracle::Core caster0 = coreOfCaster(shape, 0.0);
                const std::vector<oracle::Core> parts0 = coresOf(spec, 0.0);
                const auto clearance = [&](const PhysicsShape& at) {
                    const oracle::Core c = coreOfCaster(at, 0.0);
                    double best = std::numeric_limits<double>::infinity();
                    for (const oracle::Core& part : parts0) best = std::min(best, oracle::separation(c, oracle::V3(0.0), part));
                    return best;
                };
                if (clearance(shape) < 0.03) continue;

                if (mode >= 3) {
                    // Bring the start near: back from the first contact by 0.02 to 0.08, then turn the motion.
                    const double first = oracle::firstTime(caster0, oracle::V3(motion), parts0, 0.0);
                    if (first <= 0.0) continue;
                    const float back = static_cast<float>(rng.range(0.02, 0.08));
                    const float travel = static_cast<float>(first) * glm::length(motion);
                    if (travel < back + 0.05f) continue;
                    const glm::vec3 unit = glm::normalize(motion);
                    shape.centre = shape.centre + unit * (travel - back);
                    if (clearance(shape) < 0.01) continue;
                    if (mode == 3) {
                        // A graze: aim past a point of the target by a hair, along a fresh short motion toward it and slightly beside it.
                        const glm::vec3 side = glm::normalize(glm::cross(unit, rng.vec3(-1.0, 1.0, -1.0, 1.0, -1.0, 1.0) + glm::vec3(0.01f)));
                        const float lean = static_cast<float>(rng.range(-0.15, 0.15));   // two draws, in this order: an expression with both leaves it open
                        const float scale = static_cast<float>(rng.range(0.4, 1.0));
                        motion = (unit * 0.5f + side * lean) * scale;
                    } else if (mode == 4) {
                        // A slide: perpendicular to the way in, tilted a little toward or away from the surface.
                        const glm::vec3 side = glm::normalize(glm::cross(unit, rng.vec3(-1.0, 1.0, -1.0, 1.0, -1.0, 1.0) + glm::vec3(0.01f)));
                        const float tilt = static_cast<float>(rng.range(-0.05, 0.05));
                        const float scale = static_cast<float>(rng.range(1.0, 3.0));
                        motion = (side + unit * tilt) * scale;
                    } else {
                        // The very end: the motion stops at the first contact, within a few tolerances either way.
                        const double nearTouch = oracle::firstTime(coreOfCaster(shape, 0.0), oracle::V3(unit), parts0, 0.0);
                        if (nearTouch <= 0.0) continue;
                        const float stop = static_cast<float>(nearTouch) + static_cast<float>(rng.range(-3.0, 3.0)) * 1.0e-4f;
                        motion = unit * stop;
                    }
                    if (glm::length(motion) < 1.0e-3f) continue;
                }
                ++made;
                char label[160];
                std::snprintf(label, sizeof label, "%s cast at %s, pose %d (mode %d)", kCasterNames[casterKind], kTargetNames[targetIndex], made, mode);
                checkPose(stats, fnv, casterKind, targetKind, spec, shape, motion, bruteEvery > 0 && (made % bruteEvery) == 0, label);
            }
        }
    }
    stats.hash = fnv.value;
}

void testCastAgreesWithOraclesOnACorpus() {
    CorpusStats stats;
    runCorpus(stats, 36, 4);
    std::printf("  shape cast corpus: %d poses (%d hit, %d missed); %d the oracle says must hit, of which %d were missed (all %d of them in a pair whose solver narrowphase cannot see the overlap at any of 2048 samples); %d missed poses graze either way; %d hits earlier than the solver's own overlap sees them (inexact pairs only)\n",
                stats.poses, stats.hits, stats.misses, stats.mustHitPoses, stats.mustHit, stats.inheritedHoles, stats.mayHit, stats.solverLate);
    std::printf("  brute force: %d poses sub-stepped at 2048 samples through OverlapShape, %d of them overlapped; %d hits flagged converged = false\n",
                stats.bruteChecked, stats.bruteOverlapped, stats.notConverged);
    std::printf("  worst iterations %d; hit pose deepest inside the target by %.6f m (%d checked; %d head-on hits tight, %d of them where the solver's narrowphase has its documented hole); contact point at most %.6f m off the target's surface (%d checked)\n",
                stats.maxIterations, stats.maxInside, stats.bandChecked, stats.tightChecked, stats.tightHoles, stats.maxPointOffTarget, stats.pointChecked);
    std::printf("  inherited holes by cell (cast shape x target):");
    for (int c = 0; c < 3; ++c) {
        for (int t = 0; t < kTargetKinds; ++t) {
            if (stats.holesByCell[c][t] > 0) std::printf(" [%s at %s: %d of %d]", kCasterNames[c], kTargetNames[t], stats.holesByCell[c][t], stats.posesByCell[c][t]);
        }
    }
    std::printf(" (none listed means none)\n");
    std::printf("  shape cast corpus hash: %016llx\n", static_cast<unsigned long long>(stats.hash));

    CHECK_MSG(stats.poses >= 800, "the corpus is the size it claims");
    CHECK_MSG(stats.hits >= 200 && stats.misses >= 150, "and it hits and misses both");
    CHECK_MSG(stats.mustHitPoses >= 300, "and has plenty of poses where the oracle's shrunk shapes truly overlap, which the cast must hit");
    CHECK_MSG(stats.bruteOverlapped >= 80, "and the solver's narrowphase overlapped along a good many of the sub-stepped ones");
    CHECK_EQ(stats.notConverged, 0);
    CHECK_MSG(stats.maxIterations <= ShapeSweep::kMaxIterations, "no sweep ran past its cap");
    CHECK_MSG(stats.maxIterations <= 12, "and the worst of them took about twice the six it measures: conservative advancement converges in a handful of steps");
}

// ================================================================================================
// 4. The separation a manifold reports, and terrain against an independent oracle
// ================================================================================================

// CollisionSAT::Manifold::axisOverlap: the winning SAT axis' overlap as MEASURED, negative for a gap. Hand numbers first (two unit boxes
// 3 apart on x are 2 apart; overlapping by 0.2 along x it is +0.2), for the box pair and the hull pair alike; then a random sweep that holds
// the claim the sweep leans on, that the gap is a LOWER BOUND on the true distance (so an advance by it cannot tunnel) and within a factor of
// three of it, and shows why points[0].penetration is not that number for an overlapping pair: the clipped contact points can be shallower than the axis' overlap.
void testAxisOverlapIsAValidSeparationWherePointDepthIsNot() {
    const auto boxOf = [](const glm::vec3& centre, const glm::vec3& half, const glm::mat3& axes) {
        CollisionSAT::Obb obb;
        obb.centre = centre;
        obb.halfExtent = half;
        obb.axes = axes;
        return obb;
    };
    const glm::mat3 identity(1.0f);
    {
        const CollisionSAT::Manifold apart = CollisionSAT::CollideObbObb(boxOf(glm::vec3(0.0f), glm::vec3(0.5f), identity), boxOf(glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.5f), identity), 5.0f);
        CHECK(apart.colliding && apart.speculative);
        CHECK_CLOSE(apart.axisOverlap, -2.0f, 1.0e-6f);
        CHECK_CLOSE(apart.points[0].penetration, -2.0f, 1.0e-6f);
        const CollisionSAT::Manifold overlapping = CollisionSAT::CollideObbObb(boxOf(glm::vec3(0.0f), glm::vec3(0.5f), identity), boxOf(glm::vec3(0.8f, 0.0f, 0.0f), glm::vec3(0.5f), identity), 0.0f);
        CHECK(overlapping.colliding && !overlapping.speculative);
        CHECK_CLOSE(overlapping.axisOverlap, 0.2f, 1.0e-6f);
        const CollisionSAT::Manifold distant = CollisionSAT::CollideObbObb(boxOf(glm::vec3(0.0f), glm::vec3(0.5f), identity), boxOf(glm::vec3(9.0f, 0.0f, 0.0f), glm::vec3(0.5f), identity), 5.0f);
        CHECK_MSG(!distant.colliding, "further apart than the margin is an empty manifold");
        CHECK_CLOSE(distant.axisOverlap, 0.0f, 0.0f);
        // The same through the hull pair (the box as a hull).
        const CollisionHull::Instance a = CollisionHull::InstanceFromObb(boxOf(glm::vec3(0.0f), glm::vec3(0.5f), identity));
        const CollisionHull::Instance b = CollisionHull::InstanceFromObb(boxOf(glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.5f), identity));
        const CollisionSAT::Manifold hullApart = CollisionHull::CollideHullHull(a, b, 5.0f);
        CHECK(hullApart.colliding && hullApart.speculative);
        CHECK_CLOSE(hullApart.axisOverlap, -2.0f, 1.0e-5f);
        const CollisionHull::Instance c = CollisionHull::InstanceFromObb(boxOf(glm::vec3(0.8f, 0.0f, 0.0f), glm::vec3(0.5f), identity));
        CHECK_CLOSE(CollisionHull::CollideHullHull(a, c, 0.0f).axisOverlap, 0.2f, 1.0e-5f);
    }

    Lcg rng(4242);
    int apart = 0, shallowerClipped = 0, overlapping = 0;
    double worstRatio = 1.0;
    for (int i = 0; i < 3000; ++i) {
        const glm::vec3 euler = rng.vec3(-3.1, 3.1, -3.1, 3.1, -3.1, 3.1);
        const oracle::M3 turned = oracle::rotationOf(euler);
        glm::mat3 axes;
        for (int k = 0; k < 3; ++k) axes[k] = glm::vec3(turned[k]);
        const glm::vec3 half = rng.vec3(0.3, 0.9, 0.3, 0.9, 0.3, 0.9);
        const glm::vec3 offset = rng.vec3(-2.6, 2.6, -2.6, 2.6, -2.6, 2.6);
        const CollisionSAT::Obb fixed = boxOf(glm::vec3(0.0f), glm::vec3(0.6f, 0.5f, 0.7f), identity);
        const CollisionSAT::Obb moving = boxOf(offset, half, axes);
        // Through the box pair AND the hull pair: the same gap on a pose that is apart.
        const CollisionSAT::Manifold viaBoxes = CollisionSAT::CollideObbObb(fixed, moving, 3.0f);
        const CollisionSAT::Manifold viaHulls = CollisionHull::CollideHullHull(CollisionHull::InstanceFromObb(fixed), CollisionHull::InstanceFromObb(moving), 3.0f);
        if (!viaBoxes.colliding || !viaHulls.colliding) continue;
        std::vector<oracle::V3> cornersA, cornersB;
        {
            const oracle::Core a = coreOfCaster(box(glm::vec3(0.0f), glm::vec3(0.6f, 0.5f, 0.7f)), 0.0);
            const oracle::Core b = coreOfCaster(box(offset, half, axes), 0.0);
            cornersA = a.points;
            cornersB = b.points;
        }
        const double distance = oracle::gjkDistance(cornersA, cornersB);
        if (distance > 0.0) {
            ++apart;
            const double gapBoxes = -static_cast<double>(viaBoxes.axisOverlap);
            const double gapHulls = -static_cast<double>(viaHulls.axisOverlap);
            CHECK_MSG(gapBoxes <= distance + 1.0e-4 && gapHulls <= distance + 1.0e-4, "the gap is a LOWER bound on the distance: an advance by it cannot reach the other shape");
            // And not a poor one: within a factor of three of it (the corner-to-corner worst case is sqrt 3, and the face bias costs 2 percent).
            if (distance > 0.05) {
                worstRatio = std::min(worstRatio, std::min(gapBoxes, gapHulls) / distance);
                CHECK_MSG(std::min(gapBoxes, gapHulls) >= distance / 3.0 - 1.0e-4, "the gap is within a factor of three of the distance");
            }
        } else {
            ++overlapping;
            // Overlapping: the axis' overlap is positive, and the deepest clipped contact point can be SHALLOWER than it (the incident vertex
            // that is deepest along the axis was clipped away): the number a separation must not be taken from.
            CHECK(viaHulls.axisOverlap >= 0.0f);
            float deepest = 0.0f;
            for (int p = 0; p < viaHulls.pointCount; ++p) deepest = std::max(deepest, viaHulls.points[p].penetration);
            if (viaHulls.pointCount > 0 && deepest < viaHulls.axisOverlap - 1.0e-3f) ++shallowerClipped;
        }
    }
    // The number is a MEASURED overlap along a real SAT axis: whichever axis won, it equals the overlap along one of the fifteen (three of each box and nine
    // edge crosses), computed here from the definition. The face bias that decides the contest (a handicap of 2 percent on an edge axis) is not in it.
    int measured = 0;
    int measuredAgainstAnAxis = 0;
    for (int i = 0; i < 400; ++i) {
        const glm::vec3 euler = rng.vec3(-3.1, 3.1, -3.1, 3.1, -3.1, 3.1);
        const oracle::M3 turned = oracle::rotationOf(euler);
        glm::mat3 axes;
        for (int k = 0; k < 3; ++k) axes[k] = glm::vec3(turned[k]);
        const glm::vec3 half = rng.vec3(0.3, 0.9, 0.3, 0.9, 0.3, 0.9);
        const glm::vec3 offset = rng.vec3(-1.4, 1.4, -1.4, 1.4, -1.4, 1.4);
        const CollisionSAT::Obb fixed = boxOf(glm::vec3(0.0f), glm::vec3(0.6f, 0.5f, 0.7f), identity);
        const CollisionSAT::Obb moving = boxOf(offset, half, axes);
        const CollisionSAT::Manifold manifold = CollisionSAT::CollideObbObb(fixed, moving, 3.0f);
        if (!manifold.colliding) continue;
        ++measured;
        std::vector<oracle::V3> candidates;
        const oracle::V3 fa[3] = {oracle::V3(1, 0, 0), oracle::V3(0, 1, 0), oracle::V3(0, 0, 1)};
        oracle::V3 ma[3];
        for (int k = 0; k < 3; ++k) ma[k] = oracle::V3(axes[k]);
        for (int k = 0; k < 3; ++k) { candidates.push_back(fa[k]); candidates.push_back(ma[k]); }
        for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b) {
            const oracle::V3 cross = glm::cross(fa[a], ma[b]);
            if (glm::dot(cross, cross) > 1.0e-10) candidates.push_back(glm::normalize(cross));
        }
        const oracle::V3 half0(0.6, 0.5, 0.7);
        bool matched = false;
        for (const oracle::V3& axis : candidates) {
            double radiusA = 0.0, radiusB = 0.0;
            for (int k = 0; k < 3; ++k) { radiusA += half0[k] * std::fabs(glm::dot(fa[k], axis)); radiusB += static_cast<double>(half[k]) * std::fabs(glm::dot(ma[k], axis)); }
            const double overlap = radiusA + radiusB - std::fabs(glm::dot(oracle::V3(offset), axis));
            if (std::fabs(overlap - static_cast<double>(manifold.axisOverlap)) < 2.0e-4) matched = true;
        }
        if (matched) ++measuredAgainstAnAxis;
    }
    CHECK_MSG(measured >= 150, "enough of the pairs are within the margin to be measured");
    CHECK_EQ(measuredAgainstAnAxis, measured);
    std::printf("  axisOverlap: %d random box pairs apart (the gap was %.3f of the distance at worst) and %d overlapping, %d of which have clipped contact points shallower than the axis' overlap by over a millimetre\n",
                apart, worstRatio, overlapping, shallowerClipped);
    CHECK(apart >= 500 && overlapping >= 200);
    CHECK_MSG(shallowerClipped > 0, "a clipped contact depth is not the axis' overlap: the reason the manifold carries it");
}

// ---- Terrain, in the solver's model, against an independent oracle ---------------------------------------

namespace terrain {

using oracle::V3;

// The closest point of triangle (a, b, c) to p, in double (Ericson's regions).
V3 closestOnTriangle(const V3& a, const V3& b, const V3& c, const V3& p) {
    const V3 ab = b - a, ac = c - a, ap = p - a;
    const double d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    const V3 bp = p - b;
    const double d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
    const V3 cp = p - c;
    const double d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const double denominator = 1.0 / (va + vb + vc);
    return a + ab * (vb * denominator) + ac * (vc * denominator);
}

struct Triangle {
    V3 a, b, c;
    V3 normal;
};

// Every triangle of the grid, from its vertices (data, not logic): the winding of the mesh, (TL, BL, TR) and (TR, BL, BR).
std::vector<Triangle> trianglesOf(const Heightfield& field) {
    std::vector<Triangle> out;
    for (uint32_t z = 0; z + 1 < field.depth(); ++z) {
        for (uint32_t x = 0; x + 1 < field.width(); ++x) {
            const V3 tl(field.VertexAt(x, z)), tr(field.VertexAt(x + 1, z)), bl(field.VertexAt(x, z + 1)), br(field.VertexAt(x + 1, z + 1));
            for (const auto& corners : {std::array<V3, 3>{tl, bl, tr}, std::array<V3, 3>{tr, bl, br}}) {
                Triangle t;
                t.a = corners[0]; t.b = corners[1]; t.c = corners[2];
                t.normal = glm::normalize(glm::cross(t.b - t.a, t.c - t.a));
                out.push_back(t);
            }
        }
    }
    return out;
}

// A moving feature: a point and a radius (a sphere's centre, a capsule's end, a box's corner at radius 0).
struct Feature {
    V3 point;
    double radius{0.0};
};

// The first fraction at which a feature comes within `grow` of a triangle FROM ITS FRONT (the solver's rule: behind a triangle is the inside of
// the solid, within a millimetre it counts either way), or -1.
double firstTimeFeatureTriangle(const Feature& f, const V3& motion, const Triangle& t, double grow) {
    oracle::Core point;
    point.points.push_back(f.point);
    point.radius = f.radius;
    oracle::Core tri;
    tri.points = {t.a, t.b, t.c};
    const double time = oracle::firstTime(point, motion, {tri}, grow);
    if (time < 0.0) return -1.0;
    const V3 at = f.point + motion * time;
    const V3 q = closestOnTriangle(t.a, t.b, t.c, at);
    const V3 delta = at - q;
    const double along = glm::dot(delta, t.normal);
    if (along <= 0.0 && glm::dot(delta, delta) > 1.0e-6) return -1.0;
    return time;
}

// A box (its core) moving against a fixed surface vertex: touching when the vertex is on the box.
double firstTimeBoxVertex(const oracle::Core& box, const V3& motion, const V3& vertex, double grow) {
    oracle::Core v;
    v.points.push_back(vertex);
    return oracle::firstTime(box, motion, {v}, grow);
}

} // namespace terrain

struct TerrainCorpusStats {
    int poses{0}, hits{0}, misses{0}, mustHit{0}, graze{0}, bruteOverlapped{0};
    int maxIterations{0}, maxBisections{0}, notConverged{0};
    uint64_t hash{0};
};

// Whether the shape is clear of the terrain by `clearance`, in the solver's own terms: every feature above the surface by that much (or off the
// grid) and no surface vertex inside a box.
bool clearOfTerrain(const Heightfield& field, const std::vector<terrain::Triangle>& triangles, const std::vector<terrain::Feature>& features,
                    const oracle::Core* boxCore, double clearance) {
    for (const terrain::Feature& f : features) {
        float surface = 0.0f;
        if (field.HeightAt(static_cast<float>(f.point.x), static_cast<float>(f.point.z), surface) && f.point.y - f.radius < static_cast<double>(surface) + clearance) {
            return false;
        }
        for (const terrain::Triangle& t : triangles) {
            const oracle::V3 q = terrain::closestOnTriangle(t.a, t.b, t.c, f.point);
            if (glm::length(f.point - q) < f.radius + clearance) return false;
        }
    }
    if (boxCore != nullptr) {
        for (uint32_t z = 0; z < field.depth(); ++z) {
            for (uint32_t x = 0; x < field.width(); ++x) {
                oracle::Core v;
                v.points.push_back(oracle::V3(field.VertexAt(x, z)));
                if (oracle::separation(*boxCore, oracle::V3(0.0), v) < clearance) return false;
            }
        }
    }
    return true;
}

void testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids() {
    TerrainCorpusStats stats;
    Fnv fnv;
    Lcg rng(9090);
    const double tolerance = static_cast<double>(ShapeSweep::Tolerance(8.0f));
    const double kOut = 4.0 * tolerance + oracle::kSlack;
    for (int casterKind = 0; casterKind < 3; ++casterKind) {
        int made = 0;
        int attempts = 0;
        while (made < 30 && attempts < 400) {
            ++attempts;
            // A grid of 8 by 8 vertices with hills of up to 1.2, thickness 4.
            std::vector<float> heights(64);
            for (float& h : heights) h = static_cast<float>(rng.range(0.0, 1.2));
            Heightfield field;
            if (!field.Build(8, 8, 4.0f, heights)) continue;
            const std::vector<terrain::Triangle> triangles = terrain::trianglesOf(field);

            PhysicsShape shape = randomCaster(rng, casterKind);
            shape.centre = rng.vec3(-2.5, 2.5, 1.0, 3.0, -2.5, 2.5);
            const bool lateral = rng.chance(0.4);
            glm::vec3 motion = lateral ? rng.vec3(-5.0, 5.0, -0.6, 0.2, -5.0, 5.0) : rng.vec3(-1.5, 1.5, -4.0, -1.0, -1.5, 1.5);
            if (glm::length(motion) < 0.5f) continue;

            std::vector<terrain::Feature> features;
            oracle::Core boxCore;
            const oracle::Core core = coreOfCaster(shape, 0.0);
            const bool isBox = shape.kind == PhysicsShape::Kind::Box;
            if (isBox) {
                boxCore = core;
                for (const oracle::V3& p : core.points) features.push_back({p, 0.0});
            } else {
                features.push_back({core.points.front(), core.radius});
                if (glm::dot(core.points.back() - core.points.front(), core.points.back() - core.points.front()) > 1.0e-6) features.push_back({core.points.back(), core.radius});
            }
            if (!clearOfTerrain(field, triangles, features, isBox ? &boxCore : nullptr, 0.03)) continue;
            ++made;

            // The oracle: the first fraction any (feature, triangle) pair and, for a box, any (vertex, box) pair comes within kOut of touching.
            const oracle::V3 m(motion);
            double tOut = -1.0, tIn = -1.0;
            const auto keep = [](double& best, double t) { if (t >= 0.0 && (best < 0.0 || t < best)) best = t; };
            // A swept bound per feature keeps the triangles that matter: the feature's path, grown by its radius and the margin.
            for (const terrain::Feature& f : features) {
                glm::dvec3 low(1e30), high(-1e30);
                for (const double s : {0.0, 1.0}) {
                    const oracle::V3 p = f.point + m * s;
                    low = glm::min(low, p - oracle::V3(f.radius + 0.01));
                    high = glm::max(high, p + oracle::V3(f.radius + 0.01));
                }
                for (const terrain::Triangle& t : triangles) {
                    const glm::dvec3 tlow = glm::min(t.a, glm::min(t.b, t.c)), thigh = glm::max(t.a, glm::max(t.b, t.c));
                    if (tlow.x > high.x || thigh.x < low.x || tlow.y > high.y || thigh.y < low.y || tlow.z > high.z || thigh.z < low.z) continue;
                    keep(tOut, terrain::firstTimeFeatureTriangle(f, m, t, kOut));
                    if (!isBox) {
                        terrain::Feature inner = f;
                        inner.radius = f.radius - oracle::kShrink;
                        keep(tIn, terrain::firstTimeFeatureTriangle(inner, m, t, 1.0e-9));
                    }
                }
            }
            if (isBox) {
                // The surface's vertices against the box: the box's whole swept extent.
                glm::dvec3 low(1e30), high(-1e30);
                for (const double s : {0.0, 1.0}) {
                    for (const oracle::V3& p : core.points) { low = glm::min(low, p + m * s - oracle::V3(0.01)); high = glm::max(high, p + m * s + oracle::V3(0.01)); }
                }
                for (uint32_t z = 0; z < field.depth(); ++z) {
                    for (uint32_t x = 0; x < field.width(); ++x) {
                        const oracle::V3 v(field.VertexAt(x, z));
                        if (v.x < low.x || v.x > high.x || v.y < low.y || v.y > high.y || v.z < low.z || v.z > high.z) continue;
                        keep(tOut, terrain::firstTimeBoxVertex(core, m, v, kOut));
                    }
                }
            }

            // The sweep, and the solver's own contact functions sampled at 2048 steps along the motion.
            const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(casterOf(shape), motion, field, static_cast<float>(tolerance));
            ++stats.poses;
            fnv.u(hit.hit ? 1u : 0u);
            if (hit.hit) { fnv.f(hit.t); fnv.v(hit.point); fnv.v(hit.normal); fnv.u(hit.iterations); fnv.u(hit.bisections); }
            stats.maxIterations = std::max<int>(stats.maxIterations, hit.iterations);
            stats.maxBisections = std::max<int>(stats.maxBisections, hit.bisections);
            if (hit.hit && !hit.converged) ++stats.notConverged;

            int first = -1;
            const ShapeSweep::Caster caster = casterOf(shape);
            for (int i = 0; i <= 2048 && first < 0; ++i) {
                const glm::vec3 offset = motion * (static_cast<float>(i) / 2048.0f);
                int count = 0;
                if (caster.box) {
                    CollisionSAT::Obb at = caster.obb;
                    at.centre += offset;
                    count = field.CollideObb(at, 0.0f).count;
                } else if (glm::dot(caster.endB - caster.endA, caster.endB - caster.endA) > 0.0f) {
                    count = field.CollideCapsule(caster.endA + offset, caster.endB + offset, caster.radius, 0.0f).count;
                } else {
                    count = field.CollideSphere(caster.endA + offset, caster.radius, 0.0f).count;
                }
                if (count > 0) first = i;
            }
            if (first >= 0) ++stats.bruteOverlapped;

            const double epsT = 2.0e-5 / static_cast<double>(glm::length(motion));
            char label[96];
            std::snprintf(label, sizeof label, "%s cast at random terrain, pose %d", kCasterNames[casterKind], made);
            const std::string where(label);
            if (hit.hit) {
                ++stats.hits;
                if (tOut < 0.0) CHECK_MSG(false, where + ": a hit where the oracle never has the shape within a few tolerances of the surface");
                else CHECK_MSG(static_cast<double>(hit.t) >= tOut - epsT, where + ": the sweep hit earlier than the oracle's outer margin");
                if (tIn >= 0.0) CHECK_MSG(static_cast<double>(hit.t) <= tIn + epsT, where + ": the sweep hit later than the oracle's shrunk shape");
                if (first >= 0) CHECK_MSG(static_cast<double>(hit.t) <= static_cast<double>(first) / 2048.0 + epsT, where + ": the sweep hit later than the solver's first contact");
                CHECK_MSG(std::fabs(glm::length(hit.normal) - 1.0f) < 1.0e-4f, where + ": the normal is not a unit vector");
            } else {
                ++stats.misses;
                if (first >= 0) CHECK_MSG(false, where + ": the solver's own terrain contact functions touch along the motion and the sweep missed (tunnelling)");
                if (tIn >= 0.0) {
                    ++stats.mustHit;
                    CHECK_MSG(false, where + ": the oracle's shrunk shape touches the terrain and the sweep missed");
                } else {
                    ++stats.graze;
                }
            }
        }
    }
    std::printf("  terrain corpus: %d poses on random grids (%d hit, %d missed, %d the solver's own contact functions touch); worst iterations %d, bisections %d, %d not converged\n",
                stats.poses, stats.hits, stats.misses, stats.bruteOverlapped, stats.maxIterations, stats.maxBisections, stats.notConverged);
    CHECK(stats.poses >= 80);
    CHECK_MSG(stats.hits >= 25 && stats.misses >= 10, "the terrain corpus hits and misses both");
    CHECK_EQ(stats.notConverged, 0);
}

} // namespace

// ================================================================================================
// 5. The pure module: its loop's safety nets, and the places the corpus does not reach
// ================================================================================================

// A plane at x = 4 the cast sphere (r 0.5) meets when its centre reaches 3.5, with an oracle that can be told to lie.
struct PlaneOracle {
    float overestimate{1.0f};   // the factor on every positive gap
    int calls{0};
    bool zeno{false};           // never closer than 1e-3
    static ShapeSweep::OraclePose ask(void* user, const glm::vec3& delta, float margin) {
        auto* self = static_cast<PlaneOracle*>(user);
        ++self->calls;
        ShapeSweep::OraclePose pose;
        const float gap = self->zeno ? 1.0e-3f : 3.5f - delta.x;
        if (gap > margin) return pose;
        pose.found = true;
        pose.normal = kPlusX;
        pose.gap = gap > 0.0f ? gap * self->overestimate : gap;
        return pose;
    }
};

void testTheAdvanceBisectsBackWhenAnOracleOverestimates() {
    const ShapeSweep::Caster caster = casterOf(sphere(glm::vec3(0.0f), 0.5f));
    const glm::vec3 motion(10.0f, 0.0f, 0.0f);
    {
        // An honest oracle: one advance lands on the contact.
        PlaneOracle honest;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &PlaneOracle::ask, &honest, 1.0e-4f);
        CHECK(hit.hit);
        CHECK_CLOSE(hit.t, 0.35f, 2.0e-5f);
        CHECK_EQ(static_cast<int>(hit.bisections), 0);
        CHECK(hit.converged);
        CHECK_MSG(nearVec(hit.normal, kMinusX), "from the target toward the shape");
    }
    for (const float lie : {1.1f, 1.5f, 3.0f}) {
        // A gap that is too big by a factor: the first advance lands inside the plane, and the bisection finds the contact it jumped over.
        PlaneOracle liar;
        liar.overestimate = lie;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &PlaneOracle::ask, &liar, 1.0e-4f);
        CHECK_MSG(hit.hit, "an overshoot is found again");
        CHECK_MSG(hit.converged, "within the steps it has");
        CHECK_CLOSE(hit.t, 0.35f, 2.0e-5f);   // the tolerance is 1e-4 of a 10 m motion: 1e-5
        CHECK_MSG(hit.bisections >= 1 && hit.bisections <= ShapeSweep::kMaxBisections, "and it says it had to");
        CHECK_MSG(hit.gap >= -1.0e-4f && hit.gap <= 1.0e-4f, "inside the band");
    }
    // An oracle that is honest once the shapes overlap is found again in ONE step back by the depth, whatever it overestimated before; one that
    // understates the depth too is found again by the halving that alternates with it, or stops conservatively.
    for (const float lie : {1.1f, 1.5f, 2.0f, 3.0f, 6.0f}) {
        PlaneOracle liar;
        liar.overestimate = lie;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &PlaneOracle::ask, &liar, 1.0e-4f);
        CHECK(hit.hit && hit.converged);
        CHECK_MSG(hit.bisections == 1, "one step back by the depth is all an honest inside needs");
    }
    {
        struct Understates {
            static ShapeSweep::OraclePose ask(void*, const glm::vec3& delta, float margin) {
                ShapeSweep::OraclePose pose;
                const float gap = 3.5f - delta.x;
                if (gap > margin) return pose;
                pose.found = true;
                pose.normal = glm::vec3(1.0f, 0.0f, 0.0f);
                pose.gap = gap > 0.0f ? gap * 2.0f : gap * 0.5f;   // twice too big outside, half too small inside
                return pose;
            }
        };
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &Understates::ask, nullptr, 1.0e-4f);
        CHECK_MSG(hit.hit && hit.converged, "wrong on both sides: the alternating halving closes it");
        CHECK_CLOSE(hit.t, 0.35f, 2.0e-5f);
        CHECK_MSG(hit.bisections > 1, "and it took more than the one step");
    }
    {
        // An oracle that never closes: the iteration cap stops it at the last pose known to be apart, saying so.
        PlaneOracle zeno;
        zeno.zeno = true;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &PlaneOracle::ask, &zeno, 1.0e-4f);
        CHECK(hit.hit);
        CHECK_MSG(!hit.converged, "the cap was reached");
        CHECK_EQ(static_cast<int>(hit.iterations), ShapeSweep::kMaxIterations);
        CHECK_MSG(hit.t < 0.01f, "a conservative stop, nowhere near anything");
    }
    {
        // The halvings can run out too: an oracle whose gap is a step function never lands in the band, so the bracket closes without one.
        struct Step {
            static ShapeSweep::OraclePose ask(void*, const glm::vec3& delta, float) {
                ShapeSweep::OraclePose pose;
                pose.found = true;
                pose.normal = glm::vec3(1.0f, 0.0f, 0.0f);
                pose.gap = delta.x < 3.5f ? 0.5f : -0.5f;   // never within 1e-4 of zero
                return pose;
            }
        };
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &Step::ask, nullptr, 1.0e-4f);
        CHECK(hit.hit);
        CHECK(!hit.converged);
        CHECK_EQ(static_cast<int>(hit.bisections), ShapeSweep::kMaxBisections);
        CHECK_MSG(hit.t <= 0.35f + 1.0e-6f, "stopped on the apart side of the step");
        CHECK_MSG(hit.t > 0.34f, "and as close to it as ten steps get");
    }
    // The grazing rule: a normal at right angles to the motion is a slide, never a hit, whatever the gap.
    {
        struct Side {
            static ShapeSweep::OraclePose ask(void*, const glm::vec3&, float) {
                ShapeSweep::OraclePose pose;
                pose.found = true;
                pose.normal = glm::vec3(0.0f, 1.0f, 0.0f);
                pose.gap = 0.0f;
                return pose;
            }
        };
        CHECK(!ShapeSweep::SweepOracle(caster, motion, &Side::ask, nullptr, 1.0e-4f).hit);
        struct Almost {
            static ShapeSweep::OraclePose ask(void*, const glm::vec3&, float) {
                ShapeSweep::OraclePose pose;
                pose.found = true;
                pose.normal = glm::normalize(glm::vec3(2.0e-4f, 1.0f, 0.0f));
                pose.gap = 0.0f;
                return pose;
            }
        };
        CHECK_MSG(ShapeSweep::SweepOracle(caster, motion, &Almost::ask, nullptr, 1.0e-4f).hit, "a real (if shallow) approach, over kGrazingCos, is a hit");
    }
}

// The gap a sweep reports is the distance at the pose it reports, to float precision, for a capsule against a box and a hull piece: the segment-to-solid distance
// is a search along the segment (golden section, then the ends, then a projection back), and its accuracy is what the advance and the hit pose stand on, so it
// is held to a double-precision GJK distance at the pose the result names, at a coarse tolerance (3 cm) so that the pose is not one the advance
// landed on exactly and so every poses's gap is a real distance. Capsules of every orientation above a box turned about z, an edge across the segment more
// often than not.
void testTheGapOfACapsuleIsTheDistanceAtThePoseItReports() {
    using namespace oracle;
    CollisionSAT::Obb target;
    target.centre = glm::vec3(0.0f);
    target.halfExtent = glm::vec3(1.0f, 0.6f, 0.8f);
    target.axes = aboutZ(0.35f);
    const CollisionHull::Instance piece = CollisionHull::InstanceFromObb(target);
    CHECK(piece.hull != nullptr);
    Core boxCore;
    for (int i = 0; i < 8; ++i) {
        const V3 corner((i & 1) ? target.halfExtent.x : -target.halfExtent.x, (i & 2) ? target.halfExtent.y : -target.halfExtent.y,
                        (i & 4) ? target.halfExtent.z : -target.halfExtent.z);
        boxCore.points.push_back(V3(target.centre) + M3(target.axes) * corner);
    }
    const float tolerance = 0.03f;
    const float radius = 0.15f;
    Lcg rng(0x6a9e11u);
    int compared = 0;
    double worst = 0.0;
    for (int i = 0; i < 120; ++i) {
        glm::vec3 axis = rng.vec3(-1.0, 1.0, -1.0, 1.0, -1.0, 1.0);
        if (glm::length(axis) < 0.2f) continue;
        axis = glm::normalize(axis);
        const glm::vec3 centre = rng.vec3(-1.6, 1.6, 1.9, 2.5, -1.2, 1.2);
        const glm::vec3 motion = rng.vec3(-0.6, 0.6, -1.9, -1.4, -0.6, 0.6);
        ShapeSweep::Caster caster;
        caster.endA = centre - axis * 0.8f;
        caster.endB = centre + axis * 0.8f;
        caster.radius = radius;
        Core capsule;
        capsule.points = {V3(caster.endA), V3(caster.endB)};
        capsule.radius = radius;
        for (int kind = 0; kind < 2; ++kind) {
            const ShapeSweep::Result hit = kind == 0 ? ShapeSweep::SweepObb(caster, motion, target, tolerance) : ShapeSweep::SweepHullPiece(caster, motion, piece, tolerance);
            if (!hit.hit) continue;
            ++compared;
            const double distance = separation(capsule, V3(motion * hit.t), boxCore);
            worst = std::max(worst, std::fabs(distance - static_cast<double>(hit.gap)));
            CHECK_MSG(std::fabs(distance - static_cast<double>(hit.gap)) < 2.0e-5, kind == 0 ? "a capsule against a box: the gap is the distance at the pose" : "a capsule against a hull piece: the gap is the distance at the pose");
        }
    }
    CHECK_MSG(compared >= 100, "enough of the capsules reach the box");
    std::printf("  capsule gap against GJK at the reported pose: %d hits, the worst difference %.1e m\n", compared, worst);
}

// ---- What a result says about the pose it stopped at ---------------------------------------------------------------------------------
//
// A scripted oracle with a LEANING normal, so that the pose it answers differs from a default-constructed one in every field and a result that took
// its pose from the wrong place shows: the cast sphere meets a plane at x = 3.5 whose normal leans away from the motion. `lie` is the factor on a
// positive gap, `inside` the factor on a negative one, `bend` makes the lean grow with x (so that two poses have two normals), `zeno` a gap that
// never closes and `step` one that jumps from 0.5 apart to 0.5 inside at the plane and so never lands in the band.
struct Leaning {
    float lie{1.0f};
    float inside{1.0f};
    bool bend{false};
    bool zeno{false};
    bool step{false};
    std::vector<float> asked;   // the x of every delta it was asked about
    glm::vec3 normalAt(float x) const { return glm::normalize(glm::vec3(1.0f, bend ? 0.05f * x * x : 0.2f, -0.1f)); }
    float truth(const glm::vec3& delta) const {   // the gap before it is made to lie
        if (zeno) return 1.0e-3f + 1.0e-5f * delta.x;
        if (step) return delta.x < 3.5f ? 0.5f + 0.01f * delta.x : -0.5f;
        return (3.5f - delta.x) * normalAt(delta.x).x;
    }
    ShapeSweep::OraclePose at(const glm::vec3& delta) const {
        ShapeSweep::OraclePose pose;
        pose.found = true;
        pose.normal = normalAt(delta.x);
        const float gap = truth(delta);
        pose.gap = gap > 0.0f ? gap * lie : gap * inside;
        return pose;
    }
    static ShapeSweep::OraclePose ask(void* user, const glm::vec3& delta, float margin) {
        auto* self = static_cast<Leaning*>(user);
        self->asked.push_back(delta.x);
        if (self->truth(delta) > margin) return ShapeSweep::OraclePose{};   // the margin is asked of the true distance, as the engine's own are
        return self->at(delta);
    }
};

// The result's normal and gap are the oracle's AT THE FRACTION THE RESULT REPORTS, whichever way the sweep ended (in the band at once, found again
// by the refinement, a conservative stop at either cap): a result that kept a pose from another step of the walk would report a normal and a gap of a place
// it is not.
void expectTheOraclesPoseAtTheReportedFraction(const Leaning& oracle, const ShapeSweep::Result& hit, const glm::vec3& motion, const char* what) {
    const ShapeSweep::OraclePose pose = oracle.at(motion * hit.t);
    CHECK_MSG(nearVec(hit.normal, -pose.normal, 1.0e-6f), what);
    CHECK_MSG(std::fabs(hit.gap - pose.gap) <= 1.0e-6f, what);
}

void testAResultCarriesTheOraclesPoseAtTheFractionItReports() {
    const ShapeSweep::Caster caster = casterOf(sphere(glm::vec3(0.0f), 0.5f));
    const glm::vec3 motion(10.0f, 0.0f, 0.0f);
    const float tolerance = 1.0e-4f;
    {
        Leaning honest;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &Leaning::ask, &honest, tolerance);
        CHECK(hit.hit && hit.converged);
        CHECK_CLOSE(hit.t, 0.35f, 2.0e-5f);
        CHECK_MSG(std::fabs(hit.normal.y + 0.2f) < 0.01f, "the leaning normal, turned: the scripted pose is what the result carries");
        expectTheOraclesPoseAtTheReportedFraction(honest, hit, motion, "an honest oracle, landed in one step");
    }
    for (const float lie : {1.1f, 1.5f, 3.0f}) {
        Leaning liar;
        liar.lie = lie;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &Leaning::ask, &liar, tolerance);
        CHECK(hit.hit && hit.converged);
        CHECK_MSG(hit.bisections >= 1, "an overshoot, found again");
        CHECK_CLOSE(hit.t, 0.35f, 2.0e-5f);
        expectTheOraclesPoseAtTheReportedFraction(liar, hit, motion, "found again by the refinement");
    }
    {
        // Wrong on both sides: the refinement's own inside poses move its far end, the depth there and how squarely the motion meets it. With the lean
        // growing in x each of the three differs from the last, so a refinement that forgot to take one of them from the pose it just asked about
        // finds its way in a different number of steps. The count is the scripted oracle's own arithmetic (it is not derived here: it is pinned from the run that
        // the three statements were deleted from one at a time, and a change of it is a change of the refinement's steps).
        Leaning wrong;
        wrong.lie = 2.0f;
        wrong.inside = 0.5f;
        wrong.bend = true;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &Leaning::ask, &wrong, tolerance);
        CHECK(hit.hit);
        CHECK_CLOSE(hit.t, 0.35f, 2.0e-4f);
        expectTheOraclesPoseAtTheReportedFraction(wrong, hit, motion, "wrong on both sides");
        CHECK_EQ(static_cast<int>(hit.bisections), 4);
        CHECK(hit.converged);
    }
    {
        Leaning flat;
        flat.lie = 2.0f;
        flat.inside = 0.5f;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &Leaning::ask, &flat, tolerance);
        CHECK(hit.hit && hit.converged);
        CHECK_MSG(hit.bisections == 4, "a constant lean: 0.7 is inside, the step back by the depth lands at 0.525 (still inside), the halving at 0.2625 is apart, the step back at 0.4375 is inside and the halving at 0.35 is in the band");
        expectTheOraclesPoseAtTheReportedFraction(flat, hit, motion, "a constant lean, wrong on both sides");
    }
    {
        // The iteration cap: the answer is the LAST pose asked, which is the last pose known to be apart, with the pose that was answered there.
        Leaning zeno;
        zeno.zeno = true;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &Leaning::ask, &zeno, tolerance);
        CHECK(hit.hit);
        CHECK(!hit.converged);
        CHECK_EQ(static_cast<int>(hit.iterations), ShapeSweep::kMaxIterations);
        CHECK_EQ(static_cast<int>(zeno.asked.size()), ShapeSweep::kMaxIterations);
        CHECK_MSG(std::fabs(hit.t * 10.0f - zeno.asked.back()) < 1.0e-5f, "the fraction is the last one asked, not the first or one from before it");
        expectTheOraclesPoseAtTheReportedFraction(zeno, hit, motion, "the iteration cap");
    }
    {
        // The refinement's cap: the answer is the last pose known to be apart, with the pose answered THERE (the gap leans on x, so the first pose
        // asked is not that one).
        Leaning step;
        step.step = true;
        const ShapeSweep::Result hit = ShapeSweep::SweepOracle(caster, motion, &Leaning::ask, &step, tolerance);
        CHECK(hit.hit);
        CHECK(!hit.converged);
        CHECK_EQ(static_cast<int>(hit.bisections), ShapeSweep::kMaxBisections);
        CHECK_MSG(hit.gap > 0.5f + 0.01f * 3.0f, "the gap of a pose near the plane, not the first one's");
        expectTheOraclesPoseAtTheReportedFraction(step, hit, motion, "the refinement cap");
    }
}

// An oracle's contract is that a pose it finds is within the margin it was given, and the loop does not rely on it: one that breaks it (a caller's
// own, through SweepOracle) must not make a hit out of nothing.
void testAnOracleThatBreaksItsContractDoesNotMakeAHit() {
    const ShapeSweep::Caster caster = casterOf(sphere(glm::vec3(0.0f), 0.5f));
    const glm::vec3 motion(10.0f, 0.0f, 0.0f);
    {
        // It answers 0.5 apart wherever it is asked and whatever the margin: the end of the motion is asked once, found apart, and that is a miss,
        // not a loop that goes on asking until the cap and reports the last pose as a conservative stop.
        struct Stubborn {
            static ShapeSweep::OraclePose ask(void*, const glm::vec3&, float) {
                ShapeSweep::OraclePose pose;
                pose.found = true;
                pose.normal = kPlusX;
                pose.gap = 0.5f;
                return pose;
            }
        };
        const ShapeSweep::Result miss = ShapeSweep::SweepOracle(caster, motion, &Stubborn::ask, nullptr, 1.0e-4f);
        CHECK_MSG(!miss.hit, "apart at the end of the motion, whatever the oracle says about its margin");
        CHECK_MSG(miss.iterations < ShapeSweep::kMaxIterations, "and it stopped there, not at the cap");
    }
    {
        // A gap too big to advance by (the step is not a number a fraction can take) is a miss, not a jump to the end of the motion that asks there:
        // this oracle is touching at the end and 3e38 apart anywhere else.
        struct Enormous {
            static ShapeSweep::OraclePose ask(void*, const glm::vec3& delta, float) {
                ShapeSweep::OraclePose pose;
                pose.found = true;
                pose.normal = glm::normalize(glm::vec3(1.0f, 4.0e3f, 0.0f));   // a cosine of 2.5e-4: over the grazing limit, so the motion approaches it
                pose.gap = delta.x >= 9.99f ? 0.0f : 3.0e38f;
                return pose;
            }
        };
        const ShapeSweep::Result miss = ShapeSweep::SweepOracle(caster, motion, &Enormous::ask, nullptr, 1.0e-4f);
        CHECK_MSG(!miss.hit, "a step of infinity is no step: the pair is a miss");
    }
    {
        // The refinement does not call a grazing pose a hit either: this oracle overshoots (so the refinement runs), and answers a normal at right angles
        // to the motion wherever the shapes are within the band.
        struct GrazesAtTheContact {
            static ShapeSweep::OraclePose ask(void*, const glm::vec3& delta, float) {
                ShapeSweep::OraclePose pose;
                pose.found = true;
                const float truth = 3.5f - delta.x;
                pose.normal = std::fabs(truth) <= 2.0e-4f ? kPlusY : kPlusX;
                pose.gap = truth > 0.0f ? truth * 3.0f : truth;
                return pose;
            }
        };
        const ShapeSweep::Result miss = ShapeSweep::SweepOracle(caster, motion, &GrazesAtTheContact::ask, nullptr, 1.0e-4f);
        CHECK_MSG(!miss.hit, "the contact the refinement found is a slide: not a hit");
        CHECK_MSG(miss.bisections >= 1, "and the refinement did run");
    }
}

// maxFraction: a touch AT it counts, one beyond it is a miss.
void testMaxFractionStopsASweepAndATouchAtItCounts() {
    CollisionSAT::Obb wall;
    wall.centre = glm::vec3(5.0f, 0.0f, 0.0f);
    wall.halfExtent = glm::vec3(1.0f);
    wall.axes = glm::mat3(1.0f);
    const ShapeSweep::Caster caster = casterOf(sphere(glm::vec3(0.0f), 0.5f));
    const glm::vec3 motion(10.0f, 0.0f, 0.0f);
    const float tolerance = 1.0e-4f;
    CHECK_CLOSE(ShapeSweep::SweepObb(caster, motion, wall, tolerance).t, 0.35f, 2.0e-5f);
    CHECK_MSG(!ShapeSweep::SweepObb(caster, motion, wall, tolerance, 0.3f).hit, "the contact is at 0.35, past a maxFraction of 0.3");
    CHECK_MSG(ShapeSweep::SweepObb(caster, motion, wall, tolerance, 0.35f + 2.0e-5f).hit, "and a touch AT it counts");
    CHECK_MSG(ShapeSweep::SweepObb(caster, motion, wall, tolerance, 0.5f).hit && ShapeSweep::SweepObb(caster, motion, wall, tolerance, 0.5f).t < 0.36f, "a longer maxFraction finds it where it is");
}

// A capsule that lies along a box's face touches it along a stretch, and the normal is the face's, exactly: not a hair off it (the nearest point of a
// flat stretch is anywhere along it, and a float cannot tell them apart).
void testACapsuleLyingAlongAFaceHasTheFacesNormal() {
    entt::registry registry;
    makeBox(registry, glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(1.0f));
    for (const float tilt : {0.0f, 1.0e-3f, -2.0e-3f}) {
        // Upright, 3 long (a segment of 2 beyond the box's face of 1): its axis is parallel to the face.
        const ShapeCastHit hit = cast(registry, capsule(glm::vec3(0.0f), 0.5f, 3.0f, aboutZ(tilt)), glm::vec3(10.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(hit.distance, 4.0f - 0.0f, 2.0e-3f);   // the face is at x = 4.5 and the capsule's surface at the centre's x + 0.5 (tilt shortens it a hair)
        CHECK_MSG(std::fabs(hit.normal.y) < 2.0e-3f && hit.normal.x < -0.999f, "the face's normal, to a tilt of a thousandth");
        if (tilt == 0.0f) CHECK_MSG(nearVec(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f), 1.0e-5f), "a capsule exactly parallel to the face: the normal is the face's, to a hundred-thousandth");
    }
}

// The reason the cast does not ask CollideCapsuleObb for the gap of a capsule against a box: a capsule lying along a face is reported by its two ENDS, and
// the ends are further from the box than the middle is.
void testTheSolversCapsuleBoxGapIsTooLargeForALongCapsule() {
    CollisionSAT::Obb box;
    box.centre = glm::vec3(0.0f);
    box.halfExtent = glm::vec3(0.5f);
    box.axes = glm::mat3(1.0f);
    float worst = 0.0f;
    for (const float x : {5.0f, 3.0f, 2.0f, 1.6f}) {
        const CollisionSAT::Manifold manifold = CollisionSAT::CollideCapsuleObb(glm::vec3(x, -1.0f, 0.0f), glm::vec3(x, 1.0f, 0.0f), 0.5f, box, 10.0f);
        float deepest = -1.0e9f;
        for (int i = 0; i < manifold.pointCount; ++i) deepest = std::max(deepest, manifold.points[i].penetration);
        const float reported = -deepest;
        const float truth = x - 1.0f;   // the axis is x from the box's centre, the face is at 0.5 and the capsule's surface is 0.5 from its axis
        CHECK_MSG(reported > truth + 1.0e-3f, "the solver's gap for a capsule lying along a face is too large");
        worst = std::max(worst, reported - truth);
        // The cast's own answer is the true one.
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
        const ShapeCastHit hit = cast(registry, capsule(glm::vec3(x, 0.0f, 0.0f), 0.5f, 3.0f), glm::vec3(-10.0f, 0.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(hit.distance, truth, 3.0e-4f);
    }
    std::printf("  the solver's CollideCapsuleObb reports a gap up to %.4f m too large for a capsule 3 long lying along a unit box's face; the cast's own is exact\n", worst);
    CHECK(worst > 0.02f);
}

// A segment that passes THROUGH a solid reports the way out, whichever face is nearest: the exit direction, the depth in the gap and the point where it
// leaves. (Casts from such a start come from the registry layer's overlap check, which asks the solver's function; the pure sweep answers it itself.)
void testASegmentThroughASolidIsReportedWithTheWayOut() {
    CollisionSAT::Obb box;
    box.centre = glm::vec3(0.0f);
    box.halfExtent = glm::vec3(1.0f, 1.5f, 2.0f);
    box.axes = glm::mat3(1.0f);
    const CollisionHull::Instance hull = CollisionHull::InstanceFromObb(box);
    CHECK(hull.hull != nullptr);
    const float tolerance = 1.0e-4f;
    struct Case { glm::vec3 at; glm::vec3 exit; float depth; };
    // A short capsule (r 0.3) of a unit axis, deep in the box and nearer one face than the others: through x (0.4 from it), through y, through z (both signs).
    const Case cases[] = {{glm::vec3(0.6f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 0.4f}, {glm::vec3(-0.7f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), 0.3f},
                          {glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.5f}, {glm::vec3(0.0f, -1.2f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 0.3f},
                          {glm::vec3(0.0f, 0.0f, 1.5f), glm::vec3(0.0f, 0.0f, 1.0f), 0.5f}, {glm::vec3(0.0f, 0.0f, -1.7f), glm::vec3(0.0f, 0.0f, -1.0f), 0.3f}};
    for (const Case& c : cases) {
        // The axis is along a line that lies inside the box and parallel to its nearest face's normal's perpendicular: a short vertical segment.
        const glm::vec3 axis = std::fabs(c.exit.y) > 0.5f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
        ShapeSweep::Caster caster;
        caster.endA = c.at - axis * 0.1f;
        caster.endB = c.at + axis * 0.1f;
        caster.radius = 0.3f;
        // Cast into the box (the other way from the exit), so the pose at the start is a hit when it has a normal that opposes the motion.
        const glm::vec3 motion = -c.exit * 0.5f;
        for (int kind = 0; kind < 2; ++kind) {
            const ShapeSweep::Result hit = kind == 0 ? ShapeSweep::SweepObb(caster, motion, box, tolerance) : ShapeSweep::SweepHullPiece(caster, motion, hull, tolerance);
            CHECK_MSG(hit.hit, kind == 0 ? "a segment through a box" : "a segment through a hull piece");
            if (!hit.hit) continue;
            CHECK_CLOSE(hit.t, 0.0f, 0.0f);
            CHECK_MSG(nearVec(hit.normal, c.exit, 1.0e-3f), "the normal is the nearest face's, from the solid toward the shape");
            CHECK_CLOSE(hit.gap, -(0.3f + c.depth), 2.0e-3f);
            // The point is where the segment's nearest part leaves the solid.
            CHECK_MSG(std::fabs(glm::dot(hit.point - c.at, c.exit) - c.depth) < 2.0e-3f, "on the face it leaves by");
        }
    }
}

// Round against round, deep: the point on the TARGET is its surface toward the shape (not the middle of the overlap the solver's manifold reports).
void testTheContactOnARoundTargetIsItsOwnSurfaceEvenWhenDeep() {
    const ShapeSweep::Caster caster = casterOf(sphere(glm::vec3(0.0f), 0.5f));
    // A sphere of radius 1 at x = 1.2: they overlap by 0.3 and the target's near surface is at x = 0.2.
    const ShapeSweep::Result hit = ShapeSweep::SweepRound(caster, glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.2f, 0.0f, 0.0f), glm::vec3(1.2f, 0.0f, 0.0f), 1.0f, 1.0e-4f);
    CHECK(hit.hit);
    CHECK_CLOSE(hit.t, 0.0f, 0.0f);
    CHECK_CLOSE(hit.gap, -0.3f, 1.0e-4f);
    CHECK(nearVec(hit.normal, kMinusX, 1.0e-4f));
    CHECK_MSG(nearVec(hit.point, glm::vec3(0.2f, 0.0f, 0.0f), 1.0e-4f), "the target's surface, not the midpoint of the lens the two make");
}

// Every kind of target reports a shape that starts buried in it the same way, for every cast shape: fraction 0, the depth, and the way out.
void testEveryKindOfTargetReportsAnInitialOverlap() {
    const std::string cube = writePrism("overlap_cube", kSquare, 2.0f);
    for (int target = 0; target < 4; ++target) {
        for (int kind = 0; kind < 3; ++kind) {
            entt::registry registry;
            float surface = 0.0f;   // where the target's +x surface is
            switch (target) {
            case 0: makeBox(registry, glm::vec3(0.0f), glm::vec3(2.0f)); surface = 1.0f; break;
            case 1: makeCapsule(registry, glm::vec3(0.0f), 0.8f, 3.0f); surface = 0.8f; break;
            case 2: makeSphere(registry, glm::vec3(0.0f), 1.2f); surface = 1.2f; break;
            default: makeHull(registry, cube, glm::vec3(0.0f)); surface = 1.0f; break;
            }
            const float reach = 0.5f;   // every cast shape is 0.5 across in x
            const PhysicsShape buried = kind == 0 ? sphere(glm::vec3(surface + reach - 0.1f, 0.0f, 0.0f), reach)
                                        : kind == 1 ? capsule(glm::vec3(surface + reach - 0.1f, 0.0f, 0.0f), reach, 2.0f)
                                                    : box(glm::vec3(surface + reach - 0.1f, 0.0f, 0.0f), glm::vec3(reach));
            const ShapeCastHit hit = cast(registry, buried, glm::vec3(0.0f, 5.0f, 0.0f));
            std::string what = std::string(kind == 0 ? "a sphere" : kind == 1 ? "a capsule" : "a box") + " buried in " +
                               (target == 0 ? "a box" : target == 1 ? "a capsule" : target == 2 ? "a sphere" : "a hull");
            CHECK_MSG(hit.hit && hit.startsOverlapping, what);
            CHECK_MSG(hit.fraction == 0.0f && hit.distance == 0.0f, what);
            CHECK_MSG(hit.penetration > 0.05f && hit.penetration < 0.15f, what + ": the depth, 0.1");
            CHECK_MSG(hit.normal.x > 0.9f, what + ": the way out is +x");
            CHECK_MSG(std::fabs(glm::length(hit.normal) - 1.0f) < 1.0e-4f, what + ": a unit normal");
            // The point is on the target's surface, near the shape's deepest part.
            // (as close as the solver's depth is: its two-end manifold for a capsule lying along the box says 0.072 for a true 0.1)
            CHECK_MSG(std::fabs(hit.point.x - surface) < 0.04f, what + ": the point is on the surface");
            // A round shape that lies across the face (the upright capsule, 2 long, against a face it meets along its length) is held by the MIDDLE of what
            // touches, not by one end: the centroid of the support set that ties.
            CHECK_MSG(std::fabs(hit.point.y) < 0.05f && std::fabs(hit.point.z) < 0.05f, what + ": the contact is in the middle of the face it lies along");
        }
    }
}

// A cast through a hull whose decomposition is two pieces (an L): one hit for the entity, at the nearer piece, and a shape that fits the notch passes
// through the empty corner of the L (the pieces are the solid, and the notch is not).
void testAConcaveHullIsCastAsTheDecompositionTheSolverCollides() {
    const std::string ell = writePrism("concave_L", kL, 2.0f);
    entt::registry registry;
    const entt::entity l = makeHull(registry, ell, glm::vec3(10.0f, 0.0f, 0.0f));
    // The L fills x in [10, 12], y in [0, 1] and x in [10, 11], y in [1, 2]. A sphere along y = 1.5 from the left meets the upper arm at x = 10.
    const ShapeCastHit upper = cast(registry, sphere(glm::vec3(0.0f, 1.5f, 0.0f), 0.2f), glm::vec3(20.0f, 0.0f, 0.0f));
    CHECK(upper.hit && upper.entity == l);
    CHECK_CLOSE(upper.distance, 10.0f - 0.2f, 2.0e-3f);
    // Along y = 1.5 from the RIGHT, the upper arm's far face is at x = 11 and the notch (x in [11, 12], y in [1, 2]) is empty.
    const ShapeCastHit fromTheNotch = cast(registry, sphere(glm::vec3(20.0f, 1.5f, 0.0f), 0.2f), glm::vec3(-20.0f, 0.0f, 0.0f));
    CHECK(fromTheNotch.hit);
    CHECK_CLOSE(fromTheNotch.distance, 20.0f - 11.0f - 0.2f, 2.0e-3f);
    CHECK_MSG(fromTheNotch.normal.x > 0.99f, "the upper arm's end face, facing +x, in the notch");
    // And the lower arm's top, seen from above the notch, is at y = 1.
    const ShapeCastHit down = cast(registry, sphere(glm::vec3(11.5f, 5.0f, 0.0f), 0.2f), glm::vec3(0.0f, -10.0f, 0.0f));
    CHECK(down.hit);
    CHECK_CLOSE(down.distance, 5.0f - 1.0f - 0.2f, 2.0e-3f);
}

// A hull whose collider is scaled by a NEGATIVE amount on one axis, or on three, is its own mirror image, and a cast against it is the mirror image of
// the cast against the unmirrored hull: the same fraction, and the normal and the point mirrored. (Found by review: the nearest point of a mirrored
// face was always on an edge, because the polygon's corners wind the other way round the normal that the inverse transpose keeps pointing out, so a sphere
// or a capsule cast at a slab with scale (-5, 5, 5) found NO hit for the whole of a 60 m motion while the solver's own narrowphase was overlapping it
// from 0.417. A box caster uses the separating-axis test and was never affected; it is in the loop so that it stays that way.)
void testAMirroredHullIsCastAsItsMirrorImage() {
    const std::string path = writePrism("mirrored_triangle", kTriangle, 1.0f);
    const glm::vec3 scales[] = {glm::vec3(5.0f), glm::vec3(-5.0f, 5.0f, 5.0f), glm::vec3(5.0f, -5.0f, 5.0f), glm::vec3(5.0f, 5.0f, -5.0f),
                                glm::vec3(-5.0f), glm::vec3(-5.0f, -5.0f, 5.0f)};
    // The reference: the unmirrored hull.
    entt::registry plainWorld;
    const entt::entity plainHull = makeHull(plainWorld, path, glm::vec3(0.0f), glm::vec3(0.0f), scales[0]);
    (void)plainHull;

    Lcg rng(77);
    int compared = 0;
    int hits = 0;
    for (int which = 1; which < 6; ++which) {
        const glm::vec3 signs(scales[which].x < 0.0f ? -1.0f : 1.0f, scales[which].y < 0.0f ? -1.0f : 1.0f, scales[which].z < 0.0f ? -1.0f : 1.0f);
        const glm::mat3 mirror(glm::vec3(signs.x, 0.0f, 0.0f), glm::vec3(0.0f, signs.y, 0.0f), glm::vec3(0.0f, 0.0f, signs.z));
        entt::registry mirroredWorld;
        makeHull(mirroredWorld, path, glm::vec3(0.0f), glm::vec3(0.0f), scales[which]);
        CHECK_EQ(scales[which].x * scales[which].y * scales[which].z < 0.0f, which != 5);   // the last is two mirrors, a rotation: the control
        for (int i = 0; i < 40; ++i) {
            // A start outside the slab (it is 10 by 10 by 5 or so about the origin), a motion that crosses it.
            const glm::vec3 from = rng.vec3(-9.0, 9.0, 8.0, 14.0, -9.0, 9.0);
            const glm::vec3 to = rng.vec3(-9.0, 9.0, -14.0, -8.0, -9.0, 9.0);
            const glm::vec3 motion = to - from;
            const float tilt = static_cast<float>(rng.range(-0.8, 0.8));
            for (int kind = 0; kind < 3; ++kind) {
                const glm::mat3 upright = aboutZ(tilt);
                // The caster's mirror image: a sphere is its centre, a capsule its tilted axis (flip a column back if the mirror made it left-handed, which
                // a capsule cannot tell), a box its mirrored orientation.
                glm::mat3 mirroredOrientation = mirror * upright;
                if (glm::determinant(mirroredOrientation) < 0.0f) mirroredOrientation[0] = -mirroredOrientation[0];
                const PhysicsShape plainShape = kind == 0   ? sphere(from, 0.5f)
                                                : kind == 1 ? capsule(from, 0.4f, 2.0f, upright)
                                                            : box(from, glm::vec3(0.4f, 0.6f, 0.5f), upright);
                const PhysicsShape mirroredShape = kind == 0   ? sphere(mirror * from, 0.5f)
                                                   : kind == 1 ? capsule(mirror * from, 0.4f, 2.0f, mirroredOrientation)
                                                               : box(mirror * from, glm::vec3(0.4f, 0.6f, 0.5f), mirroredOrientation);
                const ShapeCastHit plain = cast(plainWorld, plainShape, motion);
                const ShapeCastHit mirrored = cast(mirroredWorld, mirroredShape, mirror * motion);
                const std::string what = std::string(kind == 0 ? "a sphere" : kind == 1 ? "a capsule" : "a box") + " against a hull of scale (" +
                                         std::to_string(scales[which].x) + " " + std::to_string(scales[which].y) + " " + std::to_string(scales[which].z) + "), cast " + std::to_string(i);
                CHECK_MSG(plain.hit == mirrored.hit, what + ": a hit in one and not in its mirror image");
                ++compared;
                if (!plain.hit || !mirrored.hit) continue;
                ++hits;
                CHECK_MSG(std::fabs(plain.fraction - mirrored.fraction) < 2.0e-4f, what + ": the same fraction");
                CHECK_MSG(nearVec(mirror * plain.normal, mirrored.normal, 2.0e-3f), what + ": the normal, mirrored");
                CHECK_MSG(nearVec(mirror * plain.point, mirrored.point, 2.0e-3f), what + ": the point, mirrored");
            }
        }
    }
    CHECK_EQ(compared, 600);
    std::printf("  mirrored hulls: %d casts of a sphere, a capsule and a box against five placements, %d of them hit\n", compared, hits);
    CHECK_MSG(hits > 250, "the fan crosses the slab, so a good share hit it (a fan that missed would hold nothing)");
}

// A shape that rests in the solver's band (sunk 5.7 mm, kSlop is 5 mm) and slides toward a crease where the ground starts to rise MEETS the rise. (Found
// by review: the sphere's first contact with the ramp is its lower EDGE, 5 cm before the sphere's foot is over the ramp, and an edge contact is dropped where
// the shape has a face contact at that pose - here the floor it rests on. The drop was the end of that triangle's sweep, and the ramp's own face contact,
// which the solver does see once the foot is over it, was never looked for: 78 of 3000 resting casts of 3 m over the default terrain reported no hit and ended
// 4 to 13 cm inside it. The floor's own face contact is a graze for a horizontal motion, so nothing else was left to hit.) The control is flat ground, where the
// same rule is what keeps a neighbouring triangle's edge from stopping a sunk shape 5 cm before a seam that is not there.
void testAShapeRestingInTheBandMeetsACrease() {
    const float tolerance = ShapeSweep::Tolerance(8.0f);
    {
        // The ground is flat to x = -1 and rises 0.2 over the next metre, then stays: an eleven degree ramp (its normal is (-0.196, 0.981)).
        const uint32_t w = 24;
        const uint32_t d = 8;
        std::vector<float> heights(w * d, 0.0f);
        for (uint32_t z = 0; z < d; ++z) {
            for (uint32_t x = 12; x < w; ++x) heights[z * w + x] = 0.2f;
        }
        Heightfield ramp;
        CHECK(ramp.Build(w, d, 4.0f, std::move(heights)));
        for (const float r : {0.5f, 0.25f}) {
            for (const float sink : {0.0057f, 0.0f, -0.01f}) {
                for (int kind = 0; kind < 2; ++kind) {
                    const glm::vec3 from(-5.0f, r - sink, 0.0f);
                    // The capsule lies along z with its two end spheres at the sphere's height: the same contact, twice.
                    const ShapeSweep::Caster caster = kind == 0 ? casterOf(sphere(from, r))
                                                                : casterOf(capsule(from, r, 0.6f + 2.0f * r, aboutX(glm::half_pi<float>())));
                    const glm::vec3 motion(8.0f, 0.0f, 0.0f);
                    const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(caster, motion, ramp, tolerance);
                    const std::string what = std::string(kind == 0 ? "a sphere" : "a capsule") + " of radius " + std::to_string(r) + " sunk " + std::to_string(sink * 1000.0f) + " mm";
                    CHECK_MSG(hit.hit, what + " meets the ramp");
                    if (!hit.hit) continue;
                    // The solver's own contact functions along the motion: the first sample where it is deeper than the resting band's twice.
                    float firstDeep = -1.0f;
                    for (int i = 0; i <= 4096 && firstDeep < 0.0f; ++i) {
                        const float f = static_cast<float>(i) / 4096.0f;
                        const glm::vec3 offset = motion * f;
                        const Heightfield::Manifold m = kind == 0 ? ramp.CollideSphere(from + offset, r, 0.0f)
                                                                  : ramp.CollideCapsule(caster.endA + offset, caster.endB + offset, r, 0.0f);
                        float deepest = 0.0f;
                        for (int k = 0; k < m.count; ++k) deepest = std::max(deepest, m.points[k].penetration);
                        if (deepest > 0.0125f) firstDeep = f;
                    }
                    CHECK_MSG(firstDeep > 0.0f, what + ": the solver does reach the ramp");
                    CHECK_MSG(hit.t <= firstDeep + 1.0e-3f, what + ": no later than the solver is 12.5 mm into the ramp");
                    CHECK_MSG(hit.t >= firstDeep - 0.03f, what + ": and not early (a ramp's lower edge is 5 cm before the foot is over it)");
                    CHECK_MSG(hit.normal.x < -0.15f && hit.normal.y > 0.9f, what + ": the ramp's normal leans back, toward -x");
                    CHECK_MSG(hit.converged, what);
                }
            }
        }
    }
    {
        // The same through the registry, over the default sine terrain (a 64 x 64 grid at the origin), from a pose review found by fuzzing: a sphere resting 5.7 mm
        // into the ground, moved 3 m across it. It ended 129 mm inside the terrain with no hit.
        entt::registry registry;
        const entt::entity ground = registry.create();
        registry.emplace<TransformComponent>(ground);
        registry.emplace<HeightfieldColliderComponent>(ground);
        const PhysicsShape ball = sphere(glm::vec3(-8.93179226f, -0.632238388f, 13.5419922f), 0.5f);
        const glm::vec3 motion(-2.83213139f, 0.0f, 0.989460647f);
        std::vector<PhysicsSystem::OverlapHit> atStart;
        PhysicsSystem::OverlapShapeHits(registry, ball, atStart, everything());
        CHECK_MSG(!atStart.empty() && atStart.front().depth > 0.004f && atStart.front().depth < 0.012f, "it starts in the resting band");
        const ShapeCastHit hit = cast(registry, ball, motion);
        CHECK_MSG(hit.hit && !hit.startsOverlapping, "and the cast finds the rise ahead of it");
        float firstDeep = -1.0f;
        for (int i = 0; i <= 2048 && firstDeep < 0.0f; ++i) {
            const float f = static_cast<float>(i) / 2048.0f;
            std::vector<PhysicsSystem::OverlapHit> overlaps;
            PhysicsSystem::OverlapShapeHits(registry, movedTo(ball, ball.centre + motion * f), overlaps, everything());
            if (!overlaps.empty() && overlaps.front().depth > 0.0125f) firstDeep = f;
        }
        CHECK_MSG(firstDeep > 0.0f, "the solver is in the terrain before the end of the motion");
        CHECK_MSG(hit.hit && hit.fraction <= firstDeep + 2.0e-3f, "no later than the solver is 12.5 mm into the terrain");
        // (Not early either, in the one way the solver can say: at the reported pose it is still in the band. The ground rises 1.8 percent along this motion,
        // so the cast is touching what it is moving into from the first centimetres, as a shape resting on a floor is when it moves into it.)
        std::vector<PhysicsSystem::OverlapHit> atHit;
        PhysicsSystem::OverlapShapeHits(registry, movedTo(ball, ball.centre + motion * hit.fraction), atHit, everything());
        CHECK_MSG(atHit.empty() || atHit.front().depth <= 0.0125f, "and at the pose it reports the solver has it no deeper than the band");
    }
    {
        // The control: flat ground with its seam, a sunk sphere moving along it and across a diagonal does not stop 5 cm before the seam.
        std::vector<float> heights(64, 0.0f);
        Heightfield flat;
        CHECK(flat.Build(8, 8, 4.0f, std::move(heights)));
        for (const glm::vec3& motion : {glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(4.0f, 0.0f, 2.5f), glm::vec3(-0.9f, 0.0f, 2.8f), glm::vec3(0.0f, 0.0f, -3.9f)}) {
            const ShapeSweep::Result slide = ShapeSweep::SweepTerrain(casterOf(sphere(glm::vec3(-2.9f, 0.3f - 0.0057f, 0.1f), 0.3f)), motion, flat, tolerance);
            CHECK_MSG(!slide.hit, "a sphere resting on flat ground slides over its seams: nothing is there to stop it");
        }
    }
}

// A point that lands head-on on a face has no direction from the surface to itself (its distance is rounding), so its contact normal must come from the
// triangle and not from that noise, or the approach test throws the contact away as a graze. (Found by review, seeded: a rotated box of half extents
// (0.257, 0.568, 0.854) moving (0.281, -1.012, -1.989) over a 10 x 9 grid; its corner 2 lands on the middle of a face at fraction 0.8371, where the solver
// is penetrating from 0.838 on, and the sweep found NO hit because the normal it took from an offset of 1e-17 pointed anywhere. 21 of 13323 registry casts of
// a box over random terrain were late or missed for the same reason.)
void testACornerThatLandsHeadOnIsAHit() {
    const std::vector<float> heights = {
        0, 0.193265304f, 0.295634925f, 0.25896281f, 0.100496449f, -0.753240764f, -0.261472732f, -0.294735789f, -0.18937999f, 0.00504417019f,
        0, 0.120135643f, 0.183769614f, 0.160973862f, 0.0624695905f, -0.0654151067f, -0.162534058f, -0.183210701f, -0.117720492f, 0.00313550653f,
        0, -0.0439102836f, -0.0671688765f, -0.0588368922f, 0.879130244f, 0.023909606f, 0.0594071522f, 0.0669645891f, 0.0430275314f, -0.00114604598f,
        0, -0.174725786f, -0.267275304f, -0.431250066f, -0.090856038f, 0.0951400027f, 0.236390218f, 0.266462415f, 0.17121318f, -0.00456029363f,
        0, -0.173312292f, -0.265113115f, -0.232227072f, -0.0901210308f, 1.01026356f, 0.234477878f, 0.264306784f, 0.840031266f, -0.00452340208f,
        -0.692310512f, -0.0407395139f, -0.0623186007f, -0.0545882732f, -0.0211842284f, 0.0221830886f, 0.0551173538f, 0.0621290654f, 0.0399205051f, -0.00106328994f,
        0, 0.122664116f, 0.187637374f, 0.164361849f, 0.0637843758f, 0.107416309f, -0.165954873f, -0.187066704f, -0.120198131f, 0.00320149888f,
        0, 0.19323799f, 0.295593113f, 0.258926213f, 0.10048224f, 0.834183276f, -0.261435777f, -0.294694126f, -0.189353213f, 0.00504345726f,
        0, 0.117573202f, 0.179849893f, 0.157540366f, 0.0611371435f, -0.064019829f, -0.159067273f, -0.179302901f, -0.115209565f, 0.707452476f};
    Heightfield field;
    CHECK(field.Build(10, 9, 4.0f, heights));
    ShapeSweep::Caster caster;
    caster.box = true;
    caster.obb.centre = glm::vec3(0.322418779f, 1.68341362f, -1.58793712f);
    caster.obb.axes = glm::mat3(glm::vec3(-0.363521099f, 0.794548154f, -0.486359417f), glm::vec3(-0.659056187f, 0.149637163f, 0.737057388f),
                                glm::vec3(0.658405006f, 0.588474214f, 0.469255686f));
    caster.obb.halfExtent = glm::vec3(0.257407039f, 0.567780852f, 0.854487717f);
    const glm::vec3 motion(0.280789644f, -1.01207137f, -1.98882902f);
    const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(caster, motion, field, ShapeSweep::Tolerance(60.0f));
    CHECK_MSG(hit.hit, "a corner lands on the middle of a face and the box meets the terrain");
    if (hit.hit) {
        // The solver's own contact functions along the motion say the corner is on the face at 0.8371 (the first sample with a contact is 0.8375).
        CHECK_MSG(hit.t > 0.834f && hit.t < 0.8385f, "at the fraction the solver first touches it (0.8375)");
        CHECK_MSG(hit.normal.y > 0.7f && hit.normal.x > 0.6f, "the face's normal (0.648, 0.758, -0.068), not a noise direction");
        CHECK_MSG(hit.faceContact, "and it is a face contact: a corner on the triangle is on its face whatever its rounding offset points at");
        CHECK(hit.converged);
    }
}

// ShapeCastHit::normal is a unit vector, whatever the placement did to it. A collider whose scale has collapsed an axis (0 on x) has an axis frame that is
// not orthonormal, and a normal taken through it is not: review found terrain normals of length 0 to 2 and a collapsed box's push-out normal 0.95 long. A
// normal of an ordinary placement is within a few ulps of unit and is returned as the sweep made it, so no cast against one changes by a bit.
void testANormalIsAUnitVectorEvenForACollapsedPlacement() {
    {
        // A box with no thickness on x, rotated, with a sphere buried in it (found by fuzzing: its push-out normal had length 0.945).
        entt::registry registry;
        const entt::entity flat = registry.create();
        auto& transform = registry.emplace<TransformComponent>(flat);
        transform.position = glm::vec3(0.518463612f, 0.661688566f, -0.540503442f);
        transform.rotation = glm::vec3(-2.89314747f, -0.0667080879f, 3.07394671f);
        transform.scale = glm::vec3(0.0f, 0.580402255f, 0.621940494f);
        registry.emplace<BoxColliderComponent>(flat).size = glm::vec3(2.77828193f, 4.90043497f, 2.16178083f);
        const ShapeCastHit hit = cast(registry, sphere(glm::vec3(0.280556917f, -1.10346913f, -0.834276915f), 0.5f), glm::vec3(1.0f, 2.0f, 3.0f));
        CHECK_MSG(hit.hit && hit.startsOverlapping, "the sphere starts inside the collapsed box");
        CHECK_CLOSE(glm::length(hit.normal), 1.0f, 1.0e-4f);
    }
    {
        // Terrain with scale 0 on x, rotated about every axis: swept hits and buried starts alike.
        int hits = 0;
        for (int i = 0; i < 24; ++i) {
            entt::registry registry;
            const entt::entity ground = registry.create();
            auto& transform = registry.emplace<TransformComponent>(ground);
            transform.rotation = glm::vec3(0.1f * static_cast<float>(i) - 1.0f, 0.3f, 0.07f * static_cast<float>(i));
            transform.scale = glm::vec3(0.0f, 1.0f, 1.0f);
            registry.emplace<HeightfieldColliderComponent>(ground);
            for (int kind = 0; kind < 3; ++kind) {
                const glm::vec3 from(0.5f * static_cast<float>(i % 5) - 1.0f, 3.0f, 0.4f * static_cast<float>(i % 7) - 1.0f);
                const PhysicsShape shape = kind == 0 ? sphere(from, 0.5f) : kind == 1 ? capsule(from, 0.4f, 2.0f) : box(from, glm::vec3(0.4f));
                for (const glm::vec3& motion : {glm::vec3(0.0f, -8.0f, 0.0f), glm::vec3(2.0f, -6.0f, 1.0f)}) {
                    const ShapeCastHit hit = cast(registry, shape, motion);
                    if (!hit.hit) continue;
                    ++hits;
                    CHECK_MSG(std::fabs(glm::length(hit.normal) - 1.0f) < 1.0e-4f, "the normal of a hit on terrain with a collapsed axis is a unit vector");
                }
            }
        }
        CHECK_MSG(hits > 20, "and enough of them hit for that to hold something");
    }
    {
        // The control: an ordinary placement's normal is what the sweep made it, to the bit (no renormalising of a unit vector).
        entt::registry registry;
        makeBox(registry, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(2.0f), glm::vec3(0.3f, 0.2f, 0.1f));
        const ShapeCastHit hit = cast(registry, sphere(glm::vec3(0.2f, 5.0f, 0.1f), 0.5f), glm::vec3(0.0f, -10.0f, 0.0f));
        CHECK(hit.hit);
        CHECK_CLOSE(glm::length(hit.normal), 1.0f, 1.0e-6f);
    }
}

// ================================================================================================
// The face-over-edge rule's resumes, the unit normal, and the edge of the band (review fix pass)
// ================================================================================================
//
// A pair of the terrain sweep (one feature of the shape, one triangle) whose first contact is an EDGE that the solver would drop, because the same feature
// has a FACE contact on the ground beside it, is not over: it resumes where the feature's foot reaches the triangle (sweepFeatureTriangle). The cases below
// are the ones the review pass's mutation run found no test for. Each states what the solver itself does, through its own contact functions, or a number
// that follows from the geometry; none holds a number the sweep merely happened to print.

namespace {

// The solver's manifold for the terrain at a fraction of the motion: the contact functions the cast stands in for.
Heightfield::Manifold solverManifoldAt(const Heightfield& field, const ShapeSweep::Caster& caster, const glm::vec3& motion, float fraction) {
    const glm::vec3 offset = motion * fraction;
    if (caster.box) {
        CollisionSAT::Obb obb = caster.obb;
        obb.centre += offset;
        return field.CollideObb(obb, 0.0f);
    }
    if (caster.endA == caster.endB) return field.CollideSphere(caster.endA + offset, caster.radius, 0.0f);
    return field.CollideCapsule(caster.endA + offset, caster.endB + offset, caster.radius, 0.0f);
}

float solverDeepestAt(const Heightfield& field, const ShapeSweep::Caster& caster, const glm::vec3& motion, float fraction) {
    const Heightfield::Manifold manifold = solverManifoldAt(field, caster, motion, fraction);
    float deepest = 0.0f;
    for (int i = 0; i < manifold.count; ++i) deepest = std::max(deepest, manifold.points[i].penetration);
    return deepest;
}

// The first fraction at which `holds(manifold)` is true, to about a millionth of the motion: 8192 samples, then bisected. -1 when it never is.
template <typename Predicate>
float solverFirstFraction(const Heightfield& field, const ShapeSweep::Caster& caster, const glm::vec3& motion, Predicate&& holds) {
    float before = 0.0f;
    for (int i = 0; i <= 8192; ++i) {
        const float f = static_cast<float>(i) / 8192.0f;
        if (!holds(solverManifoldAt(field, caster, motion, f))) {
            before = f;
            continue;
        }
        if (i == 0) return 0.0f;
        float after = f;
        for (int refine = 0; refine < 17; ++refine) {
            const float middle = 0.5f * (before + after);
            (holds(solverManifoldAt(field, caster, motion, middle)) ? after : before) = middle;
        }
        return after;
    }
    return -1.0f;
}

// A contact of the ramp: its normal leans back, toward -x, by more than `lean`, and it is touching.
bool meetsTheRamp(const Heightfield::Manifold& manifold, float lean) {
    for (int i = 0; i < manifold.count; ++i) {
        if (manifold.points[i].normal.x < -lean && manifold.points[i].penetration >= 0.0f) return true;
    }
    return false;
}

ShapeSweep::Caster sphereCaster(const glm::vec3& centre, float radius) {
    ShapeSweep::Caster caster;
    caster.endA = caster.endB = centre;
    caster.radius = radius;
    return caster;
}

// Flat ground of 8 x 8 vertices: x and z from -4 to 3, a seam at every whole number and one diagonal in each cell.
Heightfield flatGround() {
    Heightfield field;
    CHECK(field.Build(8, 8, 4.0f, std::vector<float>(64, 0.0f)));
    return field;
}

} // namespace

// A shape that rests in the band on flat ground is over one triangle and within reach of the next: the neighbour's nearest point is the seam between them,
// whose normal leans sideways out of a surface that is not bent. The rule drops it where the shape has a face contact, and the sweep has to as well, whatever
// way the seam lies beside the path. A sphere and a capsule, 5.7 mm into the ground (the settled rest, ARCHITECTURE.md 7l), up to 5.5 cm from a seam, five
// headings, two lengths:
//   along the ground:   nothing to hit, it slides;
//   into the ground:    the floor's face at once, with the floor's normal (0, 1, 0) and not the seam's, which leans up to 11 degrees.
void testAShapeInTheBandSlidesOverTheSeamsOfFlatGround() {
    const Heightfield field = flatGround();
    const float tolerance = ShapeSweep::Tolerance(8.0f);
    const float angles[] = {0.0f, 1.5707963f, 0.7853982f, 3.14159265f, 2.3561945f};
    int slides = 0;
    int landings = 0;
    for (int kind = 0; kind < 2; ++kind) {
        for (const float lateral : {0.0f, 0.01f, 0.03f, 0.055f}) {
            ShapeSweep::Caster caster = sphereCaster(glm::vec3(-2.0f + lateral, 0.3f - 0.0057f, -1.1f), 0.3f);
            if (kind == 1) {
                caster.endA -= glm::vec3(0.0f, 0.0f, 0.5f);
                caster.endB += glm::vec3(0.0f, 0.0f, 0.5f);
            }
            for (const float angle : angles) {
                for (const float length : {0.4f, 2.5f}) {
                    const std::string where = std::string(kind == 0 ? "a sphere " : "a capsule ") + std::to_string(lateral * 1000.0f) +
                                              " mm from a seam, heading " + std::to_string(angle) + ", " + std::to_string(length) + " m";
                    const glm::vec3 along = glm::normalize(glm::vec3(std::cos(angle), 0.0f, std::sin(angle))) * length;
                    CHECK_MSG(!ShapeSweep::SweepTerrain(caster, along, field, tolerance).hit, where + ": slides over flat ground");
                    ++slides;
                    for (const float dip : {-0.01f, -0.1f, -1.0f}) {
                        const glm::vec3 into = glm::normalize(glm::vec3(std::cos(angle), dip, std::sin(angle))) * length;
                        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(caster, into, field, tolerance);
                        CHECK_MSG(hit.hit && hit.t < 1.0e-3f, where + ", dipping " + std::to_string(dip) + ": lands on the floor at once");
                        CHECK_MSG(std::fabs(hit.normal.x) < 1.0e-3f && std::fabs(hit.normal.z) < 1.0e-3f && hit.normal.y > 0.9999f,
                                  where + ", dipping " + std::to_string(dip) + ": with the floor's normal and not a seam's");
                        CHECK_MSG(hit.faceContact, where + ": a face contact");
                        CHECK_MSG(hit.iterations >= 1, where + ": counts the oracle evaluations it made");
                        ++landings;
                    }
                }
            }
        }
    }
    CHECK_MSG(slides == 80 && landings == 240, "every case was run");
}

// The same ground with the shape FLOATING 50 microns above it, inside the tolerance (a body carried a hair above what it stands on): touching, and the
// floor's face contact is within reach of the feature, so the seam beside the path is dropped all the same. (Eight motions out of a sweep of 240 such: of
// the rest, 96 are stopped by a seam whose offset leans less than 0.6 degrees, which CollectSphere's own test counts as a face too, so the solver is stopped
// by them alike; they are asserted neither way.)
void testAShapeFloatingWithinTheToleranceSlidesOverTheSeamsToo() {
    const Heightfield field = flatGround();
    const float tolerance = ShapeSweep::Tolerance(8.0f);
    struct Motion {
        float lateral;
        float angle;
    };
    const Motion motions[] = {{0.01f, 3.14159265f}, {0.01f, 2.3561945f}, {0.03f, 0.0f},         {0.03f, 1.5707963f},
                              {0.03f, 0.7853982f},  {0.055f, 3.14159265f}, {0.3f, 1.5707963f}, {0.3f, 0.7853982f}};
    for (const Motion& m : motions) {
        const ShapeSweep::Caster caster = sphereCaster(glm::vec3(-2.0f + m.lateral, 0.3f + 0.00005f, -1.1f), 0.3f);
        const glm::vec3 along = glm::normalize(glm::vec3(std::cos(m.angle), 0.0f, std::sin(m.angle))) * 0.4f;
        CHECK_MSG(!ShapeSweep::SweepTerrain(caster, along, field, tolerance).hit,
                  "a sphere 50 microns above flat ground, " + std::to_string(m.lateral * 1000.0f) + " mm from a seam, slides");
    }
}

// A face contact is a contact from the FRONT of a triangle. A sphere of 5 mm radius resting 7 mm into flat ground has its centre 2 mm BEHIND the floor's
// plane: the floor is no face contact of its, and the foot of a step ahead, whose lower edge it touches from below, is real and not the artefact of one.
// (A bullet, a pea: the band is 12 mm deep, so a radius under 12 mm can have its centre under the surface and still be resting and not overlapping.)
// Where it meets the edge follows from the geometry: the sphere is `r + tolerance` from the edge point (0, 0) when its centre is sqrt((r + tol)^2 - cy^2)
// before it, and not closer than sqrt(r^2 - cy^2).
void testASmallSphereWhoseCentreIsBelowTheGroundMeetsAStep() {
    const float tolerance = ShapeSweep::Tolerance(8.0f);
    for (const float stepHeight : {0.5f, 5.0f}) {
        std::vector<float> heights(64, 0.0f);
        for (uint32_t z = 0; z < 8; ++z) {
            for (uint32_t x = 5; x < 8; ++x) heights[z * 8 + x] = stepHeight;   // the ground rises over the metre from x = 0 to x = 1, then stays
        }
        Heightfield step;
        CHECK(step.Build(8, 8, 4.0f, std::move(heights)));
        struct Ball {
            float radius;
            float centreY;
        };
        // The centre has to be in FRONT of the step's own plane at the edge: under a gentle step's plane (which runs below the floor behind its foot) it would be
        // behind that as well, and nothing is touched from the front.
        const std::vector<Ball> balls = stepHeight < 1.0f ? std::vector<Ball>{Ball{0.005f, -0.002f}, Ball{0.0095f, -0.002f}}
                                                          : std::vector<Ball>{Ball{0.005f, -0.002f}, Ball{0.003f, -0.002f}, Ball{0.005f, -0.004f}, Ball{0.0095f, -0.002f}};
        for (const Ball ball : balls) {
            const float nearest = std::sqrt(ball.radius * ball.radius - ball.centreY * ball.centreY);
            const float farthest = std::sqrt((ball.radius + tolerance) * (ball.radius + tolerance) - ball.centreY * ball.centreY);
            for (const float from : {-1.0f, -0.3f, -0.05f}) {
                for (const float z : {-1.5f, -1.0f}) {
                    const std::string where = "a sphere of " + std::to_string(ball.radius * 1000.0f) + " mm, its centre " + std::to_string(-ball.centreY * 1000.0f) +
                                              " mm under the ground, from x = " + std::to_string(from) + ", at a step " + std::to_string(stepHeight) + " m high";
                    const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(sphereCaster(glm::vec3(from, ball.centreY, z), ball.radius),
                                                                            glm::vec3(2.0f, 0.0f, 0.0f), step, tolerance);
                    CHECK_MSG(hit.hit, where + " meets the foot of the step");
                    if (!hit.hit) continue;
                    const float x = from + 2.0f * hit.t;
                    CHECK_MSG(x <= -nearest + 1.0e-4f && x >= -farthest - 1.0e-4f, where + ": at the edge, " + std::to_string(-x * 1000.0f) + " mm short of it");
                    // From the edge point (0, 0) to the centre.
                    const glm::vec3 toCentre = glm::normalize(glm::vec3(x, ball.centreY, 0.0f));
                    CHECK_MSG(nearVec(hit.normal, toCentre, 2.0e-3f), where + ": from the edge to the centre, below and behind it");
                }
            }
        }
    }
}

// A dropped edge resumes where the FOOT reaches the triangle. A 5 degree ramp (0.0875 over a metre, from x = -1) meets a sphere of radius 0.5 resting 5.7 mm into
// the flat ground before it by its lower edge, 7.6 cm ahead of the centre, while the foot of the sphere on the ramp's plane is 3.3 cm short of the edge: the
// edge is dropped for the floor's face, and the ramp's own face contact begins when the foot is over it, which the solver feels from the first millimetre.
//   * the cast finds it there (not three times as far on, which is where a step of three times the foot's distance would land: 6.6 cm inside the ramp);
//   * a cast that ends 2 mm short of the foot reaching the ramp still touches it at its end (the solver has the ramp's contact there, leaning 0.4 percent
//     but a face by its own test), and says so: a resume is held to the fraction the sweep may reach, and the pose AT the end is asked;
//   * its oracle evaluations are those of all of its attempts, and not the last one's.
void testAGentleRampIsMetWhereTheFootReachesIt() {
    const uint32_t w = 24;
    const uint32_t d = 8;
    std::vector<float> heights(w * d, 0.0f);
    for (uint32_t z = 0; z < d; ++z) {
        for (uint32_t x = 12; x < w; ++x) heights[z * w + x] = 0.0875f;
    }
    Heightfield ramp;
    CHECK(ramp.Build(w, d, 4.0f, std::move(heights)));
    const float tolerance = ShapeSweep::Tolerance(8.0f);
    for (const float radius : {0.5f, 0.4f}) {
        const std::string what = "a sphere of radius " + std::to_string(radius);
        const ShapeSweep::Caster caster = sphereCaster(glm::vec3(-5.0f, radius - 0.0057f, 0.0f), radius);
        const glm::vec3 motion(8.0f, 0.0f, 0.0f);
        const float touching = solverFirstFraction(ramp, caster, motion, [](const Heightfield::Manifold& m) { return meetsTheRamp(m, 0.05f); });
        CHECK_MSG(touching > 0.4f && touching < 0.6f, what + ": the solver meets the ramp");
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(caster, motion, ramp, tolerance);
        CHECK_MSG(hit.hit, what + " meets the ramp");
        if (hit.hit) {
            // The solver keeps a neighbour whose offset leans under 1 percent of its distance as a face (CollectSphere), so it has the ramp's contact up to 1 percent
            // of the radius before the foot is over it; the sweep has it where the foot is over it (5 mm for the first sphere), never earlier and never later.
            const float late = (hit.t - touching) * 8.0f;
            CHECK_MSG(late > -0.002f && late < 0.01f * radius + 0.002f, what + ": where the solver does, " + std::to_string(late * 1000.0f) + " mm late");
            CHECK_MSG(hit.normal.x < -0.05f && hit.normal.x > -0.12f && hit.faceContact, what + ": by the ramp's face, whose normal leans 5 degrees");
            CHECK_MSG(hit.iterations >= 4, what + ": after the attempts the dropped edge cost (" + std::to_string(static_cast<int>(hit.iterations)) + " evaluations)");
            CHECK(hit.converged);
        }

        // The same cast cut to end 2 mm before the foot reaches the ramp.
        const glm::vec3 shorter(hit.t * 8.0f - 0.002f, 0.0f, 0.0f);
        const ShapeSweep::Result atTheEnd = ShapeSweep::SweepTerrain(caster, shorter, ramp, tolerance);
        CHECK_MSG(atTheEnd.hit && atTheEnd.t > 0.9999f && atTheEnd.t <= 1.0f, what + ", cut 2 mm short of it: still touching the ramp at its end, and not past it");
        CHECK_MSG(meetsTheRamp(solverManifoldAt(ramp, caster, shorter, 1.0f), 0.05f), what + ": which the solver agrees with");
        CHECK_MSG(!ShapeSweep::SweepTerrain(caster, glm::vec3(hit.t * 8.0f - 0.15f, 0.0f, 0.0f), ramp, tolerance).hit,
                  what + ", cut 15 cm short: nothing is touched");
    }
}

// Two bumpy grids, each with a sphere that rests on them and moves on, found by sweeping random terrain and keeping the casts in which a wrong resume or a
// wrong place to ask the face rule ends the sweep late. The solver's contact functions along the motion hold each: the cast is no later than the solver being
// 12.5 mm into the ground (the cast must not tunnel), and at the pose it reports the solver has the sphere no deeper than the band (nor early).
void testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt() {
    struct Case {
        const char* name;
        uint32_t width;
        uint32_t depth;
        std::vector<float> heights;
        glm::vec3 centre;
        float radius;
        glm::vec3 motion;
        float restsAt;   // how deep the sphere starts, as the solver sees it, in metres (held)
    };
    const Case cases[] = {
        {"a sphere 11.6 mm into the near side of a rise", 8, 7,
         {
        0.0f, 0.0f, 0.0f, 0.0f, 0.305107474f, 0.119911999f, 0.264386952f, 0.157536551f,
        0.0f, 0.0f, 0.0f, 0.0f, 0.155512214f, 0.37755993f, 0.172899649f, 0.0951070935f,
        0.0f, 0.0f, 0.0f, 0.0f, 0.0838819295f, 0.24596338f, 0.178939715f, 0.298664987f,
        0.0f, 0.0f, 0.0f, 0.0f, 0.174644038f, 0.161898613f, 0.0953149348f, 0.085624963f,
        0.0f, 0.0f, 0.0f, 0.0f, 0.11260213f, 0.0687753782f, 0.145343944f, 0.0981183425f,
        0.0f, 0.0f, 0.0f, 0.0f, 0.122212976f, 0.160059571f, 0.0940837637f, 0.217221692f,
        0.0f, 0.0f, 0.0f, 0.0f, 0.0525708422f, 0.119010612f, 0.159615576f, 0.350451171f,
         },
         glm::vec3(-1.50786424f, 0.114187762f, -1.56084394f), 0.125787765f, glm::vec3(0.908591866f, 0.0f, -1.53647292f), 0.0116f},
        {"a sphere touching bumpy ground exactly", 7, 7,
         {
        0.228464395f, -0.0642920136f, 0.211073011f, -0.130363882f, -0.2338126f, -0.202062845f, -0.21082294f, 0.067022413f,
        0.098469317f, 0.172242463f, 0.0439956784f, -0.123636842f, -0.172878265f, 0.0549276173f, 0.0889445543f, -0.0208275318f,
        0.0364114344f, -0.168510616f, -0.195826858f, -0.202809602f, 0.0853336751f, 0.101303011f, 0.129013568f, -0.237311125f,
        0.161759973f, -0.0989146233f, 0.0922496319f, 0.244203329f, -0.154038161f, -0.157989085f, -0.0431320667f, -0.183848053f,
        -0.0133134425f, 0.133369416f, 0.122885138f, -0.139515013f, 0.211746544f, -0.110289812f, -0.0492269993f, -0.218795478f,
        0.208539128f, 0.000751078129f, 0.22525081f, 0.215408325f, -0.172366291f, 0.167451322f, 0.198887557f, -0.0934588015f,
        0.00983294845f,
         },
         glm::vec3(0.346664011f, 0.468494773f, -1.08699322f), 0.562960267f, glm::vec3(1.07921398f, 0.0f, 2.20030808f), 0.0f},
    };
    const float tolerance = ShapeSweep::Tolerance(8.0f);
    for (const Case& c : cases) {
        const std::string what = c.name;
        Heightfield field;
        CHECK(field.Build(c.width, c.depth, 4.0f, c.heights));
        const ShapeSweep::Caster caster = sphereCaster(c.centre, c.radius);
        CHECK_CLOSE(solverDeepestAt(field, caster, c.motion, 0.0f), c.restsAt, 2.0e-4f);
        const float deep = solverFirstFraction(field, caster, c.motion, [](const Heightfield::Manifold& m) {
            for (int i = 0; i < m.count; ++i) {
                if (m.points[i].penetration > 0.0125f) return true;
            }
            return false;
        });
        CHECK_MSG(deep > 0.0f, what + ": the solver is 12.5 mm into the ground before the end of the motion");
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(caster, c.motion, field, tolerance);
        CHECK_MSG(hit.hit, what + ": is stopped");
        if (hit.hit) {
            CHECK_MSG(hit.t <= deep + 2.0e-3f, what + ": no later than the solver is 12.5 mm in (" + std::to_string(hit.t) + " against " + std::to_string(deep) + ")");
            CHECK_MSG(solverDeepestAt(field, caster, c.motion, hit.t) <= 0.0125f + 2.0f * tolerance, what + ": and at the pose it reports, no deeper than the band");
        }
    }
}

// The terrain's face contact for a feature that is ON the triangle: a box corner that lands head-on (testACornerThatLandsHeadOnIsAHit) is a face contact
// whatever noise its offset has, and a sphere of half a millimetre dropped on a ridge's crest is not: its normal is the direction from the crest to its
// centre, which is up, and not the slope's.
void testASphereOfHalfAMillimetreOnACrestHasTheCrestsDirection() {
    std::vector<float> heights(64, 0.0f);
    for (uint32_t z = 0; z < 8; ++z) heights[z * 8 + 4] = 0.3f;   // a ridge along z at x = 0
    Heightfield ridge;
    CHECK(ridge.Build(8, 8, 4.0f, std::move(heights)));
    const float tolerance = ShapeSweep::Tolerance(8.0f);
    for (const float z : {-1.5f, 0.5f}) {
        const ShapeSweep::Result hit = ShapeSweep::SweepTerrain(sphereCaster(glm::vec3(0.0f, 0.5f, z), 0.0005f), glm::vec3(0.0f, -1.0f, 0.0f), ridge, tolerance);
        CHECK_MSG(hit.hit && std::fabs(hit.t - (0.5f - 0.3f - 0.0005f)) < 0.0005f, "a bead dropped on the crest lands on it");
        CHECK_MSG(hit.normal.y > 0.9999f && std::fabs(hit.normal.x) < 1.0e-3f, "and the crest's direction is up, not a slope's lean");
        CHECK_MSG(!hit.faceContact, "an edge contact, the crest being no face");
    }
}

// ---- The normal, and the edge of the band -------------------------------------------------------------

// ShapeSweep::UnitNormal, each branch with the number that takes it: an ordinary normal comes back bit for bit (no cast against an ordinary placement changes
// by a bit), a normal that is far from unit is restored, and one with no length to restore is up.
void testUnitNormalKeepsOrdinaryNormalsAndRestoresTheRest() {
    Lcg rng(77);
    int different = 0;
    for (int i = 0; i < 400; ++i) {
        const glm::vec3 raw = rng.vec3(-1.0, 1.0, -1.0, 1.0, -1.0, 1.0);
        if (glm::dot(raw, raw) < 0.01f) continue;
        const glm::vec3 unit = glm::normalize(raw);
        CHECK_MSG(sameBits(ShapeSweep::UnitNormal(unit), unit), "a normal that is a few ulps from unit comes back as it is");
        const glm::vec3 divided = unit / std::sqrt(glm::dot(unit, unit));
        if (!sameBits(divided, unit)) ++different;
    }
    CHECK_MSG(different > 20, "(and dividing it by its length would have moved bits, so that the line above holds something)");

    const glm::vec3 shorter = ShapeSweep::UnitNormal(glm::vec3(0.95f, 0.0f, 0.0f));
    CHECK_MSG(sameBits(shorter, glm::vec3(1.0f, 0.0f, 0.0f)), "0.95 long is stretched to 1");
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(0.0f, 2.0f, 0.0f)), glm::vec3(0.0f, 1.0f, 0.0f)), "2 long is shrunk to 1");
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(1.00001f, 0.0f, 0.0f)), glm::vec3(1.0f, 0.0f, 0.0f)), "just outside the 1e-5 band of the squared length is divided");
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(1.000004f, 0.0f, 0.0f)), glm::vec3(1.000004f, 0.0f, 0.0f)), "and just inside it is left");
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(1.0e-5f, 0.0f, 0.0f)), glm::vec3(1.0f, 0.0f, 0.0f)), "10 micrometres long still has a direction");
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(0.0f)), up), "no length: up");
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(1.0e-7f, 0.0f, 0.0f)), up), "a tenth of a micrometre has no direction left to restore: up");
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f)), up), "not a number: up");
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(std::numeric_limits<float>::infinity(), 0.0f, 0.0f)), up), "infinite: up");
    CHECK_MSG(sameBits(ShapeSweep::UnitNormal(glm::vec3(1.0e30f, 0.0f, 0.0f)), up), "so long that its square overflows: up");
}

// The band is `depth > initialOverlapDepth`: a start exactly that deep is resting and not an overlap. The depth to ask is the one the engine measures, got by
// a cast with a band of 0; then the same cast with the band set to that very float must sweep.
void testAnOverlapExactlyAsDeepAsTheBandIsResting() {
    entt::registry registry;
    makeBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    for (const float bury : {0.0037f, 0.0091f}) {
        const PhysicsShape ball = sphere(glm::vec3(0.0f, 0.5f - bury, 0.0f), 0.5f);
        ShapeCastOptions measuring;
        measuring.initialOverlapDepth = 0.0f;
        const ShapeCastHit overlap = PhysicsSystem::ShapeCast(registry, ball, glm::vec3(0.0f, 1.0f, 0.0f), QueryFilter{}, measuring);
        CHECK_MSG(overlap.hit && overlap.startsOverlapping && overlap.penetration > 0.0f, "a band of nothing makes every start an overlap");
        ShapeCastOptions exactly;
        exactly.initialOverlapDepth = overlap.penetration;
        const ShapeCastHit resting = PhysicsSystem::ShapeCast(registry, ball, glm::vec3(0.0f, 1.0f, 0.0f), QueryFilter{}, exactly);
        CHECK_MSG(!resting.hit, "a start exactly as deep as the band, moving away, is resting and finds nothing");
        const ShapeCastHit into = PhysicsSystem::ShapeCast(registry, ball, glm::vec3(0.0f, -1.0f, 0.0f), QueryFilter{}, exactly);
        CHECK_MSG(into.hit && !into.startsOverlapping, "and moving into the floor it is a hit at distance 0 and not an overlap");
    }
}

static void runTests() {
    testSphereCastClosedForms();
    testTouchingGrazingAndSeparatingAreNotHits();
    testInitialOverlapIsReportedAtZeroOrSkipped();
    testShapeCastAllIsSortedOnceEachAndHonoursFilters();
    testEqualFractionsGoToTheColliderGatheredFirst();
    testARejectedHitContinuesToTheNextHit();
    testAPlaneLockedPlatformerCharacterCast();
    testNothingTunnelsThroughAThinWall();
    testACastAtFiveHundredMetresStillConverges();
    testSweepAgainstTerrainThroughTheRegistry();
    testSweepAgainstTerrain();
    testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne();
    testTheContactPointIsOnTheTargetsSurfaceWhateverTheTolerance();
    testAFlatBoxIsNotCastAtAHullPiece();
    testTheGapOfACapsuleIsTheDistanceAtThePoseItReports();
    testATerrainUnderATransformIsSweptInItsOwnSpace();
    testTheTerrainToleranceFollowsTheGridsScale();
    testACapsuleAndABoxOverATransformedTerrainAreSweptInItsOwnSpaceToo();
    testArithmeticThatOverflowsOrVanishesIsRefused();
    testManyTerrainDescriptorsDoNotInvalidateACastInFlight();
    testACastIsAReadAndLeavesTheWorldBitIdentical();
    testCastsAreReproducibleAndRejectBadInput();
    testASettledBodyIsAtRestNotInsideWhatItStandsOn();
    testALoadedBodyRestsDeeperThanTheBandAndTheOptionMovesIt();
    testTheRestingBandEndsWhereItSays();
    testTheRestingBandFollowsTheScenesSettings();
    testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt();
    testAHitIsNotLostToAPairThatEndedWithoutOne();
    testAxisOverlapIsAValidSeparationWherePointDepthIsNot();
    testTheAdvanceBisectsBackWhenAnOracleOverestimates();
    testAResultCarriesTheOraclesPoseAtTheFractionItReports();
    testAnOracleThatBreaksItsContractDoesNotMakeAHit();
    testMaxFractionStopsASweepAndATouchAtItCounts();
    testACapsuleLyingAlongAFaceHasTheFacesNormal();
    testTheSolversCapsuleBoxGapIsTooLargeForALongCapsule();
    testASegmentThroughASolidIsReportedWithTheWayOut();
    testTheContactOnARoundTargetIsItsOwnSurfaceEvenWhenDeep();
    testEveryKindOfTargetReportsAnInitialOverlap();
    testAConcaveHullIsCastAsTheDecompositionTheSolverCollides();
    testAMirroredHullIsCastAsItsMirrorImage();
    testAShapeRestingInTheBandMeetsACrease();
    testACornerThatLandsHeadOnIsAHit();
    testANormalIsAUnitVectorEvenForACollapsedPlacement();
    testAShapeInTheBandSlidesOverTheSeamsOfFlatGround();
    testAShapeFloatingWithinTheToleranceSlidesOverTheSeamsToo();
    testASmallSphereWhoseCentreIsBelowTheGroundMeetsAStep();
    testAGentleRampIsMetWhereTheFootReachesIt();
    testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt();
    testASphereOfHalfAMillimetreOnACrestHasTheCrestsDirection();
    testUnitNormalKeepsOrdinaryNormalsAndRestoresTheRest();
    testAnOverlapExactlyAsDeepAsTheBandIsResting();
    testCastAgreesWithOraclesOnACorpus();
    testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids();

    for (const std::string& path : g_tempFiles) std::remove(path.c_str());
}

TEST_MAIN("test_shapecast", 25000)
