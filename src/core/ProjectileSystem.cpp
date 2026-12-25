#include "core/ProjectileSystem.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/MeshContacts.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ScriptEngine.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Supersonic {

namespace {

constexpr uint32_t kNoPart = 0xFFFFFFFFu;

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// What the cast is asked to leave out besides the projectile itself: anything under it, its owner and anything under the owner, and what it has passed through. A tile map is many walls, so of
// a map only the cell passed and a cell the sphere is still inside are left out: a different wall of the same map is a new hit.
struct Refusal {
    const entt::registry* registry{nullptr};
    entt::entity self{entt::null};
    entt::entity owner{entt::null};
    const std::vector<ProjectileComponent::Passed>* passed{nullptr};
    float radius{0.0f};
};

// A triangle mesh is many surfaces in one collider, as a tile map is: the triangles that carry on the surface of a passed one are that surface (a shot through a wall of
// small triangles, flat or gently bent, meets the wall once), and everything else of the mesh is another surface and a new hit, the floor that wall stands on and the wall
// that leans against it too (HP11, MeshCollision::ContinuesSheet). How far around the hit the surface is followed is the shot's own width.
bool sameSurface(const entt::registry& registry, uint32_t passed, const ShapeCastHit& hit, float radius) {
    const auto* collider = registry.try_get<MeshColliderComponent>(hit.entity);
    if (collider == nullptr || registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent,
                                              HeightfieldColliderComponent, TilemapColliderComponent>(hit.entity)) {
        return false;
    }
    const auto* transform = registry.try_get<TransformComponent>(hit.entity);
    if (transform == nullptr) return false;
    // The cache is not state: asking it loads what is not loaded.
    auto& mutableRegistry = const_cast<entt::registry&>(registry);
    const TriangleMesh* mesh = MeshColliderCache::For(mutableRegistry).Get(mutableRegistry, hit.entity, *collider);
    if (mesh == nullptr) return false;
    // Placed as the queries place it: its own transform, under its parent's cached matrix.
    glm::mat4 world = transform->getModelMatrix();
    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(hit.entity); hierarchy != nullptr && hierarchy->parent != entt::null && registry.valid(hierarchy->parent)) {
        if (const auto* parent = registry.try_get<WorldTransformComponent>(hierarchy->parent)) world = parent->matrix * world;
    }
    MeshCollision::Placed placed;
    if (!MeshCollision::Place(*mesh, world, collider->doubleSided, placed)) return false;
    return MeshCollision::ContinuesSheet(placed, passed, hit.part, hit.point, 2.0f * radius + 0.01f);
}

bool acceptHit(void* user, const ShapeCastHit& hit) {
    const Refusal& refusal = *static_cast<const Refusal*>(user);
    if (TransformSystem::IsDescendantOf(*refusal.registry, hit.entity, refusal.self)) return false;
    if (refusal.owner != entt::null && TransformSystem::IsDescendantOf(*refusal.registry, hit.entity, refusal.owner)) return false;
    for (const ProjectileComponent::Passed& past : *refusal.passed) {
        if (past.entity == hit.entity &&
            (hit.part == kNoPart || hit.part == past.part || hit.startsOverlapping || sameSurface(*refusal.registry, past.part, hit, refusal.radius))) {
            return false;
        }
    }
    return true;
}

// The cast's first hit. Among hits at the very same fraction the entity EntityIds::Before calls first (then the lower cell), so that a tie never depends on the slots of the registry.
bool firstHit(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion, const QueryFilter& filter, const ShapeCastOptions& options, std::vector<ShapeCastHit>& scratch,
              ShapeCastHit& out) {
    scratch.clear();
    PhysicsSystem::ShapeCastAll(registry, shape, motion, filter, options, scratch);
    if (scratch.empty()) return false;
    std::size_t best = 0;
    for (std::size_t i = 1; i < scratch.size() && scratch[i].fraction == scratch[0].fraction; ++i) {
        const ShapeCastHit& a = scratch[i];
        const ShapeCastHit& b = scratch[best];
        if (a.entity == b.entity ? a.part < b.part : EntityIds::Before(registry, a.entity, b.entity)) best = i;
    }
    out = scratch[best];
    return true;
}

void queueDestroy(entt::registry& registry, entt::entity entity) {
    ScriptEngine::PendingCommands* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
    if (queue == nullptr) queue = &registry.ctx().emplace<ScriptEngine::PendingCommands>();
    queue->destroys.push_back(entity);
}

void moveOne(entt::registry& registry, entt::entity self, const glm::vec3& gravity, float dt, std::vector<ProjectileHit>& hits, std::vector<ShapeCastHit>& scratch) {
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

    Refusal refusal{&registry, self, p.owner.Resolve(registry), &p.passed, radius};
    ShapeCastOptions options;
    options.initialOverlapDepth = kProjectileOverlapDepth;
    options.accept = &acceptHit;
    options.acceptPart = &acceptHit;
    options.acceptUser = &refusal;

    glm::vec3 position = transform.position;
    float consumed = 0.0f;   // of the tick
    int bounces = 0;         // in this tick
    while (consumed < 1.0f) {
        const glm::vec3 motion = p.velocity * (dt * (1.0f - consumed));
        ShapeCastHit hit;
        PhysicsShape shape;
        shape.kind = PhysicsShape::Kind::Sphere;
        shape.centre = position;
        shape.radius = radius;
        if (!firstHit(registry, shape, motion, filter, options, scratch, hit)) {
            position += motion;
            break;
        }

        const float f = std::clamp(hit.fraction, 0.0f, 1.0f);
        const glm::vec3 at = position + motion * f;
        const float when = consumed + (1.0f - consumed) * f;
        const float into = std::max(0.0f, -glm::dot(p.velocity, hit.normal));

        ProjectileHit record;
        record.projectile = self;
        record.other = hit.entity;
        record.point = hit.point;
        record.normal = hit.normal;
        record.fraction = when;
        record.approachSpeed = into;
        record.part = hit.part;
        record.surface = hit.surface;
        record.isTrigger = hit.isTrigger;
        record.startsOverlapping = hit.startsOverlapping;

        // A trigger is no surface. One the shot started inside (a zone round a muzzle or a target) is told of and gone through, spending nothing; nothing reflects off one.
        if (hit.isTrigger && hit.startsOverlapping) {
            p.passed.push_back({hit.entity, hit.part});
            record.outcome = ProjectileOutcome::Pierced;
        } else if (p.pierced < p.pierceCount) {
            ++p.pierced;
            p.passed.push_back({hit.entity, hit.part});
            record.outcome = ProjectileOutcome::Pierced;
            position = at;
            consumed = when;
        } else if (p.bounced < p.bounceCount && !hit.startsOverlapping && !hit.isTrigger && into > 0.0f) {
            ++p.bounced;
            ++bounces;
            record.outcome = ProjectileOutcome::Bounced;
            const float keep = std::isfinite(p.restitution) ? std::clamp(p.restitution, 0.0f, 1.0f) : 0.0f;
            p.velocity += hit.normal * ((1.0f + keep) * into);
            position = at + hit.normal * kProjectileSkin;
            consumed = bounces < kProjectileMaxBouncesPerTick ? when : 1.0f;
        } else {
            record.outcome = ProjectileOutcome::Stopped;
            const float travelled = glm::length(motion) * f;
            position = travelled > 0.0f ? at - glm::normalize(motion) * std::min(kProjectileSkin, travelled) : at;
            p.stopped = true;
        }
        hits.push_back(record);

        if (p.pushMass > 0.0f && std::isfinite(p.pushMass) && into > 0.0f && !hit.isTrigger) {
            PhysicsSystem::AddImpulseAtPoint(registry, hit.entity, -hit.normal * (into * p.pushMass), hit.point);
        }
        if (p.stopped) break;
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

    std::vector<ShapeCastHit> scratch;
    for (const entt::entity entity : order) moveOne(registry, entity, gravity, dt, list->hits, scratch);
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
