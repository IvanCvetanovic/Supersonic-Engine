#pragma once

#include "core/ComponentFields.hpp"
#include "core/HitboxSystem.hpp"
#include "core/SurfaceId.hpp"

#include <entt/entt.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

// FAST PROJECTILES (HP1). A bullet is not a rigid body: the solver integrates a body before it gathers colliders, so a shape that starts a step within one step's travel of a thin wall is moved through
// it (a 400 m/s bullet travels 6.7 m in a tick). A ProjectileComponent is moved by SWEEPING a sphere (PhysicsSystem::ShapeCastAll, X1) along the motion it is about to make, once per game tick, after
// the solver's steps: it stops at the first thing in the way, passes through it or bounces off it, and writes down what it hit in a list layers and scripts read in the same tick.
//
// Nothing here does anything, and nothing is created, for a registry with no ProjectileComponent.
namespace Supersonic {

// The least radius a projectile is swept with: a PhysicsShape sphere needs a radius above zero.
inline constexpr float kProjectileMinRadius = 0.001f;
// How far off a surface a bounced projectile is put, and how far short of one a stopped one rests, metres.
inline constexpr float kProjectileSkin = 0.0005f;
// A shape that starts deeper in a target than this is OVERLAPPING it (a hit at fraction 0 that started inside); shallower is resting on it and is swept.
inline constexpr float kProjectileOverlapDepth = 0.002f;
// The most bounces one projectile makes in one tick (a corner that bounces it for ever); what is left of the tick after the last is dropped. Pierces are not counted: each one removes a target.
inline constexpr int kProjectileMaxBouncesPerTick = 8;

struct ProjectileComponent {
    // ---- authored: what a scene says, and a script or a layer may write ----
    glm::vec3 velocity{0.0f};            // metres per second, world space. It is where the running velocity is kept too.
    float gravityScale{1.0f};            // of the scene's gravity (PhysicsSettings::gravity)
    float drag{0.0f};                    // the body damping rule: velocity *= pow(max(0, 1 - drag), dt)
    float radius{0.05f};                 // of the swept sphere, floored at kProjectileMinRadius
    uint32_t lifetimeTicks{600};         // ticks it moves before it is destroyed; 0 is no limit
    uint32_t layerMask{0xFFFFFFFFu};     // the collider layers it sees (CollisionLayer)
    EntityRef owner{};                   // never hit, and neither is anything under it
    uint32_t pierceCount{0};             // how many targets it passes through before it stops
    uint32_t bounceCount{0};             // how many times it reflects before it stops; pierces are spent first
    float restitution{1.0f};             // the normal speed it keeps at a bounce
    bool hitTriggers{false};             // triggers are targets too; nothing reflects off one, and one the shot started inside is gone through with no pierce spent
    float pushMass{0.0f};                // kilograms; > 0 and a dynamic body it hits is given an impulse of pushMass x the approach speed, into the body
    // HP7: meet the HIT ZONES of a character that has them (core/HitboxSystem.hpp) instead of its collider, and say which. Swept against the zones as
    // the last tick's pose and this tick's transforms leave them. A character with no zone this projectile's layerMask sees keeps its collider. A ragdoll's bodies
    // (HP8) are their character in all of this: refused where its collider is, the owner's too, and one target however many bones a shot crosses.
    bool hitHitboxes{false};

    // ---- running state: not scene data (Stop, load and undo make it new), hashed, carried by a checkpoint ----
    // A target passed through: the entity, and the cell of a tile map or the triangle of a mesh (all ones for anything else).
    struct Passed {
        entt::entity entity{entt::null};
        uint32_t part{0xFFFFFFFFu};
    };
    uint32_t ticksAlive{0};
    uint32_t pierced{0};
    uint32_t bounced{0};
    bool stopped{false};                 // it has stopped, and its destroy is queued
    std::vector<Passed> passed{};        // the targets already passed through, in the order they were
};

// Pierced is "it went on through": a pierce was spent, except on a trigger the shot started inside.
enum class ProjectileOutcome : uint8_t { Stopped, Pierced, Bounced };

// One hit of one tick. `fraction` is of the WHOLE tick (0..1), also after a bounce; `approachSpeed` is the speed into the surface, along -normal.
struct ProjectileHit {
    entt::entity projectile{entt::null};
    entt::entity other{entt::null};
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f};              // from the target towards the projectile
    float fraction{0.0f};
    float approachSpeed{0.0f};
    uint32_t part{0xFFFFFFFFu};          // the cell of a tile map or the triangle of a mesh (ShapeCastHit::part), all ones otherwise
    bool isTrigger{false};
    bool startsOverlapping{false};
    ProjectileOutcome outcome{ProjectileOutcome::Stopped};
    SurfaceId surface{kDefaultSurface}; // what `other` is made of (HP14, core/SurfaceId.hpp)
    // HP7: the zone of `other` that was met (its index in the set), its group and damage multiplier; kNoHitbox, 0 and 1 for a collider.
    uint32_t hitbox{kNoHitbox};
    uint32_t group{0};
    float damage{1.0f};
};

// The list of this tick's hits, in the registry context. Read it through ProjectileSystem::Hits.
struct ProjectileHits {
    std::vector<ProjectileHit> hits;
    uint64_t generation{0};              // the SceneGeneration it was written in
};

class ProjectileSystem {
public:
    // Moves every projectile by one tick of `dt` seconds, in the order EntityIds::Before. Writes this tick's hits and queues the destroys (ScriptEngine::PendingCommands, applied by the tick's
    // `commands` step).
    static void Update(entt::registry& registry, float dt);

    // Whether Update moves `entity`: not stopped, switched on, and movable (no parent and no dynamic body). Its other conditions are a ProjectileComponent and a Transform.
    static bool WouldMove(const entt::registry& registry, entt::entity entity);

    // The hits of the last Update, in the order they happened; empty after a scene load, an undo or a Stop, and in a held tick.
    static const std::vector<ProjectileHit>& Hits(const entt::registry& registry);

    // Empties the list (a held tick runs no Update).
    static void ClearHits(entt::registry& registry);
};

} // namespace Supersonic
