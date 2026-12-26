#include "core/CameraRig3D.hpp"

#include <cmath>

#include "core/DetMath.hpp"
#include "core/Easing.hpp"
#include "core/PlayerAim.hpp"

namespace Supersonic::CameraRig3D {

namespace {

// The same float glm::radians multiplies by, so that a camera's degrees and PlayerAim's radians give the same bits.
constexpr float kRadiansPerDegree = 0.017453292519943295f;
constexpr float kDegreesPerRadian = 57.29577951308232f;

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// `v` to length 1, or `otherwise` when it has none (a camera looking straight along its up has no right).
glm::vec3 unit(const glm::vec3& v, const glm::vec3& otherwise) {
    const float length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (!(length > 1e-6f) || !std::isfinite(length)) return otherwise;
    return glm::vec3(v.x / length, v.y / length, v.z / length);
}

float clampAxis(float value, float low, float high) {
    if (!(std::isfinite(low) && std::isfinite(high) && low <= high)) return value;
    return value < low ? low : (value > high ? high : value);
}

} // namespace

glm::vec3 Forward(float yawDegrees, float pitchDegrees) {
    return PlayerAim::Forward(yawDegrees * kRadiansPerDegree, pitchDegrees * kRadiansPerDegree);
}

void SetBasis(CameraComponent& camera) {
    camera.front = Forward(camera.yaw, camera.pitch);
    // Looking straight along the up there is no cross to take: the yaw's own right is the one the basis tends to, so nothing turns at the pole.
    const glm::vec3 level = unit(glm::cross(Forward(camera.yaw, 0.0f), camera.worldUp), glm::vec3(1.0f, 0.0f, 0.0f));
    camera.right = unit(glm::cross(camera.front, camera.worldUp), level);
    camera.up = unit(glm::cross(camera.right, camera.front), glm::vec3(0.0f, 1.0f, 0.0f));
}

bool LookAngles(const glm::vec3& from, const glm::vec3& to, float& yawDegrees, float& pitchDegrees) {
    const glm::vec3 d = to - from;
    if (!finite(d)) return false;
    const float horizontal = std::sqrt(d.x * d.x + d.z * d.z);
    if (!std::isfinite(horizontal) || (!(horizontal > 1e-6f) && !(std::fabs(d.y) > 1e-6f))) return false;
    // Straight up or down has no yaw: the one there was is kept.
    if (horizontal > 1e-6f) yawDegrees = DetMath::atan2(d.z, d.x) * kDegreesPerRadian;
    pitchDegrees = DetMath::atan2(d.y, horizontal) * kDegreesPerRadian;
    return true;
}

float ShortestDegrees(float from, float to) {
    float turn = std::fmod(to - from, 360.0f);   // exact in IEEE arithmetic
    if (turn > 180.0f) turn -= 360.0f;
    if (turn <= -180.0f) turn += 360.0f;
    return std::isfinite(turn) ? turn : 0.0f;
}

float BlendWeight(uint32_t done, uint32_t ticks, uint32_t ease) {
    if (ticks == 0 || done >= ticks) return 1.0f;
    if (done == 0) return 0.0f;
    return Easing::Evaluate(ease, static_cast<float>(done) / static_cast<float>(ticks));
}

float ContinueTurn(float from, float to, float previousTurn) {
    const float turn = previousTurn + ShortestDegrees(from + previousTurn, to);
    return std::isfinite(turn) ? turn : 0.0f;
}

CameraRigPose Blend(const CameraRigPose& from, const CameraRigPose& to, float weight) {
    return Blend(from, to, weight, ShortestDegrees(from.yaw, to.yaw));
}

CameraRigPose Blend(const CameraRigPose& from, const CameraRigPose& to, float weight, float yawTurn) {
    if (!(weight > 0.0f)) return from;
    if (weight >= 1.0f) return to;
    CameraRigPose out;
    out.position = from.position + (to.position - from.position) * weight;
    out.yaw = from.yaw + yawTurn * weight;
    out.pitch = from.pitch + (to.pitch - from.pitch) * weight;
    out.fov = from.fov + (to.fov - from.fov) * weight;
    out.orthoHeight = from.orthoHeight + (to.orthoHeight - from.orthoHeight) * weight;
    return out;
}

glm::vec2 EdgePan(const glm::vec2& pointer, const glm::vec2& size, float margin) {
    glm::vec2 pan(0.0f);
    if (!(margin > 0.0f) || !(size.x > 0.0f) || !(size.y > 0.0f)) return pan;
    if (!(pointer.x >= 0.0f && pointer.x < size.x && pointer.y >= 0.0f && pointer.y < size.y)) return pan;
    if (pointer.x < margin) pan.x = -1.0f;
    else if (pointer.x >= size.x - margin) pan.x = 1.0f;
    if (pointer.y < margin) pan.y = 1.0f;   // the screen's top is ahead
    else if (pointer.y >= size.y - margin) pan.y = -1.0f;
    return pan;
}

glm::vec3 GroundPan(float yawDegrees, const glm::vec2& pan) {
    float sine = 0.0f, cosine = 1.0f;
    DetMath::sincos(glm::radians(yawDegrees), sine, cosine);
    return glm::vec3(cosine, 0.0f, sine) * pan.y + glm::vec3(-sine, 0.0f, cosine) * pan.x;
}

glm::vec3 ClampFocus(const glm::vec3& focus, const glm::vec2& boundsMin, const glm::vec2& boundsMax) {
    return glm::vec3(clampAxis(focus.x, boundsMin.x, boundsMax.x), focus.y, clampAxis(focus.z, boundsMin.y, boundsMax.y));
}

} // namespace Supersonic::CameraRig3D
