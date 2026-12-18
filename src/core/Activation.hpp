#pragma once

#include <cstddef>

#include <entt/entt.hpp>

#include "core/Components.hpp"

namespace Supersonic {

// Switching an entity, or a whole subtree, off.
//
// THE PROBLEM. There was no way to take an entity out of the world. A game that wants a bullet,
// a spark or a pooled quad to stop existing for a while had one tool per system: hide the
// renderable, disable the script, stop the emitter - and the collider, the audio source, the light
// and the UV slot it holds kept going. Both games pool by hand with a hidden quad for exactly this
// reason, and a hidden quad still collides, still sounds and still spends a texture-coordinate slot.
//
// THE FLAG. InactiveComponent is an empty tag, authored: "this entity is switched off, and so is
// everything under it". An entity is ACTIVE IN THE HIERARCHY when neither it nor any ancestor
// carries the tag. Every system that simulates or draws entities asks that, and treats an inactive
// one as ABSENT - not as a different kind of present: physics has no body, the draw gathers have no
// drawable, the UI has no panel, and a script, a flipbook and an emitter do not advance. Audio
// stops the voice, which a plain skip would leave sounding. ARCHITECTURE.md has the table of
// what each system does and the sites that deliberately do not honour it.
//
// STATELESS ON PURPOSE. There is no resolved copy of "inactive in the hierarchy" and no pass that
// computes one. IsActive walks up the parent links when asked, so it is right after SetParent, a
// scene load, a codec read, the editor's direct writes to HierarchyComponent and the in-place
// promotion of a deleted parent's children, none of which would have to remember to refresh a cache.
// The consequence, which is meant: reparenting an entity under an inactive parent makes it inactive,
// and promoting a child out of a deleted inactive parent makes it active.
//
// COST. Any() reads the tag's pool once, and a system tests it ONCE before its loop. A scene that
// never switches anything off pays one branch per system, not one lookup per entity. Nothing writes
// the tag while a system's loop is running: the engine's own writes are the editor's, a layer's
// outside the other systems' loops, and the script ABI's queued setActive, which is applied in the tick's
// `commands` step (ScriptEngine::ApplyPendingCommands), after the scripts' pass - which is what makes
// "Any() once per loop" sound.
//
// DETERMINISM. The tag is simulation state (a script or a layer writes it on a tick), so StateHash
// folds one byte per inactive entity - only when the tag is present, so every recorded hash is
// unchanged until something is switched off. The derived "inactive in hierarchy" is a pure function
// of the tag and the parent links and is not hashed. InterpolationSystem is deliberately NOT a
// system that skips an inactive entity: see SetActive.
namespace Activation {

// True when at least one entity in the registry carries InactiveComponent. One pointer read and one
// size read: what a system asks once before its loop.
inline bool Any(const entt::registry& registry) {
    const auto* storage = registry.storage<InactiveComponent>();
    return storage != nullptr && !storage->empty();
}

// How many entities carry the tag themselves (an inactive subtree counts its root once). For the
// editor's statistics, which show "(N inactive)".
std::size_t InactiveCount(const entt::registry& registry);

// Whether the entity ITSELF is switched on: it does not carry the tag. Its parents are not asked.
// False for an entity that does not exist.
bool IsActiveSelf(const entt::registry& registry, entt::entity entity);

// activeInHierarchy: neither the entity nor any ancestor carries the tag. The walk up the parent
// links has the 4096-step guard TransformSystem::IsDescendantOf has, and ends at a parent that is
// no longer valid. False for an entity that does not exist, and the answer an inactive-aware system
// wants for "skip this one".
bool IsActive(const entt::registry& registry, entt::entity entity);

// Switches the entity (and with it everything under it) on or off. Returns whether the entity's OWN
// flag changed. Safe to call twice in a row with the same value, and a call that changes nothing changes
// NOTHING: the tag is only emplaced when it is absent (EnTT asserts on a second emplace), and a switch-on
// of an entity that was already on touches no interpolation state either (below).
//
// SetActive(true) on an entity that WAS off also forgets that what comes on with it was ever drawn: it
// clears InterpolatedTransformComponent::captured and InterpolatedCameraComponent::captured on the entity
// and the descendants that are active once its flag is gone, so an entity moved just before it was
// switched on does not slide in from where it was last drawn - the next tick takes the transform as it is
// and snaps both ends of the interpolation to it (the first-tick rule of InterpolationSystem::EndTick).
// A member that stays off (it carries the tag itself, or hangs from an ancestor that does) keeps its
// history until it is switched on in its turn. SetActive(false) touches no interpolation state.
//
// THAT IS WHY THE CLEARING IS TIED TO A SWITCH-ON AND NOT TO THE CALL. Per-frame code that called
// SetActive(true) to "make sure" an entity was on, between a drawn frame and the next tick, would
// otherwise stop BeginTick restoring the simulated value, and the tick and the state hash after it would
// read the DRAWN one, which depends on the frame's alpha: the frame-rate dependence the rule below exists
// to prevent. A caller that wants a forced snap of an entity that is already on writes the transform
// INSIDE a tick, which is simulation state, or switches it off and on.
//
// THE POOLING RECIPE, which follows from that and from a rule that already held for an active
// entity: a write to an interpolated entity's TransformComponent OUTSIDE a tick is draw-only and is
// put back by the next tick (InterpolationSystem::BeginTick), a write INSIDE a tick is simulation
// state. To place a pooled entity from per-frame code, write the transform and then call
// SetActive(true) in the same step, while it is off; to place it from a script, SetPosition and then
// setActive, which the queue applies in that order. InterpolationSystem keeps running for an inactive
// entity so that TransformComponent at a checkpoint is the SIMULATED value whatever frame timing
// produced the last Apply, however the entity came to be inactive.
//
// ONE THING THIS DOES NOT MAKE ORDER-FREE: the contact Exit events that switching a body off causes. A
// switched-off body has no collider, so ContactTracker reports Exit for each pair it was in, and the default
// path delivers those in an unordered container's iteration order, which libstdc++, libc++ and MSVC all
// differ on (a cross-platform difference a replay cannot see). A game that reads contact events by index
// while it deactivates bodies that touch something should set PhysicsSettings::sortedContactExits.
bool SetActive(entt::registry& registry, entt::entity entity, bool active);

} // namespace Activation

} // namespace Supersonic
