#include "core/PlayerAim.hpp"

#include <algorithm>
#include <cmath>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/RandomService.hpp"

namespace Supersonic::PlayerAim {

namespace {

constexpr float kPi = 3.14159274101257324f;
constexpr float kTwoPi = 6.28318548202514648f;
constexpr float kInverseE = 0.36787945032119751f;   // the float nearest 1/e
constexpr float kDefaultPitchLimit = 1.5533431f;    // 89 degrees

// Explicit sums and one division, so that the bits are the same everywhere (tools/aim_ref.py writes it out the same way).
glm::vec3 normalised(const glm::vec3& v, const glm::vec3& fallback) {
    const float length2 = v.x * v.x + v.y * v.y + v.z * v.z;
    if (!(length2 > 0.0f) || !std::isfinite(length2)) return fallback;
    const float inverse = 1.0f / std::sqrt(length2);
    return glm::vec3(v.x * inverse, v.y * inverse, v.z * inverse);
}

} // namespace

float WrapAngle(float radians) {
    if (!std::isfinite(radians)) return 0.0f;
    if (radians >= -kPi && radians < kPi) return radians;
    float turned = std::fmod(radians + kPi, kTwoPi);   // fmod is exact, so this is the same everywhere
    if (turned < 0.0f) turned += kTwoPi;
    const float wrapped = turned - kPi;
    return wrapped < kPi ? wrapped : -kPi;              // a turned value one ulp short of a full turn rounds up to pi
}

float PitchLimit(float requested) {
    if (!std::isfinite(requested)) return kDefaultPitchLimit;
    return std::clamp(requested, 0.0f, kMaxPitch);
}

void SpringStep(float& value, float& velocity, float omega, float dt) {
    if (!std::isfinite(value) || !std::isfinite(velocity)) {
        value = 0.0f;
        velocity = 0.0f;
        return;
    }
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    if (!(omega > 0.0f) || !std::isfinite(omega)) omega = 0.0f;
    const float decay = DetMath::pow(kInverseE, omega * dt);
    const float temp = (velocity + omega * value) * dt;
    const float nextVelocity = (velocity - omega * temp) * decay;
    const float nextValue = (value + temp) * decay;
    // A spring too stiff for a float (an omega of a scene file or a script, large past any use) overflows before the decay of zero takes it, and
    // -inf times zero is a NaN that would stay in hashed state. Such a spring is at rest.
    if (!std::isfinite(nextValue) || !std::isfinite(nextVelocity)) {
        value = 0.0f;
        velocity = 0.0f;
        return;
    }
    // Exactly zero once it is too small to see, so that no denormal is left for one machine to flush and another to keep.
    if (std::fabs(nextValue) < 1e-6f && std::fabs(nextVelocity) < 1e-5f) {
        value = 0.0f;
        velocity = 0.0f;
        return;
    }
    value = nextValue;
    velocity = nextVelocity;
}

glm::vec3 Forward(float yaw, float pitch) {
    if (!std::isfinite(yaw)) yaw = 0.0f;
    if (!std::isfinite(pitch)) pitch = 0.0f;
    float sinYaw = 0.0f, cosYaw = 1.0f, sinPitch = 0.0f, cosPitch = 1.0f;
    DetMath::sincos(yaw, sinYaw, cosYaw);
    DetMath::sincos(pitch, sinPitch, cosPitch);
    return normalised(glm::vec3(cosYaw * cosPitch, sinPitch, sinYaw * cosPitch), glm::vec3(0.0f, 0.0f, -1.0f));
}

glm::vec3 SpreadCone(const glm::vec3& forward, float halfAngle, float u1, float u2) {
    if (!(halfAngle > 0.0f)) return forward;
    halfAngle = std::min(halfAngle, kPi);
    // Uniform over the cap: the height 1 - cos is uniform from 0 to 2 sin^2(half/2), written so that a small angle keeps its bits.
    const float half = DetMath::sin(halfAngle * 0.5f);
    const float k = u1 * (2.0f * half * half);
    const float cosTheta = 1.0f - k;
    const float sinTheta = std::sqrt(k * (2.0f - k));
    float sinPhi = 0.0f, cosPhi = 1.0f;
    DetMath::sincos(kTwoPi * u2, sinPhi, cosPhi);
    glm::vec3 right(-forward.z, 0.0f, forward.x);   // forward x +Y
    const float length2 = right.x * right.x + right.z * right.z;
    if (!(length2 > 1e-12f)) {
        right = glm::vec3(1.0f, 0.0f, 0.0f);
    } else {
        const float inverse = 1.0f / std::sqrt(length2);
        right = glm::vec3(right.x * inverse, 0.0f, right.z * inverse);
    }
    const glm::vec3 up(right.y * forward.z - right.z * forward.y, right.z * forward.x - right.x * forward.z,
                       right.x * forward.y - right.y * forward.x);
    glm::vec3 out(0.0f);
    for (int i = 0; i < 3; ++i) {
        const float side = right[i] * cosPhi + up[i] * sinPhi;
        out[i] = forward[i] * cosTheta + side * sinTheta;
    }
    return normalised(out, forward);
}

} // namespace Supersonic::PlayerAim

namespace Supersonic {

namespace {

constexpr float kDegreesPerRadian = 57.2957795130823208768f;

// The aim plus the recoil offset, the pitch inside the aim's own limit: what a shot goes along and what the camera shows.
void combined(const PlayerAimComponent& aim, const RecoilComponent* recoil, float& yaw, float& pitch) {
    yaw = aim.yaw + (recoil != nullptr ? recoil->yaw : 0.0f);
    const float limit = PlayerAim::PitchLimit(aim.pitchLimit);
    pitch = glm::clamp(aim.pitch + (recoil != nullptr ? recoil->pitch : 0.0f), -limit, limit);
}

} // namespace

PlayerAimComponent& PlayerAimSystem::Attach(entt::registry& registry, entt::entity entity) {
    if (auto* aim = registry.try_get<PlayerAimComponent>(entity)) return *aim;
    auto& aim = registry.emplace<PlayerAimComponent>(entity);
    if (const auto* camera = registry.try_get<CameraComponent>(entity)) {
        aim.yaw = PlayerAim::WrapAngle(camera->yaw / kDegreesPerRadian);
        aim.pitch = camera->pitch / kDegreesPerRadian;
        Look(aim, 0.0f, 0.0f);   // the pitch limit
    }
    return aim;
}

void PlayerAimSystem::Update(entt::registry& registry, float dt) {
    const glm::vec2 mouse = Input::TickMouseDelta();
    const float lookX = Input::GetAxis("LookX");
    const float lookY = Input::GetAxis("LookY");
    const bool anyOff = Activation::Any(registry);

    for (auto [entity, aim] : registry.view<PlayerAimComponent>().each()) {
        if (anyOff && !Activation::IsActive(registry, entity)) continue;
        float right = 0.0f;
        float up = 0.0f;
        if (aim.readsInput) {
            // The mouse is a movement (pixels, whatever the tick's length); a stick is a rate (radians a second). Screen y grows downwards.
            const float stick = dt > 0.0f ? aim.stickRate * dt : 0.0f;
            right = mouse.x * aim.mouseSensitivity + lookX * stick;
            up = -mouse.y * aim.mouseSensitivity + lookY * stick;
            if (aim.invertPitch) up = -up;
        }
        Look(aim, right, up);

        if (auto* recoil = registry.try_get<RecoilComponent>(entity); recoil != nullptr && dt > 0.0f) {
            PlayerAim::SpringStep(recoil->pitch, recoil->pitchVelocity, recoil->recovery, dt);
            PlayerAim::SpringStep(recoil->yaw, recoil->yawVelocity, recoil->recovery, dt);
            if (recoil->quietTicks < recoil->resetTicks) ++recoil->quietTicks;
            if (recoil->quietTicks >= recoil->resetTicks) recoil->shots = 0;
        }
        MirrorCamera(registry, entity);
    }
}

void PlayerAimSystem::Look(PlayerAimComponent& aim, float yawRight, float pitchUp) {
    if (std::isfinite(yawRight)) aim.yaw = PlayerAim::WrapAngle(aim.yaw + yawRight);
    if (std::isfinite(pitchUp)) aim.pitch += pitchUp;
    if (!std::isfinite(aim.pitch)) aim.pitch = 0.0f;
    const float limit = PlayerAim::PitchLimit(aim.pitchLimit);
    aim.pitch = glm::clamp(aim.pitch, -limit, limit);
}

bool PlayerAimSystem::Kick(entt::registry& registry, entt::entity entity, float pitchUp, float yawRight) {
    if (!registry.valid(entity) || !registry.all_of<PlayerAimComponent, RecoilComponent>(entity)) return false;
    auto& recoil = registry.get<RecoilComponent>(entity);
    // Half a turn is past any recoil there is, and keeps a sum of kicks from ever becoming a number a checkpoint refuses.
    if (std::isfinite(pitchUp)) recoil.pitch = glm::clamp(recoil.pitch + pitchUp, -PlayerAim::kPi, PlayerAim::kPi);
    if (std::isfinite(yawRight)) recoil.yaw = glm::clamp(recoil.yaw + yawRight, -PlayerAim::kPi, PlayerAim::kPi);
    ++recoil.shots;
    recoil.quietTicks = 0;
    MirrorCamera(registry, entity);
    return true;
}

bool PlayerAimSystem::Fire(entt::registry& registry, entt::entity entity, float scale) {
    if (!registry.valid(entity) || !std::isfinite(scale)) return false;
    const auto* recoil = registry.try_get<RecoilComponent>(entity);
    if (recoil == nullptr || recoil->pattern.empty()) return false;
    const glm::vec2 kick = recoil->pattern[std::min<std::size_t>(recoil->shots, recoil->pattern.size() - 1)] * scale;
    return Kick(registry, entity, kick.y, kick.x);
}

bool PlayerAimSystem::Direction(const entt::registry& registry, entt::entity entity, glm::vec3& out) {
    if (!registry.valid(entity)) return false;
    const auto* aim = registry.try_get<PlayerAimComponent>(entity);
    if (aim == nullptr) return false;
    float yaw = 0.0f;
    float pitch = 0.0f;
    combined(*aim, registry.try_get<RecoilComponent>(entity), yaw, pitch);
    out = PlayerAim::Forward(yaw, pitch);
    return true;
}

bool PlayerAimSystem::Spread(entt::registry& registry, entt::entity entity, float halfAngle, glm::vec3& out) {
    glm::vec3 forward(0.0f);
    if (!Direction(registry, entity, forward)) return false;
    EntityIds::AssignIfInUse(registry, entity);
    RandomStream& stream = RandomService::Get(registry).Stream("aim.spread", RandomService::EntitySalt(registry, entity));
    const float u1 = stream.Unit();
    const float u2 = stream.Unit();
    out = PlayerAim::SpreadCone(forward, halfAngle, u1, u2);
    return true;
}

void PlayerAimSystem::RestoreCamera(entt::registry& registry, entt::entity entity) {
    if (!registry.valid(entity)) return;
    const auto* aim = registry.try_get<PlayerAimComponent>(entity);
    const auto* camera = registry.try_get<CameraComponent>(entity);
    if (aim == nullptr || camera == nullptr) return;
    float yaw = 0.0f;
    float pitch = 0.0f;
    combined(*aim, registry.try_get<RecoilComponent>(entity), yaw, pitch);
    if (camera->yaw != yaw * kDegreesPerRadian || camera->pitch != pitch * kDegreesPerRadian) return;
    MirrorCamera(registry, entity);
}

void PlayerAimSystem::MirrorCamera(entt::registry& registry, entt::entity entity) {
    if (!registry.valid(entity)) return;
    const auto* aim = registry.try_get<PlayerAimComponent>(entity);
    auto* camera = registry.try_get<CameraComponent>(entity);
    if (aim == nullptr || camera == nullptr || !aim->driveCamera) return;
    float yaw = 0.0f;
    float pitch = 0.0f;
    combined(*aim, registry.try_get<RecoilComponent>(entity), yaw, pitch);
    camera->yaw = yaw * kDegreesPerRadian;
    camera->pitch = pitch * kDegreesPerRadian;
    // Not CameraComponent::updateCameraVectors: that is libm, and a game may aim through these.
    camera->front = PlayerAim::Forward(yaw, pitch);
    camera->right = glm::normalize(glm::cross(camera->front, camera->worldUp));
    camera->up = glm::normalize(glm::cross(camera->right, camera->front));
}

} // namespace Supersonic
