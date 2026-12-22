#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace Supersonic::Net {

// NETWORK TIME (S26, round 2, step 4): how long a datagram takes there and back, and how far apart two machines' clocks are, estimated from the four times of a round trip and filtered so that
// the answer comes from the quietest sample and not the latest.
//
// IT IS HANDED NUMBERS AND READS NO CLOCK. A sample is made by whoever owns a NetTimeSource (the lockstep session), and nothing here asks the time: a test hands it exact numbers, and an
// estimate is a function of the samples and of nothing else. The wall clock may decide WHEN a tick runs; what a clock estimate is used for (when to begin, how large an input delay to
// ask for) is only ever that.
//
// THE FOUR TIMES. I send at my `t0`; the other machine receives at its `t1`, answers at its `t2`, and I receive at my `t3`. The round trip is what the datagrams took, without what the other
// machine held it for: rtt = (t3 - t0) - (t2 - t1). If the two legs took equally long, the other clock read (t1 + t2) / 2 when mine read (t0 + t3) / 2, so its clock minus mine is
// offset = ((t1 - t0) + (t2 - t3)) / 2. Unequal legs put an error of up to rtt / 2 in the offset, which is why the filter prefers the sample with the least rtt: a datagram that queued little
// on either leg is the one whose two legs are most alike.

constexpr uint32_t kMaxInputDelayTicks = 32;

struct ClockSample {
    uint64_t t0{0};   // my clock: I sent
    uint64_t t1{0};   // its clock: it received
    uint64_t t2{0};   // its clock: it answered
    uint64_t t3{0};   // my clock: I received
};

class NetClock {
public:
    // How many samples the filter keeps.
    static constexpr size_t kWindow = 16;
    // A time above this is not a time (about 36,000 years of microseconds): it keeps every sum in the arithmetic inside 64 bits.
    static constexpr uint64_t kMaxMicros = uint64_t(1) << 60;

    // False, and counted in Refused(), for a sample whose times run backwards (my receive before my send, its answer before its receive), whose held time is longer than the whole round
    // trip (a negative rtt) or that holds a time above kMaxMicros. Nothing of a refused sample is kept.
    bool AddSample(const ClockSample& sample);

    bool HasEstimate() const { return m_count != 0; }
    // The estimate: the sample with the SMALLEST rtt in the window (the newest of equals). 0 with no sample.
    uint64_t RttMicros() const;
    // Its clock minus mine, at that sample. Positive when the other machine's clock is ahead. 0 with no sample.
    int64_t OffsetMicros() const;
    // The widest rtt in the window less the narrowest: how much the link's delay moves. 0 with fewer than two samples.
    uint64_t JitterMicros() const;

    size_t Samples() const { return m_count; }        // in the window now
    uint64_t Accepted() const { return m_accepted; }  // ever (Reset does not take them back)
    uint64_t Refused() const { return m_refused; }    // ever

    // The other machine's time of my `local`, and my time of its `remote`, by the estimated offset; clamped to 0 below and to kMaxMicros above (a time is never negative and never wraps). WITHOUT an
    // estimate (no sample yet, or after Reset) the offset is 0 and both are the identity: the number comes back as it was given, UNCLAMPED, so a number past kMaxMicros is returned whole.
    uint64_t RemoteFromLocal(uint64_t local) const;
    uint64_t LocalFromRemote(uint64_t remote) const;

    // Forgets the samples (the estimate, the jitter and Samples() go back to nothing). Accepted() and Refused() count the clock's whole life and are KEPT.
    void Reset();

private:
    struct Entry {
        uint64_t rtt{0};
        int64_t offset{0};
    };
    // The index of the estimate, and the window's extremes.
    size_t best() const;

    std::array<Entry, kWindow> m_ring{};
    size_t m_next{0};
    size_t m_count{0};
    uint64_t m_accepted{0};
    uint64_t m_refused{0};
};

// HOW MANY TICKS OF LOCAL INPUT DELAY a link needs: an input sampled while the run is at tick t is scheduled for t + delay, so that it is on the other machine by the time it is needed there.
// ceil((rtt / 2 + jitter + tick) / tick), at least 1 and at most kMaxInputDelayTicks (so a tick of 0 microseconds, which cannot be divided by, is the most). The one tick over the trip and the jitter is
// the frame a datagram can wait in the inbox for: it arrives just after a frame looked, and is read by the next, which may be a whole tick (at 60 frames a second) after it came. Measured, in
// tests/test_netlink.cpp: without it the same suggestion on the wifi preset left the run stalled for one frame in four. It is a SUGGESTION: the delay is each player's own and nobody agrees on it.
uint32_t SuggestInputDelay(uint64_t rttMicros, uint64_t jitterMicros, uint64_t tickMicros);

// THE AGREED START. The host (slot 0) chooses the run tick at which the first networked input is needed and the time on ITS OWN clock at which to begin running it: now, plus a one-way trip
// to the slowest peer (rtt / 2), plus its jitter, plus a margin, so that the proposal has reached everyone before anyone begins. Every addition stops at the end of time. A peer begins at
// NetClock::LocalFromRemote(startAtHostMicros), so the peers begin within the estimate's error of one another and nobody waits for a neighbour's first inputs. Delivered by the reliable
// channel of round 3; until then a game puts the two numbers in the session's configuration.
struct StartPlan {
    uint64_t startTick{0};
    uint64_t startAtHostMicros{0};
};
StartPlan PlanStart(uint64_t hostNowMicros, uint64_t hostRunTick, uint64_t slowestRttMicros, uint64_t jitterMicros, uint64_t marginMicros);

} // namespace Supersonic::Net
