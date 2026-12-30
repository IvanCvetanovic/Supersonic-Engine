// Desync diagnosis (card HS17): a breakdown of the state hash that names the entity and the field.
//
// The first part pins StateHash::Compute for worlds that reach every term it folds, with values read from the code before the
// card touched it: the breakdown is built out of the same fold, so a byte that moved would move these.

#include "TestHarness.hpp"

#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/AudioClipInfo.hpp"
#include "core/AudioLedger.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/GlobalState.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/HitboxSystem.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PlayerAim.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RecordingSession.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneMembership.hpp"
#include "core/SimAnimator.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateBreakdown.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/TweenComponent.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <set>
#include <sstream>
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

// The terms that joined the fold after the pins below were read: a first-person aim and its recoil (HP10) and a mesh collider (HP11).
// Kept out of buildWorld so that those pins stand; every other test of the breakdown builds the world with them.
void addLaterTerms(World& world) {
    entt::registry& registry = world.registry;
    auto& aim = registry.emplace<PlayerAimComponent>(world.camera);
    aim.yaw = 0.75f;
    aim.pitch = -0.25f;
    auto& recoil = registry.emplace<RecoilComponent>(world.camera);
    recoil.pitch = 0.125f;
    recoil.yaw = -0.0625f;
    recoil.pitchVelocity = 1.5f;
    recoil.yawVelocity = -0.5f;
    recoil.shots = 3;
    recoil.quietTicks = 2;
    registry.emplace<MeshColliderComponent>(world.lift).sourcePrimitive = "Cube";
}

void buildFullWorld(World& world) {
    buildWorld(world);
    addLaterTerms(world);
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
// The world with addLaterTerms. Read from StateHash.cpp as HP10 and HP11 wrote it, before their terms were moved into this fold.
constexpr uint64_t kPinWorldLaterTerms = 0x97c657dbae0717f5ull;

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
    {
        World later;
        buildFullWorld(later);
        CHECK_EQ(StateHash::Compute(later.registry), kPinWorldLaterTerms);
    }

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
    buildFullWorld(world);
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
    const StateHash::EntityState* camera = entityNamed(breakdown, "Camera");
    CHECK(camera != nullptr && fieldAt(camera->fields, "PlayerAim.yaw") != nullptr && fieldAt(camera->fields, "Recoil.quietTicks") != nullptr);
    const StateHash::EntityState* lift = entityNamed(breakdown, "Lift");
    CHECK(lift != nullptr && fieldAt(lift->fields, "MeshCollider.contentHash") != nullptr);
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
                // The second argument first: see tools/draw_order.py.
                const uint32_t high = random.Below(5);
                const uint32_t wide = random.Below(70);
                tiles.Resize(wide, high);
                if (!tiles.cells.empty()) tiles.cells[random.Below(static_cast<uint32_t>(tiles.cells.size()))] = static_cast<int32_t>(random.Below(9));
                if (random.Below(2) == 0 && !tiles.cells.empty()) tiles.cells.resize(tiles.cells.size() - 1);
            }
            if (has & 64u) registry.emplace<SpriteAnimationComponent>(entity).frame = random.Below(9);
            if (has & 128u) registry.emplace<CharacterControllerComponent>(entity).state.floorEntity = entities.front();
        }
        RandomStream& later = source.Stream("hs17.worlds.later", seed); // HP10 and HP11: a stream of its own, so the draws above are unmoved
        for (const entt::entity entity : entities) {
            const uint32_t has = later.Below(8);
            if (has & 1u) registry.emplace<PlayerAimComponent>(entity).yaw = static_cast<float>(later.Below(100)) / 32.0f;
            if (has & 2u) registry.emplace<RecoilComponent>(entity).shots = later.Below(9);
            if (has & 4u) registry.emplace<MeshColliderComponent>(entity).sourcePrimitive = later.Below(2) == 0 ? "Cube" : "Plane";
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

// ---- what differs, by name ----------------------------------------------------------------------------

// A number a contributor reads, for "one byte of a contributor's state".
struct Knob {
    uint8_t value{1};
};

void registerKnob() {
    CHECK(StateHash::RegisterContributor("hs17.knob", [](const entt::registry& registry, StateHash::Mixer& out) {
        const Knob* knob = registry.ctx().find<const Knob>();
        const uint8_t value = static_cast<uint8_t>(knob != nullptr ? knob->value : 1);
        out.Named("knob").Bytes(&value, 1);
    }));
}

// One change to the world and the whole of what it must be called: the entity (by its name) or the world's term or contributor, and
// every field that differs.
struct Mutation {
    std::string owner;              // an entity's name, or the term's or contributor's
    std::vector<std::string> paths; // every differing field, in any order
    std::function<void(World&)> change;
};

std::vector<EventQueue::Event>& pendingOf(World& world) {
    // Pending hands out the queue's own list; this world's registry is not const, so writing through it is defined.
    return const_cast<std::vector<EventQueue::Event>&>(EventQueue::Pending(world.registry));
}

std::vector<Mutation> mutations() {
    std::vector<Mutation> table;
    const auto add = [&](const std::string& owner, std::vector<std::string> paths, std::function<void(World&)> change) {
        table.push_back(Mutation{owner, std::move(paths), std::move(change)});
    };
    const auto xyz = [&](const std::string& owner, const std::string& path, std::function<glm::vec3&(World&)> get) {
        for (int axis = 0; axis < 3; ++axis) {
            add(owner, {path + "." + "xyz"[axis]}, [get, axis](World& world) { get(world)[axis] += 1.0f; });
        }
    };
    const auto xy = [&](const std::string& owner, const std::string& path, std::function<glm::vec2&(World&)> get) {
        for (int axis = 0; axis < 2; ++axis) {
            add(owner, {path + "." + "xy"[axis]}, [get, axis](World& world) { get(world)[axis] += 1.0f; });
        }
    };

    // Transform and body.
    xyz("Crate", "Transform.position", [](World& w) -> glm::vec3& { return w.registry.get<TransformComponent>(w.crate).position; });
    xyz("Crate", "Transform.rotation", [](World& w) -> glm::vec3& { return w.registry.get<TransformComponent>(w.crate).rotation; });
    xyz("Crate", "Transform.scale", [](World& w) -> glm::vec3& { return w.registry.get<TransformComponent>(w.crate).scale; });
    const auto body = [](World& w) -> RigidBodyComponent& { return w.registry.get<RigidBodyComponent>(w.crate); };
    xyz("Crate", "RigidBody.velocity", [body](World& w) -> glm::vec3& { return body(w).velocity; });
    xyz("Crate", "RigidBody.angularVelocity", [body](World& w) -> glm::vec3& { return body(w).angularVelocity; });
    add("Crate", {"RigidBody.mass"}, [body](World& w) { body(w).mass += 1.0f; });
    add("Crate", {"RigidBody.isSleeping"}, [body](World& w) { body(w).isSleeping = true; });
    add("Crate", {"RigidBody.sleepTimer"}, [body](World& w) { body(w).sleepTimer += 1.0f; });
    add("Crate", {"RigidBody.gravityScale"}, [body](World& w) { body(w).gravityScale = 0.25f; });
    add("Crate", {"RigidBody.maxLinearSpeed"}, [body](World& w) { body(w).maxLinearSpeed = 1.0f; });
    add("Crate", {"RigidBody.maxFallSpeed"}, [body](World& w) { body(w).maxFallSpeed = 1.0f; });
    add("Crate", {"Groups[0].name"}, [](World& w) { w.registry.get<GroupsComponent>(w.crate).names = {"lopse", "props"}; });
    add("Crate", {"Groups[0].length", "Groups[0].name"}, [](World& w) { w.registry.get<GroupsComponent>(w.crate).names = {"loosely", "props"}; });
    add("Crate", {"Groups[1].name"}, [](World& w) { w.registry.get<GroupsComponent>(w.crate).names = {"loose", "propz"}; });
    add("Crate", {"Groups[1].length", "Groups[1].name"}, [](World& w) { w.registry.get<GroupsComponent>(w.crate).names = {"loose", "propss"}; });
    add("Crate", {"Groups.count", "Groups[2].length", "Groups[2].name"}, [](World& w) { w.registry.get<GroupsComponent>(w.crate).names.push_back("zz"); });

    // Character controller.
    const auto character = [](World& w) -> CharacterControllerComponent::State& { return w.registry.get<CharacterControllerComponent>(w.hero).state; };
    add("Hero", {"CharacterController.grounded"}, [character](World& w) { character(w).grounded = false; });
    add("Hero", {"CharacterController.onWall"}, [character](World& w) { character(w).onWall = true; });
    add("Hero", {"CharacterController.onCeiling"}, [character](World& w) { character(w).onCeiling = false; });
    xyz("Hero", "CharacterController.floorNormal", [character](World& w) -> glm::vec3& { return character(w).floorNormal; });
    xyz("Hero", "CharacterController.wallNormal", [character](World& w) -> glm::vec3& { return character(w).wallNormal; });
    xyz("Hero", "CharacterController.floorVelocity", [character](World& w) -> glm::vec3& { return character(w).floorVelocity; });
    xyz("Hero", "CharacterController.floorLocalPoint", [character](World& w) -> glm::vec3& { return character(w).floorLocalPoint; });
    xyz("Hero", "CharacterController.floorPosition", [character](World& w) -> glm::vec3& { return character(w).floorPosition; });
    xyz("Hero", "CharacterController.floorRotation", [character](World& w) -> glm::vec3& { return character(w).floorRotation; });
    xyz("Hero", "CharacterController.floorScale", [character](World& w) -> glm::vec3& { return character(w).floorScale; });
    xyz("Hero", "CharacterController.lastPosition", [character](World& w) -> glm::vec3& { return character(w).lastPosition; });
    add("Hero", {"CharacterController.floor"}, [character](World& w) { character(w).floorEntity = w.crate; });
    add("Hero", {"CharacterController.ticksSinceGrounded"}, [character](World& w) { character(w).ticksSinceGrounded += 1; });

    // Projectile.
    const auto bullet = [](World& w) -> ProjectileComponent& { return w.registry.get<ProjectileComponent>(w.bullet); };
    xyz("Bullet", "Projectile.velocity", [bullet](World& w) -> glm::vec3& { return bullet(w).velocity; });
    add("Bullet", {"Projectile.ticksAlive"}, [bullet](World& w) { bullet(w).ticksAlive += 1; });
    add("Bullet", {"Projectile.pierced"}, [bullet](World& w) { bullet(w).pierced += 1; });
    add("Bullet", {"Projectile.bounced"}, [bullet](World& w) { bullet(w).bounced += 1; });
    add("Bullet", {"Projectile.stopped"}, [bullet](World& w) { bullet(w).stopped = true; });
    add("Bullet", {"Projectile.passed[0].entity"}, [bullet](World& w) { bullet(w).passed[0].entity = w.hero; });
    add("Bullet", {"Projectile.passed[0].part"}, [bullet](World& w) { bullet(w).passed[0].part = 3; });
    add("Bullet", {"Projectile.passedCount", "Projectile.passed[1].entity", "Projectile.passed[1].part"},
        [bullet](World& w) { bullet(w).passed.push_back({w.hero, 1u}); });

    // Moving platform.
    add("Lift", {"MovingPlatform.segment"}, [](World& w) { w.registry.get<MovingPlatformComponent>(w.lift).segment += 1; });
    add("Lift", {"MovingPlatform.along"}, [](World& w) { w.registry.get<MovingPlatformComponent>(w.lift).along += 1.0f; });
    add("Lift", {"MovingPlatform.pauseLeft"}, [](World& w) { w.registry.get<MovingPlatformComponent>(w.lift).pauseLeft += 1; });

    // Camera rig.
    const auto rig = [](World& w) -> CameraFollowComponent& { return w.registry.get<CameraFollowComponent>(w.camera); };
    add("Camera", {"CameraFollow.flags"}, [rig](World& w) { rig(w).zoomInitialised = true; });
    xy("Camera", "CameraFollow.position", [rig](World& w) -> glm::vec2& { return rig(w).position; });
    xy("Camera", "CameraFollow.velocity", [rig](World& w) -> glm::vec2& { return rig(w).velocity; });
    xy("Camera", "CameraFollow.lookAheadValue", [rig](World& w) -> glm::vec2& { return rig(w).lookAheadValue; });
    xy("Camera", "CameraFollow.lastTarget", [rig](World& w) -> glm::vec2& { return rig(w).lastTarget; });
    add("Camera", {"CameraFollow.zoom"}, [rig](World& w) { rig(w).zoom += 1.0f; });
    add("Camera", {"CameraFollow.zoomVelocity"}, [rig](World& w) { rig(w).zoomVelocity += 1.0f; });
    add("Camera", {"CameraFollow.trauma"}, [rig](World& w) { rig(w).trauma = 0.5f; });
    add("Camera", {"CameraFollow.target"}, [rig](World& w) { rig(w).target.id = EntityIds::Of(w.registry, w.crate); });
    add("Camera", {"CameraFollow.zoomTarget"}, [rig](World& w) { rig(w).zoomTarget += 1.0f; });

    // Script state, the flipbook and the tweens.
    const auto script = [](World& w) -> ScriptComponent& { return w.registry.get<ScriptComponent>(w.scripted); };
    add("Timer", {"Script.state[0:cooldown].value"}, [script](World& w) { script(w).state[0].second += 1.0f; });
    add("Timer", {"Script.state[0:cooldown].name", "Script.state[0:cooldown].value", "Script.state[0:cooldowN].name", "Script.state[0:cooldowN].value"},
        [script](World& w) { script(w).state[0].first = "cooldowN"; });
    add("Timer", {"Script.state[1:phase].value"}, [script](World& w) { script(w).state[1].second += 1.0f; });
    add("Timer", {"Script.state[1:phase].name", "Script.state[1:phase].value", "Script.state[1:fase].name", "Script.state[1:fase].value"},
        [script](World& w) { script(w).state[1].first = "fase"; });
    add("Timer", {"Script.elapsed"}, [script](World& w) { script(w).elapsed += 1.0f; });
    add("Timer", {"Script.clockOrigin"}, [script](World& w) { script(w).clockOrigin += 1.0f; });
    add("Timer", {"Script.clockStarted"}, [script](World& w) { script(w).clockStarted = false; });
    add("Timer", {"SpriteAnimation.frame"}, [](World& w) { w.registry.get<SpriteAnimationComponent>(w.scripted).frame += 1; });
    add("Timer", {"SpriteAnimation.elapsed"}, [](World& w) { w.registry.get<SpriteAnimationComponent>(w.scripted).elapsed += 1.0f; });
    add("Timer", {"SpriteAnimation.playing"}, [](World& w) { w.registry.get<SpriteAnimationComponent>(w.scripted).playing = false; });
    const auto tweens = [](World& w) -> TweenComponent& { return w.registry.get<TweenComponent>(w.scripted); };
    add("Timer", {"Tween.nextId"}, [tweens](World& w) { tweens(w).nextId += 1; });
    add("Timer", {"Tween[0].id"}, [tweens](World& w) { tweens(w).tweens[0].id += 1; });
    add("Timer", {"Tween[0].target"}, [tweens](World& w) { tweens(w).tweens[0].target = TweenTarget::Position; });
    add("Timer", {"Tween[0].loop"}, [tweens](World& w) { tweens(w).tweens[0].loop = TweenLoop::Once; });
    add("Timer", {"Tween[0].finished"}, [tweens](World& w) { tweens(w).tweens[0].finished = true; });
    add("Timer", {"Tween[0].easing"}, [tweens](World& w) { tweens(w).tweens[0].easing += 1; });
    for (int k = 0; k < 4; ++k) {
        const std::string at = "[" + std::to_string(k) + "]";
        add("Timer", {"Tween[0].from" + at}, [tweens, k](World& w) { tweens(w).tweens[0].from[k] += 1.0f; });
        add("Timer", {"Tween[0].to" + at}, [tweens, k](World& w) { tweens(w).tweens[0].to[k] += 1.0f; });
    }
    add("Timer", {"Tween[0].duration"}, [tweens](World& w) { tweens(w).tweens[0].duration += 1.0f; });
    add("Timer", {"Tween[0].elapsed"}, [tweens](World& w) { tweens(w).tweens[0].elapsed += 1.0f; });
    add("Timer", {"Tween[0].name"}, [tweens](World& w) { tweens(w).tweens[0].name = "alphb"; });
    add("Timer", {"Tween[0].nameBytes", "Tween[0].name"}, [tweens](World& w) { tweens(w).tweens[0].name = "alphas"; });
    add("Timer", {"Tween.count"}, [tweens](World& w) { tweens(w).tweens.push_back(tweens(w).tweens[0]); }); // and the second tween's fields, listed below

    // The tile map and the things on the entity with no id.
    const auto tiles = [](World& w) -> TilemapComponent& { return w.registry.get<TilemapComponent>(w.map); };
    add("Map", {"Tilemap.cells[0..31]"}, [tiles](World& w) { tiles(w).cells[5] += 1; });
    add("Map", {"Tilemap.cells[32..49]"}, [tiles](World& w) { tiles(w).cells[37] += 1; });
    add("Map", {"Tilemap.width", "Tilemap.height"}, [tiles](World& w) {
        tiles(w).width = 5; // the same fifty cells, laid out the other way
        tiles(w).height = 10;
    });
    add("Map", {"SceneMember.scene"}, [](World& w) { w.registry.get<SceneMember>(w.map).id = 3; });
    add("Ground", {"Heightmap.contentHash"}, [](World& w) { w.registry.get<HeightfieldColliderComponent>(w.terrain).sourcePath = "tests/fixtures/heightmap/steps8.png"; });
    add("Ground", {"Heightmap.read", "Heightmap.contentHash"},
        [](World& w) { w.registry.get<HeightfieldColliderComponent>(w.terrain).sourcePath = "tests/fixtures/heightmap/not_there.png"; });

    // A first-person aim, its recoil (HP10) and a mesh collider (HP11).
    const auto aim = [](World& w) -> PlayerAimComponent& { return w.registry.get<PlayerAimComponent>(w.camera); };
    add("Camera", {"PlayerAim.yaw"}, [aim](World& w) { aim(w).yaw += 1.0f; });
    add("Camera", {"PlayerAim.pitch"}, [aim](World& w) { aim(w).pitch += 1.0f; });
    const auto recoil = [](World& w) -> RecoilComponent& { return w.registry.get<RecoilComponent>(w.camera); };
    add("Camera", {"Recoil.pitch"}, [recoil](World& w) { recoil(w).pitch += 1.0f; });
    add("Camera", {"Recoil.yaw"}, [recoil](World& w) { recoil(w).yaw += 1.0f; });
    add("Camera", {"Recoil.pitchVelocity"}, [recoil](World& w) { recoil(w).pitchVelocity += 1.0f; });
    add("Camera", {"Recoil.yawVelocity"}, [recoil](World& w) { recoil(w).yawVelocity += 1.0f; });
    add("Camera", {"Recoil.shots"}, [recoil](World& w) { recoil(w).shots += 1; });
    add("Camera", {"Recoil.quietTicks"}, [recoil](World& w) { recoil(w).quietTicks += 1; });
    const auto mesh = [](World& w) -> MeshColliderComponent& { return w.registry.get<MeshColliderComponent>(w.lift); };
    add("Lift", {"MeshCollider.contentHash"}, [mesh](World& w) { mesh(w).sourcePrimitive = "Sphere"; });
    add("Lift", {"MeshCollider.built", "MeshCollider.contentHash"}, [mesh](World& w) { mesh(w).sourcePrimitive = "Nothing"; });

    // The world's own terms.
    add("ids", {"ids.next"}, [](World& w) { CHECK(EntityIds::Reserve(w.registry) != EntityIds::kNone); });
    const auto physics = [](World& w) -> PhysicsSettings& { return w.registry.ctx().get<PhysicsSettings>(); };
    for (int axis = 0; axis < 3; ++axis) {
        add("physics", {std::string("physics.gravity.") + "xyz"[axis]}, [physics, axis](World& w) { physics(w).gravity[axis] += 1.0f; });
    }
    add("physics", {"physics.hasGroundPlane"}, [physics](World& w) { physics(w).hasGroundPlane = false; });
    add("physics", {"physics.groundPlaneY"}, [physics](World& w) { physics(w).groundPlaneY += 1.0f; });
    add("physics", {"physics.switches"}, [physics](World& w) { physics(w).sortedContactExits = true; });
    add("physics", {"physics.switches"}, [physics](World& w) { physics(w).canonicalOrder = true; });
    add("physics", {"physics.switches"}, [physics](World& w) { physics(w).canonicalScriptOrder = true; });
    add("physics", {"physics.switches"}, [physics](World& w) { physics(w).groundPlaneUsesShapes = true; });
    // The ragdoll switch (HP8) changes what the solver computes, so it is part of what a tick is, though it is a game's setting and not the scene's.
    add("physics", {"physics.ragdollKeepsLimbsOut"}, [](World& w) { w.registry.ctx().emplace<RagdollSettings>().keepLimbsOutOfLevel = true; });
    const auto solver = [&](const std::string& field, std::function<void(SolverSettings&)> change) {
        add("physics", {"physics.solver." + field}, [physics, change](World& w) { change(physics(w).solver); });
    };
    solver("velocityIterations", [](SolverSettings& s) { s.velocityIterations += 1; });
    solver("jointIterations", [](SolverSettings& s) { s.jointIterations += 1; });
    solver("slop", [](SolverSettings& s) { s.slop *= 2.0f; });
    solver("correction", [](SolverSettings& s) { s.correction *= 0.5f; });
    solver("restVelocity", [](SolverSettings& s) { s.restVelocity *= 2.0f; });
    solver("bounceBurial", [](SolverSettings& s) { s.bounceBurial *= 2.0f; });
    solver("sleepLinearVelocity", [](SolverSettings& s) { s.sleepLinearVelocity *= 2.0f; });
    solver("sleepAngularVelocity", [](SolverSettings& s) { s.sleepAngularVelocity *= 2.0f; });
    solver("sleepTime", [](SolverSettings& s) { s.sleepTime *= 2.0f; });
    solver("sleepWakeDistance", [](SolverSettings& s) { s.sleepWakeDistance *= 2.0f; });
    solver("defaultFriction", [](SolverSettings& s) { s.defaultFriction *= 0.5f; });
    solver("defaultRestitution", [](SolverSettings& s) { s.defaultRestitution = 0.5f; });
    solver("stepHz", [](SolverSettings& s) { s.stepHz *= 2.0f; });

    add("exceptions", {"exceptions.pairTotal", "exceptions.pair[0]"}, [](World& w) {
        w.registry.ctx().get<CollisionExceptions>().pairs[0] = CollisionExceptions::KeyFor(w.crate, w.lift);
    });
    add("hold", {"hold.worldHeld"}, [](World& w) { w.registry.ctx().get<TimeControl>().worldHeld = false; });
    add("hold", {"hold.holdTicksRemaining"}, [](World& w) { w.registry.ctx().get<TimeControl>().holdTicksRemaining += 1; });
    add("hold", {"hold.heldTicks"}, [](World& w) { w.registry.ctx().get<SimulationClock>().heldTicks += 1; });
    add("events", {"events.total", "events[0].value[0]"}, [](World& w) { pendingOf(w)[0].value[0] += 1.0f; });
    add("events", {"events.total", "events[0].name"}, [](World& w) { pendingOf(w)[0].name = 16; });
    add("events", {"events.total", "events[1].kind"}, [](World& w) { pendingOf(w)[1].kind += 1; });
    add("events", {"events.total", "events[0].source"}, [](World& w) { pendingOf(w)[0].source += 100; });
    add("events", {"events.total", "events[0].target"}, [](World& w) { pendingOf(w)[0].target += 100; });
    add("events", {"events.total", "events.count", "events[2].name", "events[2].kind", "events[2].source", "events[2].target",
                   "events[2].value[0]", "events[2].value[1]", "events[2].value[2]", "events[2].value[3]"},
        [](World& w) {
            EventQueue::Event third;
            third.name = 99;
            pendingOf(w).push_back(third);
        });
    const std::string wander = "random.stream[" + std::to_string(RandomService::StreamKey("wander", 3)) + "].state";
    add("random", {"random", wander, "random.streamSum"}, [](World& w) { RandomService::Get(w.registry).Stream("wander", 3).NextU64(); });
    add("audio", {"audio", "audio.sound[1].volume", "audio.soundSum"}, [](World& w) { AudioLedger::For(w.registry).Entries()[0].volume = 0.25f; });
    add("globals", {"globals", "globals.number[score].value", "globals.numberSum"},
        [](World& w) { w.registry.ctx().get<GlobalState>().SetFloat("score", 31.0f); });
    add("globals", {"globals", "globals.string[mode].value", "globals.stringSum"},
        [](World& w) { w.registry.ctx().get<GlobalState>().SetString("mode", "easy"); });
    add("scenes", {"scenes", "scenes.entities[0]"}, [](World& w) { w.registry.ctx().get<LoadedScenes>().scenes[0].entities = 2; });
    add("scenes", {"scenes", "scenes.id[0]"}, [](World& w) { w.registry.ctx().get<LoadedScenes>().scenes[0].id = 5; });

    // A contributor's one byte.
    add("hs17.knob", {"knob"}, [](World& w) { w.registry.ctx().insert_or_assign(Knob{2}); });
    return table;
}

// The fields of the second tween a push adds: every one of the first's, under [1].
std::vector<std::string> secondTweenPaths(const StateHash::EntityState& timer) {
    std::vector<std::string> paths;
    for (const StateHash::Field& field : timer.fields) {
        if (field.path.rfind("Tween[0].", 0) == 0) paths.push_back("Tween[1]." + field.path.substr(9));
    }
    return paths;
}

std::string joined(std::vector<std::string> names) {
    std::sort(names.begin(), names.end());
    std::string all;
    for (const std::string& name : names) all += name + " ";
    return all;
}

void testEachChangeIsNamed() {
    StateHash::ClearContributors();
    registerContributors();
    registerKnob();
    World original;
    buildFullWorld(original);
    const StateHash::StateBreakdown before = StateHash::Breakdown(original.registry);
    CHECK_MSG(!StateHash::FirstDivergence(before, before), "a breakdown does not differ from itself");
    CHECK(StateHash::DescribeDivergence(before, before).empty());

    const std::vector<Mutation> table = mutations();
    int named = 0;
    for (const Mutation& mutation : table) {
        World world;
        buildFullWorld(world);
        CHECK_MSG(StateHash::Compute(world.registry) == before.total, "the same world twice");
        mutation.change(world);
        const std::string label = mutation.owner + " " + joined(mutation.paths);
        CHECK_MSG(StateHash::Compute(world.registry) != before.total, label + ": the hash moves");

        const StateHash::StateBreakdown after = StateHash::Breakdown(world.registry);
        const StateHash::Divergence found = StateHash::FirstDivergence(before, after);
        std::vector<std::string> expected = mutation.paths;
        if (mutation.paths == std::vector<std::string>{"Tween.count"}) {
            const StateHash::EntityState* timer = entityNamed(before, "Timer");
            CHECK(timer != nullptr);
            if (timer != nullptr) {
                const std::vector<std::string> more = secondTweenPaths(*timer);
                expected.insert(expected.end(), more.begin(), more.end());
            }
        }
        std::vector<std::string> got;
        for (const StateHash::FieldDifference& difference : found.fields) got.push_back(difference.path);
        const std::string owner = found.kind == StateHash::Divergence::Kind::Entity ? found.name : found.term;
        const bool exact = owner == mutation.owner && joined(got) == joined(expected) && found.onlyIn == 0 && found.moreEntities == 0 && found.otherTerms.empty();
        CHECK_MSG(exact, label + ": named as \"" + owner + "\" " + joined(got) + "and " + std::to_string(found.moreEntities) + " more entities, "
                             + joined(found.otherTerms) + "other terms");
        const std::string words = StateHash::DescribeDivergence(before, after);
        bool inWords = !words.empty() && words.find(mutation.owner) != std::string::npos;
        for (const std::string& path : mutation.paths) inWords = inWords && words.find(path) != std::string::npos;
        CHECK_MSG(inWords, label + ": the description says it: " + words);
        ++named;
    }
    CHECK_EQ(named, static_cast<int>(table.size()));
    StateHash::ClearContributors();
}

// THE COMPLETENESS of the table above: every field the big world folds is named by some mutation. A field added to the hash without
// a mutation here is a red test. By path alone: the fold is the same code for every entity.
std::set<std::string> unnamedFields(const StateHash::StateBreakdown& breakdown, const std::vector<Mutation>& table) {
    std::set<std::string> covered;
    for (const Mutation& mutation : table) covered.insert(mutation.paths.begin(), mutation.paths.end());
    // Constants: a marker is the tag that opens a part, and these values never differ while the field exists.
    const auto constant = [](const StateHash::Field& field) {
        return field.type == StateHash::FieldType::Marker || field.path == "Inactive.value" || field.path == "Persist.value" || field.path == "physics.solver"
               || field.path == "Tween[0].reserved";
    };
    std::set<std::string> missing;
    const auto check = [&](const std::vector<StateHash::Field>& fields) {
        for (const StateHash::Field& field : fields) {
            // Lines that are not mixed (one event, one write of a service) explain a term: they are not the fold.
            if (field.mixed && !constant(field) && covered.count(field.path) == 0) missing.insert(field.path);
        }
    };
    for (const StateHash::EntityState& entity : breakdown.entities) check(entity.fields);
    for (const StateHash::WorldTerm& term : breakdown.world) check(term.fields);
    return missing;
}

void testTheTableCoversEveryField() {
    StateHash::ClearContributors();
    World world;
    buildFullWorld(world);
    const StateHash::StateBreakdown breakdown = StateHash::Breakdown(world.registry);
    CHECK(!breakdown.entities.empty());
    const std::vector<Mutation> table = mutations();
    const std::set<std::string> missing = unnamedFields(breakdown, table);
    std::string list;
    for (const std::string& name : missing) list += name + ", ";
    CHECK_MSG(missing.empty(), "no mutation names: " + list);

    // The control: take one mutation out and the check must report its field.
    std::vector<Mutation> less = table;
    less.erase(less.begin()); // Transform.position.x of the crate
    CHECK_MSG(unnamedFields(breakdown, less).count("Transform.position.x") == 1, "a field no mutation names is reported");
}

// An entity that is there on one side only is named, and so is a component put on one.
void testWhatIsOnOneSideOnly() {
    StateHash::ClearContributors();
    World original;
    buildWorld(original);
    const StateHash::StateBreakdown before = StateHash::Breakdown(original.registry);

    {
        World world;
        buildWorld(world);
        const entt::entity extra = world.registry.create();
        EntityIds::Assign(world.registry, extra);
        addName(world.registry, extra, "Extra");
        const StateHash::Divergence found = StateHash::FirstDivergence(before, StateHash::Breakdown(world.registry));
        CHECK(found.kind == StateHash::Divergence::Kind::Entity);
        CHECK(found.name == "Extra");
        CHECK_EQ(found.onlyIn, 2);
        CHECK_MSG(std::find(found.otherTerms.begin(), found.otherTerms.end(), "ids") != found.otherTerms.end(), "and the next id moved with it");
    }
    {
        World world;
        buildWorld(world);
        world.registry.destroy(world.joint); // an entity with no id and no hashed field of its own: only the count and the seed say it was there
        const StateHash::Divergence found = StateHash::FirstDivergence(before, StateHash::Breakdown(world.registry));
        CHECK(found.kind == StateHash::Divergence::Kind::Entity);
        CHECK_EQ(found.onlyIn, 1);
        CHECK(!found.hasId);
        CHECK_EQ(found.key, static_cast<uint64_t>(entt::to_entity(original.joint)));
    }
    {
        World world;
        buildWorld(world);
        world.registry.emplace<InactiveComponent>(world.crate);
        const StateHash::Divergence found = StateHash::FirstDivergence(before, StateHash::Breakdown(world.registry));
        CHECK(found.name == "Crate");
        std::vector<std::string> got;
        for (const StateHash::FieldDifference& difference : found.fields) got.push_back(difference.path);
        CHECK(joined(got) == joined({"Inactive", "Inactive.value"}));
        CHECK(!found.fields.empty() && found.fields.front().first == "(absent)");
    }
    {
        // Two changes: the first in the canonical order is the headline and the other is counted.
        World world;
        buildWorld(world);
        world.registry.get<TransformComponent>(world.crate).position.x += 1.0f;
        world.registry.get<MovingPlatformComponent>(world.lift).segment += 1;
        world.registry.ctx().get<PhysicsSettings>().gravity.y += 1.0f;
        const StateHash::Divergence found = StateHash::FirstDivergence(before, StateHash::Breakdown(world.registry));
        CHECK(found.name == "Crate");
        CHECK_EQ(found.moreEntities, size_t{1});
        CHECK_EQ(found.otherTerms.size(), size_t{1});
        const std::string words = StateHash::DescribeDivergence(before, StateHash::Breakdown(world.registry));
        CHECK_MSG(words.find("1 more entit") != std::string::npos && words.find("physics") != std::string::npos, words);
    }
    {
        // A value reads as what it is.
        World world;
        buildWorld(world);
        world.registry.get<TransformComponent>(world.crate).position.x = 2.5f;
        world.registry.get<TilemapComponent>(world.map).cells[37] = 9;
        const StateHash::Divergence found = StateHash::FirstDivergence(before, StateHash::Breakdown(world.registry));
        CHECK_EQ(found.fields.size(), size_t{1});
        if (found.fields.size() == 1) {
            CHECK(found.fields[0].first == "1");
            CHECK(found.fields[0].second == "2.5");
        }
        World tiles;
        buildWorld(tiles);
        tiles.registry.get<TilemapComponent>(tiles.map).cells[37] = 9;
        const StateHash::Divergence cell = StateHash::FirstDivergence(before, StateHash::Breakdown(tiles.registry));
        CHECK_EQ(cell.fields.size(), size_t{1});
        if (cell.fields.size() == 1) CHECK_MSG(cell.fields[0].first.find("cell 37") == 0, "the tile is named: " + cell.fields[0].first);
    }
}

// A contributor may name a row of like writes without an index, so that one path comes several times: the n-th of one run is held
// against the n-th of the other.
void testAPathWrittenTwiceIsComparedInOrder() {
    StateHash::ClearContributors();
    static std::vector<float> hp;
    CHECK(StateHash::RegisterContributor("hs17.units", [](const entt::registry&, StateHash::Mixer& out) {
        for (const float one : hp) out.Named("hp").F32(one);
    }));
    entt::registry registry;
    const auto with = [&](std::vector<float> now) {
        hp = std::move(now);
        return StateHash::Breakdown(registry);
    };
    const StateHash::StateBreakdown before = with({10.0f, 20.0f, 30.0f});
    const auto differences = [&](const std::vector<float>& now) {
        std::string all;
        for (const StateHash::FieldDifference& difference : StateHash::FirstDivergence(before, with(now)).fields) {
            all += difference.path + " " + difference.first + " " + difference.second + "; ";
        }
        return all;
    };
    CHECK_MSG(differences({10.0f, 20.0f, 31.0f}) == "hp 30 31; ", "the last: " + differences({10.0f, 20.0f, 31.0f}));
    CHECK_MSG(differences({11.0f, 20.0f, 30.0f}) == "hp 10 11; ", "the first: " + differences({11.0f, 20.0f, 30.0f}));
    CHECK_MSG(differences({10.0f, 20.0f}) == "hp 30 (absent); ", "one fewer: " + differences({10.0f, 20.0f}));
    CHECK_MSG(differences({10.0f, 20.0f, 30.0f, 40.0f}) == "hp (absent) 40; ", "one more: " + differences({10.0f, 20.0f, 30.0f, 40.0f}));
    StateHash::ClearContributors();
}

// ---- the dump ---------------------------------------------------------------------------------------

std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> lines;
    size_t at = 0;
    while (at < text.size()) {
        const size_t end = text.find('\n', at);
        lines.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return lines;
}

std::string joinedLines(const std::vector<std::string>& lines) {
    std::string text;
    for (const std::string& line : lines) text += line + "\n";
    return text;
}

// The lines of `second` that `first` does not have, as a plain diff would show them.
std::vector<std::string> onlyInSecond(const std::string& first, const std::string& second) {
    const std::vector<std::string> before = linesOf(first);
    const std::set<std::string> had(before.begin(), before.end());
    std::vector<std::string> out;
    for (const std::string& line : linesOf(second)) {
        if (had.count(line) == 0) out.push_back(line);
    }
    return out;
}

void testTheDumpRoundTrips() {
    StateHash::ClearContributors();
    registerContributors();
    CHECK(StateHash::RegisterContributor("hs17 text with spaces", [](const entt::registry&, StateHash::Mixer& out) { out.Text("two words\nand a line %"); }));
    World world;
    buildFullWorld(world);
    // Names a line-based file could trip on.
    world.registry.get<TagComponent>(world.crate).tag = "a b\n% - \"q\" \x01";
    world.registry.get<TagComponent>(world.lift).tag = "-";
    world.registry.get<TagComponent>(world.hero).tag = "";
    world.registry.ctx().get<GlobalState>().SetString("a name", "");

    StateHash::StateBreakdown breakdown = StateHash::Breakdown(world.registry);
    breakdown.tick = 61;
    const std::string text = StateHash::Dump(breakdown);
    CHECK_MSG(text.rfind("statebreakdown 1\ntick 61\ntotal ", 0) == 0, "the dump begins with its format, tick and total");

    std::string error;
    const std::optional<StateHash::StateBreakdown> back = StateHash::ParseDump(text, &error);
    CHECK_MSG(back.has_value(), error);
    CHECK(back.has_value() && *back == breakdown);
    CHECK(back.has_value() && StateHash::Dump(*back) == text);
    CHECK(StateHash::ParseDump("something first\nhashring 1\n" + text, &error).has_value());

    StateHash::ClearContributors();
    const std::optional<StateHash::StateBreakdown> empty = StateHash::ParseDump(StateHash::Dump(StateHash::Breakdown(entt::registry{})), &error);
    CHECK_MSG(empty.has_value() && empty->entities.empty() && empty->total == 0, error);
}

// A plain diff of two dumps names the entity and the field: every line that differs says whose it is.
void testADiffOfTwoDumpsNamesTheField() {
    StateHash::ClearContributors();
    World first;
    World second;
    buildWorld(first);
    buildWorld(second);
    CHECK(StateHash::Dump(StateHash::Breakdown(first.registry)) == StateHash::Dump(StateHash::Breakdown(second.registry)));
    second.registry.get<TransformComponent>(second.crate).position.x = 7.0f;
    const std::string crate = "id:" + std::to_string(EntityIds::Of(second.registry, second.crate));
    const std::vector<std::string> different = onlyInSecond(StateHash::Dump(StateHash::Breakdown(first.registry)), StateHash::Dump(StateHash::Breakdown(second.registry)));
    bool named = false;
    bool stray = false;
    for (const std::string& line : different) {
        if (line.rfind(crate + " Transform.position.x f32 ", 0) == 0 && line.size() > 2 && line.substr(line.size() - 2) == " 7") named = true;
        else if (line.rfind("total ", 0) != 0 && line.rfind("entity " + crate + " ", 0) != 0) stray = true;
    }
    CHECK_MSG(named, "the line names the entity, the field and the value: " + joinedLines(different));
    CHECK_MSG(!stray, "and no other line differs but the entity's own and the total: " + joinedLines(different));
    CHECK_EQ(different.size(), size_t{3});
}

void testADamagedDumpIsRefused() {
    StateHash::ClearContributors();
    registerContributors();
    World world;
    buildWorld(world);
    const std::string text = StateHash::Dump(StateHash::Breakdown(world.registry));
    const std::vector<std::string> lines = linesOf(text);
    CHECK(lines.size() > 100);
    if (lines.size() <= 100) return;

    const auto refused = [&](const std::string& damaged, const std::string& word, const std::string& what) {
        std::string error;
        const bool taken = StateHash::ParseDump(damaged, &error).has_value();
        CHECK_MSG(!taken && error.find(word) != std::string::npos, what + " is refused: \"" + error + "\"");
    };
    refused("", "no", "nothing");
    refused("statebreakdown 2\n" + text.substr(std::min<size_t>(17, text.size())), "no", "another version");
    {
        std::vector<std::string> cut = lines;
        cut.resize(lines.size() - 1);
        refused(joinedLines(cut), "cut short", "a dump without its last line");
        cut.resize(lines.size() / 2);
        refused(joinedLines(cut), "cut short", "half a dump");
    }
    const auto lineWith = [&](const std::string& part) {
        for (size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].find(part) != std::string::npos) return i;
        }
        return size_t{0};
    };
    const size_t position = lineWith(" Transform.position.x f32 ");
    const size_t write = lineWith("contributor:hs17.map ");
    CHECK(position != 0 && write != 0);
    {
        std::vector<std::string> gone = lines;
        gone.erase(gone.begin() + static_cast<std::ptrdiff_t>(position));
        refused(joinedLines(gone), "add up", "a dump missing a field");
        gone = lines;
        gone.erase(gone.begin() + static_cast<std::ptrdiff_t>(write));
        refused(joinedLines(gone), "add up", "a dump missing a contributor's write");
    }
    {
        // A term's field is in no entity's chain: only the total can say it was changed.
        std::vector<std::string> bad = lines;
        const size_t gravity = lineWith(" physics.gravity.y f32 ");
        CHECK(gravity != 0);
        const size_t at = bad[gravity].find(" m ");
        CHECK(at != std::string::npos);
        if (at == std::string::npos) return;
        bad[gravity].replace(at + 3, 2, bad[gravity].compare(at + 3, 2, "00") == 0 ? "01" : "00");
        refused(joinedLines(bad), "total", "a term's field changed");
    }
    {
        std::vector<std::string> bad = lines;
        const size_t hex = bad[position].find(" m ");
        CHECK(hex != std::string::npos);
        if (hex == std::string::npos) return;
        bad[position].replace(hex + 3, 2, "zz");
        refused(joinedLines(bad), "line", "bytes that are not hex");
        bad = lines;
        bad[position] = "nonsense";
        refused(joinedLines(bad), "line", "a line of nothing");
        bad = lines;
        bad[position].replace(0, bad[position].find(' '), "id:999");
        refused(joinedLines(bad), "line", "a field under another's name");
    }
    StateHash::ClearContributors();
}

// ---- the ring of recent ticks -------------------------------------------------------------------------

// `count` entities with ids 1..count and two with none, each somewhere.
void buildRow(entt::registry& registry, uint32_t count) {
    EntityIds::Attach(registry);
    for (uint32_t i = 0; i < count; ++i) {
        const entt::entity entity = registry.create();
        EntityIds::Assign(registry, entity);
        registry.emplace<TransformComponent>(entity, TransformComponent{{static_cast<float>(i), 0.0f, 0.0f}, {}, {1.0f, 1.0f, 1.0f}});
    }
    for (int i = 0; i < 2; ++i) registry.emplace<TransformComponent>(registry.create());
    registry.ctx().insert_or_assign(PhysicsSettings{});
}

// A tick of the row: everything with a transform moves up a little; `at` and `what` make one run go its own way.
void stepRow(entt::registry& registry, uint64_t tick, uint64_t at, int what) {
    for (const entt::entity entity : registry.view<TransformComponent>()) registry.get<TransformComponent>(entity).position.y += 0.5f;
    if (tick != at) return;
    if (what == 0) registry.get<TransformComponent>(EntityIds::Find(registry, 6)).position.z += 1.0f;
    if (what == 1) registry.ctx().get<PhysicsSettings>().gravity.y += 1.0f;
}

StateHash::HashRing recordRow(const StateHash::HashRing::Config& config, uint64_t ticks, uint64_t at, int what) {
    entt::registry registry;
    buildRow(registry, 10);
    StateHash::HashRing ring(config);
    for (uint64_t tick = 0; tick < ticks; ++tick) {
        ring.Record(registry, tick);
        stepRow(registry, tick, at, what);
    }
    return ring;
}

// A term of the world that one side has and the other does not is named, whichever side it is on.
void testATermOnOneSideOnly() {
    StateHash::ClearContributors();
    entt::registry with;
    buildRow(with, 3);
    entt::registry without;
    buildRow(without, 3);
    without.ctx().erase<PhysicsSettings>();
    const StateHash::StateBreakdown a = StateHash::Breakdown(with);
    const StateHash::StateBreakdown b = StateHash::Breakdown(without);
    const StateHash::Divergence first = StateHash::FirstDivergence(a, b);
    CHECK(first.kind == StateHash::Divergence::Kind::World && first.term == "physics" && first.onlyIn == 1);
    const StateHash::Divergence second = StateHash::FirstDivergence(b, a);
    CHECK(second.kind == StateHash::Divergence::Kind::World && second.term == "physics" && second.onlyIn == 2);
    CHECK(StateHash::DescribeDivergence(b, a).find("only in the second") != std::string::npos);
}

void testATickOfHashes() {
    StateHash::ClearContributors();
    registerContributors();
    World world;
    buildWorld(world);
    const StateHash::StateBreakdown breakdown = StateHash::Breakdown(world.registry);
    const StateHash::TickHashes tick = StateHash::HashTick(world.registry, 12, 4, true);
    CHECK_EQ(tick.tick, uint64_t{12});
    CHECK_EQ(tick.total, StateHash::Compute(world.registry));
    CHECK_EQ(tick.entities.size(), breakdown.entities.size());
    CHECK_EQ(tick.terms.size(), breakdown.world.size());
    CHECK_EQ(tick.contributors.size(), breakdown.contributors.size());
    bool entitiesAgree = tick.entities.size() == breakdown.entities.size();
    for (size_t i = 0; entitiesAgree && i < tick.entities.size(); ++i) {
        entitiesAgree = tick.entities[i].hash == breakdown.entities[i].hash && tick.entities[i].key == breakdown.entities[i].key && tick.entities[i].hasId == breakdown.entities[i].hasId;
    }
    CHECK_MSG(entitiesAgree, "each entity's hash, in the breakdown's order");
    bool namesAgree = tick.terms.size() == breakdown.world.size() && tick.contributors.size() == breakdown.contributors.size();
    for (size_t i = 0; namesAgree && i < tick.terms.size(); ++i) namesAgree = tick.terms[i].name == breakdown.world[i].name;
    for (size_t i = 0; namesAgree && i < tick.contributors.size(); ++i) {
        namesAgree = tick.contributors[i].name == breakdown.contributors[i].name && tick.contributors[i].hash == breakdown.contributors[i].value;
    }
    CHECK_MSG(namesAgree, "and the terms and contributors");

    // Chunks: every entity in one, ids first, and each the sum of its own.
    uint32_t counted = 0;
    bool sums = !tick.chunks.empty();
    for (const StateHash::ChunkHash& chunk : tick.chunks) {
        uint64_t sum = 0;
        uint32_t count = 0;
        for (const StateHash::EntityState& entity : breakdown.entities) {
            if (entity.hasId == chunk.hasId && entity.key >= chunk.first && entity.key < chunk.first + 4) {
                sum += entity.hash;
                ++count;
            }
        }
        sums = sums && chunk.first % 4 == 0 && sum == chunk.hash && count == chunk.count && count != 0;
        counted += chunk.count;
    }
    CHECK_MSG(sums, "each chunk is the sum of its entities");
    CHECK_EQ(static_cast<size_t>(counted), breakdown.entities.size());
    CHECK(StateHash::HashTick(world.registry, 12).entities.empty());
    StateHash::ClearContributors();
}

void testTheRingFindsTheFirstDifferingTick() {
    StateHash::ClearContributors();
    StateHash::HashRing::Config config;
    config.chunkSize = 4;
    const StateHash::HashRing a = recordRow(config, 20, 1000, 0);
    const StateHash::HashRing b = recordRow(config, 20, 7, 0);
    CHECK_EQ(a.Ticks().size(), size_t{20});
    CHECK_MSG(!StateHash::FirstDivergence(a, recordRow(config, 20, 1000, 0)).has_value(), "two equal runs do not diverge");

    const std::optional<StateHash::RingDivergence> found = StateHash::FirstDivergence(a, b);
    CHECK(found.has_value());
    if (found) {
        CHECK_EQ(found->tick, uint64_t{8}); // the change was made while tick 7 ran: the state at the top of tick 8 has it
        CHECK(found->chunks == std::vector<std::string>{"id:4..7"});
        CHECK(found->entities.empty());
        CHECK(found->terms.empty());
        CHECK(!found->atOldestCommonTick);
        CHECK(StateHash::DescribeDivergence(*found).find("tick 8") != std::string::npos);
    }
    const std::optional<StateHash::RingDivergence> term = StateHash::FirstDivergence(a, recordRow(config, 20, 3, 1));
    CHECK(term.has_value() && term->tick == 4 && term->chunks.empty() && term->terms == std::vector<std::string>{"physics"});

    config.perEntity = true;
    const std::optional<StateHash::RingDivergence> named = StateHash::FirstDivergence(recordRow(config, 12, 1000, 0), recordRow(config, 12, 7, 0));
    CHECK(named.has_value() && named->entities == std::vector<std::string>{"id:6"});
    CHECK(named.has_value() && StateHash::DescribeDivergence(*named).find("id:6") != std::string::npos);
}

// The lists a tick holds are compared themselves, not only the total they were summed into (rings read from two files).
void testTheRingComparesTheChunks() {
    const auto ringWith = [](uint64_t chunkHash) {
        StateHash::TickHashes tick;
        tick.tick = 5;
        tick.total = 1;
        tick.chunkSize = 64;
        tick.chunks.push_back(StateHash::ChunkHash{true, 0, 1, chunkHash});
        StateHash::HashRing ring;
        ring.Push(tick);
        return ring;
    };
    CHECK(!StateHash::FirstDivergence(ringWith(2), ringWith(2)).has_value());
    const std::optional<StateHash::RingDivergence> found = StateHash::FirstDivergence(ringWith(2), ringWith(3));
    CHECK(found.has_value() && found->tick == 5 && found->chunks == std::vector<std::string>{"id:0..63"});
}

void testTheRingIsBounded() {
    StateHash::ClearContributors();
    StateHash::HashRing::Config config;
    config.maxTicks = 5;
    const StateHash::HashRing capped = recordRow(config, 20, 1000, 0);
    CHECK_EQ(capped.Ticks().size(), size_t{5});
    CHECK(!capped.Ticks().empty() && capped.Ticks().front().tick == 15 && capped.Ticks().back().tick == 19);
    CHECK(capped.At(17) != nullptr && capped.At(17)->tick == 17 && capped.At(14) == nullptr && capped.At(20) == nullptr);

    config = {};
    const size_t one = StateHash::ByteSizeOf(recordRow(config, 1, 1000, 0).Ticks().front());
    CHECK(one > sizeof(StateHash::TickHashes));
    config.maxBytes = one * 3 + one / 2;
    const StateHash::HashRing small = recordRow(config, 20, 1000, 0);
    CHECK_EQ(small.Ticks().size(), size_t{3});
    CHECK(small.Bytes() <= config.maxBytes && small.Bytes() == one * 3);
    config.maxBytes = 1;
    CHECK_EQ(recordRow(config, 4, 1000, 0).Ticks().size(), size_t{1}); // the newest is kept however small the bound

    // The first tick both hold already differs: the runs may have parted before it, and it says so.
    config = {};
    config.maxTicks = 5;
    const std::optional<StateHash::RingDivergence> late = StateHash::FirstDivergence(recordRow(config, 20, 1000, 0), recordRow(config, 20, 2, 0));
    CHECK(late.has_value() && late->tick == 15 && late->atOldestCommonTick);
    CHECK(late.has_value() && StateHash::DescribeDivergence(*late).find("earlier") != std::string::npos);

    // A tick at or before the newest is a rewind: what came after it is gone.
    entt::registry registry;
    buildRow(registry, 3);
    StateHash::HashRing ring;
    for (uint64_t tick = 0; tick < 10; ++tick) ring.Record(registry, tick);
    registry.ctx().get<PhysicsSettings>().gravity.y += 1.0f;
    ring.Record(registry, 4);
    CHECK_EQ(ring.Ticks().size(), size_t{5});
    CHECK(!ring.Ticks().empty() && ring.Ticks().back().tick == 4 && ring.Ticks().back().total == StateHash::Compute(registry));
    ring.Clear();
    CHECK(ring.Ticks().empty() && ring.Bytes() == 0);

    // The size the row asks about (HS17, "open"): a big world's record is chunks, not entities.
    entt::registry big;
    buildRow(big, 5000);
    const size_t bytes = StateHash::ByteSizeOf(StateHash::HashTick(big, 0));
    CHECK_MSG(bytes < 4096, "5,000 entities are " + std::to_string(bytes) + " bytes a tick");
    CHECK_MSG(bytes * 600 < StateHash::HashRing::Config{}.maxBytes, "600 ticks of them fit the default bound");
}

void testTheRingDumps() {
    StateHash::ClearContributors();
    registerContributors();
    StateHash::HashRing::Config config;
    config.chunkSize = 4;
    config.perEntity = true;
    const StateHash::HashRing ring = recordRow(config, 6, 1000, 0);
    const std::string text = StateHash::Dump(ring);
    CHECK_MSG(text.rfind("hashring 1\n", 0) == 0, text.substr(0, 40));
    std::string error;
    const std::optional<StateHash::HashRing> back = StateHash::ParseRing(text, &error);
    CHECK_MSG(back.has_value(), error);
    CHECK(back.has_value() && back->Ticks() == ring.Ticks() && StateHash::Dump(*back) == text);
    CHECK(back.has_value() && !StateHash::FirstDivergence(ring, *back).has_value());

    // A diff of two ring dumps names the tick.
    const std::vector<std::string> different = onlyInSecond(text, StateHash::Dump(recordRow(config, 6, 3, 0)));
    CHECK(!different.empty() && (different.front().rfind("tick 4 ", 0) == 0 || different.front().rfind("tick:4 ", 0) == 0));

    CHECK(!StateHash::ParseRing(text.substr(0, text.size() / 2), &error).has_value());
    CHECK(!StateHash::ParseRing("hashring 1\nchunksize 4\ntick 0 total zz\nend\n", &error).has_value());
    CHECK(!StateHash::ParseRing("", &error).has_value());
    StateHash::ClearContributors();
}

// ---- the replay's hook and the dump it writes ---------------------------------------------------------

constexpr uint64_t kRunTicks = 75;

// What the two runs of a session do: a row of entities that moves, with one difference in one run at one tick.
void buildSessionWorld(entt::registry& registry) {
    buildRow(registry, 10);
    SimulationClock clock;
    clock.fixedDelta = 1.0f / 60.0f;
    registry.ctx().insert_or_assign(clock);
}

// A run of kRunTicks ticks through a session: Step at the top of each, then the tick's work. False when the session refused to start.
bool runSession(RecordingSession& session, entt::registry& registry, const RecordingSession::Paths& paths, uint64_t at, std::string* printed = nullptr) {
    buildSessionWorld(registry);
    if (!session.SetUp(registry, paths, "hs17.scene")) return false;
    for (uint64_t tick = 0; tick < kRunTicks; ++tick) {
        if (!session.Step(registry, tick)) break;
        stepRow(registry, tick, at, 0);
        registry.ctx().get<SimulationClock>().tick = tick + 1;
        registry.ctx().get<SimulationClock>().runTick = tick + 1;
    }
    std::ostringstream out;
    const bool finished = session.Finish(registry, paths.recordPath, out);
    if (printed != nullptr) *printed = out.str();
    return finished;
}

std::filesystem::path scratch(const char* name) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_statebreakdown";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / name;
    std::filesystem::remove(file);
    return file;
}

std::string readWhole(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void testAReplayThatDivergesCallsTheHook() {
    StateHash::ClearContributors();
    const std::string recording = scratch("run.replay").string();
    {
        entt::registry registry;
        RecordingSession session;
        CHECK(runSession(session, registry, {"", recording}, 1000));
    }
    // The control: the same run again reproduces, calls nothing and, with a dump asked for, writes nothing.
    {
        entt::registry registry;
        RecordingSession session;
        int called = 0;
        session.SetDivergenceHook([&](const entt::registry&, const RecordingSession::Divergence&) { ++called; });
        const std::filesystem::path dump = scratch("quiet.dump");
        session.SetStateDump(dump.string(), std::nullopt);
        CHECK(runSession(session, registry, {recording, ""}, 1000));
        CHECK(!session.Diverged());
        CHECK_EQ(called, 0);
        CHECK(!std::filesystem::exists(dump));
    }
    // A run that goes its own way at tick 30 is found at the checkpoint of tick 60, once.
    {
        entt::registry registry;
        RecordingSession session;
        int called = 0;
        RecordingSession::Divergence seen;
        StateHash::StateBreakdown taken;
        session.SetDivergenceHook([&](const entt::registry& world, const RecordingSession::Divergence& divergence) {
            ++called;
            seen = divergence;
            taken = StateHash::Breakdown(world);
        });
        CHECK(runSession(session, registry, {recording, ""}, 30));
        CHECK(session.Diverged());
        CHECK_EQ(called, 1); // the final checkpoint disagrees too, and says nothing more
        CHECK_EQ(seen.tick, uint64_t{60});
        CHECK_EQ(seen.expected, session.ExpectedHash());
        CHECK_EQ(seen.actual, session.ActualHash());
        CHECK(seen.why.empty() && seen.expected != seen.actual);
        CHECK_MSG(taken.total == seen.actual, "the breakdown taken in the hook is of the state that diverged");
    }
    // Only the last checkpoint disagrees: the compare Finish makes calls it as well.
    {
        entt::registry registry;
        RecordingSession session;
        uint64_t at = 0;
        session.SetDivergenceHook([&](const entt::registry&, const RecordingSession::Divergence& divergence) { at = divergence.tick; });
        CHECK(runSession(session, registry, {recording, ""}, 70));
        CHECK_EQ(at, kRunTicks);
    }
    // A scene load the recording does not list is a divergence in words.
    {
        entt::registry registry;
        buildSessionWorld(registry);
        RecordingSession session;
        int called = 0;
        RecordingSession::Divergence seen;
        session.SetDivergenceHook([&](const entt::registry&, const RecordingSession::Divergence& divergence) {
            ++called;
            seen = divergence;
        });
        CHECK(session.SetUp(registry, {recording, ""}, "hs17.scene"));
        SceneLoadInfo load;
        load.to = "another.scene";
        registry.ctx().insert_or_assign(load);
        session.NoteSceneLoaded(registry);
        session.NoteSceneLoaded(registry);
        CHECK_EQ(called, 1);
        CHECK(!seen.why.empty() && seen.expected == 0 && seen.actual == 0);
    }
}

void testTwoRunsDumpTheirSides() {
    StateHash::ClearContributors();
    const std::string recording = scratch("sides.replay").string();
    const std::filesystem::path recorded = scratch("recorded.dump");
    const std::filesystem::path replayed = scratch("replayed.dump");
    // The machine that records writes its state at the tick the other one will name.
    {
        entt::registry registry;
        RecordingSession session;
        session.SetStateDump(recorded.string(), 60);
        CHECK(runSession(session, registry, {"", recording}, 1000));
    }
    // The machine that replays writes its own at the divergence.
    {
        entt::registry registry;
        RecordingSession session;
        session.SetStateDump(replayed.string(), std::nullopt);
        CHECK(runSession(session, registry, {recording, ""}, 30));
        CHECK(session.Diverged());
    }
    const std::string a = readWhole(recorded);
    const std::string b = readWhole(replayed);
    CHECK_MSG(a.rfind("# ", 0) == 0 && b.rfind("# ", 0) == 0, "a first line says what the file is");
    CHECK_MSG(b.find("diverged at tick 60") != std::string::npos, b.substr(0, 120));

    std::string error;
    const std::optional<StateHash::StateBreakdown> first = StateHash::ParseDump(a, &error);
    CHECK_MSG(first.has_value(), error);
    const std::optional<StateHash::StateBreakdown> second = StateHash::ParseDump(b, &error);
    CHECK_MSG(second.has_value(), error);
    if (first && second) {
        CHECK_EQ(first->tick, uint64_t{60});
        CHECK_EQ(second->tick, uint64_t{60});
        const StateHash::Divergence found = StateHash::FirstDivergence(*first, *second);
        CHECK(found.kind == StateHash::Divergence::Kind::Entity && found.hasId && found.key == 6);
        CHECK(found.fields.size() == 1 && found.fields[0].path == "Transform.position.z");
    }
    // And the rings name the first tick, which no checkpoint could: 31, not 60.
    const std::optional<StateHash::HashRing> ringA = StateHash::ParseRing(a, &error);
    CHECK_MSG(ringA.has_value(), error);
    const std::optional<StateHash::HashRing> ringB = StateHash::ParseRing(b, &error);
    CHECK_MSG(ringB.has_value(), error);
    if (ringA && ringB) {
        CHECK_EQ(ringA->Ticks().size(), size_t{61});
        const std::optional<StateHash::RingDivergence> found = StateHash::FirstDivergence(*ringA, *ringB);
        CHECK(found.has_value() && found->tick == 31 && found->chunks == std::vector<std::string>{"id:0..63"});
    }
}

void testTheDumpAtATick() {
    StateHash::ClearContributors();
    // A tick that was asked for is the one written, in a run that also diverges: before the divergence is found and after it.
    {
        const std::string recording = scratch("ticked.replay").string();
        {
            entt::registry registry;
            RecordingSession session;
            CHECK(runSession(session, registry, {"", recording}, 1000));
        }
        for (const uint64_t asked : {uint64_t{40}, uint64_t{70}}) {
            entt::registry registry;
            RecordingSession session;
            const std::filesystem::path file = scratch("diverging.dump");
            session.SetStateDump(file.string(), asked);
            CHECK(runSession(session, registry, {recording, ""}, 30));
            CHECK(session.Diverged() && session.DivergedAtTick() == 60);
            const std::optional<StateHash::StateBreakdown> parsed = StateHash::ParseDump(readWhole(file));
            CHECK_MSG(parsed.has_value() && parsed->tick == asked, "the state of tick " + std::to_string(asked));
        }
    }
    // The last tick of a run, which Step never reaches, is written by Finish; a plain run dumps too.
    {
        entt::registry registry;
        RecordingSession session;
        const std::filesystem::path file = scratch("last.dump");
        session.SetStateDump(file.string(), kRunTicks);
        CHECK(runSession(session, registry, {"", ""}, 1000));
        const std::optional<StateHash::StateBreakdown> parsed = StateHash::ParseDump(readWhole(file));
        CHECK(parsed.has_value() && parsed->tick == kRunTicks && parsed->total == StateHash::Compute(registry));
    }
    // A tick the run never reaches writes nothing.
    {
        entt::registry registry;
        RecordingSession session;
        const std::filesystem::path file = scratch("never.dump");
        session.SetStateDump(file.string(), kRunTicks + 1);
        CHECK(runSession(session, registry, {"", ""}, 1000));
        CHECK(!std::filesystem::exists(file));
    }
    // A path that cannot be written is logged and the run goes on.
    {
        entt::registry registry;
        RecordingSession session;
        session.SetStateDump((scratch("no_such_folder") / "under" / "x.dump").string(), 3);
        std::string printed;
        CHECK(runSession(session, registry, {"", ""}, 1000, &printed));
        CHECK(printed.empty());
    }
}

// ---- the animator on the tick (HP5) and the hit zones that follow it (HP7) --------------------------------------

// One walker of the bender on the tick, ticked until both clocks hold something. Kept out of the pinned worlds, which must not change.
struct Ticked {
    AnimationLibrary library;
    entt::registry registry;
    entt::entity walker{entt::null};
    Ticked() {
        registry.ctx().insert_or_assign<AnimationLibrary*>(&library);
        EntityIds::Attach(registry);
        walker = registry.create();
        EntityIds::Assign(registry, walker);
        addName(registry, walker, "Walker");
        registry.emplace<TransformComponent>(walker);
        registry.emplace<MeshComponent>(walker).filePath = "assets/models/bender.gltf";
        auto& animator = registry.emplace<AnimatorComponent>(walker);
        animator.clipName = "Bend";
        animator.simulated = true;
        AnimationSystem::SyncSkeletons(registry, library);
        for (int i = 0; i < 5; ++i) SimAnimationSystem::Tick(registry, 0.017f);
        animator.blendFromClip = "Bend";
        animator.blendFromTime = 0.25f;
        animator.blendRemaining = 0.125f;
        animator.blendTotal = 0.5f;
    }
    AnimatorComponent& animator() { return registry.get<AnimatorComponent>(walker); }
    SimAnimatorComponent& clock() { return registry.get<SimAnimatorComponent>(walker); }
};

void testTheAnimatorOnTheTickIsNamed() {
    StateHash::ClearContributors();
    Ticked original;
    CHECK(original.registry.all_of<SimAnimatorComponent>(original.walker));
    checkAddsUp(original.registry, "a simulated animator");
    const StateHash::StateBreakdown before = StateHash::Breakdown(original.registry);
    CHECK_EQ(StateHash::HashTick(original.registry, 3, 4, true).total, before.total);

    // Hit zones are authored data a query reads, not state: they are in no hash (HP7), so none in the breakdown either.
    Ticked zoned;
    zoned.registry.emplace<HitboxSetComponent>(zoned.walker).hitboxes.push_back(Hitbox{});
    CHECK_EQ(StateHash::Compute(zoned.registry), before.total);
    checkAddsUp(zoned.registry, "a simulated animator with hit zones");

    using Change = std::function<void(Ticked&)>;
    const std::vector<std::pair<std::string, Change>> table = {
        {"Animator.clipName", [](Ticked& t) { t.animator().clipName = "Bent"; }},
        {"Animator.activeClip", [](Ticked& t) { t.animator().activeClip = "Bent"; }},
        {"Animator.blendFromClip", [](Ticked& t) { t.animator().blendFromClip = "Bent"; }},
        {"Animator.time", [](Ticked& t) { t.animator().time += 0.5f; }},
        {"Animator.speed", [](Ticked& t) { t.animator().speed += 1.0f; }},
        {"Animator.blendFromTime", [](Ticked& t) { t.animator().blendFromTime += 0.5f; }},
        {"Animator.blendRemaining", [](Ticked& t) { t.animator().blendRemaining += 0.5f; }},
        {"Animator.blendTotal", [](Ticked& t) { t.animator().blendTotal += 0.5f; }},
        {"Animator.loop", [](Ticked& t) { t.animator().loop = !t.animator().loop; }},
        {"Animator.playing", [](Ticked& t) { t.animator().playing = !t.animator().playing; }},
        {"Animator.finished", [](Ticked& t) { t.animator().finished = !t.animator().finished; }},
        {"SimAnimator.ticks", [](Ticked& t) { ++t.clock().ticks; }},
        {"SimAnimator.anchorTime", [](Ticked& t) { t.clock().anchorTime += 0.5f; }},
        {"SimAnimator.anchorFromTime", [](Ticked& t) { t.clock().anchorFromTime += 0.5f; }},
        {"SimAnimator.anchorRemaining", [](Ticked& t) { t.clock().anchorRemaining += 0.5f; }},
        {"SimAnimator.anchorSpeed", [](Ticked& t) { t.clock().anchorSpeed += 0.5f; }},
        {"SimAnimator.anchorDelta", [](Ticked& t) { t.clock().anchorDelta += 0.5f; }},
        {"SimAnimator.lastTime", [](Ticked& t) { t.clock().lastTime += 0.5f; }},
        {"SimAnimator.lastFromTime", [](Ticked& t) { t.clock().lastFromTime += 0.5f; }},
        {"SimAnimator.lastRemaining", [](Ticked& t) { t.clock().lastRemaining += 0.5f; }},
        {"SimAnimator.anchorLoop", [](Ticked& t) { t.clock().anchorLoop = !t.clock().anchorLoop; }},
    };
    std::set<std::string> covered{"SimAnimator.rigDigest"};
    for (const auto& [path, change] : table) {
        Ticked other;
        CHECK_EQ(StateHash::Compute(other.registry), before.total);
        change(other);
        checkAddsUp(other.registry, path);
        const StateHash::Divergence found = StateHash::FirstDivergence(before, StateHash::Breakdown(other.registry));
        CHECK_MSG(found.name == "Walker" && found.fields.size() == 1 && found.fields[0].path == path,
                  path + " is named: " + StateHash::DescribeDivergence(before, StateHash::Breakdown(other.registry)));
        covered.insert(path);
    }
    // Another rig: the digest of its content, not its path, is what is named.
    {
        Ticked other;
        const uint32_t bender = other.library.Acquire("assets/models/bender.gltf");
        std::vector<AnimationClip> clips = *other.library.GetClips(bender);
        CHECK(!clips.empty() && !clips[0].channels.empty() && !clips[0].channels[0].values.empty());
        clips[0].channels[0].values.back().x += 0.25f;
        other.library.Insert("changed", *other.library.GetSkeleton(bender), clips);
        other.registry.get<MeshComponent>(other.walker).filePath = "changed";
        const StateHash::Divergence found = StateHash::FirstDivergence(before, StateHash::Breakdown(other.registry));
        CHECK_MSG(found.fields.size() == 1 && found.fields[0].path == "SimAnimator.rigDigest",
                  StateHash::DescribeDivergence(before, StateHash::Breakdown(other.registry)));
    }
    // And every field the walker folds for its animator is one the table names, the string lengths beside their strings aside.
    for (const StateHash::Field& field : before.entities.front().fields) {
        const bool animator = field.path.rfind("Animator.", 0) == 0 || field.path.rfind("SimAnimator.", 0) == 0;
        const bool length = field.path.size() > 5 && field.path.compare(field.path.size() - 5, 5, "Bytes") == 0;
        if (animator && field.mixed && !length) CHECK_MSG(covered.count(field.path) == 1, "no change names " + field.path);
    }
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("statebreakdown");
    testComputeIsWhatItWasBeforeTheBreakdown();
    testTheBreakdownAddsUpToCompute();
    testRandomWorldsAddUp();
    testOneWorldHasOneBreakdown();
    testEachChangeIsNamed();
    testTheTableCoversEveryField();
    testWhatIsOnOneSideOnly();
    testAPathWrittenTwiceIsComparedInOrder();
    testTheDumpRoundTrips();
    testADiffOfTwoDumpsNamesTheField();
    testADamagedDumpIsRefused();
    testATickOfHashes();
    testTheRingFindsTheFirstDifferingTick();
    testTheRingIsBounded();
    testTheRingDumps();
    testAReplayThatDivergesCallsTheHook();
    testTwoRunsDumpTheirSides();
    testTheDumpAtATick();
    testATermOnOneSideOnly();
    testTheRingComparesTheChunks();
    testTheAnimatorOnTheTickIsNamed();
}

} // namespace

TEST_MAIN("test_statebreakdown", 1400)
