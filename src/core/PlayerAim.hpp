#pragma once

#include <cstdint>

#include <glm/glm.hpp>

namespace Supersonic {

// First-person aim and recoil (HP10): the arithmetic. What a tick keeps (yaw, pitch, a recoil offset) and the system that
// steps it come with the components; what the screen shows on top of it (shake, a field of view kick, view bob) is
// core/CameraFeel.hpp, which nothing here reads.
//
// ANGLES are in radians and in the camera's own convention: yaw 0 looks along +X, -pi/2 along -Z, growing turns to the right;
// pitch up is positive. A body that faces where the aim does is turned by -yaw - pi/2 about +Y.

// The pure functions. Total over any float (a NaN or an infinity in is never a crash) and made of + - * /, sqrt, comparisons
// and DetMath only, so that a tick that calls them gives the same bits on every compiler the engine builds with.
namespace PlayerAim {

constexpr float kMaxPitch = 1.5690509f;   // 89.9 degrees: past it `right` is no longer defined

// `radians` brought into [-pi, pi). A value already there is returned as it is, bit for bit; one that is not finite is 0.
float WrapAngle(float radians);

// The pitch limit in force for a component that asks for `requested`: inside [0, kMaxPitch], the default 89 degrees for a
// number that is not finite.
float PitchLimit(float requested);

// One exact step of a critically damped spring at rest at 0: the value and its velocity after `dt` seconds with angular
// frequency `omega`. A `dt` that is not positive changes nothing, an `omega` that is not positive is no spring (the value
// drifts at its velocity), and a value and velocity below 1e-6 and 1e-5 become exactly 0.
void SpringStep(float& value, float& velocity, float omega, float dt);

// The unit vector of an aim.
glm::vec3 Forward(float yaw, float pitch);

// A direction inside the cone of `halfAngle` radians about `forward` (a unit vector), uniform over the cap, from two numbers
// in [0, 1). A half angle of 0 or less returns `forward`; one past pi is pi.
glm::vec3 SpreadCone(const glm::vec3& forward, float halfAngle, float u1, float u2);

} // namespace PlayerAim

} // namespace Supersonic
