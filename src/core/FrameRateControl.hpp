#pragma once

// FRAME RATE CONTROL: the most frames a second a game asks the loop to draw, by the names the `friction-fixed-tangent` line gave it.
//
// A second front door to the engine's one frame limiter (core/FrameLimiter.hpp), beside WindowControl::SetFrameRateLimit: what a game
// asked for last, through either, is what holds, and a cap set here is waited out where every other one is, at the END of an iteration,
// so the next frame reads its input after the wait. It is not a second limiter and keeps no schedule of its own. The simulation's tick
// is untouched: a capped frame runs more of them.
//
// Published in the registry context as `FrameRateControl*`, the way WindowControl* is and for the same reason, before any layer is
// attached:
//
//     if (auto* const* control = registry.ctx().find<FrameRateControl*>(); control && (*control)->Available()) {
//         (*control)->RequestCap(30);   // 0 takes the cap off again
//     }
//
// REQUESTS ARE DEFERRED, as WindowControl's are: latched here, in a class with no engine behind it, and applied by SupersonicApp in the
// next frame it runs. The last request before then wins. Nothing is remembered between runs. Main thread only.
//
// AVAILABLE except in a run this door never caps: one that must reproduce (--frames, --fixed-step, a screenshot, a recording or a
// replay) and a --hidden one (LaunchOptions::AllowsFrameCap). A request is then dropped, and a game that wants a row for it hides the
// row. That is narrower than WindowControl::SetFrameRateLimit, which only --fixed-step refuses.
//
// A request under FramePacer::kLowestCapFps (15) is raised to it and one over kMaxFrameLimit (1000) is lowered to it.

#include "core/FramePacer.hpp"
#include "core/LaunchOptions.hpp"

#include <string>
#include <string_view>

namespace Supersonic {

class FrameRateControl {
public:
    // Whether a request will be applied.
    bool Available() const { return m_available; }

    // The cap in force, in frames a second, 0 for none: the limiter's, whoever set it (this, WindowControl, the manifest or --max-fps),
    // as the engine last published it, so it follows a request by a frame.
    int AppliedCap() const { return m_appliedCap; }

    // What the game last asked for through this class (0, none, until it asks). The request, not the applied state: a menu that asks and
    // reads back in the same tick reads what it asked.
    int RequestedCap() const { return m_requestedCap; }

    // The swapchain's present mode ("Fifo", "FifoRelaxed", "Mailbox", ...), and whether it is one the display paces the loop under - where
    // a cap at or above the refresh rate changes nothing.
    const std::string& PresentModeName() const { return m_presentModeName; }
    bool PresentPaced() const { return IsDisplayPaced(m_presentModeName); }
    static bool IsDisplayPaced(std::string_view presentModeName) {
        return presentModeName == "Fifo" || presentModeName == "FifoRelaxed";
    }

    // Draw no more than `fps` frames a second; 0 or less takes the cap off.
    void RequestCap(int fps) {
        m_requestedCap = fps > 0 ? fps : 0;
        m_pending = true;
        m_asked = NextFrameLimitAsk();
    }

    // ---- The engine's side.

    // The loop's whole step, once at the engine's start (before any layer is attached) and then once a frame: a request latched since the
    // last one goes into the limiter, if this run is one that may be capped, and what is then in force is published. True when the request
    // changed the cap. `Limited` is anything with Limit() and SetLimit(uint32_t): the app hands its FrameLimiter, a suite a FramePacer.
    template <class Limited>
    bool Step(const LaunchOptions& run, Limited& limited, const std::string& presentModeName) {
        const bool available = run.AllowsFrameCap();
        const int before = static_cast<int>(limited.Limit());
        m_available = available;   // before the take: a request is only ever taken against this run's answer
        int fps = 0;
        if (TakeRequest(&fps)) limited.SetLimit(static_cast<uint32_t>(FramePacer::MendedCap(fps)));
        const int now = static_cast<int>(limited.Limit());
        Publish(available, now, presentModeName);
        return now != before;
    }

    // What the game reads: Step's second half.
    void Publish(bool available, int appliedCap, const std::string& presentModeName) {
        m_available = available;
        m_appliedCap = appliedCap;
        // Only when it changed: this runs every frame.
        if (m_presentModeName != presentModeName) m_presentModeName = presentModeName;
        if (!available) m_pending = false;   // nothing to ask: a request that arrived is dropped, not kept for later
    }
    // The other door's request, `ask` in the order of both (WindowControl::PresentRequests::limitAsk), was applied: an older one
    // latched here gives way to it, so that the one asked last wins.
    void SupersededBy(uint64_t ask) {
        if (ask > m_asked) m_pending = false;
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
    uint64_t m_asked{0};
    int m_appliedCap{0};
    int m_requestedCap{0};
    std::string m_presentModeName;
};

} // namespace Supersonic
