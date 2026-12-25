// THE STRATEGY CAMERA AND THE TERRAIN PICK (HS19: core/TerrainPick.hpp, core/StrategyCamera.hpp, core/StrategyCameraSystem.hpp). No window and no device.
//
// The pick is held three ways: hits worked out by hand on a pinned grid, a brute force over every triangle of a grid made here (which shares no code with the pick), and
// PhysicsSystem::Raycast on the same world, which the pick is the terrain-only twin of.

#include "HeightmapTestFiles.hpp"
#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/CameraRig3D.hpp"
#include "core/Components.hpp"
#include "core/Heightfield.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/TerrainPick.hpp"
#include "core/TransformSystem.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;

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
        const glm::vec3 local(between(-6.0f, 6.0f), between(0.5f, 14.0f), between(-6.0f, 6.0f));
        const glm::vec3 aim(between(-4.5f, 4.5f), between(-1.0f, 6.0f), between(-3.5f, 3.5f));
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

void runTests() {
    testHandWorkedHits();
    testAPickComingInAtTheFarEdge();
    testAgainstBruteForceAndTheQueries();
    testOnlyTerrainIsPicked();
    testWhatThePickSkips();
    testGroundPoint();
    testHeightUnder();
    testGroundPanFollowsTheYaw();
}

}   // namespace

TEST_MAIN("test_strategycamera", 1)
