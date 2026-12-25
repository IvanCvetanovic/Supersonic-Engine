#pragma once

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

// The tick of the 3D camera rigs (HU18, core/CameraRig3D.hpp), run by one statement of the tick's `commands` step, after S16's 2D rig, while time passes: a held tick
// moves nothing. It reads the tick's recorded input and the world as the tick left it, and writes only rigs, the cameras they drive (with a root camera's transform
// position) and the two components that go with a driven camera. A registry with no rig is not touched.
class CameraRig3DSystem {
public:
    // For every camera a rig drives, in stable id order: the winner is the active rig with the highest priority (a tie goes to the lower stable id); it is stepped and it
    // writes the camera. Taking over from the one before it starts its blend.
    static void Update(entt::registry& registry, float dt);

    // The camera `rig` drives (its `camera` reference, else its own CameraComponent, else the primary camera), or null.
    static entt::entity CameraOf(const entt::registry& registry, entt::entity rig);
    // The rig that is driving `camera` now, or null.
    static entt::entity LiveRig(const entt::registry& registry, entt::entity camera);

    // Adds to the trauma of the rig driving `camera` (the one that would win when none drives it yet). False when there is no rig for it.
    static bool AddTrauma(entt::registry& registry, entt::entity camera, float amount);
    // The next tick puts the camera where the rig wants it at once, with no blend, damping or interpolation: after a teleport or a level change.
    static bool Cut(entt::registry& registry, entt::entity camera);
    // Sends an RTS rig's focus to `point` (held in its bounds by the next tick). False for any other rig.
    static bool Focus(entt::registry& registry, entt::entity rig, const glm::vec3& point);

    // After a Runtime checkpoint was restored: the basis of every driven camera, built with DetMath as the tick built it.
    static void RestoreCameras(entt::registry& registry);
};

} // namespace Supersonic
