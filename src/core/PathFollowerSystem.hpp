#pragma once

#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/SplineComponents.hpp"

namespace Supersonic {

// The tick's half of PathFollowerComponent (HU8). One call a tick, from the driver's `physics` step, after the moving platforms: it moves every follower along its
// path by speed * gameTick, so hit-stop and time scale slow it and a held tick stops it.
class PathFollowerSystem {
public:
    // Where one step leaves a follower, as pure arithmetic over a path of `length` (tools/spline_ref.py transcribes it). `jumped` is a Loop that crossed the seam of an
    // open path: a teleport, not a walk.
    struct Step {
        float distance{0.0f};
        bool backwards{false};
        bool finished{false};
        bool jumped{false};
    };
    static Step Advance(PathMode mode, float distance, bool backwards, float speed, float dt, float length, bool closedPath);

    // Two passes, so the order followers are visited in does not matter. A kinematic body is moved by PhysicsSystem::MoveKinematic (so a rider is carried), a static or
    // plain entity by writing its Transform, a dynamic body not at all. An entity that also has a NavAgentComponent is this system's while it has a path:
    // NavAgentSystem leaves it alone.
    static void Update(entt::registry& registry, float gameTick);

    // The SplineComponent of `source` carried into the world by its current matrix (a Hermite tangent by the linear part alone). Empty when it has none.
    static SplinePath SplineInWorld(const entt::registry& registry, entt::entity source);

    // The path a follower walks, in world space: its route, else its spline's, else its parent's. Empty when it has none.
    static SplinePath PathOf(const entt::registry& registry, entt::entity follower);

    struct RouteOptions {
        PathMode mode{PathMode::Once};
        PathFacing facing{PathFacing::None};
        // Added to every route point (a unit's half height above the floor of its cells).
        glm::vec3 offset{0.0f};
        // Walk from where the entity is now: its position is put before the first point.
        bool fromEntity{true};
    };
    // Gives `entity` a route of world points (NavRoute::waypoints, for one) and starts it at distance 0, adding the component if it has none and forgetting its spline.
    // False, and nothing changes, when the entity has no Transform or the points are empty or not finite.
    static bool FollowRoute(entt::registry& registry, entt::entity entity, const std::vector<glm::vec3>& points, float speed, const RouteOptions& options);
    static bool FollowRoute(entt::registry& registry, entt::entity entity, const std::vector<glm::vec3>& points, float speed);
};

} // namespace Supersonic
