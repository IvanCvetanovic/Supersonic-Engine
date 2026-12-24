#include "core/EventQueue.hpp"

#include "core/EntityIds.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <cstring>

namespace Supersonic::EventQueue {

namespace {

// The queue's state, in the registry's context. Not a type anything outside this file reaches: every
// access goes through the functions in the header.
struct State {
    std::vector<Event> pending;
    std::vector<Event> current;
    bool inTick{false};
    // The scene generation last announced with a SCENE_LOADED. 0 is "none yet", which is also what a
    // registry that has loaded nothing reads as, so it announces nothing.
    uint64_t deliveredGeneration{0};
    uint64_t dropped{0};
    // Log once, not once per call: a per-frame emitter would otherwise write a line per frame per call.
    // Both are re-armed by BeginTick, so the line is once per tick boundary: at most once per frame in the
    // app, and a frame that runs no tick re-arms nothing and logs nothing more.
    bool loggedOutsideTick{false};
    bool loggedFull{false};
};

State& stateFor(entt::registry& registry) {
    if (auto* existing = registry.ctx().find<State>()) return *existing;
    return registry.ctx().emplace<State>();
}

const State* stateOf(const entt::registry& registry) {
    return registry.ctx().find<const State>();
}

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// The delivery key: (source, target, kind, name, value[0..3] by bit pattern), ascending. Total over
// the record, so two events that compare equal are the same event byte for byte; bit patterns and not
// numeric order, so a NaN or a negative zero is placed like anything else and the sort is well defined.
bool deliveredBefore(const Event& a, const Event& b) {
    if (a.source != b.source) return a.source < b.source;
    if (a.target != b.target) return a.target < b.target;
    if (a.kind != b.kind) return a.kind < b.kind;
    if (a.name != b.name) return a.name < b.name;
    for (int i = 0; i < 4; ++i) {
        const uint32_t x = bitsOf(a.value[i]);
        const uint32_t y = bitsOf(b.value[i]);
        if (x != y) return x < y;
    }
    return false;
}

const std::vector<Event>& noEvents() {
    static const std::vector<Event> kNone;
    return kNone;
}

} // namespace

bool Emit(entt::registry& registry, const Event& event) {
    State& state = stateFor(registry);

    if (!state.inTick) {
        ++state.dropped;
        if (!state.loggedOutsideTick) {
            state.loggedOutsideTick = true;
            SUPERSONIC_LOG_WARN("EventQueue")
                << "An event was emitted outside a tick and refused. Emit is legal only from tick code (a "
                   "script, or a layer's OnFixedUpdate): OnUpdate runs once per frame, so an event emitted "
                   "there would be delivered on a tick that depends on the frame rate. A frame-origin source "
                   "latches per tick and emits from the tick. Logged once per tick boundary; Dropped() counts them all.";
        }
        return false;
    }

    if (state.pending.size() >= kMaxPerTick) {
        ++state.dropped;
        if (!state.loggedFull) {
            state.loggedFull = true;
            SUPERSONIC_LOG_WARN("EventQueue")
                << "The event queue is full (" << kMaxPerTick << " events in one tick); the rest of this "
                   "tick's events are dropped, newest first. Which are kept depends on the order they were "
                   "emitted in, which is the one place delivery is not order-independent.";
        }
        return false;
    }

    state.pending.push_back(event);
    return true;
}

const std::vector<Event>& Current(const entt::registry& registry) {
    const State* state = stateOf(registry);
    return state != nullptr ? state->current : noEvents();
}

const std::vector<Event>& Pending(const entt::registry& registry) {
    const State* state = stateOf(registry);
    return state != nullptr ? state->pending : noEvents();
}

void BeginTick(entt::registry& registry, bool held) {
    State& state = stateFor(registry);
    state.inTick = true;
    state.loggedOutsideTick = false;
    state.loggedFull = false;

    if (held) {
        // A HELD TICK DELIVERS NOTHING AND KEEPS WHAT IS PENDING (core/EventQueue.hpp). The scripts are skipped
        // under a world hold, so delivering now would hand the events to the layers alone and EndTick would
        // clear them before any script could read them. Pending stays where it is, hashed as it always is, and
        // an event a layer emits during the tick joins it; the first tick after the hold delivers it all. The
        // scene generation is not looked at either, so a SCENE_LOADED that is owed is announced then.
        state.current.clear();
        return;
    }

    // What was emitted last tick becomes what this one reads, in the total order. Moved, so pending
    // is empty for this tick's own emits (and the bound is per tick).
    state.current = std::move(state.pending);
    state.pending.clear();
    std::sort(state.current.begin(), state.current.end(), deliveredBefore);

    // The scene was replaced since a tick last looked: say so once, FIRST, however many replacements
    // there were. Derived from the generation and stored nowhere but here (it is not pending, so it is
    // not in the hash), so a game that never reads events pays this one comparison.
    const auto* generation = registry.ctx().find<const SceneGeneration>();
    const uint64_t now = generation != nullptr ? generation->value : 0;
    if (now != state.deliveredGeneration) {
        state.deliveredGeneration = now;
        Event loaded;
        loaded.kind = kSceneLoaded;
        state.current.insert(state.current.begin(), loaded);
    }
}

void EndTick(entt::registry& registry) {
    State& state = stateFor(registry);
    state.current.clear();
    state.inTick = false;
}

bool InTick(const entt::registry& registry) {
    const State* state = stateOf(registry);
    return state != nullptr && state->inTick;
}

bool SceneLoadedOwed(const entt::registry& registry) {
    const State* state = stateOf(registry);
    const auto* generation = registry.ctx().find<const SceneGeneration>();
    const uint64_t now = generation != nullptr ? generation->value : 0;
    return now != (state != nullptr ? state->deliveredGeneration : 0);
}

void Restore(entt::registry& registry, std::vector<Event> pending, bool sceneLoadedOwed) {
    State& state = stateFor(registry);
    state.pending = std::move(pending);
    state.current.clear();
    const auto* generation = registry.ctx().find<const SceneGeneration>();
    const uint64_t now = generation != nullptr ? generation->value : 0;
    state.deliveredGeneration = sceneLoadedOwed ? 0 : now;   // a loaded scene's generation is at least 1, so 0 is never it
}

void Clear(entt::registry& registry) {
    if (auto* state = registry.ctx().find<State>()) {
        state->pending.clear();
        state->current.clear();
    }
}

uint32_t NameId(std::string_view name) {
    uint32_t hash = 2166136261u;
    for (const char c : name) {
        hash ^= static_cast<uint32_t>(static_cast<unsigned char>(c));
        hash *= 16777619u;
    }
    return hash;
}

uint64_t Dropped(const entt::registry& registry) {
    const State* state = stateOf(registry);
    return state != nullptr ? state->dropped : 0;
}

} // namespace Supersonic::EventQueue
