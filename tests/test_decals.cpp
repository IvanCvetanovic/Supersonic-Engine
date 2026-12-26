// DECALS (HP4, core/Decals.hpp): where a decal is put, how long it lasts, what the pool drops, what it rides and that none of it moves the simulation.
//
// Everything here is CPU: the placement, the pool, what is gathered to draw. That a decal reaches the screen is test_gpupass's.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EntityIds.hpp"
#include "core/HitboxSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SurfaceTable.hpp"
#include "core/RenderSystem.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"
#include "core/VisionPresentation.hpp"
#include "core/VisionSystem.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

bool nearVec(const glm::vec3& a, const glm::vec3& b, float eps = 1e-5f) {
    return test::nearly(a.x, b.x, eps) && test::nearly(a.y, b.y, eps) && test::nearly(a.z, b.z, eps);
}

std::string show(const glm::vec3& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + ")"; }

glm::vec3 apply(const glm::mat4& m, const glm::vec3& local) { return glm::vec3(m * glm::vec4(local, 1.0f)); }

glm::vec3 axis(const glm::mat4& m, int column) { return glm::vec3(m[column]); }

bool sameMatrix(const glm::mat4& a, const glm::mat4& b, float eps = 1e-5f) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!test::nearly(a[c][r], b[c][r], eps)) return false;
    return true;
}

// Writes a small .material beside the test's scratch files and returns its path.
std::string writeMaterial(const std::string& name, const std::string& body) {
    const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    std::ofstream(path) << body;
    return path.string();
}

entt::entity makeEntity(entt::registry& registry, const glm::vec3& position, float yaw = 0.0f, const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity e = registry.create();
    TransformComponent t{};
    t.position = position;
    t.rotation = glm::vec3(0.0f, yaw, 0.0f);
    t.scale = scale;
    registry.emplace<TransformComponent>(e, t);
    return e;
}

DecalSpawn plain(const glm::vec3& point, const glm::vec3& normal = glm::vec3(0.0f, 1.0f, 0.0f), float size = 0.2f) {
    DecalSpawn spawn;
    spawn.point = point;
    spawn.normal = normal;
    spawn.size = size;
    return spawn;
}

std::vector<DecalDraw> gather(const entt::registry& registry) {
    std::vector<DecalDraw> out;
    if (const DecalPool* pool = DecalPool::Find(registry)) pool->Gather(registry, out);
    return out;
}

// --- placement ---------------------------------------------------------------------------------------------------------------------------

void testADecalLiesOnItsSurface() {
    const glm::vec3 point(1.0f, 2.0f, 3.0f);
    const std::vector<glm::vec3> normals = {{0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f},
                                            {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, -1.0f}, glm::normalize(glm::vec3(1.0f, 2.0f, 3.0f))};
    for (const glm::vec3& n : normals) {
        const std::optional<glm::mat4> model = Decals::Placement(point, n, 0.4f, 0.3f, 0.002f);
        CHECK(model.has_value());
        if (!model) continue;
        // All four corners of the unit quad lie on the plane `offset` above the point...
        for (const glm::vec2 c : {glm::vec2(-0.5f, -0.5f), glm::vec2(0.5f, -0.5f), glm::vec2(0.5f, 0.5f), glm::vec2(-0.5f, 0.5f)}) {
            const glm::vec3 corner = apply(*model, glm::vec3(c, 0.0f));
            CHECK_MSG(test::nearly(glm::dot(corner - (point + n * 0.002f), n), 0.0f, 1e-6f), show(corner));
        }
        // ...size apart, with the centre over the point, the face along the normal and the winding kept (x cross y is the face).
        CHECK_MSG(test::nearly(glm::length(axis(*model, 0)), 0.4f), show(axis(*model, 0)));
        CHECK_MSG(test::nearly(glm::length(axis(*model, 1)), 0.4f), show(axis(*model, 1)));
        CHECK(test::nearly(glm::dot(axis(*model, 0), axis(*model, 1)), 0.0f, 1e-6f));
        CHECK(nearVec(apply(*model, glm::vec3(0.0f)), point + n * 0.002f));
        CHECK_MSG(nearVec(glm::normalize(axis(*model, 2)), n), show(axis(*model, 2)));
        CHECK(glm::dot(glm::cross(axis(*model, 0), axis(*model, 1)), n) > 0.0f);
    }
}

void testWhichWayUpAndTheRoll() {
    // On a wall, +Y of the decal is up and +X is level.
    const auto wall = Decals::Placement(glm::vec3(0.0f), {0.0f, 0.0f, 1.0f}, 1.0f, 0.0f, 0.0f);
    CHECK(wall && nearVec(axis(*wall, 1), {0.0f, 1.0f, 0.0f}) && nearVec(axis(*wall, 0), {1.0f, 0.0f, 0.0f}));
    const auto side = Decals::Placement(glm::vec3(0.0f), {1.0f, 0.0f, 0.0f}, 1.0f, 0.0f, 0.0f);
    CHECK(side && nearVec(axis(*side, 1), {0.0f, 1.0f, 0.0f}) && nearVec(axis(*side, 0), {0.0f, 0.0f, -1.0f}));
    // On a floor and on a ceiling there is no up to follow: +X is the world's.
    const auto floor = Decals::Placement(glm::vec3(0.0f), {0.0f, 1.0f, 0.0f}, 1.0f, 0.0f, 0.0f);
    CHECK(floor && nearVec(axis(*floor, 0), {1.0f, 0.0f, 0.0f}) && nearVec(axis(*floor, 1), {0.0f, 0.0f, -1.0f}));
    const auto ceiling = Decals::Placement(glm::vec3(0.0f), {0.0f, -1.0f, 0.0f}, 1.0f, 0.0f, 0.0f);
    CHECK(ceiling && nearVec(axis(*ceiling, 0), {1.0f, 0.0f, 0.0f}) && nearVec(axis(*ceiling, 1), {0.0f, 0.0f, 1.0f}));
    // A roll turns about the normal, by the right hand: a quarter turn puts +X where +Y was.
    const float quarter = 1.5707963f;
    const auto turned = Decals::Placement(glm::vec3(0.0f), {0.0f, 0.0f, 1.0f}, 1.0f, quarter, 0.0f);
    CHECK_MSG(turned && nearVec(axis(*turned, 0), {0.0f, 1.0f, 0.0f}) && nearVec(axis(*turned, 1), {-1.0f, 0.0f, 0.0f}),
              turned ? show(axis(*turned, 0)) : std::string("nothing"));
    CHECK(turned && nearVec(axis(*turned, 2), {0.0f, 0.0f, 1.0f}));
    // The control: the normal turned round faces the decal the other way, so the face check of the case above would fail.
    const auto back = Decals::Placement(glm::vec3(0.0f), {0.0f, 0.0f, -1.0f}, 1.0f, 0.0f, 0.0f);
    CHECK(back && !nearVec(axis(*back, 2), {0.0f, 0.0f, 1.0f}));
}

void testAPlaceThatCannotBeUsedGivesNothing() {
    const glm::vec3 n(0.0f, 1.0f, 0.0f);
    CHECK(!Decals::Placement(glm::vec3(0.0f), glm::vec3(0.0f), 1.0f, 0.0f, 0.0f).has_value());
    CHECK(!Decals::Placement(glm::vec3(0.0f), {0.0f, kNaN, 0.0f}, 1.0f, 0.0f, 0.0f).has_value());
    CHECK(!Decals::Placement({kNaN, 0.0f, 0.0f}, n, 1.0f, 0.0f, 0.0f).has_value());
    CHECK(!Decals::Placement(glm::vec3(0.0f), n, 0.0f, 0.0f, 0.0f).has_value());
    CHECK(!Decals::Placement(glm::vec3(0.0f), n, -1.0f, 0.0f, 0.0f).has_value());
    CHECK(!Decals::Placement(glm::vec3(0.0f), n, kInf, 0.0f, 0.0f).has_value());
    CHECK(!Decals::Placement(glm::vec3(0.0f), n, 1.0f, kNaN, 0.0f).has_value());
    CHECK(!Decals::Placement(glm::vec3(0.0f), n, 1.0f, 0.0f, kInf).has_value());
    // A normal that is not a unit is taken as its direction.
    const auto longer = Decals::Placement(glm::vec3(0.0f), {0.0f, 10.0f, 0.0f}, 2.0f, 0.0f, 0.5f);
    CHECK(longer && nearVec(apply(*longer, glm::vec3(0.0f)), {0.0f, 0.5f, 0.0f}) && test::nearly(glm::length(axis(*longer, 0)), 2.0f));
}

// --- the pool ----------------------------------------------------------------------------------------------------------------------------

void testThePoolIsOnePerRegistryAndASpawnShowsInIt() {
    entt::registry registry;
    CHECK(DecalPool::Find(registry) == nullptr);
    DecalPool& pool = DecalPool::For(registry);
    CHECK(DecalPool::Find(registry) == &pool && &DecalPool::For(registry) == &pool);
    CHECK(gather(registry).empty());

    DecalSpawn spawn = plain({1.0f, 0.0f, 0.0f});
    spawn.color = glm::vec4(0.5f, 0.25f, 1.0f, 0.75f);
    CHECK(pool.Spawn(registry, spawn));
    CHECK(pool.Live() == 1 && pool.Spawned() == 1 && pool.Evicted() == 0);
    const std::vector<DecalDraw> draws = gather(registry);
    CHECK(draws.size() == 1);
    if (draws.size() != 1) return;
    const auto where = Decals::Placement(spawn.point, spawn.normal, spawn.size, 0.0f, pool.settings.offset);
    CHECK(where && sameMatrix(draws[0].model, *where));
    CHECK(draws[0].color == spawn.color);
    CHECK(draws[0].look < pool.Looks().size() && pool.Looks()[draws[0].look].material.empty());
    // A second of the same plain kind shares the look.
    CHECK(pool.Spawn(registry, plain({2.0f, 0.0f, 0.0f})));
    CHECK(pool.Looks().size() == 1 && gather(registry).size() == 2);
}

void testAPoolDefaultsTheSizeAndTheLife() {
    entt::registry registry;
    DecalPool& pool = DecalPool::For(registry);
    CHECK(test::nearly(pool.settings.size, 0.15f) && pool.settings.lifetimeTicks == 1800u && pool.settings.fadeTicks == 120u);
    CHECK(pool.settings.capacity == 256u && pool.settings.sortLayer == -1);
    pool.settings.size = 0.5f;
    pool.settings.lifetimeTicks = 100;
    pool.settings.fadeTicks = 10;
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    CHECK(pool.Spawn(registry, plain({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.0f)));   // size 0: the pool's
    std::vector<DecalDraw> draws = gather(registry);
    CHECK(draws.size() == 1 && test::nearly(glm::length(axis(draws[0].model, 0)), 0.5f));
    clock.tick = 99;
    draws = gather(registry);
    CHECK_MSG(draws.size() == 1 && test::nearly(draws[0].color.a, 0.1f), draws.empty() ? std::string("gone") : std::to_string(draws[0].color.a));
    clock.tick = 100;
    CHECK(gather(registry).empty());
}

void testTheOldestIsDroppedPastTheCapacity() {
    entt::registry registry;
    DecalPool& pool = DecalPool::For(registry);
    pool.settings.capacity = 3;
    for (int i = 1; i <= 5; ++i) CHECK(pool.Spawn(registry, plain({static_cast<float>(i), 0.0f, 0.0f})));
    CHECK(pool.Live() == 3 && pool.Evicted() == 2 && pool.Spawned() == 5);
    std::vector<DecalDraw> draws = gather(registry);
    CHECK(draws.size() == 3);
    // The control: what survives is the newest three, oldest of them first.
    for (std::size_t i = 0; i < draws.size(); ++i) CHECK_MSG(test::nearly(apply(draws[i].model, glm::vec3(0.0f)).x, 3.0f + static_cast<float>(i)), show(apply(draws[i].model, glm::vec3(0.0f))));
    // A smaller capacity is taken up at the next prune, a capacity of 0 holds nothing.
    pool.settings.capacity = 1;
    pool.Prune(registry);
    draws = gather(registry);
    CHECK(pool.Live() == 1 && draws.size() == 1 && test::nearly(apply(draws[0].model, glm::vec3(0.0f)).x, 5.0f));
    pool.settings.capacity = 0;
    CHECK(!pool.Spawn(registry, plain({9.0f, 0.0f, 0.0f})));
    pool.Prune(registry);
    CHECK(pool.Live() == 0 && gather(registry).empty());
}

void testADecalFadesAndEnds() {
    CHECK(Decals::Fade(0, 100, 20).has_value() && test::nearly(*Decals::Fade(0, 100, 20), 1.0f));
    CHECK(test::nearly(*Decals::Fade(80, 100, 20), 1.0f));
    CHECK(test::nearly(*Decals::Fade(90, 100, 20), 0.5f));
    CHECK(test::nearly(*Decals::Fade(99, 100, 20), 0.05f));
    CHECK(!Decals::Fade(100, 100, 20).has_value() && !Decals::Fade(1000, 100, 20).has_value());
    CHECK(Decals::Fade(99, 100, 0).has_value() && test::nearly(*Decals::Fade(99, 100, 0), 1.0f) && !Decals::Fade(100, 100, 0).has_value());
    CHECK(Decals::Fade(1000000, 0, 20).has_value() && test::nearly(*Decals::Fade(1000000, 0, 20), 1.0f));   // lifetime 0: until dropped
    CHECK(test::nearly(*Decals::Fade(0, 10, 20), 0.5f));   // a fade longer than the life starts part way

    entt::registry registry;
    CHECK(Decals::WorldTick(registry) == 0);
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    clock.tick = 100;
    clock.heldTicks = 30;
    CHECK(Decals::WorldTick(registry) == 70);
    clock.heldTicks = 200;
    CHECK(Decals::WorldTick(registry) == 0);
}

void testAHitStopHoldsADecalAndAClockTurnedBackDropsIt() {
    entt::registry registry;
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    DecalPool& pool = DecalPool::For(registry);
    DecalSpawn spawn = plain({0.0f, 0.0f, 0.0f});
    spawn.lifetimeTicks = 100;
    spawn.fadeTicks = 0;
    CHECK(pool.Spawn(registry, spawn));
    clock.tick = 200;
    clock.heldTicks = 150;   // fifty ticks of world time
    CHECK(gather(registry).size() == 1);
    // The control: the same ticks with none held end it.
    clock.heldTicks = 0;
    CHECK(gather(registry).empty());
    pool.Prune(registry);
    CHECK(pool.Live() == 0);
    // A clock set back (a checkpoint restored) drops what was made after the tick it is now at.
    clock.tick = 500;
    CHECK(pool.Spawn(registry, spawn));
    clock.tick = 400;
    CHECK(gather(registry).empty());
    pool.Prune(registry);
    CHECK(pool.Live() == 0);
}

// --- what a decal rides ------------------------------------------------------------------------------------------------------------------

void testADecalRidesWhatItIsOn() {
    entt::registry registry;
    const entt::entity door = makeEntity(registry, {2.0f, 0.0f, 0.0f}, 1.5707963f, {2.0f, 1.0f, 3.0f});
    DecalPool& pool = DecalPool::For(registry);
    DecalSpawn spawn = plain({2.0f, 0.5f, 1.0f}, {0.0f, 0.0f, 1.0f});
    spawn.on = door;
    CHECK(pool.Spawn(registry, spawn));
    const auto where = Decals::Placement(spawn.point, spawn.normal, spawn.size, 0.0f, pool.settings.offset);
    std::vector<DecalDraw> draws = gather(registry);
    CHECK(where && draws.size() == 1 && sameMatrix(draws[0].model, *where));   // unmoved: just where it was put
    CHECK(draws.size() == 1 && draws[0].on == door);

    // The door moves and turns: the decal is at the same place on it.
    const glm::mat4 before = TransformSystem::CurrentWorldMatrix(registry, door);
    TransformComponent& t = registry.get<TransformComponent>(door);
    t.position = {2.0f, 3.0f, -1.0f};
    t.rotation = {0.0f, 3.1415926f, 0.0f};
    TransformSystem::UpdateWorldTransforms(registry);
    const glm::mat4 after = TransformSystem::CurrentWorldMatrix(registry, door);
    draws = gather(registry);
    CHECK(where && draws.size() == 1 && sameMatrix(draws[0].model, after * glm::inverse(before) * *where));
    CHECK_MSG(draws.size() == 1 && !sameMatrix(draws[0].model, *where), "the door did move");
    if (where && draws.size() == 1) {
        // Its place on the door, in the door's own space, is what it was.
        CHECK(nearVec(apply(glm::inverse(after), apply(draws[0].model, glm::vec3(0.0f))), apply(glm::inverse(before), apply(*where, glm::vec3(0.0f)))));
    }
    // The control: a decal that is on nothing stays where it was.
    CHECK(pool.Spawn(registry, plain({7.0f, 0.0f, 0.0f})));
    t.position = {0.0f, 0.0f, 0.0f};
    TransformSystem::UpdateWorldTransforms(registry);
    draws = gather(registry);
    CHECK(draws.size() == 2 && nearVec(apply(draws[1].model, glm::vec3(0.0f)), {7.0f, pool.settings.offset, 0.0f}));
}

// A mark on a unit the fog hides (HS12) would show where it is: it is not drawn while the unit is hidden, and is again when it is seen. A unit's collider may be a root
// with nothing drawn and its mesh a child: the mark on the root is hidden with it.
void testNoDecalIsDrawnOnWhatTheFogHides() {
    for (const bool rootDrawn : {true, false}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        VisionConfig config;
        config.bounds.origin = glm::vec3(-32.0f, 0.0f, -32.0f);
        config.width = 64;
        config.height = 64;
        config.period = 1;
        CHECK(VisionSystem::Configure(registry, config));
        const entt::entity tank = makeEntity(registry, {0.0f, 0.0f, 0.0f});
        registry.emplace<VisionComponent>(tank, VisionComponent{1, 4.0f, 1.7f});
        EntityIds::Assign(registry, tank);
        entt::entity mesh = tank;
        if (!rootDrawn) {
            mesh = makeEntity(registry, {0.0f, 0.0f, 0.0f});
            registry.emplace<HierarchyComponent>(mesh, HierarchyComponent{tank});
        }
        registry.emplace<RenderableComponent>(mesh);
        DecalPool& pool = DecalPool::For(registry);
        DecalSpawn spawn = plain({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
        spawn.on = tank;
        CHECK(pool.Spawn(registry, spawn));
        CHECK(gather(registry).size() == 1);

        VisionSystem::Update(registry);
        FogHider hider;
        hider.Apply(registry, 0);
        CHECK_MSG(gather(registry).empty(), rootDrawn ? "drawn root" : "root with nothing drawn");
        CHECK(pool.Live() == 1);

        const entt::entity scout = makeEntity(registry, {3.0f, 0.0f, 0.0f});
        registry.emplace<VisionComponent>(scout, VisionComponent{0, 10.0f, 1.7f});
        EntityIds::Assign(registry, scout);
        VisionSystem::Update(registry);
        hider.Apply(registry, 0);
        CHECK_MSG(gather(registry).size() == 1, "seen, the mark is back");

        registry.destroy(scout);
        VisionSystem::Update(registry);
        hider.Apply(registry, 0);
        CHECK(gather(registry).empty());
        hider.Restore(registry);
        CHECK_MSG(gather(registry).size() == 1, "with the hider put back, the mark is drawn");
    }
}

void testADecalGoesWithItsSurface() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity wall = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    EntityIds::Assign(registry, wall);
    DecalPool& pool = DecalPool::For(registry);
    DecalSpawn spawn = plain({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    spawn.on = wall;
    CHECK(pool.Spawn(registry, spawn));
    // Switched off it is hidden and kept; on again it is back.
    CHECK(Activation::SetActive(registry, wall, false));
    CHECK(gather(registry).empty());
    pool.Prune(registry);
    CHECK(pool.Live() == 1);
    CHECK(Activation::SetActive(registry, wall, true));
    CHECK(gather(registry).size() == 1);
    // Destroyed, it takes its decals with it.
    registry.destroy(wall);
    CHECK(gather(registry).empty());
    pool.Prune(registry);
    CHECK(pool.Live() == 0);

    // The same handle made again is another thing, with another id: its predecessor's decal does not come back on it.
    const entt::entity first = makeEntity(registry, {1.0f, 0.0f, 0.0f});
    EntityIds::Assign(registry, first);
    spawn.on = first;
    CHECK(pool.Spawn(registry, spawn));
    registry.destroy(first);
    const entt::entity again = registry.create(first);
    registry.emplace<TransformComponent>(again);
    EntityIds::Assign(registry, again);
    CHECK_MSG(again == first, "the handle was reused");
    CHECK(gather(registry).empty());
    pool.Prune(registry);
    CHECK(pool.Live() == 0);
}

void testNoDecalOnASkinOrAGoneEntity() {
    entt::registry registry;
    DecalPool& pool = DecalPool::For(registry);
    const entt::entity skin = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    registry.emplace<SkinnedMeshComponent>(skin);
    DecalSpawn spawn = plain({0.0f, 0.0f, 0.0f});
    spawn.on = skin;
    CHECK(!pool.Spawn(registry, spawn));
    const entt::entity animated = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    registry.emplace<AnimatorComponent>(animated);
    spawn.on = animated;
    CHECK(!pool.Spawn(registry, spawn));
    const entt::entity gone = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    registry.destroy(gone);
    spawn.on = gone;
    CHECK(!pool.Spawn(registry, spawn));
    CHECK(pool.Live() == 0 && pool.Spawned() == 0);
    // Nor on what carries a skin further down, or hit zones: a root with its capsule over an animated child is a character.
    const entt::entity root = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    const entt::entity child = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    registry.emplace<HierarchyComponent>(child).parent = root;
    registry.emplace<AnimatorComponent>(child);
    spawn.on = root;
    CHECK(!pool.Spawn(registry, spawn));
    const entt::entity zoned = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    registry.emplace<HitboxSetComponent>(zoned);
    spawn.on = zoned;
    CHECK(!pool.Spawn(registry, spawn));
    CHECK(pool.Live() == 0);
    // The control: the same spawn on a plain entity is made.
    spawn.on = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    CHECK(pool.Spawn(registry, spawn));
    CHECK(pool.Live() == 1);
}

void testAReplacedSceneEmptiesThePoolAndKeepsItsSettings() {
    entt::registry registry;
    SceneGeneration& generation = registry.ctx().emplace<SceneGeneration>();
    DecalPool& pool = DecalPool::For(registry);
    pool.settings.capacity = 7;
    CHECK(pool.Spawn(registry, plain({0.0f, 0.0f, 0.0f})));
    CHECK(DecalPool::For(registry).Live() == 1);
    ++generation.value;
    CHECK(DecalPool::Find(registry) != nullptr && DecalPool::Find(registry)->Live() == 0);
    CHECK(DecalPool::For(registry).settings.capacity == 7u && DecalPool::For(registry).Looks().empty());
    CHECK(pool.Spawn(registry, plain({0.0f, 0.0f, 0.0f})));
    CHECK(pool.Live() == 1);
}

// --- materials ---------------------------------------------------------------------------------------------------------------------------

void testADecalShowsItsMaterial() {
    const std::string path = writeMaterial("supersonic_decal_red.material",
                                           R"({"Version": 2, "Material": "red", "Albedo": [1.0, 0.5, 0.25, 1.0], "Roughness": 0.3, "Metallic": 0.75})");
    entt::registry registry;
    DecalPool& pool = DecalPool::For(registry);
    DecalSpawn spawn = plain({0.0f, 0.0f, 0.0f});
    spawn.material = path;
    spawn.color = glm::vec4(0.5f, 1.0f, 1.0f, 0.5f);
    CHECK(pool.Spawn(registry, spawn));
    CHECK(pool.Spawn(registry, spawn));
    CHECK(pool.Looks().size() == 1 && pool.Looks()[0].material == path);
    CHECK(test::nearly(pool.Looks()[0].asset.roughness, 0.3f) && test::nearly(pool.Looks()[0].asset.metallic, 0.75f));
    const std::vector<DecalDraw> draws = gather(registry);
    CHECK_MSG(draws.size() == 2 && nearVec(glm::vec3(draws[0].color), {0.5f, 0.5f, 0.25f}) && test::nearly(draws[0].color.a, 0.5f),
              draws.empty() ? std::string("nothing") : show(glm::vec3(draws[0].color)));
    // A material that is not there, or does not parse, spawns nothing.
    DecalSpawn missing = spawn;
    missing.material = path + ".none";
    CHECK(!pool.Spawn(registry, missing));
    missing.material = writeMaterial("supersonic_decal_broken.material", "{ not json");
    CHECK(!pool.Spawn(registry, missing));
    CHECK(pool.Live() == 2 && pool.Looks().size() == 1);
}

// --- the surface table --------------------------------------------------------------------------------------------------------------------

void testASurfaceEntrysDecalIsSpawnedAsItSays() {
    const std::string path = writeMaterial("supersonic_decal_hole.material", R"({"Version": 2, "Material": "hole", "Albedo": [0.1, 0.1, 0.1, 1.0]})");
    SurfaceEntry entry;
    entry.name = "metal";
    entry.decal = path;
    entry.decalSize = 0.3f;
    entry.decalTicks = 50;

    entt::registry registry;
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    DecalSite site;
    site.point = glm::vec3(1.0f, 0.0f, 0.0f);
    site.normal = glm::vec3(1.0f, 0.0f, 0.0f);
    site.counter = 12;
    site.key = 34;
    CHECK(Decals::SpawnForSurface(registry, entry, site));
    std::vector<DecalDraw> draws = gather(registry);
    CHECK(draws.size() == 1 && test::nearly(glm::length(axis(draws[0].model, 0)), 0.3f));
    CHECK(draws.size() == 1 && nearVec(apply(draws[0].model, glm::vec3(0.0f)), {1.002f, 0.0f, 0.0f}));
    CHECK(draws.size() == 1 && nearVec(glm::normalize(axis(draws[0].model, 2)), {1.0f, 0.0f, 0.0f}));
    clock.tick = 49;
    CHECK(gather(registry).size() == 1);
    clock.tick = 50;
    CHECK(gather(registry).empty());

    // Unset numbers are the pool's.
    entry.decalSize = 0.0f;
    entry.decalTicks = 0;
    entt::registry plainOne;
    SimulationClock& later = plainOne.ctx().emplace<SimulationClock>();
    CHECK(Decals::SpawnForSurface(plainOne, entry, site));
    draws = gather(plainOne);
    CHECK(draws.size() == 1 && test::nearly(glm::length(axis(draws[0].model, 0)), DecalSettings{}.size));
    later.tick = DecalSettings{}.lifetimeTicks - 1;
    CHECK(gather(plainOne).size() == 1);
    later.tick = DecalSettings{}.lifetimeTicks;
    CHECK(gather(plainOne).empty());

    // No decal, nothing: not even a pool.
    entt::registry none;
    entry.decal.clear();
    CHECK(!Decals::SpawnForSurface(none, entry, site) && DecalPool::Find(none) == nullptr);
}

// A life shorter than the pool's fade (120 ticks) is faded over the whole of it, from opaque: a surface table has no fade key, and a mark that is born see-through is not what it asked for.
void testAShortLivedDecalStartsOpaque() {
    const std::string path = writeMaterial("supersonic_decal_hole.material", R"({"Version": 2, "Material": "hole"})");
    const auto alphaAt = [](entt::registry& registry, uint64_t tick) {
        registry.ctx().get<SimulationClock>().tick = tick;
        const std::vector<DecalDraw> draws = gather(registry);
        return draws.size() == 1 ? draws[0].color.a : -1.0f;
    };
    DecalSite site;
    site.point = glm::vec3(1.0f, 0.0f, 0.0f);
    site.normal = glm::vec3(1.0f, 0.0f, 0.0f);

    for (const uint32_t ticks : {30u, 60u}) {
        SurfaceEntry entry;
        entry.decal = path;
        entry.decalTicks = ticks;
        entt::registry registry;
        registry.ctx().emplace<SimulationClock>();
        CHECK(Decals::SpawnForSurface(registry, entry, site));
        CHECK_MSG(test::nearly(alphaAt(registry, 0), 1.0f), std::to_string(ticks) + " ticks: born at " + std::to_string(alphaAt(registry, 0)));
        CHECK(test::nearly(alphaAt(registry, ticks / 2), 0.5f));
        CHECK(alphaAt(registry, ticks) < 0.0f);   // gone at its lifetime
    }

    // The pool's own life set below its fade is the same.
    entt::registry pool;
    pool.ctx().emplace<SimulationClock>();
    DecalPool::For(pool).settings.lifetimeTicks = 40;
    CHECK(DecalPool::For(pool).Spawn(pool, plain({0.0f, 0.0f, 0.0f})));
    CHECK(test::nearly(alphaAt(pool, 0), 1.0f));

    // A spawn that says how long to fade is taken at its word.
    entt::registry asked;
    asked.ctx().emplace<SimulationClock>();
    DecalSpawn spawn = plain({0.0f, 0.0f, 0.0f});
    spawn.lifetimeTicks = 30;
    spawn.fadeTicks = 60;
    CHECK(DecalPool::For(asked).Spawn(asked, spawn));
    CHECK(test::nearly(alphaAt(asked, 0), 0.5f));
}

void testTheRollDiffersFromHitToHitAndRepeats() {
    const std::string path = writeMaterial("supersonic_decal_hole.material", R"({"Version": 2, "Material": "hole"})");
    SurfaceEntry entry;
    entry.name = "metal";
    entry.decal = path;
    DecalSite site;
    site.normal = glm::vec3(0.0f, 0.0f, 1.0f);
    const auto history = [&](std::uint64_t counter, std::uint64_t key) {
        entt::registry registry;
        std::vector<glm::mat4> models;
        for (int i = 0; i < 3; ++i) {
            site.counter = counter;
            site.key = key;
            CHECK(Decals::SpawnForSurface(registry, entry, site));
        }
        for (const DecalDraw& d : gather(registry)) models.push_back(d.model);
        return models;
    };
    const std::vector<glm::mat4> one = history(5, 6);
    const std::vector<glm::mat4> two = history(5, 6);
    CHECK(one.size() == 3 && two.size() == 3);
    if (one.size() == 3 && two.size() == 3) {
        for (int i = 0; i < 3; ++i) CHECK(sameMatrix(one[i], two[i], 0.0f));
        CHECK_MSG(!sameMatrix(one[0], one[1]) && !sameMatrix(one[1], one[2]), "three hits of one kind turn three ways");
    }
    const std::vector<glm::mat4> other = history(6, 6);
    CHECK(other.size() == 3 && one.size() == 3 && !sameMatrix(one[0], other[0]));
    const std::vector<glm::mat4> whose = history(5, 7);
    CHECK(whose.size() == 3 && one.size() == 3 && !sameMatrix(one[0], whose[0]));
}

void testAHitscanHitReadsTheGamesTable() {
    const std::string path = writeMaterial("supersonic_decal_hole.material", R"({"Version": 2, "Material": "hole"})");
    entt::registry registry;
    SurfaceEntry entry;
    entry.id = 4;
    entry.name = "stone";
    entry.decal = path;
    CHECK(SurfaceLibrary::For(registry).Table().Set(entry));
    const entt::entity wall = makeEntity(registry, {2.0f, 0.0f, 0.0f});
    PhysicsSystem::RayHit hit;
    hit.entity = wall;
    hit.point = glm::vec3(1.5f, 0.0f, 0.0f);
    hit.normal = glm::vec3(-1.0f, 0.0f, 0.0f);
    hit.surface = 4;
    CHECK(!Decals::SpawnForHit(registry, hit, 1, 2));   // a miss
    hit.hit = true;
    hit.isTrigger = true;
    CHECK(!Decals::SpawnForHit(registry, hit, 1, 2));
    hit.isTrigger = false;
    hit.startsInside = true;
    CHECK(!Decals::SpawnForHit(registry, hit, 1, 2));
    hit.startsInside = false;
    hit.surface = 9;   // nothing in the table says decal for it
    CHECK(!Decals::SpawnForHit(registry, hit, 1, 2));
    hit.surface = 4;
    CHECK(Decals::SpawnForHit(registry, hit, 1, 2));
    const std::vector<DecalDraw> draws = gather(registry);
    CHECK(draws.size() == 1 && draws[0].on == wall && nearVec(apply(draws[0].model, glm::vec3(0.0f)), {1.498f, 0.0f, 0.0f}));
}

// --- what the renderer is handed ---------------------------------------------------------------------------------------------------------

void testADecalsPushRecordCarriesItsColourAndItsMaterial() {
    DecalDraw draw;
    draw.model = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f));
    draw.color = glm::vec4(0.5f, 0.25f, 1.0f, 0.75f);
    DecalLook look;
    look.asset.roughness = 0.3f;
    look.asset.metallic = 0.6f;
    look.asset.ao = 0.9f;
    look.asset.occlusionStrength = 0.4f;
    const PushConstantData push = RenderSystem::DecalRecord(draw, look, 5);
    CHECK(push.model == draw.model && push.albedoColor == draw.color && push.probeIndex == 5);
    CHECK(push.material == glm::vec4(0.3f, 0.6f, 0.9f, 0.0f));
    CHECK(test::nearly(push.emissive.x, 0.0f) && test::nearly(push.emissive.w, 0.4f));
    CHECK(push.flags == 0 && push.skinPaletteBase == -1);
    draw.unlit = true;
    draw.blend = MaterialComponent::BlendMode::Premultiplied;
    const PushConstantData flat = RenderSystem::DecalRecord(draw, look, 0);
    CHECK(flat.flags == (PushConstantData::kUnlit | PushConstantData::kPremultiplied));
    draw.blend = MaterialComponent::BlendMode::Additive;
    CHECK(RenderSystem::DecalRecord(draw, look, 0).flags == PushConstantData::kUnlit);
}

// --- the simulation is not touched -------------------------------------------------------------------------------------------------------

void testDecalsAreOutsideTheStateHash() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity crate = makeEntity(registry, {1.0f, 2.0f, 3.0f});
    EntityIds::Assign(registry, crate);
    registry.emplace<RigidBodyComponent>(crate);
    registry.ctx().emplace<SimulationClock>();
    const uint64_t before = StateHash::Compute(registry);
    DecalPool& pool = DecalPool::For(registry);
    DecalSpawn spawn = plain({1.0f, 2.0f, 3.5f}, {0.0f, 0.0f, 1.0f});
    spawn.on = crate;
    for (int i = 0; i < 10; ++i) CHECK(pool.Spawn(registry, spawn));
    CHECK(pool.Live() == 10);
    CHECK(StateHash::Compute(registry) == before);
    // The control: the same hash does see the crate move.
    registry.get<RigidBodyComponent>(crate).velocity.x += 1.0f;
    CHECK(StateHash::Compute(registry) != before);
}

} // namespace

static void runTests() {
    testADecalLiesOnItsSurface();
    testWhichWayUpAndTheRoll();
    testAPlaceThatCannotBeUsedGivesNothing();
    testThePoolIsOnePerRegistryAndASpawnShowsInIt();
    testAPoolDefaultsTheSizeAndTheLife();
    testTheOldestIsDroppedPastTheCapacity();
    testADecalFadesAndEnds();
    testAHitStopHoldsADecalAndAClockTurnedBackDropsIt();
    testADecalRidesWhatItIsOn();
    testADecalGoesWithItsSurface();
    testNoDecalIsDrawnOnWhatTheFogHides();
    testNoDecalOnASkinOrAGoneEntity();
    testAReplacedSceneEmptiesThePoolAndKeepsItsSettings();
    testADecalShowsItsMaterial();
    testADecalsPushRecordCarriesItsColourAndItsMaterial();
    testASurfaceEntrysDecalIsSpawnedAsItSays();
    testAShortLivedDecalStartsOpaque();
    testTheRollDiffersFromHitToHitAndRepeats();
    testAHitscanHitReadsTheGamesTable();
    testDecalsAreOutsideTheStateHash();
}

TEST_MAIN("test_decals", 248)
