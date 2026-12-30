// FAST PROJECTILES (HP1, core/ProjectileSystem.hpp): the component's codec, its place in the state hash, and the mover: a swept sphere once a tick, stop, pierce and ricochet, the hit list, the pushes,
// and nothing at all without a ProjectileComponent. The tick wiring is test_simdriver's and the checkpoint is test_checkpoint's.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/GlobalState.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationHost.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SceneSwitch.hpp"
#include "core/ScriptEngine.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"
#include "editor/InspectorPanel.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

using namespace Supersonic;

namespace {

uint32_t bits(float value) {
    uint32_t out = 0;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) { return bits(a.x) == bits(b.x) && bits(a.y) == bits(b.y) && bits(a.z) == bits(b.z); }

entt::entity makeNamed(entt::registry& registry, const char* name, const glm::vec3& position) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, TagComponent{name});
    registry.emplace<TransformComponent>(entity).position = position;
    EntityIds::Assign(registry, entity);
    return entity;
}

entt::entity byName(entt::registry& registry, const std::string& name) {
    for (auto [entity, tag] : registry.view<const TagComponent>().each()) {
        if (tag.tag == name) return entity;
    }
    return entt::null;
}

// ---- the codec ----------------------------------------------------------------------------------------------------------------------

static void testTheAuthoredFieldsRoundTripAndTheRunningStateDoesNot() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity gun = makeNamed(registry, "Gun", glm::vec3(0.0f));
    const entt::entity shot = makeNamed(registry, "Shot", glm::vec3(1.0f, 2.0f, 3.0f));
    auto& p = registry.emplace<ProjectileComponent>(shot);
    p.velocity = glm::vec3(400.125f, -0.1f, 1.0f / 3.0f);
    p.gravityScale = 0.25f;
    p.drag = 0.1f;
    p.radius = 0.02f;
    p.lifetimeTicks = 123;
    p.layerMask = 0x80000005u;
    p.owner.id = EntityIds::Of(registry, gun);
    p.pierceCount = 3;
    p.bounceCount = 4;
    p.restitution = 0.7f;
    p.hitTriggers = true;
    p.pushMass = 2.5f;
    p.ticksAlive = 9;
    p.pierced = 1;
    p.bounced = 2;
    p.stopped = true;
    p.passed.push_back({gun});

    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(text.find("\"Projectile\"") != std::string::npos, "the component is written");

    entt::registry loaded;
    EntityIds::Attach(loaded);
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    const entt::entity again = byName(loaded, "Shot");
    CHECK(again != entt::null);
    if (again == entt::null) return;
    const auto* q = loaded.try_get<ProjectileComponent>(again);
    CHECK_MSG(q != nullptr, "and read back");
    if (q == nullptr) return;
    CHECK_MSG(sameBits(q->velocity, p.velocity), "the velocity is read to the bit");
    CHECK(bits(q->gravityScale) == bits(p.gravityScale) && bits(q->drag) == bits(p.drag) && bits(q->radius) == bits(p.radius));
    CHECK(q->lifetimeTicks == 123u);
    CHECK(q->layerMask == 0x80000005u);
    CHECK_MSG(q->owner.id == p.owner.id && q->owner.Resolve(loaded) == byName(loaded, "Gun"), "the owner is the entity that was");
    CHECK(q->pierceCount == 3u && q->bounceCount == 4u);
    CHECK(bits(q->restitution) == bits(0.7f) && q->hitTriggers && bits(q->pushMass) == bits(2.5f));
    CHECK_MSG(q->ticksAlive == 0u && q->pierced == 0u && q->bounced == 0u && !q->stopped && q->passed.empty(), "the running state is new");

    // A second write of the loaded world is the first, so nothing is lost or invented on the way.
    CHECK(SceneSerializer::SerializeSnapshot(loaded) == text);

    // An entity without the component writes no key, and a default one is read back as a default one.
    entt::registry plain;
    EntityIds::Attach(plain);
    makeNamed(plain, "Rock", glm::vec3(0.0f));
    CHECK_MSG(SceneSerializer::SerializeSnapshot(plain).find("Projectile") == std::string::npos, "nothing for an entity without the component");
    plain.emplace<ProjectileComponent>(byName(plain, "Rock"));
    entt::registry defaults;
    EntityIds::Attach(defaults);
    CHECK(SceneSerializer::DeserializeFromString(defaults, SceneSerializer::SerializeSnapshot(plain)).ok);
    const auto* d = defaults.try_get<ProjectileComponent>(byName(defaults, "Rock"));
    CHECK(d != nullptr && d->lifetimeTicks == 600u && d->layerMask == 0xFFFFFFFFu && bits(d->gravityScale) == bits(1.0f) && bits(d->radius) == bits(0.05f) &&
          d->pierceCount == 0u && d->bounceCount == 0u && bits(d->restitution) == bits(1.0f) && !d->hitTriggers && d->owner.id == EntityIds::kNone);
}

// An authored count past what a uint32 holds is the most it holds, never a small number (2^32 wrapped to 0: no bounces for "all the bounces"), and one below zero is none.
static void testAuthoredCountsSaturate() {
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.emplace<ProjectileComponent>(makeNamed(registry, "Shot", glm::vec3(0.0f)));
    const std::string text = SceneSerializer::SerializeSnapshot(registry);

    struct Case { const char* written; uint32_t read; };
    for (const Case& c : {Case{"4294967295", 4294967295u}, Case{"4294967296", 4294967295u}, Case{"4294967297", 4294967295u}, Case{"5000000000", 4294967295u}, Case{"1e300", 4294967295u},
                          Case{"-5", 0u}, Case{"2.9", 2u}}) {
        std::string edited = text;
        for (const char* key : {"LifetimeTicks", "PierceCount", "BounceCount"}) {
            const std::size_t at = edited.find(std::string("\"") + key + "\": ");
            CHECK_MSG(at != std::string::npos, key);
            if (at == std::string::npos) return;
            const std::size_t from = at + std::strlen(key) + 4;
            const std::size_t to = edited.find_first_of(",\n}", from);
            edited.replace(from, to - from, c.written);
        }
        entt::registry loaded;
        EntityIds::Attach(loaded);
        CHECK(SceneSerializer::DeserializeFromString(loaded, edited).ok);
        const auto* p = loaded.try_get<ProjectileComponent>(byName(loaded, "Shot"));
        CHECK(p != nullptr);
        if (p == nullptr) continue;
        CHECK_MSG(p->lifetimeTicks == c.read && p->pierceCount == c.read && p->bounceCount == c.read,
                  std::string(c.written) + " read " + std::to_string(p->lifetimeTicks) + "/" + std::to_string(p->pierceCount) + "/" + std::to_string(p->bounceCount));
    }
}

// ---- the hash -----------------------------------------------------------------------------------------------------------------------

static void testTheRunningStateIsHashedAndAuthoredTuningIsNot() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity shot = makeNamed(registry, "Shot", glm::vec3(0.0f));
    const entt::entity wall = makeNamed(registry, "Wall", glm::vec3(1.0f, 0.0f, 0.0f));
    const uint64_t without = StateHash::Compute(registry);

    auto& p = registry.emplace<ProjectileComponent>(shot);
    const uint64_t with = StateHash::Compute(registry);
    CHECK_MSG(with != without, "a projectile is state");

    // Each running value moves the hash, and putting it back puts it back.
    const auto moves = [&](const char* what, const auto& change, const auto& undo) {
        change(registry.get<ProjectileComponent>(shot));
        CHECK_MSG(StateHash::Compute(registry) != with, what);
        undo(registry.get<ProjectileComponent>(shot));
        CHECK_MSG(StateHash::Compute(registry) == with, what);
    };
    moves("velocity", [](ProjectileComponent& c) { c.velocity.x = 1.0f; }, [](ProjectileComponent& c) { c.velocity.x = 0.0f; });
    moves("ticksAlive", [](ProjectileComponent& c) { c.ticksAlive = 1; }, [](ProjectileComponent& c) { c.ticksAlive = 0; });
    moves("pierced", [](ProjectileComponent& c) { c.pierced = 1; }, [](ProjectileComponent& c) { c.pierced = 0; });
    moves("bounced", [](ProjectileComponent& c) { c.bounced = 1; }, [](ProjectileComponent& c) { c.bounced = 0; });
    moves("stopped", [](ProjectileComponent& c) { c.stopped = true; }, [](ProjectileComponent& c) { c.stopped = false; });
    moves("passed", [wall](ProjectileComponent& c) { c.passed.push_back({wall}); }, [](ProjectileComponent& c) { c.passed.clear(); });

    // Which target is in the passed list is told apart, and which cell of a map, not only how many.
    p.passed = {{wall}};
    const uint64_t passedWall = StateHash::Compute(registry);
    p.passed = {{shot}};
    CHECK_MSG(StateHash::Compute(registry) != passedWall, "a different passed target is a different state");
    p.passed = {{wall, 3u}};
    CHECK_MSG(StateHash::Compute(registry) != passedWall, "a different passed cell is a different state");
    p.passed.clear();

    // Authored tuning is not state: a tick never writes it.
    p.radius = 0.5f;
    p.drag = 0.5f;
    p.pierceCount = 9;
    p.layerMask = 1;
    CHECK_MSG(StateHash::Compute(registry) == with, "authored fields do not move the hash");

    registry.remove<ProjectileComponent>(shot);
    CHECK_MSG(StateHash::Compute(registry) == without, "and without the component the hash is exactly the old number");
}

// ---- the mover ----------------------------------------------------------------------------------------------------------------------

constexpr float kDt = 1.0f / 60.0f;

#define CHECK_CLOSE(a, b, eps) \
    do { \
        const double _closeA = static_cast<double>(a); \
        const double _closeB = static_cast<double>(b); \
        const double _closeE = static_cast<double>(eps); \
        ::test::report(std::fabs(_closeA - _closeB) <= _closeE, #a " ~= " #b, __FILE__, __LINE__, \
                       "got " + std::to_string(_closeA) + ", expected " + std::to_string(_closeB) + " (within " + std::to_string(_closeE) + ")"); \
    } while (false)

// A registry in use, with the tick a game does around the mover: the update, then the queued destroys.
struct World {
    entt::registry registry;
    World() { EntityIds::Attach(registry); }

    entt::entity box(const char* name, const glm::vec3& centre, const glm::vec3& size) {
        const entt::entity entity = makeNamed(registry, name, centre);
        registry.emplace<BoxColliderComponent>(entity).size = size;
        return entity;
    }

    // A bullet with no gravity, 2 cm across, unless the case says otherwise.
    entt::entity shot(const char* name, const glm::vec3& position, const glm::vec3& velocity) {
        const entt::entity entity = makeNamed(registry, name, position);
        auto& p = registry.emplace<ProjectileComponent>(entity);
        p.velocity = velocity;
        p.gravityScale = 0.0f;
        p.radius = 0.02f;
        return entity;
    }

    void tick() {
        ProjectileSystem::Update(registry, kDt);
        ScriptEngine::ApplyPendingCommands(registry);
    }

    const std::vector<ProjectileHit>& hits() const { return ProjectileSystem::Hits(registry); }
    ProjectileComponent& projectile(entt::entity entity) { return registry.get<ProjectileComponent>(entity); }
    glm::vec3 position(entt::entity entity) const { return registry.get<TransformComponent>(entity).position; }
    bool alive(entt::entity entity) const { return registry.valid(entity); }
};

// A 2 cm wall face 2.99 m in front of a 400 m/s bullet, which travels 6.7 m in one tick.
static void testABulletStopsAtAWallARigidBodyGoesThrough() {
    {
        // THE CONTROL: the same shot as a rigid body tunnels, so the wall is one the solver misses.
        World w;
        w.box("Wall", glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.02f, 4.0f, 4.0f));
        const entt::entity body = makeNamed(w.registry, "Body", glm::vec3(0.0f));
        auto& rigid = w.registry.emplace<RigidBodyComponent>(body);
        rigid.velocity = glm::vec3(400.0f, 0.0f, 0.0f);
        rigid.useGravity = false;
        w.registry.emplace<SphereColliderComponent>(body).radius = 0.02f;
        for (int i = 0; i < 3; ++i) PhysicsSystem::Update(w.registry, kDt);
        CHECK_MSG(w.registry.get<TransformComponent>(body).position.x > 3.5f, "the control tunnels, or the case shows nothing: x " + std::to_string(w.registry.get<TransformComponent>(body).position.x));
    }
    World w;
    const entt::entity wall = w.box("Wall", glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.02f, 4.0f, 4.0f));
    const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
    ProjectileSystem::Update(w.registry, kDt);
    CHECK_MSG(w.hits().size() == 1, std::to_string(w.hits().size()));
    if (w.hits().empty()) return;
    const ProjectileHit hit = w.hits().front();
    CHECK(hit.projectile == shot && hit.other == wall);
    CHECK_CLOSE(hit.point.x, 2.99f, 1e-3);
    CHECK_CLOSE(hit.normal.x, -1.0f, 1e-3);
    CHECK_CLOSE(hit.approachSpeed, 400.0f, 1e-3);
    CHECK_CLOSE(hit.fraction, (2.99f - 0.02f) / (400.0f * kDt), 1e-3);
    CHECK(hit.outcome == ProjectileOutcome::Stopped && !hit.startsOverlapping && !hit.isTrigger);
    // It rests short of the face, on the near side: the radius and the skin.
    CHECK_CLOSE(w.position(shot).x, 2.99f - 0.02f - 0.0005f, 1e-3);
    CHECK_MSG(w.alive(shot), "the destroy is queued, not done: the layers and scripts of the tick can still read the projectile");
    ScriptEngine::ApplyPendingCommands(w.registry);
    CHECK_MSG(!w.alive(shot) && w.alive(wall), "and the commands step takes it");
}

static void testASpawnInsideOneStepOfAWallAndInsideAWall() {
    {
        // A wall one metre ahead of a bullet that travels 6.7 m: the first tick's sweep from the spawn point finds it.
        World w;
        w.box("Wall", glm::vec3(1.1f, 0.0f, 0.0f), glm::vec3(0.2f, 4.0f, 4.0f));
        w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 1);
        if (!w.hits().empty()) CHECK_CLOSE(w.hits().front().fraction, (1.0f - 0.02f) / (400.0f * kDt), 1e-3);
    }
    {
        // A spawn inside the wall is a hit at the start, not a shot that leaves it.
        World w;
        const entt::entity wall = w.box("Wall", glm::vec3(0.0f), glm::vec3(0.5f, 4.0f, 4.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.1f, 0.0f, 0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 1);
        if (!w.hits().empty()) {
            CHECK(w.hits().front().other == wall && w.hits().front().startsOverlapping && w.hits().front().fraction == 0.0f);
            CHECK(w.hits().front().outcome == ProjectileOutcome::Stopped);
        }
        CHECK_MSG(sameBits(w.position(shot), glm::vec3(0.1f, 0.0f, 0.0f)), "and it did not move");
    }
    {
        // Nor does a ricochet count come out of it: a spawn inside is a stop.
        World w;
        w.box("Wall", glm::vec3(0.0f), glm::vec3(0.5f, 4.0f, 4.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.1f, 0.0f, 0.0f), glm::vec3(-400.0f, 0.0f, 0.0f));
        w.projectile(shot).bounceCount = 3;
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 1);
        if (!w.hits().empty()) CHECK(w.hits().front().startsOverlapping && w.hits().front().outcome == ProjectileOutcome::Stopped);
        CHECK(w.projectile(shot).bounced == 0u);
    }
}

static void testLifetimeGravityAndDrag() {
    {
        World w;
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(3.0f, 0.0f, 0.0f));
        w.projectile(shot).lifetimeTicks = 3;
        w.tick();
        w.tick();
        CHECK_MSG(w.alive(shot), "two of three ticks");
        CHECK_CLOSE(w.position(shot).x, 2.0f * 3.0f * kDt, 1e-6);
        w.tick();
        CHECK_MSG(!w.alive(shot), "the third tick is the last: it moved three ticks and is gone");
    }
    {
        World w;
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(0.0f));
        w.projectile(shot).lifetimeTicks = 0;
        for (int i = 0; i < 1000; ++i) w.tick();
        CHECK_MSG(w.alive(shot), "0 is no limit");
    }
    // Gravity and drag against the same sums done by hand: the solver's order, bit for bit.
    World w;
    PhysicsSettings settings;
    settings.gravity = glm::vec3(0.0f, -10.0f, 0.0f);
    w.registry.ctx().insert_or_assign(settings);
    const entt::entity shot = w.shot("Shot", glm::vec3(0.0f, 100.0f, 0.0f), glm::vec3(5.0f, 2.0f, 0.0f));
    w.projectile(shot).gravityScale = 0.5f;
    w.projectile(shot).drag = 0.25f;
    glm::vec3 velocity(5.0f, 2.0f, 0.0f);
    glm::vec3 position(0.0f, 100.0f, 0.0f);
    for (int i = 0; i < 30; ++i) {
        velocity += settings.gravity * kDt * 0.5f;
        velocity *= DetMath::pow(1.0f - 0.25f, kDt);
        position += velocity * kDt;
        w.tick();
    }
    CHECK_MSG(sameBits(w.position(shot), position), "position " + std::to_string(w.position(shot).y) + " against " + std::to_string(position.y));
    CHECK(sameBits(w.projectile(shot).velocity, velocity) && w.projectile(shot).ticksAlive == 30u);
}

static void testWhatIsNotMoved() {
    World w;
    const entt::entity dynamic = w.shot("Dynamic", glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    w.registry.emplace<RigidBodyComponent>(dynamic);
    const entt::entity kinematic = w.shot("Kinematic", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    w.registry.emplace<RigidBodyComponent>(kinematic).isKinematic = true;
    const entt::entity parent = makeNamed(w.registry, "Parent", glm::vec3(0.0f));
    const entt::entity child = w.shot("Child", glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    w.registry.emplace<HierarchyComponent>(child).parent = parent;
    const entt::entity off = w.shot("Off", glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    Activation::SetActive(w.registry, off, false);
    w.tick();
    CHECK_MSG(w.position(dynamic).x == 0.0f, "a dynamic rigid body is the solver's to move");
    CHECK_MSG(w.position(kinematic).x > 0.0f, "a kinematic one is not");
    CHECK_MSG(w.position(child).x == 0.0f && w.projectile(child).ticksAlive == 0u, "a parented projectile is not moved");
    CHECK_MSG(w.position(off).x == 0.0f && w.projectile(off).ticksAlive == 0u, "a switched-off one is not moved");

    // A velocity that is no number: taken out of the world, nothing asked of the casts.
    World nan;
    const entt::entity lost = nan.shot("Lost", glm::vec3(0.0f), glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f));
    nan.box("Wall", glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.2f, 4.0f, 4.0f));
    nan.tick();
    CHECK(!nan.alive(lost) && nan.hits().empty());
}

static void testNothingAtAllWithoutAProjectile() {
    World w;
    w.box("Wall", glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.2f, 4.0f, 4.0f));
    const entt::entity crate = w.box("Crate", glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(1.0f));
    w.registry.emplace<RigidBodyComponent>(crate);
    const uint64_t before = StateHash::Compute(w.registry);
    ProjectileSystem::Update(w.registry, kDt);
    CHECK(StateHash::Compute(w.registry) == before);
    CHECK_MSG(w.registry.ctx().find<ProjectileHits>() == nullptr && w.registry.ctx().find<ScriptEngine::PendingCommands>() == nullptr, "no list and no queue is made");
    CHECK_MSG(std::as_const(w.registry).storage<ProjectileComponent>() == nullptr, "and no pool");

    // THE CONTROL: with one, there is a list, and its hits are gone with it.
    const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
    w.tick();
    CHECK(w.hits().size() == 1 && !w.alive(shot));
    w.tick();
    CHECK_MSG(w.hits().empty(), "the last tick's hits are not this tick's, with no projectile left to make any");

    // A scene load, an undo or a Stop puts the list out of date: it reads empty.
    w.shot("Again", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
    ProjectileSystem::Update(w.registry, kDt);
    CHECK(w.hits().size() == 1);
    w.registry.ctx().insert_or_assign(SceneGeneration{7});
    CHECK_MSG(w.hits().empty(), "hits of another scene's entities are not read");
}

// A thin wall at x, and the shot's count of what it has hit.
entt::entity thinWall(World& w, const char* name, float x) { return w.box(name, glm::vec3(x, 0.0f, 0.0f), glm::vec3(0.02f, 4.0f, 4.0f)); }

static void testPierceThroughSoManyAndNoTargetTwice() {
    for (const uint32_t pierce : {2u, 10u}) {
        World w;
        std::vector<entt::entity> walls;
        for (int i = 1; i <= 5; ++i) walls.push_back(thinWall(w, ("Wall" + std::to_string(i)).c_str(), static_cast<float>(i)));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        w.projectile(shot).pierceCount = pierce;
        ProjectileSystem::Update(w.registry, kDt);
        const std::size_t expected = pierce == 2u ? 3u : 5u;
        CHECK_MSG(w.hits().size() == expected, std::to_string(w.hits().size()) + " hits with pierce " + std::to_string(pierce));
        if (w.hits().size() != expected) continue;
        float last = 0.0f;
        bool inOrder = true;
        for (std::size_t i = 0; i < expected; ++i) {
            inOrder = inOrder && w.hits()[i].other == walls[i] && w.hits()[i].fraction > last;
            last = w.hits()[i].fraction;
            const ProjectileOutcome outcome = pierce == 2u && i == 2u ? ProjectileOutcome::Stopped : ProjectileOutcome::Pierced;
            inOrder = inOrder && w.hits()[i].outcome == outcome;
        }
        CHECK_MSG(inOrder, "each wall in turn, the last one stopping it when the pierces are spent");
        if (pierce == 2u) {
            CHECK_CLOSE(w.position(shot).x, 3.0f - 0.01f - 0.02f, 2e-3);
        } else {
            CHECK_MSG(w.position(shot).x > 6.0f && !w.projectile(shot).stopped && w.projectile(shot).pierced == 5u, "past all five, with pierces to spare");
        }
    }

    // A thick target that the tick ends inside is hit once. THE CONTROL: forgetting what was passed makes the next sweep, which starts inside it, a new hit.
    for (const bool forget : {false, true}) {
        World w;
        w.box("Block", glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(2.0f, 4.0f, 4.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(90.0f, 0.0f, 0.0f));
        w.projectile(shot).pierceCount = 1;
        w.tick();
        CHECK_MSG(w.alive(shot), "the pierce keeps it");
        if (!w.alive(shot)) continue;
        CHECK(w.hits().size() == 1 && w.position(shot).x > 1.0f && w.position(shot).x < 3.0f);
        if (forget) w.projectile(shot).passed.clear();
        w.tick();
        CHECK_MSG(w.hits().size() == (forget ? 1u : 0u), std::to_string(w.hits().size()) + " hits on the second tick, forget " + std::to_string(forget));
        CHECK(w.alive(shot) == !forget);
    }
}

static void testRicochets() {
    {
        // 45 degrees onto a floor, half the normal speed kept, the tangential speed untouched.
        World w;
        w.box("Floor", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(100.0f, 1.0f, 4.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(10.0f, -10.0f, 0.0f));
        w.projectile(shot).bounceCount = 1;
        w.projectile(shot).restitution = 0.5f;
        std::vector<ProjectileHit> seen;
        for (int i = 0; i < 12; ++i) {
            w.tick();
            seen.insert(seen.end(), w.hits().begin(), w.hits().end());
        }
        CHECK(seen.size() == 1);
        if (!seen.empty()) {
            CHECK(seen.front().outcome == ProjectileOutcome::Bounced);
            CHECK_CLOSE(seen.front().normal.y, 1.0f, 1e-3);
            CHECK_CLOSE(seen.front().approachSpeed, 10.0f, 1e-3);
        }
        CHECK_MSG(w.alive(shot), "the bounce keeps it");
        if (!w.alive(shot)) return;
        CHECK_CLOSE(w.projectile(shot).velocity.x, 10.0f, 1e-4);
        CHECK_CLOSE(w.projectile(shot).velocity.y, 5.0f, 1e-3);
        CHECK(w.position(shot).y > 0.02f && w.projectile(shot).bounced == 1u);
    }
    {
        // A glancing shot onto the floor: 1.2 m/s down, 100 m/s along.
        World w;
        w.box("Floor", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(100.0f, 1.0f, 4.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f, 0.03f, 0.0f), glm::vec3(100.0f, -1.2f, 0.0f));
        w.projectile(shot).bounceCount = 1;
        w.tick();
        CHECK(w.hits().size() == 1);
        CHECK_MSG(w.alive(shot), "the bounce keeps it");
        if (!w.alive(shot)) return;
        CHECK_CLOSE(w.projectile(shot).velocity.x, 100.0f, 1e-3);
        CHECK_CLOSE(w.projectile(shot).velocity.y, 1.2f, 1e-3);
        CHECK(w.position(shot).y > 0.02f);
    }
    {
        // Glancing past a ball: a millimetre inside the sum of the radii is a hit off its flank, a millimetre outside is a miss.
        for (const float y : {0.519f, 0.521f}) {
            World w;
            const entt::entity ball = makeNamed(w.registry, "Ball", glm::vec3(3.0f, 0.0f, 0.0f));
            w.registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
            w.shot("Shot", glm::vec3(0.0f, y, 0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
            ProjectileSystem::Update(w.registry, kDt);
            CHECK_MSG(w.hits().size() == (y < 0.52f ? 1u : 0u), std::to_string(w.hits().size()) + " hits at y " + std::to_string(y));
            if (!w.hits().empty()) CHECK_MSG(w.hits().front().normal.y > 0.99f, "off the flank: " + std::to_string(w.hits().front().normal.y));
        }
    }
    {
        // No speed kept off the surface: the shot slides along it, a hair clear of it, and does not meet it again.
        World w;
        w.box("Floor", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(100.0f, 1.0f, 4.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f, 0.03f, 0.0f), glm::vec3(100.0f, -1.2f, 0.0f));
        w.projectile(shot).bounceCount = 1;
        w.projectile(shot).restitution = 0.0f;
        std::size_t total = 0;
        for (int i = 0; i < 6; ++i) {
            w.tick();
            total += w.hits().size();
        }
        CHECK_MSG(total == 1 && w.alive(shot), std::to_string(total));
        if (w.alive(shot)) {
            CHECK_CLOSE(w.projectile(shot).velocity.y, 0.0f, 1e-4);
            CHECK_CLOSE(w.position(shot).y, 0.02f + kProjectileSkin, 2e-4);
        }
    }
    // A corridor, faces at x = -1 and +1, crossed several times in one tick: the bounces are counted, and the next contact stops.
    for (const uint32_t bounces : {0u, 2u, 3u}) {
        World w;
        w.box("Left", glm::vec3(-1.5f, 0.0f, 0.0f), glm::vec3(1.0f, 4.0f, 4.0f));
        w.box("Right", glm::vec3(1.5f, 0.0f, 0.0f), glm::vec3(1.0f, 4.0f, 4.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        w.projectile(shot).bounceCount = bounces;
        ProjectileSystem::Update(w.registry, kDt);
        const std::size_t expected = bounces == 3u ? 3u : bounces + 1u;
        CHECK_MSG(w.hits().size() == expected, std::to_string(w.hits().size()) + " hits with " + std::to_string(bounces) + " bounces");
        CHECK(w.projectile(shot).bounced == bounces && w.projectile(shot).stopped == (bounces != 3u));
        if (w.hits().size() == expected && bounces == 2u) {
            CHECK(w.hits()[0].outcome == ProjectileOutcome::Bounced && w.hits()[1].outcome == ProjectileOutcome::Bounced && w.hits()[2].outcome == ProjectileOutcome::Stopped);
            CHECK(w.hits()[0].fraction < w.hits()[1].fraction && w.hits()[1].fraction < w.hits()[2].fraction);
        }
    }
    // Bounces in one tick are limited, so that a corner cannot hold the tick: the shot keeps its count for the next.
    World w;
    w.box("Left", glm::vec3(-1.5f, 0.0f, 0.0f), glm::vec3(1.0f, 4.0f, 4.0f));
    w.box("Right", glm::vec3(1.5f, 0.0f, 0.0f), glm::vec3(1.0f, 4.0f, 4.0f));
    const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(4000.0f, 0.0f, 0.0f));
    w.projectile(shot).bounceCount = 1000;
    ProjectileSystem::Update(w.registry, kDt);
    CHECK_MSG(w.hits().size() == static_cast<std::size_t>(kProjectileMaxBouncesPerTick), std::to_string(w.hits().size()));
    CHECK(w.projectile(shot).bounced == static_cast<uint32_t>(kProjectileMaxBouncesPerTick) && std::fabs(w.position(shot).x) < 1.0f);
}

// A STATED LIMIT (ARCHITECTURE.md 7t): the sweep sees the world where the tick's solver left it, so a surface that moved into a ricochet shot finds it already inside, which is a stop however many
// bounces are left; how the surface moved is not known to the mover. THE CONTROL is the same shot at the same wall standing still.
static void testAWallThatMovedIntoARicochetStopsIt() {
    for (const bool moved : {false, true}) {
        World w;
        const entt::entity wall = thinWall(w, "Wall", 1.0f);
        const entt::entity shot = w.shot("Shot", glm::vec3(0.9f, 0.0f, 0.0f), glm::vec3(30.0f, 0.0f, 0.0f));
        w.projectile(shot).bounceCount = 100;
        if (moved) w.registry.get<TransformComponent>(wall).position.x = 0.905f;   // the wall came a step toward the shooter before the sweep
        TransformSystem::UpdateWorldTransforms(w.registry);
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 1);
        if (w.hits().empty()) continue;
        CHECK(w.hits().front().startsOverlapping == moved);
        CHECK_MSG(w.hits().front().outcome == (moved ? ProjectileOutcome::Stopped : ProjectileOutcome::Bounced), moved ? "stopped with its bounces left" : "the control bounces");
        CHECK(w.projectile(shot).bounced == (moved ? 0u : 1u));
    }
}

static void testTiesAndOrderGoByStableId() {
    // Two walls in the very same place: the one with the lower stable id is hit, whichever was made first. THE CONTROL is the same world with the ids the other way round.
    for (const bool secondIsLower : {true, false}) {
        World w;
        entt::entity walls[2];
        for (int i = 0; i < 2; ++i) {
            walls[i] = w.registry.create();
            w.registry.emplace<TransformComponent>(walls[i]).position = glm::vec3(3.0f, 0.0f, 0.0f);
            w.registry.emplace<BoxColliderComponent>(walls[i]).size = glm::vec3(0.02f, 4.0f, 4.0f);
        }
        CHECK(EntityIds::AssignExact(w.registry, walls[0], secondIsLower ? 20 : 10));
        CHECK(EntityIds::AssignExact(w.registry, walls[1], secondIsLower ? 10 : 20));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        w.projectile(shot).pierceCount = 1;
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 2);
        if (w.hits().size() == 2) {
            CHECK_MSG(w.hits()[0].other == walls[secondIsLower ? 1 : 0], "the lower id first");
            CHECK(w.hits()[1].other == walls[secondIsLower ? 0 : 1] && w.hits()[0].outcome == ProjectileOutcome::Pierced && w.hits()[1].outcome == ProjectileOutcome::Stopped);
        }
    }
    // And the list is in the projectiles' id order.
    for (const bool secondIsLower : {true, false}) {
        World w;
        thinWall(w, "Wall", 3.0f);
        entt::entity shots[2];
        for (int i = 0; i < 2; ++i) {
            shots[i] = w.registry.create();
            w.registry.emplace<TransformComponent>(shots[i]).position = glm::vec3(0.0f, static_cast<float>(i), 0.0f);
            auto& p = w.registry.emplace<ProjectileComponent>(shots[i]);
            p.velocity = glm::vec3(400.0f, 0.0f, 0.0f);
            p.gravityScale = 0.0f;
        }
        CHECK(EntityIds::AssignExact(w.registry, shots[0], secondIsLower ? 200 : 100));
        CHECK(EntityIds::AssignExact(w.registry, shots[1], secondIsLower ? 100 : 200));
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 2);
        if (w.hits().size() == 2) CHECK(w.hits()[0].projectile == shots[secondIsLower ? 1 : 0] && w.hits()[1].projectile == shots[secondIsLower ? 0 : 1]);
    }
}

static void testTheOwnerIsNotHit() {
    // A shooter (a box) with a child (a box held out in front of it), and a bullet fired from the middle of the shooter. THE CONTROLS: nobody, and somebody else, as owner.
    for (const int who : {0, 1, 2}) {
        World w;
        const entt::entity shooter = w.box("Shooter", glm::vec3(0.0f), glm::vec3(1.0f));
        const entt::entity gun = w.box("Gun", glm::vec3(0.0f), glm::vec3(0.2f));
        w.registry.emplace<HierarchyComponent>(gun).parent = shooter;
        w.registry.get<TransformComponent>(gun).position = glm::vec3(0.8f, 0.0f, 0.0f);
        const entt::entity bystander = w.box("Bystander", glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(1.0f));
        const entt::entity wall = thinWall(w, "Wall", 3.0f);
        TransformSystem::UpdateWorldTransforms(w.registry);
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        if (who == 0) w.projectile(shot).owner.id = EntityIds::Of(w.registry, shooter);
        if (who == 2) w.projectile(shot).owner.id = EntityIds::Of(w.registry, bystander);
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 1);
        if (w.hits().empty()) continue;
        if (who == 0) {
            CHECK_MSG(w.hits().front().other == wall, "neither the shooter nor what is under it");
        } else {
            CHECK_MSG(w.hits().front().other == shooter && w.hits().front().startsOverlapping, "somebody else's bullet (or nobody's) hits what it starts inside");
        }
    }
}

// What hangs under a projectile is part of it (a fin, a light's volume): the sweep starts inside it and would stop the shot on the first tick. THE CONTROL: the same colliders hanging under somebody else are hit.
static void testAProjectileDoesNotHitWhatHangsUnderIt() {
    for (const bool mine : {true, false}) {
        World w;
        const entt::entity other = makeNamed(w.registry, "Other", glm::vec3(0.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        const entt::entity fin = w.box("Fin", glm::vec3(0.0f), glm::vec3(0.1f));
        const entt::entity tip = w.box("Tip", glm::vec3(0.0f), glm::vec3(0.1f));
        w.registry.emplace<HierarchyComponent>(fin).parent = mine ? shot : other;
        w.registry.emplace<HierarchyComponent>(tip).parent = fin;   // a grandchild
        const entt::entity wall = thinWall(w, "Wall", 3.0f);
        TransformSystem::UpdateWorldTransforms(w.registry);
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 1);
        if (w.hits().empty()) continue;
        if (mine) {
            CHECK_MSG(w.hits().front().other == wall && !w.hits().front().startsOverlapping, "neither a child nor a child of a child");
        } else {
            CHECK_MSG((w.hits().front().other == fin || w.hits().front().other == tip) && w.hits().front().startsOverlapping, "somebody else's colliders are targets");
        }
    }
}

static void testTriggersAndTheLayerMask() {
    for (const int variant : {0, 1, 2}) {   // no triggers; triggers, no pierce; triggers, one pierce
        World w;
        const entt::entity volume = thinWall(w, "Volume", 1.0f);
        w.registry.get<BoxColliderComponent>(volume).isTrigger = true;
        const entt::entity wall = thinWall(w, "Wall", 3.0f);
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        w.projectile(shot).hitTriggers = variant != 0;
        w.projectile(shot).pierceCount = variant == 2 ? 1 : 0;
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == (variant == 2 ? 2u : 1u));
        if (w.hits().empty()) continue;
        if (variant == 0) CHECK(w.hits()[0].other == wall && !w.hits()[0].isTrigger);
        if (variant != 0) CHECK(w.hits()[0].other == volume && w.hits()[0].isTrigger);
        if (variant == 2 && w.hits().size() == 2) CHECK(w.hits()[1].other == wall && w.hits()[1].outcome == ProjectileOutcome::Stopped);
    }
    for (const uint32_t mask : {1u, 3u}) {
        World w;
        const entt::entity wall = thinWall(w, "Wall", 3.0f);
        w.registry.get<BoxColliderComponent>(wall).layer = 2u;
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        w.projectile(shot).layerMask = mask;
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == (mask == 3u ? 1u : 0u));
    }
}

// A trigger is no surface: nothing reflects off it (it is met as any other target is, or gone through), and a shot born inside one, a zone round a muzzle or a target, goes on.
static void testATriggerIsNoSurfaceToBounceOffAndOneTheShotStartsInsideDoesNotStopIt() {
    {
        // A ricochet shot meets a thick volume with no pierce left: it stops there as a shot with no bounces does, and keeps its velocity. THE CONTROL: the same box solid bounces it.
        for (const bool trigger : {true, false}) {
            World w;
            const entt::entity volume = w.box("Volume", glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(1.0f, 4.0f, 4.0f));
            w.registry.get<BoxColliderComponent>(volume).isTrigger = trigger;
            const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(100.0f, 0.0f, 0.0f));
            w.projectile(shot).hitTriggers = true;
            w.projectile(shot).bounceCount = 3;
            ProjectileSystem::Update(w.registry, kDt);
            CHECK(w.hits().size() == 1);
            if (w.hits().empty()) continue;
            CHECK_MSG(w.hits().front().outcome == (trigger ? ProjectileOutcome::Stopped : ProjectileOutcome::Bounced), trigger ? "nothing bounces off a trigger" : "the control bounces");
            CHECK(w.projectile(shot).bounced == (trigger ? 0u : 1u));
            CHECK_MSG(w.projectile(shot).velocity.x == (trigger ? 100.0f : -100.0f), std::to_string(w.projectile(shot).velocity.x));
        }
    }
    {
        // The pierce a trigger entered costs is kept, and after it the wall bounces the shot as ever.
        World w;
        const entt::entity volume = thinWall(w, "Volume", 1.0f);
        w.registry.get<BoxColliderComponent>(volume).isTrigger = true;
        const entt::entity wall = thinWall(w, "Wall", 3.0f);
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(200.0f, 0.0f, 0.0f));
        w.projectile(shot).hitTriggers = true;
        w.projectile(shot).pierceCount = 1;
        w.projectile(shot).bounceCount = 1;
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 2 && w.projectile(shot).pierced == 1u && w.projectile(shot).bounced == 1u);
        if (w.hits().size() == 2) CHECK(w.hits()[0].other == volume && w.hits()[0].outcome == ProjectileOutcome::Pierced && w.hits()[1].other == wall && w.hits()[1].outcome == ProjectileOutcome::Bounced);
    }
    // Born inside a zone: it is told of it, goes on with nothing spent, and meets what is behind. A pierce is still there for the first wall of two.
    for (const uint32_t pierce : {0u, 1u}) {
        World w;
        const entt::entity zone = w.box("Zone", glm::vec3(0.0f), glm::vec3(1.0f, 4.0f, 4.0f));
        w.registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const entt::entity near = thinWall(w, "Near", 3.0f);
        const entt::entity far = thinWall(w, "Far", 4.0f);
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        w.projectile(shot).hitTriggers = true;
        w.projectile(shot).pierceCount = pierce;
        ProjectileSystem::Update(w.registry, kDt);
        CHECK_MSG(w.hits().size() == 2u + pierce, std::to_string(w.hits().size()) + " hits with pierce " + std::to_string(pierce));
        if (w.hits().size() != 2u + pierce) continue;
        CHECK(w.hits()[0].other == zone && w.hits()[0].isTrigger && w.hits()[0].startsOverlapping && w.hits()[0].outcome == ProjectileOutcome::Pierced);
        CHECK(w.hits()[1].other == near && w.hits()[1].outcome == (pierce == 0u ? ProjectileOutcome::Stopped : ProjectileOutcome::Pierced));
        if (pierce == 1u) CHECK(w.hits()[2].other == far && w.hits()[2].outcome == ProjectileOutcome::Stopped);
        CHECK_MSG(w.projectile(shot).pierced == pierce, "the zone spent nothing");
    }
    {
        // Told once: a shot that is still inside on the next tick is not told of it again.
        World w;
        const entt::entity zone = w.box("Zone", glm::vec3(0.0f), glm::vec3(20.0f, 4.0f, 4.0f));
        w.registry.get<BoxColliderComponent>(zone).isTrigger = true;
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(10.0f, 0.0f, 0.0f));
        w.projectile(shot).hitTriggers = true;
        w.tick();
        CHECK(w.hits().size() == 1 && w.alive(shot));
        w.tick();
        CHECK_MSG(w.hits().empty() && w.alive(shot), std::to_string(w.hits().size()));
    }
    // A zone of a tile map's cells, born in the first: one telling for the run, over ticks that cross several cells.
    World w;
    const entt::entity map = makeNamed(w.registry, "Map", glm::vec3(0.0f));
    TilemapComponent tiles;
    tiles.Resize(10, 1);
    for (uint32_t column = 0; column < 8; ++column) tiles.Set(column, 0, TilemapComponent::MakeCell(0));
    w.registry.emplace<TilemapComponent>(map, tiles);
    w.registry.emplace<TilemapColliderComponent>(map).isTrigger = true;
    const entt::entity shot = w.shot("Shot", glm::vec3(0.5f, -0.5f, 0.0f), glm::vec3(75.0f, 0.0f, 0.0f));
    w.projectile(shot).hitTriggers = true;
    std::size_t total = 0;
    for (int i = 0; i < 8; ++i) {
        w.tick();
        total += w.hits().size();
    }
    CHECK_MSG(total == 1 && w.alive(shot) && w.position(shot).x > 8.0f, std::to_string(total) + " tellings, x " + std::to_string(w.alive(shot) ? w.position(shot).x : -1.0f));
}

// A one-row map of thick solid cells at the given columns: cell n is the square from x = n to n + 1, y from -1 to 0.
entt::entity tileWall(World& w, const std::vector<uint32_t>& columns) {
    const entt::entity map = makeNamed(w.registry, "Map", glm::vec3(0.0f));
    TilemapComponent tiles;
    tiles.Resize(10, 1);
    for (const uint32_t column : columns) tiles.Set(column, 0, TilemapComponent::MakeCell(0));
    w.registry.emplace<TilemapComponent>(map, tiles);
    w.registry.emplace<TilemapColliderComponent>(map);
    return map;
}

static void testTileMaps() {
    const glm::vec3 from(0.0f, -0.5f, 0.0f);
    const glm::vec3 fast(400.0f, 0.0f, 0.0f);
    {
        World w;
        const entt::entity map = tileWall(w, {3});
        w.shot("Shot", from, fast);
        ProjectileSystem::Update(w.registry, kDt);
        CHECK(w.hits().size() == 1);
        if (!w.hits().empty()) {
            CHECK(w.hits().front().other == map && w.hits().front().part == 3u);
            CHECK_CLOSE(w.hits().front().point.x, 3.0f, 1e-3);
            CHECK_CLOSE(w.hits().front().normal.x, -1.0f, 1e-3);
        }
    }
    {
        // Two cells side by side are one surface: one pierce gets through the pair.
        World w;
        tileWall(w, {3, 4});
        const entt::entity shot = w.shot("Shot", from, fast);
        w.projectile(shot).pierceCount = 1;
        ProjectileSystem::Update(w.registry, kDt);
        CHECK_MSG(w.hits().size() == 1 && w.position(shot).x > 5.0f, std::to_string(w.hits().size()) + " at x " + std::to_string(w.position(shot).x));
        CHECK(!w.projectile(shot).stopped);
    }
    {
        // Two cells apart are two walls of one map: the second is a new hit, though the map has been passed.
        World w;
        tileWall(w, {2, 5});
        const entt::entity shot = w.shot("Shot", from, fast);
        w.projectile(shot).pierceCount = 1;
        ProjectileSystem::Update(w.registry, kDt);
        CHECK_MSG(w.hits().size() == 2, std::to_string(w.hits().size()));
        if (w.hits().size() == 2) {
            CHECK(w.hits()[0].part == 2u && w.hits()[0].outcome == ProjectileOutcome::Pierced);
            CHECK(w.hits()[1].part == 5u && w.hits()[1].outcome == ProjectileOutcome::Stopped);
        }
    }
    // A slow shot that ends a tick inside a passed cell does not meet it again, nor the next cell of the same run of them.
    for (const std::vector<uint32_t>& columns : {std::vector<uint32_t>{1}, std::vector<uint32_t>{1, 2}}) {
        World w;
        tileWall(w, columns);
        const entt::entity shot = w.shot("Shot", from, glm::vec3(75.0f, 0.0f, 0.0f));
        w.projectile(shot).pierceCount = 1;
        std::size_t total = 0;
        for (int i = 0; i < 4; ++i) {
            w.tick();
            total += w.hits().size();
        }
        CHECK_MSG(total == 1 && w.alive(shot), std::to_string(total) + " with " + std::to_string(columns.size()) + " cells");
        if (w.alive(shot)) CHECK(w.position(shot).x > 3.0f);
    }
}

static void testHitsPushWhatIsDynamic() {
    for (const float pushMass : {0.1f, 0.0f}) {
        World w;
        const entt::entity crate = w.box("Crate", glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(1.0f));
        w.registry.emplace<RigidBodyComponent>(crate).mass = 2.0f;
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(100.0f, 0.0f, 0.0f));
        w.projectile(shot).pushMass = pushMass;
        for (int i = 0; i < 3; ++i) w.tick();
        const RigidBodyComponent& body = w.registry.get<RigidBodyComponent>(crate);
        CHECK_CLOSE(body.velocity.x, pushMass * 100.0f / 2.0f, 1e-4);
        CHECK(body.velocity.y == 0.0f && body.velocity.z == 0.0f);
    }
    {
        // A trigger takes nothing, though it moves as a body would.
        World w;
        const entt::entity zone = w.box("Zone", glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(1.0f));
        w.registry.get<BoxColliderComponent>(zone).isTrigger = true;
        w.registry.emplace<RigidBodyComponent>(zone);
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(100.0f, 0.0f, 0.0f));
        w.projectile(shot).hitTriggers = true;
        w.projectile(shot).pushMass = 0.1f;
        for (int i = 0; i < 3; ++i) w.tick();
        CHECK(w.registry.get<RigidBodyComponent>(zone).velocity == glm::vec3(0.0f) && !w.alive(shot));
    }
    // A kinematic body and a static one take nothing and the shot is stopped by them as by anything.
    for (const bool kinematic : {true, false}) {
        World w;
        const entt::entity wall = thinWall(w, "Wall", 2.0f);
        if (kinematic) w.registry.emplace<RigidBodyComponent>(wall).isKinematic = true;
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        w.projectile(shot).pushMass = 1.0f;
        w.tick();
        CHECK(!w.alive(shot) && w.registry.get<TransformComponent>(wall).position.x == 2.0f);
        if (kinematic) CHECK(w.registry.get<RigidBodyComponent>(wall).velocity == glm::vec3(0.0f));
    }
}

// A scene loaded beside the world, whose ids the world already holds, is renumbered: the owner follows, as every other reference of the file does.
static void testTheOwnerFollowsARenumberedLoad() {
    std::string text;
    {
        World file;
        const entt::entity shooter = file.box("Shooter", glm::vec3(0.0f), glm::vec3(1.0f));
        const entt::entity shot = file.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        file.projectile(shot).owner.id = EntityIds::Of(file.registry, shooter);
        text = SceneSerializer::SerializeSnapshot(file.registry);
    }
    World w;
    const entt::entity held = w.box("Held", glm::vec3(0.0f, 50.0f, 0.0f), glm::vec3(1.0f));   // holds the number the file gives its shooter
    const auto loaded = SceneSerializer::DeserializeAdditiveFromString(w.registry, text, 1, "owner.scene");
    CHECK_MSG(loaded.ok, loaded.message);
    entt::entity shooter{entt::null};
    entt::entity shot{entt::null};
    for (auto [entity, tag] : w.registry.view<const TagComponent>().each()) {
        if (tag.tag == "Shooter") shooter = entity;
        if (tag.tag == "Shot") shot = entity;
    }
    CHECK(shooter != entt::null && shot != entt::null);
    if (shooter == entt::null || shot == entt::null) return;
    CHECK_MSG(EntityIds::Of(w.registry, shooter) != EntityIds::Of(w.registry, held), "the case means nothing unless the shooter was renumbered");
    CHECK_MSG(w.registry.get<ProjectileComponent>(shot).owner.Resolve(w.registry) == shooter, "the owner is the shooter that came with it, not what holds its old number");
    bool visited = false;
    SceneSwitch::ForEachReference(w.registry, shot, [&visited, &w, shot](EntityRef& reference) { visited = visited || &reference == &w.registry.get<ProjectileComponent>(shot).owner; });
    CHECK(visited);
}

// The smoke scene the replay is run over (tests/smoke/projectiles.scene) does what its name says: it is held here so that it cannot come to exercise nothing. Stepped as the tick does it:
// the solver, the mover, the queued destroys.
static void testTheSmokeSceneIsBusy() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto loaded = SceneSerializer::Deserialize(registry, "tests/smoke/projectiles.scene");
    CHECK_MSG(loaded.ok, loaded.message);
    if (!loaded.ok) return;
    const auto named = [&registry](const char* name) {
        for (auto [entity, tag] : registry.view<const TagComponent>().each()) {
            if (tag.tag == name) return entity;
        }
        return entt::entity{entt::null};
    };
    const entt::entity ricochet = named("Ricochet"), piercer = named("Piercer"), pusher = named("Pusher"), fuse = named("Fuse"), crate = named("Crate");
    CHECK(registry.valid(ricochet) && registry.valid(piercer) && registry.valid(pusher) && registry.valid(fuse) && registry.valid(crate));
    if (!registry.valid(piercer) || !registry.valid(fuse) || !registry.valid(crate) || !registry.valid(ricochet)) return;
    const float crateX = registry.get<TransformComponent>(crate).position.x;
    std::size_t bounces = 0;
    std::size_t pierces = 0;
    int fuseGoneAt = 0;
    for (int tick = 1; tick <= 240; ++tick) {
        PhysicsSystem::Update(registry, kDt);
        ProjectileSystem::Update(registry, kDt);
        for (const ProjectileHit& hit : ProjectileSystem::Hits(registry)) {
            bounces += hit.outcome == ProjectileOutcome::Bounced ? 1u : 0u;
            pierces += hit.outcome == ProjectileOutcome::Pierced ? 1u : 0u;
        }
        ScriptEngine::ApplyPendingCommands(registry);
        if (fuseGoneAt == 0 && !registry.valid(fuse)) fuseGoneAt = tick;
    }
    CHECK_MSG(bounces > 50, "ricochets: " + std::to_string(bounces));
    CHECK_MSG(pierces == 2, "the piercer goes through both plates: " + std::to_string(pierces));
    CHECK(!registry.valid(piercer) && !registry.valid(pusher) && fuseGoneAt == 100);
    CHECK_MSG(registry.get<TransformComponent>(crate).position.x > crateX + 0.05f, "the pusher moved the crate");
    CHECK_MSG(registry.valid(ricochet), "and the ricochet still has bounces to spend");
}

// The inspector's section, drawn by the real panel with a pointer fed to ImGui by hand (no window, no device; the sweep test_feedback makes). A widget is found by
// its ImGui id: the window's, then the entity, then the label.
struct InspectorFrames {
    InspectorFrames(entt::registry& world, entt::entity picked) : registry(world), entity(picked) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~InspectorFrames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    // Points at the widget with this label, sweeping down the panel; false when no row is it.
    bool pointAt(const char* label) {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        const ImGuiID id = ImHashStr(label, 0, ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0));
        for (float y = 5.0f; y < 3800.0f; y += 3.0f) {
            ImGui::GetIO().AddMousePosEvent(30.0f, y);
            frame();
            if (hovered == id) return true;
        }
        return false;
    }
    void click() {
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    }
    entt::registry& registry;
    entt::entity entity;
    InspectorPanel panel;
    ImGuiID hovered{0};
};

static void testTheInspectorShowsAProjectile() {
    for (const bool has : {true, false}) {
        World w;
        const entt::entity entity = makeNamed(w.registry, "Bullet", glm::vec3(0.0f));
        if (has) w.registry.emplace<ProjectileComponent>(entity);
        InspectorFrames inspector(w.registry, entity);
        for (int i = 0; i < 3; ++i) inspector.frame();
        const bool found = inspector.pointAt("Hit Triggers##projectile");
        CHECK_MSG(found == has, has ? "the section draws" : "no section without the component");
        if (!found || !has) continue;
        inspector.click();
        CHECK_MSG(w.registry.get<ProjectileComponent>(entity).hitTriggers, "the box is the component's");
    }
}

// ---- a script fires and reads the hits (14.19) --------------------------------------------------------------------------------------

namespace fs = std::filesystem;

fs::path scratch(const char* name) {
    const fs::path folder = fs::temp_directory_path() / (std::string("ss_abi_projectiles_") + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

// A prefab of one bare entity: a name and a transform, and with `tuned` a ProjectileComponent that flies straight.
std::string bulletPrefab(const fs::path& folder, const char* name, bool tuned, unsigned int pierce = 0) {
    entt::registry maker;
    const entt::entity bullet = maker.create();
    maker.emplace<TagComponent>(bullet, TagComponent{"Bullet"});
    maker.emplace<TransformComponent>(bullet);
    if (tuned) {
        auto& p = maker.emplace<ProjectileComponent>(bullet);
        p.gravityScale = 0.0f;
        p.radius = 0.02f;
        p.pierceCount = pierce;
    }
    const std::string path = (folder / name).generic_string();
    CHECK(PrefabSerializer::SavePrefab(maker, bullet, path).ok);
    return path;
}

static void testAScriptFiresAProjectileAndReadsItsHit() {
    const fs::path folder = scratch("fire");
    const std::string path = bulletPrefab(folder, "bullet.prefab", true);
    const float origin[3] = {0.0f, 0.0f, 0.0f};
    const float velocity[3] = {400.0f, 0.0f, 0.0f};

    for (const bool owned : {true, false}) {
        World w;
        const entt::entity wall = w.box("Wall", glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.02f, 4.0f, 4.0f));
        w.registry.emplace<PhysicsMaterialComponent>(wall).surface = 4;
        const entt::entity gun = makeNamed(w.registry, "Gun", glm::vec3(0.0f));
        w.registry.emplace<SphereColliderComponent>(gun).radius = 0.5f;
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
        const SupersonicScriptProjectiles& projectiles = blocks.projectiles;
        const SupersonicEntity gunToken = ScriptEngine::TokenOf(w.registry, gun);

        const SupersonicEntity bullet = projectiles.spawn(projectiles.opaque, path.c_str(), origin, velocity, owned ? gunToken : 0);
        CHECK(bullet != 0);
        CHECK_MSG(ScriptEngine::EntityOf(w.registry, bullet) == entt::null, "queued: it does not exist yet");
        ScriptEngine::ApplyPendingCommands(w.registry);
        const entt::entity shot = ScriptEngine::EntityOf(w.registry, bullet);
        CHECK(shot != entt::null);
        if (shot == entt::null) return;
        const auto& p = w.registry.get<ProjectileComponent>(shot);
        CHECK(sameBits(p.velocity, glm::vec3(400.0f, 0.0f, 0.0f)) && p.radius == 0.02f);
        CHECK(p.owner.id == (owned ? EntityIds::Of(w.registry, gun) : EntityIds::kNone));
        CHECK_MSG(w.position(shot).x == 0.0f, "it first moves in the next tick");

        ProjectileSystem::Update(w.registry, kDt);
        CHECK_EQ(projectiles.hitCount(projectiles.opaque), 1);
        SupersonicScriptProjectileHit hit{};
        hit.reserved = 123u;
        CHECK_EQ(projectiles.hitAt(projectiles.opaque, 0, &hit), 1);
        const ProjectileHit expected = w.hits().front();
        CHECK(hit.projectile == bullet);
        CHECK_MSG(hit.other == ScriptEngine::TokenOf(w.registry, owned ? wall : gun), owned ? "the wall: the owner is not hit" : "the control, no owner: the gun");
        CHECK(hit.owner == (owned ? gunToken : 0));
        CHECK(sameBits(glm::vec3(hit.point[0], hit.point[1], hit.point[2]), expected.point));
        CHECK(sameBits(glm::vec3(hit.normal[0], hit.normal[1], hit.normal[2]), expected.normal));
        CHECK(bits(hit.fraction) == bits(expected.fraction) && bits(hit.approachSpeed) == bits(expected.approachSpeed) && hit.part == expected.part);
        CHECK(hit.outcome == SUPERSONIC_PROJECTILE_STOPPED && hit.hitbox == SUPERSONIC_NO_HITBOX && hit.group == 0u && hit.damage == 1.0f && hit.reserved == 0u);
        CHECK(hit.surface == (owned ? 4u : 0u));
        CHECK(hit.flags == (owned ? 0u : SUPERSONIC_PROJECTILE_STARTS_OVERLAPPING));

        SupersonicScriptProjectileHit kept{};
        kept.damage = 7.0f;
        CHECK_EQ(projectiles.hitAt(projectiles.opaque, -1, &kept), 0);
        CHECK_EQ(projectiles.hitAt(projectiles.opaque, 1, &kept), 0);
        CHECK(kept.damage == 7.0f);
        CHECK_EQ(projectiles.hitAt(projectiles.opaque, 0, nullptr), 0);

        // The shooter dies and the credit is still its token.
        if (owned) {
            w.registry.destroy(gun);
            CHECK_EQ(projectiles.hitAt(projectiles.opaque, 0, &hit), 1);
            CHECK(hit.owner == gunToken);
            CHECK_EQ(blocks.world.entityValid(blocks.world.opaque, hit.owner), 0);
        }
    }

    // A prefab with no ProjectileComponent is given one; one that pierces reports it, then stops.
    World w;
    w.box("First", glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.02f, 4.0f, 4.0f));
    w.box("Second", glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(0.02f, 4.0f, 4.0f));
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
    const SupersonicScriptProjectiles& projectiles = blocks.projectiles;
    const std::string bare = bulletPrefab(folder, "bare.prefab", false);
    const std::string piercing = bulletPrefab(folder, "piercing.prefab", true, 1);
    const SupersonicEntity plain = projectiles.spawn(projectiles.opaque, bare.c_str(), origin, velocity, 0);
    ScriptEngine::ApplyPendingCommands(w.registry);
    const entt::entity made = ScriptEngine::EntityOf(w.registry, plain);
    CHECK(made != entt::null && w.registry.all_of<ProjectileComponent>(made));
    if (made != entt::null) w.registry.destroy(made);
    const SupersonicEntity through = projectiles.spawn(projectiles.opaque, piercing.c_str(), origin, velocity, 0);
    CHECK(through != 0);
    ScriptEngine::ApplyPendingCommands(w.registry);
    ProjectileSystem::Update(w.registry, kDt);
    CHECK_EQ(projectiles.hitCount(projectiles.opaque), 2);
    SupersonicScriptProjectileHit first{};
    SupersonicScriptProjectileHit second{};
    CHECK_EQ(projectiles.hitAt(projectiles.opaque, 0, &first), 1);
    CHECK_EQ(projectiles.hitAt(projectiles.opaque, 1, &second), 1);
    CHECK(first.outcome == SUPERSONIC_PROJECTILE_PIERCED && second.outcome == SUPERSONIC_PROJECTILE_STOPPED);

    // Refused, queuing nothing.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float bad[3] = {0.0f, nan, 0.0f};
    CHECK_EQ(projectiles.spawn(projectiles.opaque, nullptr, origin, velocity, 0), 0u);
    CHECK_EQ(projectiles.spawn(projectiles.opaque, "", origin, velocity, 0), 0u);
    CHECK_EQ(projectiles.spawn(projectiles.opaque, path.c_str(), nullptr, velocity, 0), 0u);
    CHECK_EQ(projectiles.spawn(projectiles.opaque, path.c_str(), origin, nullptr, 0), 0u);
    CHECK_EQ(projectiles.spawn(projectiles.opaque, path.c_str(), bad, velocity, 0), 0u);
    CHECK_EQ(projectiles.spawn(projectiles.opaque, path.c_str(), origin, bad, 0), 0u);
    const auto* queue = w.registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK(queue == nullptr || queue->spawns.empty());

    // The spawns' cap is one: 256 a tick.
    int fired = 0;
    for (int i = 0; i < 300; ++i) fired += projectiles.spawn(projectiles.opaque, path.c_str(), origin, velocity, 0) != 0 ? 1 : 0;
    CHECK_EQ(fired, 256);
    PrefabSerializer::ClearCache();
}

// The outcome and the flags a script reads: a shot that bounces says bounced, one that meets a trigger volume says trigger.
static void testAScriptReadsABounceAndATrigger() {
    {
        World w;
        w.box("Floor", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(100.0f, 1.0f, 4.0f));
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f, 0.05f, 0.0f), glm::vec3(10.0f, -10.0f, 0.0f));
        w.projectile(shot).bounceCount = 1;
        ProjectileSystem::Update(w.registry, kDt);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
        SupersonicScriptProjectileHit hit{};
        CHECK_EQ(blocks.projectiles.hitAt(blocks.projectiles.opaque, 0, &hit), 1);
        CHECK(hit.outcome == SUPERSONIC_PROJECTILE_BOUNCED && hit.flags == 0u);
    }
    {
        World w;
        const entt::entity volume = w.box("Volume", glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.02f, 4.0f, 4.0f));
        w.registry.get<BoxColliderComponent>(volume).isTrigger = true;
        const entt::entity shot = w.shot("Shot", glm::vec3(0.0f), glm::vec3(400.0f, 0.0f, 0.0f));
        w.projectile(shot).hitTriggers = true;
        ProjectileSystem::Update(w.registry, kDt);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
        SupersonicScriptProjectileHit hit{};
        CHECK_EQ(blocks.projectiles.hitAt(blocks.projectiles.opaque, 0, &hit), 1);
        CHECK(hit.other == ScriptEngine::TokenOf(w.registry, volume) && hit.flags == SUPERSONIC_PROJECTILE_TRIGGER && hit.outcome == SUPERSONIC_PROJECTILE_STOPPED);
    }
}

// An owner spawned a moment before, in the same tick, is kept: the gun is not made yet when its bullet is queued.
static void testTheOwnerMayBeSpawnedInTheSameTick() {
    const fs::path folder = scratch("owner");
    entt::registry maker;
    const entt::entity body = maker.create();
    maker.emplace<TagComponent>(body, TagComponent{"Turret"});
    maker.emplace<TransformComponent>(body);
    maker.emplace<SphereColliderComponent>(body).radius = 0.5f;
    const std::string turretPath = (folder / "turret.prefab").generic_string();
    CHECK(PrefabSerializer::SavePrefab(maker, body, turretPath).ok);
    const std::string bulletPath = bulletPrefab(folder, "bullet.prefab", true);

    World w;
    w.box("Wall", glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.02f, 4.0f, 4.0f));
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
    const float origin[3] = {0.0f, 0.0f, 0.0f};
    const float velocity[3] = {400.0f, 0.0f, 0.0f};
    const SupersonicEntity turret = blocks.world.spawnPrefabEx(blocks.world.opaque, turretPath.c_str(), origin);
    const SupersonicEntity bullet = blocks.projectiles.spawn(blocks.projectiles.opaque, bulletPath.c_str(), origin, velocity, turret);
    CHECK(turret != 0 && bullet != 0);
    ScriptEngine::ApplyPendingCommands(w.registry);
    ProjectileSystem::Update(w.registry, kDt);
    CHECK_EQ(blocks.projectiles.hitCount(blocks.projectiles.opaque), 1);
    SupersonicScriptProjectileHit hit{};
    CHECK_EQ(blocks.projectiles.hitAt(blocks.projectiles.opaque, 0, &hit), 1);
    CHECK_MSG(hit.owner == turret && hit.other != turret, "the turret is the owner and is not hit");
    PrefabSerializer::ClearCache();
}

// What the gunner script reads in place of a game: the bullet it fires.
std::string g_bulletPath;

// Fires at +X every tenth tick and adds what its own hits are worth into the global "damage".
void gunnerScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptData* data = ctx->data;
    const float tick = data->getState(data->opaque, ctx->entityId, "tick", 0.0f);
    data->setState(data->opaque, ctx->entityId, "tick", tick + 1.0f);
    if (static_cast<int>(tick) % 10 == 0) {
        const float velocity[3] = {60.0f, 0.0f, 0.0f};
        ctx->projectiles->spawn(ctx->projectiles->opaque, g_bulletPath.c_str(), ctx->position, velocity, ctx->entityId);
    }
    const SupersonicScriptGlobals* globals = ctx->globals;
    const int hits = ctx->projectiles->hitCount(ctx->projectiles->opaque);
    for (int i = 0; i < hits; ++i) {
        SupersonicScriptProjectileHit hit{};
        if (ctx->projectiles->hitAt(ctx->projectiles->opaque, i, &hit) == 0 || hit.owner != ctx->entityId) continue;
        const float total = globals->getGlobal(globals->opaque, "damage", 0.0f);
        globals->setGlobal(globals->opaque, "damage", total + 10.0f * hit.damage);
    }
}

static void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

static std::string gunnerScene(const fs::path& folder, const char* name, float wallAt) {
    entt::registry scene;
    EntityIds::Attach(scene);
    const entt::entity gun = makeNamed(scene, "Gun", glm::vec3(0.0f));
    scene.emplace<SphereColliderComponent>(gun).radius = 0.5f;
    scene.emplace<ScriptComponent>(gun).scriptName = "AbiGunner";
    const entt::entity wall = makeNamed(scene, "Wall", glm::vec3(wallAt, 0.0f, 0.0f));
    scene.emplace<BoxColliderComponent>(wall).size = glm::vec3(0.2f, 4.0f, 4.0f);
    const fs::path path = folder / name;
    std::ofstream(path, std::ios::binary) << SceneSerializer::SerializeToString(scene);
    return path.generic_string();
}

static void testADamageSumByScriptReplays() {
    const fs::path folder = scratch("replay");
    g_bulletPath = bulletPrefab(folder, "bullet.prefab", true);
    ScriptRegistry::Get().Register("AbiGunner", &gunnerScript, ScriptRegistry::Origin::BuiltIn);
    const std::string scene = gunnerScene(folder, "range.scene", 6.0f);

    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene;
    options.maxFrames = 100000;
    options.fixedDelta = 1.0f / 60.0f;

    // Sixty ticks: a shot every ten (six of them), each a metre a tick to a wall 5.9 m off, so all six land. The gun's own collider is its owner's and is not hit.
    restProcess();
    {
        SimulationHost host(options);
        host.RunFrames(60);
        const GlobalState* globals = host.Registry().ctx().find<GlobalState>();
        CHECK_MSG(globals != nullptr, "the script summed something");
        if (globals != nullptr) CHECK_EQ(globals->GetFloat("damage", 0.0f), 60.0f);
    }
    restProcess();

    // Recorded and replayed, and the same recording does not replay against a wall elsewhere.
    LaunchOptions record = options;
    record.maxFrames = 60;
    record.recordPath = (folder / "range.replay").string();
    std::ostringstream printed;
    std::ostringstream errors;
    CHECK_MSG(RunHeadless(record, nullptr, {}, {&printed, &errors}) == 0, printed.str() + errors.str());
    restProcess();
    LaunchOptions replay = record;
    replay.recordPath.clear();
    replay.replayPath = (folder / "range.replay").string();
    std::ostringstream again;
    std::ostringstream againErrors;
    const int replayed = RunHeadless(replay, nullptr, {}, {&again, &againErrors});
    CHECK_MSG(replayed == 0 && again.str().find("result=ok") != std::string::npos, again.str() + againErrors.str());
    restProcess();
    replay.scenePath = gunnerScene(folder, "moved.scene", 7.0f);
    std::ostringstream wrong;
    std::ostringstream wrongErrors;
    CHECK_MSG(RunHeadless(replay, nullptr, {}, {&wrong, &wrongErrors}) != 0, "the control: " + wrong.str() + wrongErrors.str());
    restProcess();
    PrefabSerializer::ClearCache();
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("projectiles");
    testAScriptFiresAProjectileAndReadsItsHit();
    testAScriptReadsABounceAndATrigger();
    testTheOwnerMayBeSpawnedInTheSameTick();
    testADamageSumByScriptReplays();
    testTheAuthoredFieldsRoundTripAndTheRunningStateDoesNot();
    testAuthoredCountsSaturate();
    testTheRunningStateIsHashedAndAuthoredTuningIsNot();
    testABulletStopsAtAWallARigidBodyGoesThrough();
    testASpawnInsideOneStepOfAWallAndInsideAWall();
    testLifetimeGravityAndDrag();
    testWhatIsNotMoved();
    testNothingAtAllWithoutAProjectile();
    testPierceThroughSoManyAndNoTargetTwice();
    testRicochets();
    testAWallThatMovedIntoARicochetStopsIt();
    testTiesAndOrderGoByStableId();
    testTheOwnerIsNotHit();
    testAProjectileDoesNotHitWhatHangsUnderIt();
    testTriggersAndTheLayerMask();
    testATriggerIsNoSurfaceToBounceOffAndOneTheShotStartsInsideDoesNotStopIt();
    testTileMaps();
    testHitsPushWhatIsDynamic();
    testTheInspectorShowsAProjectile();
    testTheOwnerFollowsARenumberedLoad();
    testTheSmokeSceneIsBusy();
}

} // namespace

TEST_MAIN("test_projectiles", 160)
