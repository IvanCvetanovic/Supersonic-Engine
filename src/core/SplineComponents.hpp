#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "core/ComponentFields.hpp"   // EntityRef
#include "core/Spline.hpp"

namespace Supersonic {

// A CURVE IN THE SCENE (HU8, core/Spline.hpp): a rail, a patrol route, a camera path. The points are in the entity's LOCAL frame, so moving, turning or scaling the entity
// moves the whole curve; the layout of the list is the type's (Spline.hpp). Nothing draws it in a game: the editor's Path tool (P) does.
struct SplineComponent {
    SplineType type{SplineType::CatmullRom};
    bool closed{false};
    std::vector<glm::vec3> points;
};

// What a follower does at the end of its path.
enum class PathMode : uint8_t { Once = 0, Loop = 1, PingPong = 2 };

// Whether it turns toward where it is going: not at all, about Y (local +Z along the travel: a 3D unit), or about Z (local +X: a 2D sprite).
enum class PathFacing : uint8_t { None = 0, Yaw = 1, Angle2D = 2 };

// MOVES ITS ENTITY ALONG A PATH (HU8, core/PathFollowerSystem.hpp), a tick at a time. The path is `route` when that is not empty; else the SplineComponent of the entity
// `spline` names; else the parent's SplineComponent. Never its own.
struct PathFollowerComponent {
    EntityRef spline{};
    // World units a second along the path; negative goes backwards, zero holds still.
    float speed{2.0f};
    PathMode mode{PathMode::Once};
    PathFacing facing{PathFacing::None};

    // STATE, written by the system, hashed and written to the scene (so `distance` doubles as an authored start offset, and a save brings a walking unit back where it was).
    // `distance` is how far along the path it is; `backwards` the second half of a ping-pong; `finished` says a Once follower is at the end it heads for.
    float distance{0.0f};
    bool backwards{false};
    bool finished{false};

    // A route in WORLD space (PathFollowerSystem::FollowRoute, for a path a game computed: navigation's waypoints).
    std::vector<glm::vec3> route;
};

} // namespace Supersonic
