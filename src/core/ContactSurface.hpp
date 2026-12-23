#pragma once

#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/ContactTracker.hpp"
#include "core/PhysicsSystem.hpp"

namespace Supersonic {

// What a body is touching, in a game's words (S2): floor, wall, ceiling. Pure functions over a contact list: no state, no clock (a registry is read only for the stable ids
// that break a tie, and only when the caller hands one in), so the same list gives the same answer on every machine and in every order the list comes in.
//
// THE SURFACE NORMAL points from the OBSTACLE toward the body asking, the direction a floor pushes up. The two sources point the other way round, and the
// sign is the whole of the difficulty:
//   * a PhysicsSystem::Contact points from a to b (b is pushed along +normal), so for `self` == a the surface normal is -normal and for `self` == b it is +normal;
//   * a ContactTracker::Event already points AWAY from its reader, toward the obstacle (ContactTracker.cpp: reader a gets +normal, reader b gets -normal), so the
//     surface normal is -event.normal for EVERY event, and applying the Contact rule to it would flip the sign twice.
//
// A surface is a FLOOR when dot(normal, up) >= cos(maxSlope), a CEILING when it is <= -cos(maxSlope), and a WALL otherwise. cos is taken ONCE, by DetMath::cos, of
// the limit in degrees (SlopeCosine), so no machine's libm decides which side of the limit a tile is on, and no acos is needed. The limit is held to 0..89 degrees.
//
// Of several floors the one with the LARGEST dot with up is the floor (ties: the lowest entity index, entt::to_entity, so the order of the list cannot matter), and of
// several walls the MOST VERTICAL (smallest |dot|, the same tie rule); either way every surface sets its flag. The tie rule is the index, or, when the caller passes the
// registry the entities live in, EntityIds::Before (an id first): the index is a slot and slots are reused, so only an id makes the same world classify alike in two registries.
//
// Triggers (a trigger overlaps and never pushes) and an Exit event (apart; its normal is zero) are skipped. A contact whose normal is not a finite non-zero vector is skipped.
//
// The two overloads answer the same question for the two lists a game can hold. A game that steps the physics itself (or a layer that has the contact list of the
// tick) has the exact one. The tracker's events are the running tick's, for a layer's FixedUpdate as for a script (the `tracker` step stands before `layers` since S1,
// ARCHITECTURE.md 8f), and they are made from the engine's own physics step only, so a step a game takes itself is not in them.
struct ContactSurface {
    enum class Kind : uint8_t { Floor, Wall, Ceiling };

    struct Surfaces {
        bool floor{false};
        bool wall{false};
        bool ceiling{false};

        // Unit, from the obstacle toward the body; zero where there is none.
        glm::vec3 floorNormal{0.0f};
        glm::vec3 wallNormal{0.0f};

        // The collider of the floor chosen, entt::null when there is none.
        entt::entity floorEntity{entt::null};
    };

    // cos(maxSlopeDegrees), by DetMath, with the limit held to 0..89 (NaN is the default 46). Taken once per call by everything below.
    static float SlopeCosine(float maxSlopeDegrees);

    // One normal against up. `cosLimit` is SlopeCosine's. `up` is normalised here (a zero or non-finite up is +Y); `normal` must be unit.
    static Kind KindOf(const glm::vec3& normal, const glm::vec3& up, float cosLimit);

    // `self`'s surfaces in a tick's contact list (the contacts that name it). `ids`, when given, is read for nothing but a tie: two equal floors or two equally
    // vertical walls are ordered by EntityIds::Before, so a world whose entities carry ids is classified the same in every registry that holds it, whatever slots they
    // sit in. Null (the default) is the order of the index alone, as before.
    static Surfaces Classify(const std::vector<PhysicsSystem::Contact>& contacts, entt::entity self, const glm::vec3& up, float maxSlopeDegrees,
                             const entt::registry* ids = nullptr);

    // One reader's events (ContactTracker::EventsFor), the surface normal being -event.normal. `ids` as above.
    static Surfaces Classify(const std::vector<ContactTracker::Event>& events, const glm::vec3& up, float maxSlopeDegrees, const entt::registry* ids = nullptr);
};

} // namespace Supersonic
