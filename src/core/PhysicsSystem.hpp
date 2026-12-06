#pragma once

#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

class PhysicsSystem {
public:
    // One resolved (or merely detected, for triggers) overlap. Returned rather
    // than stored, because systems here are stateless free functions over the
    // registry and a file-static contact list would not survive two scenes.
    struct Contact {
        entt::entity a{entt::null};
        entt::entity b{entt::null};

        // Points from a toward b, so b is pushed along +normal.
        glm::vec3 normal{0.0f, 1.0f, 0.0f};
        float penetration{0.0f};

        // Trigger overlaps are reported and deliberately not resolved.
        bool isTrigger{false};

        // WHERE and HOW HARD, appended in S1 (every reader and positional initialiser that existed still compiles). All three are OUTPUTS of the
        // step, computed from state with ordinary float arithmetic and fed back into nothing: the solve reads none of them, so a world with a list
        // and a world without one step bit for bit alike.
        //
        // The world-space point the narrowphase put the contact at: the centroid of its manifold (the middle of the touching face for two boxes,
        // the one point a sphere has). The same point the solver arms its constraints from.
        glm::vec3 point{0.0f};

        // The normal impulse the solver applied to this contact over THIS step, summed over the manifold's points in constraint order: mass x
        // speed (kg m/s at the engine's units), not a force. Divide by the step for a mean force. The tracker sums it over a tick's substeps.
        // 0 for a trigger (nothing is resolved), for a contact the solver skipped (both sides immovable: a body resting on level geometry while
        // it SLEEPS, since sleeping removes the response and not the report, ARCHITECTURE 7j), and for a step with no constraints at all.
        float impulse{0.0f};

        // How fast the two bodies were closing along the normal when the step began, metres per second and never negative: -(vB - vA) . normal
        // with each body's velocity AT THE POINT (its spin included, a kinematic body's own velocity included), read before the solve and
        // AFTER this step's gravity, so a body resting on a floor reads about g x dt and not 0. It is a closing speed on the step the engine
        // saw, not a physical impact speed: a pair the solver brakes in the step before it touches (a restitution-0 pair, a slow approach) reads
        // the braked speed on the step it first overlaps, which is why Update's `outApproaching` list and ContactTracker's memory exist.
        float approachSpeed{0.0f};
    };

    // Advances one fixed step. outContacts, when given, is cleared and filled
    // with this step's overlaps - the editor uses it to show that collision is
    // actually happening rather than requiring you to infer it from motion.
    //
    // outApproaching (S1), when given, is cleared and filled with the pairs the solver SAW but did not report: each SPECULATIVE pair, one that is apart
    // and could meet inside this step (its penetration is negative, minus the gap). Triggers are included. outContacts is unchanged by it (a speculative
    // pair is still not an overlap, and the editor's count and every existing reader see the list they always saw), and it is a second list so no consumer
    // has to learn to filter. It exists for ONE reason: a pair the solver brakes (a combined restitution of 0, or an approach slower than the rest
    // threshold) is held to gap / dt in the speculative step, so the first step it really overlaps reads the BRAKED speed (Contact::approachSpeed) and not
    // the impact's; this list carries the pre-brake speed of the step before. ContactTracker keeps the largest speed of a pair for as long as it keeps appearing and
    // for ContactTracker::ApproachMemoryTicks() quiet ticks after (half a second of the tick, never fewer than 32), and puts the larger on the Enter event.
    // Nothing is read back from it.
    static void Update(entt::registry& registry, float deltaTime,
                       std::vector<Contact>* outContacts = nullptr,
                       std::vector<Contact>* outApproaching = nullptr);

    // PER-PAIR EXCEPTIONS (S1): two entities that pass through each other, in either argument order, while everything else about them is as it was (a third body
    // still collides with both). The state is a CollisionExceptions in the registry's context (core/PhysicsSettings.hpp, which says why it is there and how it is
    // kept honest), covers every collider the two entities have, is never saved, is reset by every scene load, snapshot restore and New Scene, and reaches the hash while
    // a pair of it is valid. An ignored pair is dropped before the narrowphase: it appears in neither list, as a trigger pair or as a solid one.
    //
    // Returns false and changes nothing for a == b and for a handle that is not a live entity; true otherwise (also when the pair was already in the state asked
    // for, which also wakes nobody). A call that CHANGES the pair wakes its two entities (isSleeping and the sleep timer of each that has a rigid body): a sleeper is
    // woken only by pair processing and an ignored pair never reaches it, so a body asleep on its ignored support would otherwise hang in the air, and two sleepers
    // that overlap when an exception is lifted would stay inside each other. A game that mirrors the broadphase's rules in code of its own (Magic Portals' Impacts.cpp copies the mask rule) mirrors this one too.
    static bool IgnoreCollision(entt::registry& registry, entt::entity a, entt::entity b, bool ignore = true);
    static bool IsCollisionIgnored(const entt::registry& registry, entt::entity a, entt::entity b);

    // Broadphase, exposed for testing. Returns candidate pairs by index into
    // the proxy list; a pair here has overlapping bounds and nothing more.
    struct Proxy {
        entt::entity entity{entt::null};

        // Index back into the caller's body list. Carried here because the sweep
        // sorts the proxies, so a pair's indices refer to the sorted order and
        // there would otherwise be no way back that is not a search.
        size_t index{0};
        glm::vec3 min{0.0f};
        glm::vec3 max{0.0f};
        float inverseMass{0.0f};
        bool isTrigger{false};

        // Carried on the proxy so the broadphase can reject a pair before the
        // narrowphase ever sees it, which is the whole point of a mask.
        uint32_t layer{1u};
        uint32_t collidesWith{0xFFFFFFFFu};

        // Whether the entity carries a RigidBodyComponent, which is NOT the same as moving: a kinematic body, and a body of mass 0, have an inverse
        // mass of 0 like level geometry and are still bodies that something owns and moves. The broadphase uses it for ONE decision (S1): two
        // immovable proxies are still a pair when one of them is a trigger and one of them has a body, because a trigger is only ever REPORTED
        // and a kinematic body entering one is exactly what a game wants to hear about. A terrain collider is never a body whatever else is on its
        // entity. False by default, so a caller that builds a Proxy by hand keeps today's rule (two immovable things overlap all they like).
        bool hasBody{false};
    };

    static void SweepAndPrune(std::vector<Proxy>& proxies,
                              std::vector<std::pair<size_t, size_t>>& outPairs);

    // How two surfaces combine, exposed because the rules are choices rather
    // than arithmetic and each is wrong in a way that only shows up in play.
    static float CombineRestitution(float a, float b);
    static float CombineFriction(float a, float b);

    // ---- Queries ----
    //
    // Gameplay had no way to ask the world a question: no ground check, no
    // "what am I looking at", no trigger radius. Raycast in Raycast.cpp exists
    // for editor picking and tests RENDER bounds, which is the wrong shape - a
    // character's visual mesh and its collider are routinely different sizes.
    // These test colliders, which is what physics means by solid.

    struct RayHit {
        entt::entity entity{entt::null};
        glm::vec3 point{0.0f};
        glm::vec3 normal{0.0f};
        float distance{0.0f};
        bool hit{false};
    };

    // Nearest collider along the ray. Triggers are skipped unless asked for,
    // because a bullet should not stop at a checkpoint volume.
    static RayHit Raycast(entt::registry& registry, const glm::vec3& origin,
                          const glm::vec3& direction, float maxDistance = 1000.0f,
                          entt::entity ignore = entt::null,
                          bool includeTriggers = false,
                          // Which layers this ray can hit. Defaults to all, so
                          // every existing call behaves exactly as before.
                          uint32_t layerMask = 0xFFFFFFFFu);

    // Every collider overlapping a sphere. Appends, so a caller can accumulate
    // across several queries without clearing between them.
    static void OverlapSphere(entt::registry& registry, const glm::vec3& centre, float radius,
                              std::vector<entt::entity>& outEntities,
                              entt::entity ignore = entt::null,
                              bool includeTriggers = true,
                              uint32_t layerMask = 0xFFFFFFFFu);

    // Whether anything solid sits within `distance` below a point. The check
    // every character controller needs and nobody wants to write twice.
    static bool IsGrounded(entt::registry& registry, const glm::vec3& footPosition,
                           float distance = 0.15f, entt::entity ignore = entt::null,
                           uint32_t layerMask = 0xFFFFFFFFu);
};

} // namespace Supersonic
