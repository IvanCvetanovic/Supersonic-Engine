#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <glm/glm.hpp>

#include "core/RandomService.hpp"

namespace Supersonic {

// Steering behaviours as pure functions (card HS5): where a thing wants to go, as a velocity on a plane. A crowd's movement
// (core/NavAgentSystem.hpp) uses them, and so can a shooter's own AI without it.
//
// PLANAR. Positions and velocities are glm::vec2 in the plane the caller moves in (world x and z on an XZ ground, x and y on an
// XY one); the functions do not care which. Speeds are metres a second.
//
// DETERMINISTIC: + - * / sqrt and core/DetMath only, no libm, no global state. A wander's randomness is a RandomStream the caller
// passes (RandomService, keyed by the thing's stable id: NavAgentSystem::WanderStream).
//
// An input that is not a finite number, or a speed or radius that is negative, answers (0, 0): a velocity is never NaN.
namespace Steering {

// `v` cut to a length of at most `maxLength`.
glm::vec2 Limit(const glm::vec2& v, float maxLength);

// Straight at the target at full speed. (0, 0) on the target.
glm::vec2 Seek(const glm::vec2& position, const glm::vec2& target, float maxSpeed);

// As Seek, slowing to stop on the target: the speed is at most what a thing stepped in ticks of `dt`, braking by maxAcceleration * dt a
// tick, can stop from in the distance left (sqrt((a dt / 2)^2 + 2 a distance) - a dt / 2, which is sqrt(2 a distance) at a dt of 0) and
// at most what reaches it in one step of `dt` (no overshoot). An acceleration or a dt of 0 or less does not limit.
glm::vec2 Arrive(const glm::vec2& position, const glm::vec2& target, float maxSpeed, float maxAcceleration, float dt);

// Straight away from the threat at full speed. (0, 0) on the threat.
glm::vec2 Flee(const glm::vec2& position, const glm::vec2& threat, float maxSpeed);

// Seek where a moving target will be, `distance / maxSpeed` seconds from now.
glm::vec2 Pursue(const glm::vec2& position, const glm::vec2& targetPosition, const glm::vec2& targetVelocity, float maxSpeed);

// A random walk of the heading: `angle` (radians, the caller's state) moves by at most `jitterPerSecond * dt` either way on a
// draw from `stream`, and the velocity is full speed along it. One draw a call, none for a jitter or a dt of 0.
glm::vec2 Wander(float& angle, float maxSpeed, float jitterPerSecond, float dt, RandomStream& stream);

// Another thing to keep clear of. `id` is its stable id, or any number that tells two things on one spot apart.
struct Neighbour {
    glm::vec2 position{0.0f};
    float radius{0.0f};
    uint64_t id{0};
};

// Away from every neighbour closer than the two radii and `margin`, each weighted by how deep the overlap is (1 on top of it,
// 0 just touching), the sum cut to `maxSpeed`. Two things on one spot push apart along x, the lower id towards -x.
glm::vec2 Separate(const glm::vec2& position, float radius, uint64_t selfId, std::span<const Neighbour> neighbours,
                   float maxSpeed, float margin = 0.0f);

} // namespace Steering

} // namespace Supersonic
