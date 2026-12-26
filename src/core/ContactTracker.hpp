#pragma once

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/PhysicsSystem.hpp"

namespace Supersonic {

// Turns a TICK's contact list into something a script can ask questions of.
//
// The tick, not the frame, and the distinction is the whole correctness of this
// file rather than a wording preference. Enter/Stay/Exit are a diff between two
// calls, so whatever period one call covers becomes the period the events are
// about - and a script reads them from inside a tick. Handed a frame's worth,
// the second tick of a frame sees the first tick's contacts as well as its own:
// a pair that touched and came apart inside one frame reports Stay and never
// Exit, while the identical two ticks spread over two frames report Exit
// correctly. The events would then depend on how fast the machine was drawing,
// which is the one thing a fixed tick exists to prevent.
//
// PhysicsSystem has always produced contacts. SupersonicApp accumulated them
// across the frame's fixed steps and handed them to the editor, which displayed
// a COUNT - and nothing else read them. A trigger volume therefore could not
// fire: the engine knew the player had entered it, computed the overlap, and
// threw the fact away. Non-resolving trigger volumes were a feature with no
// consumer.
//
// Two things have to be added to a raw contact list before gameplay can use it.
//
// It has to be indexed by entity, because a script runs per entity and asking
// "what did I touch" should not be a scan of every contact in the scene.
//
// And it has to be diffed against the previous frame, because "started
// touching" and "stopped touching" are the events games are written against.
// A list of what is currently overlapping cannot express either: a door that
// opens on Enter would re-open every frame, and one that closes on Exit would
// never close at all, because the contact is simply absent rather than reported
// as gone.
class ContactTracker {
public:
    enum class Phase : int {
        Enter = 0,  // first tick of this pair touching
        Stay  = 1,  // still touching
        Exit  = 2,  // touched last tick, not this one
    };

    struct Event {
        entt::entity other{entt::null};
        glm::vec3 normal{0.0f, 1.0f, 0.0f};
        // Whether the pair is a trigger (one of its colliders is a volume that reports and does not resolve). On an EXIT, what the last tick the pair touched said:
        // it used to be false there whatever the pair was (S1).
        bool isTrigger{false};
        Phase phase{Phase::Enter};

        // Appended in S1, and ZERO on an Exit, like its normal: the bodies are apart, so there is no place, no push and no closing speed to report.
        //   point         where the pair touched, from the FIRST record of the pair this tick (the same on both halves).
        //   impulse       the sum of every record's impulse for the pair this tick, which is the sum over the tick's physics substeps (a pair is a record per
        //                 substep it touches in). Mass x speed, not a force: divide by the tick's length for a mean force. 0 for a trigger and for a sleeper.
        //   approachSpeed the largest closing speed of any record this tick, and on an ENTER the larger of that and the speed the pair was seen closing at
        //                 just before it touched (see Update's `approaching`). A closing speed on the step the engine saw, never negative, about g x dt for a
        //                 resting pair: not an impact speed, and not a filter for one.
        glm::vec3 point{0.0f};
        float impulse{0.0f};
        float approachSpeed{0.0f};

        // Appended in HP14: what `other` is made of (core/SurfaceId.hpp), 0 for none and 0 on an Exit, like the point. A held tick keeps the Stay's.
        SurfaceId surface{kDefaultSurface};

        // Appended in HP12: the part of `other`'s compound collider and of this entity's own that touched, kNoPart for a collider that is one shape, and on an Exit.
        // An entity pair has ONE event a tick whatever its parts: a solid touch is reported over a trigger one, else the first. So a pair whose trigger part touched first
        // had its Enter then (isTrigger true), and a solid part that touches later arrives as a Stay with isTrigger false and its impulse, not as a second Enter. A game
        // that needs a solid Enter of its own reads isTrigger on every phase, or puts the sensor on an entity of its own, which is a pair of its own.
        uint32_t part{kNoPart};
        uint32_t selfPart{kNoPart};
    };

    // How many consecutive ticks a pair may be in neither list and not touching before its approach memory is forgotten (S1), AT LEAST: the window is a time (below), and
    // this is what it is at every tick of 1/64 s or longer. Measured, not chosen by feel (by a probe kept outside the repository, not by test_physics's sweep, which has twelve heights around 3 m): the longest silence between a
    // restitution-0 ball's last record and its first overlap over 700 drops of 0.3 to 26 m (speeds to 22 m/s, 60 Hz) is 15 ticks, and the bound it follows is sqrt(2 v / (g dt)) ticks (the gap a stopped body is left at
    // is at most its speed x dt, and gravity closes it as a fall from rest), 19 ticks at 30 m/s and 31 at 80 m/s. 32 covers those with room and is half a second at 64 Hz.
    // test_physics holds the window: its arithmetic (32 at 64 Hz and slower, 60 at 120 Hz, 240 at 480 Hz) and a sweep that must bridge the silence of a ball shot down at 70 m/s
    // (20 ticks and more at 60 Hz) and of drops at 480 Hz (more than 32 ticks), so neither a shorter window nor a window in ticks only passes it.
    static constexpr int kApproachMemoryTicks = 32;

    // A tick is shorter than 1/60 s on a scene that sets a TickRate (held to 1..480), and the silence is NOT a number of ticks: it is about sqrt(2 v dt / g) SECONDS, which
    // shrinks as the tick does, so as a count of ticks it grows (a 20 m drop is silent for 21 ticks at 60 Hz and 44 at 480; the review's probe: the 32-tick memory read the
    // braked speed on 4 of 119 drops at 240 Hz and 43 of 119 at 480). The window is therefore the larger of kApproachMemoryTicks and this many seconds (half a second:
    // 80 m/s is 0.52 s at 60 Hz, which the 32 ticks cover, and 0.18 s at 480 Hz), held to kMaxApproachMemoryTicks so that a nonsense tick cannot make it an int that
    // overflows. A tracker nobody told the tick's length (SetTickSeconds) has the 32.
    static constexpr float kApproachMemorySeconds = 0.5f;
    static constexpr int kMaxApproachMemoryTicks = 1024;

    // The length of the tick, in seconds, as the driver applies it before each Update (the same statement that applies SetSortedExits). A value that is not a length
    // (zero, negative, NaN, an infinity) is the default window. Not state of the world: a configuration of this tracker, kept by Clear().
    void SetTickSeconds(float seconds) { m_tickSeconds = seconds; }

    // How many silent ticks the memory outlives a pair's last record by, for the tick length given: max(kApproachMemoryTicks, ceil(kApproachMemorySeconds / tick)).
    int ApproachMemoryTicks() const;

    // Call once per TICK with everything that touched during that tick, and
    // nothing from any other. Both halves of each pair get an event, with the
    // normal flipped for the second, so a script always reads a normal pointing
    // away from itself.
    //
    // `approaching` (S1) is the same tick's list of pairs the solver saw coming (PhysicsSystem::Update's outApproaching, accumulated over the tick's substeps as
    // `contacts` is), and is only ever read for ONE thing: the closing speed of a pair that ENTERS. A pair the solver brakes before it touches (a combined
    // restitution of 0 stops it dead short of the surface, and gravity then walks it the rest of the way) reads the braked speed when it first overlaps; this keeps the
    // speed from before the brake. The memory of a pair is the largest speed seen while it kept appearing in the list, and it outlives its last record by
    // ApproachMemoryTicks() ticks of the pair being in NEITHER list (half a second of the tick set by SetTickSeconds, and never fewer than kApproachMemoryTicks): a
    // stopped body has no reach any more (its margin is its own speed), so it can be out of sight for several ticks while it creeps in, and a memory that forgot it
    // after one tick (the first design) read the braked speed on about four drops in ten (a probe of 700 drops, kept outside the repository with the card's evidence: silences of
    // up to 15 ticks at speeds up to 22 m/s, a restitution-0 ball, at 60 Hz; what test_physics holds is the window itself, over 12 landing phases, at 60 to 480 Hz and for a ball
    // shot down at 70 m/s). The Enter spends it; a Stay, a Clear and a pair that is touching in the same tick do not read it; and it never decides a
    // phase, a normal or whether an event exists.
    //
    // THE LIMIT, stated: the memory is a heuristic about ONE approach. A body that stopped approaching for good (it was held, it was moved away) and touches the same
    // other body within ApproachMemoryTicks() ticks reads the speed it had before it stopped. That is the price of not knowing why a pair went quiet, and it is bounded.
    void Update(const std::vector<PhysicsSystem::Contact>& contacts,
                const std::vector<PhysicsSystem::Contact>& approaching = {});

    // A tick on which NOTHING MOVED: the world is held (TimeControl), so the engine's physics did not run and the
    // tracker is not fed - an empty list would report Exit for every pair that is merely held. Layers still tick
    // under a hold and read this through the registry, so what it holds now is what they see, and it used to be
    // the last real tick's events untouched: an Enter was delivered again on every held tick.
    //
    // Every pair that was touching still is, so each is reported as Stay and nothing else: an Enter or an Exit is
    // an edge, it was delivered by the tick that reported it, and a held tick says nothing new. The pair set is
    // not touched, so the first real tick after the hold diffs against the pairs the hold began with (a Stay for
    // a pair still touching, an Exit for one that came apart). Idempotent: any number of held ticks in a row.
    void HoldTick();

    // Whether Exit events come out in ascending pair order. Off, they come out in
    // the iteration order of the set of last tick's pairs - which differs between
    // C++ libraries, and a script reads events by index. See
    // PhysicsSettings::sortedContactExits, which the app applies before each tick.
    void SetSortedExits(bool sorted) { m_sortedExits = sorted; }
    bool SortedExits() const { return m_sortedExits; }

    // Whether Exit events come out in the order their pairs were first seen the tick before (card HS18), which is the order the contacts came in: the
    // broad phase's sweep along x with the gather order breaking a tie, and the gather order is by stable id when PhysicsSettings::canonicalOrder is on, which
    // the driver applies with this. So it does not depend on history, and it is not id order. It wins over SetSortedExits (that order is the handles', which are
    // history). A configuration, like SetSortedExits: kept by Clear().
    void SetCanonicalExits(bool canonical) { m_canonicalExits = canonical; }

    const std::vector<Event>* For(entt::entity entity) const;
    size_t CountFor(entt::entity entity) const;

    // Drops everything, including the previous frame's pairs, so the next
    // Update reports Enter rather than Stay. Needed on Stop and on scene load:
    // carrying pairs across would report an exit for entities that no longer
    // exist, or a stay for a pair that is only touching in the new scene.
    void Clear();

    size_t TrackedEntityCount() const { return m_events.size(); }

    // What a checkpoint carries (core/RuntimeState.hpp): this tick's events, the pairs that were touching with the ORDER the next exit walk takes them in, the trigger pairs, the
    // remembered approaches and the two sets' bucket counts (the walk's order in later ticks follows from them). Restore leaves the next walk in the saved order; with
    // SetSortedExits the order does not matter.
    struct SavedState {
        struct Entry {
            entt::entity self{entt::null};
            std::vector<Event> events;
        };
        struct Pending {
            uint64_t pair{0};
            float speed{0.0f};
            int silentTicks{0};
        };
        std::vector<Entry> events;               // by entity, ascending
        std::vector<uint64_t> previous;          // in the order the next exit walk takes them
        std::vector<uint64_t> previousTriggers;  // ascending: only looked up
        std::vector<Pending> pending;            // by pair, ascending
        uint64_t previousBuckets{0};
        uint64_t currentBuckets{0};
    };
    SavedState Save() const;
    void Restore(const SavedState& state);

private:
    // Ordered so the key is the same whichever way round the pair arrives.
    using PairKey = uint64_t;
    static PairKey keyFor(entt::entity a, entt::entity b);

    std::unordered_map<entt::entity, std::vector<Event>> m_events;
    std::unordered_set<PairKey> m_previous;
    std::unordered_set<PairKey> m_current;

    // Lookup only: the pairs of last tick that were triggers (the flag of the first record of the pair that tick), so an Exit can say what the pair was.
    std::unordered_set<PairKey> m_previousTriggers;

    // Lookup only, and never walked to produce an event (it is walked once an Update, to age it, and what that builds does not depend on the order): the largest
    // closing speed of each pair that was on the approaching list and has not touched since, and for how many ticks it has now been in neither list. m_previous and
    // m_current above are exactly what they were, because the Exit walk iterates m_previous and the recordings on disk were made against that order.
    struct Approach {
        float speed{0.0f};
        int silentTicks{0};
    };
    std::unordered_map<PairKey, Approach> m_pending;
    // The order a restored tracker's next exit walk takes, and nothing else: empty once that walk has run (the sets' own order follows from then on).
    std::vector<PairKey> m_resumeOrder;

    bool m_sortedExits{false};
    bool m_canonicalExits{false};
    // Last tick's pairs in the order they were first seen: what SetCanonicalExits walks, and what a checkpoint of such a tracker carries. Kept whatever the
    // switches say, so that turning one on finds it.
    std::vector<PairKey> m_previousOrder;
    float m_tickSeconds{0.0f};   // 0: not told, which is the 32-tick window
};

} // namespace Supersonic
