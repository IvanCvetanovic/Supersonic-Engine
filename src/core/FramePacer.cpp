#include "core/FramePacer.hpp"

#include <algorithm>

namespace Supersonic {

int FramePacer::MendedCap(int fps) {
    if (fps <= 0) return 0;
    return std::max(fps, kLowestCapFps);
}

void FramePacer::SetCap(int fps) {
    const int cap = MendedCap(fps);
    if (cap == m_cap) return;
    m_cap = cap;
    m_started = false;
}

double FramePacer::SecondsToWait(double now) {
    if (m_cap <= 0) return 0.0;
    const double period = 1.0 / static_cast<double>(m_cap);

    if (!m_started) {
        m_started = true;
        m_deadline = now;
        return 0.0;
    }

    m_deadline += period;
    if (now - m_deadline > period) {
        m_deadline = now;
    }
    // A deadline more than a period ahead is not one this schedule can have set while its waits were made: the clock went
    // back, or a caller did not wait. Never sit out more than the one period a frame is.
    m_deadline = std::min(m_deadline, now + period);
    return std::max(0.0, m_deadline - now);
}

} // namespace Supersonic
