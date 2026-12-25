#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

// AGENTS THAT MOVE (card HS5). A unit is an entity with a transform and a NavAgentComponent: no collider and no rigid body, so the solver never
// sees it. NavAgentSystem moves it on the fixed tick, when a game calls Update from its layer's OnFixedUpdate (the `layers` step of the tick).
//
// Nothing here does anything, and nothing is created, for a registry with no NavAgentComponent.
namespace Supersonic {

// The largest size class (NavClearance, a radius in cells) a unit is given: a larger number is read as this one.
inline constexpr uint32_t kNavAgentMaxSizeClass = 64;

struct NavAgentComponent {
    // ---- authored: what a scene says, and a game may write ----
    float radius{0.4f};                   // metres: how much room a unit takes in an arriving crowd (it does not keep it off walls: sizeClass does)
    float maxSpeed{4.0f};                 // metres a second
    float maxAcceleration{16.0f};         // metres a second squared; 0 is no limit
    float maxTurnRate{12.5663706f};       // radians a second the heading turns; 0 is no limit
    float arriveRadius{0.25f};            // metres: within this of its goal a unit has arrived
    float stuckSeconds{1.5f};             // how long without progress before it gives up (or repaths); 0 is never
    uint32_t sizeClass{0};                // NavClearance class in cells, the walls it keeps off (NavAgentWorld::classes)
    bool faceHeading{true};               // write the heading into the transform's yaw
    bool followGround{true};              // on an XZ grid, stand on the highest heightfield terrain under it
    bool groupArrival{true};              // the arrival disc grows with the units already at the same goal point

    // ---- running state: not scene data (Stop, load and undo make it new), hashed, carried by a checkpoint ----
    enum class Goal : uint8_t { None, Direct, Path, Flow };
    enum class Status : uint8_t { Idle, Moving, Arrived, Stuck };
    struct State {
        glm::vec2 velocity{0.0f};        // in the plane, metres a second
        glm::vec2 heading{0.0f};         // the direction it faces, a unit vector; (0, 0) until it has one (the transform's yaw is read then)
        Goal goal{Goal::None};
        Status status{Status::Idle};
        glm::vec3 target{0.0f};          // where it was sent: MoveTo's and FlowTo's point, FollowPath's last waypoint
        std::vector<glm::vec3> path{};   // FollowPath's waypoints
        uint32_t cursor{0};              // the waypoint it is heading for
        uint32_t windowTicks{0};         // ticks into the stuck window
        glm::vec2 windowStart{0.0f};     // where it was when the window opened
        float windowRemaining{0.0f};     // the way it had left then
        uint32_t repaths{0};             // times a stuck path unit has asked for a new route
    };
    State state{};
};

} // namespace Supersonic
