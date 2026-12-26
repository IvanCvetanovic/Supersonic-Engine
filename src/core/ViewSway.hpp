#pragma once

// VIEW-MODEL SWAY (HP10): the held weapon falls a little behind the turn and the step of the view, and catches up.
//
// A view model is drawn by an overlay camera (HP2, core/CameraViews.hpp) from the main camera's pose. A ViewSwayComponent on that OVERLAY camera's entity turns and moves the overlay's
// drawn view a little behind the main one, so whatever that view draws (the hands, the weapon) lags on the screen and springs back. PRESENTATION only: it is read and stepped once a frame
// while playing, over the frame's world delta, by what draws; nothing of it is hashed, checkpointed or replayed, no entity moves and no aim reads it. An overlay camera without the component
// is drawn bit for bit as before.

#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"

namespace Supersonic {

struct ViewSwayComponent {
    float lookLag{0.5f};        // the share of each turn of the view the sway falls behind by (0: none)
    float moveLag{0.3f};        // the share of each step, metres for metres
    float maxAngle{0.08f};      // radians, to each side and up and down
    float maxOffset{0.04f};     // metres, along each of the view's right, up and forward
    float recovery{12.0f};      // the critically damped spring back, 1/s; 0 keeps the lag
    // ---- Running (presentation: not saved, not hashed) ---------------------------------------------------------------
    glm::vec2 angle{0.0f};      // radians behind: right and up positive (the view turned that much past the main one)
    glm::vec2 angleVelocity{0.0f};
    glm::vec3 offset{0.0f};     // metres behind, along right, up and forward
    glm::vec3 offsetVelocity{0.0f};
    glm::vec3 lastPosition{0.0f};
    glm::vec2 lastLook{0.0f};   // yaw and pitch of the main view at the last step
    bool seen{false};
};

namespace ViewSway {

// A turn or a step bigger than these in one frame is a cut (a teleport, a level change, a respawn): the sway starts again at nothing.
inline constexpr float kCutAngle = 1.5f;      // radians
inline constexpr float kCutDistance = 2.0f;   // metres

// Every overlay of `main` with the component, `views` as CameraViews::ComposeOverlays(registry, main, presentedMain) made them: steps its sway by the change of `presentedMain` since the
// last call over `dt` seconds (0 or less moves nothing) and draws it onto its view. Call once a frame.
void PresentOverlays(entt::registry& registry, entt::entity main, const CameraComponent& presentedMain, float dt, std::vector<CameraComponent>& views);

} // namespace ViewSway

} // namespace Supersonic
