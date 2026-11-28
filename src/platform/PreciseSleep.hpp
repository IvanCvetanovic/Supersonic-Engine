#pragma once

#include <vector>

namespace Supersonic::PreciseSleep {

// Sleeps for about `seconds` on the calling thread, as precisely as the platform's best timer allows, and returns when that much
// time has passed - it may return LATE (the scheduler decides) and may not return meaningfully early, which is what the frame
// limiter's final spin relies on (core/FrameLimiter.hpp sleeps to a guard before its deadline and spins the rest). Zero or less
// returns at once.
//
// Windows uses a high-resolution waitable timer (CreateWaitableTimerExW with CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, Windows 10
// version 1803 and later), which wakes within a fraction of a millisecond where a plain Sleep(1) wakes on the next tick of a clock
// that is 15.6 ms by default, and falls back to Sleep where the system has no such timer. It needs kernel32 only: no
// timeBeginPeriod, so no winmm link and no change to the whole process's timer resolution. Everywhere else it is
// std::this_thread::sleep_for. The Windows half was written from memory of the documentation and has not been compiled or run
// on this project's CI or here: the owner's laptops are its first compiler (docs/planning/2026-11-28-s9-local-handoff.md).
void SleepSeconds(double seconds);

// The calibration: `count` sleeps of one millisecond through SleepSeconds, each measured on a steady clock, answering how far each
// ran PAST the millisecond (never negative). FramePacer::GuardSeconds turns them into how early the limiter stops sleeping. Takes
// about count x (1 ms + the overshoot): eight of them cost 10 ms on a machine that sleeps well and 130 ms on the stock Windows
// tick. Called once, the first time a frame limit is in force.
std::vector<double> MeasureSleepOvershoots(int count);

} // namespace Supersonic::PreciseSleep
