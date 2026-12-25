// FAST PROJECTILES (HP1, core/ProjectileSystem.hpp): the component's codec, its place in the state hash, and the mover: a swept sphere once a tick, stop, pierce and ricochet, the hit list, the pushes,
// and nothing at all without a ProjectileComponent. The tick wiring is test_simdriver's and the checkpoint is test_checkpoint's.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"

#include <cstdint>
#include <cstring>
#include <string>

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

void runTests() {
    testTheAuthoredFieldsRoundTripAndTheRunningStateDoesNot();
    testTheRunningStateIsHashedAndAuthoredTuningIsNot();
}

} // namespace

TEST_MAIN("test_projectiles", 30)
