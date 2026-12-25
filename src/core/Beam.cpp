#include "core/Beam.hpp"

#include <algorithm>
#include <cmath>

#include "core/ProjectileSystem.hpp"
#include "core/SimulationClock.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic::Beams {

namespace {

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

} // namespace

std::optional<glm::mat4> Model(const glm::vec3& tail, const glm::vec3& head, float width, const glm::vec3& toEye) {
    if (!finite3(tail) || !finite3(head) || !(width > 0.0f) || !std::isfinite(width)) return std::nullopt;
    const glm::vec3 axis = head - tail;
    const float length = glm::length(axis);
    if (!(length > 0.0f) || !std::isfinite(length)) return std::nullopt;

    const glm::vec3 x = axis / length;
    glm::vec3 y = glm::cross(toEye, x);
    float across = glm::length(y);
    // Seen end-on, or with no eye to face (a zero or a NaN): any direction across the beam.
    if (!(across > 1e-6f * glm::length(toEye)) || !std::isfinite(across)) {
        const glm::vec3 other = std::fabs(x.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
        y = glm::cross(other, x);
        across = glm::length(y);
    }
    y /= across;
    return glm::mat4(glm::vec4(axis, 0.0f), glm::vec4(y * width, 0.0f), glm::vec4(glm::cross(x, y), 0.0f), glm::vec4((tail + head) * 0.5f, 1.0f));
}

glm::vec3 ToEye(const Frustum& frustum, const glm::vec3& viewPosition, const glm::vec3& point) {
    return frustum.IsOrthographic() ? -frustum.ViewDirection() : viewPosition - point;
}

std::optional<Segment> TracerSegment(const glm::vec3& from, const glm::vec3& to, float speed, float length, float age) {
    const glm::vec3 path = to - from;
    const float distance = glm::length(path);
    if (!(distance > 0.0f) || !std::isfinite(distance) || !(speed > 0.0f) || !std::isfinite(speed) || !std::isfinite(length) || !(age >= 0.0f)) return std::nullopt;
    const float span = length > 0.0f ? std::min(length, distance) : distance;
    const float travelled = speed * age;
    const float tailAt = std::max(travelled - span, 0.0f);
    if (!(tailAt < distance)) return std::nullopt;
    const float headAt = std::min(travelled, distance);
    const glm::vec3 direction = path / distance;
    return Segment{from + direction * tailAt, from + direction * headAt};
}

Segment ProjectileTrail(const glm::vec3& position, const glm::vec3& velocity, float trail, float flownSeconds, const std::optional<glm::vec3>& legStart) {
    Segment segment{position, position};
    const float speed = glm::length(velocity);
    if (!std::isfinite(speed) || !(speed > 0.0f) || !(trail > 0.0f) || !(flownSeconds > 0.0f)) return segment;
    const float length = std::min(trail, legStart && finite3(*legStart) ? glm::distance(position, *legStart) : speed * flownSeconds);
    if (!std::isfinite(length)) return segment;
    segment.tail = position - (velocity / speed) * length;
    return segment;
}

std::optional<Segment> SegmentOf(const entt::registry& registry, entt::entity entity) {
    const BeamComponent* beam = registry.try_get<BeamComponent>(entity);
    if (beam == nullptr) return std::nullopt;

    glm::mat4 world(1.0f);
    if (const auto* resolved = registry.try_get<WorldTransformComponent>(entity)) world = resolved->matrix;
    else if (registry.all_of<TransformComponent>(entity)) world = TransformSystem::CurrentWorldMatrix(registry, entity);
    else return std::nullopt;

    if (beam->trail > 0.0f) {
        if (const auto* projectile = registry.try_get<ProjectileComponent>(entity)) {
            const auto* clock = registry.ctx().find<SimulationClock>();
            const float tick = clock != nullptr && clock->fixedDelta > 0.0f ? clock->fixedDelta : kDefaultGameTick;
            return ProjectileTrail(glm::vec3(world[3]), projectile->velocity, beam->trail, static_cast<float>(projectile->ticksAlive) * tick,
                                   beam->legStartKnown ? std::optional<glm::vec3>(beam->legStart) : std::nullopt);
        }
    }
    return Segment{glm::vec3(world * glm::vec4(beam->start, 1.0f)), glm::vec3(world * glm::vec4(beam->end, 1.0f))};
}

} // namespace Supersonic::Beams
