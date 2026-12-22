#pragma once

#include "core/net/Transport.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace Supersonic::Net {

// A BAD LINK ON PURPOSE (S26, step 3): a Transport that wraps a Transport and makes what its own endpoint SENDS late, lost, doubled, out of order, rationed or too big, from a seed, so that
// a test of the network code can ask "what does lockstep do on a link that drops one datagram in ten" and get the same answer on every machine and every run.
//
// IT IMPAIRS THE UPLINK. What a simulator receives is what its inner transport hands it, untouched; a link that is bad both ways is two simulators (one wrapped round each peer's endpoint,
// with two seeds). Over the loopback network it runs on a VirtualTime the test moves by hand; over a real socket (round 3) on the wall time that transport's NetTimeSource reads. It asks the
// source for the time and nothing else: no clock of its own, no thread, no sleep.
//
// NOTHING IN A DECISION IS A FLOAT AND NOTHING IS A LIBRARY'S. A probability is parts per million, a time is microseconds, and the generator is SplitMix64 written out below (never
// `std::uniform_*`, whose output is implementation-defined), so a seed gives the same drops, the same delays and the same duplicates on every compiler and every platform.

// WHEN A DATAGRAM ARRIVES DEPENDS ON HOW OFTEN THE LINK IS PUMPED, and WHAT BECOMES OF IT DOES NOT. Every decision (dropped, doubled, delayed, by how much, in which order) is a function of the seed, the profile
// and the sends alone. But a held datagram is handed to the inner transport at the first Pump() at or after its release time, and the inner transport stamps ITS OWN latency from that moment: a link pumped only
// by the traffic through it (Receive pumps first; Send pumps after it has held a datagram, and a datagram it drops does not pump) rounds every delay up to the gap between its calls. The pinned hashes look at
// the link every millisecond, and test_netlink's proof pumps every link every millisecond from outside the session, which is the cadence its stall bounds are measured at; a leg of its own runs with no outside
// pump and has bounds of its own. A game that wants the delays it asked for pumps the link at least as often as it wants them exact.

// SplitMix64: the generator that seeds xoshiro, one 64-bit state, a full period, no bad seed. The numbers it gives are the reference implementation's (test_netlink holds the first outputs of two seeds).
class NetRandom {
public:
    explicit NetRandom(uint64_t seed) : m_state(seed) {}

    uint64_t Next();
    // 0 to n - 1 (`Next() % n`); 0 for n of 0. The bias is n over 2^64, which for every n a link uses is not a number.
    uint64_t Below(uint64_t n);
    // True with probability `ppm` in a million: Below(1,000,000) < ppm. 0 is never, 1,000,000 and above is always.
    bool Chance(uint32_t ppm);

private:
    uint64_t m_state;
};

constexpr uint32_t kPpm = 1000000;

// What a link does to a datagram. Every field is zero ("off") by default, so a default profile is a perfect link; `burstLossPpm` is the one that is kPpm (a burst drops everything).
struct LinkProfile {
    uint64_t latencyMicros{0};          // every datagram takes at least this long
    uint64_t jitterMicros{0};           // and a uniform 0..jitter more

    uint32_t lossPpm{0};                // uniform, independent of everything else
    // A two-state chain, stepped once for every datagram that is sent: Good moves to Bad with `burstEnterPpm`, Bad to Good with `burstExitPpm`, and a datagram sent while the link is Bad
    // is dropped with `burstLossPpm`. A mean burst is 1,000,000 / burstExitPpm datagrams long.
    uint32_t burstEnterPpm{0};
    uint32_t burstExitPpm{0};
    uint32_t burstLossPpm{kPpm};

    uint32_t duplicatePpm{0};           // a second copy, with its own jitter, made after the bottleneck so it costs no bandwidth
    uint32_t reorderPpm{0};             // with this chance a datagram takes `reorderDelayMicros` more, so the ones sent after it overtake it
    uint64_t reorderDelayMicros{0};

    // A serialisation queue: each datagram occupies the link for size / bytesPerSecond, one after the other. 0 is no cap. `maxQueueMicros` is how long a datagram may wait behind the others
    // before it is dropped (tail drop); 0 is no limit.
    uint64_t bytesPerSecond{0};
    uint64_t maxQueueMicros{0};

    // A datagram of more than this many bytes never arrives (counted, and `Send` still says true, as for a datagram lost on any path). 0 is no limit beyond kMaxDatagramBytes.
    uint32_t mtuBytes{0};

    // The named profiles (microseconds, parts per million and bytes; a blank is off). False and `out` untouched for another name. The same values are in the Python model
    // docs/planning/2026-12-21-s26-mutants/link_model.py, and test_netlink pins what each delivers.
    //   name        latency  jitter     loss  burst in/out ppm   duplicate  reorder ppm, delay   bytes/s  queue    mtu
    //   perfect
    //   lan            1000     500
    //   broadband     15000    5000     5000                           1000
    //   wifi          20000   20000    10000     5000 / 300000         2000     10000, 30000
    //   mobile        60000   30000    20000    10000 / 200000         5000     20000, 50000      64000  300000
    //   congested    100000   50000    50000    20000 / 100000        10000     30000, 80000      16000  250000
    //   hostile      150000  100000   100000    40000 /  80000        20000     50000, 120000      8000  400000    576
    static bool Named(const std::string& name, LinkProfile& out);
    static std::vector<std::string> PresetNames();
};

// What the link did. Every datagram `Send` accepted is, at any time, exactly one of: dropped for one named reason, released to the inner transport, or still held; a duplicate is one more.
// So `offered + duplicated == droppedMtu + droppedBurst + droppedLoss + droppedBandwidth + released + InFlight()` always holds.
struct LinkCounters {
    uint64_t offered{0};           // accepted by Send
    uint64_t bytesOffered{0};
    uint64_t droppedMtu{0};
    uint64_t droppedBurst{0};
    uint64_t droppedLoss{0};
    uint64_t droppedBandwidth{0};
    uint64_t duplicated{0};        // extra copies made
    uint64_t reordered{0};         // datagrams chosen for the reorder delay (counted even when the profile's delay is 0, which moves nothing)
    uint64_t burstsEntered{0};     // times the chain moved to Bad
    uint64_t released{0};          // handed to the inner transport (copies included)
    uint64_t bytesReleased{0};
};

class LinkSimulator final : public Transport {
public:
    // `inner` and `time` are borrowed and must outlive the simulator. A datagram released to `inner` is sent from the inner's own address, so a receiver sees the sender it always did.
    LinkSimulator(Transport& inner, const NetTimeSource& time, const LinkProfile& profile, uint64_t seed);

    Address LocalAddress() const override;
    // False only for a datagram that is empty or over kMaxDatagramBytes (counted in `refused`). A datagram the link then drops is not a failure.
    bool Send(const Address& to, const uint8_t* data, size_t size) override;
    // Releases what is due, then the inner transport's next datagram.
    bool Receive(Datagram& out) override;
    // sent, received, bytes and refused are the simulator's own; droppedNoRoute and droppedFull are the inner transport's, which is where those happen.
    const TransportCounters& Counters() const override;

    // Hands the inner transport every held datagram whose release time the clock has reached, in (release time, send order). Receive calls it first and Send calls it after holding a datagram (a dropped one
    // does not); a game that only sends calls it too. See "WHEN A DATAGRAM ARRIVES" above.
    void Pump();

    const LinkCounters& Link() const { return m_link; }
    size_t InFlight() const { return m_held.size(); }
    const LinkProfile& Profile() const { return m_profile; }
    // Applies to the datagrams sent from now on; the ones already held keep the release time they were given.
    void SetProfile(const LinkProfile& profile) { m_profile = profile; }

private:
    struct Held {
        Address to;
        std::vector<uint8_t> bytes;
    };

    void hold(uint64_t release, const Address& to, const uint8_t* data, size_t size);

    Transport& m_inner;
    const NetTimeSource& m_time;
    LinkProfile m_profile;
    NetRandom m_random;
    bool m_inBurst{false};
    uint64_t m_busyUntil{0};
    uint64_t m_sendNumber{0};
    LinkCounters m_link;
    TransportCounters m_counters;
    mutable TransportCounters m_view;
    // Keyed by (release time, send number): iteration is release order.
    std::map<std::pair<uint64_t, uint64_t>, Held> m_held;
};

} // namespace Supersonic::Net
