#include "core/ScriptProjectilesBlock.hpp"

#include "core/EntityIds.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/ScriptEngine.hpp"

#include <cmath>

namespace Supersonic {

namespace ScriptProjectilesBlock {

namespace {

entt::registry* registryOf(void* opaque) { return static_cast<entt::registry*>(opaque); }

bool finite3(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

unsigned int outcomeOf(ProjectileOutcome outcome) {
    switch (outcome) {
    case ProjectileOutcome::Stopped: return SUPERSONIC_PROJECTILE_STOPPED;
    case ProjectileOutcome::Pierced: return SUPERSONIC_PROJECTILE_PIERCED;
    case ProjectileOutcome::Bounced: return SUPERSONIC_PROJECTILE_BOUNCED;
    }
    return SUPERSONIC_PROJECTILE_STOPPED;
}

SupersonicEntity spawn(void* opaque, const char* prefabPath, const float position[3], const float velocity[3], SupersonicEntity owner) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || prefabPath == nullptr || position == nullptr || velocity == nullptr) return SUPERSONIC_ENTITY_NONE;
    if (!finite3(position) || !finite3(velocity)) return SUPERSONIC_ENTITY_NONE;
    return ScriptEngine::QueueProjectile(*registry, prefabPath, glm::vec3(position[0], position[1], position[2]),
                                         glm::vec3(velocity[0], velocity[1], velocity[2]), owner);
}

int hitCount(void* opaque) {
    entt::registry* registry = registryOf(opaque);
    return registry != nullptr ? static_cast<int>(ProjectileSystem::Hits(*registry).size()) : 0;
}

int hitAt(void* opaque, int index, SupersonicScriptProjectileHit* outHit) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || outHit == nullptr || index < 0) return 0;
    const std::vector<ProjectileHit>& hits = ProjectileSystem::Hits(*registry);
    if (static_cast<size_t>(index) >= hits.size()) return 0;
    const ProjectileHit hit = hits[static_cast<size_t>(index)];

    // The shooter is the projectile's own record of it, so that the credit is there after the shooter is gone.
    EntityIds::Id owner = EntityIds::kNone;
    if (registry->valid(hit.projectile)) {
        if (const auto* projectile = registry->try_get<ProjectileComponent>(hit.projectile)) owner = projectile->owner.id;
    }

    SupersonicScriptProjectileHit record{};
    record.projectile = ScriptEngine::TokenOf(*registry, hit.projectile);
    record.other = ScriptEngine::TokenOf(*registry, hit.other);
    record.owner = ScriptEngine::TokenFromId(*registry, owner);
    record.point[0] = hit.point.x; record.point[1] = hit.point.y; record.point[2] = hit.point.z;
    record.normal[0] = hit.normal.x; record.normal[1] = hit.normal.y; record.normal[2] = hit.normal.z;
    record.fraction = hit.fraction;
    record.approachSpeed = hit.approachSpeed;
    record.part = hit.part;
    record.flags = (hit.isTrigger ? SUPERSONIC_PROJECTILE_TRIGGER : 0u) | (hit.startsOverlapping ? SUPERSONIC_PROJECTILE_STARTS_OVERLAPPING : 0u);
    record.outcome = outcomeOf(hit.outcome);
    record.surface = hit.surface;
    record.hitbox = hit.hitbox;
    record.group = hit.group;
    record.damage = hit.damage;
    record.reserved = 0u;
    *outHit = record;
    return 1;
}

// The header's "no zone" number is the engine's.
static_assert(SUPERSONIC_NO_HITBOX == kNoHitbox, "the ABI's SUPERSONIC_NO_HITBOX is the engine's kNoHitbox");

} // namespace

SupersonicScriptProjectiles Make(entt::registry& registry) {
    return SupersonicScriptProjectiles{&registry, &spawn, &hitCount, &hitAt};
}

} // namespace ScriptProjectilesBlock

} // namespace Supersonic
