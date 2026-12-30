#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/FramePacer.hpp"

namespace Supersonic {

// What waits at the END of a frame to hold a rate (S9): FramePacer's arithmetic joined to a clock and a sleep. The pacer decides how
// long; this sleeps most of it with the platform's precise sleep, to a guard short of the deadline, and spins the rest with a yield
// so the wait can overshoot the deadline by a clock read and never undershoot it. The hooks are injected so a suite runs the whole
// thing against a made-up clock without waiting (tests/test_gameruntime.cpp); the defaults are the real ones.
//
// IT RUNS AT THE END OF THE ITERATION, after DrawFrame, never inside a tick: a sleep in a tick would hold up the world, and what a
// tick computes must not depend on the wall clock. It only changes when the next iteration begins, hence how many ticks the next
// frame owes (the accumulator pays them by the real elapsed time), never what a tick does. With no limit - the default - nothing
// here reads a clock or sleeps, and WorkSeconds is the delta it was given.
//
// CALIBRATION, once, the first time a limit is in force: eight sleeps of 1 ms through the same sleep the limiter uses, whose
// overshoots FramePacer::GuardSeconds turns into how early to stop sleeping. A machine whose sleeps are too coarse for the interval
// gets a guard that is most of it, and spins the whole wait, which costs a core; that is logged once.
class FrameLimiter {
public:
    struct Hooks {
        // Seconds on a monotonic clock. The same clock every call: it is the one the pacer's deadlines are on.
        std::function<double()> clock;
        // Sleeps about this long; may return late.
        std::function<void(double)> sleep;
        // The overshoots, in seconds, of a few 1 ms sleeps through `sleep`.
        std::function<std::vector<double>()> calibrate;
        // One step of the final spin.
        std::function<void()> yield;
    };

    // The real sleep, calibration and yield, and no clock: the app gives it the window's (SetClock) when the loop starts.
    FrameLimiter();
    explicit FrameLimiter(Hooks hooks);

    void SetClock(std::function<double()> clock) { m_hooks.clock = std::move(clock); }

    // 0 for none, else kMinFrameLimit..kMaxFrameLimit (anything else is none: the setters refuse it before it gets here). A
    // different limit starts a new schedule and a new count for the summary.
    void SetLimit(uint32_t hz);
    uint32_t Limit() const { return m_pacer.Limit(); }

    // Waits out what remains of this iteration's interval and notes how long it waited. Called once at the end of every
    // iteration, after the frame's work, whether or not a limit is set (it then notes a sleep of nothing). Returns the seconds
    // spent waiting (0 when none, with no limit, with no clock, or when the frame ran late); the calibration, on the first limited
    // call, is not part of the return but is part of what WorkSeconds takes off.
    double EndOfFrame();

    // The raw delta of the iteration that just ended, less the time the limiter spent at its end (its wait, and on the first limited
    // frame its calibration): what the iteration cost on the CPU's side. NOT what DynamicResolution is fed: the GPU draws during the
    // wait, so the controller gets the whole delta and is told the limit instead (SetFrameCap). The simulation gets the full real
    // time too. Kept across a change of limit, since the delta it is given was measured before the change.
    double WorkSeconds(double rawDelta) const { return m_pacer.WorkSeconds(rawDelta); }

    // Whether the wait is a spin because sleeping cannot be trusted at this interval, and the guard it was decided from.
    bool Spinning() const { return m_spinning; }
    double GuardSeconds() const { return m_guard; }

    // The line for the end of a --frames run, or empty when no limited frame was timed:
    // "Frame limit 30 Hz: 601 frames in 20.003 s from the first frame to the last, mean 33.338 ms, calibration 0.95 ms, spinning no".
    // The first frame waits for nothing, so the span is at least (frames - 1) / limit: that is the lower bound the checks assert.
    std::string Summary() const;

private:
    void calibrate();

    Hooks m_hooks;
    FramePacer m_pacer;
    bool m_calibrated{false};
    double m_guard{0.0};
    double m_medianOvershoot{0.0};
    double m_worstOvershoot{0.0};
    bool m_spinning{false};
    bool m_spinNoted{false};
};

} // namespace Supersonic
