#include "core/WeaponEffects.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "core/AnimationFeedback.hpp"
#include "core/Beam.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EffectsWorld.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PresentationRandom.hpp"
#include "core/RagdollSystem.hpp"
#include "core/SimulationClock.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RandomService.hpp"
#include "core/SurfaceTable.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic::WeaponEffects {

namespace {

// The casings' draws in the presentation stream, and how far below the port a floor is looked for.
constexpr std::uint64_t kEjectStream = 0x48503963u;   // "HP9c"
constexpr float kEjectReach = 50.0f;

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

glm::vec3 worldPosition(const entt::registry& registry, entt::entity entity) {
    if (registry.all_of<HierarchyComponent>(entity)) return glm::vec3(TransformSystem::CurrentWorldMatrix(registry, entity)[3]);
    return registry.get<TransformComponent>(entity).position;
}

void pushCue(entt::registry& simulation, const std::string& cue, const glm::vec3& position, std::uint64_t counter, std::uint64_t key) {
    PresentationCueQueue& queue = PresentationCueQueue::For(simulation);
    if (queue.requests.size() >= kMaxPresentationCues) {
        ++queue.dropped;
        return;
    }
    PresentationCueRequest request;
    request.cue = cue;
    request.position = position;
    request.counter = counter;
    request.key = key;
    queue.requests.push_back(std::move(request));
}

} // namespace

glm::vec3 RotationFromUp(const glm::vec3& up) {
    const float length = glm::length(up);
    if (!(length > 1e-8f) || !std::isfinite(length)) return glm::vec3(0.0f);
    const glm::vec3 n = up / length;
    // R = Rx * Rz (TransformComponent::getModelMatrix with no Y turn): its +Y column is (-sin z, cos x cos z, sin x cos z).
    const float z = std::atan2(-n.x, std::sqrt(n.y * n.y + n.z * n.z));
    const float x = std::atan2(n.z, n.y);
    return glm::vec3(x, 0.0f, z);
}

entt::entity Muzzle(entt::registry& simulation, const std::string& prefab, const glm::vec3& position, const glm::vec3& direction) {
    if (prefab.empty() || !finite3(position)) return entt::null;
    const glm::vec3 rotation = RotationFromUp(direction);
    return EffectsWorld::For(simulation).Play(prefab, position, &rotation);
}

entt::entity Eject(entt::registry& simulation, const EjectSite& site) {
    if (site.prefab.empty() || !finite3(site.position)) return entt::null;
    // The shot's frame: forward along it, right and up across it (firing straight up or down, right is +X).
    const float length = glm::length(site.direction);
    const glm::vec3 forward = length > 1e-6f && std::isfinite(length) ? site.direction / length : glm::vec3(0.0f, 0.0f, -1.0f);
    glm::vec3 right = glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f));
    right = glm::length(right) > 1e-4f ? glm::normalize(right) : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 up = glm::cross(right, forward);
    const glm::vec3 port = site.position + right * site.offset.x + up * site.offset.y + forward * site.offset.z;
    if (!finite3(port)) return entt::null;

    const std::uint64_t key = PresentationRandom::Key(kEjectStream, site.counter, site.key, 0);
    const float across = PresentationRandom::Lerp(0.8f, 1.2f, PresentationRandom::Draw(key, 0));
    const float upward = PresentationRandom::Lerp(0.8f, 1.2f, PresentationRandom::Draw(key, 1));
    const float along = PresentationRandom::Lerp(0.8f, 1.2f, PresentationRandom::Draw(key, 2));
    const float spinX = PresentationRandom::Lerp(-20.0f, 20.0f, PresentationRandom::Draw(key, 3));
    const float spinY = PresentationRandom::Lerp(-20.0f, 20.0f, PresentationRandom::Draw(key, 4));
    const float spinZ = PresentationRandom::Lerp(-20.0f, 20.0f, PresentationRandom::Draw(key, 5));
    CasingMotion motion;
    motion.velocity = right * (site.velocity.x * across) + up * (site.velocity.y * upward) + forward * (site.velocity.z * along);
    if (!finite3(motion.velocity)) return entt::null;
    motion.spin = glm::vec3(spinX, spinY, spinZ);

    // The floor it will land on, looked for once, straight down from the port: a query, which changes nothing of the simulation.
    QueryFilter filter;
    filter.ignore = site.shooter;
    filter.hitFromInside = false;   // a port inside the shooter's own collider does not stand on it
    const PhysicsSystem::RayHit below = PhysicsSystem::Raycast(simulation, port, glm::vec3(0.0f, -1.0f, 0.0f), kEjectReach, filter);
    if (below.hit) motion.floor = below.point.y;
    // The world ground plane is no query's target (PhysicsSystem::Raycast), and a casing lands on it too.
    if (const PhysicsSettings* settings = simulation.ctx().find<PhysicsSettings>(); settings != nullptr && settings->hasGroundPlane && settings->groundPlaneY <= port.y) {
        motion.floor = std::max(motion.floor, settings->groundPlaneY);
    }

    // It leaves lying along the barrel: its local x turned to the shot.
    const glm::vec3 rotation(0.0f, std::atan2(-forward.z, forward.x), 0.0f);
    EffectsWorld& effects = EffectsWorld::For(simulation);
    const entt::entity casing = effects.Casing(site.prefab, port, rotation, motion);
    if (casing != entt::null && site.shooter != entt::null) effects.SetOwner(simulation, casing, site.shooter);   // the fog of war hides it with the shooter
    return casing;
}

entt::entity Impact(entt::registry& simulation, const ImpactSite& site) {
    if (!finite3(site.point)) return entt::null;
    // Copied: the table is read through a reference that a later load may move.
    const SurfaceEntry entry = site.table.empty() ? SurfaceLibrary::Lookup(simulation, site.surface) : EffectsWorld::For(simulation).Table(site.table).Table().Get(site.surface);
    DecalSite hole;
    hole.point = site.point;
    hole.normal = site.normal;
    hole.on = site.on;
    hole.counter = site.counter;
    hole.key = site.key;
    Decals::SpawnForSurface(simulation, entry, hole);   // nothing for an entry with no decal
    if (!entry.impactCue.empty()) pushCue(simulation, entry.impactCue, site.point, site.counter, site.key);
    if (entry.impactEffect.empty()) return entt::null;
    const glm::vec3 rotation = RotationFromUp(site.normal);
    EffectsWorld& effects = EffectsWorld::For(simulation);
    const entt::entity effect = effects.Play(entry.impactEffect, site.point, &rotation);
    if (effect != entt::null && simulation.valid(site.on)) {
        // A hit on a unit the fog of war hides is hidden with it. A limb of a ragdoll is its unit's, which outlives the limb's body (a partial ragdoll is let go, a corpse frozen).
        const auto* bone = std::as_const(simulation).try_get<RagdollBoneComponent>(site.on);
        effects.SetOwner(simulation, effect, bone != nullptr ? bone->owner : site.on);
    }
    return effect;
}

void BeforeProjectiles(entt::registry& simulation, float dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    // Const views: asking never creates a pool in a registry that has no such component.
    const entt::registry& view = simulation;
    // Where the leg of a tracer's flight begins, for its trail: where it is fired from, or, for one already flying when first seen (a beam added late, a load), where it is now.
    for (auto [entity, beam, projectile] : view.view<const BeamComponent, const ProjectileComponent>().each()) {
        if (!(beam.trail > 0.0f) || (beam.legStartKnown && projectile.ticksAlive != 0) || !view.all_of<TransformComponent>(entity) || !ProjectileSystem::WouldMove(view, entity)) continue;
        BeamComponent& noted = simulation.get<BeamComponent>(entity);
        noted.legStart = worldPosition(view, entity);
        noted.legStartKnown = true;
    }
    struct Flash {
        std::string prefab;
        glm::vec3 position;
        glm::vec3 direction;
        entt::entity owner;   // the shooter, whose flash it is (the fog of war hides it with the shooter, core/FogExtras.hpp)
    };
    std::vector<Flash> flashes;
    std::vector<EjectSite> casings;
    const auto* clock = view.ctx().find<SimulationClock>();
    for (auto [entity, feedback, projectile] : view.view<const WeaponFeedbackComponent, const ProjectileComponent>().each()) {
        if ((feedback.muzzlePrefab.empty() && feedback.casingPrefab.empty()) || projectile.ticksAlive != 0 || !view.all_of<TransformComponent>(entity) || !ProjectileSystem::WouldMove(view, entity)) continue;
        const glm::vec3 position = worldPosition(view, entity);
        if (!feedback.muzzlePrefab.empty()) flashes.push_back({feedback.muzzlePrefab, position, projectile.velocity, projectile.owner.Resolve(view)});
        if (feedback.casingPrefab.empty()) continue;
        EjectSite site;
        site.prefab = feedback.casingPrefab;
        site.position = position;
        site.direction = projectile.velocity;
        site.offset = feedback.casingOffset;
        site.velocity = feedback.casingVelocity;
        site.counter = clock != nullptr ? clock->tick : 0;
        site.key = RandomService::EntitySalt(simulation, entity);
        site.shooter = projectile.owner.Resolve(view);
        casings.push_back(std::move(site));
    }
    for (const Flash& flash : flashes) {
        const entt::entity effect = Muzzle(simulation, flash.prefab, flash.position, flash.direction);
        if (effect != entt::null && flash.owner != entt::null) EffectsWorld::For(simulation).SetOwner(simulation, effect, flash.owner);
    }
    for (const EjectSite& site : casings) Eject(simulation, site);
}

void AfterProjectiles(entt::registry& simulation, std::uint64_t tick) {
    const std::vector<ProjectileHit>& hits = ProjectileSystem::Hits(simulation);
    for (std::size_t i = 0; i < hits.size(); ++i) {
        const ProjectileHit& hit = hits[i];
        if (hit.isTrigger || !simulation.valid(hit.projectile)) continue;
        // A bounce starts a new leg, where the sphere's centre turned: the tracer's trail does not reach back past it (the hits are in the order they happened, so the last wins).
        if (hit.outcome == ProjectileOutcome::Bounced && std::as_const(simulation).all_of<ProjectileComponent, BeamComponent>(hit.projectile)) {
            BeamComponent& beam = simulation.get<BeamComponent>(hit.projectile);
            const float radius = std::max(simulation.get<ProjectileComponent>(hit.projectile).radius, kProjectileMinRadius);
            beam.legStart = hit.point + hit.normal * (radius + kProjectileSkin);
            beam.legStartKnown = true;
        }
        const auto* feedback = std::as_const(simulation).try_get<WeaponFeedbackComponent>(hit.projectile);
        if (feedback == nullptr || !feedback->impacts) continue;
        ImpactSite site;
        site.point = hit.point;
        site.normal = hit.normal;
        site.surface = hit.surface;
        site.on = hit.other;
        site.counter = tick;
        site.key = RandomService::EntitySalt(simulation, hit.projectile);
        site.table = feedback->surfaceTable;
        Impact(simulation, site);
    }
}

} // namespace Supersonic::WeaponEffects
