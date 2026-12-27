// Tests for the network's links and its input exchange (S26, round 2): the bad-link simulator (step 3) and network time, input buffering and stalls (step 4).
//
// There is no wall clock, no thread and no socket in this file or in what it tests: the networks are handed a VirtualTime that these cases move by hand, so a result here is the same on
// every machine, which is the only way a test of a bad network can be one that fails for a reason. A "random" loss here is a seed, and the same seed is the same loss everywhere.
//
// What is held, and why it is shaped as it is:
//  - THE GENERATOR AND THE PINNED STREAMS, as literals written by hand or by a second implementation (Python, for SplitMix64 and for the simulator's whole pipeline), so that a change that the
//    simulator and its test agree on still fails. A hash of the stream a preset delivers is a claim about integer arithmetic on every platform, and it is pinned for that reason.
//  - EACH IMPAIRMENT ALONE, with the others off, against numbers worked out by hand (an exact arrival, a spacing, a tail drop at the boundary) or a band wide enough for a seeded draw and
//    narrow enough that a rate off by a factor fails.
//  - NOTHING LEAKS: the seven draws a datagram takes are taken whatever its fate, so one rate never moves another's sequence, and every datagram is accounted for.

#include "TestHarness.hpp"
#include "core/Input.hpp"
#include "core/TickInputProvider.hpp"
#include "core/TickPacer.hpp"
#include "core/TimeControl.hpp"
#include "core/net/LinkSimulator.hpp"
#include "core/net/LockstepSession.hpp"
#include "core/net/LoopbackTransport.hpp"
#include "core/net/NetClock.hpp"
#include "core/net/SyncPacket.hpp"
#include "core/net/TickCommand.hpp"
#include "core/net/Transport.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace Supersonic::Net;
using Supersonic::QueuedInputProvider;
using Supersonic::TickPacer;
using Supersonic::TimeControl;

namespace {

using Bytes = std::vector<uint8_t>;

#define CHECK_TEXT(got, want) \
    do { \
        const std::string _textGot = (got); \
        const std::string _textWant = (want); \
        ::test::report(_textGot == _textWant, #got " == " #want, __FILE__, __LINE__, "got '" + _textGot + "', expected '" + _textWant + "'"); \
    } while (false)

// A generator of the test's own (xorshift64*), so that what a case SENDS never depends on the simulator's generator that it is testing.
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    uint64_t next() {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return state * 0x2545F4914F6CDD1Dull;
    }
    uint64_t below(uint64_t n) { return next() % n; }
};

std::string hex64(uint64_t v) {
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(v));
    return buffer;
}

// FNV-1a over explicit little-endian bytes: a hash of a stream that no library defines and no host's byte order can change.
struct Fnv {
    uint64_t h = 0xCBF29CE484222325ull;
    void byte(uint8_t b) {
        h ^= b;
        h *= 0x100000001B3ull;
    }
    void u32(uint32_t v) {
        for (unsigned i = 0; i < 4; ++i) byte(uint8_t((v >> (8 * i)) & 0xFF));
    }
    void u64(uint64_t v) {
        for (unsigned i = 0; i < 8; ++i) byte(uint8_t((v >> (8 * i)) & 0xFF));
    }
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// A rig: two endpoints of a loopback network, the first wrapped by a simulator, and a stream of numbered datagrams through it
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

struct Arrival {
    uint32_t id;
    uint64_t at;     // the virtual time at which the receiver took it out of its inbox
    uint32_t size;
    bool operator==(const Arrival& o) const { return id == o.id && at == o.at && size == o.size; }
};

// A datagram of `size` bytes (at least 4) that says which one it is.
Bytes makeDatagram(uint32_t id, size_t size) {
    Bytes bytes(std::max<size_t>(size, 4));
    for (unsigned i = 0; i < 4; ++i) bytes[i] = uint8_t((id >> (8 * i)) & 0xFF);
    for (size_t i = 4; i < bytes.size(); ++i) bytes[i] = uint8_t((id * 31u + i) & 0xFF);
    return bytes;
}

uint32_t idOf(const Bytes& bytes) {
    uint32_t id = 0;
    for (unsigned i = 0; i < 4; ++i) id |= uint32_t(bytes[i]) << (8 * i);
    return id;
}

struct Rig {
    VirtualTime time;
    LoopbackNetwork net{time};
    LoopbackTransport& sender;
    LoopbackTransport& receiver;
    LinkSimulator link;

    Rig(const LinkProfile& profile, uint64_t seed) : sender(net.Open()), receiver(net.Open()), link(sender, time, profile, seed) {}

    bool send(uint32_t id, size_t size) {
        const Bytes bytes = makeDatagram(id, size);
        return link.Send(receiver.LocalAddress(), bytes.data(), bytes.size());
    }

    // Everything the receiver has now, stamped with the current time.
    void collect(std::vector<Arrival>& out) {
        Datagram d;
        while (receiver.Receive(d)) out.push_back({idOf(d.bytes), time.NowMicros(), uint32_t(d.bytes.size())});
    }
};

using SizeOf = size_t (*)(uint32_t);
size_t fixedSize(uint32_t) { return 100; }

// `count` datagrams, one every `spacing` microseconds (a multiple of `step`), the clock moved in steps of `step`, and `tail` after the last one for the link to drain. Returns what the receiver took, in order.
std::vector<Arrival> runStream(Rig& rig, uint32_t count, uint64_t spacing, SizeOf sizeOf = fixedSize, uint64_t step = 1000, uint64_t tail = 5000000) {
    std::vector<Arrival> got;
    uint32_t next = 0;
    const uint64_t end = uint64_t(count) * spacing + tail;
    for (uint64_t t = 0; t <= end; t += step) {
        while (next < count && uint64_t(next) * spacing <= t) {
            rig.send(next, sizeOf(next));
            ++next;
        }
        rig.link.Pump();
        rig.collect(got);
        rig.time.Advance(step);
    }
    return got;
}

// What `count` datagrams of fixedSize sent one every 1000 us arrive as over a link of 5000 us latency and nothing else: id at id * 1000 + 5000.
std::vector<Arrival> inOrderSized(uint32_t count) {
    std::vector<Arrival> out;
    for (uint32_t id = 0; id < count; ++id) out.push_back({id, uint64_t(id) * 1000 + 5000, 100});
    return out;
}

uint64_t dropsOf(const LinkCounters& c) { return c.droppedMtu + c.droppedBurst + c.droppedLoss + c.droppedBandwidth; }

// Every datagram that was accepted is dropped for one reason, released, or held: the identity the header states.
bool accountedFor(const LinkSimulator& link) {
    const LinkCounters& c = link.Link();
    return c.offered + c.duplicated == dropsOf(c) + c.released + link.InFlight();
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The generator
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testTheGeneratorIsSplitMix64() {
    // The first outputs of the reference implementation (and of a second one written in Python), for three seeds. A generator that is merely "good" would fail this: the claim is that it is THE one.
    struct Golden { uint64_t seed; uint64_t out[4]; };
    const Golden goldens[] = {
        {0x0ull, {0xE220A8397B1DCDAFull, 0x6E789E6AA1B965F4ull, 0x06C45D188009454Full, 0xF88BB8A8724C81ECull}},
        {0x1ull, {0x910A2DEC89025CC1ull, 0xBEEB8DA1658EEC67ull, 0xF893A2EEFB32555Eull, 0x71C18690EE42C90Bull}},
        {0x123456789ABCDEF0ull, {0x161922C645CE50E8ull, 0xAD760CAFA1697B60ull, 0x3501FF44902CA50Dull, 0x417CB9A826D831DFull}},
    };
    for (const Golden& g : goldens) {
        NetRandom r(g.seed);
        for (uint64_t want : g.out) CHECK_TEXT(hex64(r.Next()), hex64(want));
    }
    // The same seed is the same stream, and another seed another.
    NetRandom a(7), b(7), c(8);
    bool same = true, differs = false;
    for (int i = 0; i < 64; ++i) {
        const uint64_t x = a.Next(), y = b.Next(), z = c.Next();
        same = same && x == y;
        differs = differs || x != z;
    }
    CHECK(same);
    CHECK(differs);
}

void testBelowAndChanceAreIntegerArithmetic() {
    NetRandom r(99);
    CHECK_EQ(r.Below(0), uint64_t(0));       // nothing to choose from
    CHECK_EQ(r.Below(1), uint64_t(0));
    // Below(n) is Next() % n: the second implementation's arithmetic, on a stream whose outputs are pinned above.
    NetRandom raw(0), mod(0);
    for (uint64_t n : {uint64_t(2), uint64_t(3), uint64_t(1000000), uint64_t(1) << 40, ~uint64_t(0)}) CHECK_EQ(mod.Below(n), raw.Next() % n);
    // 0 is never and a million and above is always, whatever the draw.
    NetRandom never(5), always(5);
    bool anyNever = false, allAlways = true;
    for (int i = 0; i < 2000; ++i) {
        anyNever = anyNever || never.Chance(0);
        allAlways = allAlways && always.Chance(kPpm) && always.Chance(kPpm + 5);
    }
    CHECK(!anyNever);
    CHECK(allAlways);
    // The boundary, which no count of hits can see: a draw whose residue is R is a hit at R + 1 parts per million and a miss at R.
    for (uint64_t seed : {uint64_t(1), uint64_t(2), uint64_t(0x1234), uint64_t(0xFEED)}) {
        NetRandom probe(seed);
        const uint32_t residue = uint32_t(probe.Next() % kPpm);
        NetRandom miss(seed), hit(seed);
        CHECK_MSG(!miss.Chance(residue), "a chance of exactly the draw's residue is a miss");
        CHECK_MSG(hit.Chance(residue + 1), "and one part per million more is a hit");
    }
    // And a tenth is about a tenth.
    NetRandom tenth(11);
    int hits = 0;
    for (int i = 0; i < 100000; ++i) hits += tenth.Chance(100000) ? 1 : 0;
    CHECK(hits > 9500 && hits < 10500);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// One impairment at a time
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testADefaultProfileIsAPerfectLinkAndTheCountersSayWhatHappened() {
    Rig rig(LinkProfile{}, 1);
    CHECK(rig.send(0, 100));
    CHECK(rig.send(1, 40));
    CHECK(rig.send(2, 1200));
    // Nothing is held: a perfect link is released by the Send itself (its release time is now), and arrives in send order at once.
    std::vector<Arrival> got;
    rig.collect(got);
    CHECK_EQ(got.size(), size_t(3));
    CHECK(got.size() == 3 && got[0].id == 0 && got[1].id == 1 && got[2].id == 2);
    CHECK(got.size() == 3 && got[0].size == 100 && got[1].size == 40 && got[2].size == 1200);
    const LinkCounters& c = rig.link.Link();
    CHECK_EQ(c.offered, uint64_t(3));
    CHECK_EQ(c.bytesOffered, uint64_t(1340));
    CHECK_EQ(c.released, uint64_t(3));
    CHECK_EQ(c.bytesReleased, uint64_t(1340));
    CHECK_EQ(dropsOf(c) + c.duplicated + c.reordered + c.burstsEntered, uint64_t(0));
    CHECK_EQ(rig.link.InFlight(), size_t(0));
    CHECK(accountedFor(rig.link));
    // The simulator's Transport view: what it accepted, and the receiver's own endpoint counted what it took.
    CHECK_EQ(rig.link.Counters().sent, uint64_t(3));
    CHECK_EQ(rig.link.Counters().bytesSent, uint64_t(1340));
    CHECK_EQ(rig.link.Counters().refused, uint64_t(0));
    CHECK(rig.link.LocalAddress() == rig.sender.LocalAddress());
}

void testLatencyIsExactAndJitterStaysInItsBand() {
    {
        LinkProfile p;
        p.latencyMicros = 7000;
        Rig rig(p, 3);
        rig.send(1, 100);
        std::vector<Arrival> got;
        rig.time.Advance(6999);
        rig.link.Pump();
        rig.collect(got);
        CHECK_MSG(got.empty(), "6,999 microseconds in: not yet");
        CHECK_EQ(rig.link.InFlight(), size_t(1));
        rig.time.Advance(1);
        rig.link.Pump();
        rig.collect(got);
        CHECK_MSG(got.size() == 1 && got[0].at == 7000, "7,000 microseconds in: now, and not a microsecond later");
        CHECK(accountedFor(rig.link));
    }
    {
        // 10 ms and up to 40 ms more. The receiver looks once a millisecond, so a recorded delay is the true one rounded UP to a millisecond: in [10, 50] ms, and a long stream shows both ends.
        LinkProfile p;
        p.latencyMicros = 10000;
        p.jitterMicros = 40000;
        Rig rig(p, 4);
        const std::vector<Arrival> got = runStream(rig, 4000, 1000);
        CHECK_EQ(got.size(), size_t(4000));
        uint64_t lo = ~uint64_t(0), hi = 0, sum = 0;
        for (const Arrival& a : got) {
            const uint64_t delay = a.at - uint64_t(a.id) * 1000;
            lo = std::min(lo, delay);
            hi = std::max(hi, delay);
            sum += delay;
        }
        CHECK_MSG(lo >= 10000, "never faster than the latency");
        CHECK_MSG(hi <= 50000, "never slower than the latency and the jitter");
        CHECK_MSG(lo <= 11000 && hi >= 49000, "and both ends of the band are reached");
        const uint64_t mean = sum / std::max<size_t>(got.size(), 1);
        CHECK_MSG(mean > 29000 && mean < 32000, "the mean of a uniform jitter is the middle of the band (plus the half millisecond the receiver's looking rounds up)");
        CHECK(accountedFor(rig.link));
    }
}

void testUniformLossIsTheRateAndNothingElse() {
    for (uint64_t seed : {uint64_t(1), uint64_t(2), uint64_t(3)}) {
        LinkProfile p;
        p.lossPpm = 100000;   // one in ten
        Rig rig(p, seed);
        const std::vector<Arrival> got = runStream(rig, 20000, 1000, fixedSize, 1000, 1000);
        const LinkCounters& c = rig.link.Link();
        CHECK_MSG(c.droppedLoss > 1800 && c.droppedLoss < 2200, "a tenth of 20,000, give or take four standard deviations");
        CHECK_EQ(c.droppedLoss + got.size(), uint64_t(20000));
        CHECK_EQ(c.droppedBurst + c.droppedMtu + c.droppedBandwidth + c.duplicated + c.reordered + c.burstsEntered, uint64_t(0));
        // And the survivors are in order and on time: loss alone moves nothing.
        bool inOrder = true, onTime = true;
        for (size_t i = 0; i < got.size(); ++i) {
            inOrder = inOrder && (i == 0 || got[i].id > got[i - 1].id);
            onTime = onTime && got[i].at == uint64_t(got[i].id) * 1000;
        }
        CHECK(inOrder);
        CHECK(onTime);
        CHECK(accountedFor(rig.link));
    }
    // A million parts in a million drops everything, and none drops nothing.
    LinkProfile all;
    all.lossPpm = kPpm;
    Rig everything(all, 1);
    CHECK_EQ(runStream(everything, 300, 1000, fixedSize, 1000, 1000).size(), size_t(0));
    CHECK_EQ(everything.link.Link().droppedLoss, uint64_t(300));
}

// The mean length of the runs of consecutive datagram numbers that never arrived.
double meanRunOfMissing(const std::vector<Arrival>& got, uint32_t count) {
    std::vector<bool> seen(count, false);
    for (const Arrival& a : got) seen[a.id] = true;
    uint64_t runs = 0, missing = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (seen[i]) continue;
        ++missing;
        if (i == 0 || seen[i - 1]) ++runs;
    }
    return runs == 0 ? 0.0 : double(missing) / double(runs);
}

void testBurstLossComesInRunsAndUniformLossDoesNot() {
    // Enter 2 percent, leave 20 percent: the link is Bad for 0.02 / 0.22 = 9.1 percent of the datagrams and a burst is 5 long on average.
    LinkProfile burst;
    burst.burstEnterPpm = 20000;
    burst.burstExitPpm = 200000;
    Rig a(burst, 6);
    const std::vector<Arrival> gotBurst = runStream(a, 50000, 1000, fixedSize, 1000, 1000);
    const LinkCounters& cb = a.link.Link();
    CHECK_MSG(cb.droppedBurst > 4000 && cb.droppedBurst < 5200, "a tenth of the datagrams, in the chain's stationary share");
    CHECK_EQ(cb.droppedLoss + cb.droppedMtu + cb.droppedBandwidth, uint64_t(0));
    CHECK_MSG(cb.burstsEntered > 700 && cb.burstsEntered < 1100, "about a thousand bursts");
    const double burstRun = meanRunOfMissing(gotBurst, 50000);
    CHECK_MSG(burstRun > 4.0 && burstRun < 6.5, "a burst loses about five in a row");
    CHECK(accountedFor(a.link));

    // The same average loss, uniform: runs of about one and a tenth.
    LinkProfile uniform;
    uniform.lossPpm = 91000;
    Rig b(uniform, 6);
    const std::vector<Arrival> gotUniform = runStream(b, 50000, 1000, fixedSize, 1000, 1000);
    const double uniformRun = meanRunOfMissing(gotUniform, 50000);
    CHECK_MSG(uniformRun > 1.0 && uniformRun < 1.3, "uniform loss at the same rate comes in runs of one and a bit");
    CHECK_MSG(burstRun > 3.0 * uniformRun, "which is what a burst is for");

    // A burst that loses only some of what it carries: burstLossPpm is its own rate, and nothing leaks outside the Bad state.
    LinkProfile half = burst;
    half.burstLossPpm = 500000;
    Rig c(half, 6);
    runStream(c, 50000, 1000, fixedSize, 1000, 1000);
    CHECK_MSG(c.link.Link().droppedBurst > 1800 && c.link.Link().droppedBurst < 2800, "half of the Bad state's datagrams");
    // A chain with no way in never leaves Good, and one with no way out drops everything once it is in.
    LinkProfile never;
    never.burstExitPpm = kPpm;
    Rig d(never, 6);
    runStream(d, 2000, 1000, fixedSize, 1000, 1000);
    CHECK_EQ(d.link.Link().droppedBurst + d.link.Link().burstsEntered, uint64_t(0));
    LinkProfile stuck;
    stuck.burstEnterPpm = kPpm;
    Rig e(stuck, 6);
    CHECK_EQ(runStream(e, 500, 1000, fixedSize, 1000, 1000).size(), size_t(0));
    CHECK_EQ(e.link.Link().droppedBurst, uint64_t(500));
    CHECK_EQ(e.link.Link().burstsEntered, uint64_t(1));
}

void testDuplicatesAreCopiesWithTheirOwnJitter() {
    LinkProfile p;
    p.latencyMicros = 5000;
    p.jitterMicros = 10000;
    p.duplicatePpm = 100000;
    Rig rig(p, 8);
    const std::vector<Arrival> got = runStream(rig, 10000, 1000);
    const LinkCounters& c = rig.link.Link();
    CHECK_MSG(c.duplicated > 850 && c.duplicated < 1150, "a tenth of 10,000");
    CHECK_EQ(got.size(), uint64_t(10000) + c.duplicated);
    std::map<uint32_t, int> times;
    for (const Arrival& a : got) ++times[a.id];
    bool oneOrTwo = times.size() == 10000;
    uint64_t twice = 0;
    for (const auto& kv : times) {
        oneOrTwo = oneOrTwo && (kv.second == 1 || kv.second == 2);
        twice += kv.second == 2 ? 1 : 0;
    }
    CHECK(oneOrTwo);
    CHECK_EQ(twice, c.duplicated);
    // A copy is its own jitter draw, so some copies arrive at another time than their original (and none before the latency).
    std::map<uint32_t, std::vector<uint64_t>> at;
    for (const Arrival& a : got) at[a.id].push_back(a.at);
    uint64_t apart = 0;
    for (const auto& kv : at)
        if (kv.second.size() == 2 && kv.second[0] != kv.second[1]) ++apart;
    CHECK_MSG(apart > c.duplicated / 2, "most copies arrive at a time of their own");
    CHECK_EQ(c.droppedLoss + c.droppedBurst + c.droppedMtu + c.droppedBandwidth, uint64_t(0));
    CHECK(accountedFor(rig.link));
}

void testAnInboxIsHandedTheBytesOfTheOriginalForACopy() {
    LinkProfile p;
    p.duplicatePpm = kPpm;   // every datagram twice
    Rig rig(p, 9);
    const Bytes bytes = makeDatagram(77, 333);
    CHECK(rig.link.Send(rig.receiver.LocalAddress(), bytes.data(), bytes.size()));
    Datagram first, second, third;
    CHECK(rig.receiver.Receive(first));
    CHECK(rig.receiver.Receive(second));
    CHECK(!rig.receiver.Receive(third));
    CHECK(first.bytes == bytes && second.bytes == bytes);
    CHECK(first.from == rig.sender.LocalAddress() && second.from == rig.sender.LocalAddress());
    CHECK_EQ(rig.link.Link().duplicated, uint64_t(1));
    CHECK_EQ(rig.link.Link().released, uint64_t(2));
}

void testReorderingDelaysTheChosenAndLetsTheRestOvertake() {
    LinkProfile p;
    p.latencyMicros = 5000;
    p.reorderPpm = 100000;
    p.reorderDelayMicros = 30000;
    Rig rig(p, 10);
    const std::vector<Arrival> got = runStream(rig, 10000, 5000);
    const LinkCounters& c = rig.link.Link();
    CHECK_MSG(c.reordered > 850 && c.reordered < 1150, "a tenth of 10,000");
    CHECK_EQ(got.size(), size_t(10000));
    uint64_t inversions = 0;
    for (size_t i = 1; i < got.size(); ++i)
        if (got[i].id < got[i - 1].id) ++inversions;
    CHECK_MSG(inversions > 500, "the ones sent after a delayed datagram arrive before it");
    // Exactly the chosen are late: every datagram is at its latency, or at its latency plus the delay.
    bool exact = true;
    uint64_t late = 0;
    for (const Arrival& a : got) {
        const uint64_t delay = a.at - uint64_t(a.id) * 5000;
        exact = exact && (delay == 5000 || delay == 35000);
        late += delay == 35000 ? 1 : 0;
    }
    CHECK(exact);
    CHECK_EQ(late, c.reordered);
    CHECK(accountedFor(rig.link));

    // With no reordering and no jitter nothing overtakes anything, and with jitter wider than the spacing something does.
    LinkProfile plain;
    plain.latencyMicros = 5000;
    Rig quiet(plain, 10);
    const std::vector<Arrival> inOrder = runStream(quiet, 2000, 1000);
    bool monotone = true;
    for (size_t i = 1; i < inOrder.size(); ++i) monotone = monotone && inOrder[i].id > inOrder[i - 1].id;
    CHECK(monotone);
    LinkProfile jittery = plain;
    jittery.jitterMicros = 20000;
    Rig loud(jittery, 10);
    const std::vector<Arrival> shuffled = runStream(loud, 2000, 1000);
    uint64_t swaps = 0;
    for (size_t i = 1; i < shuffled.size(); ++i) swaps += shuffled[i].id < shuffled[i - 1].id ? 1 : 0;
    CHECK_MSG(swaps > 100, "jitter wider than the spacing reorders by itself");

    // A reorder chance with a reorder delay of 0 chooses datagrams and gives them nothing: they are COUNTED as reordered (the counter says how many were chosen) and nothing moves.
    LinkProfile choosing = plain;
    choosing.reorderPpm = kPpm;
    choosing.reorderDelayMicros = 0;
    Rig chosen(choosing, 10);
    const std::vector<Arrival> unmoved = runStream(chosen, 500, 1000);
    CHECK_MSG(chosen.link.Link().reordered == 500 && unmoved == inOrderSized(500), "every datagram was chosen for a delay of nothing: counted, and at its latency");
}

void testASendPumpsOnlyForADatagramItHoldsAndNotForOneItDrops() {
    // The cadence the header states (LinkSimulator.hpp, "WHEN A DATAGRAM ARRIVES"): a Send that HOLDS a datagram hands the due ones to the inner transport, and a Send that DROPS one does not, so what a
    // link delivers when nobody pumps it from outside is the same whatever it lost. A datagram of 50 bytes over a link of 1,000 us latency and an MTU of 100; nothing pumps the link from outside here.
    LinkProfile profile;
    profile.latencyMicros = 1000;
    profile.mtuBytes = 100;
    Rig rig(profile, 1);
    CHECK(rig.send(0, 50));
    CHECK_MSG(rig.link.InFlight() == 1 && rig.link.Link().released == 0, "held for a thousand microseconds");
    rig.time.Advance(1500);
    CHECK(rig.send(1, 200));
    CHECK_MSG(rig.link.Link().droppedMtu == 1 && rig.link.Link().released == 0 && rig.link.InFlight() == 1,
              "a datagram over the MTU is dropped, and the one that was due at 1,000 us is still held at 1,500 us: the dropped Send did not pump");
    std::vector<Arrival> got;
    rig.collect(got);
    CHECK_MSG(got.empty(), "and the receiver has nothing");
    CHECK(rig.send(2, 50));
    CHECK_MSG(rig.link.Link().released == 1 && rig.link.InFlight() == 1, "the next Send that holds a datagram releases the due one (datagram 0) and keeps its own (due at 2,500 us)");
    rig.collect(got);
    CHECK_MSG(got.size() == 1 && got[0].id == 0 && got[0].at == 1500, "datagram 0 reaches the receiver at 1,500 us, the first moment a Send that held something looked at the link");
}

void testTheBandwidthCapSpacesDatagramsAndDropsATail() {
    // 10,000 bytes a second and 100-byte datagrams: each occupies the link for 10 ms. Twenty sent at once leave at 10, 20, 30 ... ms.
    {
        LinkProfile p;
        p.bytesPerSecond = 10000;
        Rig rig(p, 12);
        for (uint32_t i = 0; i < 20; ++i) rig.send(i, 100);
        std::vector<Arrival> got;
        for (uint64_t t = 0; t <= 250000; t += 1000) {
            rig.link.Pump();
            rig.collect(got);
            rig.time.Advance(1000);
        }
        CHECK_EQ(got.size(), size_t(20));
        bool spaced = got.size() == 20;
        for (size_t i = 0; spaced && i < got.size(); ++i) spaced = got[i].id == i && got[i].at == (i + 1) * 10000;
        CHECK_MSG(spaced, "the nth datagram leaves the cap n times ten milliseconds in, in send order");
        CHECK_EQ(rig.link.Link().droppedBandwidth, uint64_t(0));
    }
    // A queue that holds only so long drops the tail: the datagram that would wait 60 ms behind a 55 ms limit is gone, and the one that waits 50 ms is not.
    for (uint64_t limit : {uint64_t(55000), uint64_t(50000), uint64_t(49999), uint64_t(1)}) {
        LinkProfile p;
        p.bytesPerSecond = 10000;
        p.maxQueueMicros = limit;
        Rig rig(p, 12);
        for (uint32_t i = 0; i < 20; ++i) rig.send(i, 100);
        // The nth waits n * 10 ms before it starts, so it passes when n * 10,000 <= limit (a wait equal to the limit passes).
        const uint64_t passes = std::min<uint64_t>(20, limit / 10000 + 1);
        CHECK_EQ(rig.link.Link().droppedBandwidth, uint64_t(20) - passes);
        CHECK_EQ(rig.link.InFlight(), size_t(passes));
        CHECK(accountedFor(rig.link));
    }
    // The cap is off for a datagram sent after the queue has drained: the link is idle again.
    LinkProfile p;
    p.bytesPerSecond = 10000;
    p.maxQueueMicros = 55000;
    Rig rig(p, 12);
    for (uint32_t i = 0; i < 20; ++i) rig.send(i, 100);
    rig.time.Advance(1000000);
    rig.link.Pump();
    std::vector<Arrival> got;
    rig.collect(got);
    CHECK_EQ(got.size(), size_t(6));
    rig.send(100, 100);
    rig.time.Advance(9999);
    rig.link.Pump();
    rig.collect(got);
    CHECK_EQ(got.size(), size_t(6));
    rig.time.Advance(1);
    rig.link.Pump();
    rig.collect(got);
    CHECK_MSG(got.size() == 7 && got.back().id == 100 && got.back().at == 1010000, "ten milliseconds after it was sent, with nothing in front of it");
    // A bigger datagram holds the link longer: 1,000 bytes at 10,000 a second is 100 ms (and the second waits 100 ms, so this link has no queue limit).
    LinkProfile uncapped;
    uncapped.bytesPerSecond = 10000;
    Rig big(uncapped, 12);
    big.send(1, 1000);
    big.send(2, 100);
    big.time.Advance(99999);
    big.link.Pump();
    std::vector<Arrival> bigGot;
    big.collect(bigGot);
    CHECK(bigGot.empty());
    big.time.Advance(1);
    big.link.Pump();
    big.collect(bigGot);
    CHECK_MSG(bigGot.size() == 1 && bigGot[0].id == 1, "the first leaves at 100 ms");
    big.time.Advance(10000);
    big.link.Pump();
    big.collect(bigGot);
    CHECK_MSG(bigGot.size() == 2 && bigGot[1].id == 2 && bigGot[1].at == 110000, "and the second 10 ms behind it");
}

void testTheMtuDropsWhatIsTooBigAndSendStillSaysTrue() {
    LinkProfile p;
    p.mtuBytes = 500;
    Rig rig(p, 13);
    CHECK(rig.send(1, 500));
    CHECK(rig.send(2, 501));
    CHECK(rig.send(3, 1200));
    CHECK(rig.send(4, 4));
    std::vector<Arrival> got;
    rig.collect(got);
    CHECK_MSG(got.size() == 2 && got[0].id == 1 && got[1].id == 4, "500 bytes passes, 501 does not");
    CHECK_EQ(rig.link.Link().droppedMtu, uint64_t(2));
    CHECK_EQ(rig.link.Counters().sent, uint64_t(4));
    CHECK_EQ(rig.link.Counters().refused, uint64_t(0));
    CHECK(accountedFor(rig.link));
}

void testWhatCannotBeSentIsRefusedAndTakesNothingFromTheGenerator() {
    LinkProfile p;
    p.latencyMicros = 1000;
    p.jitterMicros = 100000;
    Rig a(p, 21), b(p, 21);
    const Bytes ok = makeDatagram(5, 64);
    CHECK(!a.link.Send(a.receiver.LocalAddress(), ok.data(), 0));
    CHECK(!a.link.Send(a.receiver.LocalAddress(), nullptr, 10));
    const Bytes tooBig(Transport::kMaxDatagramBytes + 1, 0xAA);
    CHECK(!a.link.Send(a.receiver.LocalAddress(), tooBig.data(), tooBig.size()));
    CHECK_EQ(a.link.Counters().refused, uint64_t(3));
    CHECK_EQ(a.link.Counters().sent, uint64_t(0));
    CHECK_EQ(a.link.Link().offered, uint64_t(0));
    CHECK_EQ(a.link.InFlight(), size_t(0));
    // A refusal draws nothing: the next accepted datagram of a is fated as the first of b, which was never refused anything.
    CHECK(a.link.Send(a.receiver.LocalAddress(), ok.data(), ok.size()));
    CHECK(b.link.Send(b.receiver.LocalAddress(), ok.data(), ok.size()));
    std::vector<Arrival> ga, gb;
    for (uint64_t t = 0; t < 120000; t += 1000) {
        a.link.Pump();
        b.link.Pump();
        a.collect(ga);
        b.collect(gb);
        a.time.Advance(1000);
        b.time.Advance(1000);
    }
    CHECK_MSG(ga.size() == 1 && gb.size() == 1 && ga[0].at == gb[0].at, "the same draw, so the same jitter");
    // A datagram of exactly the largest size is accepted.
    const Bytes largest(Transport::kMaxDatagramBytes, 1);
    CHECK(a.link.Send(a.receiver.LocalAddress(), largest.data(), largest.size()));
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// What does not move when something else does, and what adds up
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testEveryDatagramTakesSevenDrawsWhateverItsFate() {
    // A has latency and jitter and nothing else. B adds loss, C adds a burst chain, D an MTU: each drops some datagrams, and every datagram that B, C and D still deliver arrives at the
    // time A gave it, because a dropped datagram takes the same seven draws a delivered one does and so cannot move the jitter of the ones after it.
    LinkProfile base;
    base.latencyMicros = 20000;
    base.jitterMicros = 80000;
    auto arrivals = [&](const LinkProfile& profile) {
        Rig rig(profile, 31);
        const std::vector<Arrival> got = runStream(rig, 3000, 1000, [](uint32_t id) -> size_t { return 40 + (id % 7) * 100; });
        std::map<uint32_t, uint64_t> at;
        for (const Arrival& a : got) at[a.id] = a.at;
        return at;
    };
    const std::map<uint32_t, uint64_t> reference = arrivals(base);
    CHECK_EQ(reference.size(), size_t(3000));
    LinkProfile loss = base;
    loss.lossPpm = 300000;
    LinkProfile burst = base;
    burst.burstEnterPpm = 50000;
    burst.burstExitPpm = 100000;
    LinkProfile mtu = base;
    mtu.mtuBytes = 300;
    LinkProfile cap = base;
    cap.bytesPerSecond = 2000000;   // fast enough that the queue never forms: it must not move the draws either
    for (const LinkProfile* other : {&loss, &burst, &mtu}) {
        const std::map<uint32_t, uint64_t> got = arrivals(*other);
        CHECK_MSG(got.size() < reference.size() && got.size() > 500, "this profile drops a good part of the datagrams");
        bool same = true;
        for (const auto& kv : got) same = same && reference.at(kv.first) == kv.second;
        CHECK_MSG(same, "and the survivors arrive when they arrive on the plain link");
    }
    const std::map<uint32_t, uint64_t> capped = arrivals(cap);
    bool sameCapped = capped.size() == reference.size();
    for (const auto& kv : capped) sameCapped = sameCapped && kv.second >= reference.at(kv.first);
    CHECK(sameCapped);
}

void testEveryDatagramIsAccountedForOnEveryPreset() {
    for (const std::string& name : LinkProfile::PresetNames()) {
        LinkProfile profile;
        CHECK_MSG(LinkProfile::Named(name, profile), name);
        Rig rig(profile, 41);
        Rng sizes(5);
        bool alwaysAccounted = true;
        uint32_t next = 0;
        for (uint64_t t = 0; t < 10000000; t += 1000) {
            if (t % 5000 == 0 && next < 1500) {
                rig.send(next, 20 + size_t(sizes.below(1181)));
                ++next;
            }
            rig.link.Pump();
            std::vector<Arrival> ignored;
            rig.collect(ignored);
            alwaysAccounted = alwaysAccounted && accountedFor(rig.link);
            rig.time.Advance(1000);
        }
        CHECK_MSG(alwaysAccounted, name + ": offered plus duplicated is dropped plus released plus held, at every step");
        CHECK_MSG(rig.link.InFlight() == 0, name + ": and by the end nothing is still held");
        const LinkCounters& c = rig.link.Link();
        CHECK_MSG(c.released == rig.receiver.Counters().received + rig.receiver.Counters().droppedFull,
                  name + ": and every datagram released was taken out of the receiver's inbox");
        CHECK_MSG(rig.link.Counters().sent == 1500 && c.offered == 1500, name + ": all 1,500 were accepted");
    }
}

void testASeedIsAStreamAndAnotherSeedIsAnother() {
    LinkProfile p;
    CHECK(LinkProfile::Named("mobile", p));
    Rig a(p, 100), b(p, 100), c(p, 101);
    const std::vector<Arrival> ga = runStream(a, 1500, 5000), gb = runStream(b, 1500, 5000), gc = runStream(c, 1500, 5000);
    CHECK_MSG(!ga.empty() && ga == gb, "the same seed is the same stream, arrival for arrival");
    CHECK_MSG(ga != gc, "and another seed is another");
    CHECK(a.link.Link().droppedLoss == b.link.Link().droppedLoss && a.link.Link().droppedLoss != c.link.Link().droppedLoss);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The presets, and one drop sequence pinned for each
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

size_t pinnedSize(uint32_t id) {
    // A size schedule that does not depend on the simulator: a fixed hash of the id, 40 to 439 bytes.
    return 40 + size_t((uint64_t(id) * 0x9E3779B97F4A7C15ull >> 33) % 400);
}

// The hash of what a preset delivers: the stream the receiver takes (id, the time it took it, the size) and every counter the link keeps, in a fixed order, as explicit little-endian bytes.
uint64_t deliveredStreamHash(const LinkProfile& profile, uint64_t seed) {
    Rig rig(profile, seed);
    const std::vector<Arrival> got = runStream(rig, 2000, 5000, pinnedSize);
    Fnv h;
    h.u64(got.size());
    for (const Arrival& a : got) {
        h.u32(a.id);
        h.u64(a.at);
        h.u32(a.size);
    }
    const LinkCounters& c = rig.link.Link();
    for (uint64_t v : {c.offered, c.bytesOffered, c.droppedMtu, c.droppedBurst, c.droppedLoss, c.droppedBandwidth, c.duplicated, c.reordered, c.burstsEntered, c.released, c.bytesReleased}) h.u64(v);
    return h.h;
}

constexpr uint64_t kPinSeed = 0x5EED5EED26C0FFEEull;

void testPresetsAreNamedAndPerfectIsTheDefault() {
    const std::vector<std::string> names = LinkProfile::PresetNames();
    const std::vector<std::string> expected = {"perfect", "lan", "broadband", "wifi", "mobile", "congested", "hostile"};
    CHECK(names == expected);
    for (const std::string& name : expected) {
        LinkProfile p;
        p.latencyMicros = 12345;   // proves that Named overwrites the whole profile and does not merge into it
        p.mtuBytes = 99;
        CHECK_MSG(LinkProfile::Named(name, p), name);
        CHECK_MSG(p.latencyMicros != 12345 && p.mtuBytes != 99, name + " replaced the whole profile and did not merge into it");
    }
    LinkProfile perfect, fresh;
    CHECK(LinkProfile::Named("perfect", perfect));
    CHECK(perfect.latencyMicros == fresh.latencyMicros && perfect.jitterMicros == fresh.jitterMicros && perfect.lossPpm == fresh.lossPpm && perfect.burstEnterPpm == fresh.burstEnterPpm &&
          perfect.burstExitPpm == fresh.burstExitPpm && perfect.burstLossPpm == fresh.burstLossPpm && perfect.duplicatePpm == fresh.duplicatePpm && perfect.reorderPpm == fresh.reorderPpm &&
          perfect.reorderDelayMicros == fresh.reorderDelayMicros && perfect.bytesPerSecond == fresh.bytesPerSecond && perfect.maxQueueMicros == fresh.maxQueueMicros && perfect.mtuBytes == fresh.mtuBytes);
    // The MTU is observable only through a datagram bigger than it, which no pinned stream sends: held here (only the worst link has one: 576 bytes, the classic IPv4 minimum, which is under the 1,200 a
    // datagram of the engine may be, so a window of a session that does not fit it is lost whole: LockstepSession.hpp).
    for (const std::string& name : expected) {
        LinkProfile p;
        LinkProfile::Named(name, p);
        CHECK_MSG(p.mtuBytes == (name == "hostile" ? 576u : 0u), name + "'s MTU");
    }
    LinkProfile untouched;
    untouched.latencyMicros = 777;
    CHECK(!LinkProfile::Named("Perfect", untouched));   // names are exact
    CHECK(!LinkProfile::Named("", untouched));
    CHECK(!LinkProfile::Named("dialup", untouched));
    CHECK_EQ(untouched.latencyMicros, uint64_t(777));
    // The ladder is a ladder: each preset is no kinder than the one before in latency, and the last three lose datagrams.
    uint64_t previous = 0;
    for (const std::string& name : expected) {
        LinkProfile p;
        LinkProfile::Named(name, p);
        CHECK_MSG(p.latencyMicros >= previous, name + " is not faster than the preset before it");
        previous = p.latencyMicros;
    }
}

void testEachPresetsDeliveredStreamIsPinned() {
    // Written by a second implementation of the whole pipeline (docs/planning/2026-12-21-s26-mutants/link_model.py, Python, which shares no code with the C++ and gives these seven values): the seed, the
    // 2,000 datagrams 5 ms apart, the sizes and the 1 ms looking are the ones above.
    struct Pin { const char* name; uint64_t hash; };
    const Pin pins[] = {
        {"perfect", 0xe1dab7c44bb690aaull},
        {"lan", 0xe95d8492cf244ae3ull},
        {"broadband", 0xa0b21035a5b6107full},
        {"wifi", 0x15fc9d1ad03fd18bull},
        {"mobile", 0x2eed02b6960e1fe1ull},
        {"congested", 0x55fb3c8add308448ull},
        {"hostile", 0x1a9a2ee7425b5f04ull},
    };
    for (const Pin& pin : pins) {
        LinkProfile p;
        CHECK_MSG(LinkProfile::Named(pin.name, p), pin.name);
        CHECK_TEXT(std::string(pin.name) + " " + hex64(deliveredStreamHash(p, kPinSeed)), std::string(pin.name) + " " + hex64(pin.hash));
    }
    // And the hash can tell: another seed, or one rate changed by a part in a million, is another stream.
    LinkProfile mobile;
    LinkProfile::Named("mobile", mobile);
    const uint64_t base = deliveredStreamHash(mobile, kPinSeed);
    CHECK(deliveredStreamHash(mobile, kPinSeed + 1) != base);
    LinkProfile nudged = mobile;
    nudged.lossPpm += 50000;
    CHECK(deliveredStreamHash(nudged, kPinSeed) != base);
    LinkProfile later = mobile;
    later.latencyMicros += 1000;
    CHECK(deliveredStreamHash(later, kPinSeed) != base);
}

void testTheLossyPresetsReallyLoseAndThePerfectOnesDoNot() {
    for (const std::string& name : LinkProfile::PresetNames()) {
        LinkProfile p;
        LinkProfile::Named(name, p);
        Rig rig(p, kPinSeed);
        const std::vector<Arrival> got = runStream(rig, 2000, 5000, pinnedSize);
        const LinkCounters& c = rig.link.Link();
        if (name == "perfect" || name == "lan") {
            CHECK_MSG(got.size() == 2000 && dropsOf(c) == 0, name + " loses nothing");
        } else {
            CHECK_MSG(dropsOf(c) > 0, name + " loses something");
        }
        if (name == "hostile" || name == "congested") CHECK_MSG(c.droppedBurst > 0 && c.duplicated > 0 && c.reordered > 0, name + " bursts, duplicates and reorders");
        CHECK_MSG(accountedFor(rig.link) && rig.link.InFlight() == 0, name);
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The simulator as a Transport
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testASetProfileIsForTheNextDatagramAndTheOnesHeldKeepTheirTime() {
    LinkProfile slow;
    slow.latencyMicros = 100000;
    Rig rig(slow, 51);
    rig.send(1, 100);
    LinkProfile fast;
    rig.link.SetProfile(fast);
    CHECK_EQ(rig.link.Profile().latencyMicros, uint64_t(0));
    rig.send(2, 100);
    std::vector<Arrival> got;
    rig.collect(got);
    CHECK_MSG(got.size() == 1 && got[0].id == 2, "the new profile is a perfect link: the second arrives at once");
    rig.time.Advance(99999);
    rig.link.Pump();
    rig.collect(got);
    CHECK_EQ(got.size(), size_t(1));
    rig.time.Advance(1);
    rig.link.Pump();
    rig.collect(got);
    CHECK_MSG(got.size() == 2 && got[1].id == 1 && got[1].at == 100000, "the first keeps the release time it was given");
}

void testTheReceivePathIsTheInnerTransportsAndTheNoRouteCountIsToo() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    LinkProfile p;
    p.latencyMicros = 50000;   // an uplink's: it must not touch what comes in
    LinkSimulator link(a, time, p, 3);
    const Bytes bytes = makeDatagram(9, 64);
    CHECK(b.Send(a.LocalAddress(), bytes.data(), bytes.size()));
    Datagram d;
    CHECK_MSG(link.Receive(d), "what b sent a arrives at a through the simulator at once, whatever its uplink's latency");
    CHECK(d.bytes == bytes && d.from == b.LocalAddress());
    CHECK_EQ(link.Counters().received, uint64_t(1));
    CHECK_EQ(link.Counters().bytesReceived, uint64_t(64));
    CHECK(!link.Receive(d));
    // A datagram to an address nobody has: the link says nothing about it and the inner transport counts it when the datagram is released.
    const Address nobody{kLoopbackHost, 40000};
    CHECK(link.Send(nobody, bytes.data(), bytes.size()));
    CHECK_EQ(link.Counters().droppedNoRoute, uint64_t(0));
    time.Advance(50000);
    link.Pump();
    CHECK_EQ(link.Counters().droppedNoRoute, uint64_t(1));
    CHECK(accountedFor(link));

    // A full inbox is counted at the RECEIVER and read through the simulator that wraps it: 300 datagrams to an inbox of 256 leave 44 dropped there.
    VirtualTime time2;
    LoopbackNetwork net2(time2);
    LoopbackTransport& sender = net2.Open();
    LoopbackTransport& receiver = net2.Open();
    LinkSimulator wrapped(receiver, time2, LinkProfile{}, 4);
    for (int i = 0; i < 300; ++i) CHECK(sender.Send(receiver.LocalAddress(), bytes.data(), bytes.size()));
    CHECK_MSG(wrapped.Counters().droppedFull == 44 && receiver.Counters().droppedFull == 44, "the inner transport's full-inbox count is the wrapped endpoint's");
    CHECK_EQ(wrapped.Counters().droppedNoRoute, uint64_t(0));

    // A datagram with no delay at all is delivered ON Send: the receiver finds it without anything being called on the sender's simulator.
    VirtualTime time3;
    LoopbackNetwork net3(time3);
    LoopbackTransport& from = net3.Open();
    LoopbackTransport& to = net3.Open();
    LinkSimulator instant(from, time3, LinkProfile{}, 5);
    CHECK(instant.Send(to.LocalAddress(), bytes.data(), bytes.size()));
    Datagram got;
    CHECK_MSG(to.Receive(got) && got.bytes == bytes, "a perfect link hands the datagram over before Send returns");

    // Receive is a pump too: an endpoint that only ever looks at its inbox still releases what its own uplink holds, when it is due.
    VirtualTime time4;
    LoopbackNetwork net4(time4);
    LoopbackTransport& x = net4.Open();
    LoopbackTransport& y = net4.Open();
    LinkProfile slow;
    slow.latencyMicros = 5000;
    LinkSimulator viaReceive(x, time4, slow, 6);
    CHECK(viaReceive.Send(y.LocalAddress(), bytes.data(), bytes.size()));
    time4.Advance(5000);
    Datagram nothing;
    CHECK(!viaReceive.Receive(nothing));
    CHECK_MSG(y.Receive(got) && got.bytes == bytes, "a datagram that is due leaves when its sender's simulator is asked for a datagram");
}

void testTheSimulatorsLatencyAddsToTheNetworksOwn() {
    VirtualTime time;
    LoopbackNetwork net(time);
    net.SetLatency(3000);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    LinkProfile p;
    p.latencyMicros = 7000;
    LinkSimulator link(a, time, p, 3);
    const Bytes bytes = makeDatagram(1, 50);
    CHECK(link.Send(b.LocalAddress(), bytes.data(), bytes.size()));
    Datagram d;
    time.Advance(9999);
    link.Pump();
    CHECK(!b.Receive(d));
    time.Advance(1);
    link.Pump();
    CHECK_MSG(!b.Receive(d), "7 ms of link and then 3 ms of network: not at 10 ms exactly, the simulator hands over at 7");
    time.Advance(3000);
    CHECK_MSG(b.Receive(d), "it is in the inbox from 7 ms (sent then) and arrives at 10 ms by the network's clock");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Step 4, the wire: the ack and the clock stamp (SyncPacket)
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

std::string hexOf(const Bytes& bytes) {
    std::string text;
    char buffer[4];
    for (uint8_t b : bytes) {
        std::snprintf(buffer, sizeof(buffer), "%02x", b);
        text += buffer;
    }
    return text;
}

SyncPacket syncOf(uint8_t slot, uint64_t needed, uint64_t sentAt) {
    SyncPacket p;
    p.slot = slot;
    p.nextNeeded = needed;
    p.sentAt = sentAt;
    return p;
}

SyncPacket syncWithEcho(uint8_t slot, uint64_t needed, uint64_t sentAt, uint64_t echoSentAt, uint64_t echoRecvAt) {
    SyncPacket p = syncOf(slot, needed, sentAt);
    p.hasEcho = true;
    p.echoSentAt = echoSentAt;
    p.echoRecvAt = echoRecvAt;
    return p;
}

// Each case: the packet, its body in hex and its sealed form in hex under the default protocol id. Written by a second implementation (Python: the CRC-32 with the id xored into its initial value, the
// varints as 7-bit groups, the header as two nibbles each), not by this encoder.
struct SyncGolden {
    SyncPacket packet;
    const char* body;
    const char* sealed;
};

std::vector<SyncGolden> syncGoldens() {
    return {
        {syncOf(3, 5, 300), "210305ac02", "210305ac02698cedcc"},
        {syncWithEcho(3, 5, 300, 1000, 70000), "211305ac02e807f0a204", "211305ac02e807f0a20467afd134"},
        {syncOf(15, 0, 0), "210f0000", "210f0000726e9c45"},
        {syncOf(7, 128, 16383), "21078001ff7f", "21078001ff7f5a06af79"},
        {syncWithEcho(1, 1, 1, 0, 0), "211101010000", "211101010000f9247490"},
        {syncWithEcho(0, uint64_t(1) << 40, (uint64_t(1) << 63) + 5, ~uint64_t(0), 1), "211080808080802085808080808080808001ffffffffffffffffff0101",
         "211080808080802085808080808080808001ffffffffffffffffff0101b56bef70"},
    };
}

static void testASyncPacketIsTheseBytes() {
    for (const SyncGolden& g : syncGoldens()) {
        Bytes body;
        CHECK(EncodeSyncBody(g.packet, body));
        CHECK_TEXT(hexOf(body), g.body);
        Bytes sealed;
        CHECK(EncodeSyncPacket(g.packet, kDefaultProtocolId, sealed));
        CHECK_TEXT(hexOf(sealed), g.sealed);
        SyncPacket back;
        CHECK_EQ(int(DecodeSyncPacket(sealed.data(), sealed.size(), kDefaultProtocolId, back)), int(DecodeStatus::Ok));
        CHECK_MSG(back == g.packet, std::string("it decodes to the packet it was made from: ") + g.sealed);
        SyncPacket bodyBack;
        CHECK_EQ(int(DecodeSyncBody(body.data(), body.size(), bodyBack)), int(DecodeStatus::Ok));
        CHECK(bodyBack == g.packet);
    }
    // The seal is the game's: another protocol id is another number, from the same body.
    Bytes other;
    CHECK(EncodeSyncPacket(syncOf(7, 128, 16383), 0, other));
    CHECK_TEXT(hexOf(other), "21078001ff7ff3e61770");
    SyncPacket back;
    CHECK_EQ(int(DecodeSyncPacket(other.data(), other.size(), kDefaultProtocolId, back)), int(DecodeStatus::BadChecksum));
    // An echo of two zeros is not no echo: the flag is what says it is there.
    Bytes noEcho, zeroEcho;
    CHECK(EncodeSyncBody(syncOf(1, 1, 1), noEcho));
    CHECK(EncodeSyncBody(syncWithEcho(1, 1, 1, 0, 0), zeroEcho));
    CHECK_MSG(noEcho != zeroEcho && noEcho.size() + 2 == zeroEcho.size(), "the echo flag and its two numbers are written, even for zeros");
}

static void testASyncPacketCannotBeMadeOfWhatItCannotSay() {
    Bytes out{1, 2, 3};
    CHECK_MSG(!EncodeSyncBody(syncOf(16, 0, 0), out) && out.empty(), "a slot is four bits");
    SyncPacket stray = syncOf(1, 2, 3);
    stray.echoSentAt = 9;
    CHECK_MSG(!EncodeSyncBody(stray, out) && out.empty(), "echo numbers without the echo flag could not be read back: refused");
    stray.echoSentAt = 0;
    stray.echoRecvAt = 9;
    CHECK(!EncodeSyncBody(stray, out));
    out = {1};
    CHECK_MSG(!EncodeSyncPacket(syncOf(200, 0, 0), kDefaultProtocolId, out) && out.empty(), "the sealed form refuses the same and leaves nothing");
    CHECK(EncodeSyncPacket(syncOf(15, ~uint64_t(0), ~uint64_t(0)), kDefaultProtocolId, out));
    CHECK_MSG(out.size() <= Transport::kMaxDatagramBytes, "the largest sync packet is a small datagram");
}

static void testASyncPacketHasOneEncodingAndEveryDamageIsRefused() {
    Rng rng(0x5917C0DEull);
    for (int i = 0; i < 400; ++i) {
        SyncPacket p;
        p.slot = uint8_t(rng.below(16));
        p.nextNeeded = rng.next() >> rng.below(64);
        p.sentAt = rng.next() >> rng.below(64);
        p.hasEcho = rng.below(2) == 1;
        if (p.hasEcho) {
            p.echoSentAt = rng.next() >> rng.below(64);
            p.echoRecvAt = rng.next() >> rng.below(64);
        }
        Bytes sealed, again;
        CHECK(EncodeSyncPacket(p, kDefaultProtocolId, sealed));
        SyncPacket back;
        CHECK_EQ(int(DecodeSyncPacket(sealed.data(), sealed.size(), kDefaultProtocolId, back)), int(DecodeStatus::Ok));
        CHECK(back == p);
        CHECK(EncodeSyncPacket(back, kDefaultProtocolId, again));
        CHECK_MSG(again == sealed, "what decodes re-encodes to the same bytes");
    }

    // Every strict prefix, and every flipped bit, of three real packets.
    for (const SyncGolden& g : {syncGoldens()[0], syncGoldens()[1], syncGoldens()[5]}) {
        Bytes sealed;
        CHECK(EncodeSyncPacket(g.packet, kDefaultProtocolId, sealed));
        for (size_t len = 0; len < sealed.size(); ++len) {
            SyncPacket out = g.packet;   // holding a packet: a refusal must take it away
            const DecodeStatus status = DecodeSyncPacket(sealed.data(), len, kDefaultProtocolId, out);
            CHECK_MSG(status != DecodeStatus::Ok, "a prefix of " + std::to_string(len) + " bytes is not a packet");
            CHECK_MSG(out == SyncPacket{}, "and leaves nothing of it in the output");
        }
        for (size_t bit = 0; bit < sealed.size() * 8; ++bit) {
            Bytes flipped = sealed;
            flipped[bit / 8] ^= uint8_t(1u << (bit % 8));
            SyncPacket out = g.packet;
            CHECK_EQ(int(DecodeSyncPacket(flipped.data(), flipped.size(), kDefaultProtocolId, out)), int(DecodeStatus::BadChecksum));
            CHECK_MSG(out == SyncPacket{}, "a damaged datagram leaves nothing of the packet that was there");
        }
    }

    // What is sealed correctly and is still not one packet: the seal protects against damage and says nothing of what the bytes mean.
    const auto status = [](const Bytes& body) {
        const Bytes sealed = SealBody(body, kDefaultProtocolId);
        SyncPacket out;
        return DecodeSyncPacket(sealed.data(), sealed.size(), kDefaultProtocolId, out);
    };
    CHECK_EQ(int(status({0x21, 0x03, 0x05, 0x00})), int(DecodeStatus::Ok));
    CHECK_MSG(status({0x21, 0x23, 0x05, 0x00}) == DecodeStatus::Malformed, "a flag bit that means nothing yet is refused");
    CHECK_MSG(status({0x21, 0x83, 0x05, 0x00}) == DecodeStatus::Malformed, "the top flag bit too");
    CHECK_MSG(status({0x21, 0x13, 0x05, 0x00}) == DecodeStatus::Malformed, "an echo flag with no echo numbers");
    CHECK_MSG(status({0x21, 0x13, 0x05, 0x00, 0x01}) == DecodeStatus::Malformed, "and with one of them");
    CHECK_MSG(status({0x21, 0x03, 0x05, 0x00, 0x00}) == DecodeStatus::Malformed, "a byte left over");
    CHECK_MSG(status({0x21, 0x03, 0x85, 0x00, 0x00}) == DecodeStatus::Malformed, "a varint longer than it needs to be (5 written as two groups)");
    CHECK_MSG(status({0x23, 0x03, 0x05, 0x00}) == DecodeStatus::BadVersion, "another version");
    CHECK_MSG(status({0x20, 0x03, 0x05, 0x00}) == DecodeStatus::BadVersion, "version 0");
    CHECK_MSG(status({0x11, 0x03, 0x05, 0x00}) == DecodeStatus::BadKind, "an input packet's kind");
    CHECK_MSG(status({0x01, 0x03, 0x05, 0x00}) == DecodeStatus::BadKind, "kind 0");
    CHECK_MSG(status({0x31, 0x03, 0x05, 0x00}) == DecodeStatus::BadKind, "kind 3, which nobody has made yet");
    CHECK_MSG(status({0x21, 0x03, 0x05}) == DecodeStatus::TooShort, "a body under four bytes");
    SyncPacket out = syncOf(3, 4, 5);
    CHECK_EQ(int(DecodeSyncPacket(nullptr, 20, kDefaultProtocolId, out)), int(DecodeStatus::TooShort));
    CHECK_MSG(out == SyncPacket{}, "a null buffer that claims bytes leaves nothing");
    const Bytes big(Transport::kMaxDatagramBytes + 1, 0x21);
    out = syncOf(3, 4, 5);
    CHECK_EQ(int(DecodeSyncPacket(big.data(), big.size(), kDefaultProtocolId, out)), int(DecodeStatus::TooLong));
    CHECK_MSG(out == SyncPacket{}, "and so does a datagram that is too long");
}

static void testASyncBodyIsDecodedOrRefusedOnItsOwn() {
    // The body decoder is public and is held on its own: the packet decoder checks sizes first, so none of these refusals is reached through it.
    SyncPacket out = syncOf(9, 9, 9);
    const Bytes ok = {0x21, 0x03, 0x05, 0x00};
    CHECK_EQ(int(DecodeSyncBody(ok.data(), ok.size(), out)), int(DecodeStatus::Ok));
    CHECK_MSG(out.slot == 3 && out.nextNeeded == 5 && out.sentAt == 0 && !out.hasEcho, "a body that is a packet");
    out = syncOf(9, 9, 9);
    CHECK_EQ(int(DecodeSyncBody(ok.data(), 3, out)), int(DecodeStatus::TooShort));
    CHECK_MSG(out == SyncPacket{}, "three bytes: too short, and nothing of the earlier packet is left");
    out = syncOf(9, 9, 9);
    CHECK_EQ(int(DecodeSyncBody(nullptr, 10, out)), int(DecodeStatus::TooShort));
    CHECK_MSG(out == SyncPacket{}, "a null buffer that claims bytes: too short, never read");
    out = syncOf(9, 9, 9);
    const Bytes big(Transport::kMaxDatagramBytes - kSealBytes + 1, 0x21);
    CHECK_EQ(int(DecodeSyncBody(big.data(), big.size(), out)), int(DecodeStatus::TooLong));
    CHECK_MSG(out == SyncPacket{}, "a body of 1,197 bytes cannot be followed by its seal inside a datagram: too long, without being read");
    out = syncOf(9, 9, 9);
    CHECK_EQ(int(DecodeSyncBody(big.data(), big.size() - 1, out)), int(DecodeStatus::Malformed));
    CHECK_MSG(out == SyncPacket{}, "and one byte fewer is read, and refused for what it says");
    const Bytes wrongVersion = {0x23, 0x03, 0x05, 0x00};
    out = syncOf(9, 9, 9);
    CHECK_EQ(int(DecodeSyncBody(wrongVersion.data(), wrongVersion.size(), out)), int(DecodeStatus::BadVersion));
    CHECK_MSG(out == SyncPacket{}, "a refusal for what it says leaves nothing either");
}

static void testTheTwoKindsAreToldApartBySealedBytes() {
    Bytes sync;
    CHECK(EncodeSyncPacket(syncOf(2, 9, 4000), kDefaultProtocolId, sync));
    InputPacket input;
    CHECK_MSG(DecodeInputPacket(sync.data(), sync.size(), kDefaultProtocolId, input) == DecodeStatus::BadKind, "a sealed sync packet is an input decoder's BAD KIND, not its bad seal");
    InputPacket real;
    real.slot = 2;
    real.newestTick = 9;
    real.payloads = {{1, 2}, {3}};
    Bytes inputBytes;
    CHECK(EncodeInputPacket(real, kDefaultProtocolId, inputBytes));
    SyncPacket asSync;
    CHECK_MSG(DecodeSyncPacket(inputBytes.data(), inputBytes.size(), kDefaultProtocolId, asSync) == DecodeStatus::BadKind, "and the other way round");
    CHECK_EQ(int(DecodeInputPacket(inputBytes.data(), inputBytes.size(), kDefaultProtocolId, input)), int(DecodeStatus::Ok));
    CHECK_MSG(input == real, "round 1's packet is untouched by the new kind");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Step 4, network time: NetClock, the suggested input delay and the planned start
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A sample made of what a symmetric link would produce: `rtt` (even) microseconds there and back, the other machine's clock `offset` ahead of mine, no time held by the other machine.
ClockSample symmetricSample(uint64_t base, uint64_t rtt, int64_t offset) {
    ClockSample s;
    s.t0 = base;
    s.t1 = uint64_t(int64_t(base + rtt / 2) + offset);
    s.t2 = s.t1;
    s.t3 = base + rtt;
    return s;
}

static void testAFourTimeSampleGivesTheRoundTripAndTheOffset() {
    NetClock clock;
    CHECK_MSG(!clock.HasEstimate() && clock.RttMicros() == 0 && clock.OffsetMicros() == 0 && clock.JitterMicros() == 0 && clock.Samples() == 0, "no sample, no estimate: zeros, not guesses");
    // I send at 1000 (my clock). It arrives at 5000 on the other clock, which is 3900 ahead of mine (so at 1100 of mine); it answers 100 later (5100); I get that at 1300.
    CHECK(clock.AddSample({1000, 5000, 5100, 1300}));
    CHECK_MSG(clock.HasEstimate(), "one sample is an estimate");
    CHECK_EQ(clock.RttMicros(), uint64_t{200});
    CHECK_EQ(clock.OffsetMicros(), int64_t{3900});
    CHECK_EQ(clock.Samples(), size_t{1});
    CHECK_EQ(clock.Accepted(), uint64_t{1});

    // The other clock BEHIND mine: a negative offset, with the numbers worked the same way.
    NetClock behind;
    CHECK(behind.AddSample({10000, 4000, 4100, 10300}));
    CHECK_EQ(behind.RttMicros(), uint64_t{200});
    CHECK_EQ(behind.OffsetMicros(), int64_t{-6100});

    // The offset is the mean of the two legs' differences and is TRUNCATED TOWARD ZERO when that is not a whole number: (3 + 2) / 2 is 2, and (-3 - 2) / 2 is -2.
    NetClock odd;
    CHECK(odd.AddSample({0, 3, 4, 2}));
    CHECK_EQ(odd.RttMicros(), uint64_t{1});
    CHECK_EQ(odd.OffsetMicros(), int64_t{2});
    NetClock oddNegative;
    CHECK(oddNegative.AddSample({10, 5, 6, 12}));
    CHECK_EQ(oddNegative.RttMicros(), uint64_t{1});
    CHECK_EQ(oddNegative.OffsetMicros(), int64_t{-5});   // ((5-10) + (6-12)) / 2 = -11 / 2 -> -5

    // Time the other machine held the datagram is not part of the round trip: held 80 here, and the rtt is the same 200.
    NetClock held;
    CHECK(held.AddSample({1000, 5000, 5080, 1280}));
    CHECK_EQ(held.RttMicros(), uint64_t{200});
    CHECK_EQ(held.OffsetMicros(), int64_t{3900});

    // The identical clocks and a zero-length trip are a sample, not an error.
    NetClock same;
    CHECK(same.AddSample({50, 50, 50, 50}));
    CHECK_EQ(same.RttMicros(), uint64_t{0});
    CHECK_EQ(same.OffsetMicros(), int64_t{0});
    CHECK(same.HasEstimate());
}

static void testSamplesThatCannotBeTrueAreRefusedAndKeepNothing() {
    NetClock clock;
    CHECK(clock.AddSample({1000, 5000, 5100, 1300}));
    const ClockSample bad[] = {
        {100, 0, 0, 50},                                  // I received before I sent
        {0, 10, 5, 100},                                  // it answered before it received
        {0, 0, 100, 50},                                  // it held the datagram longer than the whole trip
        {NetClock::kMaxMicros + 1, 0, 0, NetClock::kMaxMicros + 2},   // a time above what the arithmetic is built for
        {0, NetClock::kMaxMicros + 1, NetClock::kMaxMicros + 1, 10},
        {0, 0, NetClock::kMaxMicros + 1, 10},
        {0, 0, 0, NetClock::kMaxMicros + 1},
    };
    uint64_t refused = 0;
    for (const ClockSample& s : bad) {
        CHECK_MSG(!clock.AddSample(s), "a sample that cannot be true is refused");
        ++refused;
        CHECK_EQ(clock.Refused(), refused);
    }
    CHECK_MSG(clock.RttMicros() == 200 && clock.OffsetMicros() == 3900 && clock.Samples() == 1 && clock.Accepted() == 1, "and nothing of it is kept");
    // The boundary: exactly the largest time is a time, and the sums stay inside 64 bits.
    NetClock edge;
    CHECK(edge.AddSample({NetClock::kMaxMicros - 10, 0, 0, NetClock::kMaxMicros}));
    CHECK_EQ(edge.RttMicros(), uint64_t{10});
    CHECK_EQ(edge.OffsetMicros(), -int64_t(NetClock::kMaxMicros - 5));   // ((0 - (max - 10)) + (0 - max)) / 2 = -(max - 5)
    CHECK_EQ(edge.Refused(), uint64_t{0});
}

static void testTheEstimateIsTheSampleWithTheLeastRoundTrip() {
    NetClock clock;
    CHECK(clock.AddSample(symmetricSample(1000, 500, 100)));
    CHECK_EQ(clock.OffsetMicros(), int64_t{100});
    CHECK(clock.AddSample(symmetricSample(2000, 200, 200)));
    CHECK_MSG(clock.RttMicros() == 200 && clock.OffsetMicros() == 200, "the quieter sample replaces the estimate");
    CHECK(clock.AddSample(symmetricSample(3000, 800, 300)));
    CHECK_MSG(clock.RttMicros() == 200 && clock.OffsetMicros() == 200, "a noisier one does not");
    CHECK(clock.AddSample(symmetricSample(4000, 200, 400)));
    CHECK_MSG(clock.RttMicros() == 200 && clock.OffsetMicros() == 400, "of two equal round trips the NEWER is the estimate");
    CHECK_EQ(clock.JitterMicros(), uint64_t{600});   // 800 - 200
    CHECK_EQ(clock.Samples(), size_t{4});

    // The window keeps the newest NetClock::kWindow samples: sixteen of 900 push the four above out, and the estimate is no longer the 200.
    for (size_t i = 0; i < NetClock::kWindow; ++i) CHECK(clock.AddSample(symmetricSample(10000 + i * 1000, 900, 7)));
    CHECK_EQ(clock.Samples(), NetClock::kWindow);
    CHECK_EQ(clock.Accepted(), uint64_t{4 + NetClock::kWindow});
    CHECK_MSG(clock.RttMicros() == 900 && clock.OffsetMicros() == 7, "an old quiet sample is forgotten when the window has moved past it");
    CHECK_EQ(clock.JitterMicros(), uint64_t{0});

    // One fewer than the window keeps the oldest of them (the boundary of the eviction).
    NetClock edge;
    CHECK(edge.AddSample(symmetricSample(0, 100, 5)));
    for (size_t i = 1; i < NetClock::kWindow; ++i) CHECK(edge.AddSample(symmetricSample(i * 1000, 900, 9)));
    CHECK_MSG(edge.Samples() == NetClock::kWindow && edge.RttMicros() == 100, "sixteen samples: the first is still in the window");
    CHECK(edge.AddSample(symmetricSample(20000, 900, 9)));
    CHECK_MSG(edge.Samples() == NetClock::kWindow && edge.RttMicros() == 900, "a seventeenth pushes it out");
    CHECK_EQ(edge.JitterMicros(), uint64_t{0});

    clock.Reset();
    CHECK_MSG(!clock.HasEstimate() && clock.Samples() == 0 && clock.RttMicros() == 0 && clock.OffsetMicros() == 0, "Reset forgets the window");
    CHECK_MSG(clock.Accepted() == 4 + NetClock::kWindow && clock.Refused() == 0, "while the counts are of the clock's whole life and survive it");
    CHECK_MSG(clock.RemoteFromLocal(~uint64_t(0)) == ~uint64_t(0) && clock.LocalFromRemote(5) == 5, "and a clock that has forgotten knows nothing: the identity again, unclamped");
    // ... and starts the next one from its first place: a window that began where the last one stopped would be read from the wrong end (the jitter reads the window from its first place).
    NetClock again;
    for (int i = 0; i < 5; ++i) CHECK(again.AddSample(symmetricSample(1000 + i * 100, 400, 0)));
    again.Reset();
    CHECK(again.AddSample(symmetricSample(9000, 100, 7)));
    CHECK(again.AddSample(symmetricSample(9500, 300, 7)));
    CHECK_MSG(again.Samples() == 2 && again.RttMicros() == 100 && again.JitterMicros() == 200, "two samples after a Reset are the two samples: the best of them, and their spread");
}

static void testLocalAndRemoteTimeAreInverseAndClamped() {
    NetClock none;
    CHECK_MSG(none.RemoteFromLocal(1234) == 1234 && none.LocalFromRemote(1234) == 1234, "without an estimate the clocks are taken to agree");
    CHECK_MSG(none.RemoteFromLocal(~uint64_t(0)) == ~uint64_t(0) && none.LocalFromRemote(~uint64_t(0)) == ~uint64_t(0), "and that is the identity, past the clock's range too (nothing is known to clamp to)");
    NetClock clock;
    CHECK(clock.AddSample({1000, 5000, 5100, 1300}));   // the other clock is 3900 ahead
    CHECK_EQ(clock.RemoteFromLocal(1000), uint64_t{4900});
    CHECK_EQ(clock.LocalFromRemote(4900), uint64_t{1000});
    CHECK_EQ(clock.LocalFromRemote(clock.RemoteFromLocal(777777)), uint64_t{777777});
    CHECK_MSG(clock.LocalFromRemote(100) == 0, "a remote time before my clock's zero is zero, never a wrapped number");
    CHECK_MSG(clock.RemoteFromLocal(NetClock::kMaxMicros) == NetClock::kMaxMicros, "and the top stops at the largest time");
    CHECK_MSG(clock.RemoteFromLocal(~uint64_t(0)) == NetClock::kMaxMicros, "whatever it is handed");
    NetClock negative;
    CHECK(negative.AddSample({10000, 4000, 4100, 10300}));   // the other clock is 6100 behind
    CHECK_EQ(negative.RemoteFromLocal(10000), uint64_t{3900});
    CHECK_EQ(negative.LocalFromRemote(3900), uint64_t{10000});
    CHECK_MSG(negative.RemoteFromLocal(100) == 0, "a local time before the other clock's zero is zero");
}

static void testSuggestedInputDelayAndPlannedStart() {
    constexpr uint64_t kTick = 16667;
    // The suggestion is the one-way trip, the jitter and ONE TICK MORE, for the frame a datagram can wait in the inbox before anything looks at it, rounded up to whole ticks.
    CHECK_MSG(SuggestInputDelay(0, 0, kTick) == 1, "a link with no trip needs the frame's tick and no more: and never none");
    CHECK_EQ(SuggestInputDelay(2 * kTick, 0, kTick), 2u);
    CHECK_MSG(SuggestInputDelay(2 * kTick + 2, 0, kTick) == 3, "a microsecond over a tick of one-way trip is another tick");
    CHECK_MSG(SuggestInputDelay(100000, 20000, kTick) == 6, "50 ms one way, 20 ms of jitter and a frame: 5.2 ticks, rounded up");
    CHECK_MSG(SuggestInputDelay(100000, 0, kTick) == 4, "50 ms and a frame is just under 4 ticks");
    CHECK_MSG(SuggestInputDelay(1, 0, kTick) == 1, "an odd rtt halves down");
    CHECK_MSG(SuggestInputDelay(2 * 30 * kTick, 0, kTick) == 31, "thirty ticks of trip");
    CHECK_MSG(SuggestInputDelay(2 * 31 * kTick, 0, kTick) == kMaxInputDelayTicks, "thirty-one: the most a session takes");
    CHECK_MSG(SuggestInputDelay(10000000, 0, kTick) == kMaxInputDelayTicks, "and never past it");
    CHECK_MSG(SuggestInputDelay(~uint64_t(0), ~uint64_t(0), kTick) == kMaxInputDelayTicks, "whatever it is handed, with no overflow");
    CHECK_MSG(SuggestInputDelay(100000, 0, 0) == kMaxInputDelayTicks, "a tick of no time cannot be divided by: the most");
    CHECK_EQ(SuggestInputDelay(2 * 32 * kTick, 0, kTick), kMaxInputDelayTicks);

    const StartPlan plan = PlanStart(1000, 7, 400, 60, 100);
    CHECK_EQ(plan.startTick, uint64_t{7});
    CHECK_MSG(plan.startAtHostMicros == 1000 + 200 + 60 + 100, "now, one way to the slowest peer, its jitter and a margin");
    const StartPlan late = PlanStart(~uint64_t(0) - 5, 7, 400, 60, 100);
    CHECK_MSG(late.startAtHostMicros == ~uint64_t(0), "the end of time is the end of time");
    CHECK_EQ(PlanStart(0, 0, 0, 0, 0).startAtHostMicros, uint64_t{0});
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Step 4, the input exchange: one session, with the other players played by the test
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// What a game's compose function does here: the first byte of each player's payload, as the axis "P<slot>" (an empty payload, a tick before the player's first input, is 0).
Supersonic::Input::TickInput composeBytes(uint64_t, const std::vector<Bytes>& payloads) {
    Supersonic::Input::TickInput input;
    for (size_t slot = 0; slot < payloads.size(); ++slot) input.axes.emplace_back("P" + std::to_string(slot), payloads[slot].empty() ? 0.0f : float(payloads[slot][0]));
    return input;
}

// The other machine's clock is `offset` microseconds ahead of the network's.
class OffsetTime final : public NetTimeSource {
public:
    OffsetTime(const VirtualTime& base, uint64_t offset) : m_base(base), m_offset(offset) {}
    uint64_t NowMicros() const override { return m_base.NowMicros() + m_offset; }

private:
    const VirtualTime& m_base;
    uint64_t m_offset;
};

struct Drained {
    std::vector<InputPacket> inputs;
    std::vector<SyncPacket> syncs;
    size_t other = 0;
};

Drained drain(Transport& transport, uint32_t protocolId = kDefaultProtocolId) {
    Drained d;
    Datagram g;
    while (transport.Receive(g)) {
        InputPacket input;
        const DecodeStatus status = DecodeInputPacket(g.bytes.data(), g.bytes.size(), protocolId, input);
        SyncPacket sync;
        if (status == DecodeStatus::Ok) d.inputs.push_back(input);
        else if (status == DecodeStatus::BadKind && DecodeSyncPacket(g.bytes.data(), g.bytes.size(), protocolId, sync) == DecodeStatus::Ok) d.syncs.push_back(sync);
        else ++d.other;
    }
    return d;
}

// `count` players on one loopback network: the session is slot 0, on the first endpoint, and the test plays the others from theirs; `strangers` more endpoints belong to nobody in the table.
struct Table {
    struct Composed {
        uint64_t tick;
        std::vector<Bytes> payloads;
    };

    VirtualTime time;
    LoopbackNetwork net{time};
    std::vector<LoopbackTransport*> ep;
    QueuedInputProvider sink;
    entt::registry registry;
    std::vector<Composed> composed;
    std::unique_ptr<LockstepSession> session;

    explicit Table(uint8_t count, const std::function<void(LockstepConfig&)>& tweak = {}, size_t strangers = 1) {
        for (size_t i = 0; i < size_t(count) + strangers; ++i) ep.push_back(&net.Open());
        LockstepConfig config;
        config.localSlot = 0;
        config.playerCount = count;
        config.startTick = 0;
        config.inputDelayTicks = 0;
        for (uint8_t i = 0; i < count; ++i) config.peers.push_back(ep[i]->LocalAddress());
        if (tweak) tweak(config);
        session = std::make_unique<LockstepSession>(*ep[0], time, sink, config, [this](uint64_t tick, const std::vector<Bytes>& payloads) {
            composed.push_back({tick, payloads});
            return composeBytes(tick, payloads);
        });
    }

    // From endpoint `from`, a packet naming `slot`, newest tick first.
    void input(size_t from, uint8_t slot, uint64_t newest, const std::vector<Bytes>& payloads, uint32_t protocolId = kDefaultProtocolId) {
        InputPacket packet;
        packet.slot = slot;
        packet.newestTick = newest;
        packet.payloads = payloads;
        Bytes bytes;
        CHECK_MSG(EncodeInputPacket(packet, protocolId, bytes), "the test's own packet encodes");
        ep[from]->Send(ep[0]->LocalAddress(), bytes.data(), bytes.size());
    }

    // The player `slot` sends its ticks first..last (value = tick + 1 unless `valueOf` says otherwise), in packets of at most 16, newest packet first (as a game's would arrive).
    void ticks(size_t from, uint8_t slot, uint64_t first, uint64_t last, uint8_t base = 1) {
        for (uint64_t hi = last + 1; hi > first;) {
            const uint64_t newest = hi - 1;
            const uint64_t lo = newest + 1 - first >= 16 ? newest + 1 - 16 : first;
            std::vector<Bytes> payloads;
            for (uint64_t t = newest + 1; t > lo; --t) payloads.push_back({uint8_t(base + (t - 1) % 200)});
            input(from, slot, newest, payloads);
            hi = lo;
        }
    }

    void sync(size_t from, uint8_t slot, uint64_t needed, uint64_t sentAt = 1, uint32_t protocolId = kDefaultProtocolId) {
        Bytes bytes;
        CHECK(EncodeSyncPacket(syncOf(slot, needed, sentAt), protocolId, bytes));
        ep[from]->Send(ep[0]->LocalAddress(), bytes.data(), bytes.size());
    }

    void pump(uint64_t runTick = 0) { session->Pump(runTick); }
    void advance(uint64_t micros) { time.Advance(micros); }
    const LockstepCounters& c() const { return session->Counters(); }
};

// Whether a session built with `config` is usable; the problem it states if not.
std::string problemOf(const std::function<void(LockstepConfig&)>& tweak) {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    LockstepConfig config;
    config.localSlot = 0;
    config.playerCount = 2;
    config.peers = {a.LocalAddress(), b.LocalAddress()};
    tweak(config);
    QueuedInputProvider sink;
    LockstepSession session(a, time, sink, config, composeBytes);
    if (session.Valid()) return "";
    // An inert session sends nothing and takes nothing, whatever it is pumped with.
    CHECK_MSG(!session.PushLocal({1}) && session.Counters().localRefused == 1, "an inert session refuses a local payload");
    b.Send(a.LocalAddress(), reinterpret_cast<const uint8_t*>("xxxx"), 4);
    session.Pump(0);
    CHECK_MSG(a.Counters().sent == 0 && session.Counters().datagramsReceived == 0 && sink.Queued() == 0, "and sends nothing, takes nothing and composes nothing");
    session.Flush();
    CHECK_MSG(a.Counters().sent == 0, "a flush sends nothing either");
    CHECK_MSG(!session.Complete(0) && !session.Complete(1000) && !session.NeedsLocal(0), "nothing is complete and nothing is needed (and no player's ring is read: there is none)");
    CHECK_MSG(session.NextLocalTick() == 0 && session.ComposedThrough() == 0, "no neutral ticks were made for a start that never happened");
    return session.Problem();
}

static void testASessionWithAnImpossibleConfigurationIsInertAndSaysWhy() {
    CHECK_TEXT(problemOf([](LockstepConfig&) {}), "");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.playerCount = 1; c.peers.resize(1); }).empty(), "one player is not a game for the network");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.playerCount = 17; c.peers.resize(17); }).empty(), "slots are four bits");
    CHECK_MSG(problemOf([](LockstepConfig& c) { c.playerCount = 16; c.peers.clear(); for (uint16_t i = 0; i < 16; ++i) c.peers.push_back({kLoopbackHost, uint16_t(5000 + i)}); }).empty(), "sixteen players is the most, and it works");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.localSlot = 2; }).empty(), "a local slot past the players");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.inputDelayTicks = kMaxInputDelayTicks + 1; }).empty(), "a delay past the most");
    CHECK_MSG(problemOf([](LockstepConfig& c) { c.inputDelayTicks = kMaxInputDelayTicks; }).empty(), "the most is fine");
    CHECK_MSG(problemOf([](LockstepConfig& c) { c.inputDelayTicks = 0; }).empty(), "and so is none");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.inputDelayTicks = 0xFFFFFFFFu; }).empty(), "a delay of four billion ticks is refused at once, not built");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.localSlot = 1; c.peers.pop_back(); }).empty(), "an inert session of the second slot (with no table for it) is inert");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.redundancy = 0; }).empty(), "no redundancy sends nothing");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.redundancy = kMaxRedundancy + 1; }).empty(), "more than a packet holds");
    CHECK_MSG(problemOf([](LockstepConfig& c) { c.redundancy = kMaxRedundancy; }).empty(), "the most is fine");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.peers.pop_back(); }).empty(), "an address missing");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.peers.push_back({kLoopbackHost, 4242}); }).empty(), "an address too many");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.playerCount = 3; c.peers.push_back(c.peers[1]); }).empty(), "two other players on one address could not be told apart");
    CHECK_MSG(problemOf([](LockstepConfig& c) { c.playerCount = 3; c.peers.push_back(c.peers[0]); }).empty(), "the local slot's address may equal another's: it is not used");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.startTick = (uint64_t(1) << 62) + 1; }).empty(), "a start tick that a run's ticks could wrap past");
    CHECK_MSG(problemOf([](LockstepConfig& c) { c.startTick = uint64_t(1) << 62; }).empty(), "and the largest that cannot");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.resendMicros = 0; }).empty(), "a resend of no time sends without end");
    CHECK_MSG(!problemOf([](LockstepConfig& c) { c.syncMicros = 0; }).empty(), "a sync of no time too");
    // The local slot's own address is not used, so a table that leaves it blank (or the same as another's) is not an error.
    CHECK_MSG(problemOf([](LockstepConfig& c) { c.peers[0] = Address{}; }).empty(), "the local slot's address is nobody's business");
    CHECK_MSG(problemOf([](LockstepConfig& c) { c.localSlot = 1; c.peers[1] = c.peers[0]; c.peers[0] = Address{kLoopbackHost, 1}; }).empty(), "even a copy of a peer's");
}

static void testTheStartIsNeutralTicksForTheDelayAndTheFirstPumpSaysSo() {
    Table t(2, [](LockstepConfig& c) { c.startTick = 100; c.inputDelayTicks = 3; });
    CHECK(t.session->Valid());
    CHECK_MSG(t.session->NextLocalTick() == 103, "the first local input is for start + delay: the ticks before it are neutral");
    CHECK_MSG(t.session->ComposedThrough() == 100 && t.session->PeerAck(1) == 100 && t.session->NextNeeded(1) == 100, "everything begins at the start tick");
    CHECK_MSG(t.session->NeedsLocal(100), "a run at tick 100 needs the stream to reach 103, and it is at 102");
    CHECK_MSG(!t.session->NeedsLocal(99), "a run at 99 would need only 102, which is there");
    CHECK_MSG(!t.session->Complete(100), "nothing is complete yet");
    t.advance(1234);
    t.pump(100);
    const Drained sent = drain(*t.ep[1]);
    CHECK_EQ(sent.inputs.size(), size_t{1});
    CHECK_EQ(sent.syncs.size(), size_t{1});
    if (sent.inputs.size() == 1) {
        const InputPacket& p = sent.inputs[0];
        CHECK_MSG(p.slot == 0 && p.newestTick == 102 && p.payloads.size() == 3, "the three neutral ticks, newest first");
        for (const Bytes& payload : p.payloads) CHECK_MSG(payload.empty(), "neutral is an empty payload");
    }
    if (sent.syncs.size() == 1) {
        CHECK_MSG(sent.syncs[0].slot == 0 && sent.syncs[0].nextNeeded == 100 && sent.syncs[0].sentAt == 1234 && !sent.syncs[0].hasEcho, "the first sync: what I need, when I said it, no echo yet");
    }
    CHECK_MSG(t.c().inputPacketsSent == 1 && t.c().syncPacketsSent == 1 && t.c().bytesSent == t.ep[0]->Counters().bytesSent, "and the counters agree with the transport's");

    CHECK(t.session->PushLocal({7}));
    CHECK_MSG(t.session->NextLocalTick() == 104 && t.c().localPushed == 1, "a pushed payload is the next tick");
    t.session->Flush();
    const Drained next = drain(*t.ep[1]);
    CHECK_EQ(next.inputs.size(), size_t{1});
    if (next.inputs.size() == 1) {
        CHECK_MSG(next.inputs[0].newestTick == 103 && next.inputs[0].payloads.size() == 4, "a new tick goes out at once, with the ticks before it");
        CHECK_MSG(next.inputs[0].payloads[0] == Bytes{7} && next.inputs[0].payloads[1].empty(), "the new one first");
    }
    CHECK_MSG(!t.session->PushLocal(Bytes(kMaxPayloadBytes + 1, 1)), "a payload past a length byte is refused");
    CHECK_EQ(t.c().localRefused, uint64_t{1});
    CHECK_MSG(t.session->PushLocal(Bytes(kMaxPayloadBytes, 1)), "and the longest one is not");
}

static void testATickIsComposedOnlyWhenEveryPlayerHasItAndWithTheirOwnBytes() {
    Table t(3);
    CHECK(t.session->PushLocal({10}));
    t.pump(0);
    CHECK_MSG(t.session->Report().stalled && t.session->Report().tick == 0 && t.session->Report().missingSlots == 0x6u, "the local input is in, slots 1 and 2 are missing");
    CHECK_MSG(t.composed.empty() && t.sink.Queued() == 0, "nothing is composed, nothing queued");
    t.input(1, 1, 0, {{11}});
    t.pump(0);
    CHECK_MSG(t.session->Report().missingSlots == 0x4u && t.composed.empty() && t.sink.Queued() == 0, "two of three is not a tick");
    CHECK(!t.session->Complete(0));
    t.input(2, 2, 0, {{12}});
    t.pump(0);
    CHECK_EQ(t.composed.size(), size_t{1});
    if (t.composed.size() == 1) {
        CHECK_EQ(t.composed[0].tick, uint64_t{0});
        CHECK_MSG(t.composed[0].payloads.size() == 3 && t.composed[0].payloads[0] == Bytes{10} && t.composed[0].payloads[1] == Bytes{11} && t.composed[0].payloads[2] == Bytes{12}, "each player's bytes in each player's place");
    }
    CHECK_MSG(t.session->ComposedThrough() == 1 && t.session->Complete(0) && !t.session->Complete(1) && !t.session->Report().stalled, "tick 0 is done and the run, now needing tick 1... is not asked yet");
    CHECK_MSG(t.c().composed == 1 && t.sink.Queued() == 1 && t.c().ticksStored == 2, "one tick queued from two stored");
    // And what the simulation is handed is the composed input, through the provider.
    CHECK(t.sink.BeginTick(t.registry, 0));
    CHECK_MSG(Supersonic::Input::GetAxis("P0") == 10.0f && Supersonic::Input::GetAxis("P1") == 11.0f && Supersonic::Input::GetAxis("P2") == 12.0f, "the three axes");
    Supersonic::Input::EndReplayedTick();
    CHECK_MSG(!t.sink.BeginTick(t.registry, 1), "and tick 1 is not there to be handed");
    CHECK_EQ(t.sink.Missed(), uint64_t{1});
}

static void testTicksAreComposedInOrderWhateverOrderTheyArriveIn() {
    Table t(2);
    for (uint64_t tick = 0; tick < 5; ++tick) CHECK(t.session->PushLocal({uint8_t(tick + 1)}));
    t.input(1, 1, 2, {{103}});
    t.pump(0);
    CHECK_MSG(t.composed.empty() && t.session->NextNeeded(1) == 0, "tick 2 first: a hole at 0 and 1, nothing composed, and the ack still says 0");
    CHECK_MSG(t.session->Report().stalled && t.session->Report().tick == 0 && t.session->Report().missingSlots == 0x2u, "the stall is at tick 0");
    t.input(1, 1, 1, {{102}, {101}});
    t.pump(0);
    CHECK_EQ(t.composed.size(), size_t{3});
    for (size_t i = 0; i < t.composed.size(); ++i) {
        CHECK_EQ(t.composed[i].tick, uint64_t(i));
        CHECK_MSG(t.composed[i].payloads[0] == Bytes{uint8_t(i + 1)} && t.composed[i].payloads[1] == Bytes{uint8_t(101 + i)}, "each tick with its own two payloads");
    }
    CHECK_MSG(t.session->NextNeeded(1) == 3 && t.session->ComposedThrough() == 3, "the ack is the first tick not held, 3");
    CHECK_MSG(t.sink.Queued() == 3, "and the provider holds three, in the order a run asks for them");
    for (uint64_t tick = 0; tick < 3; ++tick) {
        CHECK(t.sink.BeginTick(t.registry, tick));
        CHECK_MSG(Supersonic::Input::GetAxis("P1") == float(101 + tick), "tick " + std::to_string(tick) + " carries its own value");
        Supersonic::Input::EndReplayedTick();
    }
}

static void testTheFirstCopyOfATickWinsAndADifferingRepeatIsCountedNotApplied() {
    Table t(2);
    t.input(1, 1, 0, {{5}});
    t.pump(0);
    CHECK_EQ(t.c().ticksStored, uint64_t{1});
    t.input(1, 1, 0, {{5}});
    t.pump(0);
    CHECK_MSG(t.c().ticksDuplicate == 1 && t.c().ticksConflict == 0, "the same bytes again: a duplicate, which is what redundancy and a doubling link make");
    t.input(1, 1, 0, {{6}});
    t.pump(0);
    CHECK_MSG(t.c().ticksConflict == 1 && t.c().ticksStored == 1, "other bytes for a tick that is held: a conflict, and the tick is not changed");
    t.input(1, 1, 0, {{5, 0}});
    t.pump(0);
    CHECK_MSG(t.c().ticksConflict == 2, "a longer payload with the same first byte is another payload");
    CHECK(t.session->PushLocal({9}));
    CHECK_EQ(t.composed.size(), size_t{1});
    if (!t.composed.empty()) CHECK_MSG(t.composed[0].payloads[1] == Bytes{5}, "what ran is the first copy");
    t.input(1, 1, 0, {{5}});
    t.pump(1);
    CHECK_MSG(t.c().ticksStale == 1 && t.c().ticksDuplicate == 1, "a copy of a tick that has been composed is stale, whatever it says");
}

static void testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick() {
    Table t(3);
    // endpoint 3 belongs to nobody in the table
    t.input(3, 1, 0, {{1}});
    t.pump(0);
    CHECK_MSG(t.c().refusedSource == 1 && t.c().ticksStored == 0 && t.c().inputPackets == 0, "a stranger naming slot 1");
    t.input(2, 1, 0, {{1}});
    t.pump(0);
    CHECK_MSG(t.c().refusedSource == 2 && t.session->NextNeeded(1) == 0, "slot 2's address naming slot 1: a forged slot, the real player 1's tick is not taken");
    t.input(1, 0, 0, {{1}});
    t.pump(0);
    CHECK_MSG(t.c().refusedSource == 3, "a peer naming the LOCAL slot");
    t.input(1, 3, 0, {{1}});
    t.input(1, 15, 0, {{1}});
    t.pump(0);
    CHECK_MSG(t.c().refusedSource == 5, "a peer naming a slot that is not a player, 3 and 15");
    t.sync(3, 1, 5);
    t.pump(0);
    CHECK_MSG(t.c().refusedSource == 6 && t.session->PeerAck(1) == 0 && t.c().syncPackets == 0, "a stranger's ack cannot move a player's ack");
    t.sync(2, 1, 5);
    t.pump(0);
    CHECK_MSG(t.c().refusedSource == 7 && t.session->PeerAck(1) == 0, "nor can another player's");

    // And the bytes that are not a packet of this game at all.
    t.input(1, 1, 0, {{1}}, 0x12345678u);
    Bytes damaged;
    InputPacket p;
    p.slot = 1;
    p.newestTick = 0;
    p.payloads = {{1}};
    CHECK(EncodeInputPacket(p, kDefaultProtocolId, damaged));
    damaged[2] ^= 0x10;
    t.ep[1]->Send(t.ep[0]->LocalAddress(), damaged.data(), damaged.size());
    const uint8_t garbage[3] = {1, 2, 3};
    t.ep[1]->Send(t.ep[0]->LocalAddress(), garbage, sizeof(garbage));
    const uint8_t one[1] = {0x21};
    t.ep[1]->Send(t.ep[0]->LocalAddress(), one, 1);
    t.pump(0);
    const Bytes kind3 = SealBody({0x31, 0x03, 0x05, 0x00}, kDefaultProtocolId);
    t.ep[1]->Send(t.ep[0]->LocalAddress(), kind3.data(), kind3.size());
    t.pump(0);
    CHECK_MSG(t.c().refusedMalformed == 5, "another game's seal, a flipped bit, three bytes, one byte, and a sealed packet of a kind nobody has made");
    CHECK_MSG(t.c().datagramsReceived == 12 && t.c().inputPackets == 0 && t.c().syncPackets == 0, "twelve datagrams taken and none accepted");
    CHECK_MSG(t.c().ticksStored == 0 && t.session->NextNeeded(1) == 0 && t.session->NextNeeded(2) == 0, "and not a tick of any of them stored");

    t.input(1, 1, 0, {{1}});
    t.pump(0);
    CHECK_MSG(t.c().inputPackets == 1 && t.c().ticksStored == 1 && t.session->NextNeeded(1) == 1, "the player's own packet from the player's own address is taken");
    t.sync(1, 1, 0);
    t.pump(0);
    CHECK_EQ(t.c().syncPackets, uint64_t{1});

    // A packet that names the LOCAL slot from the local slot's own address (this session's endpoint sending to itself: a reflection) is not a player's: the address check alone would pass it.
    Table r(2);
    r.input(0, 0, 0, {{9}});
    r.sync(0, 0, 3);
    r.pump(0);
    CHECK_MSG(r.c().refusedSource == 2 && r.c().inputPackets == 0 && r.c().syncPackets == 0 && r.c().ticksStored == 0, "an input packet and a sync packet that name the local slot, from the local address");
    CHECK_MSG(r.session->PeerAck(0) == 0 && r.session->NextNeeded(0) == 0, "move neither the ack nor the tick of the player it names");
}

static void testTicksBeforeTheStartBehindTheRunAndPastTheWindowAreIgnoredAndCounted() {
    Table t(2, [](LockstepConfig& c) { c.startTick = 50; });
    t.input(1, 1, 49, {{1}});
    t.pump(50);
    CHECK_MSG(t.c().ticksBeforeStart == 1 && t.c().ticksStored == 0, "the tick before the start");
    t.input(1, 1, 50, {{2}});
    CHECK(t.session->PushLocal({3}));
    t.pump(50);
    CHECK_MSG(t.c().ticksStored == 1 && t.session->ComposedThrough() == 51, "the start tick itself is taken and composed");
    t.input(1, 1, 50, {{2}});
    t.pump(51);
    CHECK_EQ(t.c().ticksStale, uint64_t{1});
    // The window is the ring's 256 ticks from the lowest tick not composed, 51.
    constexpr uint64_t kEdge = 51 + LockstepSession::kRingTicks;
    t.input(1, 1, kEdge - 1, {{4}});
    t.input(1, 1, kEdge, {{5}});
    t.input(1, 1, uint64_t(1) << 40, {{6}});
    t.pump(51);
    CHECK_MSG(t.c().ticksStored == 2 && t.c().ticksAhead == 2, "the last tick of the window is taken; the one past it and one a trillion ahead are not");
    CHECK_MSG(t.session->NextNeeded(1) == 51, "and a tick far ahead moves the ack nowhere: the hole is still at 51");
    // A packet that spans several ticks counts each of its ticks: 52 and 53 are new, 51 is behind nothing yet.
    t.input(1, 1, 53, {{8}, {7}, {6}});
    t.pump(51);
    CHECK_MSG(t.c().ticksStored == 5, "three more");
    CHECK_MSG(t.session->NextNeeded(1) == 54 && t.session->ComposedThrough() == 51, "the ack is 54 and nothing is composed: the local player's tick 51 is not pushed");
    CHECK_MSG(!t.session->Complete(51 + 100), "a tick nobody sent is not complete, whatever else is in its cell");
}

static void testAnAckIsTheFirstTickNotHeldAndOnlyEverMovesForward() {
    Table t(2);
    for (uint64_t tick = 0; tick < 5; ++tick) CHECK(t.session->PushLocal({uint8_t(tick + 1)}));
    t.sync(1, 1, 3, 100);
    t.pump(0);
    CHECK_EQ(t.session->PeerAck(1), uint64_t{3});
    t.sync(1, 1, 2, 90);   // an older datagram, late
    t.pump(0);
    CHECK_MSG(t.session->PeerAck(1) == 3 && t.c().syncPackets == 2, "a late ack is taken as a packet and moves nothing back");
    t.sync(1, 1, 99, 110);
    t.pump(0);
    CHECK_MSG(t.session->PeerAck(1) == 5 && t.c().ackBeyondNewest == 1, "an ack for ticks never scheduled is clamped to what was, and counted");
    t.sync(1, 1, 5, 120);
    t.pump(0);
    CHECK_MSG(t.session->PeerAck(1) == 5 && t.c().ackBeyondNewest == 1, "an ack of exactly the next unscheduled tick is not beyond");
    // What I send as my own ack is the first tick of theirs I do not hold, advancing as the gap closes.
    t.advance(1000000);
    t.input(1, 1, 1, {{1}, {1}});
    t.input(1, 1, 4, {{4}});
    t.pump(0);
    const Drained d = drain(*t.ep[1]);
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().nextNeeded == 2 && d.syncs.back().slot == 0, "I hold 0, 1 and 4: the first I do not hold is 2");
}

static void testRedundancyRepeatsTheNewestTheOldestGapAndStopsWhenAcked() {
    Table t(2, [](LockstepConfig& c) { c.redundancy = 4; c.resendMicros = 50000; c.syncMicros = 100000; });
    t.advance(7000000);   // away from the clock's origin, where "never sent" and "sent at 0" are the same number
    for (uint64_t tick = 0; tick < 10; ++tick) CHECK(t.session->PushLocal({uint8_t(tick + 1)}));
    t.session->Flush();
    Drained d = drain(*t.ep[1]);
    CHECK_EQ(d.inputs.size(), size_t{2});
    CHECK_MSG(t.c().inputPacketsSent == 2, "both packets are counted as sent");
    if (d.inputs.size() == 2) {
        CHECK_MSG(d.inputs[0].newestTick == 9 && d.inputs[0].payloads.size() == 4, "the newest window: ticks 9 to 6");
        CHECK_MSG(d.inputs[0].payloads[0] == Bytes{10} && d.inputs[0].payloads[3] == Bytes{7}, "newest first");
        CHECK_MSG(d.inputs[1].newestTick == 3 && d.inputs[1].payloads.size() == 4, "and the oldest gap, the four the peer needs first: ticks 3 to 0");
        CHECK_MSG(d.inputs[1].payloads[0] == Bytes{4} && d.inputs[1].payloads[3] == Bytes{1}, "newest first inside it");
    }
    t.session->Flush();
    CHECK_MSG(drain(*t.ep[1]).inputs.empty(), "nothing new and no time passed: nothing is sent");
    t.advance(49999);
    t.session->Flush();
    CHECK_MSG(drain(*t.ep[1]).inputs.empty(), "49.999 ms is not the resend interval");
    t.advance(1);
    t.session->Flush();
    d = drain(*t.ep[1]);
    CHECK_MSG(d.inputs.size() == 2 && d.inputs[0].newestTick == 9 && d.inputs[1].newestTick == 3, "50 ms: both windows again, nothing having been acked");

    // The peer now holds through tick 7: the newest window is [8, 9], and nothing is behind it.
    t.sync(1, 1, 8);
    t.pump(0);
    d = drain(*t.ep[1]);
    t.advance(50000);
    t.session->Flush();
    d = drain(*t.ep[1]);
    CHECK_EQ(d.inputs.size(), size_t{1});
    if (d.inputs.size() == 1) CHECK_MSG(d.inputs[0].newestTick == 9 && d.inputs[0].payloads.size() == 2, "only what is not acked: 9 and 8");

    // Everything acked: nothing is repeated, however long it is left.
    t.sync(1, 1, 10);
    t.pump(0);
    d = drain(*t.ep[1]);
    t.advance(5000000);
    t.session->Flush();
    CHECK_MSG(drain(*t.ep[1]).inputs.empty(), "all acked: silence on the input channel");
    // A new tick goes out at once, alone.
    CHECK(t.session->PushLocal({11}));
    t.session->Flush();
    d = drain(*t.ep[1]);
    CHECK_EQ(d.inputs.size(), size_t{1});
    if (d.inputs.size() == 1) CHECK_MSG(d.inputs[0].newestTick == 10 && d.inputs[0].payloads.size() == 1 && d.inputs[0].payloads[0] == Bytes{11}, "tick 10, with nothing behind it that is unacked");
}

static void testAWindowTooBigForADatagramIsCutAndTheRestStillGoesOut() {
    Table t(2);   // redundancy 16
    for (uint64_t tick = 0; tick < 6; ++tick) CHECK(t.session->PushLocal(Bytes(kMaxPayloadBytes, uint8_t(tick + 1))));
    t.session->Flush();
    const Drained d = drain(*t.ep[1]);
    std::set<uint64_t> seen;
    for (const InputPacket& p : d.inputs) {
        CHECK_MSG(p.slot == 0, "from the session");
        for (size_t k = 0; k < p.payloads.size(); ++k) {
            seen.insert(p.newestTick - k);
            CHECK_MSG(p.payloads[k].size() == kMaxPayloadBytes && p.payloads[k][0] == uint8_t(p.newestTick - k + 1), "each payload whole and in its place");
        }
    }
    CHECK_EQ(d.inputs.size(), size_t{2});
    if (d.inputs.size() == 2) {
        CHECK_MSG(d.inputs[0].newestTick == 5 && d.inputs[0].payloads.size() == 4, "the newest packet keeps the NEWEST four that fit (1031 bytes: a fifth would not)");
        CHECK_MSG(d.inputs[1].newestTick == 1 && d.inputs[1].payloads.size() == 2, "the rest the peer has no ack for goes in a second packet, ticks 1 and 0");
    }
    CHECK_MSG(seen == std::set<uint64_t>({0, 1, 2, 3, 4, 5}), "all six ticks went out");
}

static void testTheOldestGapIsCutFromItsNewEndToFitAndTheSendsAreCounted() {
    Table t(2);   // redundancy 16
    t.advance(3000000);
    for (uint64_t tick = 0; tick < 30; ++tick) CHECK(t.session->PushLocal(Bytes(kMaxPayloadBytes, uint8_t(tick + 1))));
    t.session->Flush();
    const Drained d = drain(*t.ep[1]);
    CHECK_EQ(d.inputs.size(), size_t{2});
    if (d.inputs.size() == 2) {
        CHECK_MSG(d.inputs[0].newestTick == 29 && d.inputs[0].payloads.size() == 4, "the newest window: the four newest that fit, 29 to 26");
        CHECK_MSG(d.inputs[1].newestTick == 3 && d.inputs[1].payloads.size() == 4, "the gap the peer needs first is 0 to 15, which does not fit, and is cut from its NEW end: 3 to 0");
        CHECK_MSG(d.inputs[1].payloads[3] == Bytes(kMaxPayloadBytes, 1), "starting at the tick the peer asked for");
    }
    CHECK_EQ(t.c().inputPacketsSent, uint64_t{2});
    // And again only after the resend interval, the gap too (a gap is not sent on every pump).
    t.advance(10000);
    t.session->Flush();
    CHECK_MSG(drain(*t.ep[1]).inputs.empty(), "10 ms later nothing is repeated");
    t.advance(40000);
    t.session->Flush();
    CHECK_MSG(drain(*t.ep[1]).inputs.size() == 2 && t.c().inputPacketsSent == 4, "and at the resend interval both are");
}

static void testAWindowOverThePathsMtuIsLostWholeAndTheSessionCutsOnlyToTheDatagramLimit() {
    // A LIMIT, MEASURED and documented (LockstepSession.hpp): the session cuts a window to kMaxDatagramBytes (1,200) and knows no smaller path. Five ticks of 20 bytes are 2 + 1 + 5 * 21 + 4 = 112 bytes,
    // which a link of 100 bytes drops whole; the same ticks at a redundancy of 3 are 70 and pass. A game sizes payload times redundancy against its path (or lowers the redundancy).
    for (const uint32_t redundancy : {16u, 3u}) {
        VirtualTime time;
        LoopbackNetwork net(time);
        LoopbackTransport& a = net.Open();
        LoopbackTransport& b = net.Open();
        LinkProfile profile;
        profile.mtuBytes = 100;
        LinkSimulator link(a, time, profile, 1);
        QueuedInputProvider sink;
        LockstepConfig config;
        config.localSlot = 0;
        config.playerCount = 2;
        config.inputDelayTicks = 0;
        config.redundancy = redundancy;
        config.peers = {a.LocalAddress(), b.LocalAddress()};
        LockstepSession session(link, time, sink, config, composeBytes);
        CHECK(session.Valid());
        for (uint8_t i = 0; i < 5; ++i) CHECK(session.PushLocal(Bytes(20, uint8_t(i + 1))));
        session.Pump(0);
        const Drained got = drain(b);
        const std::string who = "redundancy " + std::to_string(redundancy) + ": ";
        CHECK_MSG(session.Counters().inputPacketsSent >= 1, who + "the session sent its window");
        if (redundancy == 16) {
            CHECK_MSG(link.Link().droppedMtu == 1 && got.inputs.empty(), who + "112 bytes over a 100-byte path: the window never arrived, and the session was not told");
        } else {
            // The newest window (ticks 2 to 4, 70 bytes) and, because the peer has acked nothing and the window does not reach back to tick 0, the gap window (ticks 0 and 1, 49 bytes): both pass.
            CHECK_MSG(link.Link().droppedMtu == 0 && got.inputs.size() == 2 && got.inputs[0].payloads.size() == 3 && got.inputs[0].newestTick == 4 && got.inputs[1].payloads.size() == 2 && got.inputs[1].newestTick == 1,
                      who + "three ticks are 70 bytes and pass");
        }
    }
}

static void testTheStreamIsTrimmedWhenTheRunCatchesUpToAnAckAlreadyHeld() {
    // The peer acked tick 100 before I had composed any of them (I lacked ITS input): the stream is kept until my own floor reaches the ack, and is let go as the floor moves, so that
    // a long run never runs into the stream's bound (255 ticks ahead of what is both acked and composed).
    Table t(2);
    for (uint64_t tick = 0; tick < 100; ++tick) CHECK(t.session->PushLocal({uint8_t(tick % 200 + 1)}));
    t.sync(1, 1, 100);
    t.pump(0);
    CHECK_MSG(t.session->PeerAck(1) == 100 && t.session->ComposedThrough() == 0, "acked through 99 and composed nothing");
    t.ticks(1, 1, 0, 99);
    t.pump(0);
    CHECK_EQ(t.session->ComposedThrough(), uint64_t{100});
    uint64_t pushed = 0;
    for (uint64_t tick = 100; tick < 300; ++tick) pushed += t.session->PushLocal({uint8_t(tick % 200 + 1)}) ? 1 : 0;
    CHECK_MSG(pushed == 200 && t.c().localRefused == 0, "two hundred more ticks fit: the hundred composed and acked ticks were let go when the floor reached them");
}

static void testLocalInputIsHeldUntilEveryoneHasItAndAFullStreamIsRefused() {
    Table t(2);
    constexpr uint64_t kMost = LockstepSession::kRingTicks - 1;
    for (uint64_t tick = 0; tick < kMost; ++tick) CHECK_MSG(t.session->PushLocal({1}), "a stream may be 255 ticks ahead of the slowest");
    CHECK_MSG(!t.session->PushLocal({1}) && t.c().localRefused == 1 && t.session->NextLocalTick() == kMost, "and the 256th is refused");
    t.ticks(1, 1, 0, 99);
    t.pump(0);
    CHECK_MSG(t.session->ComposedThrough() == 100, "a hundred ticks of the peer composed");
    CHECK_MSG(!t.session->PushLocal({1}), "composing is not enough: the peer has not said it holds what was sent");
    t.sync(1, 1, 100);
    t.pump(0);
    uint64_t pushed = 0;
    while (t.session->PushLocal({1})) ++pushed;
    CHECK_MSG(pushed == 100 && t.session->NextLocalTick() == kMost + 100, "acked and composed through 100: a hundred ticks of room");
    // The other bound: an ack alone, without the local run having composed, does not make room either.
    Table u(2);
    for (uint64_t tick = 0; tick < kMost; ++tick) u.session->PushLocal({1});
    u.sync(1, 1, 5000);
    u.pump(0);
    CHECK_MSG(u.session->PeerAck(1) == kMost && !u.session->PushLocal({1}), "an ack past what was scheduled is clamped, and the stream is still as full as the run's own floor says");
}

static void testAStallIsReportedWithWhoIsMissingAndForHowLong() {
    Table t(2);
    CHECK(t.session->PushLocal({1}));
    t.pump(0);
    const StallReport first = t.session->Report();
    CHECK_MSG(first.stalled && first.tick == 0 && first.missingSlots == 0x2u && first.frames == 1 && first.micros == 0 && first.episodes == 1, "the first stalled pump: one frame, no time yet, one episode");
    t.session->Flush();
    t.advance(16000);
    t.pump(0);
    t.session->Flush();
    t.advance(16000);
    t.pump(0);
    CHECK_MSG(t.session->Report().frames == 3 && t.session->Report().micros == 32000 && t.session->Report().episodes == 1, "a Flush is not a frame: three pumps, 32 ms");
    CHECK_MSG(t.session->Report().longestFrames == 3 && t.session->Report().longestMicros == 32000, "and the longest stall so far includes the one that is going on");
    t.input(1, 1, 0, {{2}});
    t.advance(16000);
    t.pump(0);
    StallReport r = t.session->Report();
    CHECK_MSG(!r.stalled && r.frames == 0 && r.micros == 0 && r.missingSlots == 0, "the episode ends at the first pump that is not stalled");
    CHECK_MSG(r.episodes == 1 && r.framesTotal == 3 && r.microsTotal == 48000 && r.longestFrames == 3 && r.longestMicros == 48000, "and is counted: three frames, 48 ms (to the pump that was not stalled)");

    CHECK(t.session->PushLocal({3}));
    t.advance(16000);
    t.pump(1);
    CHECK_MSG(t.session->Report().stalled && t.session->Report().tick == 1 && t.session->Report().episodes == 2 && t.session->Report().frames == 1, "a second episode, at tick 1");
    t.advance(16000);
    t.pump(1);
    CHECK_MSG(t.session->Report().frames == 2 && t.session->Report().micros == 16000 && t.session->Report().microsTotal == 48000 + 16000, "the total includes the episode in progress");
    t.input(1, 1, 1, {{4}});
    t.advance(16000);
    t.pump(1);
    r = t.session->Report();
    CHECK_MSG(!r.stalled && r.episodes == 2 && r.framesTotal == 5 && r.microsTotal == 48000 + 32000 && r.longestFrames == 3 && r.longestMicros == 48000, "the shorter second episode changes no record");
    // A run that has not reached the start is not stalled.
    Table early(2, [](LockstepConfig& c) { c.startTick = 100; });
    early.pump(5);
    CHECK_MSG(!early.session->Report().stalled && early.session->Report().episodes == 0, "before the start there is nothing to wait for");
}

static void testASilentPeerIsReportedAndNeverReplacedByAnInput() {
    Table t(3, [](LockstepConfig& c) { c.silenceMicros = 500000; });
    CHECK(t.session->PushLocal({1}));
    t.input(1, 1, 0, {{2}});
    t.advance(400000);
    t.sync(1, 1, 1, 400000);
    t.pump(0);
    CHECK_MSG(t.session->Report().silentSlots == 0, "nobody has been quiet for 500 ms");
    t.advance(99999);
    t.pump(0);
    CHECK_EQ(t.session->Report().silentSlots, 0u);
    t.advance(1);
    t.pump(0);
    CHECK_MSG(t.session->Report().silentSlots == 0x4u, "slot 2, never heard, is silent at exactly 500 ms; slot 1 was heard 100 ms ago");
    CHECK_MSG(t.session->Report().stalled && t.session->Report().missingSlots == 0x4u, "and it is the one the run waits for: tick 0 lacks only slot 2");
    t.advance(100000);
    t.input(3, 2, 0, {{99}});   // a stranger, forging slot 2
    t.pump(0);
    CHECK_MSG(t.session->Report().silentSlots == 0x4u && t.c().refusedSource == 1, "a forged packet does not make a player heard");
    t.advance(10000000);
    t.pump(0);
    CHECK_MSG(t.session->ComposedThrough() == 0 && t.composed.empty() && t.sink.Queued() == 0 && t.c().composed == 0, "ten seconds on, nothing is composed: no input is invented for anyone");
    CHECK_MSG(t.session->Report().stalled && t.session->Report().silentSlots == 0x6u && t.session->Report().missingSlots == 0x4u, "reported, and still waiting");
    t.input(2, 2, 0, {{5}});
    t.pump(0);
    CHECK_MSG(t.session->Report().silentSlots == 0x2u && t.composed.size() == 1, "slot 2 speaks: it is heard, the tick is composed with its bytes, and slot 1 is the quiet one");
    if (!t.composed.empty()) CHECK_MSG(t.composed[0].payloads[2] == Bytes{5} && t.composed[0].payloads[1] == Bytes{2}, "their own bytes");

    // The silence of a peer that was never heard is counted from the session's own start, not from the origin of the clock.
    {
        VirtualTime late;
        late.Advance(5000000);
        LoopbackNetwork net(late);
        LoopbackTransport& a = net.Open();
        LoopbackTransport& b = net.Open();
        LockstepConfig config;
        config.localSlot = 0;
        config.playerCount = 2;
        config.silenceMicros = 600000;
        config.peers = {a.LocalAddress(), b.LocalAddress()};
        QueuedInputProvider sink;
        LockstepSession session(a, late, sink, config, composeBytes);
        session.Pump(0);
        CHECK_MSG(session.Report().silentSlots == 0, "5 s after the clock's origin and 0 s after the start: nobody is silent");
        late.Advance(599999);
        session.Pump(0);
        CHECK_EQ(session.Report().silentSlots, 0u);
        late.Advance(1);
        session.Pump(0);
        CHECK_MSG(session.Report().silentSlots == 0x2u, "and 600 ms after the start the other player is");
    }

    // 0 never reports: a session that does not want it is not told it has silent peers.
    Table off(3);
    off.advance(~uint64_t(0) / 4);
    off.pump(0);
    CHECK_MSG(off.session->Report().silentSlots == 0, "no silence interval, no silent peer");
}

static void testASessionThatStartsLateAsksForNoAckBeforeSomethingAdvances() {
    // The ack the session believes it has sent at the start is the start tick itself: a run that starts at tick 100 has nothing to tell its peers until something arrives.
    Table t(2, [](LockstepConfig& c) { c.startTick = 100; c.syncMicros = 10000000; c.ackMicros = 16000; });
    t.pump(100);
    CHECK_EQ(t.c().syncPacketsSent, uint64_t{1});
    t.advance(20000);
    t.pump(100);
    t.advance(20000);
    t.pump(100);
    CHECK_MSG(t.c().syncPacketsSent == 1, "40 ms on, past the ack interval, with nothing received: still the first sync only");
    t.input(1, 1, 100, {{7}});
    t.advance(20000);
    t.pump(100);
    CHECK_MSG(t.c().syncPacketsSent == 2, "a tick arrived, so the ack moved, and one more sync says so");
}

static void testAnAckThatDidNotArriveIsAskedForAgainWhenTheSenderRepeatsItself() {
    Table t(2, [](LockstepConfig& c) { c.syncMicros = 10000000; c.ackMicros = 16000; });
    t.pump(0);
    CHECK_MSG(drain(*t.ep[1]).syncs.size() == 1, "the first sync goes out at once");
    t.input(1, 1, 0, {{1}});
    t.advance(16000);
    t.pump(0);
    Drained d = drain(*t.ep[1]);
    CHECK_MSG(d.syncs.size() == 1 && d.syncs[0].nextNeeded == 1, "an ack that advanced goes out after the ack interval, long before the sync interval");
    // The peer repeats what I hold (my ack did not reach it): the next pump after the ack interval says it again.
    t.input(1, 1, 0, {{1}});
    t.advance(16000);
    t.pump(0);
    d = drain(*t.ep[1]);
    CHECK_MSG(d.syncs.size() == 1 && d.syncs[0].nextNeeded == 1 && t.c().ticksDuplicate == 1, "a repeat of a held tick is answered with the same ack");
    // A new tick advances the ack again, but not twice inside the ack interval.
    t.input(1, 1, 1, {{2}});
    t.advance(1000);
    t.pump(0);
    CHECK_MSG(drain(*t.ep[1]).syncs.empty(), "1 ms after the last ack the new one waits");
    t.advance(15000);
    t.pump(0);
    d = drain(*t.ep[1]);
    CHECK_MSG(d.syncs.size() == 1 && d.syncs[0].nextNeeded == 2, "and goes at 16 ms");
    // And nothing at all when the peer is quiet and the ack has not moved.
    t.advance(16000);
    t.pump(0);
    CHECK_MSG(drain(*t.ep[1]).syncs.empty(), "no news, no ack, until the sync interval");
}

static void testATickTheSinkRefusesHoldsTheSessionAtThatTickAndIsCountedEveryTime() {
    // Somebody else (a layer, a test) already queued tick 1 in the provider: first wins there, so the session's own tick 1 is refused. The session does NOT pass over it: a tick it could not hand
    // over is a tick the run cannot have from it, and the later ticks wait behind it, in order. It is counted at every attempt, so a stall that is the integrator's own is visible.
    Table t(2);
    CHECK(t.sink.Push(1, Supersonic::Input::TickInput{}));
    t.ticks(1, 1, 0, 3);
    for (uint8_t i = 0; i < 4; ++i) CHECK(t.session->PushLocal({uint8_t(10 + i)}));
    t.pump(0);
    // (The compose function is asked again at each attempt, so what it was asked for is not the count of what was handed over: `composed` is.)
    CHECK_MSG(t.session->ComposedThrough() == 1 && !t.composed.empty() && t.composed[0].tick == 0, "tick 0 was composed and the session stands at tick 1");
    CHECK_MSG(t.c().composed == 1 && t.c().composeRefused >= 1, "one composed, and the refusal counted");
    CHECK_MSG(t.session->Complete(1) && t.session->Complete(3), "every player's input for the later ticks is held");
    CHECK_EQ(t.sink.Queued(), size_t{2});
    const uint64_t refused = t.c().composeRefused;
    t.pump(0);
    CHECK_MSG(t.c().composeRefused == refused + 1, "each pump asks again, and is refused again, and counts it");
    CHECK_MSG(t.session->ComposedThrough() == 1 && t.c().composed == 1, "and tick 2 and tick 3 are not composed past it");
    for (const Table::Composed& c : t.composed) CHECK_MSG(c.tick <= 1, "the compose function was never asked about a tick past the refused one");
}

static void testTheEchoIsTheNewestSyncAnOlderOneArrivingLaterChangesNothing() {
    Table t(2, [](LockstepConfig& c) { c.syncMicros = 5000; });
    t.advance(100);
    t.sync(1, 1, 0, 2000);
    t.pump(0);
    Drained d = drain(*t.ep[1]);
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().hasEcho && d.syncs.back().echoSentAt == 2000 && d.syncs.back().echoRecvAt == 100, "the first sync of the peer's is echoed with the time it was taken in");
    // A sync that was sent BEFORE that one and arrives after it (a link reorders) is not the one to echo: the peer's round trip would then be read from an older stamp.
    t.advance(100);
    t.sync(1, 1, 0, 1000);
    t.pump(0);
    t.advance(5000);
    t.pump(0);
    d = drain(*t.ep[1]);
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().hasEcho && d.syncs.back().echoSentAt == 2000 && d.syncs.back().echoRecvAt == 100, "still the newer one, with its own receive time");
    // And a newer one replaces it.
    t.advance(100);
    t.sync(1, 1, 0, 3000);
    t.pump(0);
    t.advance(5000);
    t.pump(0);
    d = drain(*t.ep[1]);
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().echoSentAt == 3000, "a newer sync is the one echoed");
}

static void testADoubledSyncKeepsTheReceiveTimeOfItsFirstArrival() {
    // A link that doubles a datagram delivers the same sync twice, the copy a little later. The echo says when the sync ARRIVED, and the peer reads its round trip from that: the first arrival is
    // the true one, and the copy must not move it (the same stamp is not newer than itself).
    Table t(2, [](LockstepConfig& c) { c.syncMicros = 5000; });
    t.advance(100);
    t.sync(1, 1, 0, 2000);
    t.pump(0);
    t.advance(600);
    t.sync(1, 1, 0, 2000);
    t.pump(0);
    t.advance(5000);
    t.pump(0);
    const Drained d = drain(*t.ep[1]);
    CHECK_MSG(t.c().syncPackets == 2, "both copies were taken");
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().hasEcho && d.syncs.back().echoSentAt == 2000 && d.syncs.back().echoRecvAt == 100,
              "the echo names the sync's stamp and the time of its FIRST arrival (100), not the copy's (700)");
}

static void testASyncComesAtLeastEverySyncInterval() {
    // The boundary of the interval, exactly: nothing a microsecond before it, a sync at it. (The ack, the resend and the gap intervals each have theirs.) No ack is wanted and nothing is unacked, so the
    // sync interval is the only thing that sends.
    Table t(2, [](LockstepConfig& c) { c.syncMicros = 10000; c.ackMicros = 10000000; c.resendMicros = 10000000; });
    t.pump(0);
    CHECK_MSG(drain(*t.ep[1]).syncs.size() == 1, "the first sync goes out at once");
    t.advance(9999);
    t.pump(0);
    CHECK_MSG(drain(*t.ep[1]).syncs.empty(), "9,999 us on: not yet");
    t.advance(1);
    t.pump(0);
    CHECK_MSG(drain(*t.ep[1]).syncs.size() == 1, "and at 10,000 us exactly: the next one");
}

static void testAStampThatIsNotATimeCannotPinTheEcho() {
    // The echo is the NEWEST sync of the peer's, so a stamp nothing can be newer than would hold it for ever: one sync with a sentAt of 2^64 - 1 (a peer that is faulty or whose clock jumped), and the
    // peer's clock would take no sample again, since every echo it was given names a time it refuses. A stamp past NetClock::kMaxMicros is not a time, and is not an echo.
    Table t(2, [](LockstepConfig& c) { c.syncMicros = 5000; });
    t.advance(100);
    t.sync(1, 1, 0, 2000);
    t.pump(0);
    t.advance(100);
    t.sync(1, 1, 0, ~uint64_t(0));
    t.pump(0);
    t.advance(5000);
    t.pump(0);
    Drained d = drain(*t.ep[1]);
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().hasEcho && d.syncs.back().echoSentAt == 2000 && d.syncs.back().echoRecvAt == 100, "the stamp that is not a time was not echoed: the echo is still the sync before it");
    t.advance(100);
    t.sync(1, 1, 0, 3000);
    t.pump(0);
    t.advance(5000);
    t.pump(0);
    d = drain(*t.ep[1]);
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().echoSentAt == 3000, "and a real, newer sync is echoed after it: nothing was pinned");
    CHECK_MSG(t.c().syncPackets == 3, "the stamp's own sync was taken (its ack counts), only its stamp was not");

    // The first sync of a peer being the bad one leaves no echo at all, and the next real one is the first.
    Table u(2, [](LockstepConfig& c) { c.syncMicros = 5000; });
    u.advance(100);
    u.sync(1, 1, 0, ~uint64_t(0));
    u.pump(0);
    u.advance(5000);
    u.pump(0);
    Drained e = drain(*u.ep[1]);
    CHECK_MSG(!e.syncs.empty() && !e.syncs.back().hasEcho, "a first sync whose stamp is not a time is echoed with nothing");
    u.advance(100);
    u.sync(1, 1, 0, 1000);
    u.pump(0);
    u.advance(5000);
    u.pump(0);
    e = drain(*u.ep[1]);
    CHECK_MSG(!e.syncs.empty() && e.syncs.back().hasEcho && e.syncs.back().echoSentAt == 1000, "and the first real one is echoed");

    // The edge itself: 2^60 is the largest time a clock sample may hold, so it is one; one more is not.
    Table v(2, [](LockstepConfig& c) { c.syncMicros = 5000; });
    v.advance(100);
    v.sync(1, 1, 0, NetClock::kMaxMicros);
    v.pump(0);
    v.advance(5000);
    v.pump(0);
    Drained f = drain(*v.ep[1]);
    CHECK_MSG(!f.syncs.empty() && f.syncs.back().hasEcho && f.syncs.back().echoSentAt == NetClock::kMaxMicros, "a stamp of exactly kMaxMicros is a time");
    Table w(2, [](LockstepConfig& c) { c.syncMicros = 5000; });
    w.advance(100);
    w.sync(1, 1, 0, NetClock::kMaxMicros + 1);
    w.pump(0);
    w.advance(5000);
    w.pump(0);
    f = drain(*w.ep[1]);
    CHECK_MSG(!f.syncs.empty() && !f.syncs.back().hasEcho, "a stamp one past it is not");
}

static void testAPeerClockSetBackInRangeHoldsTheEchoUntilItPassesTheOldStamp() {
    // A LIMIT, MEASURED and not repaired: a stamp in range that is OLDER than the echo (a peer whose clock was set back, or one that started over at the same address) is what a late datagram
    // looks like, and is not echoed until the peer's clock passes the old one. The clock is monotonic by contract (core/net/Transport.hpp) and a peer that starts over is a new session (round 3's handshake).
    // What it costs is the peer's own clock estimate going stale, which a run reads only at its start; no tick is affected.
    Table t(2, [](LockstepConfig& c) { c.syncMicros = 5000; });
    t.advance(100);
    t.sync(1, 1, 0, 5000000);
    t.pump(0);
    for (const uint64_t sentAt : {1000ull, 1200ull, 1400ull}) {
        t.advance(5000);
        t.sync(1, 1, 0, sentAt);
        t.pump(0);
    }
    Drained d = drain(*t.ep[1]);
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().hasEcho && d.syncs.back().echoSentAt == 5000000, "the echo is still the sync from before the clock was set back");
    t.advance(5000);
    t.sync(1, 1, 0, 5000001);
    t.pump(0);
    t.advance(5000);
    t.pump(0);
    d = drain(*t.ep[1]);
    CHECK_MSG(!d.syncs.empty() && d.syncs.back().echoSentAt == 5000001, "and it is replaced the moment the peer's clock passes it");
}

static void testOneEchoIsOneSampleHoweverOftenItIsRepeated() {
    Table t(2);
    t.advance(10000);
    // The peer repeats the echo of the same one of my syncs (it has not yet received a newer one): the same two stamps, a later sent time.
    Bytes bytes;
    CHECK(EncodeSyncPacket(syncWithEcho(1, 0, 5200, 1000, 5000), kDefaultProtocolId, bytes));
    t.ep[1]->Send(t.ep[0]->LocalAddress(), bytes.data(), bytes.size());
    CHECK(EncodeSyncPacket(syncWithEcho(1, 0, 5300, 1000, 5000), kDefaultProtocolId, bytes));
    t.ep[1]->Send(t.ep[0]->LocalAddress(), bytes.data(), bytes.size());
    t.pump(0);
    CHECK_MSG(t.c().syncPackets == 2 && t.session->Clock(1).Accepted() == 1, "two packets, one echo, one sample");
    CHECK(EncodeSyncPacket(syncWithEcho(1, 0, 5400, 2000, 5100), kDefaultProtocolId, bytes));
    t.ep[1]->Send(t.ep[0]->LocalAddress(), bytes.data(), bytes.size());
    t.pump(0);
    CHECK_MSG(t.session->Clock(1).Accepted() == 2, "another echo is another sample");
    CHECK_MSG(t.session->Clock(1).Refused() == 0 && t.session->Clock(0).Accepted() == 0, "and none is refused or kept for the wrong player");
}

// A transport with datagrams to give for ever: what a flood looks like to a session that is asked to look once.
class FloodTransport final : public Transport {
public:
    Address LocalAddress() const override { return Address{kLoopbackHost, 1}; }
    bool Send(const Address&, const uint8_t*, size_t size) override { m_counters.sent += size == 0 ? 0 : 1; return size != 0; }
    bool Receive(Datagram& out) override {
        ++given;
        out.from = Address{kLoopbackHost, 2};
        out.bytes = {1, 2, 3};
        return true;
    }
    const TransportCounters& Counters() const override { return m_counters; }
    uint64_t given = 0;

private:
    TransportCounters m_counters;
};

static void testAPumpTakesAtMostFiveHundredAndTwelveDatagramsWhateverIsWaiting() {
    FloodTransport flood;
    VirtualTime time;
    QueuedInputProvider sink;
    LockstepConfig config;
    config.localSlot = 0;
    config.playerCount = 2;
    config.peers = {Address{kLoopbackHost, 1}, Address{kLoopbackHost, 2}};
    LockstepSession session(flood, time, sink, config, composeBytes);
    CHECK(session.Valid());
    session.Pump(0);
    CHECK_MSG(flood.given == LockstepSession::kMaxReceivePerPump && session.Counters().datagramsReceived == LockstepSession::kMaxReceivePerPump, "a pump asks for exactly 512 and no more");
    CHECK_EQ(session.Counters().refusedMalformed, uint64_t(LockstepSession::kMaxReceivePerPump));
    session.Pump(0);
    CHECK_MSG(flood.given == 2 * LockstepSession::kMaxReceivePerPump, "and the next pump takes its own 512: the flood never starves the frame of its other work");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Step 4, network time over a link, and the agreed start
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Two sessions over a loopback network, each over its own simulated uplink, B's clock `offsetB` ahead of the network's. The start tick is far off, so what runs here is the exchange of clock
// stamps and acks and no tick.
struct Duo {
    VirtualTime time;
    OffsetTime timeB;
    LoopbackNetwork net;
    LoopbackTransport& ea;
    LoopbackTransport& eb;
    LinkSimulator linkA;
    LinkSimulator linkB;
    QueuedInputProvider sinkA;
    QueuedInputProvider sinkB;
    std::unique_ptr<LockstepSession> a;
    std::unique_ptr<LockstepSession> b;

    Duo(const LinkProfile& upA, const LinkProfile& upB, uint64_t networkLatency, uint64_t offsetB, uint64_t seed = 1)
        : timeB(time, offsetB), net(time), ea(net.Open()), eb(net.Open()), linkA(ea, time, upA, seed), linkB(eb, time, upB, seed + 1) {
        net.SetLatency(networkLatency);
        LockstepConfig ca;
        ca.localSlot = 0;
        ca.playerCount = 2;
        ca.startTick = 1000000;
        ca.peers = {ea.LocalAddress(), eb.LocalAddress()};
        LockstepConfig cb = ca;
        cb.localSlot = 1;
        a = std::make_unique<LockstepSession>(linkA, time, sinkA, ca, composeBytes);
        b = std::make_unique<LockstepSession>(linkB, timeB, sinkB, cb, composeBytes);
    }

    // Moves the network `micros` in steps of 1 ms (so that a datagram is looked for within a millisecond of its arrival).
    void run(uint64_t micros) {
        for (uint64_t t = 0; t < micros; t += 1000) {
            time.Advance(1000);
            linkA.Pump();
            linkB.Pump();
            a->Pump(0);
            b->Pump(0);
        }
    }
};

static void testClocksAreEstimatedOverALinkWhoseOffsetIsKnown() {
    constexpr uint64_t kOffset = 1234567;
    {
        Duo duo(LinkProfile{}, LinkProfile{}, 20000, kOffset);
        duo.run(1000000);
        const NetClock& ab = duo.a->Clock(1);
        const NetClock& ba = duo.b->Clock(0);
        CHECK_MSG(ab.HasEstimate() && ba.HasEstimate(), "both ends have an estimate after a second");
        CHECK_MSG(ab.RttMicros() == 40000 && ba.RttMicros() == 40000, "20 ms each way is a 40 ms round trip, exactly");
        CHECK_MSG(ab.OffsetMicros() == int64_t(kOffset) && ba.OffsetMicros() == -int64_t(kOffset), "and the other clock's offset is found exactly, with the sign: B's is ahead of A's");
        CHECK_MSG(ab.JitterMicros() == 0, "a link without jitter has none");
        CHECK_MSG(ab.Accepted() >= 5 && ab.Refused() == 0 && ba.Refused() == 0, "samples came at the sync interval, and none was impossible");
        CHECK_MSG(duo.a->Clock(0).Samples() == 0 && duo.a->Clock(7).Samples() == 0 && !duo.a->Clock(0).HasEstimate(), "there is no clock for oneself or for a slot that is not there");
        CHECK_MSG(duo.a->Counters().syncPackets > 0 && duo.b->Counters().refusedSource == 0, "through the sync packets");
    }
    {
        // A's uplink 20 ms slower than B's: the legs are unequal, and the estimate is wrong by half the difference, which is the rtt/2 bound's worst case reached by this link.
        LinkProfile slowUp;
        slowUp.latencyMicros = 20000;
        Duo duo(slowUp, LinkProfile{}, 20000, kOffset);
        duo.run(1000000);
        const NetClock& ab = duo.a->Clock(1);
        const NetClock& ba = duo.b->Clock(0);
        CHECK_MSG(ab.RttMicros() == 60000 && ba.RttMicros() == 60000, "40 ms one way and 20 ms back");
        CHECK_MSG(ab.OffsetMicros() == int64_t(kOffset) + 10000, "A's estimate of B is 10 ms off: half of the 20 ms the legs differ by");
        CHECK_MSG(ba.OffsetMicros() == -int64_t(kOffset) - 10000, "and B's estimate of A is off by the same, the other way (both say the other clock is 10 ms further from them)");
        CHECK_MSG(ab.OffsetMicros() - int64_t(kOffset) <= int64_t(ab.RttMicros() / 2), "inside rtt/2, which is all an unequal link promises");
    }
    {
        // With jitter the estimate is the sample of the quietest round trip, and it stays inside rtt/2 of the truth.
        LinkProfile jittery;
        jittery.latencyMicros = 5000;
        jittery.jitterMicros = 8000;
        Duo duo(jittery, jittery, 10000, kOffset, 7);
        duo.run(3000000);
        const NetClock& ab = duo.a->Clock(1);
        const int64_t error = ab.OffsetMicros() - int64_t(kOffset);
        CHECK_MSG(ab.HasEstimate() && (error < 0 ? -error : error) <= int64_t(ab.RttMicros() / 2), "inside rtt/2 of the truth");
        CHECK_MSG(ab.RttMicros() >= 30000 && ab.RttMicros() <= 48000, "an rtt between the link's minimum (30 ms) and maximum (46 ms, and 2 ms of looking once a millisecond)");
        CHECK_MSG(ab.JitterMicros() > 0, "jitter shows");
    }
}

static void testThePeersBeginTheAgreedStartWithinTheClockEstimatesError() {
    constexpr uint64_t kOffset = 987654321;
    for (const bool unequal : {false, true}) {
        LinkProfile aUplink;
        if (unequal) aUplink.latencyMicros = 20000;
        Duo duo(aUplink, LinkProfile{}, 20000, kOffset);
        duo.run(1000000);
        const NetClock& ab = duo.a->Clock(1);
        const NetClock& ba = duo.b->Clock(0);
        CHECK(ab.HasEstimate() && ba.HasEstimate());
        // The host (A) proposes: tick 600, and a moment on its own clock.
        const StartPlan plan = PlanStart(duo.time.NowMicros(), 600, ab.RttMicros(), ab.JitterMicros(), 10000);
        CHECK_EQ(plan.startTick, uint64_t{600});
        CHECK_MSG(plan.startAtHostMicros == duo.time.NowMicros() + ab.RttMicros() / 2 + ab.JitterMicros() + 10000, "now, one way, the jitter and the margin");
        // A begins when its clock (the network's) reads that. B begins when ITS clock reads the host's moment converted by B's estimate.
        const uint64_t beginA = plan.startAtHostMicros;
        const uint64_t onB = ba.LocalFromRemote(plan.startAtHostMicros);
        const int64_t beginB = int64_t(onB) - int64_t(kOffset);
        const int64_t apart = beginB - int64_t(beginA);
        if (!unequal) CHECK_MSG(apart == 0, "a link with equal legs: the two begin at the same instant");
        else CHECK_MSG(apart == 10000, "the unequal link: B begins 10 ms late, half of the 20 ms the legs differ by");
        CHECK_MSG((apart < 0 ? -apart : apart) <= int64_t(ba.RttMicros() / 2), "and either way within rtt/2");
        CHECK_MSG(beginA > duo.time.NowMicros() + ab.RttMicros() / 2, "the proposal reaches B before anyone begins: the start is more than a one-way trip away");
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Step 4, the proof: lockstep over a bad link
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//
// Each player is a real TickPacer driving a real QueuedInputProvider (whose BeginTick is the one `input-phase` calls), fed by a real session over a real LinkSimulator, on a virtual clock. A tick the
// provider cannot hand is refused exactly as the driver refuses it (the loop breaks and the owed time stays owed). The world the tick runs is a hash that folds in the tick and every player's input as the
// tick READ it (Input::GetAxis), so a tick that ran without a player's input, or with another's, is a different hash. The ORACLE is the same fold over the inputs the players really had, written down
// before any datagram is sent: a pure function of (player, tick). Nothing here reads a wall clock, and a link's loss is a seed.

constexpr float kProofTick = 1.0f / 60.0f;
constexpr uint64_t kQuarterOfADayMicros = 6ull * 60 * 60 * 1000000;   // 21,600,000,000
constexpr uint64_t kTickMicros = 16667;

// The player's real input for a tick: never 0 (0 is what an empty payload, a neutral tick and a missing input all read as), so a world that ran on a placeholder cannot match.
uint8_t trueInput(uint8_t player, uint64_t tick) {
    uint64_t h = (tick + 1) * 0x9E3779B97F4A7C15ull ^ (uint64_t(player) + 1) * 0xBF58476D1CE4E5B9ull;
    h ^= h >> 29;
    h *= 0x94D049BB133111EBull;
    h ^= h >> 32;
    return uint8_t(1 + h % 250);
}

// What a player's tick `tick` holds: its true input, except for the ticks before its first (neutral, for the input delay it chose).
uint8_t expectedInput(uint8_t player, uint64_t tick, uint64_t start, uint32_t delay) {
    return tick < start + delay ? uint8_t(0) : trueInput(player, tick);
}

uint64_t foldTick(uint64_t h, uint64_t tick, const std::vector<uint32_t>& values) {
    Fnv f;
    f.h = h;
    f.u64(tick);
    for (uint32_t v : values) f.u32(v);
    return f.h;
}

std::vector<uint64_t> oracleHashes(uint8_t players, uint64_t start, const std::vector<uint32_t>& delays, uint64_t ticks) {
    std::vector<uint64_t> out;
    uint64_t h = Fnv{}.h;
    for (uint64_t tick = start; tick < start + ticks; ++tick) {
        std::vector<uint32_t> values;
        for (uint8_t q = 0; q < players; ++q) values.push_back(expectedInput(q, tick, start, delays[q]));
        h = foldTick(h, tick, values);
        out.push_back(h);
    }
    return out;
}

// A transport that hands the session what the link delivered, except that every copy of `slot`'s input for `tick` has a bit changed and is sealed again: damage the CRC cannot see.
class TamperTransport final : public Transport {
public:
    TamperTransport(Transport& inner, uint8_t slot, uint64_t tick) : m_inner(inner), m_slot(slot), m_tick(tick) {}
    Address LocalAddress() const override { return m_inner.LocalAddress(); }
    bool Send(const Address& to, const uint8_t* data, size_t size) override { return m_inner.Send(to, data, size); }
    bool Receive(Datagram& out) override {
        if (!m_inner.Receive(out)) return false;
        InputPacket packet;
        if (DecodeInputPacket(out.bytes.data(), out.bytes.size(), kDefaultProtocolId, packet) == DecodeStatus::Ok && packet.slot == m_slot) {
            bool changed = false;
            for (size_t k = 0; k < packet.payloads.size(); ++k) {
                if (packet.newestTick - k == m_tick && !packet.payloads[k].empty()) {
                    packet.payloads[k][0] ^= 0x40;
                    changed = true;
                }
            }
            if (changed) {
                EncodeInputPacket(packet, kDefaultProtocolId, out.bytes);
                ++m_tampered;
            }
        }
        return true;
    }
    const TransportCounters& Counters() const override { return m_inner.Counters(); }
    uint64_t Tampered() const { return m_tampered; }

private:
    Transport& m_inner;
    uint8_t m_slot;
    uint64_t m_tick;
    uint64_t m_tampered{0};
};

struct ProofSetup {
    std::string preset = "perfect";
    uint64_t seed = 0x5EED0001ull;
    uint8_t players = 2;
    uint64_t ticks = 600;
    std::vector<uint64_t> periods;        // per player: microseconds between frames (default one tick's worth)
    std::vector<uint64_t> clockOffsets;   // per player: that machine's clock ahead of the network's (default 0)
    std::vector<uint32_t> delays;         // per player: input delay in ticks (default what SuggestInputDelay says of the preset's own latency and jitter)
    uint32_t redundancy = 16;
    uint64_t resendMicros = 50000;
    uint64_t syncMicros = 100000;
    int64_t tamperTick = -1;              // >= 0: player 1 is handed a different byte for player 0's input at this tick
    uint64_t limitMicros = 0;             // 0: 40 ms a tick and 20 s
    uint64_t startTick = 0;               // the agreed start: every player's run begins at this tick (the oracle, the sessions and the pacers' tick all start here)
    bool pumpLinks = true;                // every link is pumped every millisecond from outside the session (the cadence the stall bounds were measured at); false: only the traffic through a link pumps it
};

struct ProofPlayer {
    uint8_t slot{0};
    uint64_t period{kTickMicros};
    uint64_t nextFrame{0};
    uint64_t lastFrame{0};
    entt::registry registry;
    QueuedInputProvider sink;
    TimeControl time;
    TickPacer pacer;
    std::unique_ptr<LockstepSession> session;
    uint64_t runTick{0};
    uint64_t hash{Fnv{}.h};
    std::vector<uint64_t> hashes;
    uint64_t mismatches{0};
    uint64_t firstMismatch{~uint64_t(0)};
    uint64_t refusedFrames{0};
    double dropped{0.0};
    uint64_t maxTicksInFrame{0};
};

struct ProofResult {
    bool finished = false;
    uint64_t endedAtMicros = 0;
    std::vector<uint32_t> delays;
    std::vector<std::vector<uint64_t>> hashes;
    std::vector<uint64_t> mismatches;
    std::vector<uint64_t> firstMismatch;
    std::vector<StallReport> reports;
    std::vector<LockstepCounters> counters;
    std::vector<LinkCounters> links;
    std::vector<uint64_t> refusedFrames;
    std::vector<double> dropped;
    std::vector<uint64_t> maxTicksInFrame;
    uint64_t tampered = 0;
};

// One frame of one player, as SimulationDriver's loop does it: pump, owe time, and for each owed tick push the local input it needs, ask the provider (a refusal ends the frame's ticks and the time stays owed),
// run the tick, and flush what the tick pushed.
void proofFrame(ProofPlayer& p, uint64_t now, uint8_t players, uint64_t start, const std::vector<uint32_t>& delays) {
    const float delta = float(double(now - p.lastFrame) / 1e6);
    p.lastFrame = now;
    p.session->Pump(p.runTick);
    p.pacer.BeginFrame(p.time, delta, kProofTick);
    bool refused = false;
    uint64_t ran = 0;
    while (p.pacer.NextTick()) {
        while (p.session->NeedsLocal(p.runTick)) {
            if (!p.session->PushLocal({trueInput(p.slot, p.session->NextLocalTick())})) break;
        }
        if (!p.sink.BeginTick(p.registry, p.runTick)) {
            refused = true;
            break;
        }
        p.pacer.BeginTick();
        std::vector<uint32_t> values;
        bool wrong = false;
        for (uint8_t q = 0; q < players; ++q) {
            const float v = Supersonic::Input::GetAxis("P" + std::to_string(q));
            values.push_back(uint32_t(v));
            if (v != float(expectedInput(q, p.runTick, start, delays[q]))) wrong = true;
        }
        if (wrong) {
            ++p.mismatches;
            if (p.firstMismatch == ~uint64_t(0)) p.firstMismatch = p.runTick;
        }
        p.hash = foldTick(p.hash, p.runTick, values);
        p.hashes.push_back(p.hash);
        Supersonic::Input::EndReplayedTick();
        p.pacer.EndTick();
        ++p.runTick;
        ++ran;
    }
    p.pacer.EndFrame();
    p.dropped += p.pacer.Dropped();
    p.session->Flush();
    if (refused) ++p.refusedFrames;
    p.maxTicksInFrame = std::max(p.maxTicksInFrame, ran);
}

ProofResult runProof(const ProofSetup& setup) {
    VirtualTime time;
    LoopbackNetwork net(time);
    LinkProfile profile;
    CHECK_MSG(LinkProfile::Named(setup.preset, profile), "the preset exists: " + setup.preset);
    const uint8_t count = setup.players;
    std::vector<uint32_t> delays = setup.delays;
    if (delays.empty()) delays.assign(count, SuggestInputDelay(2 * profile.latencyMicros, profile.jitterMicros, kTickMicros));

    std::vector<LoopbackTransport*> endpoints;
    for (uint8_t i = 0; i < count; ++i) endpoints.push_back(&net.Open());
    std::vector<std::unique_ptr<LinkSimulator>> links;
    std::vector<std::unique_ptr<TamperTransport>> tampers;
    std::vector<std::unique_ptr<OffsetTime>> clocks;
    std::vector<std::unique_ptr<ProofPlayer>> players;
    for (uint8_t i = 0; i < count; ++i) {
        links.push_back(std::make_unique<LinkSimulator>(*endpoints[i], time, profile, setup.seed + i));
        Transport* transport = links[i].get();
        if (setup.tamperTick >= 0 && i == 1) {
            tampers.push_back(std::make_unique<TamperTransport>(*links[i], uint8_t{0}, uint64_t(setup.tamperTick)));
            transport = tampers.back().get();
        }
        clocks.push_back(std::make_unique<OffsetTime>(time, i < setup.clockOffsets.size() ? setup.clockOffsets[i] : 0));
        auto player = std::make_unique<ProofPlayer>();
        player->slot = i;
        player->runTick = setup.startTick;
        player->period = i < setup.periods.size() ? setup.periods[i] : kTickMicros;
        LockstepConfig config;
        config.localSlot = i;
        config.playerCount = count;
        config.startTick = setup.startTick;
        config.inputDelayTicks = delays[i];
        config.redundancy = setup.redundancy;
        config.resendMicros = setup.resendMicros;
        config.syncMicros = setup.syncMicros;
        for (uint8_t q = 0; q < count; ++q) config.peers.push_back(endpoints[q]->LocalAddress());
        player->session = std::make_unique<LockstepSession>(*transport, *clocks[i], player->sink, config, composeBytes);
        CHECK_MSG(player->session->Valid(), player->session->Problem());
        players.push_back(std::move(player));
    }

    ProofResult result;
    result.delays = delays;
    const uint64_t limit = setup.limitMicros != 0 ? setup.limitMicros : setup.ticks * 40000 + 20000000;
    uint64_t now = 0;
    while (now <= limit) {
        if (setup.pumpLinks) {
            for (auto& link : links) link->Pump();
        }
        for (auto& p : players) {
            if (now >= p->nextFrame) {
                proofFrame(*p, now, count, setup.startTick, delays);
                p->nextFrame += p->period;
            }
        }
        bool done = true;
        for (auto& p : players) done = done && p->runTick >= setup.startTick + setup.ticks;
        if (done) {
            result.finished = true;
            break;
        }
        time.Advance(1000);
        now += 1000;
    }
    result.endedAtMicros = now;
    for (uint8_t i = 0; i < count; ++i) {
        result.hashes.push_back(players[i]->hashes);
        result.mismatches.push_back(players[i]->mismatches);
        result.firstMismatch.push_back(players[i]->firstMismatch);
        result.reports.push_back(players[i]->session->Report());
        result.counters.push_back(players[i]->session->Counters());
        result.links.push_back(links[i]->Link());
        result.refusedFrames.push_back(players[i]->refusedFrames);
        result.dropped.push_back(players[i]->dropped);
        result.maxTicksInFrame.push_back(players[i]->maxTicksInFrame);
    }
    for (auto& t : tampers) result.tampered += t->Tampered();
    return result;
}

struct StallBounds {
    uint64_t maxFrames;   // stalled pumps, over the whole run, for each player
    uint64_t maxMicros;   // the longest single stall, for each player
};

// Empty when the run is a lockstep run that held; the first thing that did not otherwise.
std::string proofFault(const ProofSetup& setup, const ProofResult& r, const StallBounds& bounds) {
    if (!r.finished) return "the run did not reach " + std::to_string(setup.ticks) + " ticks in the time allowed";
    const std::vector<uint64_t> oracle = oracleHashes(setup.players, setup.startTick, r.delays, setup.ticks);
    for (size_t p = 0; p < r.hashes.size(); ++p) {
        if (r.mismatches[p] != 0) return "player " + std::to_string(p) + " ran a tick without the true input of every player, first at tick " + std::to_string(r.firstMismatch[p]);
        if (r.hashes[p].size() < setup.ticks) return "player " + std::to_string(p) + " ran too few ticks";
        for (uint64_t tick = 0; tick < setup.ticks; ++tick)
            if (r.hashes[p][tick] != oracle[tick]) return "player " + std::to_string(p) + "'s world is not the oracle's at tick " + std::to_string(tick);
        if (r.reports[p].framesTotal > bounds.maxFrames) return "player " + std::to_string(p) + " stalled " + std::to_string(r.reports[p].framesTotal) + " frames, over " + std::to_string(bounds.maxFrames);
        if (r.reports[p].longestMicros > bounds.maxMicros) return "player " + std::to_string(p) + "'s longest stall was " + std::to_string(r.reports[p].longestMicros) + " us, over " + std::to_string(bounds.maxMicros);
    }
    return "";
}

void printProof(const char* what, const ProofSetup& setup, const ProofResult& r) {
    for (size_t p = 0; p < r.reports.size(); ++p) {
        const StallReport& s = r.reports[p];
        std::printf("[netlink] %-22s %-9s player %zu: ticks %zu delay %u, stalled frames %llu in %llu episodes (%llu us), longest %u frames %llu us, provider refused %llu frames, dropped %.3f s, up to %llu ticks a frame, ended %llu us, link dropped %llu duplicated %llu reordered %llu\n",
                    what, setup.preset.c_str(), p, r.hashes[p].size(), r.delays[p], static_cast<unsigned long long>(s.framesTotal), static_cast<unsigned long long>(s.episodes),
                    static_cast<unsigned long long>(s.microsTotal), s.longestFrames, static_cast<unsigned long long>(s.longestMicros), static_cast<unsigned long long>(r.refusedFrames[p]), r.dropped[p],
                    static_cast<unsigned long long>(r.maxTicksInFrame[p]), static_cast<unsigned long long>(r.endedAtMicros), static_cast<unsigned long long>(dropsOf(r.links[p])),
                    static_cast<unsigned long long>(r.links[p].duplicated), static_cast<unsigned long long>(r.links[p].reordered));
    }
}

// The bounds, per preset, on a run of 600 ticks (ten seconds of game) by two players: the frames the run was stalled for, in all, and the longest single stall. MEASURED (GCC 13.3 and Clang 18.1.3,
// Release, this seed) and stated with room (see the table below): a bound is a net for a REGRESSION OF HALF AGAIN, not a measurement, and a smaller one passes it.
struct PresetBound {
    const char* preset;
    StallBounds bounds;
};

// THE STATED BOUNDS, per player over a run of 600 ticks (10 s at 60 a second): stalled frames in all, and the longest single stall in microseconds. MEASURED on Linux x64 with GCC 13.3 (Release) and
// held equal by Clang 18.1.3: the run is integers and one float in the pacer, the same under both. The bound is the measured worst of the two players with room of about a half again and no more:
//   preset     measured frames  measured longest      bound
//   perfect         1                  17 ms          4 frames,   50 ms
//   lan             1                  17 ms          4 frames,   50 ms
//   broadband       1                  17 ms          8 frames,  100 ms
//   wifi          147                 234 ms        220 frames,  350 ms
//   mobile        158                 150 ms        240 frames,  230 ms
//   congested     193                 350 ms        290 frames,  525 ms
//   hostile       308                 900 ms        460 frames, 1350 ms
// The input delay of each is what SuggestInputDelay says of the preset's own round trip and jitter, so the bounds say what that suggestion buys: a stall of a third of a second on a wifi link and of
// most of a second on the hostile one. They are bounds on a REGRESSION, not a promise about a network: a session that stopped repeating itself breaks every one of them.
const PresetBound kPresetBounds[] = {
    {"perfect", {4, 50000}},
    {"lan", {4, 50000}},
    {"broadband", {8, 100000}},
    {"wifi", {220, 350000}},
    {"mobile", {240, 230000}},
    {"congested", {290, 525000}},
    {"hostile", {460, 1350000}},
};

static void testTheSimulationNeverAdvancesWithoutEveryPlayersInputOnEveryPreset() {
    for (const PresetBound& entry : kPresetBounds) {
        ProofSetup setup;
        setup.preset = entry.preset;
        const ProofResult r = runProof(setup);
        printProof("two players", setup, r);
        CHECK_TEXT(proofFault(setup, r, entry.bounds), "");
        if (std::string(entry.preset) == "wifi") {
            // The bounds can fail: one frame fewer than the run stalled for, and a longest stall of one tick, are each a fault (a bound nothing can break proves nothing).
            CHECK_MSG(!proofFault(setup, r, StallBounds{r.reports[0].framesTotal - 1, ~uint64_t(0)}).empty(), "a frame bound under the measured count fails");
            CHECK_MSG(!proofFault(setup, r, StallBounds{~uint64_t(0), 17000}).empty(), "a longest-stall bound of one tick fails");
        }
        CHECK_MSG(r.counters[0].ticksConflict == 0 && r.counters[1].ticksConflict == 0, std::string(entry.preset) + ": a duplicate from the link is never a conflict");
        CHECK_MSG(r.counters[0].refusedSource == 0 && r.counters[0].refusedMalformed == 0 && r.counters[1].refusedSource == 0 && r.counters[1].refusedMalformed == 0, std::string(entry.preset) + ": the link delivers what was sent");
        CHECK_MSG(r.counters[0].composed >= setup.ticks && r.counters[1].composed >= setup.ticks, std::string(entry.preset) + ": every tick the run ran was composed first");
        // The session never composes a tick the other player has not supplied, and a tick it composed it composed once: the counts are the run's own.
        for (size_t p = 0; p < 2; ++p) CHECK_MSG(r.counters[p].composed >= r.hashes[p].size(), "composed before it ran");
    }
}

static void testTheProofHoldsWhenTheMachinesRunAtOtherRatesAndTheirClocksDisagree() {
    // A machine at 30 frames a second (two ticks a frame), one at 100 (a tick every other frame), clocks that differ by a quarter of a day (six hours, which is past 2^32 microseconds, so a stamp that was
    // cut to 32 bits anywhere would show): the world is the same one.
    // Measured worst of the two players (frames, longest): wifi 50 and 460 ms, mobile 56 and 360 ms, hostile 407 and 667 ms (at 100 frames a second a stall costs more frames).
    struct Rates { const char* preset; StallBounds bounds; };
    for (const Rates& rates : {Rates{"wifi", {80, 700000}}, Rates{"mobile", {90, 550000}}, Rates{"hostile", {610, 1000000}}}) {
        const char* preset = rates.preset;
        ProofSetup setup;
        setup.preset = preset;
        setup.periods = {33333, 10000};
        setup.clockOffsets = {0, kQuarterOfADayMicros};
        setup.ticks = 400;
        const ProofResult r = runProof(setup);
        printProof("other rates and clocks", setup, r);
        CHECK_TEXT(proofFault(setup, r, rates.bounds), "");
        CHECK_MSG(r.maxTicksInFrame[0] >= 2, std::string(preset) + ": the 30 Hz machine really did run more than a tick in a frame");
        CHECK_MSG(r.maxTicksInFrame[0] <= uint64_t(TickPacer::kMaxTicksPerFrame), std::string(preset) + ": and never past the pacer's cap");
    }
}

static void testARunThatBeginsPastTheProvidersWindowCostsOneCountedStallFrame() {
    // A QueuedInputProvider takes a tick only below its floor plus 1,024, and its floor follows the run only when the run asks for a tick: so a session whose start tick is 1,024 or more is refused its
    // first tick until the driver has asked once (a refusal moves the floor to the tick asked for). MEASURED with a real pacer: one extra frame, counted as stalled, and nothing else changes.
    ProofSetup early;
    early.preset = "lan";
    early.ticks = 300;
    ProofSetup late = early;
    late.startTick = 5000;
    const ProofResult a = runProof(early);
    const ProofResult b = runProof(late);
    printProof("start at tick 0", early, a);
    printProof("start at tick 5000", late, b);
    CHECK_TEXT(proofFault(early, a, StallBounds{4, 50000}), "");
    CHECK_TEXT(proofFault(late, b, StallBounds{4, 50000}), "");
    for (size_t p = 0; p < 2; ++p) {
        CHECK_MSG(a.counters[p].composeRefused == 0, "starting at 0 the provider takes the first tick at once");
        CHECK_MSG(b.counters[p].composeRefused >= 1, "starting at 5000 the first tick is past the provider's window until the run has asked for it: the refusal is counted");
        CHECK_MSG(b.hashes[p].size() == a.hashes[p].size() && b.reports[p].episodes <= a.reports[p].episodes + 1 && b.reports[p].framesTotal <= a.reports[p].framesTotal + 1,
                  "and it costs at most one more stalled frame and one more episode than the same run from 0");
    }
}

static void testThreePlayersOnABadLinkAgreeOnEveryTick() {
    // Measured worst of the three players (frames, longest): broadband 1 and 17 ms, wifi 7 and 51 ms.
    struct Group { const char* preset; StallBounds bounds; };
    for (const Group& group : {Group{"broadband", {8, 100000}}, Group{"wifi", {40, 200000}}}) {
        const char* preset = group.preset;
        ProofSetup setup;
        setup.preset = preset;
        setup.players = 3;
        setup.ticks = 400;
        const ProofResult r = runProof(setup);
        printProof("three players", setup, r);
        CHECK_TEXT(proofFault(setup, r, group.bounds), "");
        for (size_t p = 0; p < 3; ++p) CHECK_MSG(r.counters[p].ticksConflict == 0, "no conflict");
    }
}

static void testTheProofHoldsWhenTheLinksArePumpedOnlyByTheTrafficThroughThem() {
    // The other cadence (LinkSimulator.hpp, "WHEN A DATAGRAM ARRIVES"): nothing pumps a link from outside, so a datagram is released at the first Receive or Send of its own link at or after its release time, and
    // every delay is rounded up to the gap between those calls (a frame). What a tick computes is the oracle's all the same; the stalls are longer, and the bounds are measured here, apart from the other
    // cadence's, with about half again of room over the worst of the two players, as the table above does (GCC 13.3 and Clang 18.1.3 equal):
    //   preset     measured frames  measured longest      bound
    //   lan              2                34 ms           4 frames,   60 ms
    //   wifi           148               167 ms         225 frames,  250 ms
    //   mobile         156               133 ms         235 frames,  200 ms
    //   congested      207               283 ms         310 frames,  425 ms
    //   hostile        368              1067 ms         550 frames, 1600 ms
    // (The first player's frames are the many short stalls of a link whose datagrams wait for its next frame; the second's the few long ones.)
    struct Row { const char* preset; StallBounds bounds; };
    for (const Row& row : {Row{"lan", {4, 60000}}, Row{"wifi", {225, 250000}}, Row{"mobile", {235, 200000}}, Row{"congested", {310, 425000}}, Row{"hostile", {550, 1600000}}}) {
        ProofSetup setup;
        setup.preset = row.preset;
        setup.pumpLinks = false;
        const ProofResult r = runProof(setup);
        printProof("pumped by traffic", setup, r);
        CHECK_TEXT(proofFault(setup, r, row.bounds), "");
        CHECK_MSG(r.counters[0].ticksConflict == 0 && r.counters[1].ticksConflict == 0, std::string(row.preset) + ": a duplicate is never a conflict at this cadence either");
        if (std::string(row.preset) == "wifi") {
            const uint64_t worst = std::max(r.reports[0].framesTotal, r.reports[1].framesTotal);
            CHECK_MSG(!proofFault(setup, r, StallBounds{worst - 1, ~uint64_t(0)}).empty(), "the bounds can fail: one frame under the worst count is a fault");
        }
    }
}

static void testLockstepRunsAtThePaceOfTheSlowestMachineSkippingNoTickAndWritingTimeOff() {
    ProofSetup setup;
    setup.preset = "lan";
    setup.periods = {kTickMicros, 100000};   // the second machine draws 10 frames a second: the pacer's cap of 5 ticks a frame is 50 ticks a second
    setup.delays = {2, 2};                   // and a frame can run at most dA + dB + 1 ticks (the other's inputs reach dB ticks past its run and it may be dA ahead of mine): 5, the cap
    setup.ticks = 300;
    const ProofResult r = runProof(setup);
    printProof("a slow machine", setup, r);
    // The fast machine waits a frame of the slow one's for nearly every tick: 300 stalled frames, none longer than 100 ms (6 frames of its own) is the pace, not a fault.
    CHECK_TEXT(proofFault(setup, r, StallBounds{400, 150000}), "");
    CHECK_MSG(r.maxTicksInFrame[1] == uint64_t(TickPacer::kMaxTicksPerFrame), "the slow machine runs the pacer's cap in the frames it can");
    CHECK_MSG(r.dropped[1] > 0.0, "and writes off what the cap cannot run: time, counted in the pacer");
    CHECK_MSG(r.endedAtMicros >= 5800000, "300 ticks at no more than 50 a second is not under six seconds: the pace is the slow machine's");
    CHECK_MSG(r.endedAtMicros < 8000000, "and the fast machine's waiting did not make it much slower than that");
    CHECK_MSG(r.refusedFrames[0] > 0, "the fast machine's frames were refused while it waited for the slow one's input");
}

static void testTheControlADamagedInputIsCaughtByTheOracleAndByTheOtherPlayer() {
    ProofSetup setup;
    setup.preset = "broadband";
    setup.tamperTick = 200;
    const ProofResult r = runProof(setup);
    printProof("control: damaged input", setup, r);
    CHECK_MSG(r.tampered > 0, "the damage was done");
    CHECK_MSG(r.mismatches[0] == 0, "player 0 was handed what player 1 sent");
    CHECK_MSG(r.mismatches[1] > 0 && r.firstMismatch[1] == 200, "player 1 ran tick 200 with another input than the true one, and the oracle's read of the tick says so at 200");
    CHECK_MSG(!proofFault(setup, r, StallBounds{~uint64_t(0), ~uint64_t(0)}).empty(), "the proof's own verdict is a failure");
    CHECK_MSG(r.hashes[0].size() > 200 && r.hashes[1].size() > 200 && r.hashes[0][199] == r.hashes[1][199] && r.hashes[0][200] != r.hashes[1][200], "and the two worlds were one up to tick 199 and are two from 200");
}

static void testTheControlASessionThatNeverRepeatsItselfStallsPastAnyBound() {
    ProofSetup setup;
    setup.preset = "wifi";
    setup.delays = {1, 1};   // one neutral tick: with R = 1 a delay of four leaves three ticks of the start to the once-a-minute gap window
    setup.redundancy = 1;
    setup.resendMicros = 60000000;
    setup.syncMicros = 60000000;
    setup.ticks = 300;
    const ProofResult r = runProof(setup);
    printProof("control: no repeats", setup, r);
    CHECK_MSG(!proofFault(setup, r, StallBounds{~uint64_t(0), 2000000}).empty(), "one copy of each input and no second try, over a link that loses and doubles some of what it carries: a stall past two seconds, or no end");
    CHECK_MSG(r.mismatches[0] == 0 && r.mismatches[1] == 0, "and what it did run was still right: lockstep waits, it does not guess");

    // The same run with the intervals as shipped: the repeats are what closes a hole (a frame that pushes two ticks sends one with R = 1, and a datagram the link drops is gone), so this one ends.
    ProofSetup repeating = setup;
    repeating.resendMicros = 50000;
    repeating.syncMicros = 100000;
    const ProofResult q = runProof(repeating);
    printProof("control: repeats", repeating, q);
    CHECK_MSG(q.finished && q.mismatches[0] == 0 && q.mismatches[1] == 0, "with the resend and sync intervals of a real session the same run ends, and right");
    CHECK_MSG(q.endedAtMicros < r.endedAtMicros, "and long before the one that does not repeat itself");
}

static void testWhileTheProviderRefusesThePacerOwesTimeAndACatchUpFrameRunsAtMostFiveTicks() {
    // MEASURED, not changed: the pacer is as round 1 left it. A refused tick leaves the time owed; the frame that gets the input runs what it can (the pacer's cap, 5) and writes the rest off, counted.
    QueuedInputProvider sink;
    entt::registry registry;
    TimeControl time;
    TickPacer pacer;
    uint64_t runTick = 0;
    const auto frame = [&](float delta) {
        pacer.BeginFrame(time, delta, kProofTick);
        uint64_t ran = 0;
        while (pacer.NextTick()) {
            if (!sink.BeginTick(registry, runTick)) break;
            pacer.BeginTick();
            Supersonic::Input::EndReplayedTick();
            pacer.EndTick();
            ++runTick;
            ++ran;
        }
        pacer.EndFrame();
        return ran;
    };
    for (int i = 0; i < 10; ++i) {
        CHECK_MSG(frame(kProofTick) == 0 && pacer.Dropped() == 0.0, "a refused frame runs nothing and writes nothing off");
    }
    CHECK_MSG(runTick == 0 && sink.Missed() == 10, "ten refusals, no tick");
    CHECK_MSG(std::fabs(pacer.Accumulator() - 10.0f * kProofTick) < 1e-4f, "ten ticks' time is owed");
    for (uint64_t tick = 0; tick < 40; ++tick) CHECK(sink.Push(tick, Supersonic::Input::TickInput{}));
    CHECK_EQ(frame(kProofTick), uint64_t{5});
    CHECK_MSG(runTick == 5 && std::fabs(pacer.Dropped() - 6.0 / 60.0) < 1e-3, "the frame with the input runs five of the eleven it owed and writes six off");
    CHECK_EQ(frame(kProofTick), uint64_t{1});
    CHECK_MSG(pacer.Dropped() == 0.0, "and the next frame is steady: one tick, nothing owed");
    // A stall of three frames is caught up whole.
    TickPacer shorter;
    TimeControl time2;
    QueuedInputProvider sink2;
    uint64_t run2 = 0;
    const auto frame2 = [&](float delta) {
        shorter.BeginFrame(time2, delta, kProofTick);
        uint64_t ran = 0;
        while (shorter.NextTick()) {
            if (!sink2.BeginTick(registry, run2)) break;
            shorter.BeginTick();
            Supersonic::Input::EndReplayedTick();
            shorter.EndTick();
            ++run2;
            ++ran;
        }
        shorter.EndFrame();
        return ran;
    };
    for (int i = 0; i < 3; ++i) CHECK_EQ(frame2(kProofTick), uint64_t{0});
    for (uint64_t tick = 0; tick < 10; ++tick) CHECK(sink2.Push(tick, Supersonic::Input::TickInput{}));
    CHECK_EQ(frame2(kProofTick), uint64_t{4});
    CHECK_MSG(shorter.Dropped() == 0.0, "four ticks owed, four run, nothing dropped");
}

void runTests() {
    testTheGeneratorIsSplitMix64();
    testBelowAndChanceAreIntegerArithmetic();

    testADefaultProfileIsAPerfectLinkAndTheCountersSayWhatHappened();
    testLatencyIsExactAndJitterStaysInItsBand();
    testUniformLossIsTheRateAndNothingElse();
    testBurstLossComesInRunsAndUniformLossDoesNot();
    testDuplicatesAreCopiesWithTheirOwnJitter();
    testAnInboxIsHandedTheBytesOfTheOriginalForACopy();
    testReorderingDelaysTheChosenAndLetsTheRestOvertake();
    testASendPumpsOnlyForADatagramItHoldsAndNotForOneItDrops();
    testTheBandwidthCapSpacesDatagramsAndDropsATail();
    testTheMtuDropsWhatIsTooBigAndSendStillSaysTrue();
    testWhatCannotBeSentIsRefusedAndTakesNothingFromTheGenerator();

    testEveryDatagramTakesSevenDrawsWhateverItsFate();
    testEveryDatagramIsAccountedForOnEveryPreset();
    testASeedIsAStreamAndAnotherSeedIsAnother();

    testPresetsAreNamedAndPerfectIsTheDefault();
    testEachPresetsDeliveredStreamIsPinned();
    testTheLossyPresetsReallyLoseAndThePerfectOnesDoNot();

    testASetProfileIsForTheNextDatagramAndTheOnesHeldKeepTheirTime();
    testTheReceivePathIsTheInnerTransportsAndTheNoRouteCountIsToo();
    testTheSimulatorsLatencyAddsToTheNetworksOwn();

    // Step 4: the wire, network time, the input exchange, and the proof.
    testASyncPacketIsTheseBytes();
    testASyncPacketCannotBeMadeOfWhatItCannotSay();
    testASyncBodyIsDecodedOrRefusedOnItsOwn();
    testASyncPacketHasOneEncodingAndEveryDamageIsRefused();
    testTheTwoKindsAreToldApartBySealedBytes();

    testAFourTimeSampleGivesTheRoundTripAndTheOffset();
    testSamplesThatCannotBeTrueAreRefusedAndKeepNothing();
    testTheEstimateIsTheSampleWithTheLeastRoundTrip();
    testLocalAndRemoteTimeAreInverseAndClamped();
    testSuggestedInputDelayAndPlannedStart();

    testASessionWithAnImpossibleConfigurationIsInertAndSaysWhy();
    testTheStartIsNeutralTicksForTheDelayAndTheFirstPumpSaysSo();
    testATickIsComposedOnlyWhenEveryPlayerHasItAndWithTheirOwnBytes();
    testTicksAreComposedInOrderWhateverOrderTheyArriveIn();
    testTheFirstCopyOfATickWinsAndADifferingRepeatIsCountedNotApplied();
    testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick();
    testTicksBeforeTheStartBehindTheRunAndPastTheWindowAreIgnoredAndCounted();
    testAnAckIsTheFirstTickNotHeldAndOnlyEverMovesForward();
    testRedundancyRepeatsTheNewestTheOldestGapAndStopsWhenAcked();
    testAWindowTooBigForADatagramIsCutAndTheRestStillGoesOut();
    testTheOldestGapIsCutFromItsNewEndToFitAndTheSendsAreCounted();
    testAWindowOverThePathsMtuIsLostWholeAndTheSessionCutsOnlyToTheDatagramLimit();
    testTheStreamIsTrimmedWhenTheRunCatchesUpToAnAckAlreadyHeld();
    testLocalInputIsHeldUntilEveryoneHasItAndAFullStreamIsRefused();
    testAStallIsReportedWithWhoIsMissingAndForHowLong();
    testASilentPeerIsReportedAndNeverReplacedByAnInput();
    testASessionThatStartsLateAsksForNoAckBeforeSomethingAdvances();
    testAnAckThatDidNotArriveIsAskedForAgainWhenTheSenderRepeatsItself();
    testATickTheSinkRefusesHoldsTheSessionAtThatTickAndIsCountedEveryTime();
    testTheEchoIsTheNewestSyncAnOlderOneArrivingLaterChangesNothing();
    testADoubledSyncKeepsTheReceiveTimeOfItsFirstArrival();
    testASyncComesAtLeastEverySyncInterval();
    testAStampThatIsNotATimeCannotPinTheEcho();
    testAPeerClockSetBackInRangeHoldsTheEchoUntilItPassesTheOldStamp();
    testOneEchoIsOneSampleHoweverOftenItIsRepeated();
    testAPumpTakesAtMostFiveHundredAndTwelveDatagramsWhateverIsWaiting();

    testClocksAreEstimatedOverALinkWhoseOffsetIsKnown();
    testThePeersBeginTheAgreedStartWithinTheClockEstimatesError();

    testTheSimulationNeverAdvancesWithoutEveryPlayersInputOnEveryPreset();
    testTheProofHoldsWhenTheMachinesRunAtOtherRatesAndTheirClocksDisagree();
    testARunThatBeginsPastTheProvidersWindowCostsOneCountedStallFrame();
    testTheProofHoldsWhenTheLinksArePumpedOnlyByTheTrafficThroughThem();
    testThreePlayersOnABadLinkAgreeOnEveryTick();
    testLockstepRunsAtThePaceOfTheSlowestMachineSkippingNoTickAndWritingTimeOff();
    testTheControlADamagedInputIsCaughtByTheOracleAndByTheOtherPlayer();
    testTheControlASessionThatNeverRepeatsItselfStallsPastAnyBound();
    testWhileTheProviderRefusesThePacerOwesTimeAndACatchUpFrameRunsAtMostFiveTicks();
}

} // namespace

// S26, round 2, steps 3 and 4: 4,913 checks (GCC 13.3 and Clang 18.1.3, Release; step 3 alone was 273, 3,785 after step 4, 4,818 after the mutation pass and 4,913 after the review pass, which added 95: the proof's other cadence and its start
// past the provider's window, the echo's stamp bound, the doubled sync, the sync interval's edge, the MTU, the reorder counter and the Send that drops). Nothing in the suite depends on the machine or the
// configuration (no device, plugin, locale, display or layers: it is the same count in every one): every case runs on a VirtualTime and the suite's own generator, and the proof runs are integers and the
// pacer's one float, which the two compilers agree on (the `[netlink]` lines of the two are byte for byte equal).
TEST_MAIN("test_netlink", 4913)
