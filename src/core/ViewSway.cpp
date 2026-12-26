#include "core/ViewSway.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "core/CameraViews.hpp"
#include "core/PlayerAim.hpp"

namespace Supersonic::ViewSway {

namespace {

// The yaw (right positive, 0 along -Z) and the pitch (up positive) a view looks along. Presentation, so the C library's functions are enough.
glm::vec2 lookOf(const glm::vec3& front) {
    return glm::vec2(std::atan2(front.x, -front.z), std::asin(glm::clamp(front.y, -1.0f, 1.0f)));
}

// One part of the lag: `behind` added, held to the limit, then sprung back. At rest it is exactly zero, so that a still view is drawn bit for bit as without a sway.
void settle(float& value, float& velocity, float behind, float limit, float recovery, float dt) {
    value = glm::clamp(value + behind, -limit, limit);
    PlayerAim::SpringStep(value, velocity, recovery, dt);
    value = glm::clamp(value, -limit, limit);
    if (std::fabs(value) < 1e-6f && std::fabs(velocity) < 1e-5f) {
        value = 0.0f;
        velocity = 0.0f;
    }
}

void step(ViewSwayComponent& sway, const CameraComponent& view, float dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    const glm::vec2 look = lookOf(view.front);
    const glm::vec2 turn(PlayerAim::WrapAngle(look.x - sway.lastLook.x), look.y - sway.lastLook.y);
    const glm::vec3 moved = view.position - sway.lastPosition;
    const bool first = !sway.seen;
    sway.lastLook = look;
    sway.lastPosition = view.position;
    sway.seen = true;
    // Written with `<=` so that a number that is not finite is a cut too.
    const bool follows = std::fabs(turn.x) <= kCutAngle && std::fabs(turn.y) <= kCutAngle && glm::length(moved) <= kCutDistance;
    if (first || !follows) {
        sway.angle = sway.angleVelocity = glm::vec2(0.0f);
        sway.offset = sway.offsetVelocity = glm::vec3(0.0f);
        return;
    }
    const float maxAngle = std::max(sway.maxAngle, 0.0f);
    const float maxOffset = std::max(sway.maxOffset, 0.0f);
    for (int axis = 0; axis < 2; ++axis) settle(sway.angle[axis], sway.angleVelocity[axis], turn[axis] * sway.lookLag, maxAngle, sway.recovery, dt);
    const glm::vec3 local(glm::dot(moved, view.right), glm::dot(moved, view.up), glm::dot(moved, view.front));
    for (int axis = 0; axis < 3; ++axis) settle(sway.offset[axis], sway.offsetVelocity[axis], local[axis] * sway.moveLag, maxOffset, sway.recovery, dt);
}

// Turns and moves a composed view by the sway: right about the view's own up, then up about its own right. A part that is zero writes nothing.
void apply(const ViewSwayComponent& sway, CameraComponent& view) {
    if (sway.offset != glm::vec3(0.0f)) view.position += view.right * sway.offset.x + view.up * sway.offset.y + view.front * sway.offset.z;
    if (sway.angle.x != 0.0f) {
        const float c = std::cos(sway.angle.x), s = std::sin(sway.angle.x);
        const glm::vec3 front = view.front * c + view.right * s;
        view.right = view.right * c - view.front * s;
        view.front = front;
    }
    if (sway.angle.y != 0.0f) {
        const float c = std::cos(sway.angle.y), s = std::sin(sway.angle.y);
        const glm::vec3 front = view.front * c + view.up * s;
        view.up = view.up * c - view.front * s;
        view.front = front;
    }
}

} // namespace

void PresentOverlays(entt::registry& registry, entt::entity main, const CameraComponent& presentedMain, float dt, std::vector<CameraComponent>& views) {
    if (registry.storage<ViewSwayComponent>().empty()) return;
    // The order ComposeOverlays made `views` in.
    const std::vector<entt::entity> overlays = CameraViews::Overlays(registry, main);
    for (std::size_t i = 0; i < overlays.size() && i < views.size(); ++i) {
        auto* sway = registry.try_get<ViewSwayComponent>(overlays[i]);
        if (sway == nullptr) continue;
        step(*sway, presentedMain, dt);
        apply(*sway, views[i]);
    }
}

} // namespace Supersonic::ViewSway
