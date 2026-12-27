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
#include "core/ProjectileSystem.hpp"
#include "core/RandomService.hpp"
#include "core/SurfaceTable.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic::WeaponEffects {

namespace {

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
    if (effect != entt::null && site.on != entt::null) effects.SetOwner(simulation, effect, site.on);   // a hit on a unit the fog of war hides is hidden with it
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
    for (auto [entity, feedback, projectile] : view.view<const WeaponFeedbackComponent, const ProjectileComponent>().each()) {
        if (feedback.muzzlePrefab.empty() || projectile.ticksAlive != 0 || !view.all_of<TransformComponent>(entity) || !ProjectileSystem::WouldMove(view, entity)) continue;
        flashes.push_back({feedback.muzzlePrefab, worldPosition(view, entity), projectile.velocity, projectile.owner.Resolve(view)});
    }
    for (const Flash& flash : flashes) {
        const entt::entity effect = Muzzle(simulation, flash.prefab, flash.position, flash.direction);
        if (effect != entt::null && flash.owner != entt::null) EffectsWorld::For(simulation).SetOwner(simulation, effect, flash.owner);
    }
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
