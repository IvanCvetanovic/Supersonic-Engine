#include "core/PlayerAim.hpp"

#include <algorithm>
#include <cmath>

#include "core/DetMath.hpp"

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
