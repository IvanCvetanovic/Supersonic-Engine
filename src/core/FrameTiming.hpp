#pragma once

#include <algorithm>

namespace Supersonic {

// A frame longer than this is treated as a hitch rather than elapsed time.
// Dragging the title bar on Win32 blocks glfwPollEvents inside the modal
// move/size loop, which used to hand physics a two-second delta.
inline constexpr float kMaxFrameDelta = 0.10f;

// What one iteration of the frame loop makes of its two clock readings.
//
// These were three statements in the middle of SupersonicApp::Run, in the same 1500-line function as the window and the
// swapchain, so the one piece of the loop's arithmetic that a player's frame rate reaches could be exercised by nothing but a
// free-running run of the whole app. (Every pin, replay, trace, picture and speed run is --fixed-step, where the clamp is not in
// force at all; four launches of tools/check.sh validation are not, and do take the free-running branch, but none of them looks
// at what it computes.) As a function of its three arguments it is held, bit for bit, against a verbatim copy of the old
// statements over ten thousand generated frames (tests/test_simdriver.cpp, LegacyFrameDelta), and Run's CALL of it is held by a
// source-text case.
struct FrameDelta {
    // The elapsed seconds between the two readings as the app measured them: a float, signed (a clock that went backwards is
    // negative here), unclamped, and NOT replaced by the fixed step. The perf sample reports it, because the readout must say
    // what the player saw, and the frame limiter takes its work seconds from it. The clamp below works on it too, and all three
    // use the one value: Run replaces the earlier reading right after the call, so a reader that worked it out again would read 0.
    float rawDelta{0.0f};

    // What the simulation is fed this frame: the authored fixed step when one is in force, otherwise rawDelta clamped to
    // [0, kMaxFrameDelta].
    float deltaTime{0.0f};

    // The seconds the clamp threw away: rawDelta less kMaxFrameDelta for a free-running frame longer than that, 0 for every
    // other frame and always 0 under a fixed step (there the step is fed whatever the frame really took, and nothing is
    // discarded). It is a double of a float difference, as it always was. TickPacer::BeginFrame takes it (scaled by the time
    // scale) and the app adds it to the clock's droppedSeconds, so a run that lost time here says so.
    double clampedAway{0.0};
};

// The frame's delta from the clock reading that ends it (currentTime) and the one that began it (lastTime), in seconds, and the
// authored step of a --fixed-step run (LaunchOptions::fixedDelta, 0 for none).
//
// THE ELAPSED TIME IS TAKEN IN DOUBLE AND CAST TO FLOAT ONCE, after the subtraction. A float holds a clock an hour into a run
// to about a quarter of a millisecond, so the readings cast first would make a 16 ms frame 15.9 or 16.1 ms.
//
// A CONSTANT DELTA WHEN ASKED FOR, so a run reproduces: the simulation is already deterministic given a tick count, and this is
// what pins the tick count. Only the SIMULATION is pinned. The profiler still measures real elapsed time per zone, so a
// fixed-step run still says truthfully how long the work took, it just always does the same amount of it.
//
// TIME THE CLAMP THREW AWAY is the older of the two leaks and the easier to miss. A frame longer than kMaxFrameDelta is treated
// as a hitch and its excess never reaches the accumulator at all, so fixing only the tick loop's own drop would close the
// visible half and leave this one, and a run that lost a second here would still report that it lost nothing.
//
// A fixedDelta that is not above 0 is not a step, and the two tests below are spelled as the app had them (`> 0` for the step,
// `<= 0` for the clamp's report): for a NaN neither holds, so such a delta is clamped and reports nothing. LaunchOptions never
// produces one; the spelling is kept so that the function is the old statements and not a tidier cousin.
//
// PURE: no wall clock is read here (the caller reads the window's, once per frame) and nothing is stored, so a pump that is not
// the app (a test, a headless host) gets the very arithmetic the app runs.
[[nodiscard]] inline FrameDelta ComputeFrameDelta(double currentTime, double lastTime, float fixedDelta) {
    FrameDelta out;
    out.rawDelta = static_cast<float>(currentTime - lastTime);
    out.deltaTime = fixedDelta > 0.0f ? fixedDelta : std::clamp(out.rawDelta, 0.0f, kMaxFrameDelta);
    out.clampedAway = (fixedDelta <= 0.0f && out.rawDelta > kMaxFrameDelta)
                          ? static_cast<double>(out.rawDelta - kMaxFrameDelta)
                          : 0.0;
    return out;
}

} // namespace Supersonic
