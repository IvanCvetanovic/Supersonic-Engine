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

// The generation of the scene in `registry`, 0 before any load.
inline uint64_t SceneGenerationOf(const entt::registry& registry) {
    const SceneGeneration* generation = registry.ctx().find<const SceneGeneration>();
    return generation != nullptr ? generation->value : 0u;
}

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
// that lives in the registry context and is saved with the scene. While the scene stays
// loaded an id is never reissued, not even after the entity is destroyed. A LOAD puts the
// counter back where the file had it, so undo, Stop and a scene change do reissue: undo a
// creation and the next entity made takes the number the undone one had. An id names an
// entity within one load of one scene, plus whatever a save carries across; something that
// must never mean two entities across loads has to keep its own record of what it saw.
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
// emplaced by hand) is indexed and the counter moved past it; of two entities holding the
// same value the earlier in storage order (see AssignAll) is the holder, and a zero, a value
// past kMax and the repeat are left exactly as they are, for Assign and AssignAll to replace.
//
// An IdComponent put on an entity AFTER Attach is not seen until Assign, AssignIfInUse or
// AssignAll is called on it. The engine's own paths never do that (they use Assign); a game
// that emplaces one by hand calls Assign on the entity afterwards, and the editor's undo
// capture calls AssignAll before every snapshot as a net.
void Attach(entt::registry& registry);

// Whether Attach has run, or a file carrying ids was loaded. This is the opt-in switch.
bool InUse(const entt::registry& registry);

// The entity's id: the one it has, or the next from the counter. Attaches if the registry
// is not in use. Not reissued while the scene stays loaded (see the top of this header). Once
// the counter would pass kMax this returns kNone and logs ONCE (per scene load), and the
// entity stays without one.
//
// An IdComponent that is already on the entity, put there by hand: a value from 1 to kMax that
// no other entity holds IS the entity's id, so it is returned, indexed, and the counter is
// moved past it (otherwise the counter would sooner or later issue the same number to a second
// entity, and the scene writer would write two entities with one Id). A value past kMax, or
// one another entity holds, is no id: the entity is given a fresh one in its place and the
// repair is logged once per scene load; with none left to give, the component is removed.
Id Assign(entt::registry& registry, entt::entity entity);

// Assign, but inert in a registry that is not in use: returns kNone and changes nothing.
// What every ENGINE-SIDE creation path calls, which is what keeps the feature opt-in.
Id AssignIfInUse(entt::registry& registry, entt::entity entity);

// Gives `entity` exactly `id`: for the loader and for a spawn that reserved its id.
// False (nothing changed) for 0, for anything above kMax, for an id another entity holds,
// and for an entity that already has a different id; true when it already has this one.
// An IdComponent on the entity that is no id (see Assign) counts as none. Moves the counter
// past `id`.
bool AssignExact(entt::registry& registry, entt::entity entity, Id id);

// Takes the next id with no entity to give it to, for a queued spawn that must be able to
// say what it will be called before it exists. kNone when the registry is not in use or the
// ids have run out. If the spawn is dropped the id is burned: not reissued while the scene
// stays loaded (a load puts the counter back, see the top of this header).
Id Reserve(entt::registry& registry);

// The entity's id, or kNone for an entity with none, a stale handle, or a registry that
// is not in use.
Id Of(const entt::registry& registry, entt::entity entity);

// The live entity that holds `id`, or entt::null for an id nobody holds (unknown,
// destroyed, never issued, or a registry that is not in use).
entt::entity Find(const entt::registry& registry, Id id);

// The id the next Assign or Reserve will hand out. 1 for a registry that is not in use.
Id NextToAllocate(const entt::registry& registry);

// A STRICT TOTAL ORDER on entities, for a tie-break that must not depend on where an entity sits in the registry (S2's review pass). Two entities that both have an id are ordered by
// it; one with an id comes before one without; two without are ordered by their index, which is all there is for them (a registry that is not in use, a game's own bare
// registry.create()). So a world in which every entity has an id is ordered the same in every registry that holds it, whatever slots and history gave it, which an index is
// not (StateHash seeds an entity by its id for the same reason), and a world with none is ordered as it always was. entt::null is after everything, as its index is the largest.
// Reads the IdComponent itself, as StateHash does, so it needs no Attach.
bool Before(const entt::registry& registry, entt::entity a, entt::entity b);

// Gives every entity that has no id one, and returns how many it gave one to. A no-op (0) in a
// registry that is not in use. Two passes, the loader's rule: first every id already on an
// entity (see Assign) is placed, so a minted id is never one that an entity later in the walk
// holds; then the entities with no usable id get theirs, in ENTITY STORAGE order, the order
// SceneSerializer writes in, which is creation order only until the first destroy (a destroy
// moves the last live entity into the freed slot). The ids this hands out therefore depend on
// the registry's history. Call it EARLY, which is why every undo snapshot and Play does: a
// world whose entities were all given ids when they were made has no such dependence.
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
