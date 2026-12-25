// Desync diagnosis (card HS17): a breakdown of the state hash that names the entity and the field.
//
// The first part pins StateHash::Compute for worlds that reach every term it folds, with values read from the code before the
// card touched it: the breakdown is built out of the same fold, so a byte that moved would move these.

#include "TestHarness.hpp"

#include "core/AudioClipInfo.hpp"
#include "core/AudioLedger.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/GlobalState.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RandomService.hpp"
#include "core/SceneMembership.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateBreakdown.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/TweenComponent.hpp"

#include <entt/entt.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

// ---- a world that reaches every term the hash folds -------------------------------------------------

struct World {
    entt::registry registry;
    entt::entity crate{entt::null};    // id; transform, body with limits, groups, a tag
    entt::entity hero{entt::null};     // id; transform, character controller on `lift`
    entt::entity bullet{entt::null};   // id; transform, projectile with a target passed
    entt::entity lift{entt::null};     // id; moving platform
    entt::entity camera{entt::null};   // id; camera rig
    entt::entity scripted{entt::null}; // id; script state, sprite, tweens
    entt::entity map{entt::null};      // no id; a tile map, switched off, kept, of an additive scene
    entt::entity terrain{entt::null};  // no id; a heightfield read from a file
    entt::entity joint{entt::null};    // no id; a broken joint (only the extended coverage sees it)
};

constexpr const char* kClip = "generated:hs17";
constexpr const char* kHeightmapFile = "tests/fixtures/heightmap/ramp16.png";

void addName(entt::registry& registry, entt::entity entity, const char* name) {
    registry.emplace<TagComponent>(entity, TagComponent{name});
}

void buildWorld(World& world) {
    entt::registry& registry = world.registry;
    EntityIds::Attach(registry);

    const auto make = [&](bool withId) {
        const entt::entity entity = registry.create();
        if (withId) EntityIds::Assign(registry, entity);
        return entity;
    };

    world.crate = make(true);
    addName(registry, world.crate, "Crate");
    registry.emplace<TransformComponent>(world.crate, TransformComponent{{1.0f, 2.0f, 3.0f}, {0.25f, 0.5f, 0.75f}, {1.0f, 1.5f, 2.0f}});
    auto& body = registry.emplace<RigidBodyComponent>(world.crate);
    body.velocity = {4.0f, 5.0f, 6.0f};
    body.angularVelocity = {0.1f, 0.2f, 0.3f};
    body.mass = 7.0f;
    body.isSleeping = false;
    body.sleepTimer = 0.125f;
    body.gravityScale = 0.5f;
    body.maxLinearSpeed = 30.0f;
    body.maxFallSpeed = 20.0f;
    body.sleepPosition = {9.0f, 8.0f, 7.0f};
    registry.emplace<GroupsComponent>(world.crate, GroupsComponent{{"loose", "props"}});

    world.lift = make(true);
    addName(registry, world.lift, "Lift");
    registry.emplace<TransformComponent>(world.lift);
    auto& platform = registry.emplace<MovingPlatformComponent>(world.lift);
    platform.waypoints = {{0.0f, 0.0f, 0.0f}, {0.0f, 4.0f, 0.0f}};
    platform.segment = 1;
    platform.along = 1.5f;
    platform.pauseLeft = 3;

    world.hero = make(true);
    addName(registry, world.hero, "Hero");
    registry.emplace<TransformComponent>(world.hero, TransformComponent{{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}});
    auto& controller = registry.emplace<CharacterControllerComponent>(world.hero);
    auto& state = controller.state;
    state.grounded = true;
    state.onWall = false;
    state.onCeiling = true;
    state.floorNormal = {0.0f, 1.0f, 0.0f};
    state.wallNormal = {1.0f, 0.0f, 0.0f};
    state.floorVelocity = {0.5f, 0.25f, 0.125f};
    state.floorEntity = world.lift;
    state.floorLocalPoint = {0.1f, 0.2f, 0.3f};
    state.floorPosition = {1.1f, 1.2f, 1.3f};
    state.floorRotation = {2.1f, 2.2f, 2.3f};
    state.floorScale = {3.1f, 3.2f, 3.3f};
    state.lastPosition = {4.1f, 4.2f, 4.3f};
    state.ticksSinceGrounded = 11;

    world.bullet = make(true);
    addName(registry, world.bullet, "Bullet");
    registry.emplace<TransformComponent>(world.bullet);
    auto& projectile = registry.emplace<ProjectileComponent>(world.bullet);
    projectile.velocity = {100.0f, -1.0f, 0.5f};
    projectile.ticksAlive = 4;
    projectile.pierced = 1;
    projectile.bounced = 2;
    projectile.stopped = false;
    projectile.passed = {ProjectileComponent::Passed{world.crate, 0xFFFFFFFFu}};

    world.camera = make(true);
    addName(registry, world.camera, "Camera");
    registry.emplace<TransformComponent>(world.camera);
    auto& rig = registry.emplace<CameraFollowComponent>(world.camera);
    rig.initialised = true;
    rig.zoomInitialised = false;
    rig.hasLastTarget = true;
    rig.position = {1.0f, 2.0f};
    rig.velocity = {3.0f, 4.0f};
    rig.lookAheadValue = {5.0f, 6.0f};
    rig.lastTarget = {7.0f, 8.0f};
    rig.zoom = 9.0f;
    rig.zoomVelocity = 0.5f;
    rig.trauma = 0.75f;
    rig.target.id = EntityIds::Of(registry, world.hero);
    rig.zoomTarget = 12.0f;

    world.scripted = make(true);
    addName(registry, world.scripted, "Timer");
    auto& script = registry.emplace<ScriptComponent>(world.scripted);
    script.state = {{"cooldown", 1.5f}, {"phase", 2.0f}};
    script.elapsed = 3.25f;
    script.clockOrigin = 0.5f;
    script.clockStarted = true;
    auto& sprite = registry.emplace<SpriteAnimationComponent>(world.scripted);
    sprite.frame = 3;
    sprite.elapsed = 0.0625f;
    sprite.playing = true;
    auto& tweens = registry.emplace<TweenComponent>(world.scripted);
    Tween tween;
    tween.id = 1;
    tween.target = TweenTarget::StateValue;
    tween.loop = TweenLoop::PingPong;
    tween.easing = 2;
    tween.finished = false;
    for (int i = 0; i < 4; ++i) {
        tween.from[i] = 0.5f * static_cast<float>(i);
        tween.to[i] = 2.0f * static_cast<float>(i) + 1.0f;
    }
    tween.duration = 1.25f;
    tween.elapsed = 0.5f;
    tween.name = "alpha";
    tweens.tweens = {tween};
    tweens.nextId = 2;

    world.map = make(false);
    addName(registry, world.map, "Map");
    auto& tiles = registry.emplace<TilemapComponent>(world.map);
    tiles.Resize(10, 5);
    for (uint32_t i = 0; i < 50; ++i) tiles.cells[i] = static_cast<int32_t>(i % 7) - 1;
    tiles.cells.resize(40); // ten cells past the vector's end read as empty, which the hash folds as empties
    registry.emplace<InactiveComponent>(world.map);
    registry.emplace<PersistOnLoadComponent>(world.map);
    registry.emplace<SceneMember>(world.map, SceneMember{2});

    world.terrain = make(false);
    addName(registry, world.terrain, "Ground");
    auto& heightfield = registry.emplace<HeightfieldColliderComponent>(world.terrain);
    heightfield.sourcePath = kHeightmapFile;

    world.joint = make(false);
    auto& pin = registry.emplace<JointComponent>(world.joint);
    pin.broken = true;

    // The world's own state.
    PhysicsSettings settings;
    settings.gravity = {0.0f, -12.0f, 0.0f};
    settings.hasGroundPlane = true;
    settings.groundPlaneY = -3.0f;
    settings.stableContactOrder = true;
    settings.solver.velocityIterations = 12;
    registry.ctx().insert_or_assign(settings);

    CollisionExceptions exceptions;
    exceptions.pairs = {CollisionExceptions::KeyFor(world.crate, world.hero), CollisionExceptions::KeyFor(world.bullet, world.map)};
    registry.ctx().insert_or_assign(std::move(exceptions));

    TimeControl dial;
    dial.worldHeld = true;
    dial.holdTicksRemaining = 4;
    registry.ctx().insert_or_assign(dial);
    SimulationClock clock;
    clock.tick = 90;
    clock.runTick = 90;
    clock.heldTicks = 7;
    registry.ctx().insert_or_assign(clock);

    EventQueue::BeginTick(registry);
    EventQueue::Event first;
    first.name = 17;
    first.source = EntityIds::Of(registry, world.hero);
    first.target = EntityIds::Of(registry, world.crate);
    first.value[0] = 1.0f;
    CHECK(EventQueue::Emit(registry, first));
    EventQueue::Event second;
    second.name = 18;
    second.value[3] = -2.0f;
    CHECK(EventQueue::Emit(registry, second));
    EventQueue::EndTick(registry);

    RandomService::Get(registry).Stream("wander", 3).NextU64();
    RandomService::Get(registry).Stream("loot").NextU64();

    AudioClipInfo::Remember(kClip, AudioClipInfo::Info{48000, 48000, 1});
    AudioLedger::Reset(registry);
    CHECK(AudioLedger::For(registry).Play(kClip, AudioPlayParams{}) != 0);

    GlobalState& globals = registry.ctx().emplace<GlobalState>();
    globals.SetFloat("score", 30.0f);
    globals.SetString("mode", "hard");

    LoadedScenes loaded;
    loaded.scenes = {AdditiveScene{2, "rooms/cellar.scene", 1}};
    registry.ctx().insert_or_assign(std::move(loaded));
}

// Two contributors as a game would write them, one of each kind of write.
void registerContributors() {
    CHECK(StateHash::RegisterContributor("hs17.match", [](const entt::registry&, StateHash::Mixer& out) {
        out.I64(-42);
        out.U64(7);
        out.F32(1.5f);
        out.F64(2.5);
        out.Bool(true);
        out.Text("round one");
        const unsigned char raw[3] = {1, 2, 3};
        out.Bytes(raw, sizeof(raw));
    }));
    CHECK(StateHash::RegisterContributor("hs17.map", [](const entt::registry&, StateHash::Mixer& out) { out.U64(12345); }));
}

// ---- the pins -------------------------------------------------------------------------------------------
//
// Read from the code at 214e44c, before the card changed StateHash.cpp. A value that moves is a byte that moved.
constexpr uint64_t kPinEmpty = 0;
constexpr uint64_t kPinOne = 0x7594532f991642b2ull;
constexpr uint64_t kPinWorld = 0xc9f74afb940a828eull;
constexpr uint64_t kPinWorldContributors = 0x05c9495862ea5490ull;
constexpr uint64_t kPinWorldExtended = 0xdd25cadcebcb4872ull;

void testComputeIsWhatItWasBeforeTheBreakdown() {
    StateHash::ClearContributors();
    {
        entt::registry registry;
        CHECK_EQ(StateHash::Compute(registry), kPinEmpty);
        const entt::entity one = registry.create();
        registry.emplace<TransformComponent>(one, TransformComponent{{1.0f, 2.0f, 3.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}});
        CHECK_EQ(StateHash::Compute(registry), kPinOne);
    }
    World world;
    buildWorld(world);
    CHECK_MSG(HeightfieldCache::DigestOf(world.registry, world.registry.get<HeightfieldColliderComponent>(world.terrain)).ok,
              "the world's terrain file must be read, or that term is not reached");
    CHECK_EQ(StateHash::Compute(world.registry), kPinWorld);
    registerContributors();
    CHECK_EQ(StateHash::Compute(world.registry), kPinWorldContributors);
    CHECK(StateHash::RegisterExtendedCoverage());
    CHECK_EQ(StateHash::Compute(world.registry), kPinWorldExtended);
    StateHash::ClearContributors();

    // The control: one bit of one field of the world moves the number.
    world.registry.get<TransformComponent>(world.crate).position.y = std::nextafter(2.0f, 3.0f);
    CHECK_MSG(StateHash::Compute(world.registry) != kPinWorld, "one bit of one field moves the pin");
}

// ---- the breakdown adds up to the hash ------------------------------------------------------------------

// A breakdown says what the hash is made of only if putting it together again gives the hash. `what` names the world.
void checkAddsUp(const entt::registry& registry, const std::string& what) {
    const uint64_t expected = StateHash::Compute(registry);
    const StateHash::StateBreakdown breakdown = StateHash::Breakdown(registry);
    CHECK_MSG(breakdown.total == expected, what + ": the breakdown's total is Compute's");
    CHECK_MSG(StateHash::Recompose(breakdown) == expected, what + ": the fields alone add up to Compute's value");
    size_t live = 0;
    for ([[maybe_unused]] const entt::entity entity : registry.view<const entt::entity>()) ++live;
    CHECK_MSG(breakdown.entities.size() == live, what + ": one entry for each live entity");
    bool everyEntity = true;
    for (const StateHash::EntityState& entity : breakdown.entities) everyEntity = everyEntity && StateHash::Recompose(entity) == entity.hash;
    CHECK_MSG(everyEntity, what + ": each entity's fields add up to its own hash");
}

const StateHash::EntityState* entityNamed(const StateHash::StateBreakdown& breakdown, const std::string& name) {
    for (const StateHash::EntityState& entity : breakdown.entities) {
        if (entity.name == name) return &entity;
    }
    return nullptr;
}

const StateHash::Field* fieldAt(const std::vector<StateHash::Field>& fields, const std::string& path) {
    for (const StateHash::Field& field : fields) {
        if (field.path == path) return &field;
    }
    return nullptr;
}

void testTheBreakdownAddsUpToCompute() {
    StateHash::ClearContributors();
    checkAddsUp(entt::registry{}, "an empty registry");

    World world;
    buildWorld(world);
    checkAddsUp(world.registry, "the world that reaches every term");
    registerContributors();
    CHECK(StateHash::RegisterExtendedCoverage());
    checkAddsUp(world.registry, "the same with contributors");

    const StateHash::StateBreakdown breakdown = StateHash::Breakdown(world.registry);
    CHECK_EQ(breakdown.entities.size(), size_t{9});
    CHECK_EQ(breakdown.contributors.size(), size_t{3});
    CHECK_EQ(breakdown.world.size(), size_t{9});

    // The names a reader goes by.
    const StateHash::EntityState* crate = entityNamed(breakdown, "Crate");
    CHECK(crate != nullptr && crate->hasId && crate->key == EntityIds::Of(world.registry, world.crate));
    CHECK(crate != nullptr && fieldAt(crate->fields, "Transform.position.x") != nullptr);
    CHECK(crate != nullptr && fieldAt(crate->fields, "RigidBody.velocity.y") != nullptr);
    CHECK(crate != nullptr && fieldAt(crate->fields, "Groups[1].name") != nullptr);
    const StateHash::EntityState* map = entityNamed(breakdown, "Map");
    CHECK(map != nullptr && !map->hasId && map->key == static_cast<uint64_t>(entt::to_entity(world.map)));
    CHECK(map != nullptr && fieldAt(map->fields, "Tilemap.cells[32..49]") != nullptr);
    StateHash::ClearContributors();

    // The controls: a breakdown that is not the whole state does not add up.
    const StateHash::StateBreakdown whole = StateHash::Breakdown(world.registry);
    CHECK(!whole.entities.empty() && !whole.entities.front().fields.empty() && !whole.world.empty() && !whole.world.front().fields.empty());
    if (whole.entities.empty() || whole.entities.front().fields.empty() || whole.world.empty()) return;
    StateHash::StateBreakdown cut = whole;
    cut.entities.front().fields.pop_back();
    CHECK_MSG(StateHash::Recompose(cut) != whole.total, "a field left out does not add up");
    cut = whole;
    cut.entities.front().fields.front().bytes[0] = static_cast<char>(cut.entities.front().fields.front().bytes[0] ^ 1);
    CHECK_MSG(StateHash::Recompose(cut) != whole.total, "a byte changed does not add up");
    cut = whole;
    cut.world.front().fields.clear();
    CHECK_MSG(StateHash::Recompose(cut) != whole.total, "a world term left out does not add up");
}

// Worlds made by a generator that is the same on every compiler (the engine's own stream), so a component combination nobody
// wrote a world for is held to Compute as well.
void testRandomWorldsAddUp() {
    StateHash::ClearContributors();
    int built = 0;
    for (uint64_t seed = 1; seed <= 24; ++seed) {
        RandomService source;
        RandomStream& random = source.Stream("hs17.worlds", seed);
        entt::registry registry;
        if (random.Below(2) == 0) EntityIds::Attach(registry);
        const uint32_t count = 1 + random.Below(40);
        std::vector<entt::entity> entities;
        for (uint32_t i = 0; i < count; ++i) {
            const entt::entity entity = registry.create();
            if (random.Below(3) != 0) EntityIds::AssignIfInUse(registry, entity);
            entities.push_back(entity);
            const uint32_t has = random.Below(256);
            const auto number = [&] { return static_cast<float>(random.Below(2000)) / 16.0f - 60.0f; };
            if (has & 1u) registry.emplace<TransformComponent>(entity, TransformComponent{{number(), number(), number()}, {number(), 0.0f, 0.0f}, {1.0f, number(), 1.0f}});
            if (has & 2u) {
                auto& body = registry.emplace<RigidBodyComponent>(entity);
                body.velocity = {number(), number(), number()};
                body.isSleeping = random.Below(2) == 0;
                if (random.Below(3) == 0) body.maxFallSpeed = 4.0f;
            }
            if (has & 4u) registry.emplace<ScriptComponent>(entity).state = {{"a", number()}};
            if (has & 8u) registry.emplace<GroupsComponent>(entity, GroupsComponent{{"z", "a", "a", ""}});
            if (has & 16u) registry.emplace<InactiveComponent>(entity);
            if (has & 32u) {
                auto& tiles = registry.emplace<TilemapComponent>(entity);
                tiles.Resize(random.Below(70), random.Below(5));
                if (!tiles.cells.empty()) tiles.cells[random.Below(static_cast<uint32_t>(tiles.cells.size()))] = static_cast<int32_t>(random.Below(9));
                if (random.Below(2) == 0 && !tiles.cells.empty()) tiles.cells.resize(tiles.cells.size() - 1);
            }
            if (has & 64u) registry.emplace<SpriteAnimationComponent>(entity).frame = random.Below(9);
            if (has & 128u) registry.emplace<CharacterControllerComponent>(entity).state.floorEntity = entities.front();
        }
        if (random.Below(2) == 0) registry.destroy(entities[random.Below(count)]);
        if (random.Below(2) == 0) registry.ctx().emplace<PhysicsSettings>().stableContactOrder = random.Below(2) == 0;
        if (random.Below(2) == 0) registry.ctx().emplace<GlobalState>().SetFloat("n", static_cast<float>(random.Below(9)));
        if (random.Below(2) == 0) RandomService::Get(registry).Stream("s", random.Below(3)).NextU64();
        checkAddsUp(registry, "random world " + std::to_string(seed));
        ++built;
    }
    CHECK_EQ(built, 24);
}

// Two registries that hold one world with stable ids, made in different orders: the same breakdown, entry for entry.
void testOneWorldHasOneBreakdown() {
    StateHash::ClearContributors();
    const auto make = [](entt::registry& registry, const std::vector<int>& order) {
        EntityIds::Attach(registry);
        for (const int which : order) {
            const entt::entity entity = registry.create();
            CHECK(EntityIds::AssignExact(registry, entity, static_cast<EntityIds::Id>(which)));
            registry.emplace<TransformComponent>(entity, TransformComponent{{static_cast<float>(which), 0.0f, 0.0f}, {}, {1.0f, 1.0f, 1.0f}});
            addName(registry, entity, ("e" + std::to_string(which)).c_str());
        }
    };
    entt::registry first;
    entt::registry second;
    make(first, {1, 2, 3, 4, 5});
    make(second, {4, 2, 5, 1, 3});
    CHECK_EQ(StateHash::Compute(first), StateHash::Compute(second));
    const StateHash::StateBreakdown a = StateHash::Breakdown(first);
    CHECK_EQ(a.entities.size(), size_t{5});
    CHECK(a == StateHash::Breakdown(second));
    for (size_t i = 0; i < a.entities.size(); ++i) CHECK_EQ(a.entities[i].key, static_cast<uint64_t>(i + 1));
}

void runTests() {
    testComputeIsWhatItWasBeforeTheBreakdown();
    testTheBreakdownAddsUpToCompute();
    testRandomWorldsAddUp();
    testOneWorldHasOneBreakdown();
}

} // namespace

TEST_MAIN("test_statebreakdown", 8)
