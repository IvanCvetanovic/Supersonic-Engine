#pragma once

#include <cstdint>
#include <functional>
#include <utility>

#include "core/TimeControl.hpp"

namespace Supersonic {

// The accumulator that turns the time a frame took into the whole ticks it owes, and the one place the
// TimeControl dial (core/TimeControl.hpp) takes effect. Moved out of SupersonicApp::Run so that it can be
// tested, and so that a second driver of ticks (a test, a headless host, a lockstep session) runs the very
// same arithmetic instead of a copy of it.
//
// It used to be four statements spread down one function of a 2500-line file - a float in the app, its feed,
// the loop condition and the drop after the loop - and it existed ONLY as copies: the determinism suite
// carried "a transliteration of SupersonicApp's loop", and a game's suite carried another. A copy is a claim
// that two descriptions agree, and nothing compared them. tests/test_timecontrol.cpp keeps the old loop
// verbatim as an oracle and holds this class to it, bit for bit, with the dial at its defaults.
//
// THE FRAME, in the order the app calls it:
//
//     pacer.BeginFrame(time, delta, gameTick, clampedAway, grant);   // feed the accumulator
//     while (pacer.NextTick()) {                  // owes a whole tick, under the cap, not stopped
//         ... RecordingSession::Step; a `break` here leaves the tick uncounted ...
//         plan = pacer.BeginTick();               // what this tick runs (a hold), and `inTick`
//         ... one tick ...
//         pacer.EndTick();                        // pay for it
//     }
//     pacer.EndFrame();                           // write off what the cap refused, alpha, worldDelta
//
// NextTick only CHECKS. Whether a tick is run is the caller's to say by calling BeginTick and EndTick, so a
// tick that is abandoned before it is accepted (a replay that has run out of recorded ticks) is neither paid
// for nor counted, and leaves no side effect: BeginTick is where the dial is touched.
//
// WHAT IT DOES AND DOES NOT DO WITH TIME. The accumulator holds SIMULATED seconds: a frame's real delta,
// less any hit-stop it spent, times the scale. Real seconds are only ever read from the delta the app passes,
// and from the wall clock the budget below uses; neither reaches a tick. The 0.10 s clamp on a frame's
// delta, and the bookkeeping of the time it threw away, stay upstream of the pacer (ComputeFrameDelta, core/FrameTiming.hpp,
// which the app calls once a frame). The tick body is SimulationDriver::Simulate (core/SimulationDriver.hpp).
// The game tick is passed in every frame, because the app re-reads the clock's authored rate each frame (a
// scene load can change it).
//
// WHILE STOPPED (paused, a scale of 0, or a hit-stop pending) NO TICK RUNS, and the accumulator keeps only
// its FRACTION of one tick (std::fmod, which is exact), not counted as dropped. A stop starts from a whole
// tick for the reason a scene load does (SimulationDriver::ApplyPendingSceneLoad): time owed before it is not
// spent after it, so resuming never bursts, and alpha, which is that fraction over the tick, stays still
// while the world is frozen. A HOLD IS NOT A STOP: held ticks run (the layers tick under it), so a hold
// requested in tick k does not end the frame's ticks, where a hit-stop requested in tick k does.
class TickPacer {
public:
    // The most ticks a frame may run at a scale of 1 or less. A machine that cannot keep up is not helped by
    // catching up (the catch-up is more work, which makes the next frame later still), so the rest of what a
    // frame owes is written off at this count and COUNTED (Dropped()).
    static constexpr int kMaxTicksPerFrame = 5;

    // Above a scale of 1 the cap is ceil(5 * scale) (80 at 16x), so 4x does not turn into dropped time. The
    // ticks beyond the base five are allowed only while this much wall time has not been used since the
    // frame began, so a heavy scene at 16x ends the frame and drops the rest, counted like the cap's drop,
    // instead of running up to 80 ticks and freezing. The base five are never budgeted, so a scale of 1 or
    // less is the old loop to the bit. A guess: 25 ms is a bit over a frame at 60 Hz.
    static constexpr double kExtraTickBudgetSeconds = 0.025;

    // How many consecutive frames that ran no tick because of a pause or a scale of 0 are a run that nothing
    // is going to resume. A guess: ten seconds at 60 Hz.
    static constexpr uint32_t kReplayStallFrames = 600;

    // THE STALL GUARD'S RULE, as a pure function so that every one of its conditions is testable and the app holds
    // no logic of its own beside the call: a replay is STALLED (and the run is to fail) when it has been stopped
    // for kReplayStallFrames frames in a row, with NOBODY WATCHING (--frames was given: a person at a watched
    // replay can resume it, and is never failed), and with recorded ticks LEFT (a replay that has run out of
    // recording is idle, not stalled: nothing is paused, and failing it would fail every replay).
    static constexpr bool ReplayIsStalled(uint32_t stalledFrames, bool nobodyWatching, uint64_t tick,
                                          uint64_t recordedTicks) {
        return nobodyWatching && stalledFrames >= kReplayStallFrames && tick < recordedTicks;
    }

    // The wall clock, in seconds, that the extra-tick budget reads. Read ONLY when the frame's scale is
    // above 1, once at BeginFrame and once per tick beyond the base five, and never inside a tick. Unset
    // (the default, and what a --fixed-step run does) the budget is off and the number of ticks stays a
    // function of tick counts alone. A test injects its own, so a tick costs what the test says.
    using WallClock = std::function<double()>;
    void SetWallClock(WallClock now) { m_wallClock = std::move(now); }

    // Starts a frame. `unscaledDelta` is the frame's real seconds, already clamped by the app; `gameTick` the
    // length of one tick; `clampedAwaySeconds` the real time that clamp threw away, which is reported scaled
    // (ClampDropped). `grantOneTick` is the editor's Step: exactly one tick runs this frame, whatever the
    // display rate and even through a pause or a hit-stop, and the frame's real time is not fed.
    //
    // Publishes this frame's unscaledDelta, effectiveScale and unscaledSeconds to `time` and keeps the
    // reference until EndFrame.
    void BeginFrame(TimeControl& time, float unscaledDelta, float gameTick, double clampedAwaySeconds = 0.0,
                    bool grantOneTick = false);

    // Whether another tick is owed this frame: the accumulator holds a whole tick, the frame is under the cap
    // and the budget, and the dial is not stopped (re-read, so a hit-stop requested inside tick k ends the
    // frame's ticks after k). Changes nothing the simulation can see.
    bool NextTick();

    // The tick NextTick allowed begins: snapshots what it runs from the dial as it stands NOW, counts a
    // counted hold down by one, and marks the tick as running (TimeControl::inTick), so a hold requested
    // during tick k, after this point, holds exactly the next N ticks and is not eaten by k's own decrement.
    TimeControl::TickPlan BeginTick();

    // The tick has run: it is no longer running, and it is paid for and counted.
    void EndTick();

    // Ends the frame. A frame that hit its cap or its budget with time still owed writes the remainder off
    // (that is Dropped(), and the accumulator is emptied so the next frame does not run the cap again on time
    // already written off); a frame that ended stopped keeps a fraction of a tick instead. Then it derives
    // Alpha() and publishes the frame's worldDelta.
    void EndFrame();

    // Forgets what is owed and the stall count: a new scene starts from a whole tick, not from part of one.
    void Reset();

    // Ticks the frame has run, so far.
    int Ticks() const { return m_ticks; }

    // How far into the next tick the frame is, 0 to 1, as of EndFrame. What the renderer interpolates by
    // (SimulationClock::alpha). Does not move while the world is stopped.
    float Alpha() const { return m_alpha; }

    // Seconds the last EndFrame wrote off because the frame hit its cap or its budget; 0 for a frame that
    // did not. Simulated seconds.
    double Dropped() const { return m_dropped; }

    // The real time the app's delta clamp threw away this frame, converted to simulated seconds by the scale
    // in force (so a hitch while paused is not a loss, and one at 0.5x is half of one). Added to the clock's
    // droppedSeconds BEFORE the cap's own drop, in that order, as the inline loop did.
    double ClampDropped() const { return m_clampDropped; }

    // What is owed and not yet run, in seconds.
    float Accumulator() const { return m_accumulator; }
    // A restored checkpoint's remainder (core/RuntimeState.hpp), put back after the load's Reset, so that the next frame runs the ticks the saved run's would have.
    void RestoreAccumulator(float seconds) { m_accumulator = seconds; }

    // Whether the frame ended because the wall-time budget refused another tick (not the cap).
    bool BudgetCut() const { return m_budgetCut; }

    // Whether the dial was paused when the frame began. The app reads it to drop a click made in a pause
    // menu even when the menu's own OnUpdate resumed later in the same frame.
    bool FramePaused() const { return m_framePaused; }

    // Consecutive frames that ran no tick because the dial was paused or at a scale of 0. A hit-stop and a
    // counted hold expire by themselves and never advance it; any frame that is not paused resets it. The
    // app fails a --frames replay that reaches kReplayStallFrames with recorded ticks remaining: a run that
    // nothing will resume, which would otherwise end as "Replay reproduced X of N" with exit status 0.
    uint32_t StalledFrames() const { return m_stalledFrames; }

private:
    TimeControl* m_time{nullptr};
    WallClock m_wallClock;

    float m_accumulator{0.0f};
    float m_gameTick{1.0f / 60.0f};
    float m_feed{0.0f};            // what BeginFrame added: the frame's real seconds, spent hit-stop taken off, scaled
    int m_cap{kMaxTicksPerFrame};
    int m_ticks{0};
    bool m_grant{false};
    bool m_budgetCut{false};
    bool m_framePaused{false};
    bool m_lastTickHeld{false};    // the last tick that ran this frame was held
    double m_budgetStart{0.0};
    double m_dropped{0.0};
    double m_clampDropped{0.0};
    float m_alpha{0.0f};
    uint32_t m_stalledFrames{0};
};

} // namespace Supersonic
