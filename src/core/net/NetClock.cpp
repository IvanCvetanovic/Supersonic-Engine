#include "core/net/NetClock.hpp"

#include <algorithm>

namespace Supersonic::Net {

namespace {

constexpr uint64_t kMaxCount = ~uint64_t(0);

uint64_t saturatingAdd(uint64_t a, uint64_t b) {
    return b > kMaxCount - a ? kMaxCount : a + b;
}

// `time` moved by a signed `offset`, never below 0 and never above the largest time the clock handles.
uint64_t shifted(uint64_t time, int64_t offset) {
    const uint64_t base = std::min(time, NetClock::kMaxMicros);
    uint64_t moved;
    if (offset >= 0) {
        moved = saturatingAdd(base, static_cast<uint64_t>(offset));
    } else {
        const uint64_t magnitude = static_cast<uint64_t>(-(offset + 1)) + 1;   // |offset| without negating the most negative number
        moved = base > magnitude ? base - magnitude : 0;
    }
    return std::min(moved, NetClock::kMaxMicros);
}

} // namespace

bool NetClock::AddSample(const ClockSample& sample) {
    const bool inRange = sample.t0 <= kMaxMicros && sample.t1 <= kMaxMicros && sample.t2 <= kMaxMicros && sample.t3 <= kMaxMicros;
    if (!inRange || sample.t3 < sample.t0 || sample.t2 < sample.t1) {
        ++m_refused;
        return false;
    }
    const uint64_t trip = sample.t3 - sample.t0;
    const uint64_t held = sample.t2 - sample.t1;
    if (held > trip) {
        ++m_refused;
        return false;
    }
    // Both sums are of two numbers under 2^60 in magnitude, so they fit a signed 64-bit; the division truncates toward zero.
    const int64_t forward = static_cast<int64_t>(sample.t1) - static_cast<int64_t>(sample.t0);
    const int64_t back = static_cast<int64_t>(sample.t2) - static_cast<int64_t>(sample.t3);
    Entry entry;
    entry.rtt = trip - held;
    entry.offset = (forward + back) / 2;
    m_ring[m_next] = entry;
    m_next = (m_next + 1) % kWindow;
    if (m_count < kWindow) ++m_count;
    ++m_accepted;
    return true;
}

size_t NetClock::best() const {
    // The window in order, oldest first; `<=` so that of equal round trips the newest wins.
    const size_t oldest = (m_next + kWindow - m_count) % kWindow;
    size_t chosen = oldest;
    for (size_t i = 0; i < m_count; ++i) {
        const size_t index = (oldest + i) % kWindow;
        if (m_ring[index].rtt <= m_ring[chosen].rtt) chosen = index;
    }
    return chosen;
}

uint64_t NetClock::RttMicros() const {
    return m_count == 0 ? 0 : m_ring[best()].rtt;
}

int64_t NetClock::OffsetMicros() const {
    return m_count == 0 ? 0 : m_ring[best()].offset;
}

uint64_t NetClock::JitterMicros() const {
    if (m_count < 2) return 0;
    uint64_t lo = m_ring[0].rtt;
    uint64_t hi = lo;
    for (size_t i = 0; i < m_count; ++i) {
        lo = std::min(lo, m_ring[i].rtt);
        hi = std::max(hi, m_ring[i].rtt);
    }
    return hi - lo;
}

uint64_t NetClock::RemoteFromLocal(uint64_t local) const {
    if (m_count == 0) return local;
    return shifted(local, OffsetMicros());
}

uint64_t NetClock::LocalFromRemote(uint64_t remote) const {
    if (m_count == 0) return remote;
    const int64_t offset = OffsetMicros();
    // The offset is under 2^61 in magnitude, so its negation is exact.
    return shifted(remote, -offset);
}

void NetClock::Reset() {
    m_ring = {};
    m_next = 0;
    m_count = 0;
}

uint32_t SuggestInputDelay(uint64_t rttMicros, uint64_t jitterMicros, uint64_t tickMicros) {
    if (tickMicros == 0) return kMaxInputDelayTicks;
    // The trip, the jitter, and one tick for the frame a datagram can wait in the inbox: a packet that arrives just after a frame's receive is looked at the frame after.
    const uint64_t wanted = saturatingAdd(saturatingAdd(rttMicros / 2, jitterMicros), tickMicros);
    const uint64_t ticks = wanted / tickMicros + (wanted % tickMicros != 0 ? 1 : 0);
    return static_cast<uint32_t>(std::clamp<uint64_t>(ticks, 1, kMaxInputDelayTicks));
}

StartPlan PlanStart(uint64_t hostNowMicros, uint64_t hostRunTick, uint64_t slowestRttMicros, uint64_t jitterMicros, uint64_t marginMicros) {
    StartPlan plan;
    plan.startTick = hostRunTick;
    plan.startAtHostMicros = saturatingAdd(saturatingAdd(saturatingAdd(hostNowMicros, slowestRttMicros / 2), jitterMicros), marginMicros);
    return plan;
}

} // namespace Supersonic::Net
