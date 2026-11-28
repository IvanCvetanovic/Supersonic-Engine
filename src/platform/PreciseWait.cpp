#include "platform/PreciseWait.hpp"

#include "platform/WindowBackend.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Windows 10 1803's flag, for an SDK older than it.
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

#include <algorithm>
#include <chrono>
#include <thread>

namespace Supersonic {

namespace {

// HOW MUCH OF A WAIT IS LEFT TO SPINNING: the sleep is asked to end this early, so that waking late still wakes in time.
// All three are guesses, not measurements. Larger is a more exact end and more processor time.
#if defined(_WIN32)
constexpr double kSpinSeconds = 0.001;
// Without the high-resolution timer Sleep ends on the system's tick, about 15.6 ms apart: ask it to end at least a whole
// tick early.
constexpr double kCoarseSpinSeconds = 0.016;
// How much longer than asked the timer may take before the wait stops trusting it and spins out the rest.
constexpr DWORD kTimerGraceMilliseconds = 50;
#elif SUPERSONIC_WINDOW_GLFW
constexpr double kSpinSeconds = 0.0002;
#else
// A phone: the battery is worth more than a fraction of a millisecond.
constexpr double kSpinSeconds = 0.0;
#endif

} // namespace

PreciseWait::~PreciseWait() {
#if defined(_WIN32)
    if (m_timer != nullptr) CloseHandle(static_cast<HANDLE>(m_timer));
#endif
}

void PreciseWait::Wait(double seconds) {
    if (!(seconds > 0.0)) return;
    seconds = std::min(seconds, kLongestSeconds);

    using Clock = std::chrono::steady_clock;
    const auto length = std::chrono::duration<double>(seconds);
    const Clock::time_point deadline = Clock::now() + std::chrono::ceil<Clock::duration>(length);

#if defined(_WIN32)
    if (!m_timerAsked) {
        m_timerAsked = true;
        m_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                         TIMER_MODIFY_STATE | SYNCHRONIZE);
    }

    // Whether the timer slept the wait to within its spin. Not so where there is none, or where it could not be set or
    // waited on: spinning out the whole wait on that account would hold a core for as long as a second.
    bool timed = false;
    if (m_timer != nullptr) {
        const double asleep = seconds - kSpinSeconds;
        // Negative is "from now", in units of 100 ns. A wait no longer than the spin has nothing to sleep through.
        LARGE_INTEGER due{};
        due.QuadPart = asleep > 0.0 ? -static_cast<LONGLONG>(asleep * 1.0e7) : 0;
        const HANDLE timer = static_cast<HANDLE>(m_timer);
        // A timer still unsignalled after the grace is past the deadline too, so the spin below ends at once.
        timed = due.QuadPart == 0 ||
                (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) &&
                 WaitForSingleObject(timer, static_cast<DWORD>(asleep * 1000.0) + kTimerGraceMilliseconds) != WAIT_FAILED);
    }

    if (timed) {
        // About kSpinSeconds of it is left: a pause instruction, which keeps the core.
        while (Clock::now() < deadline) YieldProcessor();
    } else {
        // Sleep on the system's tick to a tick short of the end, counted from what is left of the wait.
        const double asleep = std::chrono::duration<double>(deadline - Clock::now()).count() - kCoarseSpinSeconds;
        if (asleep >= 0.001) Sleep(static_cast<DWORD>(asleep * 1000.0));
        // Longer here, so the core is offered to whatever else is ready. Under about 17 ms nothing was slept at all and
        // this is the whole wait - every frame's at a cap of 59 or more - with a core busy for it where nothing else is
        // ready: the price of ending on time without the high-resolution timer.
        while (Clock::now() < deadline) std::this_thread::yield();
    }
#else
    const auto spin = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kSpinSeconds));
    std::this_thread::sleep_until(deadline - spin);
    // Also what holds "never less" should a sleep end early.
    while (Clock::now() < deadline) std::this_thread::yield();
#endif
}

} // namespace Supersonic
