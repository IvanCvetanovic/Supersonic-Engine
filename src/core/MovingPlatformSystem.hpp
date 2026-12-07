#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"

namespace Supersonic {

// Moves every MovingPlatformComponent along its path, once per game tick, before the physics substeps (card S35).
//
// WHAT IT DOES. The platform's path is a polyline of waypoints in its parent's frame. Each tick the platform advances `speed * gameTick` metres
// along it in fixed float steps (stopping where it arrives at a waypoint that has a pause), and is moved there with PhysicsSystem::MoveKinematic and
// dt = gameTick. THAT dt IS THE POINT, and it is the rule MoveKinematic documents: the platform moves once per TICK and a rider is carried by the
// velocity MoveKinematic writes, in each of the N physics steps of the tick (a 20 Hz tick runs three), so the velocity must be displacement over the
// TICK; passing the step would carry a rider three times too far at 20 Hz.
//
// WHERE IT RUNS. Inside the tick's `physics` step (SimulationDriver::Simulate), before the substep loop: a held tick (the world hold of the time
// dial) runs no solver, and the platforms do not move either. Layer code and scripts, which run after physics, therefore always see the platforms already
// moved this tick, which is the ordering S2's character controller needs (its carry reads the floor's transform).
//
// DETERMINISM. A function of the component, the tick length and nothing else: no clock, no frame, no libm; + - * / and sqrt. The three runtime
// fields are hashed for an entity that carries the component (StateHash.cpp).
//
// THE LIMITS. The entity must be kinematic (a platform that is not is skipped, with a log line, once). A parent must not move (its world matrix is a
// per-frame cache one step stale). The entity should start at waypoint 0: the first tick moves it onto the path. A platform with no path (fewer than two waypoints, or a
// waypoint that is not a number) is not driven and STANDS STILL: its kinematic velocity is zeroed each tick, so an entity that something else moves does not carry this
// component. A component that is REMOVED is not seen at all: Halt it first (the Inspector's Remove does), or what stands on it is carried at its last speed.
class MovingPlatformSystem {
public:
    static void Update(entt::registry& registry, float gameTick);

    // Zeroes the kinematic velocity of an entity that this system has been driving, which is what its last move left: a body that is no longer moved by anybody stands still, and
    // does not go on carrying what rests on it at the speed it had. Update does it for a platform it skips (a path of fewer than two waypoints, a waypoint that is not a number);
    // a game that REMOVES the component, and the Inspector's Remove, call this first.
    static void Halt(entt::registry& registry, entt::entity entity);

    // What the Inspector's Add Component > Moving Platform does, as a function the tests can run: gives the entity a MovingPlatformComponent with a path of two waypoints, from
    // where it stands four metres along +x, unless it has one (then nothing changes). A platform is a kinematic body: an entity with NO body is given one, kinematic; one that is
    // kinematic is left; one that is DYNAMIC is left dynamic (it is the author's body: a crate that is a platform stops falling and being pushed) and false is returned, so that the
    // caller says the body has to be made kinematic (the Inspector's section has the button). True when the entity is a kinematic platform.
    static bool Attach(entt::registry& registry, entt::entity entity);

    // ---- The path, as pure functions (what the tests hold by hand) ----------------------------------------------------------------

    // How many segments the path is unrolled into: a ping-pong over n points has 2 (n - 1), a loop has n (the last goes back to the first), and
    // fewer than two points have none (a platform with one waypoint, or none, does not move).
    static uint32_t SegmentCount(size_t waypointCount, bool pingPong);

    // The two ends of an unrolled segment (a ping-pong's second half runs backwards over the first). A segment past the end wraps.
    static void SegmentEnds(const std::vector<glm::vec3>& waypoints, bool pingPong, uint32_t segment, glm::vec3& from, glm::vec3& to);

    // Where a platform with this state is, in the parent frame.
    static glm::vec3 PositionAt(const std::vector<glm::vec3>& waypoints, bool pingPong, uint32_t segment, float along);

    // One tick's advance of the runtime fields: waits while pauseLeft, then moves speed * gameTick along the path, stopping at a waypoint that
    // has a pause (and arming it). A zero-length segment is passed over. Bounded: a path of nothing but coincident points ends the loop.
    static void Advance(MovingPlatformComponent& platform, float gameTick);
};

} // namespace Supersonic
