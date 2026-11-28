#pragma once

// FRAME RATE CONTROL: the most frames a second a game asks the loop to draw.
//
// Left alone the loop goes as fast as the swapchain lets it: the display's refresh where it presents FIFO, and as fast as the
// machine can where it presents Mailbox. A game's options screen can put a ceiling on that - 30 to spare a battery, 60 on a
// loop nothing else paces - and the engine then waits at the top of each frame (FramePacer.hpp) before it reads the window's
// events, so what the frame acts on is read after the wait. The simulation's tick is untouched: a capped frame runs more of
// them.
//
// A CEILING ONLY. It cannot make a loop faster than its display or its GPU, and it changes neither the present mode nor the
// display's refresh rate (WindowControl::SetPreferredRefreshRate asks a phone for that).
//
// Published in the registry context as `FrameRateControl*`, the way WindowControl* is and for the same reason: the one place
// a layer can reach without the engine handing it another argument. It is there before any layer is attached.
//
//     if (auto* const* control = registry.ctx().find<FrameRateControl*>(); control && (*control)->Available()) {
//         (*control)->RequestCap(30);   // 0 takes the cap off again
//     }
//
// REQUESTS ARE DEFERRED, as WindowControl's are: they are latched here, in a class with no engine behind it (so the latching
// is testable without a window), and applied by SupersonicApp at the top of the next frame. The last request before then
// wins. Nothing is remembered between runs: a game that saves the player's pick asks again at its start. Main thread only.
//
// AVAILABLE except in a run that is never capped: one that must reproduce (--frames, --fixed-step, a screenshot, a recording
// or a replay) and a --hidden one. A request is then dropped, and a game that wants a row for it hides the row.
//
// THE LOWEST CAP is FramePacer::kLowestCapFps, 15, a number chosen for a 60 Hz tick: a request under it is raised to it. The
// loop runs at most five ticks in one frame and drops the time left over (SupersonicApp.cpp), so a game with a faster tick
// keeps its cap at a quarter of its tick rate or more (30 at 120 Hz). The engine does not check this: under a fifth of the
// tick rate such a game runs slow.

#include "core/FramePacer.hpp"
#include "core/LaunchOptions.hpp"

#include <string>
#include <string_view>

namespace Supersonic {

class FrameRateControl {
public:
    // Whether a request will be applied.
    bool Available() const { return m_available; }

    // The cap in force, in frames a second, 0 for none: what the engine last published, so it follows a request by a frame.
    // A request under FramePacer::kLowestCapFps is raised to it, and reads here as raised.
    int AppliedCap() const { return m_appliedCap; }

    // What the game last asked for (0, none, until it asks). The request, not the applied state: a menu that asks and reads
    // back in the same tick reads what it asked.
    int RequestedCap() const { return m_requestedCap; }

    // The swapchain's present mode ("Fifo", "FifoRelaxed", "Mailbox", ...), and whether it is one the display paces the loop
    // under - where a cap at or above the refresh rate changes nothing.
    const std::string& PresentModeName() const { return m_presentModeName; }
    bool PresentPaced() const { return IsDisplayPaced(m_presentModeName); }
    static bool IsDisplayPaced(std::string_view presentModeName) {
        return presentModeName == "Fifo" || presentModeName == "FifoRelaxed";
    }

    // Draw no more than `fps` frames a second; 0 or less takes the cap off.
    void RequestCap(int fps) {
        m_requestedCap = fps > 0 ? fps : 0;
        m_pending = true;
    }

    // ---- The engine's side.

    // The loop's whole step, once at the engine's start (before any layer is attached) and then at the top of every frame:
    // a request latched since the last one goes into the pacer, if this run is one that may be capped, and what is then in
    // force is published. True when the cap changed. Whether the run may be capped is read from its own flags here and
    // nowhere else, so it is a suite and not a window that holds a capture to never waiting.
    bool Step(const LaunchOptions& run, FramePacer& pacer, const std::string& presentModeName) {
        const bool available = run.AllowsFrameCap();
        const int before = pacer.Cap();
        m_available = available;   // before the take: a request is only ever taken against this run's answer
        int fps = 0;
        if (TakeRequest(&fps)) pacer.SetCap(fps);
        Publish(available, pacer.Cap(), presentModeName);
        return pacer.Cap() != before;
    }

    // What the game reads: Step's second half.
    void Publish(bool available, int appliedCap, const std::string& presentModeName) {
        m_available = available;
        m_appliedCap = appliedCap;
        // Only when it changed: this runs every frame.
        if (m_presentModeName != presentModeName) m_presentModeName = presentModeName;
        if (!available) m_pending = false;   // nothing to ask: a request that arrived is dropped, not kept for later
    }
    // The request latched since the last call, if there is one and it may be applied; taking it clears it.
    bool TakeRequest(int* outFps) {
        if (!m_pending || !m_available) return false;
        m_pending = false;
        if (outFps != nullptr) *outFps = m_requestedCap;
        return true;
    }

private:
    bool m_available{false};
    bool m_pending{false};
    int m_appliedCap{0};
    int m_requestedCap{0};
    std::string m_presentModeName;
};

} // namespace Supersonic
