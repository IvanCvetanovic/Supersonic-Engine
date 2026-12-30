#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace Supersonic {

// The frame-rate limiter's arithmetic, and nothing else: no clock is read and nothing sleeps in this file. The caller hands in
// the time ("now", in seconds, on whatever monotonic clock it chooses, the same one every call) and is told how long to wait;
// what waits, and how, is src/platform/PreciseSleep.hpp and the end of SupersonicApp's iteration. Pure, so a test steps it with
// a made-up clock.
//
// A LIMIT is a rate between kMinFrameLimit and kMaxFrameLimit, or 0 for none (the default, and today's behaviour). Why 15 and
// not 10: a 10 Hz interval equals the app's 0.10 s clamp on a frame's delta (kMaxFrameDelta), so any overshoot of a sleep would
// be clamped and its excess added to droppedSeconds; at 15 Hz the interval is 66.7 ms and 33 ms of overshoot still stays under it.
constexpr uint32_t kMinFrameLimit = 15;
constexpr uint32_t kMaxFrameLimit = 1000;

// The order of the requests for a frame limit across both doors (WindowControl::SetFrameRateLimit and
// FrameRateControl::RequestCap), so that the one asked last wins when both ask before one frame. Main thread only, as they are.
inline uint64_t NextFrameLimitAsk() {
    static uint64_t asks = 0;
    return ++asks;
}

class FramePacer {
public:
    // 0 or kMinFrameLimit..kMaxFrameLimit. The setters a game and a flag go through refuse anything else with a message; a value
    // that gets here anyway is NO LIMIT, the safe direction (a typo must never slow a game down).
    static constexpr bool IsValidLimit(uint32_t hz) { return hz == 0 || (hz >= kMinFrameLimit && hz <= kMaxFrameLimit); }

    // A different limit starts a new schedule: the next call to SecondsToWait is the first, and waits for nothing.
    void SetLimit(uint32_t hz) {
        const uint32_t limit = IsValidLimit(hz) ? hz : 0;
        if (limit != m_limit) {
            m_limit = limit;
            m_started = false;
        }
    }
    uint32_t Limit() const { return m_limit; }

    // The names the `friction-fixed-tangent` line gave the same things (core/FrameRateControl.hpp): a cap in whole frames a second, asked
    // for and read back as an int. MendedCap is what a request for `fps` becomes: 0 (none) for 0 or less, else within the valid limits.
    static constexpr int kLowestCapFps = static_cast<int>(kMinFrameLimit);
    static constexpr int MendedCap(int fps) {
        return fps <= 0 ? 0 : std::clamp(fps, kLowestCapFps, static_cast<int>(kMaxFrameLimit));
    }
    void SetCap(int fps) { SetLimit(static_cast<uint32_t>(MendedCap(fps))); }
    int Cap() const { return static_cast<int>(m_limit); }
    // The time one frame is to take at the limit, in seconds; 0 with no limit.
    double Interval() const { return m_limit == 0 ? 0.0 : 1.0 / static_cast<double>(m_limit); }

    // Forgets the schedule and the last sleep: a new run, or a stretch of time that was not the loop's (a scene load, a window
    // brought back from the background) that must not be paid back. `now` is accepted for the day a schedule wants it and
    // unused today.
    void Reset(double now) {
        (void)now;
        m_started = false;
        m_lastSleep = 0.0;
        m_calls = 0;
    }

    // How long the end of this iteration is to wait, called ONCE per iteration after the frame's work, with the time it finished.
    //
    // The first call after a Reset (or a new limit) sets the deadline to `now` and waits for nothing: there is no frame before
    // it to space it from. After that each deadline is the PREVIOUS DEADLINE plus one interval, never `now` plus one, so a sleep
    // that overshot by a millisecond does not push every later frame back by it: the rate does not drift. A frame that ends past
    // that deadline by less than one interval waits for nothing and keeps the schedule, so the next wait is shorter and the rate
    // holds. Past it by more than one interval the frame is LATE: the deadline moves to `now` and nothing is waited for, so a
    // hitch is not paid back as a burst of unwaited frames. Never negative; 0 with no limit (and no schedule is kept).
    double SecondsToWait(double now) {
        if (m_limit == 0) return 0.0;
        const double interval = Interval();
        if (!m_started) {
            m_started = true;
            m_deadline = now;
            m_firstCall = now;
            m_calls = 1;
            return 0.0;
        }
        ++m_calls;
        double next = m_deadline + interval;
        if (now > next + interval) {
            // Late by more than a whole interval: respace from here.
            m_deadline = now;
            return 0.0;
        }
        m_deadline = next;
        return std::max(0.0, next - now);
    }

    // What the limiter really spent at the end of the iteration (0 when nothing): its wait and, on the first limited frame, its
    // calibration. That is what the next iteration's raw delta contains and WorkSeconds takes off it; the end time is for the
    // wall-time log line.
    void NoteSlept(double seconds, double endTime = 0.0) {
        m_lastSleep = seconds > 0.0 ? seconds : 0.0;
        if (m_started && m_limit != 0) m_lastEnd = endTime;
    }
    double LastSleepSeconds() const { return m_lastSleep; }

    // THE ONE PLACE THE SUBTRACTION LIVES, so a test can reach it. `rawDelta` is the wall time of the iteration that just ended
    // as the loop measured it, which includes the sleep the previous call to NoteSlept recorded; what is left is what the
    // iteration did besides waiting. Never negative. Neither the simulation nor DynamicResolution is fed this: both get the full
    // real elapsed time (the GPU draws during the wait; the controller is told the limit, SetFrameCap).
    double WorkSeconds(double rawDelta) const { return std::max(0.0, rawDelta - m_lastSleep); }

    // For the log line at the end of a --frames run: the time of the first call and of the last end passed to NoteSlept, how many
    // calls there were, and the mean frame time between them (0 below two calls). A frame limit of L over N frames takes at least
    // (N-1)/L seconds between the first call and the last end, since the first call waits for nothing and each later deadline
    // is an interval after the one before.
    uint64_t Calls() const { return m_calls; }
    double SpanSeconds() const { return m_calls >= 2 ? std::max(0.0, m_lastEnd - m_firstCall) : 0.0; }
    double MeanFrameSeconds() const { return m_calls >= 2 ? SpanSeconds() / static_cast<double>(m_calls - 1) : 0.0; }

    // ---- How early to stop sleeping --------------------------------------------------------------------------------------

    // A sleep of N ms lasts N ms plus whatever the machine's timer adds. The wait sleeps to the deadline MINUS this guard and
    // spins (yielding) the rest, so it can overshoot the deadline by the spin's granularity and never undershoot it. From the
    // overshoots measured by one calibration (platform/PreciseSleep.hpp MeasureSleepOvershoots): 1.25 times the MEDIAN (one bad
    // sleep must not turn spinning on) plus 0.2 ms, floored at 0.3 ms, and NOT capped below the measurement: a machine whose
    // sleeps overshoot by 15 ms (the stock Windows tick, which a few-ms clamp could not cover) gets a guard above the interval.
    // A negative reading is noise and counts as zero.
    static double GuardSeconds(const std::vector<double>& overshoots) {
        std::vector<double> sorted;
        sorted.reserve(overshoots.size());
        for (const double overshoot : overshoots) sorted.push_back(overshoot > 0.0 ? overshoot : 0.0);
        std::sort(sorted.begin(), sorted.end());
        double median = 0.0;
        if (!sorted.empty()) {
            const size_t middle = sorted.size() / 2;
            median = sorted.size() % 2 == 1 ? sorted[middle] : 0.5 * (sorted[middle - 1] + sorted[middle]);
        }
        return std::max(0.0003, 1.25 * median + 0.0002);
    }

    // Whether sleeping cannot be trusted at all at this interval: the guard is most of it (at least 0.9), so the whole wait is
    // spent spinning. Costs a core for the slice; logged once by the app.
    static bool SpinOnly(double guard, double interval) { return guard >= 0.9 * interval; }

    // The part of a wait that is SLEPT: all but the guard, nothing where sleeping is not trusted or the guard is the whole wait.
    // The rest, to the deadline, is the caller's spin.
    static double SleepSeconds(double wait, double guard, bool spinOnly) {
        if (spinOnly) return 0.0;
        return std::max(0.0, wait - guard);
    }

private:
    uint32_t m_limit{0};
    bool m_started{false};
    double m_deadline{0.0};
    double m_lastSleep{0.0};
    double m_firstCall{0.0};
    double m_lastEnd{0.0};
    uint64_t m_calls{0};
};

} // namespace Supersonic
