#pragma once

#include <entt/entt.hpp>

#include "core/StrategyCamera.hpp"

namespace Supersonic {

// The strategy camera (HS19, core/StrategyCamera.hpp) driven from the registry and Input, for a game's layer to call once a frame:
//
//     StrategyCameraSystem::Drive(registry, camera, m_state, m_settings, deltaTime);
//
// It writes the camera's CameraComponent and nothing else: not its transform (the state hash reads it) and no component of its own.
class StrategyCameraSystem {
public:
    // What this frame's controls ask: the named axes and actions, the wheel, the edge of the view and the drag of the ground. Only a press that starts over the game view
    // (ViewportInfo) turns or drags, and nothing of the pointer counts while the window is not focused or the pointer is locked.
    static StrategyCameraInput ReadInput(entt::registry& registry, const CameraComponent& camera, StrategyCameraState& state, const StrategyCameraSettings& settings);

    // One frame: on the first call the state takes the camera over (its angles, and the focus where its view meets the ground, so the picture does not jump), then the controls
    // are read, the state updated and the camera posed. False, and nothing written, for an entity with no camera and for a camera something else drives (a follow or rig
    // camera, or an interpolated one). Turn its fly camera off (flyControlsEnabled).
    static bool Drive(entt::registry& registry, entt::entity camera, StrategyCameraState& state, const StrategyCameraSettings& settings, float dt);
};

} // namespace Supersonic
