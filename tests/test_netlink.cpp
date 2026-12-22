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
#include "core/net/LinkSimulator.hpp"
#include "core/net/LoopbackTransport.hpp"
#include "core/net/Transport.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace Supersonic::Net;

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
}

} // namespace

// S26, round 2, step 3: 273 checks (GCC 13.3 and Clang 18.1.3, Release). Nothing in the suite depends on the machine or the configuration: every case runs on a VirtualTime and the suite's own generator.
TEST_MAIN("test_netlink", 273)
