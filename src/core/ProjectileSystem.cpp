#include "core/ProjectileSystem.hpp"
#include "core/CompoundCollider.hpp"

#include "core/CollisionSAT.hpp"
#include "core/ShapeSweep.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/MeshContacts.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RagdollSystem.hpp"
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
    const std::vector<entt::entity>* zoned{nullptr};   // HP7: whose colliders the zones stand in for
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

// The character a ragdoll's bone is a part of (HP8), or the entity itself. A projectile takes a ragdoll for its character: refused where the character's collider is
// (zones, the owner), and passed as one thing.
entt::entity wholeOf(const entt::registry& registry, entt::entity entity) {
    const auto* bone = registry.try_get<RagdollBoneComponent>(entity);
    return bone != nullptr && registry.valid(bone->owner) ? bone->owner : entity;
}

// What a pierced hit leaves in `passed`: the character for one of its bones, which has no part of its own.
ProjectileComponent::Passed passedAs(const entt::registry& registry, const ShapeCastHit& hit) {
    const entt::entity whole = wholeOf(registry, hit.entity);
    return {whole, whole == hit.entity ? hit.part : kNoPart};
}

// Whether what was passed is a sensor part of a compound (HP12). A sensor is no part of the body, so passing it leaves the body, and the other sensors, to be met.
bool passedSensor(const entt::registry& registry, const ProjectileComponent::Passed& past) {
    if (past.part == kNoPart || !CompoundCollider::Active(registry, past.entity)) return false;
    const auto& parts = registry.get<CompoundColliderComponent>(past.entity).parts;
    return past.part < parts.size() && parts[past.part].isTrigger;
}

bool acceptHit(void* user, const ShapeCastHit& hit) {
    const Refusal& refusal = *static_cast<const Refusal*>(user);
    const entt::entity whole = wholeOf(*refusal.registry, hit.entity);
    if (refusal.zoned != nullptr && std::find(refusal.zoned->begin(), refusal.zoned->end(), whole) != refusal.zoned->end()) return false;
    if (TransformSystem::IsDescendantOf(*refusal.registry, hit.entity, refusal.self)) return false;
    if (refusal.owner != entt::null && TransformSystem::IsDescendantOf(*refusal.registry, whole, refusal.owner)) return false;
    for (const ProjectileComponent::Passed& past : *refusal.passed) {
        if (whole != hit.entity && past.entity == whole) return false;
        // What was passed as one thing is passed whole: a zone records no part (HP7), so a zoned character that loses its zones later is not met again on
        // the triangles of its mesh collider either (HP11).
        // A compound collider (HP12) is one body: what was passed once is passed whole, its other parts too.
        if (past.entity == hit.entity && passedSensor(*refusal.registry, past)) {
            if (hit.part == past.part) return false;
            continue;
        }
        if (past.entity == hit.entity &&
            (hit.part == kNoPart || past.part == kNoPart || hit.part == past.part || hit.startsOverlapping || CompoundCollider::Active(*refusal.registry, hit.entity) ||
             sameSurface(*refusal.registry, past.part, hit, refusal.radius))) {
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

// ---- HP7: the hit zones ------------------------------------------------------------------------------------------------------------------

// How far the point is from a zone's surface (negative inside), and the surface's nearest point and outward normal there.
struct Nearest {
    float gap{0.0f};
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

Nearest nearestOnZone(const HitShape& zone, const glm::vec3& from) {
    Nearest out;
    if (zone.shape != HitboxShape::Box) {
        const glm::vec3 along = zone.endB - zone.endA;
        const float length2 = glm::dot(along, along);
        const float at = length2 > 0.0f ? std::clamp(glm::dot(from - zone.endA, along) / length2, 0.0f, 1.0f) : 0.0f;
        const glm::vec3 spine = zone.endA + along * at;
        const float distance = glm::length(from - spine);
        if (distance > 1.0e-6f) out.normal = (from - spine) / distance;
        out.gap = distance - zone.radius;
        out.point = spine + out.normal * zone.radius;
        return out;
    }
    const glm::vec3 local = glm::transpose(zone.axes) * (from - zone.centre);
    const glm::vec3 clamped = glm::clamp(local, -zone.halfExtent, zone.halfExtent);
    if (clamped != local) {
        const glm::vec3 onIt = zone.centre + zone.axes * clamped;
        const float distance = glm::length(from - onIt);
        out.gap = distance;
        out.point = onIt;
        if (distance > 1.0e-6f) out.normal = (from - onIt) / distance;
        return out;
    }
    // Inside: the nearest face.
    int face = 0;
    float depth = zone.halfExtent[0] - std::abs(local[0]);
    for (int axis = 1; axis < 3; ++axis) {
        const float d = zone.halfExtent[axis] - std::abs(local[axis]);
        if (d < depth) {
            depth = d;
            face = axis;
        }
    }
    const float side = local[face] < 0.0f ? -1.0f : 1.0f;
    glm::vec3 onIt = local;
    onIt[face] = side * zone.halfExtent[face];
    out.gap = -depth;
    out.point = zone.centre + zone.axes * onIt;
    out.normal = zone.axes[face] * side;
    return out;
}

struct ZoneHit {
    const HitShape* zone{nullptr};
    float fraction{0.0f};
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    bool startsOverlapping{false};
};

// The first zone the sphere of `radius` meets on its way from `from` along `motion`: the smallest fraction, and among equals the first in the
// list, which HitboxSystem::Gather made in (EntityIds::Before, zone index) order. Self, the owner, what hangs under them and what was passed are
// left out as their colliders are, and a passed character is passed whole.
ZoneHit firstZone(const std::vector<HitShape>& zones, const glm::vec3& from, const glm::vec3& motion, float radius, uint32_t layerMask,
                  const Refusal& refusal) {
    ZoneHit best;
    for (const HitShape& zone : zones) {
        if ((layerMask & zone.layer) == 0u) continue;
        if (TransformSystem::IsDescendantOf(*refusal.registry, zone.entity, refusal.self)) continue;
        if (refusal.owner != entt::null && TransformSystem::IsDescendantOf(*refusal.registry, zone.entity, refusal.owner)) continue;
        const bool passed = std::any_of(refusal.passed->begin(), refusal.passed->end(),
                                        [&](const ProjectileComponent::Passed& past) { return past.entity == zone.entity; });
        if (passed) continue;

        ZoneHit found;
        found.zone = &zone;
        const Nearest start = nearestOnZone(zone, from);
        if (start.gap - radius < -kProjectileOverlapDepth) {
            // Deep in it at the start: met at once, whichever way the shot goes (a sweep that leaves the shape would say nothing).
            found.startsOverlapping = true;
            found.point = start.point;
            found.normal = start.normal;
        } else {
            if (!(glm::length(motion) >= 1.0e-8f)) continue;
            ShapeSweep::Caster caster;
            caster.endA = caster.endB = from;
            caster.radius = radius;
            const glm::vec3 reach = zone.shape == HitboxShape::Box ? glm::vec3(glm::length(zone.halfExtent)) : glm::abs(zone.endB - zone.endA) + zone.radius;
            const glm::vec3 far = glm::max(glm::abs(from), glm::max(glm::abs(from + motion), glm::abs(zone.centre) + reach));
            const float tolerance = ShapeSweep::Tolerance(std::max(far.x, std::max(far.y, far.z)));
            ShapeSweep::Result swept;
            if (zone.shape == HitboxShape::Box) {
                CollisionSAT::Obb box;
                box.centre = zone.centre;
                box.halfExtent = zone.halfExtent;
                box.axes = zone.axes;
                swept = ShapeSweep::SweepObb(caster, motion, box, tolerance);
            } else {
                swept = ShapeSweep::SweepRound(caster, motion, zone.endA, zone.endB, zone.radius, tolerance);
            }
            if (!swept.hit) continue;
            found.fraction = swept.t;
            found.point = swept.point;
            found.normal = swept.normal;
        }
        if (best.zone == nullptr || found.fraction < best.fraction) best = found;
    }
    return best;
}

// How far from its centre a ragdoll bone's collider reaches; less than nothing for a body with none (a partial ragdoll's anchor).
float reachOf(const entt::registry& registry, entt::entity body) {
    if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(body)) return 0.5f * capsule->height + capsule->radius;
    if (const auto* box = registry.try_get<BoxColliderComponent>(body)) return 0.5f * glm::length(box->size);
    return -1.0f;
}

// What a zone hit pushes: the character, or while it is a ragdoll the bone nearest the point (the rule of RagdollActivation::impulsePoint), its zones standing in for
// its bones. A partial ragdoll is pushed only where it was hit: a bone whose collider reaches the point, else the character as without one. Among equals the one
// EntityIds::Before calls first.
entt::entity pushedBy(const entt::registry& registry, entt::entity character, const glm::vec3& point) {
    const bool partial = RagdollSystem::IsPartial(registry, character);
    entt::entity nearest = character;
    float best = 0.0f;
    for (const auto [body, bone, transform] : registry.view<const RagdollBoneComponent, const TransformComponent>().each()) {
        if (bone.owner != character) continue;
        const glm::vec3 away = transform.position - point;
        const float distance = glm::dot(away, away);
        if (partial) {
            const float reach = reachOf(registry, body);
            if (reach < 0.0f || distance > reach * reach) continue;
        }
        if (nearest == character || distance < best || (distance == best && EntityIds::Before(registry, body, nearest))) {
            nearest = body;
            best = distance;
        }
    }
    return nearest;
}

void queueDestroy(entt::registry& registry, entt::entity entity) {
    ScriptEngine::PendingCommands* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
    if (queue == nullptr) queue = &registry.ctx().emplace<ScriptEngine::PendingCommands>();
    queue->destroys.push_back(entity);
}

void moveOne(entt::registry& registry, entt::entity self, const glm::vec3& gravity, float dt, const std::vector<HitShape>& zones, std::vector<ProjectileHit>& hits,
             std::vector<ShapeCastHit>& scratch) {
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

    // HP7: the zones this projectile sees stand in for their characters' colliders.
    std::vector<entt::entity> zoned;
    if (p.hitHitboxes) {
        for (const HitShape& zone : zones) {
            if ((p.layerMask & zone.layer) != 0u && (zoned.empty() || zoned.back() != zone.entity)) zoned.push_back(zone.entity);
        }
    }
    Refusal refusal{&registry, self, p.owner.Resolve(registry), &p.passed, radius, &zoned};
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
        bool met = firstHit(registry, shape, motion, filter, options, scratch, hit);
        // HP7: the nearest of the colliders and the zones; at one fraction, EntityIds::Before.
        const ZoneHit zone = p.hitHitboxes ? firstZone(zones, position, motion, radius, p.layerMask, refusal) : ZoneHit{};
        const bool onZone = zone.zone != nullptr &&
                            (!met || zone.fraction < hit.fraction || (zone.fraction == hit.fraction && EntityIds::Before(registry, zone.zone->entity, hit.entity)));
        if (onZone) {
            hit = ShapeCastHit{};
            hit.entity = zone.zone->entity;
            hit.fraction = zone.fraction;
            hit.point = zone.point;
            hit.normal = zone.normal;
            hit.startsOverlapping = zone.startsOverlapping;
            hit.part = kNoPart;
            hit.surface = PhysicsSystem::SurfaceOf(registry, zone.zone->entity);
            met = true;
        }
        if (!met) {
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
        if (onZone) {
            record.hitbox = zone.zone->index;
            record.group = zone.zone->group;
            record.damage = zone.zone->damage;
        }

        // A trigger is no surface. One the shot started inside (a zone round a muzzle or a target) is told of and gone through, spending nothing; nothing reflects off one.
        if (hit.isTrigger && hit.startsOverlapping) {
            p.passed.push_back(passedAs(registry, hit));
            record.outcome = ProjectileOutcome::Pierced;
        } else if (p.pierced < p.pierceCount) {
            ++p.pierced;
            p.passed.push_back(passedAs(registry, hit));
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
            const entt::entity pushed = onZone ? pushedBy(registry, hit.entity, hit.point) : hit.entity;
            PhysicsSystem::AddImpulseAtPoint(registry, pushed, -hit.normal * (into * p.pushMass), hit.point);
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

    std::vector<entt::entity> order;
    for (auto [entity, projectile, transform] : registry.view<const ProjectileComponent, const TransformComponent>().each()) {
        if (WouldMove(registry, entity)) order.push_back(entity);
    }
    std::sort(order.begin(), order.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });

    const PhysicsSettings* settings = registry.ctx().find<const PhysicsSettings>();
    const glm::vec3 gravity = settings != nullptr ? settings->gravity : PhysicsSettings{}.gravity;

    // HP7: the zones, posed once for the tick, and only when a projectile asks: the transforms the solver left, the pose the last tick left.
    std::vector<HitShape> zones;
    if (std::any_of(order.begin(), order.end(), [&registry](entt::entity e) { return registry.get<ProjectileComponent>(e).hitHitboxes; })) {
        HitboxSystem::Gather(registry, zones);
    }

    std::vector<ShapeCastHit> scratch;
    for (const entt::entity entity : order) moveOne(registry, entity, gravity, dt, zones, list->hits, scratch);
}

bool ProjectileSystem::WouldMove(const entt::registry& registry, entt::entity entity) {
    const auto* projectile = registry.try_get<ProjectileComponent>(entity);
    if (projectile == nullptr || projectile->stopped) return false;
    return Activation::IsActive(registry, entity) && movable(registry, entity);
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
