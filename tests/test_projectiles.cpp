// FAST PROJECTILES (HP1, core/ProjectileSystem.hpp): the component's codec, its place in the state hash, and the mover: a swept sphere once a tick, stop, pierce and ricochet, the hit list, the pushes,
// and nothing at all without a ProjectileComponent. The tick wiring is test_simdriver's and the checkpoint is test_checkpoint's.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/StateHash.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>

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

void runTests() {
    testTheAuthoredFieldsRoundTripAndTheRunningStateDoesNot();
    testTheRunningStateIsHashedAndAuthoredTuningIsNot();
    testABulletStopsAtAWallARigidBodyGoesThrough();
    testASpawnInsideOneStepOfAWallAndInsideAWall();
    testLifetimeGravityAndDrag();
    testWhatIsNotMoved();
    testNothingAtAllWithoutAProjectile();
}

} // namespace

TEST_MAIN("test_projectiles", 30)
