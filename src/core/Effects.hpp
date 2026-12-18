#pragma once

// Effects (S27): what a one-shot piece of feedback is made of, and how long it lives.
//
// An effect is an ordinary PREFAB: a root entity with a particle emitter (X6), perhaps children, and a script
// that ends it. The entities are in the state hash like any other (StateHash walks every live entity and folds
// the entity count), so WHEN an effect ends is simulation state, and it is counted in TICKS of the simulation
// clock and never in frame time: a frame-rate-dependent destroy would make the hash a function of how fast the
// display kept up. What is presentation is everything the effect makes: its particles, its sound.
//
// Step 1 is the lifetime: a built-in script, `TimedDestroyScript`, registered with the others in
// ScriptEngine::RegisterBuiltInScripts. No new component, no hash field, no scene key, no ABI.

#include <cstdint>

namespace Supersonic::Effects {

// The built-in script's name, its authored parameter and the two script-state values it keeps. The state is hashed
// (ScriptComponent::state is), which is what makes the end tick a function of the recording and of any checkpoint.
inline constexpr const char* kTimedDestroyScript = "TimedDestroyScript";
inline constexpr const char* kLifetimeParameter = "Lifetime";   // seconds, authored; read as ticks of the fixed step
inline constexpr const char* kTicksRunState = "TimedDestroyTicks";   // the script's own count of ticks it ran
inline constexpr const char* kEndAtState = "TimedDestroyAt";   // optional: end at this count if it is sooner (>= 0)

// What an effect with no `Lifetime` parameter lives: one second.
inline constexpr float kDefaultLifetimeSeconds = 1.0f;

// The most ticks a lifetime can be. A float counts whole numbers exactly up to 2^24, and a count that could not
// reach its end would be an effect that never ends.
inline constexpr uint32_t kMaxLifetimeTicks = 1u << 24;

// A lifetime in seconds as a number of ticks of `tickSeconds`: the nearest whole tick (a half rounds up), at least 1.
// A NaN, zero, negative or infinite lifetime, and a step that is not a positive finite number, read as 1 tick: an
// effect whose lifetime is nonsense ends at once and does not linger in the world. Longer than kMaxLifetimeTicks reads
// as kMaxLifetimeTicks. Pure; the arithmetic is in double, so a lifetime and a step that are both exact in float
// give the same count on every platform.
uint32_t LifetimeTicks(float seconds, float tickSeconds);

} // namespace Supersonic::Effects
