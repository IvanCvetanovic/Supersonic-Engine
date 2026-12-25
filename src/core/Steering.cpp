#include "core/Steering.hpp"

#include <algorithm>
#include <cmath>

#include "core/DetMath.hpp"

namespace Supersonic {
namespace Steering {
namespace {

constexpr float kPi = 3.14159265358979323846f;
// Two points closer than this are one point: there is no direction between them.
constexpr float kSamePoint = 1e-6f;

bool finite(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }
// A speed or a radius that can be used.
bool usable(float value) { return std::isfinite(value) && value >= 0.0f; }
float length(const glm::vec2& v) { return std::sqrt(v.x * v.x + v.y * v.y); }

} // namespace

glm::vec2 Limit(const glm::vec2& v, float maxLength) {
    if (!finite(v) || !usable(maxLength)) return glm::vec2(0.0f);
    const float size = length(v);
    if (size <= maxLength) return v;
    return v * (maxLength / size);
}

glm::vec2 Seek(const glm::vec2& position, const glm::vec2& target, float maxSpeed) {
    if (!finite(position) || !finite(target) || !usable(maxSpeed)) return glm::vec2(0.0f);
    const glm::vec2 to = target - position;
    const float distance = length(to);
    if (!(distance > kSamePoint)) return glm::vec2(0.0f);
    return to * (maxSpeed / distance);
}

glm::vec2 Arrive(const glm::vec2& position, const glm::vec2& target, float maxSpeed, float maxAcceleration, float dt) {
    if (!finite(position) || !finite(target) || !usable(maxSpeed)) return glm::vec2(0.0f);
    const float distance = length(target - position);
    float speed = maxSpeed;
    // What can be braked from in the distance left, and what a step of dt would not overshoot. A thing stepped in ticks moves v dt at v and then
    // brakes by a dt a tick, v^2 / 2a - v dt / 2 more, so the fastest that stops in the distance is sqrt((a dt / 2)^2 + 2 a d) - a dt / 2.
    if (maxAcceleration > 0.0f) {
        const float half = dt > 0.0f ? 0.5f * maxAcceleration * dt : 0.0f;
        speed = std::min(speed, std::sqrt(half * half + 2.0f * maxAcceleration * distance) - half);
    }
    if (dt > 0.0f) speed = std::min(speed, distance / dt);
    return Seek(position, target, speed);
}

glm::vec2 Flee(const glm::vec2& position, const glm::vec2& threat, float maxSpeed) {
    return -Seek(position, threat, maxSpeed);
}

glm::vec2 Pursue(const glm::vec2& position, const glm::vec2& targetPosition, const glm::vec2& targetVelocity, float maxSpeed) {
    if (!finite(position) || !finite(targetPosition) || !finite(targetVelocity) || !(maxSpeed > 0.0f)) return glm::vec2(0.0f);
    const float ahead = length(targetPosition - position) / maxSpeed;
    return Seek(position, targetPosition + targetVelocity * ahead, maxSpeed);
}

glm::vec2 Wander(float& angle, float maxSpeed, float jitterPerSecond, float dt, RandomStream& stream) {
    if (!usable(maxSpeed)) return glm::vec2(0.0f);
    const float spread = jitterPerSecond * dt;
    if (std::isfinite(spread) && spread > 0.0f) angle += stream.Range(-spread, spread);
    // Kept within a turn, so that a long walk loses no precision.
    if (angle > kPi) angle -= 2.0f * kPi;
    if (angle < -kPi) angle += 2.0f * kPi;
    float s = 0.0f;
    float c = 1.0f;
    DetMath::sincos(angle, s, c);
    return glm::vec2(c, s) * maxSpeed;
}

glm::vec2 Separate(const glm::vec2& position, float radius, uint64_t selfId, std::span<const Neighbour> neighbours,
                   float maxSpeed, float margin) {
    if (!finite(position) || !usable(radius) || !usable(maxSpeed)) return glm::vec2(0.0f);
    const float extra = usable(margin) ? margin : 0.0f;
    glm::vec2 push(0.0f);
    for (const Neighbour& other : neighbours) {
        if (!finite(other.position) || !usable(other.radius)) continue;
        const float reach = radius + other.radius + extra;
        const glm::vec2 away = position - other.position;
        const float distance = length(away);
        if (!(distance < reach)) continue;
        const glm::vec2 direction = distance > kSamePoint ? away / distance
                                                          : glm::vec2(selfId < other.id ? -1.0f : 1.0f, 0.0f);
        push += direction * ((reach - distance) / reach);
    }
    return Limit(push * maxSpeed, maxSpeed);
}

} // namespace Steering
} // namespace Supersonic
