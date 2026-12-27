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
//
// Step 3 is the verbs: `Play` makes an effect (instantiates the prefab, puts it where it is asked, and applies the caller's
// `Parameters` to what was made) and `Stop` ends one gracefully (the emitters stop emitting and the entity ends when the last
// particle would have, on a tick). A script reaches them through the effects block of script ABI 14.15 (core/ScriptEffectsBlock.hpp),
// which queues them to the `commands` step of the tick that asked.
//
// WHAT IS HASHED AND WHAT IS NOT. The entities, the lifetime script's state and the `Lifetime` parameter's effect are simulation: they
// are made on a tick and end on a tick. The emitters' colour, capacity and rate, and everything the particles do, are presentation (an
// emitter is in no hash): `Parameters` changes them freely. The consequence the docs state once (ARCHITECTURE.md 8h): the entities age in
// TICKS and the particles by TimeControl::worldDelta, so a hit-stop, a hold and a pause freeze both and a time scale slows both, frame pacing alone
// moves neither, and an effect that ends cuts the particles it still has (by about a tick of the clock).

#include <cstdint>
#include <string>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/EntityIds.hpp"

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

// ---- Play and Stop (S27, step 3) ----------------------------------------------------------------------------------------------------

// What a caller asks of an effect it plays, each part only when its flag is set (the flags are the ABI's, SUPERSONIC_EFFECT_*, so a
// script's record converts without a table).
//   colour      a tint: every emitter of the effect gets this RGB as its start AND end colour, and its alphas are multiplied by this alpha.
//   countScale  how many particles: the capacity, the rate and every burst's count of every emitter are multiplied (a count rounds to the
//               nearest whole number, a half up, and is at least 1 when it was above 0; the capacity stays under ParticleSystem's cap).
//   lifetime    seconds, read as ticks (LifetimeTicks): the root's `Lifetime` parameter, and a TimedDestroyScript on a root with no script.
// A flag whose number is unusable (a NaN or infinite colour, a count scale that is not a positive finite number) is left out and the
// rest is applied: an effect is cosmetic, and one bad number does not take the others down. An unusable lifetime is NOT left out: a
// lifetime that is a NaN or not above zero is one tick, as LifetimeTicks reads it, so an effect never lingers by accident.
inline constexpr uint32_t kApplyColour = 1u;
inline constexpr uint32_t kApplyCountScale = 2u;
inline constexpr uint32_t kApplyLifetime = 4u;

struct Parameters {
    uint32_t flags{0};
    glm::vec4 colour{1.0f};
    float countScale{1.0f};
    float lifetime{kDefaultLifetimeSeconds};
};

// The capacity an effect's emitter may be scaled to: ParticleSystem::kMaxParticlesPerEmitter (a suite holds the two equal).
inline constexpr uint32_t kMaxScaledCount = 1u << 20;

// `count` scaled by `scale`: floor(count * scale + 0.5) in double, at least 1 when `count` is above 0 and `scale` is, at most kMaxScaledCount;
// 0 stays 0, and a scale that is not a positive finite number leaves the count as it is. Pure.
uint32_t ScaleCount(uint32_t count, float scale);

// The ticks a stopped effect lives on for its particles to finish: ceil(particleLifetime / tickSeconds), at least 1, at most kMaxLifetimeTicks;
// a lifetime that is not above zero or not finite, or a step that is not a positive finite number, is 1. Pure.
uint32_t StopTicks(float particleLifetime, float tickSeconds);

// Makes the effect at `prefabPath`: InstantiatePrefab (with `reservedId` as the root's stable id when it is not kNone, as a script's
// spawnPrefabEx reserves one), the root put at `position`, then `parameters` (null: none) applied to the entities it made. Returns the
// root, or entt::null with the registry as it was when the prefab cannot be had (the reason is logged by the loader and, when `message`
// is given, set there). A root that already has a script other than TimedDestroyScript is not given one: a `lifetime` for it is
// refused with a log line and the effect is otherwise as asked (its own script ends it).
entt::entity Play(entt::registry& registry, const std::string& prefabPath, const glm::vec3& position, const Parameters* parameters = nullptr,
                  EntityIds::Id reservedId = EntityIds::kNone, std::string* message = nullptr);

// Ends the effect rooted at `root` gracefully: every emitter of its subtree stops emitting (the particles alive finish), and the root ends
// on a tick, `StopTicks` of the longest particle lifetime after now, through the lifetime script (`TimedDestroyAt`; a root with no script
// is given one). A second Stop never lengthens what the first set. Returns whether the root now has an end of its own; false for an
// entity that is gone and for a root that has another script (its emitters are stopped all the same, and its own script is left to end it).
bool Stop(entt::registry& registry, entt::entity root);

// Whose effect the one rooted at `root` is, for the fog of war (FogOwnerComponent; script ABI 14.19's effects->setOwner): a FogHider hides it, and everything under it, whenever it does not show
// `owner` (or an ancestor of it): its renderables always, its particles, beams, lights and world UI when the game asked those of its FogHider (core/FogExtras.hpp), as for the unit's own. Only a game
// that runs a FogHider sees any of it. The answer the fog gives about the owner now is taken at once, and kept if the owner is gone before the next Apply (a unit's death effect stays unseen if the
// unit was). entt::null as `owner` clears. False, and nothing done, for a root that is gone and for an owner that is named and gone. Presentation: in no hash, no file and no checkpoint.
bool SetOwner(entt::registry& registry, entt::entity root, entt::entity owner);

} // namespace Supersonic::Effects
