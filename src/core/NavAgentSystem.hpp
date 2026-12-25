#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"

// AGENTS THAT MOVE (card HS5). A unit is an entity with a transform and a NavAgentComponent: no collider and no rigid body, so the solver never
// sees it. NavAgentSystem moves it on the fixed tick, when a game calls Update from its layer's OnFixedUpdate (the `layers` step of the tick).
//
// A UNIT MOVES IN THE PLANE OF THE GRID it is given (NavBounds::Plane): x and z on an XZ ground, x and y on an XY one, yaw only (rotation.y with
// +Z forward on XZ, rotation.z with +X forward on XY). Every tick it turns and speeds up within its limits, never takes its middle into a wall of
// the grid or off the grid, slides along a wall it meets, and on an XZ grid stands on the terrain under it. It never takes its middle into a
// blocked cell of its class's map (the margin that size keeps off walls) either, unless it already stands in one (spawned beside a wall, or a
// building stamped on or next to it), which it walks out of before going on with its order: by the grid's nearest open cell from inside a
// wall, by the nearest cell open to its class from the margin (searched 16 cells each way). Units are moved in stable-id order, each reading
// the start of the tick. A unit that is inactive, has a parent or has a dynamic rigid body is not moved.
//
// NOR IS ONE ITS PATH FOLLOWER MOVES (core/PathFollowerSystem.hpp): while the entity has a PathFollowerComponent with a path, finished or not, the
// follower owns its place. The unit is left alone, its order and state untouched, and is not in the crowd; a warning says so once while an order
// waits. When the follower is removed or has no path, the unit carries the order out from where it is.
//
// DETERMINISTIC (+ - * / sqrt and core/DetMath), and every rule is in seconds, so 20 Hz and 60 Hz behave alike.
//
// Nothing here does anything, and nothing is created, for a registry with no NavAgentComponent.
namespace Supersonic {

class CrowdStore;

class FlowFieldCache;

// The largest size class (NavClearance, a radius in cells) a unit is given: a larger number is read as this one.
inline constexpr uint32_t kNavAgentMaxSizeClass = 64;

struct NavAgentComponent {
    // ---- authored: what a scene says, and a game may write ----
    float radius{0.4f};                   // metres: how much room a unit takes in an arriving crowd (it does not keep it off walls: sizeClass does)
    float maxSpeed{4.0f};                 // metres a second
    float maxAcceleration{16.0f};         // metres a second squared; 0 is no limit
    float maxTurnRate{12.5663706f};       // radians a second the heading turns; 0 is no limit
    float arriveRadius{0.25f};            // metres: within this of its goal a unit has arrived
    float stuckSeconds{1.5f};             // how long without progress before it gives up (or repaths); 0 is never. A unit that turns or
                                          // speeds up slowly is given that time on top (a half turn, a reversal at full speed)
    uint32_t sizeClass{0};                // NavClearance class in cells, the walls it keeps off (NavAgentWorld::classes)
    bool faceHeading{true};               // write the heading into the transform's yaw
    bool followGround{true};              // on an XZ grid, stand on the highest heightfield terrain under it
    bool groupArrival{true};              // the arrival disc grows with the units already at the same goal point

    // ---- running state: not scene data (Stop, load and undo make it new), hashed, carried by a checkpoint ----
    // A restored FlowTo continues bit for bit only when the game has cleared its FlowFieldCache (which is not saved) and built the fields again
    // before the first tick; otherwise its units wait a tick or more for them.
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

// What the game's world is to the units it moves: where the grid is, its walls, the maps of the larger size classes, the flow fields and the crowd.
// Values and pointers the game owns. A null grid means no walls; null classes mean every unit is a point to the walls; with null flows (or no grid)
// a FlowTo unit gives up; with a null crowd units walk through each other.
//
// WITH A CROWD (card HS6, core/CrowdAvoidance.hpp) each unit's wanted velocity is changed before its acceleration and turn limits so that it keeps
// out of the others' way: every unit this system moves is in the store, at its radius and top speed, against the walls of its size class. A unit that
// wants no velocity (idle, arrived, stuck or waiting) and is given one makes way without turning. The store holds nothing between ticks that is not
// taken from the components; its settings are the game's.
struct NavAgentWorld {
    NavBounds bounds{};
    const NavGrid* grid{nullptr};
    NavClearance* classes{nullptr};
    FlowFieldCache* flows{nullptr};   // the game calls its Step after Update, once a tick
    CrowdStore* crowd{nullptr};
};

namespace NavAgentSystem {

// Orders. Each returns false, and changes nothing, for an entity with no NavAgentComponent or a point that is not finite. A new order keeps the
// unit's velocity and heading: it turns from them.

// Straight there, braking to a stop on it (a direct seek: walls are slid along, not gone round; give a path or a field to go round them).
bool MoveTo(entt::registry& registry, entt::entity entity, const glm::vec3& point);
// Along a list of places, braking to a stop on the last (NavSystem::FindRoute's waypoints are one). False for an empty list too.
bool FollowPath(entt::registry& registry, entt::entity entity, std::span<const glm::vec3> waypoints);
// Down a flow field to the point, the field of the whole crowd that is sent there (NavAgentWorld::flows, one request a tick for a goal cell and
// size class). A goal inside a wall goes to the nearest open cell. The unit waits while its field is being built.
bool FlowTo(entt::registry& registry, entt::entity entity, const glm::vec3& point);
// No goal any more: the unit brakes to a stop.
bool Stop(entt::registry& registry, entt::entity entity);

// A MoveTo for a point that moves: a unit already going straight to a point only has the point moved, and keeps its stuck window, so that one
// pushing at a wall gives up although its goal is renewed every tick. Anything else is MoveTo. What a formation hands its members (core/Formations.hpp).
bool Retarget(entt::registry& registry, entt::entity entity, const glm::vec3& point);

// Whether Update can walk the unit for its orders: a switched-on agent with a place and a speed, not a child of another, not a dynamic body and not moved
// by a path follower.
bool CanWalk(const entt::registry& registry, entt::entity entity);

// How near its goal point `agent` counts as arrived when `there` units are gathered at that point: its arriveRadius, wider with groupArrival by the room
// that many take. What Update uses, for a caller that moves a crowd on from a point before Update can count them there (core/OrderSystem.hpp).
float ArrivalRadius(const NavAgentComponent& agent, uint32_t there);

// Whether the straight walk from `from` to `to` (positions in the plane) enters only open cells of `map` and squeezes between no two walls, as a
// unit moves; the cell it starts in is not asked, and off the grid nothing is in the way.
bool Walkable(const NavBounds& bounds, const NavCostMap& map, const glm::vec2& from, const glm::vec2& to);

// One tick of every unit that has a transform. Call it from a layer's OnFixedUpdate with the tick's dt. Does nothing for a dt that is not a
// positive finite number.
void Update(entt::registry& registry, const NavAgentWorld& world, float dt);

// The highest upright heightfield terrain (not a trigger, active) under (x, z), placed as the nav stamp places it. False where there is none.
bool GroundHeight(entt::registry& registry, float x, float z, float& outHeight);

} // namespace NavAgentSystem

} // namespace Supersonic
