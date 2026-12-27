// DECALS (HP4, core/Decals.hpp): where a decal is put, how long it lasts, what the pool drops, what it rides and that none of it moves the simulation.
//
// Everything here is CPU: the placement, the pool, what is gathered to draw. That a decal reaches the screen is test_gpupass's.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/Decals.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/PlayMode.hpp"
#include "core/ScriptEngine.hpp"
#include "core/HitboxSystem.hpp"
#include "core/Json.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RuntimeState.hpp"
#include "core/SurfaceTable.hpp"
#include "core/RenderSystem.hpp"
#include "core/SceneMembership.hpp"
#include "core/SceneSerializer.hpp"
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
    // The turn is DetMath's, bit for bit, as the tick that places a decal needs: 47/1024 is a roll at which glibc's sinf and DetMath's differ in the last bit.
    const float odd = 47.0f / 1024.0f;
    const auto rolled = Decals::Placement(glm::vec3(0.0f), {0.0f, 0.0f, 1.0f}, 1.0f, odd, 0.0f);
    CHECK(rolled && axis(*rolled, 0).x == DetMath::cos(odd) && axis(*rolled, 0).y == DetMath::sin(odd));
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

// --- a decal as an entity (DecalComponent) ------------------------------------------------------------------------------------------------

// The pool's housekeeping and then what there is to draw, as the renderer does it: the pool is made for a world that only has components.
std::vector<DecalDraw> drawn(entt::registry& registry) {
    DecalPool::For(registry).Prune(registry);
    return gather(registry);
}

entt::entity makeDecal(entt::registry& registry, const glm::vec3& position, const DecalComponent& decal = DecalComponent{}) {
    const entt::entity e = makeEntity(registry, position);
    // The quad is in the entity's XY plane: turned to lie flat, its +Z up.
    registry.get<TransformComponent>(e).rotation = glm::vec3(-1.5707963f, 0.0f, 0.0f);
    registry.emplace<DecalComponent>(e, decal);
    return e;
}

void testADecalComponentIsDrawnWhereItsEntityIs() {
    entt::registry registry;
    CHECK(drawn(registry).empty());
    DecalComponent decal;
    decal.size = glm::vec2(2.0f, 0.5f);
    decal.color = glm::vec4(0.5f, 0.25f, 1.0f, 0.5f);
    const entt::entity e = makeDecal(registry, {1.0f, 2.0f, 3.0f}, decal);
    const std::vector<DecalDraw> draws = drawn(registry);
    CHECK(draws.size() == 1);
    if (draws.size() != 1) return;
    CHECK_MSG(nearVec(apply(draws[0].model, glm::vec3(0.0f)), {1.0f, 2.002f, 3.0f}), show(apply(draws[0].model, glm::vec3(0.0f))));
    CHECK_MSG(nearVec(axis(draws[0].model, 0), {2.0f, 0.0f, 0.0f}), show(axis(draws[0].model, 0)));
    CHECK_MSG(nearVec(axis(draws[0].model, 1), {0.0f, 0.0f, -0.5f}), show(axis(draws[0].model, 1)));
    CHECK_MSG(nearVec(glm::normalize(axis(draws[0].model, 2)), {0.0f, 1.0f, 0.0f}), show(axis(draws[0].model, 2)));
    CHECK(draws[0].color == decal.color);
    CHECK(draws[0].look < DecalPool::For(registry).Looks().size() && DecalPool::For(registry).Looks()[draws[0].look].material.empty());
    // The pool's records are its own: a component is not one.
    CHECK(DecalPool::For(registry).Live() == 0);
    // The entity's scale grows the decal, a level's way of sizing it with the gizmo.
    registry.get<TransformComponent>(e).scale = glm::vec3(2.0f);
    const std::vector<DecalDraw> larger = drawn(registry);
    CHECK(larger.size() == 1 && nearVec(axis(larger[0].model, 0), {4.0f, 0.0f, 0.0f}) && nearVec(apply(larger[0].model, glm::vec3(0.0f)), {1.0f, 2.002f, 3.0f}));
    // A size that cannot be used draws nothing.
    registry.get<DecalComponent>(e).size = glm::vec2(0.0f, 1.0f);
    CHECK(drawn(registry).empty());
}

void testADecalComponentHidesAndShowsWithItsEntity() {
    entt::registry registry;
    const entt::entity wall = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    const entt::entity e = makeDecal(registry, {0.0f, 1.0f, 0.0f});
    registry.emplace<HierarchyComponent>(e, wall);
    CHECK(drawn(registry).size() == 1);
    CHECK(Activation::SetActive(registry, wall, false));
    CHECK(drawn(registry).empty());
    CHECK(Activation::SetActive(registry, wall, true));
    CHECK(drawn(registry).size() == 1);
    // What it hangs on is destroyed: it goes with it, and does not jump to where its own numbers put it.
    registry.destroy(wall);
    CHECK(drawn(registry).empty());
}

void testADecalComponentsLifeCountsFromWhenItIsFirstSeen() {
    entt::registry registry;
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    clock.tick = 1000;   // a level loaded beside a running one, or a prefab spawned late, is born when it appears
    DecalComponent decal;
    decal.lifetimeTicks = 100;
    decal.fadeTicks = 20;
    makeDecal(registry, {0.0f, 0.0f, 0.0f}, decal);
    std::vector<DecalDraw> draws = drawn(registry);
    CHECK(draws.size() == 1 && test::nearly(draws[0].color.a, 1.0f));
    clock.tick = 1090;
    draws = drawn(registry);
    CHECK_MSG(draws.size() == 1 && test::nearly(draws[0].color.a, 0.5f), draws.empty() ? std::string("gone") : std::to_string(draws[0].color.a));
    clock.tick = 1100;
    CHECK(drawn(registry).empty());
    // It stays an entity: the pool never destroys one.
    CHECK(registry.view<DecalComponent>().size() == 1);
    // Born on a tick it says, which is what a saved game restores.
    entt::registry other;
    SimulationClock& later = other.ctx().emplace<SimulationClock>();
    later.tick = 20;
    decal.born = 5;
    decal.lifetimeTicks = 10;
    makeDecal(other, {0.0f, 0.0f, 0.0f}, decal);
    CHECK(drawn(other).empty());
    later.tick = 14;
    CHECK(drawn(other).size() == 1);
    // A lifetime of 0 stays.
    entt::registry forever;
    SimulationClock& longAfter = forever.ctx().emplace<SimulationClock>();
    makeDecal(forever, {0.0f, 0.0f, 0.0f});
    CHECK(drawn(forever).size() == 1);
    longAfter.tick = 1000000;
    CHECK(drawn(forever).size() == 1);
}

// A decal that starts its life when first drawn has not started it while nothing can draw it: switched off, or on what the fog hides.
void testADecalNoOneCanSeeHasNotStartedItsLife() {
    DecalComponent decal;
    decal.lifetimeTicks = 100;
    decal.fadeTicks = 0;
    {
        entt::registry registry;
        SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
        const entt::entity e = makeDecal(registry, {0.0f, 0.0f, 0.0f}, decal);
        CHECK(Activation::SetActive(registry, e, false));
        CHECK(drawn(registry).empty());
        clock.tick = 500;
        CHECK(Activation::SetActive(registry, e, true));
        const std::vector<DecalDraw> draws = drawn(registry);
        CHECK_MSG(draws.size() == 1 && test::nearly(draws.front().color.a, 1.0f), "switched off until now: its life begins now");
        clock.tick = 599;
        CHECK(drawn(registry).size() == 1);
        clock.tick = 600;
        CHECK(drawn(registry).empty());
    }
    {
        // The control: seen once, a switched-off decal's life goes on.
        entt::registry registry;
        SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
        const entt::entity e = makeDecal(registry, {0.0f, 0.0f, 0.0f}, decal);
        CHECK(drawn(registry).size() == 1);
        CHECK(Activation::SetActive(registry, e, false));
        clock.tick = 500;
        CHECK(Activation::SetActive(registry, e, true));
        CHECK(drawn(registry).empty());
    }
    {
        // On a unit the fog hides.
        entt::registry registry;
        EntityIds::Attach(registry);
        SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
        VisionConfig config;
        config.bounds.origin = glm::vec3(-32.0f, 0.0f, -32.0f);
        config.width = 64;
        config.height = 64;
        config.period = 1;
        CHECK(VisionSystem::Configure(registry, config));
        const entt::entity tank = makeEntity(registry, {0.0f, 0.0f, 0.0f});
        registry.emplace<VisionComponent>(tank, VisionComponent{1, 4.0f, 1.7f});
        registry.emplace<RenderableComponent>(tank);
        EntityIds::Assign(registry, tank);
        const entt::entity e = makeDecal(registry, {0.0f, 0.0f, 0.0f}, decal);
        registry.emplace<HierarchyComponent>(e, tank);
        VisionSystem::Update(registry);
        FogHider hider;
        hider.Apply(registry, 0);
        CHECK(drawn(registry).empty());
        clock.tick = 500;
        const entt::entity scout = makeEntity(registry, {3.0f, 0.0f, 0.0f});
        registry.emplace<VisionComponent>(scout, VisionComponent{0, 10.0f, 1.7f});
        EntityIds::Assign(registry, scout);
        VisionSystem::Update(registry);
        hider.Apply(registry, 0);
        const std::vector<DecalDraw> draws = drawn(registry);
        CHECK_MSG(draws.size() == 1 && test::nearly(draws.front().color.a, 1.0f), "seen now: its life begins now");
    }
}

// What a draw of `color` among `draws` shows, or nothing: several decals on one entity are told apart by their colour.
std::optional<float> alphaOf(const std::vector<DecalDraw>& draws, const glm::vec3& color) {
    for (const DecalDraw& draw : draws)
        if (nearVec(glm::vec3(draw.color), color)) return draw.color.a;
    return std::nullopt;
}

// A load that starts the world's clock again and keeps entities (a Switch with a PersistOnLoad survivor) carries the age of a kept decal over: its life is neither stretched nor cut.
void testAKeptDecalKeepsItsAgeAcrossASwitch() {
    const std::string path = "test_decals_switch_tmp.scene";
    {
        entt::registry level;
        EntityIds::Attach(level);
        EntityIds::Assign(level, makeEntity(level, {5.0f, 0.0f, 0.0f}));
        CHECK(SceneSerializer::Serialize(level, path).ok);
    }
    const glm::vec3 live(1.0f, 0.0f, 0.0f);
    const glm::vec3 spent(0.0f, 1.0f, 0.0f);
    const glm::vec3 forever(0.0f, 0.0f, 1.0f);
    const glm::vec3 seen(1.0f, 1.0f, 0.0f);
    const glm::vec3 unseen(0.0f, 1.0f, 1.0f);
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.ctx().emplace<SimulationClock>().tick = 6000;
    const entt::entity player = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    EntityIds::Assign(registry, player);
    registry.emplace<PersistOnLoadComponent>(player);
    const auto place = [&](const glm::vec3& color, std::uint32_t lifetime) {
        DecalSpawn spawn = plain({0.0f, 1.0f, 0.0f});
        spawn.on = player;
        spawn.color = glm::vec4(color, 1.0f);
        spawn.lifetimeTicks = lifetime;
        spawn.fadeTicks = 30;
        CHECK(registry.valid(Decals::Place(registry, spawn)));
    };
    place(live, 120);
    place(spent, 50);   // over by the time of the switch
    place(forever, 0);
    const auto authored = [&](const glm::vec3& color) {
        DecalComponent decal;
        decal.color = glm::vec4(color, 1.0f);
        decal.lifetimeTicks = 120;
        decal.fadeTicks = 30;
        const entt::entity e = makeDecal(registry, {0.0f, 1.0f, 0.0f}, decal);
        registry.emplace<HierarchyComponent>(e, player);
        return e;
    };
    authored(seen);
    const entt::entity hidden = authored(unseen);
    CHECK(Activation::SetActive(registry, hidden, false));
    CHECK(drawn(registry).size() == 4);
    registry.ctx().get<SimulationClock>().tick = 6110;
    std::vector<DecalDraw> draws = drawn(registry);
    CHECK(draws.size() == 3);
    CHECK(alphaOf(draws, live) && test::nearly(*alphaOf(draws, live), 10.0f / 30.0f));

    const SerializationResult result = SceneSerializer::Deserialize(registry, path, LoadMode::Switch);
    std::filesystem::remove(path);
    CHECK_MSG(result.ok, result.message);
    SimulationClock& clock = registry.ctx().get<SimulationClock>();
    CHECK(clock.tick == 0 && registry.valid(player));
    const auto expect = [&](std::uint64_t tick, const char* when) {
        clock.tick = tick;
        draws = drawn(registry);
        const float left = static_cast<float>(10 - std::min<std::uint64_t>(tick, 10)) / 30.0f;
        for (const glm::vec3& color : {live, seen}) {
            const std::optional<float> alpha = alphaOf(draws, color);
            CHECK_MSG(tick < 10 ? alpha && test::nearly(*alpha, left) : !alpha, std::string(when) + " " + (alpha ? std::to_string(*alpha) : std::string("not drawn")));
        }
        CHECK_MSG(!alphaOf(draws, spent), when);
        CHECK_MSG(alphaOf(draws, forever) && test::nearly(*alphaOf(draws, forever), 1.0f), when);
    };
    expect(0, "at the switch");
    expect(4, "four ticks on");
    // What was never drawn has its whole life ahead.
    clock.tick = 5;
    CHECK(Activation::SetActive(registry, hidden, true));
    CHECK(alphaOf(drawn(registry), unseen) && test::nearly(*alphaOf(drawn(registry), unseen), 1.0f));

    // A scene written now and read back keeps the age carried over (the fresh clock is at 0 again).
    clock.tick = 0;
    entt::registry loaded;
    const SerializationResult read = SceneSerializer::DeserializeFromString(loaded, SceneSerializer::SerializeSnapshot(registry));
    CHECK_MSG(read.ok, read.message);
    draws = drawn(loaded);
    CHECK(alphaOf(draws, live) && test::nearly(*alphaOf(draws, live), 10.0f / 30.0f));
    CHECK(!alphaOf(draws, spent));

    // And a second switch carries it on: 4 ticks of this world's clock, then the ten are used up after six more.
    {
        entt::registry level;
        EntityIds::Attach(level);
        CHECK(SceneSerializer::Serialize(level, path).ok);
    }
    registry.ctx().get<SimulationClock>().tick = 4;
    CHECK(SceneSerializer::Deserialize(registry, path, LoadMode::Switch).ok);
    std::filesystem::remove(path);
    SimulationClock& second = registry.ctx().get<SimulationClock>();
    second.tick = 5;
    CHECK(alphaOf(drawn(registry), live) && test::nearly(*alphaOf(drawn(registry), live), 1.0f / 30.0f));
    second.tick = 6;
    CHECK(!alphaOf(drawn(registry), live));
}

// Unloading an additive scene goes through the same clearing as a Switch, but the clock runs on: a decal's birth tick stands.
void testAnUnloadLeavesADecalsBirthTick() {
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.ctx().emplace<SimulationClock>().tick = 6000;
    DecalSpawn spawn = plain({1.0f, 0.0f, 0.0f});
    spawn.lifetimeTicks = 120;
    const entt::entity placed = Decals::Place(registry, spawn);
    CHECK(registry.valid(placed));
    const SerializationResult added = SceneSerializer::DeserializeAdditiveFromString(registry, "{\"Entities\": [{\"Tag\": \"crate\"}]}", 1, "room");
    CHECK_MSG(added.ok, added.message);
    const SerializationResult unloaded = SceneMembership::Unload(registry, 1);
    CHECK_MSG(unloaded.ok, unloaded.message);
    CHECK_MSG(registry.get<DecalComponent>(placed).born == 6000, std::to_string(registry.get<DecalComponent>(placed).born));
}

// An unload destroys the surfaces of its scene, and a surface takes the decals Place made on it: none is kept as a root to hang in mid-air. A decal on a surface that stays (an entity
// that only hung from a member is made a root and keeps it), one on nothing, and an authored decal on a member, which is the game's and not Place's, stay.
void testAnUnloadTakesTheDecalsPlacedOnItsSurfaces() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const SerializationResult added = SceneSerializer::DeserializeAdditiveFromString(registry, "{\"Entities\": [{\"Tag\": \"wall\"}]}", 1, "room");
    CHECK_MSG(added.ok, added.message);
    const std::vector<entt::entity> members = SceneMembership::MembersOf(registry, 1);
    CHECK(members.size() == 1);
    if (members.size() != 1) return;
    const entt::entity wall = members.front();
    registry.emplace_or_replace<TransformComponent>(wall).position = glm::vec3(0.0f, 2.0f, -3.0f);

    const entt::entity floor = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    const entt::entity crate = makeEntity(registry, {1.0f, 0.0f, 0.0f});   // spawned by the game, hanging from the wall: not a member
    registry.emplace<HierarchyComponent>(crate, wall);
    const auto place = [&](entt::entity on) {
        DecalSpawn spawn = plain({0.0f, 2.0f, -2.75f}, {0.0f, 0.0f, 1.0f});
        spawn.on = on;
        const entt::entity made = Decals::Place(registry, spawn);
        CHECK(registry.valid(made));
        return made;
    };
    const entt::entity onWall = place(wall);
    const entt::entity onThat = place(onWall);   // a mark on a mark: it goes with what it lies on
    const entt::entity onFloor = place(floor);
    const entt::entity onCrate = place(crate);
    const entt::entity loose = place(entt::null);
    const entt::entity authored = registry.create();
    registry.emplace<TransformComponent>(authored);
    registry.emplace<DecalComponent>(authored);
    registry.emplace<HierarchyComponent>(authored, wall);
    DecalPool& pool = DecalPool::For(registry);
    pool.Prune(registry);
    CHECK_EQ(gather(registry).size(), size_t{6});   // the control: every one of them is drawn

    const SerializationResult unloaded = SceneMembership::Unload(registry, 1);
    CHECK_MSG(unloaded.ok, unloaded.message);
    CHECK(!registry.valid(wall));
    CHECK_MSG(!registry.valid(onWall), "the wall takes its decal");
    CHECK_MSG(!registry.valid(onThat), "and the decal on that decal");
    CHECK(registry.valid(onFloor) && registry.valid(loose));
    CHECK_MSG(registry.valid(crate) && registry.valid(onCrate) && registry.get<HierarchyComponent>(onCrate).parent == crate, "a surface that stays keeps its decal");
    CHECK_MSG(registry.valid(authored) && registry.get<HierarchyComponent>(authored).parent == entt::null, "an authored decal that hung from a member is made a root, as anything is");
    pool.Prune(registry);
    CHECK_EQ(gather(registry).size(), size_t{4});
    const LoadedScenes* loaded = SceneMembership::Find(registry);
    CHECK_MSG(loaded != nullptr && loaded->last.entities == 3, "the wall and the two decals: what the unload destroyed");
}

// A scene written on a clock further on than the one it is read into (a game saved mid-level as a scene) must not hold a decal at age 0 until the new clock passes its birth.
void testADecalBornPastTheLoadedClockIsBornNow() {
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.ctx().emplace<SimulationClock>().tick = 36000;
    DecalSpawn spawn = plain({1.0f, 0.0f, 0.0f});
    spawn.lifetimeTicks = 1800;
    spawn.fadeTicks = 0;
    CHECK(registry.valid(Decals::Place(registry, spawn)));
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    CHECK(text.find("\"Born\": 36000") != std::string::npos);
    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);
    SimulationClock& clock = loaded.ctx().get<SimulationClock>();
    CHECK(drawn(loaded).size() == 1);
    clock.tick = 1799;
    CHECK(drawn(loaded).size() == 1);
    clock.tick = 1800;
    CHECK(drawn(loaded).empty());

    // An additive load does not restart the clock: born past it is born at its present tick, born before it stays.
    for (const std::uint64_t now : {100ull, 40000ull}) {
        entt::registry world;
        EntityIds::Attach(world);
        SimulationClock& running = world.ctx().emplace<SimulationClock>();
        running.tick = now;
        const SerializationResult added = SceneSerializer::DeserializeAdditiveFromString(world, text, 1, "level");
        CHECK_MSG(added.ok, added.message);
        for (const entt::entity e : world.view<DecalComponent>()) {
            CHECK_MSG(world.get<DecalComponent>(e).born == static_cast<std::int64_t>(std::min<std::uint64_t>(now, 36000)), std::to_string(world.get<DecalComponent>(e).born));
        }
    }
}

// A checkpoint puts the clock back to the saved tick, so it must read the birth ticks as they were written.
void testACheckpointRestoreKeepsADecalsBirthTick() {
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.ctx().emplace<RuntimeState::DriverHooks>(RuntimeState::DriverHooks{[] { return RuntimeState::DriverState{}; }, [] { return false; }});
    registry.ctx().emplace<PhysicsSettings>();   // a load always makes one, and the hash folds it
    registry.ctx().emplace<SimulationClock>().tick = 500;
    DecalSpawn spawn = plain({1.0f, 0.0f, 0.0f});
    const entt::entity placed = Decals::Place(registry, spawn);
    EntityIds::Assign(registry, placed);
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    std::string why;
    const std::string block = RuntimeState::Capture(registry, why);
    CHECK_MSG(why.empty(), why);
    Json::Value snapshot;
    Json::Value runtime;
    CHECK_MSG(Json::Parse(text, snapshot, why) && Json::Parse(block, runtime, why), why);
    const auto parsed = RuntimeState::Parse(runtime, snapshot, why);
    CHECK_MSG(parsed != nullptr, why);
    if (parsed == nullptr) return;
    entt::registry restored;
    EntityIds::Attach(restored);
    const SerializationResult result = SceneSerializer::DeserializeSnapshot(restored, snapshot, true, "slot", parsed.get());
    CHECK_MSG(result.ok, result.message);
    RuntimeState::ApplyRegistry(restored, *parsed);
    CHECK(restored.ctx().get<SimulationClock>().tick == 500);
    CHECK(restored.view<DecalComponent>().size() == 1);
    for (const entt::entity e : restored.view<DecalComponent>()) CHECK_MSG(restored.get<DecalComponent>(e).born == 500, std::to_string(restored.get<DecalComponent>(e).born));
    CHECK(StateHash::Compute(restored) == StateHash::Compute(registry));
}

void testADecalComponentShowsItsMaterial() {
    const std::string path = writeMaterial("supersonic_decal_component.material", R"({"Version": 2, "Material": "mark", "Albedo": [1.0, 0.5, 0.0, 1.0]})");
    entt::registry registry;
    DecalComponent decal;
    decal.materialPath = path;
    decal.color = glm::vec4(0.5f, 1.0f, 1.0f, 1.0f);
    const entt::entity e = makeDecal(registry, {0.0f, 0.0f, 0.0f}, decal);
    std::vector<DecalDraw> draws = drawn(registry);
    CHECK(draws.size() == 1 && nearVec(glm::vec3(draws[0].color), {0.5f, 0.5f, 0.0f}));
    registry.get<DecalComponent>(e).materialPath = path + ".none";
    CHECK(drawn(registry).empty());
}

void testPlaceMakesADecalThatRidesItsParent() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity crate = makeEntity(registry, {1.0f, 0.0f, 0.0f}, 0.7f, {2.0f, 1.0f, 4.0f});
    EntityIds::Assign(registry, crate);
    DecalSpawn spawn = plain({1.0f, 0.5f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.3f);
    spawn.roll = 0.4f;   // across a surface scaled unevenly: the quad is skewed in the parent's space and square in the world
    spawn.on = crate;
    spawn.color = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
    const entt::entity placed = Decals::Place(registry, spawn);
    CHECK((registry.valid(placed) && registry.all_of<DecalComponent, TransformComponent, HierarchyComponent>(placed)));
    if (!registry.valid(placed)) return;
    CHECK(registry.get<HierarchyComponent>(placed).parent == crate);
    CHECK(EntityIds::Of(registry, placed) != EntityIds::kNone);
    CHECK(registry.get<DecalComponent>(placed).placed == 1 && registry.get<DecalComponent>(placed).born == 0);
    std::vector<DecalDraw> draws = drawn(registry);
    const auto where = Decals::Placement(spawn.point, spawn.normal, spawn.size, spawn.roll, DecalSettings{}.offset);
    CHECK(where && draws.size() == 1);
    if (!where || draws.size() != 1) return;
    CHECK_MSG(sameMatrix(draws[0].model, *where, 1e-4f), show(apply(draws[0].model, glm::vec3(0.0f))) + " " + show(axis(draws[0].model, 0)));
    CHECK(draws[0].color == spawn.color && draws[0].on == crate);
    // Moved with what it is on.
    registry.get<TransformComponent>(crate).position += glm::vec3(5.0f, 0.0f, -2.0f);
    draws = drawn(registry);
    CHECK(draws.size() == 1 && nearVec(apply(draws[0].model, glm::vec3(0.0f)), apply(*where, glm::vec3(0.0f)) + glm::vec3(5.0f, 0.0f, -2.0f), 1e-4f));
    // Nothing for what cannot be used, and nothing made.
    DecalSpawn bad = spawn;
    bad.normal = glm::vec3(0.0f);
    CHECK(Decals::Place(registry, bad) == entt::null);
    bad = spawn;
    const entt::entity skinned = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    registry.emplace<SkinnedMeshComponent>(skinned);
    bad.on = skinned;
    CHECK(Decals::Place(registry, bad) == entt::null);
    CHECK(Decals::Place(registry, spawn, 0) == entt::null);
    CHECK(registry.view<DecalComponent>().size() == 1);
    // On nothing it stays where it is.
    DecalSpawn loose = plain({3.0f, 0.0f, 3.0f});
    const entt::entity onNothing = Decals::Place(registry, loose);
    CHECK(registry.valid(onNothing) && !registry.all_of<HierarchyComponent>(onNothing));
}

void testADecalOnAMirroredParentLiesOnTheOutside() {
    // A wall mirrored by scale.x = -1 (a 2D character facing left) at the time of Place, and mirrored after it: the decal is on the outside of the surface, facing out, either way.
    const glm::vec3 point(1.0f, 1.0f, 0.0f);
    const glm::vec3 n(0.0f, 0.0f, 1.0f);
    const float offset = DecalSettings{}.offset;
    for (const bool mirroredAtPlacing : {true, false}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity wall = makeEntity(registry, {0.0f, 0.0f, 0.0f}, 0.0f, {mirroredAtPlacing ? -1.0f : 1.0f, 1.0f, 1.0f});
        DecalSpawn spawn = plain(point, n, 0.5f);
        spawn.on = wall;
        const entt::entity placed = Decals::Place(registry, spawn);
        CHECK(registry.valid(placed));
        const auto where = Decals::Placement(point, n, 0.5f, 0.0f, offset);
        std::vector<DecalDraw> draws = drawn(registry);
        CHECK(where && draws.size() == 1);
        if (!where || draws.size() != 1) continue;
        // Exactly what was asked for, face and picture: nothing of the mirroring at placement is left in it.
        CHECK_MSG(sameMatrix(draws[0].model, *where, 1e-4f), show(apply(draws[0].model, glm::vec3(0.0f))) + " " + show(axis(draws[0].model, 2)));
        for (int turns = 0; turns < 2; ++turns) {
            registry.get<TransformComponent>(wall).scale.x *= -1.0f;
            draws = drawn(registry);
            CHECK(draws.size() == 1);
            if (draws.size() != 1) continue;
            const float side = turns == 0 ? -1.0f : 1.0f;   // the point goes with the wall's mirroring, the face stays out
            CHECK_MSG(nearVec(apply(draws[0].model, glm::vec3(0.0f)), {point.x * side, point.y, offset}, 1e-4f), show(apply(draws[0].model, glm::vec3(0.0f))));
            CHECK_MSG(nearVec(glm::normalize(axis(draws[0].model, 2)), n, 1e-4f), show(axis(draws[0].model, 2)));
        }
    }
    // An authored one on a mirrored parent, mirrored from the start and turned after, lies on the parent's outside too.
    for (const float scale : {-1.0f, 1.0f}) {
        entt::registry registry;
        const entt::entity wall = makeEntity(registry, {0.0f, 0.0f, 0.0f}, 0.0f, {scale, 1.0f, 1.0f});
        const entt::entity e = makeDecal(registry, {1.0f, 2.0f, 0.0f});
        registry.emplace<HierarchyComponent>(e, wall);
        for (int turns = 0; turns < 2; ++turns) {
            const std::vector<DecalDraw> draws = drawn(registry);
            CHECK(draws.size() == 1);
            if (draws.size() != 1) continue;
            CHECK_MSG(nearVec(glm::normalize(axis(draws[0].model, 2)), {0.0f, 1.0f, 0.0f}, 1e-4f), show(axis(draws[0].model, 2)));
            CHECK_MSG(apply(draws[0].model, glm::vec3(0.0f)).y > 2.0f, show(apply(draws[0].model, glm::vec3(0.0f))));
            registry.get<TransformComponent>(wall).scale.x *= -1.0f;
        }
    }
    // The handedness is saved: a mirrored placement read back is still on the outside.
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity wall = makeEntity(registry, {0.0f, 0.0f, 0.0f}, 0.0f, {-1.0f, 1.0f, 1.0f});
    EntityIds::Assign(registry, wall);
    DecalSpawn spawn = plain(point, n, 0.5f);
    spawn.on = wall;
    CHECK(registry.valid(Decals::Place(registry, spawn)));
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);
    const std::vector<DecalDraw> draws = drawn(loaded);
    CHECK(draws.size() == 1 && nearVec(glm::normalize(axis(draws[0].model, 2)), n, 1e-4f));
    CHECK(text.find("\"Mirrored\": true") != std::string::npos);
}

void testPlaceRecyclesTheOldestPastTheCapacity() {
    entt::registry registry;
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    // An authored one is neither counted nor recycled.
    const entt::entity authored = makeDecal(registry, {-9.0f, 0.0f, 0.0f});
    std::vector<entt::entity> made;
    for (int i = 1; i <= 5; ++i) {
        clock.tick = static_cast<uint64_t>(i);
        made.push_back(Decals::Place(registry, plain({static_cast<float>(i), 0.0f, 0.0f}), 3));
    }
    CHECK(registry.view<DecalComponent>().size() == 4);   // three placed and the authored one
    CHECK(made[3] == made[0] && made[4] == made[1]);   // reused, not destroyed and made anew
    CHECK(registry.get<TransformComponent>(made[4]).position.x > 4.9f);
    CHECK(registry.get<DecalComponent>(made[4]).placed == 5);
    CHECK(registry.get<TransformComponent>(authored).position.x < -8.9f && registry.get<DecalComponent>(authored).placed == 0);
    // One that is over is taken before the oldest that is not.
    registry.get<DecalComponent>(made[4]).lifetimeTicks = 1;
    clock.tick = 100;
    const entt::entity next = Decals::Place(registry, plain({6.0f, 0.0f, 0.0f}), 3);
    CHECK(next == made[4]);
    CHECK(registry.valid(made[2]) && registry.get<TransformComponent>(made[2]).position.x > 2.9f);
    // A smaller capacity destroys the oldest down to it.
    const entt::entity last = Decals::Place(registry, plain({7.0f, 0.0f, 0.0f}), 1);
    CHECK(registry.valid(last) && registry.view<DecalComponent>().size() == 2);
    // The newest of them is drawn over the older, and the authored one is first.
    Decals::Place(registry, plain({8.0f, 0.0f, 0.0f}), 3);
    const std::vector<DecalDraw> draws = drawn(registry);
    CHECK(draws.size() == 3);
    if (draws.size() != 3) return;
    CHECK(apply(draws[0].model, glm::vec3(0.0f)).x < -8.0f && apply(draws[1].model, glm::vec3(0.0f)).x < apply(draws[2].model, glm::vec3(0.0f)).x);
}

void testPlaceOnAnOrphanedDecalTakesItFirst() {
    entt::registry registry;
    const entt::entity crate = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    const entt::entity first = Decals::Place(registry, plain({1.0f, 0.0f, 0.0f}), 2);
    DecalSpawn on = plain({0.0f, 0.5f, 0.0f});
    on.on = crate;
    const entt::entity second = Decals::Place(registry, on, 2);
    registry.destroy(crate);
    const entt::entity third = Decals::Place(registry, plain({3.0f, 0.0f, 0.0f}), 2);
    CHECK(third == second && registry.valid(first) && !registry.all_of<HierarchyComponent>(third));
    CHECK(registry.get<TransformComponent>(first).position.x > 0.9f);
}

void testADecalComponentIsSavedAndLoaded() {
    entt::registry registry;
    EntityIds::Attach(registry);
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    const entt::entity bare = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    EntityIds::Assign(registry, bare);
    CHECK(SceneSerializer::SerializeSnapshot(registry).find("\"Decal\"") == std::string::npos);
    DecalComponent decal;
    decal.materialPath = "assets/materials/bullet_hole_metal.material";
    decal.color = glm::vec4(0.5f, 0.25f, 0.125f, 0.75f);
    decal.size = glm::vec2(0.25f, 1.5f);
    decal.offset = 0.01f;
    decal.lifetimeTicks = 300;
    decal.fadeTicks = 30;
    decal.blend = MaterialComponent::BlendMode::Additive;
    decal.unlit = true;
    const entt::entity authored = makeDecal(registry, {1.0f, 2.0f, 3.0f}, decal);
    EntityIds::Assign(registry, authored);
    clock.tick = 42;
    DecalSpawn spawn = plain({1.0f, 0.0f, 0.0f});
    spawn.roll = 0.3f;
    const entt::entity crate = makeEntity(registry, {0.0f, 0.0f, 0.0f}, 0.2f, {3.0f, 1.0f, 1.0f});
    EntityIds::Assign(registry, crate);
    spawn.on = crate;
    const entt::entity placed = Decals::Place(registry, spawn);
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    CHECK(text.find("\"Born\": 42") != std::string::npos);
    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);
    CHECK(loaded.view<DecalComponent>().size() == 2);
    for (const entt::entity e : loaded.view<DecalComponent>()) {
        const DecalComponent& d = loaded.get<DecalComponent>(e);
        const DecalComponent& original = d.placed == 0 ? registry.get<DecalComponent>(authored) : registry.get<DecalComponent>(placed);
        CHECK(d.materialPath == original.materialPath && d.color == original.color && d.size == original.size && d.axisU == original.axisU && d.axisV == original.axisV);
        CHECK(d.offset == original.offset && d.lifetimeTicks == original.lifetimeTicks && d.fadeTicks == original.fadeTicks && d.placed == original.placed);
        // The loaded world's clock starts at 0: a birth tick past it is read as born at 0, and the authored one's -1 as it was.
        CHECK_MSG(d.born == std::min<std::int64_t>(original.born, 0), std::to_string(d.born));
        CHECK(d.blend == original.blend && d.unlit == original.unlit);
    }
    // A decal left as a fresh one writes nothing but the block itself.
    entt::registry plainOne;
    makeDecal(plainOne, {0.0f, 0.0f, 0.0f});
    const std::string bareDecal = SceneSerializer::SerializeSnapshot(plainOne);
    CHECK(bareDecal.find("\"Decal\": {}") != std::string::npos);
}

void testWhatAPlaceKeepsIsInTheStateHash() {
    const auto build = [](uint64_t born) {
        entt::registry registry;
        EntityIds::Attach(registry);
        SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
        const entt::entity placed = Decals::Place(registry, plain({1.0f, 0.0f, 0.0f}));
        registry.get<DecalComponent>(placed).born = static_cast<int64_t>(born);
        clock.tick = born;
        return StateHash::Compute(registry);
    };
    CHECK(build(3) == build(3));
    CHECK(build(3) != build(4));
    // An authored decal's look is not the simulation's: only that the entity is there.
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity e = makeDecal(registry, {0.0f, 0.0f, 0.0f});
    EntityIds::Assign(registry, e);
    const uint64_t before = StateHash::Compute(registry);
    registry.get<DecalComponent>(e).color.r = 0.5f;
    registry.get<DecalComponent>(e).born = 7;
    CHECK(StateHash::Compute(registry) == before);
}

void testADecalBeyondTheCullDistanceIsNotDrawn() {
    CHECK(DecalSettings{}.maxDistance == 0.0f);
    const glm::mat4 at = *Decals::Placement(glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 1.0f, 0.0f, 0.0f);
    CHECK(!Decals::BeyondDistance(at, glm::vec3(0.0f), 0.0f));
    CHECK(!Decals::BeyondDistance(at, glm::vec3(0.0f), 10.5f));
    CHECK(Decals::BeyondDistance(at, glm::vec3(0.0f), 9.5f));
    CHECK(!Decals::BeyondDistance(at, glm::vec3(0.0f), kNaN) && !Decals::BeyondDistance(at, glm::vec3(0.0f), -1.0f));
    CHECK(!Decals::BeyondDistance(at, glm::vec3(10.0f, 3.0f, 0.0f), 3.5f) && Decals::BeyondDistance(at, glm::vec3(10.0f, 3.0f, 0.0f), 2.5f));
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

// A rig two joints tall, with a clip or without one, under a key of its own in `library`.
void insertRig(AnimationLibrary& library, const std::string& key, bool clipped) {
    Skeleton skeleton;
    Joint root;
    root.name = "root";
    Joint tip;
    tip.name = "tip";
    tip.parent = 0;
    tip.restTranslation = glm::vec3(0.0f, 1.0f, 0.0f);
    skeleton.joints = {root, tip};
    std::vector<AnimationClip> clips;
    if (clipped) {
        AnimationClip idle;
        idle.name = "Idle";
        idle.duration = 1.0f;
        clips.push_back(idle);
    }
    library.Insert(key, skeleton, clips);
}

// The frame-clock animator AnimationSystem::SyncSkeletons gives a rigged model (windowed only) must not decide what a decal does: both builds refuse the model, and neither refuses a model that
// has no clips, which no build gives an animator.
void testARiggedModelTakesNoDecalWithOrWithoutTheFrameAnimator() {
    struct World {
        entt::registry registry;
        AnimationLibrary library;
        entt::entity model{entt::null};
        entt::entity body{entt::null};  // a character's own collider, its model a child
        entt::entity rigid{entt::null};  // a rig with no clips
    };
    const auto build = [](World& world, bool synced) {
        insertRig(world.library, "test://walker", true);
        insertRig(world.library, "test://statue", false);
        world.registry.ctx().emplace<AnimationLibrary*>(&world.library);
        EntityIds::Attach(world.registry);
        const auto rigged = [&world](const std::string& path, const glm::vec3& at) {
            const entt::entity e = makeEntity(world.registry, at);
            world.registry.emplace<MeshComponent>(e).filePath = path;
            return e;
        };
        world.model = rigged("test://walker", glm::vec3(0.0f));
        world.body = makeEntity(world.registry, glm::vec3(4.0f, 0.0f, 0.0f));
        world.registry.emplace<HierarchyComponent>(rigged("test://walker", glm::vec3(0.0f)), world.body);
        world.rigid = rigged("test://statue", glm::vec3(8.0f, 0.0f, 0.0f));
        if (synced) AnimationSystem::SyncSkeletons(world.registry, world.library);
    };
    World bare;
    World drawn;
    build(bare, false);
    build(drawn, true);
    CHECK(!bare.registry.all_of<AnimatorComponent>(bare.model));
    CHECK(drawn.registry.all_of<AnimatorComponent>(drawn.model));
    CHECK_EQ(StateHash::Compute(bare.registry), StateHash::Compute(drawn.registry));

    const auto placeOn = [](World& world, entt::entity on) {
        DecalSpawn spawn = plain({0.0f, 1.0f, 0.0f});
        spawn.on = on;
        return Decals::Place(world.registry, spawn) != entt::null;
    };
    CHECK_EQ(placeOn(bare, bare.model), placeOn(drawn, drawn.model));
    CHECK(!placeOn(bare, bare.model));
    CHECK_EQ(placeOn(bare, bare.body), placeOn(drawn, drawn.body));
    CHECK(!placeOn(bare, bare.body));
    CHECK_EQ(StateHash::Compute(bare.registry), StateHash::Compute(drawn.registry));
    // CONTROL: a rig with no clips takes one in both builds.
    CHECK(placeOn(bare, bare.rigid));
    CHECK(placeOn(drawn, drawn.rigid));
    CHECK_EQ(StateHash::Compute(bare.registry), StateHash::Compute(drawn.registry));

    // The pool, which only draws, refuses the same surfaces.
    DecalSpawn onModel = plain({0.0f, 1.0f, 0.0f});
    onModel.on = bare.model;
    CHECK(!DecalPool::For(bare.registry).Spawn(bare.registry, onModel));
}

// ---- a script's decals (ABI 14.19) -----------------------------------------------------------------------------------------------

// The record that asks for what plain() does, with a life, a fade, a turn, a colour and the additive, unlit draw.
SupersonicDecal markRecord(const glm::vec3& point, const glm::vec3& normal) {
    SupersonicDecal mark{};
    mark.flags = SUPERSONIC_DECAL_HAS_LIFETIME | SUPERSONIC_DECAL_HAS_FADE | SUPERSONIC_DECAL_UNLIT;
    for (int i = 0; i < 3; ++i) mark.point[i] = point[i];
    for (int i = 0; i < 3; ++i) mark.normal[i] = normal[i];
    mark.size = 0.2f;
    mark.roll = 0.3f;
    mark.lifetimeTicks = 300;
    mark.fadeTicks = 30;
    const glm::vec4 color(0.5f, 0.25f, 0.125f, 0.75f);
    for (int i = 0; i < 4; ++i) mark.color[i] = color[i];
    mark.blend = 1;
    return mark;
}

std::size_t decalsIn(entt::registry& registry) {
    const auto view = registry.view<const DecalComponent>();
    return static_cast<std::size_t>(std::distance(view.begin(), view.end()));
}

entt::entity onlyDecal(entt::registry& registry) {
    for (const entt::entity entity : registry.view<const DecalComponent>()) return entity;
    return entt::null;
}

// What the two worlds are compared by: the state hash (the decal's place, parent and order), and the component itself for its look, which is presentation and outside the hash.
struct Placed {
    std::uint64_t hash{0};
    DecalComponent decal{};
    glm::vec3 position{0.0f};
};

void testAScriptPlacesTheDecalACppGameWould() {
    const glm::vec3 point(0.5f, 1.0f, 0.0f);
    const glm::vec3 normal(0.0f, 3.0f, 0.0f);
    const auto after = [&](int mode) {
        entt::registry registry;
        EntityIds::Attach(registry);
        registry.ctx().emplace<SimulationClock>().tick = 7;
        const entt::entity crate = makeEntity(registry, {0.5f, 0.0f, 0.0f}, 0.4f, {2.0f, 1.0f, 1.0f});
        const SupersonicEntity token = ScriptEngine::TokenOf(registry, crate);
        if (mode != 2) {
            const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
            SupersonicDecal mark = markRecord(point, normal);
            if (mode == 1) mark.roll = 0.4f;
            if (mode == 3) mark.point[0] += 0.25f;
            CHECK_EQ(blocks.decals.place(blocks.decals.opaque, &mark, "assets/materials/bullet_hole_metal.material", token), 1);
            CHECK_EQ(decalsIn(registry), 0u);   // queued
            ScriptEngine::ApplyPendingCommands(registry);
        } else {
            DecalSpawn spawn = plain(point, normal, 0.2f);
            spawn.material = "assets/materials/bullet_hole_metal.material";
            spawn.roll = 0.3f;
            spawn.lifetimeTicks = 300u;
            spawn.fadeTicks = 30u;
            spawn.color = glm::vec4(0.5f, 0.25f, 0.125f, 0.75f);
            spawn.blend = MaterialComponent::BlendMode::Additive;
            spawn.unlit = true;
            spawn.on = crate;
            CHECK(Decals::Place(registry, spawn) != entt::null);
        }
        CHECK_EQ(decalsIn(registry), 1u);
        const entt::entity decal = onlyDecal(registry);
        CHECK(registry.all_of<HierarchyComponent>(decal) && registry.get<HierarchyComponent>(decal).parent == crate);
        return Placed{StateHash::Compute(registry), registry.get<DecalComponent>(decal), registry.get<TransformComponent>(decal).position};
    };
    const Placed script = after(0);
    const Placed cpp = after(2);
    CHECK_EQ(script.hash, cpp.hash);
    CHECK(script.position == cpp.position);
    CHECK(script.decal.materialPath == cpp.decal.materialPath && script.decal.color == cpp.decal.color && script.decal.size == cpp.decal.size);
    CHECK(script.decal.axisU == cpp.decal.axisU && script.decal.axisV == cpp.decal.axisV && script.decal.mirrored == cpp.decal.mirrored && script.decal.offset == cpp.decal.offset);
    CHECK(script.decal.lifetimeTicks == 300u && cpp.decal.lifetimeTicks == 300u && script.decal.fadeTicks == 30u && cpp.decal.fadeTicks == 30u);
    CHECK(script.decal.born == cpp.decal.born && script.decal.placed == cpp.decal.placed && script.decal.blend == cpp.decal.blend && script.decal.unlit == cpp.decal.unlit);
    CHECK(script.decal.unlit && script.decal.blend == MaterialComponent::BlendMode::Additive);
    CHECK_MSG(after(1).decal.axisU != cpp.decal.axisU, "CONTROL: the record's roll is what is placed");
    CHECK_MSG(after(3).hash != cpp.hash, "CONTROL: the record's point is what the hash sees");
}

void testAScriptsDecalOnTheWorldAndItsDefaults() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    SupersonicDecal mark{};
    mark.normal[1] = 1.0f;
    mark.color[0] = mark.color[3] = 1.0f;
    CHECK_EQ(blocks.decals.place(blocks.decals.opaque, &mark, nullptr, 0), 1);
    ScriptEngine::ApplyPendingCommands(registry);
    CHECK_EQ(decalsIn(registry), 1u);
    if (decalsIn(registry) != 1u) return;
    const entt::entity entity = onlyDecal(registry);
    const DecalComponent& decal = registry.get<DecalComponent>(entity);
    CHECK_MSG(!registry.all_of<HierarchyComponent>(entity), "token 0 is the world");
    CHECK(decal.materialPath.empty());
    CHECK_NEAR(decal.size.x, 0.15f);
    CHECK_EQ(decal.lifetimeTicks, 1800u);
    CHECK_EQ(decal.fadeTicks, 120u);
    CHECK(!decal.unlit && decal.blend == MaterialComponent::BlendMode::Alpha);
}

void testAScriptDecalRefusesBadInputAndNeverFallsBackToTheWorld() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const auto& decals = blocks.decals;
    const entt::entity gone = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    const SupersonicEntity dead = ScriptEngine::TokenOf(registry, gone);
    registry.destroy(gone);
    const SupersonicDecal good = markRecord({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});

    CHECK_EQ(decals.place(decals.opaque, &good, nullptr, dead), 0);
    CHECK_EQ(decals.place(decals.opaque, nullptr, nullptr, 0), 0);
    CHECK_EQ(decals.place(nullptr, &good, nullptr, 0), 0);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (int field = 0; field < 9; ++field) {
        SupersonicDecal bad = good;
        if (field == 0) bad.point[2] = nan;
        if (field == 1) bad.normal[0] = nan;
        if (field == 2) { bad.normal[0] = bad.normal[1] = bad.normal[2] = 0.0f; }
        if (field == 3) bad.size = -0.1f;
        if (field == 4) bad.size = nan;
        if (field == 5) bad.roll = nan;
        if (field == 6) bad.color[3] = nan;
        if (field == 7) bad.blend = 3;
        if (field == 8) bad.flags = 8u;
        CHECK_MSG(decals.place(decals.opaque, &bad, nullptr, 0) == 0, "bad field " + std::to_string(field));
    }
    ScriptEngine::ApplyPendingCommands(registry);
    CHECK_EQ(decalsIn(registry), 0u);

    // The surface goes between the call and the boundary (a game's own destroy): the whole op is skipped, never turned into a decal in the world.
    const entt::entity crate = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    CHECK_EQ(decals.place(decals.opaque, &good, nullptr, ScriptEngine::TokenOf(registry, crate)), 1);
    registry.destroy(crate);
    ScriptEngine::ApplyPendingCommands(registry);
    CHECK_EQ(decalsIn(registry), 0u);

    int accepted = 0;
    for (int i = 0; i < 300; ++i) accepted += decals.place(decals.opaque, &good, nullptr, 0);
    CHECK_EQ(accepted, 256);
    ScriptEngine::ApplyPendingCommands(registry);
    CHECK_EQ(decalsIn(registry), 256u);
}

void testADecalOnASurfaceGoingThisTickGoesWithIt() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity crate = makeEntity(registry, {0.0f, 0.0f, 0.0f});
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, crate);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicDecal mark = markRecord({0.0f, 0.5f, 0.0f}, {0.0f, 1.0f, 0.0f});
    EventQueue::BeginTick(registry);
    CHECK_EQ(blocks.decals.place(blocks.decals.opaque, &mark, nullptr, token), 1);
    blocks.world.destroyEntity(blocks.world.opaque, token);
    ScriptEngine::ApplyPendingCommands(registry);
    CHECK(!registry.valid(crate));
    CHECK_EQ(decalsIn(registry), 0u);
    CHECK_MSG(EventQueue::Pending(registry).size() == 2u, "the surface's and the decal's destroy events");
    EventQueue::EndTick(registry);
}

void testAScriptsDecalDistanceAndStopPutsItBack() {
    // A game's own setting before Play, and a registry with no pool: each is what Stop leaves.
    for (const bool hadAPool : {true, false}) {
        entt::registry registry;
        makeEntity(registry, {0.0f, 0.0f, 0.0f});
        if (hadAPool) DecalPool::For(registry).settings.maxDistance = 12.0f;
        PlayMode play;
        CHECK(play.Play(registry).ok);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        const auto& decals = blocks.decals;
        const std::uint64_t before = StateHash::Compute(registry);
        CHECK_EQ(decals.setMaxDistance(decals.opaque, 40.0f), 1);
        CHECK_NEAR(DecalPool::For(registry).settings.maxDistance, 40.0f);
        CHECK_MSG(StateHash::Compute(registry) == before, "presentation: not in the hash");
        CHECK_EQ(decals.setMaxDistance(decals.opaque, std::numeric_limits<float>::infinity()), 0);
        CHECK_EQ(decals.setMaxDistance(decals.opaque, std::numeric_limits<float>::quiet_NaN()), 0);
        CHECK_EQ(decals.setMaxDistance(nullptr, 5.0f), 0);
        CHECK_NEAR(DecalPool::For(registry).settings.maxDistance, 40.0f);
        CHECK_EQ(decals.setMaxDistance(decals.opaque, -3.0f), 1);
        CHECK_EQ(DecalPool::For(registry).settings.maxDistance, 0.0f);
        CHECK_EQ(decals.setMaxDistance(decals.opaque, 40.0f), 1);
        CHECK(play.Stop(registry).ok);
        CHECK_EQ(DecalPool::For(registry).settings.maxDistance, hadAPool ? 12.0f : 0.0f);
    }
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
    testADecalComponentIsDrawnWhereItsEntityIs();
    testADecalComponentHidesAndShowsWithItsEntity();
    testADecalComponentsLifeCountsFromWhenItIsFirstSeen();
    testADecalNoOneCanSeeHasNotStartedItsLife();
    testAKeptDecalKeepsItsAgeAcrossASwitch();
    testAnUnloadLeavesADecalsBirthTick();
    testAnUnloadTakesTheDecalsPlacedOnItsSurfaces();
    testADecalBornPastTheLoadedClockIsBornNow();
    testACheckpointRestoreKeepsADecalsBirthTick();
    testADecalComponentShowsItsMaterial();
    testPlaceMakesADecalThatRidesItsParent();
    testADecalOnAMirroredParentLiesOnTheOutside();
    testPlaceRecyclesTheOldestPastTheCapacity();
    testPlaceOnAnOrphanedDecalTakesItFirst();
    testADecalComponentIsSavedAndLoaded();
    testWhatAPlaceKeepsIsInTheStateHash();
    testADecalBeyondTheCullDistanceIsNotDrawn();
    testDecalsAreOutsideTheStateHash();
    testARiggedModelTakesNoDecalWithOrWithoutTheFrameAnimator();
    testAScriptPlacesTheDecalACppGameWould();
    testAScriptsDecalOnTheWorldAndItsDefaults();
    testAScriptDecalRefusesBadInputAndNeverFallsBackToTheWorld();
    testADecalOnASurfaceGoingThisTickGoesWithIt();
    testAScriptsDecalDistanceAndStopPutsItBack();
}

TEST_MAIN("test_decals", 335)
