#pragma once

// A WAIT THAT ENDS ON TIME, for the frame-rate cap (core/FramePacer.hpp).
//
// An ordinary sleep is not enough for a frame's wait. Windows rounds one up to its timer tick, about 15.6 ms, unless the
// whole system's tick is raised - which is most of a 60 Hz frame; the other systems wake a sleeper a fraction of a
// millisecond late. So each platform sleeps for most of the time by the best means it has and, where that is worth the
// processor time, spins through the last part. One Windows case is dear: without the high-resolution timer (before Windows
// 10 1803), or if it fails, only the part of a wait beyond about 16 ms is slept, so a wait under about 17 ms - every
// frame's at a cap of 59 or more - keeps a core busy throughout.

namespace Supersonic {

class PreciseWait {
public:
    PreciseWait() = default;
    ~PreciseWait();

    PreciseWait(const PreciseWait&) = delete;
    PreciseWait& operator=(const PreciseWait&) = delete;

    // The longest wait made: this is a frame's, and a longer one is a mistake that must not hang the loop.
    static constexpr double kLongestSeconds = 1.0;

    // Blocks the calling thread until `seconds` have passed on std::chrono::steady_clock: never less, and as little more as
    // the platform allows. Returns at once for 0, less, or not a number; waits kLongestSeconds at most.
    void Wait(double seconds);

private:
#if defined(_WIN32)
    // The high-resolution waitable timer (a HANDLE; windows.h stays out of this header), made at the first wait, so a run
    // that never waits creates nothing. Null where Windows has none (before Windows 10 1803).
    void* m_timer{nullptr};
    bool m_timerAsked{false};
#endif
};

} // namespace Supersonic
