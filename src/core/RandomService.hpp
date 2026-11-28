#pragma once

#include "core/StateHash.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace Supersonic {

// The engine's random numbers, which are the same numbers on every machine.
//
// WHY IT IS NOT <random>. std::mt19937 is specified to the bit; the distributions that
// turn its words into floats and ranges are NOT: std::uniform_real_distribution and
// std::uniform_int_distribution are library-defined, and libstdc++, libc++ and the MSVC STL
// give different numbers from one engine state. The engine's only generator until this file was
// the particle system's std::mt19937 behind std::uniform_real_distribution, which is why a
// fountain on one platform was not the fountain on another (and why a simulation that drew from
// it could never have been replayed across them). Everything here is integer arithmetic on one
// 64-bit state and exact conversions on a power-of-two grid: no libm, no distribution object, so
// the output is a function of (seed, name, salt, draw index) on every compiler, library and CPU.
// tools/random_ref.py is a transcription in Python (arbitrary-precision integers, masked to 64
// bits) that printed the golden tables test_random pins; a row failing there means a compiler
// changed what an integer expression means, which would otherwise show up as a replay that stops
// reproducing on one machine.
//
// THE GENERATOR is SplitMix64: a 64-bit state moved by one odd constant, and a finaliser (two
// xor-shift-multiplies and a last xor-shift) that turns the state into the output. It is the
// ONE primitive for both uses this engine has for randomness. A STREAM is the state advanced one
// step per draw. A STATELESS draw - used where a count of draws would be frame-dependent, as the
// particle system's is - is the same finaliser applied to key + counter * gamma, which is exactly
// the counter-th output of a stream whose state started at `key`.

class RandomStream {
public:
    RandomStream() = default;
    explicit RandomStream(uint64_t state) : m_state(state) {}

    // The whole of the stream: one number. Saved, hashed and restored as that number.
    uint64_t State() const { return m_state; }
    void SetState(uint64_t state) { m_state = state; }

    uint64_t NextU64();

    // The HIGH 32 bits of NextU64. SplitMix64's low bits are as good as its high ones, but the
    // high word is what the float conversions below read, and one rule is easier to hold to than two.
    uint32_t NextU32() { return static_cast<uint32_t>(NextU64() >> 32); }

    // A float in [0, 1), half-open, from 24 bits: (u32 >> 8) * 2^-24. Every value is a multiple of
    // 2^-24 and exactly representable, so the conversion rounds nothing; the largest is 1 - 2^-24
    // and the result is never 1.0f.
    float Unit();

    // The same on 53 bits: (u64 >> 11) * 2^-53, in [0, 1), exact.
    double UnitDouble();

    // A float between a and b, in whichever order they come, CLOSED: both ends can be returned
    // and the result is always within [lo, hi]. The value is lo + Unit() * (hi - lo), which is one
    // IEEE multiply and one add (this engine builds with contraction off, so no compiler fuses them).
    // The sum can round up TO hi, which is why the interval is closed, and never past it, because
    // Unit() is never 1.0 (the argument is in RandomService.cpp and the test at the highest draw is
    // in test_random): use Unit() or IntRange where half-open matters.
    //
    // Draws NOTHING when a == b (and returns a), the convention Magic Portals' own random range
    // already follows, so a game moving onto this keeps its stream positions. A bound that is not
    // finite, or a span (hi - lo) past FLT_MAX, is a precondition violation: the answer is then
    // whatever IEEE arithmetic gives (an infinity, or a NaN when the draw is 0), the same on every
    // machine except for the payload bits of a NaN, which the hardware picks, and not a number to use.
    float Range(float a, float b);

    // Uniform in [0, bound), without bias: Lemire's multiply-shift on one 32-bit draw, with his
    // rejection threshold (2^32 mod bound) so every value has exactly the same number of words
    // that map to it. A bound of 0 or 1 returns 0 and draws nothing. The only draw count that
    // varies is the rejection loop, which is a function of the stream and so the same everywhere.
    uint32_t Below(uint32_t bound);

    // Uniform over the INCLUSIVE range [lo, hi], in whichever order they come, over the whole of
    // int: the span is computed in 64 bits, so (INT_MIN, INT_MAX) is a span of 2^32 and is answered
    // as lo + NextU32 (every 32-bit word is one value, no rejection), and nothing overflows. Draws
    // nothing when lo == hi. Integers only: there is no modulo here to be biased by.
    int IntRange(int lo, int hi);

    // True with probability p: Unit() < p. ALWAYS draws exactly one value, whatever p is, so that
    // a stream's position does not depend on a probability a script computed. p <= 0 is never
    // true, p >= 1 always is, and a NaN is false.
    bool Chance(float probability);

    // Fisher-Yates over a random-access range, drawing from the back: for i = n-1 down to 1,
    // swap element i with element Below(i + 1). Uniform over the permutations, and the same
    // permutation on every standard library because the draws and the swaps are. Fewer than 2^32
    // elements.
    template <class It>
    void Shuffle(It first, It last) {
        const auto count = static_cast<uint64_t>(std::distance(first, last));
        for (uint64_t i = count; i > 1; --i) {
            const uint32_t j = Below(static_cast<uint32_t>(i));
            std::iter_swap(first + static_cast<std::ptrdiff_t>(i - 1), first + static_cast<std::ptrdiff_t>(j));
        }
    }

private:
    uint64_t m_state{0};
};

// The streams of one world, and the one root seed they all grow from. Lives in the registry's
// context (RandomService::Get), is created by the first game or script that asks for a stream, and
// is folded into StateHash from the moment one exists.
//
// A STREAM is named, and optionally SALTED. The name is what the author calls it ("spawn",
// "loot"); the salt separates one entity's stream from another's of the same name, because the
// order a shared stream is drawn in across entities follows the registry's view order, which is a
// property of how components were added and removed and not of the world: a refactor of spawn
// order changes every draw from a SHARED stream, and a per-entity stream makes each entity's
// sequence independent of the others'. Use EntitySalt for the salt, never a handle. A stream is
// created lazily at Mix64(rootSeed ^ key), where the key is derived from the name and the salt, so
// it is a function of (root seed, name, salt) and of nothing that happened before: not the
// creation order, not how many scenes the process loaded.
//
// A STREAM LIVES UNTIL THE NEXT SCENE LOAD (or Reseed, PinRunSeed, FromBytes). Nothing drops a stream when
// its entity is destroyed: ids are never reused, so the stream of a destroyed entity stays in the map, in every
// StateHash::Compute fold and in ToBytes, until the scene is loaded again. A stream costs one map node and one
// mix per checkpoint, so a game that spawns and destroys many entities that each draw from a per-entity stream,
// or builds stream names from a counter, grows the map with the run. Keep the set of names small and fixed, give
// the draws of a crowd of short-lived entities to a shared stream, or take them statelessly with Hash(key,
// counter), which keeps nothing. (Dropping a destroyed entity's streams would be a deterministic engine rule, and
// it would change the hash of every run that destroys one; it is not done, and is recorded as open.)
//
// SINGLE-THREADED BY CONTRACT. A draw must come from the tick's own thread: a JobSystem job that
// drew from a named stream would make the result depend on thread timing, which the determinism
// rule forbids. Particle integration jobs do not draw (the spawn pass is serial and stateless).
class RandomService {
public:
    // The service in the registry's context, created on first use. A game that wants engine
    // randomness calls this; the engine itself never creates one (the particle system reads the
    // root seed through Find and draws statelessly, so engine emitters cannot move a hash).
    static RandomService& Get(entt::registry& registry);

    // The service if one exists, else null. Never creates.
    static RandomService* Find(entt::registry& registry);
    static const RandomService* Find(const entt::registry& registry);

    // --- the primitive, as pure functions -------------------------------------------------

    static constexpr uint64_t kGamma = 0x9E3779B97F4A7C15ull;

    // SplitMix64's finaliser: a bijection of the 64-bit integers that spreads every input bit
    // over every output bit.
    static uint64_t Mix64(uint64_t value);

    // The counter-th output of a stream whose state started at `key`: Mix64(key + counter * gamma).
    // Stateless, so a count of draws that depends on something outside the simulation (the frame
    // rate) never has to move a stream.
    static uint64_t Hash(uint64_t key, uint64_t counter);

    // The conversions Unit() and UnitDouble() make, on a 64-bit word (UnitFloat reads the high 32).
    static float UnitFloat(uint64_t bits);
    static double UnitDouble(uint64_t bits);

    // 64-bit FNV-1a of a name's bytes: the part of a stream's key the author chooses.
    static uint64_t NameKey(std::string_view name);

    // The key a stream lives under: Hash(NameKey(name), salt), so the unsalted stream (salt 0) and
    // every salted one of the same name are different streams.
    static uint64_t StreamKey(std::string_view name, uint64_t salt);

    // --- per-entity salts -----------------------------------------------------------------

    // Set on the salt of an entity that has no stable id, above the 53 bits an id can use, so a
    // slot's salt and an id's salt are never the same number.
    static constexpr uint64_t kIndexSaltFlag = uint64_t{1} << 62;

    // The salt of one entity's stream: its stable id (core/EntityIds.hpp) when it has one, and
    // otherwise kIndexSaltFlag | (EnTT index + 1). NEVER the handle: a handle packs an index and a
    // VERSION, the version counts how often the slot was recycled, and registry.clear() bumps every
    // one, so a handle-salted stream would be a function of how many scenes the process had loaded
    // (the bug StateHash's own keying fixed). An id survives a Stop after a run that destroyed and
    // created entities, an undo and a save; a slot does not (a slot is only the same after a clear
    // that followed a run with no destroy, in a fresh process). An entity that may be asked for a
    // stream before it is numbered gets its id first - EntityIds::AssignIfInUse - or its stream
    // changes the moment it does. Nonzero for every entity; an invalid or null one gets the
    // reserved salt kIndexSaltFlag, which no real entity has.
    static uint64_t EntitySalt(const entt::registry& registry, entt::entity entity);

    // --- streams --------------------------------------------------------------------------

    // The stream, created on first use from the root seed. The reference is valid until the next
    // call that can add a stream or drop them (Stream with a new name or salt, Reseed,
    // ResetStreams, FromBytes): take it, draw, let it go.
    RandomStream& Stream(std::string_view name, uint64_t salt = 0);

    // How many streams exist. Zero means the service folds nothing into the state hash.
    size_t StreamCount() const { return m_streams.size(); }

    // --- seeds ----------------------------------------------------------------------------

    // The seed every stream is created from. 0 until something sets it: determinism is the
    // default, and a run reproduces from nothing.
    uint64_t RootSeed() const { return m_rootSeed; }

    // Set the root and DROP every stream; they are created again, lazily, from the new root.
    // Allowed at any time, for a game that reseeds from simulation state (a level number, a tick).
    // It does not touch whether a seed was claimed or pinned.
    void Reseed(uint64_t seed);

    // For a game that wants a different run each time: say once, in OnAttach, what seed it wants
    // (from entropy, from a clock - the only place the wall clock may reach a simulation), and use
    // the number it is GIVEN BACK. Takes effect only while no stream exists and nothing has claimed
    // or pinned yet; it then sets the root, remembers the claim (ClaimedSeed, which a recording keeps,
    // InputRecording::hasSeed) and returns it. In every other case - a seed pinned by a replay, a
    // second claim, a stream already drawn from - it changes nothing, says so once, and returns the
    // seed the run was claimed with (the root in force when nothing was claimed). A game that keeps
    // its own copy of what it asked for, and not what came back, will use a seed the engine is not.
    //
    // THE CLAIM IS NOT THE ROOT. A game that numbers its levels claims once and derives each level's
    // root from the claim (Reseed). Its root is then the derived number and its claim is the number it
    // derived from, and the claim is what a recording keeps and a replay's ClaimRunSeed hands back: a
    // recording that kept the root would have the replayed game derive from the derived root.
    uint64_t ClaimRunSeed(uint64_t wanted);

    // For the app only: a replay's recorded seed. Sets the root AND the claimed seed to it and drops
    // every stream (as Reseed does, so a stream is always a function of the root it grew from), and
    // marks the seed pinned and claimed, so a ClaimRunSeed from the game that follows yields to it.
    void PinRunSeed(uint64_t seed);

    bool RunSeedClaimed() const { return m_claimed; }
    bool RunSeedPinned() const { return m_pinned; }

    // The seed the run was claimed with, or pinned to by a replay; 0 while nothing has claimed one
    // (RunSeedClaimed). Not the root once a game has reseeded from it. Not in the state hash: it says
    // how the run began, and what a tick will draw is already in the root and the streams.
    uint64_t ClaimedSeed() const { return m_claimedSeed; }

    // A scene load: drop every stream and keep the root seed and the claim, exactly as a load
    // gives the clock a fresh start. Stop then Play, and a level change, both draw again from the
    // seed. (A scene is what Play snapshots, so Play and Stop need no snapshot of this.)
    void ResetStreams() { m_streams.clear(); }

    // --- the state hash and bytes ---------------------------------------------------------

    // Folds the root seed, the stream count and the SUM of one mixed (key, state) per stream into
    // `out`. A sum, so the order streams were created in cannot matter, the argument the entity
    // walk makes about the registry's view order. StateHash::Compute calls this only when a stream
    // exists. The claimed and pinned flags are NOT folded: they describe how the seed arrived, not
    // what a tick will draw.
    void FoldInto(StateHash::Mixer& out) const;

    // The streams as bytes, sorted by key so the bytes are a function of the state and not of the
    // order they were made in, for a save-game or a rollback snapshot (S20, S26). FromBytes replaces
    // everything - root seed, claimed seed, flags, streams - and returns false, changing nothing, for
    // bytes that are not what ToBytes writes.
    std::string ToBytes() const;
    bool FromBytes(std::string_view bytes);

private:
    uint64_t m_rootSeed{0};
    uint64_t m_claimedSeed{0};   // 0 unless m_claimed
    bool m_claimed{false};
    bool m_pinned{false};
    bool m_warnedAboutClaim{false};

    // A std::map and not a hash table: nothing here may depend on a bucket order, and the one
    // place that walks every stream (ToBytes) wants them sorted anyway.
    std::map<uint64_t, RandomStream> m_streams;
};

} // namespace Supersonic
