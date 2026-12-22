#include "core/net/WallTime.hpp"

#include <chrono>
#include <thread>

namespace Supersonic::Net {

namespace {

// steady_clock's count of nanoseconds since its own epoch: monotonic on every platform the engine builds for.
int64_t SteadyNanos() {
    return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

} // namespace

WallClockTime::WallClockTime() : m_originNanos(SteadyNanos()) {}

uint64_t WallClockTime::NowMicros() const {
    const int64_t elapsed = SteadyNanos() - m_originNanos;
    // A monotonic clock never reads before its own origin; the guard is for a platform whose "steady" clock is not, and keeps the stamp at its floor of 1.
    return static_cast<uint64_t>(elapsed > 0 ? elapsed / 1000 : 0) + 1;
}

void SleepMicros(uint64_t micros) {
    if (micros == 0) return;
    std::this_thread::sleep_for(std::chrono::microseconds(static_cast<std::chrono::microseconds::rep>(micros > uint64_t(INT64_MAX) ? uint64_t(INT64_MAX) : micros)));
}

} // namespace Supersonic::Net
