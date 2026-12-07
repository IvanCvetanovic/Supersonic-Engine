#pragma once

#include <cstdint>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/PhysicsSystem.hpp"

namespace Supersonic {

// The kinematic character controller (S2): move-and-slide on the shape casts of X1.
//
// A character is an UNPARENTED entity with a kinematic RigidBodyComponent, a capsule, box or sphere collider and a CharacterControllerComponent (core/Components.hpp), and it is
// MOVED, once per game tick, by Move(): the caller says the velocity it wants, the controller walks the collider along it through the world and reports what it met. The solver
// never moves it (a kinematic body is nobody's to push); it only reads the velocity Move writes, so crates and riders feel the character as they feel MoveKinematic.
//
// WHAT Move DOES, in order (ARCHITECTURE.md 7p has the long form):
//   1. the carry: if the character stood on an unparented floor last tick and the floor has moved or turned since, the floor point it stood on is where it starts from (a motion of its own,
//      cast without that floor and against everything else, so a platform rising into its rider is followed exactly and a carry meeting a wall stops at it);
//   2. the wanted motion = velocity x dt, with the locked axes taken out, along the floor if it is on one (constantSpeedOnSlope), held where it is if it is idle on a slope;
//   3. the slide loop: cast the collider, fattened by skinWidth, along the motion; advance to the contact; take the into-surface part of the motion and of the velocity out; at
//      most maxSlides times. A wall hit while grounded tries a step (stepHeight); a dynamic body hit is pushed (pushImpulse); a start inside something is pushed out, bounded;
//   4. the floor: grounded if it touched a floor within the slope limit, or one lies within snapDistance below it (and it is not moving up), in which case it is dropped onto it;
//   5. the state (grounded, walls, the floor it stands on and where on it) and the write: position and velocity = displacement / dt, by MoveKinematic.
//
// IT IS A PURE FUNCTION of the registry, the velocity and dt: float arithmetic in a fixed order (-ffp-contract=off), sqrt, DetMath and glm only, every hit ordered by (fraction,
// entity: the lower stable id, the index only between entities with none), every loop bounded. It reads colliders only through PhysicsSystem's shape casts, so S3's exactness and S5's switched-off rule come with it. dt is THE GAME TICK, the
// number MoveKinematic takes: displacement over the tick is the velocity a rider is carried by.
//
// WHO IT WALKS THROUGH. Its own parts first: whatever hangs under the character in the hierarchy (a hitbox, a held item) is not an obstacle to it, and is one to everyone else.
// The solver drops a pair before the narrowphase when S1's IgnoreCollision names it and when a joint holds the two apart; no QUERY reads either (ARCHITECTURE.md 7l).
// The controller does: a partner it was told to ignore is not an obstacle, because the solver would let the character through it and the one thing in the scene that stopped at a crate
// the game said to ignore would be the controller. The queries are unchanged; this is the controller's own filter (PhysicsSystem::CollectIgnoredPartners).
//
// ORDER IN A TICK. The carry is exact when the platform moved BEFORE Move in the same tick (a layer's OnFixedUpdate before its own controller call, or S35's platform system, which runs before
// physics); a platform moved after is followed one tick late, by at most its own move of a tick (0.033 m at 2 m/s and 60 Hz) and never more. Two scripts have no ORDER THE ENGINE DEFINES:
// ScriptEngine::Update walks its view in pool order, which EnTT makes NEWEST FIRST (the script whose component was added LATER runs first; a scene file adds in file order, so the later entity
// of the file runs first), and which depends on how components were added; so a script-driven platform under a script-driven character is exact only if the platform's component is the later
// one (PlatformerDemo.scene has the Lift after the Character for that), and a world rebuilt by adding components in another order lags by a tick.

// What a call can be asked, beyond the velocity. Namespace-scope, as ShapeCastOptions is, for Clang's default-argument rule.
struct CharacterMoveOptions {
    // True: every one-way platform (an OneWayPlatformComponent, a tile map's OneWayTop cell) is passed, from whatever side it is met, for this call: the character standing on one falls through it. A
    // call that does not say so lands on them from above and passes them from below, from the side and from inside (core/OneWay.hpp, which is the solver's rule asked of the cast).
    bool dropThrough{false};

    // Asked about every candidate hit, nearest first, AFTER the controller's own filter (a partner the solver ignores is never offered): false rejects it and the cast goes on.
    // Pure, and it must not call a query (the cast's walk is not re-entrant). (S35's one-way platforms are not this hook: the controller's own filter does them, so that every cast it makes asks them.)
    bool (*accept)(void* user, const ShapeCastHit& candidate){nullptr};
    void* acceptUser{nullptr};
};

struct CharacterMoveResult {
    // The displacement of the call, in the world, carry included: what position moved by.
    glm::vec3 moved{0.0f};

    // The velocity asked for with every surface it ran into taken out of it (a ceiling kills the upward part, a floor the downward one), in the sense of Godot's move_and_slide:
    // what a game carries to its next tick. NOT what was written to the body (that is moved / dt, the carry included).
    glm::vec3 velocity{0.0f};

    // True when the entity is not a character (see Move) or the velocity or tick is not a finite number. Nothing was changed.
    bool refused{false};

    // How many times the motion was re-aimed along a surface.
    int slides{0};
};

class CharacterController {
public:
    // Moves the character `entity` by `desiredVelocity` (metres per second, in the world) for one game tick of `dt` seconds. REFUSED (refused = true, nothing changed) for: an entity that
    // is not valid or not switched on; one without a TransformComponent, a RigidBodyComponent that is kinematic, a CharacterControllerComponent, or a capsule, box or sphere collider; a
    // PARENTED entity (v1; logged once per entity); a velocity or tick that is not a finite number, or that MAKES something that is not (a velocity x a tick or the length of either
    // overflowing a float: 1e20 m/s over a tick), a start position or a collider that is not a number (logged once per entity and scene, the memory of them bounded). A dt of 0 or less is a
    // call that moves nothing and zeroes the body's velocity.
    static CharacterMoveResult Move(entt::registry& registry, entt::entity entity, const glm::vec3& desiredVelocity, float dt,
                                    const CharacterMoveOptions& options = CharacterMoveOptions{});

    // Changes the capsule's total height, in the collider's own units (CapsuleColliderComponent::height, under the entity's scale as it always is), keeping its FEET where they are along the
    // controller's up (the centre moves by the change in how far the WORLD capsule reaches below it: the scale and the tilt of the entity are in it, so a character scaled 1.8 keeps its feet as
    // one at scale 1 does). Growing is refused, and nothing changes, if the taller capsule would overlap anything that is not a trigger, an ignored partner or the character itself, by more than
    // a millimetre (a touch is not an overlap: a character standing ON its floor must be able to stand up; a crouching one that stands up under a low ceiling cannot). Shrinking always
    // succeeds. False for an entity that is not a capsule character, one that is parented (Move refuses it too: v1), a height that is not finite, and one whose WORLD capsule would be shorter than it
    // is wide (height x the y scale under twice the radius x the larger lateral scale; at unit scale, a height under twice the radius). The edit is the controller's own, not a teleport: a rider
    // that crouches between two ticks of its platform is still carried by the platform's move of the tick.
    static bool TrySetHeight(entt::registry& registry, entt::entity entity, float newHeight);

    // How many warnings have been LOGGED, process-wide (each entity, reason and scene once: a refusal that is a mistake of the game's, a parented floor): for the test that holds "logs once".
    static int LoggedWarnings();

    // Forgets which warnings were logged, so that the next of each says itself again. The memory is bounded (64 keys, forgotten when full) and keyed by the scene, so a game has no need of this;
    // a test that counts the lines of a bound needs to start from an empty memory.
    static void ForgetWarnings();
};

} // namespace Supersonic
