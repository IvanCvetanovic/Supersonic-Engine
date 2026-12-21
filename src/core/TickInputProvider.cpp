#include "core/TickInputProvider.hpp"

#include "core/InputRecording.hpp"
#include "core/UIInput.hpp"
#include "core/ViewportInfo.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <utility>

namespace Supersonic {

// The statements below were the three branches of RecordingSession::Step, moved here with their order (S26, step 1). A replayed tick is fed in the order it always was: the
// actions and axes, the clicks, the toggles' and sliders' values, the viewport; a captured tick is read in the order it always was: the devices' input, the clicks, the
// values, the viewport.

void FeedTick(entt::registry& registry, const Input::TickInput& input) {
    Input::BeginReplayedTick(input);
    UIInput::BeginReplayedTickClicks(registry, input.clicked);
    // The toggles' and sliders' values and change edges, from the file and not from what the watcher did with the mouse since the last tick (S14).
    UIInput::BeginReplayedTickValues(registry, input.uiValues);

    // The rectangle the recorded frame was drawn into, which every screen position in that tick is relative to. Without it a session replayed in a window of another
    // size, or with the editor's panels dragged anywhere else, aims every click somewhere it was not aimed.
    BeginReplayedTickViewport(registry, input);
}

bool LiveInputProvider::BeginTick(entt::registry&, uint64_t) {
    return true;
}

const char* LiveInputProvider::Kind() const {
    return "live";
}

bool RecordingInputProvider::BeginTick(entt::registry& registry, uint64_t) {
    // Captured AFTER BeginTickInput and BeginTickClicks, which is what decides the edges this tick owns, and before anything reads them.
    Input::TickInput captured = Input::CaptureTickInput();
    captured.clicked = UIInput::ClicksThisTick(registry);
    captured.uiValues = UIInput::ValuesThisTick(registry);
    CaptureViewportInto(registry, captured);
    m_recording.ticks.push_back(std::move(captured));
    return true;
}

const char* RecordingInputProvider::Kind() const {
    return "recording";
}

bool ReplayingInputProvider::BeginTick(entt::registry& registry, uint64_t runTick) {
    // The session has refused a tick past the file before asking; this is the guard for a caller that has not, and it reads the file's own length.
    if (runTick >= static_cast<uint64_t>(m_recording.ticks.size())) return false;
    FeedTick(registry, m_recording.ticks[static_cast<size_t>(runTick)]);
    return true;
}

const char* ReplayingInputProvider::Kind() const {
    return "replaying";
}

bool QueuedInputProvider::Push(uint64_t tick, Input::TickInput input) {
    // First wins, and a tick at or below one handed is over: what a tick that has run was handed is not for a late or repeated datagram to change.
    if (tick < m_floor || m_queued.count(tick) != 0 || m_queued.size() >= kMaxQueued) {
        ++m_refused;
        return false;
    }
    m_queued.emplace(tick, std::move(input));
    return true;
}

bool QueuedInputProvider::BeginTick(entt::registry& registry, uint64_t runTick) {
    const auto found = m_queued.find(runTick);
    if (found == m_queued.end()) {
        ++m_missed;
        return false;
    }
    FeedTick(registry, found->second);
    ++m_handed;
    // Nothing at or below the tick that has run can be handed again, so nothing there is kept: a queue that is behind the run holds only what it can still use.
    m_floor = std::max(m_floor, runTick == UINT64_MAX ? runTick : runTick + 1);
    m_queued.erase(m_queued.begin(), m_queued.lower_bound(m_floor));
    return true;
}

const char* QueuedInputProvider::Kind() const {
    return "queued";
}

} // namespace Supersonic
