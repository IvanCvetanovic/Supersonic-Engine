#include "core/net/LinkSimulator.hpp"

#include <algorithm>

namespace Supersonic::Net {

namespace {

constexpr uint64_t kMax64 = ~uint64_t(0);

// Addition that stops at the end of time and does not wrap into the past.
uint64_t saturatingAdd(uint64_t a, uint64_t b) {
    return b > kMax64 - a ? kMax64 : a + b;
}

// A draw as a chance in parts per million, and as a number of microseconds in 0..max. Both are integer arithmetic on the draw, so they are the same on every machine.
bool chanceOf(uint64_t draw, uint32_t ppm) {
    return draw % kPpm < ppm;
}

uint64_t upTo(uint64_t draw, uint64_t max) {
    return max == kMax64 ? draw : draw % (max + 1);
}

} // namespace

uint64_t NetRandom::Next() {
    // SplitMix64 (Steele, Lea, Flood; the reference implementation that seeds xoshiro): a Weyl sequence and a bijective mixer.
    m_state += 0x9E3779B97F4A7C15ull;
    uint64_t z = m_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

uint64_t NetRandom::Below(uint64_t n) {
    const uint64_t draw = Next();
    return n == 0 ? 0 : draw % n;
}

bool NetRandom::Chance(uint32_t ppm) {
    return chanceOf(Next(), ppm);
}

bool LinkProfile::Named(const std::string& name, LinkProfile& out) {
    LinkProfile p;
    if (name == "perfect") {
        // Nothing on: the default profile.
    } else if (name == "lan") {
        p.latencyMicros = 1000;
        p.jitterMicros = 500;
    } else if (name == "broadband") {
        p.latencyMicros = 15000;
        p.jitterMicros = 5000;
        p.lossPpm = 5000;
        p.duplicatePpm = 1000;
    } else if (name == "wifi") {
        p.latencyMicros = 20000;
        p.jitterMicros = 20000;
        p.lossPpm = 10000;
        p.burstEnterPpm = 5000;
        p.burstExitPpm = 300000;
        p.duplicatePpm = 2000;
        p.reorderPpm = 10000;
        p.reorderDelayMicros = 30000;
    } else if (name == "mobile") {
        p.latencyMicros = 60000;
        p.jitterMicros = 30000;
        p.lossPpm = 20000;
        p.burstEnterPpm = 10000;
        p.burstExitPpm = 200000;
        p.duplicatePpm = 5000;
        p.reorderPpm = 20000;
        p.reorderDelayMicros = 50000;
        p.bytesPerSecond = 64000;
        p.maxQueueMicros = 300000;
    } else if (name == "congested") {
        p.latencyMicros = 100000;
        p.jitterMicros = 50000;
        p.lossPpm = 50000;
        p.burstEnterPpm = 20000;
        p.burstExitPpm = 100000;
        p.duplicatePpm = 10000;
        p.reorderPpm = 30000;
        p.reorderDelayMicros = 80000;
        p.bytesPerSecond = 16000;
        p.maxQueueMicros = 250000;
    } else if (name == "hostile") {
        p.latencyMicros = 150000;
        p.jitterMicros = 100000;
        p.lossPpm = 100000;
        p.burstEnterPpm = 40000;
        p.burstExitPpm = 80000;
        p.duplicatePpm = 20000;
        p.reorderPpm = 50000;
        p.reorderDelayMicros = 120000;
        p.bytesPerSecond = 8000;
        p.maxQueueMicros = 400000;
        p.mtuBytes = 576;
    } else {
        return false;
    }
    out = p;
    return true;
}

std::vector<std::string> LinkProfile::PresetNames() {
    return {"perfect", "lan", "broadband", "wifi", "mobile", "congested", "hostile"};
}

LinkSimulator::LinkSimulator(Transport& inner, const NetTimeSource& time, const LinkProfile& profile, uint64_t seed)
    : m_inner(inner), m_time(time), m_profile(profile), m_random(seed) {}

Address LinkSimulator::LocalAddress() const {
    return m_inner.LocalAddress();
}

const TransportCounters& LinkSimulator::Counters() const {
    // What this endpoint sent and took is the simulator's own count; a datagram to nobody and an inbox that is full happen in the inner transport, and are read from it.
    m_view = m_counters;
    m_view.droppedNoRoute = m_inner.Counters().droppedNoRoute;
    m_view.droppedFull = m_inner.Counters().droppedFull;
    return m_view;
}

bool LinkSimulator::Send(const Address& to, const uint8_t* data, size_t size) {
    if (data == nullptr || size == 0 || size > kMaxDatagramBytes) {
        ++m_counters.refused;
        return false;
    }
    ++m_counters.sent;
    m_counters.bytesSent += size;
    ++m_link.offered;
    m_link.bytesOffered += size;

    // SEVEN DRAWS, always, in this order, whatever becomes of the datagram: a datagram that is dropped takes the draws a delivered one does, so no rate moves another one's sequence.
    const uint64_t drawChain = m_random.Next();
    const uint64_t drawBurstLoss = m_random.Next();
    const uint64_t drawLoss = m_random.Next();
    const uint64_t drawJitter = m_random.Next();
    const uint64_t drawReorder = m_random.Next();
    const uint64_t drawDuplicate = m_random.Next();
    const uint64_t drawCopyJitter = m_random.Next();

    // The chain steps once for every datagram, before the datagram is judged: it is the link's state, and a datagram that finds it Bad is sent into the burst.
    if (!m_inBurst) {
        if (chanceOf(drawChain, m_profile.burstEnterPpm)) {
            m_inBurst = true;
            ++m_link.burstsEntered;
        }
    } else if (chanceOf(drawChain, m_profile.burstExitPpm)) {
        m_inBurst = false;
    }

    if (m_profile.mtuBytes != 0 && size > m_profile.mtuBytes) {
        ++m_link.droppedMtu;
        return true;
    }
    if (m_inBurst && chanceOf(drawBurstLoss, m_profile.burstLossPpm)) {
        ++m_link.droppedBurst;
        return true;
    }
    if (chanceOf(drawLoss, m_profile.lossPpm)) {
        ++m_link.droppedLoss;
        return true;
    }

    // The bottleneck: a datagram occupies the link for its size over the rate (rounded up to a microsecond), one after the other, and one that would wait longer than the queue allows is dropped.
    const uint64_t now = m_time.NowMicros();
    uint64_t leaves = now;
    if (m_profile.bytesPerSecond != 0) {
        const uint64_t start = std::max(now, m_busyUntil);
        if (m_profile.maxQueueMicros != 0 && start - now > m_profile.maxQueueMicros) {
            ++m_link.droppedBandwidth;
            return true;
        }
        const uint64_t occupies = (uint64_t(size) * 1000000ull + m_profile.bytesPerSecond - 1) / m_profile.bytesPerSecond;
        m_busyUntil = saturatingAdd(start, occupies);
        leaves = m_busyUntil;
    }

    uint64_t delay = saturatingAdd(m_profile.latencyMicros, upTo(drawJitter, m_profile.jitterMicros));
    if (chanceOf(drawReorder, m_profile.reorderPpm)) {
        delay = saturatingAdd(delay, m_profile.reorderDelayMicros);
        ++m_link.reordered;
    }
    hold(saturatingAdd(leaves, delay), to, data, size);

    if (chanceOf(drawDuplicate, m_profile.duplicatePpm)) {
        ++m_link.duplicated;
        hold(saturatingAdd(leaves, saturatingAdd(m_profile.latencyMicros, upTo(drawCopyJitter, m_profile.jitterMicros))), to, data, size);
    }
    Pump();
    return true;
}

void LinkSimulator::hold(uint64_t release, const Address& to, const uint8_t* data, size_t size) {
    Held held;
    held.to = to;
    held.bytes.assign(data, data + size);
    m_held.emplace(std::make_pair(release, m_sendNumber++), std::move(held));
}

void LinkSimulator::Pump() {
    const uint64_t now = m_time.NowMicros();
    while (!m_held.empty()) {
        const auto first = m_held.begin();
        // Held in release order, so if the earliest is not due none is.
        if (first->first.first > now) break;
        m_inner.Send(first->second.to, first->second.bytes.data(), first->second.bytes.size());
        ++m_link.released;
        m_link.bytesReleased += first->second.bytes.size();
        m_held.erase(first);
    }
}

bool LinkSimulator::Receive(Datagram& out) {
    Pump();
    if (!m_inner.Receive(out)) return false;
    ++m_counters.received;
    m_counters.bytesReceived += out.bytes.size();
    return true;
}

} // namespace Supersonic::Net
