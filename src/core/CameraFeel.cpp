#include "core/CameraFeel.hpp"

#include <algorithm>
#include <cmath>

#include "core/Activation.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/PlayerAim.hpp"
#include "core/SimulationClock.hpp"

namespace Supersonic {

namespace {

constexpr float kTwoPi = 6.28318548202514648f;
constexpr float kMaxFovKick = 90.0f;   // degrees

float lerp(float from, float to, float t) { return from + (to - from) * t; }

CameraFeelComponent* feelOf(entt::registry& registry, entt::entity camera) {
    return registry.valid(camera) ? registry.try_get<CameraFeelComponent>(camera) : nullptr;
}

} // namespace

void CameraFeelSystem::Step(entt::registry& registry, float dt) {
    if (!(dt > 0.0f)) return;
    const bool anyOff = Activation::Any(registry);
    const auto* clock = registry.ctx().find<SimulationClock>();

    for (auto [entity, feel] : registry.view<CameraFeelComponent>().each()) {
        if (anyOff && !Activation::IsActive(registry, entity)) continue;
        feel.trauma = CameraFollow::DecayTrauma(feel.trauma, feel.traumaDecay, dt);

        feel.previousFovKick = feel.fovKick;
        PlayerAim::SpringStep(feel.fovKick, feel.fovKickVelocity, feel.fovRecovery, dt);

        const float walked = std::isfinite(feel.walked) && feel.walked > 0.0f ? feel.walked : 0.0f;
        const float fade = feel.bobFade > 0.0f ? feel.bobFade * dt : 0.0f;
        feel.previousBobAmount = feel.bobAmount;
        feel.bobAmount = walked > 0.0f ? std::min(1.0f, feel.bobAmount + fade) : std::max(0.0f, feel.bobAmount - fade);
        feel.phaseStep = walked > 0.0f && feel.bobStride > 0.0f ? walked / feel.bobStride * kTwoPi : 0.0f;
        if (!std::isfinite(feel.phaseStep)) feel.phaseStep = 0.0f;
        feel.bobPhase = PlayerAim::WrapAngle(feel.bobPhase + feel.phaseStep);
        feel.walked = 0.0f;

        feel.stepped = true;
        feel.steppedTick = clock != nullptr ? clock->tick : 0u;
    }
}

bool CameraFeelSystem::AddTrauma(entt::registry& registry, entt::entity camera, float amount) {
    CameraFeelComponent* feel = feelOf(registry, camera);
    if (feel == nullptr || !std::isfinite(amount)) return false;
    feel->trauma = CameraFollow::AddTrauma(feel->trauma, amount);
    return true;
}

bool CameraFeelSystem::AddFovKick(entt::registry& registry, entt::entity camera, float degrees) {
    CameraFeelComponent* feel = feelOf(registry, camera);
    if (feel == nullptr || !std::isfinite(degrees)) return false;
    feel->fovKick = std::clamp(feel->fovKick + degrees, -kMaxFovKick, kMaxFovKick);
    return true;
}

bool CameraFeelSystem::Walk(entt::registry& registry, entt::entity camera, float distance) {
    CameraFeelComponent* feel = feelOf(registry, camera);
    if (feel == nullptr || !std::isfinite(distance)) return false;
    if (distance > 0.0f) feel->walked += distance;
    return true;
}

bool CameraFeelSystem::Present(const entt::registry& registry, entt::entity camera, CameraComponent& drawn, bool withShake) {
    if (!registry.valid(camera)) return false;
    const auto* feel = registry.try_get<const CameraFeelComponent>(camera);
    if (feel == nullptr) return false;

    // A frame between two ticks shows the way from what the last Step started with to where it ended, as the transforms do.
    const auto* clock = registry.ctx().find<SimulationClock>();
    const bool between = clock != nullptr && feel->stepped && feel->steppedTick == clock->tick;
    const float alpha = clock != nullptr ? std::clamp(clock->alpha, 0.0f, 1.0f) : 1.0f;
    const float fovKick = between ? lerp(feel->previousFovKick, feel->fovKick, alpha) : feel->fovKick;
    const float amount = between ? lerp(feel->previousBobAmount, feel->bobAmount, alpha) : feel->bobAmount;
    const float phase = between ? feel->bobPhase - (1.0f - alpha) * feel->phaseStep : feel->bobPhase;
    bool written = false;

    // THE BOB, before the shake turns `right`: side to side once a stride, up and down twice.
    if (amount > 0.0f) {
        const float side = feel->bobWidth * amount * DetMath::sin(phase);
        const float rise = feel->bobHeight * amount * DetMath::sin(2.0f * phase);
        if (std::isfinite(side) && std::isfinite(rise) && (side != 0.0f || rise != 0.0f)) {
            drawn.position += drawn.right * side + drawn.worldUp * rise;
            written = true;
        }
    }

    if (std::isfinite(fovKick) && fovKick != 0.0f) {
        drawn.fov = std::clamp(drawn.fov + fovKick, 1.0f, 179.0f);
        written = true;
    }

    // THE SHAKE: a turn about the camera's own up and right, at the time the frame is at (as the 2D rig's, core/CameraPresentation.cpp).
    if (withShake && feel->trauma > 0.0f && clock != nullptr) {
        const double t = (static_cast<double>(clock->tick) - 1.0 + static_cast<double>(clock->alpha)) * static_cast<double>(clock->fixedDelta);
        const glm::vec2 turn = CameraFollow::ShakeOffset(feel->shakeSeed, feel->trauma, feel->shakeMaxAngle, feel->shakeFrequency, t);
        if (turn.x != 0.0f || turn.y != 0.0f) {
            const glm::vec3 front = glm::normalize(drawn.front + drawn.right * turn.x + drawn.up * turn.y);
            const glm::vec3 right = glm::normalize(drawn.right - front * glm::dot(drawn.right, front));
            drawn.front = front;
            drawn.right = right;
            drawn.up = glm::cross(right, front);
            written = true;
        }
    }
    return written;
}

} // namespace Supersonic
