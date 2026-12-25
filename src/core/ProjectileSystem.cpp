#include "core/ProjectileSystem.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ScriptEngine.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Supersonic {

namespace {

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool firstHit(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter, const ShapeCastOptions& options, ShapeCastHit& out) {
    out = PhysicsSystem::ShapeCast(registry, shape, motion, filter, options);
    return out.hit;
}

void queueDestroy(entt::registry& registry, entt::entity entity) {
    ScriptEngine::PendingCommands* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
    if (queue == nullptr) queue = &registry.ctx().emplace<ScriptEngine::PendingCommands>();
    queue->destroys.push_back(entity);
}

void moveOne(entt::registry& registry, entt::entity self, const glm::vec3& gravity, float dt, std::vector<ProjectileHit>& hits) {
    ProjectileComponent& p = registry.get<ProjectileComponent>(self);
    TransformComponent& transform = registry.get<TransformComponent>(self);

    // The solver's order (semi-implicit Euler): gravity, damping, then the move.
    const float scale = std::isfinite(p.gravityScale) ? p.gravityScale : 1.0f;
    p.velocity += gravity * dt * scale;
    if (p.drag > 0.0f) p.velocity *= DetMath::pow(std::max(0.0f, 1.0f - p.drag), dt);

    // A projectile with no number to go by goes nowhere and is taken out of the world.
    if (!finite3(p.velocity) || !finite3(transform.position)) {
        p.stopped = true;
        queueDestroy(registry, self);
        return;
    }

    const float radius = std::isfinite(p.radius) ? std::max(p.radius, kProjectileMinRadius) : kProjectileMinRadius;

    QueryFilter filter;
    filter.layerMask = p.layerMask;
    filter.ignore = self;
    filter.includeTriggers = p.hitTriggers;

    ShapeCastOptions options;
    options.initialOverlapDepth = kProjectileOverlapDepth;

    glm::vec3 position = transform.position;
    const glm::vec3 motion = p.velocity * dt;
    PhysicsShape shape;
    shape.kind = PhysicsShape::Kind::Sphere;
    shape.centre = position;
    shape.radius = radius;
    ShapeCastHit hit;
    if (!firstHit(registry, shape, motion, filter, options, hit)) {
        position += motion;
    } else {
        const float f = std::clamp(hit.fraction, 0.0f, 1.0f);
        const glm::vec3 at = position + motion * f;
        ProjectileHit record;
        record.projectile = self;
        record.other = hit.entity;
        record.point = hit.point;
        record.normal = hit.normal;
        record.fraction = f;
        record.approachSpeed = std::max(0.0f, -glm::dot(p.velocity, hit.normal));
        record.part = hit.part;
        record.isTrigger = hit.isTrigger;
        record.startsOverlapping = hit.startsOverlapping;
        record.outcome = ProjectileOutcome::Stopped;
        const float travelled = glm::length(motion) * f;
        position = travelled > 0.0f ? at - glm::normalize(motion) * std::min(kProjectileSkin, travelled) : at;
        p.stopped = true;
        hits.push_back(record);
    }

    transform.position = position;
    ++p.ticksAlive;
    if (p.stopped || (p.lifetimeTicks > 0 && p.ticksAlive >= p.lifetimeTicks)) {
        p.stopped = true;
        queueDestroy(registry, self);
    }
}

bool movable(const entt::registry& registry, entt::entity entity) {
    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity); hierarchy != nullptr && hierarchy->parent != entt::null) return false;
    if (const auto* body = registry.try_get<RigidBodyComponent>(entity); body != nullptr && !body->isKinematic) return false;
    return true;
}

const std::vector<ProjectileHit> kNoHits;

uint64_t generationOf(const entt::registry& registry) {
    const auto* generation = registry.ctx().find<const SceneGeneration>();
    return generation != nullptr ? generation->value : 0;
}

} // namespace

void ProjectileSystem::Update(entt::registry& registry, float dt) {
    // Nothing at all for a registry with no projectile: no context entry, no component pool, no work. A list an earlier tick left is emptied.
    const auto* pool = std::as_const(registry).storage<ProjectileComponent>();
    if (pool == nullptr || pool->empty()) {
        ClearHits(registry);
        return;
    }

    ProjectileHits* list = registry.ctx().find<ProjectileHits>();
    if (list == nullptr) list = &registry.ctx().emplace<ProjectileHits>();
    list->hits.clear();
    list->generation = generationOf(registry);
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;

    const bool anyInactive = Activation::Any(registry);
    std::vector<entt::entity> order;
    for (auto [entity, projectile, transform] : registry.view<const ProjectileComponent, const TransformComponent>().each()) {
        if (projectile.stopped || (anyInactive && !Activation::IsActive(registry, entity)) || !movable(registry, entity)) continue;
        order.push_back(entity);
    }
    std::sort(order.begin(), order.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });

    const PhysicsSettings* settings = registry.ctx().find<const PhysicsSettings>();
    const glm::vec3 gravity = settings != nullptr ? settings->gravity : PhysicsSettings{}.gravity;

    for (const entt::entity entity : order) moveOne(registry, entity, gravity, dt, list->hits);
}

const std::vector<ProjectileHit>& ProjectileSystem::Hits(const entt::registry& registry) {
    const auto* list = registry.ctx().find<const ProjectileHits>();
    if (list == nullptr || list->generation != generationOf(registry)) return kNoHits;
    return list->hits;
}

void ProjectileSystem::ClearHits(entt::registry& registry) {
    if (auto* list = registry.ctx().find<ProjectileHits>()) list->hits.clear();
}

} // namespace Supersonic
