#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include <glm/glm.hpp>

#include "core/PhysicsSystem.hpp"   // QueryFilter
#include "core/SurfaceId.hpp"

// HIT ZONES THAT FOLLOW A SKELETON (HP7). A collider belongs to an entity; a joint is not one. A HitboxSetComponent is a list of shapes, each
// bound to a joint of the pose the tick computes (HP5, core/SimAnimator.hpp), so that a ray or a projectile can say which part of a character it
// met. No entities and no solver bodies are made per zone.
//
// Nothing here does anything for a registry with no HitboxSetComponent.
namespace Supersonic {

struct Skeleton;

// The most zones a scene file may give one entity; what is past it is dropped with a warning.
inline constexpr std::size_t kMaxHitboxes = 256;

enum class HitboxShape : std::uint8_t { Sphere, Capsule, Box };

struct Hitbox {
    std::string joint;                    // the rig's joint it moves with, by name (the first of the name)
    HitboxShape shape{HitboxShape::Capsule};

    // Where the shape is in the joint's space: a place, and Euler angles in radians in the Transform's convention (Rx * Ry * Rz). A capsule
    // runs along its own Y.
    glm::vec3 offset{0.0f};
    glm::vec3 rotation{0.0f};

    float radius{0.1f};                   // sphere and capsule
    float height{0.4f};                   // capsule: the TOTAL height, caps included, as CapsuleColliderComponent
    glm::vec3 halfExtent{0.1f};           // box

    std::uint32_t group{0};               // a number the game chooses (head, torso, limb, ...)
    float damage{1.0f};                   // the multiplier a hit on it reports
    std::uint32_t layer{1u};              // the bits a query's layerMask meets (CollisionLayer::kDefault)
};

// Authored: on the entity that has the skinned mesh and the simulated animator. Its zones are a pure function of that animator's state and the
// entity's transform, so there is nothing of them to save or to hash.
struct HitboxSetComponent {
    std::vector<Hitbox> hitboxes;
};

// "Not a zone": what a hit on a collider carries where a hit on a zone names it.
inline constexpr std::uint32_t kNoHitbox = 0xFFFFFFFFu;

// One zone as it is in the world at some tick.
struct HitShape {
    entt::entity entity{entt::null};
    std::uint64_t id{0};                  // the entity's stable id (EntityIds::Of), 0 without one
    std::uint32_t index{0};               // in its set
    std::uint32_t group{0};
    float damage{1.0f};
    std::uint32_t layer{1u};

    HitboxShape shape{HitboxShape::Capsule};
    glm::vec3 centre{0.0f};
    glm::vec3 endA{0.0f};                 // sphere and capsule: the straight section (a sphere's ends are its centre)
    glm::vec3 endB{0.0f};
    float radius{0.0f};
    glm::mat3 axes{1.0f};                 // box: unit columns, at right angles
    glm::vec3 halfExtent{0.0f};           // box, in world units
};

// What a ray met.
struct HitboxHit {
    bool hit{false};
    entt::entity entity{entt::null};
    std::uint32_t hitbox{kNoHitbox};      // the zone's index in its set
    std::uint32_t group{0};
    float damage{1.0f};
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f};               // out of the zone; -direction for a start inside
    float distance{0.0f};
    bool startsInside{false};
    SurfaceId surface{kDefaultSurface};   // the entity's (PhysicsSystem::SurfaceOf)
};

// A zone a sphere reached (an explosion's question).
struct HitboxOverlap {
    entt::entity entity{entt::null};
    std::uint32_t hitbox{kNoHitbox};      // the zone's index in its set
    std::uint32_t group{0};
    float damage{1.0f};
    glm::vec3 point{0.0f};                // the point of the zone nearest the sphere's centre; the centre itself when it is inside
    glm::vec3 normal{0.0f, 1.0f, 0.0f};   // out of the zone toward the centre; +Y for a centre inside
    float distance{0.0f};                 // from the centre to `point`, for a falloff
    bool inside{false};
    SurfaceId surface{kDefaultSurface};
};

// The ticks the history keeps.
inline constexpr std::size_t kHitboxHistoryTicks = 64;

// The zones as they were at the end of one tick.
struct HitboxSnapshot {
    std::uint64_t tick{0};                // SimulationClock::tick
    std::vector<HitShape> shapes;         // in Gather's order
};

// The last ticks' zones, in the registry's context, for a rewind (lag compensation). NOT state: nothing in the engine reads it back, it is not
// hashed and a checkpoint does not carry it. A game whose simulation reads it must treat a restore as emptying it.
class HitboxHistory {
public:
    std::size_t Size() const { return m_ticks.size(); }
    // Null for a tick that is not held.
    const HitboxSnapshot* At(std::uint64_t tick) const {
        for (const HitboxSnapshot& snapshot : m_ticks) {
            if (snapshot.tick == tick) return &snapshot;
        }
        return nullptr;
    }
    const HitboxSnapshot* Oldest() const { return m_ticks.empty() ? nullptr : &m_ticks.front(); }
    const HitboxSnapshot* Newest() const { return m_ticks.empty() ? nullptr : &m_ticks.back(); }

private:
    friend class HitboxSystem;
    std::deque<HitboxSnapshot> m_ticks;   // oldest first
    std::uint64_t m_generation{0};        // SceneGeneration when they were taken
};

// The zones in the world, and rays against them.
//
// WHERE A ZONE IS: the entity's world matrix, times its joint's model matrix as of the last tick (SimAnimationSystem::JointModelMatrices),
// times the zone's offset and rotation. The scales are the colliders' (core/ColliderGeometry.hpp). Simulation-safe: a tick may act on it.
// No zone for: a switched-off entity, one without a simulated animator and a rig, a joint the rig lacks, a size that is not positive and
// finite, or a frame with a collapsed or non-finite axis.
//
// THE ORDER OF HITS: distance, then EntityIds::Before, then the zone's index in its set. Of a QueryFilter a zone reads `layerMask`,
// `ignore` (that entity, and everything under it) and, for a ray, `hitFromInside`; the rest means nothing to a zone.
class HitboxSystem {
public:
    // One entity's zones, appended in index order. Answers how many.
    static std::size_t Shapes(entt::registry& registry, entt::entity entity, std::vector<HitShape>& out);

    // Every zone of every entity with a set, appended: entities in EntityIds::Before order, each one's zones in index order.
    static void Gather(entt::registry& registry, std::vector<HitShape>& out);

    // The first zone of the list the ray meets; among equal distances, the first in the list. No registry: any snapshot will do. Of the
    // filter, `ignore` is that entity alone.
    static HitboxHit Cast(const std::vector<HitShape>& shapes, const glm::vec3& origin, const glm::vec3& direction, float maxDistance = 1000.0f,
                          const QueryFilter& filter = {});

    // Every zone of the list the ray meets, appended to `out`, by distance and then by the list's order.
    static void CastAll(const std::vector<HitShape>& shapes, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                        const QueryFilter& filter, std::vector<HitboxHit>& out);

    // The same, against the zones as they are now.
    static HitboxHit RaycastHitboxes(entt::registry& registry, const glm::vec3& origin, const glm::vec3& direction, float maxDistance = 1000.0f,
                                     const QueryFilter& filter = {});
    static void RaycastHitboxesAll(entt::registry& registry, const glm::vec3& origin, const glm::vec3& direction, float maxDistance,
                                   const QueryFilter& filter, std::vector<HitboxHit>& out);

    // Every zone of the list that reaches within `radius` of `centre` (a touch counts), appended to `out` by distance and then by the
    // list's order: one entry a zone, so a game that hurts a character once takes its first. A centre that is not finite, or a radius that
    // is not above 0, finds nothing; +infinity reaches everything. Of the filter, `ignore` is that entity alone.
    static void Overlap(const std::vector<HitShape>& shapes, const glm::vec3& centre, float radius, const QueryFilter& filter,
                        std::vector<HitboxOverlap>& out);

    // The same, against the zones as they are now.
    static void OverlapSphereHitboxes(entt::registry& registry, const glm::vec3& centre, float radius, const QueryFilter& filter,
                                      std::vector<HitboxOverlap>& out);

    // One capsule per bone of a skeleton, from each parent joint to its child in the bind pose, bound to the parent: radius a fifth of the
    // bone's length, group 0, multiplier 1. A bone of no length, or from a joint a zone could not name, gets none. A head is a leaf joint and
    // gets none either.
    static std::vector<Hitbox> GenerateFromSkeleton(const Skeleton& skeleton);

    // Takes this tick's zones into the history. The tick calls it in its `commands` step, after the scripts and what they spawned or
    // destroyed. Emptied first when the world was replaced (SceneGeneration) or the tick did not move forward (a rewind). A registry that
    // never had a set gets no context entry.
    static void Record(entt::registry& registry, std::uint64_t tick);

    // The history, or null when there is none for the world as it is.
    static const HitboxHistory* History(const entt::registry& registry);
};

} // namespace Supersonic
