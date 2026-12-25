#pragma once

#include <entt/entt.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Supersonic {

// A number that stands for the simulation's state.
//
// Determinism is a claim nobody can check by looking. A screenshot compares
// what was drawn, which is a lossy function of the state and quantised to eight
// bits per channel, so two runs that have already diverged can still photograph
// identically - and two that agree perfectly can differ by a pixel for reasons
// that are nothing to do with the simulation. Asserting on the state itself is
// the only test that means what it says.
//
// This is the oracle: run a scene twice, hash it at the same tick, and the
// numbers agree or the simulation is not reproducible.
//
// What goes in is everything a step can change and a later step can read -
// transforms, rigid bodies, and where a script is - keyed by entity so two
// entities swapping values is a different state. What stays out is everything
// derived, cached or presentational: world matrices are recomputed from
// transforms every frame, render bounds come from the mesh, and a hash
// including them would report a difference that no simulation step caused.
//
// EVERY LIVE ENTITY is walked, not only the ones carrying those components.
// That reads like a detail and is the difference between an oracle and a
// rubber stamp: an entity is state whether or not it has been given a place to
// be, and the version of this that filtered on TransformComponent put the
// COUNT inside the filter too - so an entity without one was invisible, and so
// was the mechanism meant to stop things being invisible. A scene of scripted
// HUD elements, which is a shape this engine explicitly supports, hashed
// identically to an empty registry.
//
// What is in it that is not a transform or a body, and what is deliberately not. A group an entity
// is in is state (GroupsComponent: authored, but a script reads it on the next tick), folded as the
// sorted, unique names; so are the events emitted in the last tick and not yet delivered
// (EventQueue::Pending), folded so that the order they were emitted in is not state. TagComponent -
// the entity's NAME - is NOT: it is authored display data, and a game that renames an entity at run
// time and finds it by name afterwards must register a contributor for the name, or a replay cannot
// see that the lookup would have answered differently. A synthesized SCENE_LOADED is derived from the
// scene generation and is in neither the queue nor the hash.
//
// The rule to apply when adding a component: does a tick write it, and can a
// later tick read it? Script state is the case that makes this concrete. It
// looks like scratch, it is not serialised, and a cooldown kept in it decides
// what the next tick does - so leaving it out did not make a replay fail, it
// made a replay SUCCEED while blind, which is the failure worth naming.
//
// And a game's own state goes in too, through RegisterContributor below - for
// games whose authoritative state is not in the registry at all, which is the
// ordinary shape for anything built on an EngineLayer rather than out of
// components. Everything above walks a registry; that walks whatever the game
// says its state is.
namespace StateHash {

struct StateBreakdown; // core/StateBreakdown.hpp
struct TickHashes;
struct Field;
enum class FieldType : uint8_t;

// Hashes every simulated entity in the registry.
//
// Order-independent by construction. EnTT's iteration order is a property of
// how components were added and removed, not of the state, so two registries
// holding identical values can iterate them differently - and a hash that
// folded them in sequence would call that a divergence. Each entity's
// contribution is computed independently and combined with an operation that
// does not care what order they arrive in.
//
// Each contribution is seeded by WHAT THE ENTITY IS: its stable id when it has one
// (core/EntityIds.hpp), and its EnTT index when it has not. The index is a slot, and
// slots are reused, so the same world held by a registry that churned and by one that
// did not has different indices; the id does not depend on the slot. When the registry
// has handed out ids, the allocator's counter is folded in as well, because the next
// spawn reads it. A registry with no ids hashes exactly as it did before they existed.
uint64_t Compute(const entt::registry& registry);

// WHAT THE NUMBER IS MADE OF (core/StateBreakdown.hpp, card HS17), for when two runs disagree: every entity and every field that
// went into its hash, every term of the world's own and every contributor. The same fold as Compute, watched, so `total` is
// Compute's value for the same registry and nothing hashed can be missing. A pure read; it builds a string per field, so it is for
// diagnosis and not for every tick.
StateBreakdown Breakdown(const entt::registry& registry);

// The same state, coarse and cheap, for keeping many ticks of it (StateHash::HashRing): a sum of hashes per chunk of `chunkSize`
// entities (by id, or by slot for those with none), a hash for each world term and contributor, and with `perEntity` each
// entity's hash. `tick` labels the record.
TickHashes HashTick(const entt::registry& registry, uint64_t tick, uint32_t chunkSize = 64, bool perEntity = false);

// --- A game's own state -----------------------------------------------------
//
// THE HOLE THIS CLOSES. Everything above walks a registry, and a game's
// authoritative state is not always in one. Wolf Brigade's is a C++ object
// graph - a match, its units, a map of resources, an event bus - owned by an
// EngineLayer, which is the shape this engine deliberately supports and
// recommends for exactly that kind of game.
//
// So `Compute` would have walked a registry containing none of it and returned
// a number that agreed with itself perfectly. Not "might miss a component":
// structurally unable to see any of it. A replay of that game would have
// reproduced the engine and reported success while the game diverged on tick
// one.
//
// That is the same failure this file has already been fixed for twice - the
// seed that carried a recycle count, and script state left outside - and both
// times the symptom was a replay that SUCCEEDED while blind. ComponentCodec was
// opened to a game's own components for the same reason and much earlier; the
// oracle was not, and the asymmetry was the bug.

// Folds bytes into one hash, the way `Compute` folds its own.
//
// Handed to a contributor rather than letting it return a number, so a game
// cannot accidentally use a different fold. Two byte-identical states hashing
// differently because one side rolled its own FNV would be a divergence nobody
// caused, reported by the thing that exists to report real ones.
//
// Floats go in BY THEIR BITS, for the reason stated at the top of the .cpp: a
// tolerance is a decision about how far two runs may drift before it counts,
// which is the question the oracle exists to answer.
class Mixer {
public:
    explicit Mixer(uint64_t seed) : m_hash(seed) {}

    void Bytes(const void* data, size_t bytes);
    void Text(std::string_view text);

    void F32(float value);
    void F64(double value);
    void I64(int64_t value);
    void U64(uint64_t value);
    void Bool(bool value);

    uint64_t Value() const { return m_hash; }

    // NAMES THE NEXT WRITE in a breakdown (card HS17), so that a difference reads "score" and not "#3". No hash moves: a name is never
    // mixed. `name` is used by the next write and must outlive it. Writes of one name are told apart only by their order (the n-th of
    // one run against the n-th of the other), so give a row of like writes an index.
    Mixer& Named(const char* name) {
        m_name = name;
        m_indexed = false;
        return *this;
    }
    // The same for one of a row of like writes: "name[index]".
    Mixer& Named(const char* name, uint64_t index) {
        m_name = name;
        m_index = index;
        m_indexed = true;
        return *this;
    }

    // A second mixer for one record of a commutative sum, starting from `seed` exactly as Mixer(seed) does: in a breakdown what it is
    // given is listed under "<kind>[<id>]", beside this one's writes and never as part of them.
    Mixer Part(uint64_t seed, const char* kind, uint64_t id) const;
    Mixer Part(uint64_t seed, const char* kind, std::string_view id) const;

    // For Breakdown: every write from here on is also appended to `log`, its name behind `prefix`.
    void RecordInto(std::vector<Field>* log, std::string prefix);

private:
    void write(FieldType type, const void* data, size_t bytes);

    uint64_t m_hash;
    std::vector<Field>* m_log{nullptr};
    std::string m_prefix;
    const char* m_name{nullptr};
    uint64_t m_index{0};
    bool m_indexed{false};
    uint32_t m_writes{0};
    bool m_part{false};
};

// Everything a game wants in the oracle, folded into `out`.
//
// Called with the registry because a game's state usually hangs off it - a
// pointer or a struct in `registry.ctx()`, which is where this engine already
// keeps a layer's singletons.
using StateContributor = std::function<void(const entt::registry& registry, Mixer& out)>;

// Registers one under `name`, which is also its SEED.
//
// Seeded by name and ADDED to the total rather than folded in sequence, so the
// order contributors were registered in cannot change the answer - the same
// argument the entity walk makes about EnTT's iteration order, applied one
// level up. Two games in one process, or a registration moved between two
// translation units, must not read as a divergence.
//
// Returns false if the name is already registered. Global rather than
// per-registry, matching ComponentCodec: it maps a KIND of state to how it is
// read, and that does not change between two scenes.
bool RegisterContributor(std::string name, StateContributor contributor);

// Forgets every contributor. For tests, and for a game shutting down.
void ClearContributors();

// OPT-IN: widens the oracle to state a tick writes and a later tick reads that
// the default walk leaves out. Registers a contributor named "SupersonicExtended"
// that folds in each joint's `broken` flag (a joint that let go stays let go, and
// the next tick's solve reads it) and each body's `sleepPosition` (written when a
// body falls asleep and compared against its transform every tick after, to decide
// whether it was moved and must wake).
//
// Off by default and kept out of Compute for a reason that is not a preference:
// the default hash is what every recording, every baseline and kCanonical were
// made against, and folding more in would change all of them. A game that wants
// the wider oracle calls this once at start-up, accepts that its recordings are
// then made against it, and gets a replay that notices a joint breaking on a
// different tick or a body sleeping somewhere else. Returns false if it was
// already registered.
bool RegisterExtendedCoverage();

std::size_t ContributorCount();

// The names of the contributors, in the order they were registered (a checkpoint asks for a partner of each, core/RuntimeState.hpp).
std::vector<std::string> ContributorNames();

} // namespace StateHash
} // namespace Supersonic
