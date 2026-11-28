#include "platform/PreciseSleep.hpp"

#include <chrono>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// Declared in synchapi.h from Windows 10 1803's SDK on; named here so an older header still compiles, the flag being a bit the
// kernel ignores where it does not know it (and then CreateWaitableTimerExW fails and the fallback below is used).
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace Supersonic::PreciseSleep {

namespace {

#if defined(_WIN32)
// One timer for the process, made on first use and left open until it exits (a handle the limiter owns for as long as it can be
// asked to wait; closing it would buy nothing). Null where the system has no high-resolution timers, which is remembered: the
// creation is tried once. Main thread only, as the frame loop is.
HANDLE HighResolutionTimer() {
    static HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    return timer;
}
#endif

} // namespace

void SleepSeconds(double seconds) {
    if (!(seconds > 0.0)) return;
#if defined(_WIN32)
    if (HANDLE timer = HighResolutionTimer()) {
        // A negative due time is relative, in units of 100 ns.
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<LONGLONG>(seconds * 1.0e7);
        if (due.QuadPart == 0) due.QuadPart = -1;
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) != 0) {
            WaitForSingleObject(timer, INFINITE);
            return;
        }
    }
    // No high-resolution timer here: the plain sleep, which wakes on the system tick (about 15 ms by default; the calibration
    // measures that, and a guard above the interval makes the limiter spin instead of trusting it).
    Sleep(static_cast<DWORD>(seconds * 1000.0));
#else
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
#endif
}

std::vector<double> MeasureSleepOvershoots(int count) {
    using Clock = std::chrono::steady_clock;
    std::vector<double> overshoots;
    if (count <= 0) return overshoots;
    overshoots.reserve(static_cast<std::size_t>(count));
    constexpr double kProbeSeconds = 0.001;
    for (int i = 0; i < count; ++i) {
        const Clock::time_point start = Clock::now();
        SleepSeconds(kProbeSeconds);
        const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        overshoots.push_back(elapsed > kProbeSeconds ? elapsed - kProbeSeconds : 0.0);
    }
    return overshoots;
}

} // namespace Supersonic::PreciseSleep
