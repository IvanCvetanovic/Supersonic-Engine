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
    // First wins, and a tick below the run is over: what a tick that has run was handed is not for a late or repeated datagram to change. A tick is taken from the one the run is at
    // (the floor) up to kMaxQueued ahead of it and no further, whatever else is queued: a queue bounded by a COUNT could be filled with ticks from far ahead of the run (a peer's flood,
    // or one that lies about its tick), after which the tick the run waits for was refused for want of room and the run waited for ever. With a window there are at most kMaxQueued
    // distinct ticks to hold, so the bound on memory is the same and the tick that is waited for always has its place.
    if (tick < m_floor || tick - m_floor >= kMaxQueued || m_queued.count(tick) != 0) {
        ++m_refused;
        return false;
    }
    m_queued.emplace(tick, std::move(input));
    return true;
}

bool QueuedInputProvider::BeginTick(entt::registry& registry, uint64_t runTick) {
    // The run is at `runTick`, so nothing below it can be handed again, and the window starts there: this is true whether or not the tick has arrived, and it is what lets a provider that
    // is put in mid-run (its floor is 0 and the run is at tick 2000) take the tick the run waits for instead of one 2000 behind it.
    AdvanceFloor(runTick);
    const auto found = m_queued.find(runTick);
    if (found == m_queued.end()) {
        ++m_missed;
        return false;
    }
    FeedTick(registry, found->second);
    m_last = std::move(found->second);   // the entry goes with the floor below
    ++m_handed;
    // The tick has run, and nothing at or below it can be handed again, so nothing there is kept: a queue that is behind the run holds only what it can still use.
    AdvanceFloor(runTick == UINT64_MAX ? runTick : runTick + 1);
    return true;
}

void QueuedInputProvider::AdvanceFloor(uint64_t floor) {
    m_floor = std::max(m_floor, floor);
    m_queued.erase(m_queued.begin(), m_queued.lower_bound(m_floor));
}

const char* QueuedInputProvider::Kind() const {
    return "queued";
}

RecordedInputProvider::RecordedInputProvider(InputRecording& recording, std::unique_ptr<TickInputProvider> inner)
    : m_recording(recording), m_inner(std::move(inner)), m_kind(std::string("recording ") + m_inner->Kind()) {
    for (const Input::TickInput& tick : m_recording.ticks) {
        for (const auto& [name, value] : tick.axes) m_axes.insert(name);
    }
}

bool RecordedInputProvider::BeginTick(entt::registry& registry, uint64_t runTick) {
    if (!m_inner->BeginTick(registry, runTick)) {
        // RecordingSession::Step takes a checkpoint before it asks; this one is of a tick that did not run.
        if (!m_recording.checkpoints.empty() && m_recording.checkpoints.back().tick == runTick) m_recording.checkpoints.pop_back();
        return false;
    }
    const Input::TickInput* const handed = m_inner->LastHanded();
    Input::TickInput written = handed != nullptr ? *handed : Input::TickInput{};
    std::set<std::string> named;
    for (const auto& [name, value] : written.axes) named.insert(name);
    for (const std::string& name : m_axes) {
        if (named.count(name) == 0) written.axes.emplace_back(name, 0.0f);
    }
    m_axes.insert(named.begin(), named.end());
    m_recording.ticks.push_back(std::move(written));
    return true;
}

} // namespace Supersonic
