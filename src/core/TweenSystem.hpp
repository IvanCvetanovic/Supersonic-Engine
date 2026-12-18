#pragma once

// Tweens on the simulation tick: a value moved from `from` to `to` over a duration of SIMULATION seconds through one
// of the 31 curves of core/Easing.hpp.
//
// WHEN. TweenSystem::Update runs inside the tick's `sprites` step (core/SimulationDriver.cpp), after the flipbooks,
// and only when that step runs: so never while the world is held, and a layer or a script reading the value in the
// same tick reads this tick's. It adds `gameTick` (the fixed step) per tick, never a frame delta, so a run reproduces
// at any frame rate, and S7's dial changes only HOW MANY ticks happen: a hit-stop that skips ticks delays a tween,
// a time scale of 0.5 halves the ticks per real second and so halves its speed, a pause stops it. There is no
// unscaled variant: a menu that must animate while the world is paused draws from the UI layer's own clock.
//
// WHAT. Every target writes a component of the entity that owns the TweenComponent; a missing component, or a state
// name the entity has no ScriptComponent for, finishes the tween without writing. An entity that is switched off
// (core/Activation.hpp) does not advance its tweens, and resumes where it was.
//
// HASH. The tweens of an entity are folded into its contribution to the state hash while it has a TweenComponent,
// and the component is removed with its last tween, so a world with no running tween hashes as it always did.

#include "core/TweenComponent.hpp"

#include <entt/entt.hpp>

namespace Supersonic::TweenSystem {

// Values a target holds.
uint32_t ChannelCount(TweenTarget target);

// The pure step. Adds `dt` to the tween's elapsed by its loop mode and returns the EASED fraction in [0, ...) to
// interpolate with (1 exactly when a Once tween completes; marks `finished` then). A tween already finished does
// nothing and returns 1. A duration of zero or less completes at once.
float Advance(Tween& tween, float dt);

// from * (1 - e) + to * e per channel: exactly `from` at e = 0 and exactly `to` at e = 1, which a lerp written
// `from + (to - from) * e` is not.
void Sample(const Tween& tween, float e, float out[4]);

// The value now: the eased fraction of the tween as it stands, Sample'd.
void Current(const Tween& tween, float out[4]);

// CALL IT FROM A TICK: a layer's OnFixedUpdate, or a script (the tick's ABI calls). The tween is in the state hash and
// its clock is the tick's, so a Start from OnUpdate (a frame, not a tick) begins on whichever tick follows the frame
// that made it, which a run at another frame rate does not reproduce, and a replay cannot see the call at all. The
// engine does not refuse a call made elsewhere (a test, an editor tool and a tween made before Play are all fine).
//
// Starts a tween on `entity` and writes its first value (`from`, at once: the entity is not left at its old value
// for a tick). Returns the tween's id (from 1), or 0 when refused: no such entity, an unknown target or loop, a
// non-finite value, a negative or non-finite duration, a StateValue with no name, or kMaxTweensPerEntity running.
// `easing` past the table reads as Linear. `name` is the StateValue's entry and ignored otherwise.
uint32_t Start(entt::registry& registry, entt::entity entity, TweenTarget target, uint32_t easing, const float from[4],
               const float to[4], float duration, TweenLoop loop, const char* name = nullptr);

// Stops one tween (id) or all of an entity's (id 0), leaving every value where it is. Returns how many stopped.
uint32_t Stop(entt::registry& registry, entt::entity entity, uint32_t id);

// Running now (finished and not yet removed does not count).
bool IsActive(const entt::registry& registry, entt::entity entity, uint32_t id);

// Completed on the last tick that ran the tween step for this entity, and still visible: true from the tween's final
// update to the start of the next update that runs the entity. An inactive entity is skipped by the step, so a
// finished tween on one stays finished until the first tick after it is switched on.
bool IsFinished(const entt::registry& registry, entt::entity entity, uint32_t id);

// The tick's step: removes the tweens that finished on the previous one, advances every other by `gameTick` and
// writes its value, and removes a TweenComponent that has none left.
void Update(entt::registry& registry, float gameTick);

} // namespace Supersonic::TweenSystem
