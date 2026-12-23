#include "core/TimeTravelDebugger.hpp"
#include "core/AudioLedger.hpp"

namespace Supersonic {

std::deque<FrameSnapshot> TimeTravelDebugger::s_history;
bool TimeTravelDebugger::s_isRewinding = false;
size_t TimeTravelDebugger::s_currentFrameIndex = 0;
size_t TimeTravelDebugger::s_lastRestoreCount = 0;

void TimeTravelDebugger::Clear() {
    // The rewind flag has to come down with the history. The checkbox that sets
    // it lives behind an early-return that fires when the history is empty, so
    // leaving it set after a Clear made it unreachable - and SupersonicApp gates
    // physics, audio, scripts, particles AND the recorder on !IsRewinding(), so
    // nothing could ever record a frame again. Play and Step stayed dead for the
    // rest of the session.
    s_isRewinding = false;
    s_history.clear();
    s_currentFrameIndex = 0;
    s_lastRestoreCount = 0;
}

void TimeTravelDebugger::RecordFrame(entt::registry& registry, float currentTime) {
    if (s_isRewinding) return;

    // Resuming after a scrub discards the branch that was rewound past. Without
    // this the old future stayed in the buffer and new frames were appended
    // behind it, so scrubbing crossed between two mutually exclusive histories.
    if (!s_history.empty() && s_currentFrameIndex + 1 < s_history.size()) {
        s_history.erase(s_history.begin() + static_cast<std::ptrdiff_t>(s_currentFrameIndex) + 1,
                        s_history.end());
    }

    FrameSnapshot snapshot;
    snapshot.timeStamp = currentTime;

    auto view = registry.view<TransformComponent>();
    for (auto entity : view) {
        const auto& transform = view.get<TransformComponent>(entity);

        EntityStateSnapshot state{};
        state.entity = entity;
        state.position = transform.position;
        state.rotation = transform.rotation;
        state.scale = transform.scale;

        // Velocity too, so rewinding a falling body actually rewinds its
        // motion instead of resuming with whatever velocity it had at the
        // moment the scrub ended.
        if (const auto* body = registry.try_get<RigidBodyComponent>(entity)) {
            state.velocity = body->velocity;
            state.angularVelocity = body->angularVelocity;
            state.hasRigidBody = true;
        }

        snapshot.entityStates.push_back(state);
    }

    s_history.push_back(std::move(snapshot));
    while (s_history.size() > MAX_HISTORY_FRAMES) {
        s_history.pop_front(); // O(1)
    }
    s_currentFrameIndex = s_history.size() - 1;
}

size_t TimeTravelDebugger::RestoreFrame(entt::registry& registry, size_t frameIndex) {
    if (frameIndex >= s_history.size()) return 0;

    // A rewind undoes ticks, and the ledger's entries were made by them: left alone the world resumes with sounds nobody asked for
    // in the tick it is back at (core/AudioLedger.hpp). The ledger has no history to rewind to, so it starts again, and the engine's
    // voices are stopped by the next AudioSystem::Update.
    AudioLedger::Reset(registry);

    size_t restored = 0;
    const auto& snapshot = s_history[frameIndex];
    for (const auto& state : snapshot.entityStates) {
        if (!registry.valid(state.entity)) continue;
        if (auto* transform = registry.try_get<TransformComponent>(state.entity)) {
            transform->position = state.position;
            transform->rotation = state.rotation;
            transform->scale = state.scale;
            ++restored;
        }
        if (state.hasRigidBody) {
            if (auto* body = registry.try_get<RigidBodyComponent>(state.entity)) {
                body->velocity = state.velocity;
                body->angularVelocity = state.angularVelocity;
            }
        }
    }

    s_currentFrameIndex = frameIndex;
    s_lastRestoreCount = restored;
    return restored;
}

} // namespace Supersonic
