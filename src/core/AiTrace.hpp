#pragma once

#include "core/AiBrain.hpp"
#include "core/Commands.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// UNIT AI, THE HISTORY (card HS9): what the watched agents did at their thinks, kept for a person or a bug report. Debug only: the world fills it
// (core/AiWorld.hpp, AiWorld::Trace) and NOTHING reads it back, so it is in no state hash, no checkpoint and no replay. With nothing watched it holds no buffer
// and costs a think one branch.
namespace Supersonic {

struct AiTraceStep {
    enum class Kind : uint8_t {
        Node = 0,        // a tree node was asked (index: the node) and answered
        Abort = 1,       // a reactive composite abandoned the child that was running (index: that node)
        Transition = 2,  // a state's transition was looked at (index: which of the state's): Success taken, Failure its conditions did not hold, Idle too early
        Enter = 3,       // a state's hook ran (index: the state), with what it answered
        Update = 4,
        Exit = 5,
    };
    Kind kind{Kind::Node};
    uint16_t index{0};
    AiStatus status{AiStatus::Idle};

    bool operator==(const AiTraceStep&) const = default;
};

struct AiTraceChange {
    uint16_t key{0};        // the brain's key (AiBrain::keys)
    bool byThink{false};    // written while the agent thought; else set by the game between thinks
    AiCell before{};
    AiCell after{};

    bool operator==(const AiTraceChange&) const = default;
};

struct AiTraceThink {
    uint64_t tick{0};        // the AiWorld's own count (AiContext::Tick)
    uint64_t run{0};         // SimulationClock::runTick while it thought (0 with no clock): checkpoint `run` of a replay is the world after that tick
    uint16_t brain{0};       // AiWorld::BrainData
    uint16_t fromState{0};   // a state machine: the state at the start of the think (the initial state at the first one)
    uint16_t state{0};       // and at its end
    AiStatus status{AiStatus::Idle};
    std::vector<AiTraceStep> steps;      // in the order they happened; a tree node before what it asked of its children
    std::vector<AiTraceChange> changes;  // the blackboard: set between thinks first, then written by this one
    std::vector<Command> commands;       // issued by its leaves

    void Reset();   // empties it, keeping the buffers
};

class AiTrace {
public:
    static constexpr size_t kDefaultThinks = 240;
    static constexpr size_t kMaxThinks = 65536;
    static constexpr size_t kMaxAgents = 1024;

    // False for id 0, for thinks 0 or past kMaxThinks, or with kMaxAgents already watched. Watching a watched agent starts its history over.
    bool Watch(uint64_t id, size_t thinks = kDefaultThinks);
    bool Unwatch(uint64_t id);
    void UnwatchAll() { m_rings.clear(); }
    bool Watching(uint64_t id) const { return find(id) != nullptr; }
    bool Empty() const { return m_rings.empty(); }
    std::vector<uint64_t> Watched() const;                      // ascending

    size_t Thinks(uint64_t id) const;                           // kept
    const AiTraceThink* Think(uint64_t id, size_t at) const;    // 0 the oldest; null past the end

    void Forget(uint64_t id);   // its thinks, not the watch
    void Clear();               // every agent's thinks, not the watches

    // For AiWorld: keeps `think`, with the blackboard changes worked out from the agent's values `before` and `after` the think. `think` is left with the
    // buffers of the think it replaced, so a full ring allocates nothing. Nothing for an id that is not watched.
    void Commit(uint64_t id, AiTraceThink& think, std::span<const AiCell> before, std::span<const AiCell> after);

private:
    struct Ring {
        uint64_t id{0};
        size_t capacity{0};
        size_t first{0};           // the oldest
        size_t count{0};
        std::vector<AiTraceThink> thinks;
        std::vector<AiCell> last;  // the values after the last think kept: what a change between thinks is measured from
        bool hasLast{false};
    };

    Ring* find(uint64_t id);
    const Ring* find(uint64_t id) const;

    std::vector<Ring> m_rings;   // ascending id
};

} // namespace Supersonic
