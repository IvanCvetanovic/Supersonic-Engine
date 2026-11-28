#pragma once

#include <entt/entt.hpp>

#include <cstddef>
#include <cstdint>

namespace Supersonic {

// How many scenes this registry has loaded, in the registry context. Bumped by every
// SUCCESSFUL scene load (the editor's file load, a snapshot restore, Play's Stop, undo)
// and by nothing else, so a holder of a reference that means "in the scene that was
// loaded when I took it" can tell the scene has been replaced without comparing
// entities. In no hash and in no file: it counts what the process did, and a file or a
// replay that carried it would stop reproducing.
struct SceneGeneration {
    uint64_t value{0};
};

// Stable entity ids.
//
// THE PROBLEM. An EnTT handle is an index and a version, and an index is reused: build A,
// B and C, destroy B and create D, and D sits in B's slot, so the live indices are
// A0 C2 D1. Written to a scene and read into a FRESH registry the same three come back
// as A0 C1 D2. Anything keyed on the index (the state hash was; a recorded UI click
// still names a button by it) then disagrees with itself between a process that churned
// and one that did not. A save-game, a rollback and a replay recorded in one process and
// read in another are exactly the cases that cross that line.
//
// THE FIX is a number that belongs to the entity and not to the slot: an unsigned
// 64-bit id, at most 2^53 - 1 so a JSON number holds it exactly, taken from a counter
// that lives in the registry context and is saved with the scene. It is never reissued,
// not even after the entity is destroyed.
//
// OPT-IN PER REGISTRY, which is what keeps every existing hash and file where it was. A
// registry is "in use" once Attach has run on it (SupersonicApp does that for its own;
// a suite does it explicitly) or once a scene file that carries ids is loaded into it.
// In an in-use registry the engine's own creation paths (a scene load, a prefab, a queued
// spawn, the editor) give every entity an id. A registry that is not in use behaves byte
// for byte as it did before this existed: no ids, no new keys in its files, no change to
// its hash. Entities a game creates with a bare registry.create() in an in-use registry
// get none, because the engine does not mint behind a game's back; Assign is the
// explicit call.
//
// The lookup is for LOOKUP ONLY. It is an unordered map and nothing may iterate it to
// produce output: its order differs between standard libraries, and the one rule this
// feature must not break is that the same inputs give the same result on every machine.
namespace EntityIds {

using Id = uint64_t;

// "No id". Never handed out.
inline constexpr Id kNone = 0;

// The largest id: 2^53 - 1, the largest integer a JSON number (a double) holds exactly
// together with every integer below it.
inline constexpr Id kMax = (uint64_t{1} << 53) - 1;

// Puts the registry in use: connects the eraser that keeps the lookup right when an entity
// dies (EnTT fires on_destroy for every element on registry.clear() too) and starts the
// counter at 1. Idempotent. An entity that already carries an IdComponent (one a game
// emplaced by hand) is indexed and the counter moved past it.
void Attach(entt::registry& registry);

// Whether Attach has run, or a file carrying ids was loaded. This is the opt-in switch.
bool InUse(const entt::registry& registry);

// The entity's id: the one it has, or the next from the counter. Attaches if the registry
// is not in use. Never reissued. Once the counter would pass kMax this returns kNone and
// logs ONCE (per scene load), and the entity stays without one.
Id Assign(entt::registry& registry, entt::entity entity);

// Assign, but inert in a registry that is not in use: returns kNone and changes nothing.
// What every ENGINE-SIDE creation path calls, which is what keeps the feature opt-in.
Id AssignIfInUse(entt::registry& registry, entt::entity entity);

// Gives `entity` exactly `id`: for the loader and for a spawn that reserved its id.
// False (nothing changed) for 0, for anything above kMax, for an id another entity holds,
// and for an entity that already has a different id; true when it already has this one.
// Moves the counter past `id`.
bool AssignExact(entt::registry& registry, entt::entity entity, Id id);

// Takes the next id with no entity to give it to, for a queued spawn that must be able to
// say what it will be called before it exists. kNone when the registry is not in use or the
// ids have run out. If the spawn is dropped the id is burned: never reissued.
Id Reserve(entt::registry& registry);

// The entity's id, or kNone for an entity with none, a stale handle, or a registry that
// is not in use.
Id Of(const entt::registry& registry, entt::entity entity);

// The live entity that holds `id`, or entt::null for an id nobody holds (unknown,
// destroyed, never issued, or a registry that is not in use).
entt::entity Find(const entt::registry& registry, Id id);

// The id the next Assign or Reserve will hand out. 1 for a registry that is not in use.
Id NextToAllocate(const entt::registry& registry);

// Gives every entity that has no id one, and returns how many. A no-op (0) in a registry
// that is not in use. They go out in ENTITY STORAGE order, the order SceneSerializer
// writes in, which is creation order only until the first destroy (a destroy moves the
// last live entity into the freed slot), so the ids this hands out depend on the
// registry's history. Call it EARLY, which is why every undo snapshot and Play does:
// a world whose entities were all given ids when they were made has no such dependence.
std::size_t AssignAll(entt::registry& registry);

// --- for the scene loader --------------------------------------------------------------
//
// SceneSerializer is the only caller. A load that mints ids resets the allocator BEFORE it
// clears the registry (the eraser keeps the lookup right across a clear as well, but the
// counter is the file's and not the previous scene's), places the ids the file carries
// with AssignExact, moves the counter to what the file says, and then gives the rest theirs.

// Empties the lookup and puts the counter back to 1. A no-op when not in use.
void ResetForLoad(entt::registry& registry);

// Moves the counter up to `minimumNext` (never down), at most kMax + 1.
void RaiseNext(entt::registry& registry, Id minimumNext);

} // namespace EntityIds

} // namespace Supersonic
