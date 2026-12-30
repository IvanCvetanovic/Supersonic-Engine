// THE STRATEGY CAMERA AND THE TERRAIN PICK (HS19: core/TerrainPick.hpp, core/StrategyCamera.hpp, core/StrategyCameraSystem.hpp). No window and no device.
//
// The pick is held three ways: hits worked out by hand on a pinned grid, a brute force over every triangle of a grid made here (which shares no code with the pick), and
// PhysicsSystem::Raycast on the same world, which the pick is the terrain-only twin of.

#include "HeightmapTestFiles.hpp"
#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/Heightfield.hpp"
#include "core/Input.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/Raycast.hpp"
#include "core/StateHash.hpp"
#include "core/StrategyCamera.hpp"
#include "core/StrategyCameraSystem.hpp"
#include "core/TerrainPick.hpp"
#include "core/TransformSystem.hpp"
#include "core/ViewportInfo.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sc = Supersonic::StrategyCamera;

namespace {

float gap(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b); }

fs::path scratchFolder() {
    const fs::path folder = fs::temp_directory_path() / "supersonic_test_strategycamera";
    std::error_code ignored;
    fs::create_directories(folder, ignored);
    return folder;
}

// A terrain whose heights are exactly the numbers given: a raw file read at a height scale of 65535, so sample n is n units high.
struct Grid {
    uint32_t width{0};
    uint32_t depth{0};
    std::vector<uint16_t> samples;   // row-major, z outer
    std::string path;

    float height(uint32_t x, uint32_t z) const { return static_cast<float>(samples[z * width + x]); }
    // The vertex (x, z) in the grid's own space: the middle of the grid is at the origin, as the mesh is built.
    glm::vec3 vertex(uint32_t x, uint32_t z) const {
        return {static_cast<float>(x) - static_cast<float>(width) * 0.5f, height(x, z), static_cast<float>(z) - static_cast<float>(depth) * 0.5f};
    }
};

template <typename F>
Grid makeGrid(const std::string& name, uint32_t width, uint32_t depth, F sample) {
    Grid grid;
    grid.width = width;
    grid.depth = depth;
    for (uint32_t z = 0; z < depth; ++z) {
        for (uint32_t x = 0; x < width; ++x) grid.samples.push_back(static_cast<uint16_t>(sample(x, z)));
    }
    const fs::path file = scratchFolder() / name;
    CHECK_MSG(heightmapfiles::writeBytes(file, heightmapfiles::rawBytes16(grid.samples)), "the raw terrain file is written");
    grid.path = file.generic_string();
    return grid;
}

entt::entity addTerrain(entt::registry& registry, const Grid& grid, const glm::vec3& position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    auto& terrain = registry.emplace<HeightfieldColliderComponent>(entity);
    terrain.sourcePath = grid.path;
    terrain.width = grid.width;
    terrain.depth = grid.depth;
    terrain.heightScale = 65535.0f;
    return entity;
}

// A ridge across x: heights 0 0 0 0 5 0 0 2 along x (the same in every row), so column 4 (local x 0) is 5 high and the last (local x 3) is 2.
const Grid& ridge() {
    static const uint16_t kRow[8] = {0, 0, 0, 0, 5, 0, 0, 2};
    static const Grid grid = makeGrid("ridge.r16", 8, 8, [](uint32_t x, uint32_t) { return kRow[x]; });
    return grid;
}

// Heights 0..6 that no two neighbours share a plane with in general: the seeded rays' ground.
const Grid& rough() {
    static const Grid grid = [] {
        std::mt19937 random(12345u);
        return makeGrid("rough.r16", 9, 7, [&](uint32_t, uint32_t) { return random() % 7u; });
    }();
    return grid;
}

Ray rayOf(const glm::vec3& origin, const glm::vec3& direction) { return Ray{origin, direction}; }

// ---- the oracle: every triangle of the grid, placed in the world, tested in doubles --------------------------------------------------------------------------

bool hitsTriangle(const glm::dvec3& origin, const glm::dvec3& direction, const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c, double& t) {
    const glm::dvec3 e1 = b - a, e2 = c - a, p = glm::cross(direction, e2);
    const double det = glm::dot(e1, p);
    if (std::fabs(det) < 1e-12) return false;
    const glm::dvec3 s = origin - a;
    const double u = glm::dot(s, p) / det;
    if (u < 0.0 || u > 1.0) return false;
    const glm::dvec3 q = glm::cross(s, e1);
    const double v = glm::dot(direction, q) / det;
    if (v < 0.0 || u + v > 1.0) return false;
    t = glm::dot(e2, q) / det;
    return t >= 0.0;
}

// The nearest distance along the ray to any triangle of the grid placed by `world`, or a negative number.
double bruteForce(const Grid& grid, const glm::mat4& world, const Ray& ray, double maxDistance) {
    const glm::dvec3 origin(ray.origin);
    const glm::dvec3 direction = glm::normalize(glm::dvec3(ray.direction));
    double nearest = -1.0;
    const auto place = [&](uint32_t x, uint32_t z) { return glm::dvec3(glm::vec3(world * glm::vec4(grid.vertex(x, z), 1.0f))); };
    for (uint32_t z = 0; z + 1 < grid.depth; ++z) {
        for (uint32_t x = 0; x + 1 < grid.width; ++x) {
            const glm::dvec3 tl = place(x, z), tr = place(x + 1, z), bl = place(x, z + 1), br = place(x + 1, z + 1);
            double t = 0.0;
            if (hitsTriangle(origin, direction, tl, bl, tr, t) && t <= maxDistance && (nearest < 0.0 || t < nearest)) nearest = t;
            if (hitsTriangle(origin, direction, tr, bl, br, t) && t <= maxDistance && (nearest < 0.0 || t < nearest)) nearest = t;
        }
    }
    return nearest;
}

// ---- the pick -------------------------------------------------------------------------------------------------------------------------------------------------

void testHandWorkedHits() {
    entt::registry registry;
    const entt::entity terrain = addTerrain(registry, ridge());
    // Straight down at x -0.75: a quarter of the way up the rising face from local x -1 to 0, so 1.25 high.
    const auto down = TerrainPick::Raycast(registry, rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), 100.0f);
    CHECK(down.has_value());
    if (down) {
        CHECK_MSG(gap(down->point, {-0.75f, 1.25f, 0.5f}) < 1e-5f, "a vertical ray on the rising face");
        CHECK(std::fabs(down->distance - 8.75f) < 1e-5f);
        CHECK(down->terrain == terrain);
        CHECK_MSG(down->normal.y > 0.0f && down->normal.x < 0.0f && std::fabs(down->normal.z) < 1e-6f, "the face's normal leans toward -x");
    }
    // Level, along +x at height 2: it meets the rising face where the face is 2 high, at x -0.6.
    const auto level = TerrainPick::Raycast(registry, rayOf({-6.0f, 2.0f, 0.3f}, {1.0f, 0.0f, 0.0f}), 100.0f);
    CHECK(level.has_value());
    if (level) CHECK_MSG(gap(level->point, {-0.6f, 2.0f, 0.3f}) < 1e-5f, "a level ray stops at the ridge");
    // Steep enough to clear the ridge (6 above it) and hit the far slope: h = 2x - 4 on x in [2, 3] and y = 6 - 2x meet at x 2.5.
    const auto behind = TerrainPick::Raycast(registry, rayOf({-4.0f, 14.0f, 0.3f}, {1.0f, -2.0f, 0.0f}), 100.0f);
    CHECK(behind.has_value());
    if (behind) {
        CHECK_MSG(gap(behind->point, {2.5f, 1.0f, 0.3f}) < 1e-4f, "over the ridge and into the far slope");
        CHECK(std::fabs(behind->distance - 6.5f * std::sqrt(5.0f)) < 1e-4f);
    }
    // The direction's length is nothing to it, and a ray too short stops short.
    const auto long_ = TerrainPick::Raycast(registry, rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, -40.0f, 0.0f}), 100.0f);
    CHECK(long_ && std::fabs(long_->distance - 8.75f) < 1e-5f);
    CHECK(!TerrainPick::Raycast(registry, rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), 8.7f));
    CHECK(TerrainPick::Raycast(registry, rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), 8.8f).has_value());
    CHECK(TerrainPick::Raycast(registry, rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), std::numeric_limits<float>::infinity()).has_value());
    // Away from the ground, past the footprint, and nonsense: nothing.
    CHECK(!TerrainPick::Raycast(registry, rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, 1.0f, 0.0f}), 100.0f));
    CHECK(!TerrainPick::Raycast(registry, rayOf({20.0f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), 100.0f));
    CHECK(!TerrainPick::Raycast(registry, rayOf({0.0f, 10.0f, 0.5f}, {0.0f, 0.0f, 0.0f}), 100.0f));
    CHECK(!TerrainPick::Raycast(registry, rayOf({0.0f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), 0.0f));
    CHECK(!TerrainPick::Raycast(registry, rayOf({0.0f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), std::numeric_limits<float>::quiet_NaN()));
    CHECK(!TerrainPick::Raycast(registry, rayOf({std::numeric_limits<float>::quiet_NaN(), 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), 100.0f));
    CHECK(!TerrainPick::Raycast(registry, rayOf({0.0f, 10.0f, 0.5f}, {0.0f, -std::numeric_limits<float>::infinity(), 0.0f}), 100.0f));
}

// A ray that comes in at the FAR edge of a grid (+x or +z), placed exactly on it: a march that measures its first step from the entry point rather than from the cell it
// starts in leaves that cell at once, falls a step behind along x, and never tests the cell the ray really crosses. A 4 x 4 grid (x and z -2..1) with one vertex, grid (3, 2),
// raised to 10: the ray starts on the far x edge, level at height 2, and meets the raised triangle of cell (2, 1) at local (0.7, 2, -0.5).
void testAPickComingInAtTheFarEdge() {
    static const Grid spike = makeGrid("spike.r16", 4, 4, [](uint32_t x, uint32_t z) { return x == 3 && z == 2 ? 10u : 0u; });
    entt::registry registry;
    addTerrain(registry, spike);
    const Ray ray = rayOf({1.0f, 2.0f, -1.1f}, {-1.0f, 0.0f, 2.0f});
    const auto picked = TerrainPick::Raycast(registry, ray, 100.0f);
    CHECK_MSG(picked.has_value(), "the raised cell is in the way");
    if (picked) {
        CHECK(gap(picked->point, {0.7f, 2.0f, -0.5f}) < 1e-5f);
        CHECK(std::fabs(picked->distance - 0.3f * std::sqrt(5.0f)) < 1e-5f);
    }
    CHECK_MSG(std::fabs(bruteForce(spike, glm::mat4(1.0f), ray, 100.0) - 0.3 * std::sqrt(5.0)) < 1e-5, "CONTROL: the brute force agrees with the hand-worked distance");
    Heightfield field;
    std::vector<float> heights;
    for (const uint16_t sample : spike.samples) heights.push_back(static_cast<float>(sample));
    CHECK(field.Build(spike.width, spike.depth, 4.0f, std::move(heights)));
    float distance = 0.0f;
    glm::vec3 normal(0.0f);
    CHECK_MSG(!field.Raycast(ray.origin, glm::normalize(ray.direction), 100.0f, distance, normal),
              "CONTROL: the march the queries use misses this ray; if it is fixed, TerrainPick needs no march of its own (queue, HS19)");
}

// Seeded rays over one placed field: the pick against the brute force over every triangle and against PhysicsSystem::Raycast.
void differential(entt::registry& registry, entt::entity terrain, const std::string& what) {
    const Grid& grid = rough();
    const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, terrain);
    // The same ground with one height raised: the control's world. A pick that agreed with it would agree with anything.
    Grid raised = grid;
    raised.samples[3 * grid.width + 4] = static_cast<uint16_t>(raised.samples[3 * grid.width + 4] + 3);

    std::mt19937 random(99u);
    const auto between = [&](float low, float high) { return low + (high - low) * static_cast<float>(random() % 100000u) / 100000.0f; };
    int hits = 0, misses = 0, disagreeOracle = 0, differs = 0, controlDiffers = 0;
    for (int i = 0; i < 600; ++i) {
        // z, y, x, one draw a statement: GCC's order (tools/draw_order.py).
        const float lz = between(-6.0f, 6.0f);
        const float ly = between(0.5f, 14.0f);
        const float lx = between(-6.0f, 6.0f);
        const glm::vec3 local(lx, ly, lz);
        const float az = between(-3.5f, 3.5f);
        const float ay = between(-1.0f, 6.0f);
        const float ax = between(-4.5f, 4.5f);
        const glm::vec3 aim(ax, ay, az);
        const glm::vec3 origin(world * glm::vec4(local, 1.0f));
        glm::vec3 direction = glm::vec3(world * glm::vec4(aim, 1.0f)) - origin;
        if (i % 7 == 0) direction = -direction;   // away from the ground, mostly
        const Ray ray = rayOf(origin, direction);
        const float range = 200.0f;

        const auto picked = TerrainPick::Raycast(registry, ray, range);
        const double expected = bruteForce(grid, world, ray, range);
        const PhysicsSystem::RayHit queried = PhysicsSystem::Raycast(registry, ray.origin, ray.direction, range, QueryFilter{});
        picked ? ++hits : ++misses;
        if (picked.has_value() != (expected >= 0.0) || (picked && std::fabs(picked->distance - expected) > 2e-3 * std::max(1.0, expected))) ++disagreeOracle;
        // PhysicsSystem::Raycast marches the same grids in floats and, at a far edge, a step behind (testAPickComingInAtTheFarEdge), so it agrees on all but a few rays.
        const bool same = picked.has_value() == queried.hit && (!picked || (std::fabs(picked->distance - queried.distance) <= 1e-5f * std::max(1.0f, queried.distance) &&
                                                                              gap(picked->normal, queried.normal) <= 1e-5f));
        if (!same) ++differs;
        const double other = bruteForce(raised, world, ray, range);
        if (picked.has_value() != (other >= 0.0) || (picked && std::fabs(picked->distance - other) > 2e-3 * std::max(1.0, other))) ++controlDiffers;
    }
    CHECK_MSG(disagreeOracle == 0, what + ": the pick and the brute force disagree on " + std::to_string(disagreeOracle) + " of 600 rays");
    CHECK_MSG(differs < 60, what + ": the pick and PhysicsSystem::Raycast differ on " + std::to_string(differs) + " of 600 rays");
    CHECK_MSG(hits > 200 && misses > 40, what + ": the rays both hit and miss (" + std::to_string(hits) + " hit, " + std::to_string(misses) + " missed)");
    CHECK_MSG(controlDiffers > 0, what + ": CONTROL: a ground with one height raised is told apart");
}

void testAgainstBruteForceAndTheQueries() {
    {
        entt::registry registry;
        differential(registry, addTerrain(registry, rough()), "placed at the origin");
    }
    {
        entt::registry registry;
        const entt::entity terrain = addTerrain(registry, rough(), {3.0f, 1.0f, -2.0f});
        auto& transform = registry.get<TransformComponent>(terrain);
        transform.rotation.y = 37.0f;
        transform.scale = glm::vec3(1.7f);
        differential(registry, terrain, "moved, turned and scaled");
    }
    {
        entt::registry registry;
        const entt::entity parent = registry.create();
        registry.emplace<TransformComponent>(parent).position = {5.0f, 2.0f, 5.0f};
        registry.get<TransformComponent>(parent).rotation.y = 90.0f;
        const entt::entity terrain = addTerrain(registry, rough(), {1.0f, 0.5f, 0.0f});
        registry.emplace<HierarchyComponent>(terrain).parent = parent;
        TransformSystem::UpdateWorldTransforms(registry);
        differential(registry, terrain, "under a parent");
    }
}

void testOnlyTerrainIsPicked() {
    entt::registry registry;
    addTerrain(registry, ridge());
    const entt::entity crate = registry.create();
    registry.emplace<TransformComponent>(crate).position = {-0.75f, 5.0f, 0.5f};
    registry.emplace<BoxColliderComponent>(crate);
    const Ray ray = rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f});
    const PhysicsSystem::RayHit queried = PhysicsSystem::Raycast(registry, ray.origin, ray.direction, 100.0f, QueryFilter{});
    CHECK_MSG(queried.hit && queried.entity == crate, "CONTROL: the queries meet the crate first");
    const auto picked = TerrainPick::Raycast(registry, ray, 100.0f);
    CHECK_MSG(picked && std::fabs(picked->distance - 8.75f) < 1e-5f, "the pick goes through everything that is not terrain");
}

void testWhatThePickSkips() {
    entt::registry registry;
    const entt::entity terrain = addTerrain(registry, ridge());
    const Ray ray = rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f});
    const auto seen = [&](const QueryFilter& filter = {}) { return TerrainPick::Raycast(registry, ray, 100.0f, filter).has_value(); };
    CHECK_MSG(seen(), "CONTROL: the field is there to see");

    Activation::SetActive(registry, terrain, false);
    CHECK_MSG(!seen(), "a switched off terrain is not ground");
    Activation::SetActive(registry, terrain, true);
    CHECK(seen());

    auto& collider = registry.get<HeightfieldColliderComponent>(terrain);
    collider.isTrigger = true;
    CHECK_MSG(!seen(), "a trigger is not ground");
    CHECK_MSG(seen(QueryFilter{.includeTriggers = true}), "unless triggers are asked for");
    collider.isTrigger = false;

    collider.layer = 1u << 3;
    CHECK_MSG(!seen(QueryFilter{.layerMask = 1u << 4}), "a layer the filter does not ask for");
    CHECK(seen(QueryFilter{.layerMask = 1u << 3}));
    collider.collidesWith = 1u << 5;
    CHECK_MSG(!seen(QueryFilter{.moverLayer = 1u << 6}), "a terrain that does not collide with the mover's layer");
    CHECK(seen(QueryFilter{.moverLayer = 1u << 5}));
    CHECK_MSG(!seen(QueryFilter{.ignore = terrain}), "an ignored terrain");

    registry.emplace<BoxColliderComponent>(terrain);
    CHECK_MSG(!seen(), "an entity that also has a box is a box to the queries, so it is no terrain here");
    registry.remove<BoxColliderComponent>(terrain);
    CHECK(seen());

    registry.remove<TransformComponent>(terrain);
    CHECK_MSG(!seen(), "no transform, no place");
    registry.emplace<TransformComponent>(terrain);
    collider.sourcePath = (scratchFolder() / "not_there.r16").generic_string();
    CHECK_MSG(!seen(), "a terrain that cannot be built is no ground");
}

void testGroundPoint() {
    entt::registry registry;
    const entt::entity terrain = addTerrain(registry, ridge());
    const auto onTerrain = TerrainPick::GroundPoint(registry, rayOf({-0.75f, 10.0f, 0.5f}, {0.0f, -1.0f, 0.0f}), 0.0f);
    CHECK_MSG(onTerrain && onTerrain->terrain == terrain && std::fabs(onTerrain->point.y - 1.25f) < 1e-5f, "the terrain wins over the plane");
    // Past the footprint: the plane.
    const auto beside = TerrainPick::GroundPoint(registry, rayOf({10.0f, 10.0f, 0.0f}, {1.0f, -1.0f, 0.0f}), 1.0f);
    CHECK_MSG(beside && beside->terrain == entt::null, "past the edge it is the plane");
    if (beside) {
        CHECK(gap(beside->point, {19.0f, 1.0f, 0.0f}) < 1e-5f);
        CHECK(std::fabs(beside->distance - 9.0f * std::sqrt(2.0f)) < 1e-4f);
        CHECK(beside->normal == glm::vec3(0.0f, 1.0f, 0.0f));
    }
    CHECK_MSG(!TerrainPick::GroundPoint(registry, rayOf({10.0f, 10.0f, 0.0f}, {1.0f, 1.0f, 0.0f}), 1.0f), "a ray going up meets no plane");
    CHECK_MSG(!TerrainPick::GroundPoint(registry, rayOf({10.0f, 10.0f, 0.0f}, {1.0f, 0.0f, 0.0f}), 1.0f), "nor one running level");
    CHECK_MSG(!TerrainPick::GroundPoint(registry, rayOf({10.0f, 0.0f, 0.0f}, {1.0f, -1.0f, 0.0f}), 1.0f), "nor one that starts under it");
    CHECK_MSG(!TerrainPick::GroundPoint(registry, rayOf({10.0f, 10.0f, 0.0f}, {0.0f, -1.0f, 0.0f}), 1.0f, 8.0f), "nor one that stops short of it");
    CHECK(TerrainPick::GroundPoint(registry, rayOf({10.0f, 10.0f, 0.0f}, {0.0f, -1.0f, 0.0f}), 1.0f, 9.5f).has_value());
}

void testHeightUnder() {
    entt::registry registry;
    addTerrain(registry, ridge());
    CHECK(!TerrainPick::HeightUnder(registry, 30.0f, 0.0f));
    const auto low = TerrainPick::HeightUnder(registry, -0.75f, 0.5f);
    CHECK(low && std::fabs(*low - 1.25f) < 1e-4f);
    const auto top = TerrainPick::HeightUnder(registry, 0.0f, -4.0f);
    CHECK_MSG(top && std::fabs(*top - 5.0f) < 1e-4f, "the ridge itself, on the grid's edge");
    // A second field above part of the first: the higher of the two.
    const entt::entity shelf = addTerrain(registry, ridge(), {0.0f, 20.0f, 0.0f});
    const auto high = TerrainPick::HeightUnder(registry, -0.75f, 0.5f);
    CHECK_MSG(high && std::fabs(*high - 21.25f) < 1e-4f, "the higher terrain");
    Activation::SetActive(registry, shelf, false);
    const auto again = TerrainPick::HeightUnder(registry, -0.75f, 0.5f);
    CHECK(again && std::fabs(*again - 1.25f) < 1e-4f);
    // Scaled and moved: heights scale with it.
    entt::registry other;
    const entt::entity big = addTerrain(other, ridge(), {0.0f, -3.0f, 0.0f});
    other.get<TransformComponent>(big).scale = glm::vec3(2.0f);
    const auto doubled = TerrainPick::HeightUnder(other, -1.5f, 1.0f);
    CHECK_MSG(doubled && std::fabs(*doubled - (-3.0f + 2.5f)) < 1e-4f, "one scale, the largest, on every axis");
}

// A grid coordinate is the local x plus half the width: in floats an x a rounding short of a grid line lands ON the line, which names the next cell, where the ray is not.
// Straight down, and leaning along one axis only, so that nothing walks out of that wrong cell.
void testARoundingShortOfAGridLine() {
    for (const uint32_t width : {33u, 64u, 65u, 1025u}) {
        Heightfield alongX, alongZ;
        CHECK(alongX.Build(width, 4, 4.0f, std::vector<float>(static_cast<size_t>(width) * 4u, 2.0f)));
        CHECK(alongZ.Build(4, width, 4.0f, std::vector<float>(static_cast<size_t>(width) * 4u, 2.0f)));
        int rays = 0, missed = 0;
        const auto hits = [&](const Heightfield& field, const glm::vec3& origin, const glm::vec3& direction, float expected) {
            float distance = 0.0f;
            glm::vec3 normal(0.0f);
            ++rays;
            if (!field.RaycastExact(origin, direction, 100.0f, distance, normal) || std::fabs(distance - expected) > 1e-4f) ++missed;
        };
        const glm::vec3 lean = glm::normalize(glm::vec3(0.0f, -1.0f, 1.0f));
        const glm::vec3 leanX(lean.z, lean.y, lean.x);
        for (uint32_t k = 1; k + 1 < width; ++k) {
            const float line = static_cast<float>(k) - static_cast<float>(width) * 0.5f;
            for (const float at : {std::nextafter(line, -1e9f), line, std::nextafter(line, 1e9f)}) {
                hits(alongX, {at, 10.0f, -0.5f}, {0.0f, -1.0f, 0.0f}, 8.0f);
                hits(alongZ, {-0.5f, 10.0f, at}, {0.0f, -1.0f, 0.0f}, 8.0f);
            }
        }
        // Falling from 2.5 up at 45 degrees along the other axis: down to the ground within the four-vertex side.
        const float below = std::nextafter(static_cast<float>(width / 2) - static_cast<float>(width) * 0.5f, -1e9f);
        hits(alongX, {below, 2.5f, -1.5f}, lean, 0.5f * std::sqrt(2.0f));
        hits(alongZ, {-1.5f, 2.5f, below}, leanX, 0.5f * std::sqrt(2.0f));
        CHECK_MSG(missed == 0, "width " + std::to_string(width) + ": " + std::to_string(missed) + " of " + std::to_string(rays) + " rays beside a grid line miss flat ground");
    }

    // The same through the picker, at the figures a camera or a minimap would hand it: cos 90 degrees, and one float below a line.
    const Grid flat65 = makeGrid("flat65.r16", 65, 65, [](uint32_t, uint32_t) { return 2u; });
    const Grid flat64 = makeGrid("flat64.r16", 64, 64, [](uint32_t, uint32_t) { return 2u; });
    entt::registry odd, even;
    addTerrain(odd, flat65);
    addTerrain(even, flat64);
    for (const float x : {-0.50000006f, -10.500001f}) {
        const auto height = TerrainPick::HeightUnder(odd, x, 0.25f);
        CHECK_MSG(height && std::fabs(*height - 2.0f) < 1e-4f, "65 wide: no ground under x = " + std::to_string(x));
    }
    for (const float x : {-4.37e-8f, -1e-7f, -1e-9f, -5e-7f, 7.9999995f}) {
        const auto height = TerrainPick::HeightUnder(even, x, 0.25f);
        CHECK_MSG(height && std::fabs(*height - 2.0f) < 1e-4f, "64 wide: no ground under x = " + std::to_string(x));
    }
}

// Rays aimed at the grid's vertices, where six triangles meet and the cells are chosen by a rounding: the march against every triangle tested in doubles, with no tolerance
// (what the ray certainly meets: the march must not miss it or answer farther) and with a tolerance of 1e-6 (what it could be said to meet: the march may not answer nearer).
void testRaysAimedAtVertices() {
    std::mt19937 random(2024u);
    const Grid grid = makeGrid("bumpy.r16", 17, 17, [&](uint32_t, uint32_t) { return random() % 9u; });
    Heightfield field;
    std::vector<float> heights;
    for (const uint16_t sample : grid.samples) heights.push_back(static_cast<float>(sample));
    CHECK(field.Build(grid.width, grid.depth, 4.0f, std::move(heights)));

    const auto nearest = [&](const glm::dvec3& origin, const glm::dvec3& direction, double slack) {
        double best = -1.0;
        const auto test = [&](const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c) {
            const glm::dvec3 e1 = b - a, e2 = c - a, p = glm::cross(direction, e2);
            const double det = glm::dot(e1, p);
            if (std::fabs(det) < 1e-12) return;
            const glm::dvec3 s = origin - a;
            const double u = glm::dot(s, p) / det;
            const glm::dvec3 q = glm::cross(s, e1);
            const double v = glm::dot(direction, q) / det;
            if (u < -slack || v < -slack || u + v > 1.0 + slack) return;
            const double t = glm::dot(e2, q) / det;
            if (t >= 0.0 && (best < 0.0 || t < best)) best = t;
        };
        for (uint32_t z = 0; z + 1 < grid.depth; ++z) {
            for (uint32_t x = 0; x + 1 < grid.width; ++x) {
                const glm::dvec3 tl(grid.vertex(x, z)), tr(grid.vertex(x + 1, z)), bl(grid.vertex(x, z + 1)), br(grid.vertex(x + 1, z + 1));
                test(tl, bl, tr);
                test(tr, bl, br);
            }
        }
        return best;
    };

    const auto between = [&](float low, float high) { return low + (high - low) * static_cast<float>(random() % 100000u) / 100000.0f; };
    int rays = 0, hits = 0, farther = 0, nearer = 0;
    for (uint32_t z = 0; z < grid.depth; ++z) {
        for (uint32_t x = 0; x < grid.width; ++x) {
            for (int i = 0; i < 24; ++i) {
                // z, y, x again.
                const float oz = between(-12.0f, 12.0f);
                const float oy = between(9.0f, 24.0f);
                const float ox = between(-12.0f, 12.0f);
                const glm::vec3 origin(ox, oy, oz);
                // Every third one is aimed at the vertex from straight above or along one axis: the rays with the fewest cells to walk.
                const glm::vec3 from = i % 3 == 0 ? glm::vec3(grid.vertex(x, z).x, origin.y, i % 2 == 0 ? grid.vertex(x, z).z : origin.z) : origin;
                const glm::vec3 direction = glm::normalize(grid.vertex(x, z) - from);
                float distance = 0.0f;
                glm::vec3 normal(0.0f);
                const bool hit = field.RaycastExact(from, direction, 200.0f, distance, normal);
                const double certain = nearest(glm::dvec3(from), glm::dvec3(direction), 0.0);
                const double possible = nearest(glm::dvec3(from), glm::dvec3(direction), 1e-6);
                ++rays;
                if (hit) ++hits;
                if (certain >= 0.0 && (!hit || distance > certain + 1e-3)) ++farther;
                if (hit && (possible < 0.0 || distance < possible - 1e-3)) ++nearer;
            }
        }
    }
    CHECK_MSG(farther == 0, "missed or answered farther on " + std::to_string(farther) + " of " + std::to_string(rays) + " rays aimed at vertices");
    CHECK_MSG(nearer == 0, "answered nearer than the surface on " + std::to_string(nearer) + " of " + std::to_string(rays) + " rays");
    CHECK_MSG(hits > rays * 9 / 10, "CONTROL: the rays do meet the ground (" + std::to_string(hits) + " of " + std::to_string(rays) + ")");
}

// ---- the shared ground axes -------------------------------------------------------------------------------------------------------------------------------------

void testGroundPanFollowsTheYaw() {
    // At yaw -90 forward is -Z and right is +X.
    CHECK(gap(CameraRig3D::GroundPan(-90.0f, {0.0f, 2.0f}), {0.0f, 0.0f, -2.0f}) < 1e-6f);
    CHECK(gap(CameraRig3D::GroundPan(-90.0f, {2.0f, 0.0f}), {2.0f, 0.0f, 0.0f}) < 1e-6f);
    CHECK(gap(CameraRig3D::GroundPan(0.0f, {0.0f, 1.0f}), {1.0f, 0.0f, 0.0f}) < 1e-6f);
    CHECK(gap(CameraRig3D::GroundPan(0.0f, {1.0f, 0.0f}), {0.0f, 0.0f, 1.0f}) < 1e-6f);
    // Forward is the camera's own forward laid on the ground, at any pitch.
    for (const float yaw : {-90.0f, -12.5f, 33.0f, 140.0f}) {
        const glm::vec3 forward = CameraRig3D::Forward(yaw, -50.0f);
        const glm::vec3 level = glm::normalize(glm::vec3(forward.x, 0.0f, forward.z));
        CHECK(gap(CameraRig3D::GroundPan(yaw, {0.0f, 1.0f}), level) < 1e-5f);
        CHECK(std::fabs(glm::dot(CameraRig3D::GroundPan(yaw, {1.0f, 0.0f}), level)) < 1e-6f);
    }
}


// ---- the camera's arithmetic -------------------------------------------------------------------------------------------------------------------------------------

// Everything instant and unscaled, so a frame's movement is a number.
StrategyCameraSettings plain() {
    StrategyCameraSettings settings;
    settings.panSpeed = 10.0f;
    settings.referenceDistance = 0.0f;
    settings.zoomHalfLife = 0.0f;
    settings.focusHalfLife = 0.0f;
    settings.zoomStep = 0.2f;
    return settings;
}

StrategyCameraState placed(const StrategyCameraSettings& settings, const glm::vec3& focus = glm::vec3(0.0f), float distance = 20.0f) {
    StrategyCameraState state;
    sc::Place(state, settings, focus, -90.0f, -50.0f, distance);
    return state;
}

CameraComponent lens() {
    CameraComponent camera;
    camera.aspect = 800.0f / 600.0f;
    camera.farPlane = 500.0f;
    return camera;
}

// The point on the plane y = height the view's pixel sees.
glm::vec3 seenAt(const CameraComponent& camera, const glm::vec2& pixel, const glm::vec2& size, float height) {
    const Ray ray = Raycast::ScreenPointToRay(pixel, size, camera);
    const glm::vec3 direction = glm::normalize(ray.direction);
    return ray.origin + direction * ((height - ray.origin.y) / direction.y);
}

void testTheCameraLooksAtItsFocus() {
    const StrategyCameraSettings settings = plain();
    const StrategyCameraState state = placed(settings, {3.0f, 1.0f, -2.0f}, 15.0f);
    CHECK(state.initialised);
    const CameraComponent camera = sc::Apply(lens(), state, settings);
    CHECK(gap(camera.position, glm::vec3(3.0f, 1.0f, -2.0f) - CameraRig3D::Forward(-90.0f, -50.0f) * 15.0f) < 1e-5f);
    CHECK(camera.yaw == -90.0f && camera.pitch == -50.0f);
    CHECK_MSG(gap(seenAt(camera, {400.0f, 300.0f}, {800.0f, 600.0f}, 1.0f), {3.0f, 1.0f, -2.0f}) < 1e-3f, "the middle of the view is the focus");
    CHECK_MSG(gap(seenAt(camera, {400.0f, 200.0f}, {800.0f, 600.0f}, 1.0f), {3.0f, 1.0f, -2.0f}) > 1.0f, "CONTROL: another pixel is not");
    // The lens is the caller's: only the pose is written.
    CHECK(camera.fov == lens().fov && camera.farPlane == 500.0f);

    // Placed past the limits, it is held in them.
    StrategyCameraState wild;
    sc::Place(wild, settings, {0.0f, 0.0f, 0.0f}, 450.0f, 30.0f, 1000.0f);
    CHECK(std::fabs(wild.yaw - 90.0f) < 1e-4f);
    CHECK(wild.pitch == settings.maxPitch);
    CHECK(wild.distance == settings.maxDistance && wild.distanceGoal == settings.maxDistance);
}

void testPanFollowsTheViewAndTheZoom() {
    StrategyCameraSettings settings = plain();
    StrategyCameraState state = placed(settings);
    StrategyCameraInput input;
    input.pan = {0.0f, 1.0f};
    sc::Update(state, settings, input, 0.5f);
    CHECK_MSG(gap(state.focus, {0.0f, 0.0f, -5.0f}) < 1e-5f, "forward is -Z at yaw -90, 10 a second");
    input.pan = {1.0f, 0.0f};
    sc::Update(state, settings, input, 0.5f);
    CHECK(gap(state.focus, {5.0f, 0.0f, -5.0f}) < 1e-5f);
    const glm::vec3 before = state.focus;
    input.pan = {1.0f, 1.0f};
    sc::Update(state, settings, input, 0.1f);
    CHECK_MSG(std::fabs(glm::length(state.focus - before) - 1.0f) < 1e-5f, "a diagonal is no faster");
    // Turned, forward follows the yaw.
    state.yaw = 0.0f;
    const glm::vec3 turned = state.focus;
    input.pan = {0.0f, 1.0f};
    sc::Update(state, settings, input, 0.1f);
    CHECK(gap(state.focus, turned + glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-5f);
    // Half as close, half as fast; with no reference the zoom does not matter.
    settings.referenceDistance = 20.0f;
    StrategyCameraState near = placed(settings, glm::vec3(0.0f), 10.0f);
    StrategyCameraState far = placed(settings, glm::vec3(0.0f), 40.0f);
    sc::Update(near, settings, input, 0.1f);
    sc::Update(far, settings, input, 0.1f);
    CHECK(std::fabs(near.focus.z - -0.5f) < 1e-5f);
    CHECK(std::fabs(far.focus.z - -2.0f) < 1e-5f);
    settings.referenceDistance = 0.0f;
    StrategyCameraState unscaled = placed(settings, glm::vec3(0.0f), 40.0f);
    sc::Update(unscaled, settings, input, 0.1f);
    CHECK_MSG(std::fabs(unscaled.focus.z - -1.0f) < 1e-5f, "CONTROL: with no reference distance it pans at panSpeed");
    // No time, no pan.
    const glm::vec3 still = unscaled.focus;
    sc::Update(unscaled, settings, input, 0.0f);
    sc::Update(unscaled, settings, input, -1.0f);
    sc::Update(unscaled, settings, input, std::numeric_limits<float>::quiet_NaN());
    CHECK(unscaled.focus == still);
}

void testEdgeScroll() {
    const StrategyCameraSettings settings = plain();
    StrategyCameraInput input;
    input.viewSize = {800.0f, 600.0f};
    input.pointerInView = true;
    const auto moved = [&](const glm::vec2& pointer, const StrategyCameraSettings& with) {
        StrategyCameraState state = placed(with);
        input.pointer = pointer;
        sc::Update(state, with, input, 0.1f);
        return state.focus;
    };
    CHECK(gap(moved({2.0f, 300.0f}, settings), {-1.0f, 0.0f, 0.0f}) < 1e-5f);
    CHECK(gap(moved({797.0f, 300.0f}, settings), {1.0f, 0.0f, 0.0f}) < 1e-5f);
    CHECK(gap(moved({400.0f, 3.0f}, settings), {0.0f, 0.0f, -1.0f}) < 1e-5f);
    CHECK(gap(moved({400.0f, 598.0f}, settings), {0.0f, 0.0f, 1.0f}) < 1e-5f);
    CHECK_MSG(moved({400.0f, 300.0f}, settings) == glm::vec3(0.0f), "CONTROL: the middle does not pan");
    CHECK_MSG(moved({8.0f, 300.0f}, settings) == glm::vec3(0.0f), "CONTROL: nor a pointer just inside the margin");
    CHECK_MSG(moved({-3.0f, 300.0f}, settings) == glm::vec3(0.0f), "CONTROL: nor one outside the view");
    input.pointerConfined = true;
    CHECK_MSG(gap(moved({-3.0f, 300.0f}, settings), {-1.0f, 0.0f, 0.0f}) < 1e-5f, "a confined pointer past the edge is on it");
    CHECK(gap(moved({800.0f, 600.0f}, settings), glm::normalize(glm::vec3(1.0f, 0.0f, 1.0f))) < 1e-5f);
    input.pointerConfined = false;
    input.pointerInView = false;
    CHECK_MSG(moved({2.0f, 300.0f}, settings) == glm::vec3(0.0f), "CONTROL: a pointer that is not the game's");
    input.pointerInView = true;
    StrategyCameraSettings off = settings;
    off.edgeScroll = false;
    CHECK_MSG(moved({2.0f, 300.0f}, off) == glm::vec3(0.0f), "CONTROL: edge scroll off");
}

void testZoomAndTurn() {
    StrategyCameraSettings settings = plain();
    StrategyCameraState state = placed(settings);
    StrategyCameraInput input;
    input.notches = 1.0f;
    sc::Update(state, settings, input, 1.0f / 60.0f);
    CHECK_MSG(std::fabs(state.distance - 16.0f) < 1e-5f, "one notch is a fifth closer");
    input.notches = -2.0f;
    sc::Update(state, settings, input, 1.0f / 60.0f);
    CHECK(std::fabs(state.distance - 25.0f) < 1e-4f);
    input.notches = 100.0f;
    sc::Update(state, settings, input, 0.0f);
    CHECK_MSG(state.distanceGoal == settings.minDistance, "a wheel counts with no time, and stops at the limit");
    input.notches = -100.0f;
    sc::Update(state, settings, input, 1.0f);
    CHECK(state.distance == settings.maxDistance);
    input.notches = 0.0f;
    input.zoomRate = 1.0f;
    StrategyCameraState keyed = placed(settings);
    sc::Update(keyed, settings, input, 0.5f);
    CHECK_MSG(std::fabs(keyed.distance - 20.0f * std::pow(0.8f, 3.0f)) < 1e-4f, "6 notches a second on the zoom axis");

    // Eased: half of the way in one half-life, and two half frames are one frame.
    settings.zoomHalfLife = 0.1f;
    StrategyCameraState one = placed(settings), two = placed(settings);
    one.distanceGoal = two.distanceGoal = 10.0f;
    sc::Update(one, settings, StrategyCameraInput{}, 0.1f);
    CHECK(std::fabs(one.distance - 15.0f) < 1e-4f);
    sc::Update(two, settings, StrategyCameraInput{}, 0.05f);
    sc::Update(two, settings, StrategyCameraInput{}, 0.05f);
    CHECK(std::fabs(two.distance - one.distance) < 1e-4f);
    CHECK_MSG(std::fabs(one.distance - 10.0f) > 1.0f, "CONTROL: it is not there yet");

    // Turn and tilt, by axis and by the mouse while rotating.
    settings.zoomHalfLife = 0.0f;
    StrategyCameraState turned = placed(settings);
    StrategyCameraInput turn;
    turn.turn = 1.0f;
    sc::Update(turned, settings, turn, 0.25f);
    CHECK(std::fabs(turned.yaw - -60.0f) < 1e-4f);
    turn = {};
    turn.mouseDelta = {100.0f, 50.0f};
    sc::Update(turned, settings, turn, 0.25f);
    CHECK_MSG(turned.yaw == -60.0f, "CONTROL: the mouse does nothing unless rotating");
    turn.rotating = true;
    sc::Update(turned, settings, turn, 0.25f);
    CHECK(std::fabs(turned.yaw - -40.0f) < 1e-4f);
    CHECK(std::fabs(turned.pitch - -60.0f) < 1e-4f);
    turn.mouseDelta = {0.0f, -10000.0f};
    sc::Update(turned, settings, turn, 0.25f);
    CHECK(turned.pitch == settings.maxPitch);
    turn = {};
    turn.tilt = -1.0f;
    sc::Update(turned, settings, turn, 10.0f);
    CHECK(turned.pitch == settings.minPitch);
}

void testBoundsAndFocus() {
    StrategyCameraSettings settings = plain();
    settings.useBounds = true;
    settings.boundsMin = {-4.0f, -2.0f};
    settings.boundsMax = {4.0f, 6.0f};
    StrategyCameraState state = placed(settings, {100.0f, 0.0f, -100.0f});
    CHECK_MSG(state.focus == glm::vec3(4.0f, 0.0f, -2.0f), "placed outside, held on the edge");
    StrategyCameraInput input;
    input.pan = {-1.0f, -1.0f};
    for (int i = 0; i < 100; ++i) sc::Update(state, settings, input, 0.1f);
    CHECK(gap(state.focus, {-4.0f, 0.0f, 6.0f}) < 1e-5f);
    CHECK(gap(state.focusGoal, {-4.0f, 0.0f, 6.0f}) < 1e-5f);
    input = {};
    input.drag = {50.0f, 3.0f, -50.0f};
    sc::Update(state, settings, input, 0.1f);
    CHECK_MSG(gap(state.focus, {4.0f, 0.0f, -2.0f}) < 1e-5f, "a drag is held too, and keeps the height");

    CHECK(sc::Focus(state, settings, {1.0f, 2.0f, 3.0f}, true));
    CHECK(state.focus == glm::vec3(1.0f, 2.0f, 3.0f) && state.distance == 20.0f && state.yaw == -90.0f);
    const std::vector<glm::vec3> squad{{-2.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 2.0f}, {0.0f, 0.0f, 4.0f}, {std::numeric_limits<float>::infinity(), 0.0f, 0.0f}};
    CHECK(sc::Focus(state, settings, std::span<const glm::vec3>(squad), true));
    CHECK_MSG(gap(state.focus, {0.0f, 0.5f, 2.0f}) < 1e-6f, "the middle of the finite points' bounds");
    CHECK(!sc::Focus(state, settings, std::span<const glm::vec3>{}, true));
    CHECK(!sc::Focus(state, settings, {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}, true));
    CHECK(gap(state.focus, {0.0f, 0.5f, 2.0f}) < 1e-6f);
    // Eased: the goal is there at once and the focus on its way.
    settings.focusHalfLife = 0.1f;
    CHECK(sc::Focus(state, settings, {4.0f, 0.5f, 2.0f}));
    CHECK(state.focusGoal == glm::vec3(4.0f, 0.5f, 2.0f) && std::fabs(state.focus.x) < 1e-6f);
    sc::Update(state, settings, StrategyCameraInput{}, 0.1f);
    CHECK_MSG(std::fabs(state.focus.x - 2.0f) < 1e-4f, "half way after one half-life");
    // Not following the ground, the height eases as x and z do.
    CHECK(sc::Focus(state, settings, {4.0f, 10.5f, 2.0f}));
    sc::Update(state, settings, StrategyCameraInput{}, 0.1f);
    CHECK(std::fabs(state.focus.y - 5.5f) < 1e-4f);
}

void testTheDragKeepsTheGroundUnderThePointer() {
    StrategyCameraSettings settings = plain();
    settings.focusHalfLife = 0.5f;   // a drag is not eased: what was grabbed stays under the pointer the same frame
    for (const auto projection : {CameraComponent::Projection::Perspective, CameraComponent::Projection::Orthographic}) {
        CameraComponent glass = lens();
        glass.projection = projection;
        glass.orthoHeight = 20.0f;
        StrategyCameraState state = placed(settings, {2.0f, 1.0f, 3.0f}, 25.0f);
        state.yaw = 30.0f;
        const glm::vec2 size(800.0f, 600.0f), before(250.0f, 420.0f), now(330.0f, 380.0f);
        const CameraComponent camera = sc::Apply(glass, state, settings, false);
        const glm::vec3 grabbed = seenAt(camera, before, size, 1.0f);
        const auto offset = sc::DragOffset(camera, size, before, now, 1.0f);
        CHECK(offset.has_value() && std::fabs(offset->y) == 0.0f && glm::length(*offset) > 0.5f);
        if (!offset) continue;
        StrategyCameraInput input;
        input.drag = *offset;
        sc::Update(state, settings, input, 1.0f / 60.0f);
        const CameraComponent dragged = sc::Apply(glass, state, settings, false);
        CHECK_MSG(gap(seenAt(dragged, now, size, 1.0f), grabbed) < 1e-3f, "what was grabbed is under the pointer");
        StrategyCameraState backwards = placed(settings, {2.0f, 1.0f, 3.0f}, 25.0f);
        backwards.yaw = 30.0f;
        input.drag = -*offset;
        sc::Update(backwards, settings, input, 1.0f / 60.0f);
        CHECK_MSG(gap(seenAt(sc::Apply(glass, backwards, settings, false), now, size, 1.0f), grabbed) > 0.5f, "CONTROL: the offset the other way does not");
    }
    // A ray that does not come down meets no plane.
    CameraComponent level = lens();
    level.yaw = -90.0f;
    level.pitch = 0.0f;
    CameraRig3D::SetBasis(level);
    CHECK(!sc::DragOffset(level, {800.0f, 600.0f}, {400.0f, 100.0f}, {400.0f, 120.0f}, 0.0f));
    CHECK(!sc::DragOffset(level, {0.0f, 600.0f}, {0.0f, 100.0f}, {0.0f, 120.0f}, 0.0f));
    level.position = {0.0f, 10.0f, 0.0f};
    CHECK_MSG(!sc::DragOffset(level, {800.0f, 600.0f}, {400.0f, 305.0f}, {400.0f, 310.0f}, 0.0f), "a ray that barely comes down grabs nothing near");
    CHECK(sc::DragOffset(level, {800.0f, 600.0f}, {400.0f, 500.0f}, {400.0f, 520.0f}, 0.0f).has_value());
}

void testGroundAndShake() {
    StrategyCameraSettings settings = plain();
    settings.followGround = true;
    settings.groundHalfLife = 0.1f;
    StrategyCameraState state = placed(settings, {0.0f, 0.0f, 0.0f});
    sc::FollowGround(state, settings, 8.0f, 0.1f);
    CHECK(state.focusGoal.y == 8.0f && std::fabs(state.focus.y - 4.0f) < 1e-4f);
    sc::Update(state, settings, StrategyCameraInput{}, 0.1f);
    CHECK_MSG(std::fabs(state.focus.y - 4.0f) < 1e-4f, "following the ground, the height has one half-life and Update leaves it");
    sc::FollowGround(state, settings, std::numeric_limits<float>::quiet_NaN(), 0.1f);
    CHECK(state.focusGoal.y == 8.0f);
    settings.followGround = false;
    sc::FollowGround(state, settings, 100.0f, 1.0f);
    CHECK_MSG(state.focusGoal.y == 8.0f, "CONTROL: following off");

    // Shake moves only the shaken pose, and wears off.
    StrategyCameraState quiet = placed(settings);
    const CameraComponent still = sc::Apply(lens(), quiet, settings);
    sc::AddTrauma(quiet, 0.8f);
    sc::AddTrauma(quiet, 0.8f);
    CHECK(quiet.trauma == 1.0f);
    sc::Update(quiet, settings, StrategyCameraInput{}, 0.02f);
    CHECK(std::fabs(quiet.trauma - 0.97f) < 1e-5f);
    const CameraComponent shaken = sc::Apply(lens(), quiet, settings);
    const CameraComponent picking = sc::Apply(lens(), quiet, settings, false);
    CHECK_MSG(picking.position == still.position, "the pick is not shaken");
    const float moved = glm::length(shaken.position - still.position);
    CHECK_MSG(moved > 1e-3f && moved < settings.shakeMaxOffset * std::sqrt(2.0f) + 1e-4f, "the drawn camera is, within its amplitude");
    CHECK(shaken.front == still.front);
    for (int i = 0; i < 100; ++i) sc::Update(quiet, settings, StrategyCameraInput{}, 0.02f);
    CHECK(quiet.trauma == 0.0f);
    CHECK(sc::Apply(lens(), quiet, settings).position == still.position);

    // An orthographic height zooms with the distance it was taken over at.
    CameraComponent ortho = lens();
    ortho.projection = CameraComponent::Projection::Orthographic;
    ortho.orthoHeight = 12.0f;
    StrategyCameraState zoomed = placed(settings, glm::vec3(0.0f), 20.0f);
    CHECK_MSG(sc::Apply(ortho, zoomed, settings).orthoHeight == 12.0f, "with none taken over, the lens's own");
    zoomed.orthoHeight = 12.0f;
    zoomed.orthoDistance = 20.0f;
    zoomed.distance = 10.0f;
    CHECK(std::fabs(sc::Apply(ortho, zoomed, settings).orthoHeight - 6.0f) < 1e-5f);
}


// ---- the driver, from Input and the registry --------------------------------------------------------------------------------------------------------------------

// Bindings, devices and the capture flags back to the start, so one case's held button is not the next one's.
void resetInput() {
    Input::ClearBindings();
    Input::LoadDefaultBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::SetTextCaptureActive(false);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
}

struct Pointer {
    glm::vec2 at{500.0f, 350.0f};
    bool left{false}, right{false}, middle{false};
    float scroll{0.0f};
    int key{-1};
};

void frame(const Pointer& pointer) {
    RawInputState state{};
    state.mousePosition = pointer.at;
    state.mouseButtons[MouseButton::Left] = pointer.left;
    state.mouseButtons[MouseButton::Right] = pointer.right;
    state.mouseButtons[MouseButton::Middle] = pointer.middle;
    state.scroll = pointer.scroll;
    if (pointer.key >= 0) state.keys[pointer.key] = true;
    Input::Update(state);
}

struct Stage {
    entt::registry registry;
    entt::entity camera{entt::null};
    StrategyCameraState state;
    StrategyCameraSettings settings = plain();

    // A camera above the origin looking down at it, in a view that does not start at the window's corner.
    Stage() {
        resetInput();
        camera = registry.create();
        auto& lens = registry.emplace<CameraComponent>(camera);
        lens.isPrimary = true;
        lens.position = {0.0f, 10.0f, 10.0f};
        lens.yaw = -90.0f;
        lens.pitch = -45.0f;
        lens.aspect = 800.0f / 600.0f;
        lens.farPlane = 500.0f;
        CameraRig3D::SetBasis(lens);
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{{100.0f, 50.0f}, {900.0f, 650.0f}}, true});
    }
    CameraComponent& lens() { return registry.get<CameraComponent>(camera); }
    bool drive(const Pointer& pointer, float dt = 0.1f) {
        frame(pointer);
        return StrategyCameraSystem::Drive(registry, camera, state, settings, dt);
    }
    void over(bool isOver) { registry.ctx().get<ViewportInfo>().pointerOverGame = isOver; }
};

entt::entity flatGround(entt::registry& registry, uint32_t height) {
    const Grid grid = makeGrid("flat" + std::to_string(height) + ".r16", 9, 9, [height](uint32_t, uint32_t) { return height; });
    return addTerrain(registry, grid);
}

void testTheDriverTakesACameraOver() {
    Stage stage;
    const CameraComponent before = stage.lens();
    CHECK(stage.drive({}, 1.0f / 60.0f));
    CHECK(stage.state.initialised);
    CHECK_MSG(gap(stage.lens().position, before.position) < 1e-4f, "the picture does not jump");
    CHECK(std::fabs(stage.lens().yaw - before.yaw) < 1e-4f && std::fabs(stage.lens().pitch - before.pitch) < 1e-4f);
    CHECK_MSG(gap(stage.state.focus, {0.0f, 0.0f, 0.0f}) < 1e-4f, "the focus is where the view meets the ground plane");

    Stage raised;
    flatGround(raised.registry, 3);
    CHECK(raised.drive({}, 1.0f / 60.0f));
    CHECK_MSG(gap(raised.state.focus, {0.0f, 3.0f, 3.0f}) < 1e-3f, "CONTROL: with terrain, where the view meets it");
    CHECK(gap(raised.lens().position, before.position) < 1e-3f);

    Stage nowhere;
    nowhere.lens().pitch = -30.0f;
    nowhere.lens().position = {0.0f, -5.0f, 0.0f};   // below the plane, looking down: no ground ahead
    CHECK(nowhere.drive({}, 1.0f / 60.0f));
    CHECK(std::fabs(nowhere.state.distance - nowhere.settings.maxDistance) > 1.0f);
    CHECK(gap(nowhere.lens().position, {0.0f, -5.0f, 0.0f}) < 1e-3f);
}

void testKeysAndTheWheel() {
    Stage stage;
    CHECK(stage.drive({}));
    const glm::vec3 start = stage.lens().position;
    Pointer keys;
    keys.key = Key::D;
    CHECK(stage.drive(keys, 0.5f));
    CHECK_MSG(gap(stage.lens().position, start + glm::vec3(5.0f, 0.0f, 0.0f)) < 1e-4f, "D pans right");
    keys.key = Key::W;
    CHECK(stage.drive(keys, 0.5f));
    CHECK(gap(stage.lens().position, start + glm::vec3(5.0f, 0.0f, -5.0f)) < 1e-4f);
    keys.key = Key::Right;
    CHECK(stage.drive(keys, 0.25f));
    CHECK_MSG(std::fabs(stage.state.yaw - -60.0f) < 1e-3f, "the right arrow turns right");
    keys.key = Key::Up;
    const float distance = stage.state.distance;
    CHECK(stage.drive(keys, 0.1f));
    CHECK_MSG(stage.state.distance < distance, "the up arrow comes closer");

    Pointer wheel;
    wheel.scroll = 1.0f;
    const float before = stage.state.distance;
    stage.over(false);
    CHECK(stage.drive(wheel));
    CHECK_MSG(stage.state.distance == before, "CONTROL: a wheel over a panel zooms nothing");
    stage.over(true);
    Pointer off = wheel;
    off.at = {20.0f, 350.0f};
    CHECK(stage.drive(off));
    CHECK_MSG(stage.state.distance == before, "CONTROL: nor one over the window outside the view");
    CHECK(stage.drive(wheel));
    CHECK(std::fabs(stage.state.distance - before * 0.8f) < 1e-4f);
}

void testTheEdgeOfTheView() {
    Stage stage;
    CHECK(stage.drive({}));
    const glm::vec3 start = stage.state.focus;
    Pointer edge;
    edge.at = {102.0f, 350.0f};   // two pixels inside the view's left edge
    CHECK(stage.drive(edge));
    CHECK_MSG(std::fabs(stage.state.focus.x - (start.x - 1.0f)) < 1e-4f, "the left edge of the view pans left");

    const auto moves = [](Stage& with, const Pointer& pointer) {
        const glm::vec3 from = with.state.focus;
        CHECK(with.drive(pointer));
        return with.state.focus != from;
    };
    Input::SetWindowFocused(false);
    CHECK_MSG(!moves(stage, edge), "CONTROL: not while the window is not focused");
    Input::SetWindowFocused(true);
    stage.over(false);
    CHECK_MSG(!moves(stage, edge), "CONTROL: nor over a panel");
    stage.over(true);
    Input::SetCursorMode(CursorMode::Locked);
    CHECK_MSG(!moves(stage, edge), "CONTROL: nor with a locked pointer");
    Pointer outside;
    outside.at = {20.0f, 350.0f};
    Input::SetCursorMode(CursorMode::Normal);
    CHECK_MSG(!moves(stage, outside), "CONTROL: nor past the view");
    Input::SetCursorMode(CursorMode::Confined);
    CHECK_MSG(moves(stage, outside), "a confined pointer past the view is held on its edge");
}

void testTurningByTheMouse() {
    Stage stage;
    CHECK(stage.drive({}));
    Pointer held;
    held.right = true;
    CHECK(stage.drive(held));
    held.at.x += 50.0f;
    CHECK(stage.drive(held));
    CHECK_MSG(std::fabs(stage.state.yaw - -80.0f) < 1e-3f, "right button held over the view: 50 pixels is 10 degrees");
    stage.over(false);
    held.at.x += 50.0f;
    CHECK(stage.drive(held));
    CHECK_MSG(std::fabs(stage.state.yaw - -70.0f) < 1e-3f, "the turn goes on over a panel until the button is let go");

    held.right = false;
    CHECK(stage.drive(held));
    held.right = true;
    CHECK(stage.drive(held));   // pressed off the view
    stage.over(true);
    held.at.x += 50.0f;
    CHECK(stage.drive(held));
    CHECK_MSG(std::fabs(stage.state.yaw - -70.0f) < 1e-3f, "CONTROL: a press off the view turns nothing, even dragged onto it");
}

void testDraggingTheGround() {
    Stage stage;
    CHECK(stage.drive({}));
    Pointer drag;
    drag.middle = true;
    drag.at = {400.0f, 300.0f};
    CHECK(stage.drive(drag));
    const CameraComponent held = stage.lens();
    const glm::vec2 size(800.0f, 600.0f), origin(100.0f, 50.0f);
    const glm::vec3 grabbed = seenAt(held, drag.at - origin, size, stage.state.focus.y);
    drag.at = {470.0f, 340.0f};
    CHECK(stage.drive(drag));
    CHECK_MSG(gap(seenAt(stage.lens(), drag.at - origin, size, stage.state.focus.y), grabbed) < 1e-3f, "the ground grabbed stays under the pointer");
    CHECK(gap(stage.lens().position, held.position) > 0.5f);
    // Dragged to the edge of the view, the edge does not scroll as well.
    const glm::vec3 under = seenAt(stage.lens(), drag.at - origin, size, stage.state.focus.y);
    drag.at = {102.0f, 340.0f};
    CHECK(stage.drive(drag));
    CHECK_MSG(gap(seenAt(stage.lens(), drag.at - origin, size, stage.state.focus.y), under) < 1e-3f, "what is grabbed stays grabbed at the view's edge");

    drag.middle = false;
    CHECK(stage.drive(drag));
    const glm::vec3 released = stage.lens().position;
    drag.at = {200.0f, 100.0f};
    CHECK(stage.drive(drag));
    CHECK_MSG(stage.lens().position == released, "CONTROL: a pointer moving with no button held drags nothing");

    stage.over(false);
    drag.middle = true;
    CHECK(stage.drive(drag));
    stage.over(true);
    drag.at = {470.0f, 340.0f};
    CHECK(stage.drive(drag));
    CHECK_MSG(stage.lens().position == released, "CONTROL: a press off the view drags nothing");

    // A game's own drag action.
    Stage bound;
    Input::BindActionMouseButton("CameraDrag", MouseButton::Left);
    CHECK(bound.drive({}));
    Pointer left;
    left.left = true;
    CHECK(bound.drive(left));
    const glm::vec3 from = bound.lens().position;
    left.at.x += 60.0f;
    CHECK(bound.drive(left));
    CHECK_MSG(bound.lens().position.x < from.x - 0.2f, "the bound button drags too, and the ground follows it right");
}

void testWhatTheDriverLeavesAlone() {
    Stage stage;
    stage.registry.emplace<TransformComponent>(stage.camera).position = {0.0f, 10.0f, 10.0f};
    flatGround(stage.registry, 0);
    const uint64_t hash = StateHash::Compute(stage.registry);
    CHECK(stage.drive({}));
    Pointer keys;
    keys.key = Key::D;
    CHECK(stage.drive(keys, 1.0f));
    CHECK_MSG(std::fabs(stage.lens().position.x - 10.0f) < 1e-3f, "the camera moved");
    CHECK_MSG(StateHash::Compute(stage.registry) == hash, "and the state hash did not: it is presentation");
    stage.registry.get<TransformComponent>(stage.camera).position.x += 1.0f;
    CHECK_MSG(StateHash::Compute(stage.registry) != hash, "CONTROL: a moved transform moves it");

    const auto refused = [](Stage& with) {
        const glm::vec3 from = with.lens().position;
        Pointer pan;
        pan.key = Key::D;
        const bool drove = with.drive(pan, 1.0f);
        return !drove && with.lens().position == from && !with.state.initialised;
    };
    Stage interpolated;
    interpolated.registry.emplace<InterpolatedCameraComponent>(interpolated.camera);
    CHECK(refused(interpolated));
    Stage followed;
    followed.registry.emplace<CameraFollowComponent>(followed.camera);
    CHECK(refused(followed));
    Stage rigged;
    auto& rig = rigged.registry.emplace<CameraRig3DComponent>(rigged.camera);
    rig.state.live = true;
    CHECK(refused(rigged));
    Stage gone;
    gone.registry.destroy(gone.camera);
    CHECK(!StrategyCameraSystem::Drive(gone.registry, gone.camera, gone.state, gone.settings, 1.0f));
    CHECK(!StrategyCameraSystem::Drive(gone.registry, entt::null, gone.state, gone.settings, 1.0f));
}

void testTheDriverFollowsTheGround() {
    Stage stage;
    stage.settings.followGround = true;
    stage.settings.groundHalfLife = 0.0f;
    // A step: low under the start, high to the right.
    const Grid grid = makeGrid("step.r16", 21, 21, [](uint32_t x, uint32_t) { return x >= 12 ? 2u : 0u; });
    addTerrain(stage.registry, grid);
    CHECK(stage.drive({}));
    CHECK(std::fabs(stage.state.focus.y) < 1e-4f);
    Pointer keys;
    keys.key = Key::D;
    CHECK(stage.drive(keys, 0.5f));
    CHECK(std::fabs(stage.state.focus.x - 5.0f) < 1e-3f);
    CHECK_MSG(std::fabs(stage.state.focus.y - 2.0f) < 1e-3f, "the focus rose with the ground");

    Stage flat;
    addTerrain(flat.registry, grid);
    CHECK(flat.drive({}));
    CHECK(flat.drive(keys, 0.5f));
    CHECK_MSG(std::fabs(flat.state.focus.y) < 1e-4f, "CONTROL: not following");

    Stage wide;
    wide.lens().projection = CameraComponent::Projection::Orthographic;
    wide.lens().orthoHeight = 16.0f;
    CHECK(wide.drive({}));
    CHECK(std::fabs(wide.lens().orthoHeight - 16.0f) < 1e-4f);
    Pointer wheel;
    wheel.scroll = 1.0f;
    CHECK(wide.drive(wheel));
    CHECK_MSG(std::fabs(wide.lens().orthoHeight - 12.8f) < 1e-3f, "an orthographic camera zooms its height with the distance");
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("strategycamera");
    testHandWorkedHits();
    testAPickComingInAtTheFarEdge();
    testAgainstBruteForceAndTheQueries();
    testOnlyTerrainIsPicked();
    testWhatThePickSkips();
    testGroundPoint();
    testHeightUnder();
    testARoundingShortOfAGridLine();
    testRaysAimedAtVertices();
    testGroundPanFollowsTheYaw();
    testTheCameraLooksAtItsFocus();
    testPanFollowsTheViewAndTheZoom();
    testEdgeScroll();
    testZoomAndTurn();
    testBoundsAndFocus();
    testTheDragKeepsTheGroundUnderThePointer();
    testGroundAndShake();
    testTheDriverTakesACameraOver();
    testKeysAndTheWheel();
    testTheEdgeOfTheView();
    testTurningByTheMouse();
    testDraggingTheGround();
    testWhatTheDriverLeavesAlone();
    testTheDriverFollowsTheGround();
}

}   // namespace

TEST_MAIN("test_strategycamera", 250)
