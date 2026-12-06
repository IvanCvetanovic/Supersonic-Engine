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
// per-frame cache one step stale). The entity should start at waypoint 0: the first tick moves it onto the path.
class MovingPlatformSystem {
public:
    static void Update(entt::registry& registry, float gameTick);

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
