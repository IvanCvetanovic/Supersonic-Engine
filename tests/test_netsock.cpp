// Tests for the network's real edges (S26, round 3, step 5): the wall clock, the UDP socket on 127.0.0.1, the demultiplexer that shares one socket between the input exchange and the control
// channel, the reliable ordered channel, and the handshake that delivers the agreed start.
//
// WHAT A TEST OF A SOCKET MAY AND MAY NOT BE.
//  - It binds 127.0.0.1 and port 0 (the system's choice) and nothing else, ever: no case of this suite makes a socket another machine can reach, so none can raise a firewall's prompt.
//  - EVERY WAIT HAS A BOUND, and a failure names the bound and what was waited for. No assertion is about how long something took (a shared box is slow for reasons that are not the code's);
//    a lower bound on a sleep is the one duration that is held, because a sleep that returns early is a defect, and an upper bound never is.
//  - A case that cannot get a socket (no network namespace, no permission) ends Skipped by its own `NOT CHECKED` line and the suite exits 77: a socket that was never opened is not a pass.
//    SUPERSONIC_NETSOCK_SKIP_SOCKETS=1 makes every socket case say that, so the skip path and the smaller check count (the suite's floor is measured in both) are themselves tested.
//  - The pure cases (the codecs, the channel and the handshake on a virtual clock) need no socket and run everywhere; they are the ones that can fail for a reason in the code.

#include "TestHarness.hpp"
#include "core/net/LinkSimulator.hpp"
#include "core/net/LoopbackTransport.hpp"
#include "core/net/ReliableChannel.hpp"
#include "core/net/ReliablePacket.hpp"
#include "core/net/SyncPacket.hpp"
#include "core/net/TickCommand.hpp"
#include "core/net/Transport.hpp"
#include "core/net/TransportDemux.hpp"
#include "core/net/UdpTransport.hpp"
#include "core/net/WallTime.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace Supersonic::Net;

namespace {

using Bytes = std::vector<uint8_t>;

#define CHECK_TEXT(got, want) \
    do { \
        const std::string _textGot = (got); \
        const std::string _textWant = (want); \
        ::test::report(_textGot == _textWant, #got " == " #want, __FILE__, __LINE__, "got '" + _textGot + "', expected '" + _textWant + "'"); \
    } while (false)

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The tools of the socket cases
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A blocking receive would hold the suite until ctest's 300 seconds: the alarm turns that into a failure after 60 (SIGALRM's default action ends the process, which ctest reports). Windows has no
// alarm, and there ctest's own limit is the guard.
struct WatchDog {
    explicit WatchDog(unsigned seconds) {
#if !defined(_WIN32)
        alarm(seconds);
#else
        (void)seconds;
#endif
    }
    ~WatchDog() {
#if !defined(_WIN32)
        alarm(0);
#endif
    }
};

// A socket on 127.0.0.1 and a port of the system's choosing, or the case's own NOT CHECKED line and a null.
std::unique_ptr<UdpTransport> openOrSkip(const char* what) {
    if (const char* skip = std::getenv("SUPERSONIC_NETSOCK_SKIP_SOCKETS"); skip != nullptr && skip[0] == '1') {
        ::test::notChecked(std::string(what) + ": SUPERSONIC_NETSOCK_SKIP_SOCKETS=1");
        return nullptr;
    }
    std::string error;
    std::unique_ptr<UdpTransport> t = UdpTransport::Open(kLoopbackHost, 0, &error);
    if (!t) ::test::notChecked(std::string(what) + ": no UDP socket on 127.0.0.1 here (" + error + ")");
    return t;
}

// Polls `transport` until a datagram comes or `limitMicros` of the WALL clock have passed: a bounded wait, with its bound named by the caller's failure message.
bool receiveWithin(Transport& transport, Datagram& out, uint64_t limitMicros = 3000000) {
    WallClockTime clock;
    const uint64_t start = clock.NowMicros();
    // The clock bounds the wait; a count of polls bounds it too, so a clock that did not advance could not hold the suite.
    for (uint64_t polls = 0; polls < limitMicros / 100 && clock.NowMicros() - start < limitMicros; ++polls) {
        if (transport.Receive(out)) return true;
        SleepMicros(300);
    }
    return false;
}

// A datagram of any size, from a raw socket of the test's own, because UdpTransport will not send an empty one or one over the limit and the receive side is held against both.
bool rawSend(const Address& to, const uint8_t* data, size_t size) {
    SocketRuntime runtime;
    if (!runtime.Ok()) return false;
#if defined(_WIN32)
    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return false;
#else
    const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(to.host);
    addr.sin_port = htons(to.port);
    const int sent = static_cast<int>(::sendto(s, reinterpret_cast<const char*>(data), static_cast<int>(size), 0, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)));
#if defined(_WIN32)
    ::closesocket(s);
#else
    ::close(s);
#endif
    return sent == static_cast<int>(size);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Addresses as text
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testAnAddressIsTextAndBackAndOnlyTheOneForm() {
    CHECK_TEXT(FormatAddress(Address{kLoopbackHost, 4242}), "127.0.0.1:4242");
    CHECK_TEXT(FormatAddress(Address{0, 0}), "0.0.0.0:0");
    CHECK_TEXT(FormatAddress(Address{0xFFFFFFFFu, 65535}), "255.255.255.255:65535");
    CHECK_TEXT(FormatAddress(Address{0x01020304u, 5}), "1.2.3.4:5");

    Address a;
    CHECK(ParseAddress("127.0.0.1:4242", a));
    CHECK(a == (Address{kLoopbackHost, 4242}));
    CHECK(ParseAddress("0.0.0.0:0", a));
    CHECK(a == (Address{0, 0}));
    CHECK(ParseAddress("255.255.255.255:65535", a));
    CHECK(a == (Address{0xFFFFFFFFu, 65535}));
    CHECK(ParseAddress("1.2.3.4:5", a));
    CHECK(a == (Address{0x01020304u, 5}));

    // Every value round trips through its text.
    for (uint32_t host : {0u, 1u, 0x7F000001u, 0x0A000001u, 0xC0A80101u, 0xFFFFFFFFu, 0x01000000u, 0x00010000u, 0x00000100u}) {
        for (uint16_t port : {uint16_t(0), uint16_t(1), uint16_t(1024), uint16_t(40000), uint16_t(65535)}) {
            Address back{99, 99};
            CHECK(ParseAddress(FormatAddress(Address{host, port}), back));
            CHECK(back == (Address{host, port}));
        }
    }

    // What is not that form is refused and leaves the answer alone.
    const char* bad[] = {"", "127.0.0.1", "127.0.0.1:", ":4242", "127.0.0.1:65536", "127.0.0.1:123456", "256.0.0.1:1", "1.2.3:4", "1.2.3.4.5:6", " 1.2.3.4:5", "1.2.3.4:5 ", "1.2.3.4 :5",
                         "1.2.3.4:-5", "a.b.c.d:1", "1.2.3.4:x", "1.2.3.4::5", "1..3.4:5", ".1.2.3:4", "1.2.3.4.:5", "1.2.3.4:5:6", "1234.2.3.4:5", "1.2.3.4:5\n", "localhost:80"};
    for (const char* text : bad) {
        Address untouched{7, 8};
        CHECK_MSG(!ParseAddress(text, untouched), std::string("refused: '") + text + "'");
        CHECK_MSG(untouched == (Address{7, 8}), std::string("left alone by: '") + text + "'");
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The wall clock
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testTheWallClockIsMonotonicStartsAboveZeroAndSleepsAtLeastWhatItWasAsked() {
    WallClockTime clock;
    const uint64_t first = clock.NowMicros();
    CHECK_MSG(first >= 1, "a stamp is never 0");
    uint64_t previous = first;
    for (int i = 0; i < 1000; ++i) {
        const uint64_t now = clock.NowMicros();
        CHECK(now >= previous);
        previous = now;
    }
    const uint64_t before = clock.NowMicros();
    SleepMicros(3000);
    const uint64_t after = clock.NowMicros();
    CHECK_MSG(after >= before + 3000, "a sleep of 3000 microseconds returns no earlier than that (a late return is the system's, and is not asserted)");
    SleepMicros(0);   // a sleep of nothing is allowed and returns

    // Each clock has its own origin: two made apart disagree by about the gap, which is what a NetClock is for. `later` is read first, so the gap read can only grow.
    WallClockTime earlier;
    SleepMicros(4000);
    WallClockTime later;
    const uint64_t laterNow = later.NowMicros();
    const uint64_t earlierNow = earlier.NowMicros();
    CHECK_MSG(earlierNow >= laterNow + 4000, "a clock made 4 ms earlier reads at least 4 ms more at any later instant");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The UDP socket
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testASocketOnPortZeroSaysWhichPortItGotAndIsLoopback() {
    WatchDog guard(60);
    auto a = openOrSkip("a socket on port 0");
    if (!a) return;
    auto b = openOrSkip("a second socket on port 0");
    if (!b) return;
    CHECK(a->LocalAddress().host == kLoopbackHost);
    CHECK(b->LocalAddress().host == kLoopbackHost);
    CHECK_MSG(a->LocalAddress().port != 0 && b->LocalAddress().port != 0, "the system's choice is a real port");
    CHECK_MSG(a->LocalAddress().port != b->LocalAddress().port, "two sockets made together have two ports");
    const TransportCounters& c = a->Counters();
    CHECK(c.sent == 0 && c.received == 0 && c.bytesSent == 0 && c.bytesReceived == 0 && c.refused == 0 && c.droppedInvalid == 0 && c.errors == 0);
    CHECK(a->LastError().empty());
}

void testADatagramCrossesTheSocketAsItLeftAndTheReceiverKnowsWhoSentIt() {
    WatchDog guard(60);
    auto a = openOrSkip("a datagram across the socket");
    if (!a) return;
    auto b = openOrSkip("its peer");
    if (!b) return;

    // Every byte value, so nothing is text, then the largest datagram the engine sends.
    Bytes all(256);
    for (size_t i = 0; i < all.size(); ++i) all[i] = uint8_t(i);
    CHECK(a->Send(b->LocalAddress(), all.data(), all.size()));
    Datagram got;
    CHECK_MSG(receiveWithin(*b, got), "a datagram sent to a socket on this machine arrives within 3 s of polling");
    CHECK(got.bytes == all);
    CHECK_MSG(got.from == a->LocalAddress(), "the datagram says it is from the sender's own address and port");

    Bytes big(Transport::kMaxDatagramBytes);
    for (size_t i = 0; i < big.size(); ++i) big[i] = uint8_t(i * 31 + 7);
    CHECK(b->Send(a->LocalAddress(), big.data(), big.size()));
    CHECK_MSG(receiveWithin(*a, got), "a 1200-byte datagram arrives whole");
    CHECK(got.bytes == big && got.from == b->LocalAddress());

    const uint64_t bytes = all.size() + big.size();
    CHECK(a->Counters().sent == 1 && b->Counters().sent == 1);
    CHECK(a->Counters().received == 1 && b->Counters().received == 1);
    CHECK_EQ(a->Counters().bytesSent + b->Counters().bytesSent, bytes);
    CHECK_EQ(a->Counters().bytesReceived + b->Counters().bytesReceived, bytes);
    CHECK(a->Counters().errors == 0 && b->Counters().errors == 0 && a->Counters().refused == 0);
}

void testAReceiveWithNothingWaitingReturnsFalseAtOnceAndLeavesTheOutputEmpty() {
    WatchDog guard(60);
    auto a = openOrSkip("a receive with nothing waiting");
    if (!a) return;
    Datagram out;
    out.bytes = {1, 2, 3};
    out.from = Address{9, 9};
    for (int i = 0; i < 50; ++i) CHECK_MSG(!a->Receive(out), "no datagram is no datagram (a blocking socket would hold this suite here until the alarm)");
    CHECK_MSG(out.bytes.empty() && out.from == Address{}, "a Receive that finds nothing leaves the output empty, not what it held");
    CHECK(a->Counters().received == 0 && a->Counters().errors == 0);
}

void testWhatCannotBeSentIsRefusedAndWhatIsSentIsCounted() {
    WatchDog guard(60);
    auto a = openOrSkip("sends that are refused");
    if (!a) return;
    auto b = openOrSkip("their destination");
    if (!b) return;
    const Bytes max(Transport::kMaxDatagramBytes, 0x5A);
    const Bytes over(Transport::kMaxDatagramBytes + 1, 0x5A);
    CHECK_MSG(!a->Send(b->LocalAddress(), nullptr, 0), "an empty datagram is refused");
    CHECK_MSG(!a->Send(b->LocalAddress(), max.data(), 0), "a size of 0 is refused whatever the pointer");
    CHECK_MSG(!a->Send(b->LocalAddress(), over.data(), over.size()), "one byte over the limit is refused");
    CHECK_MSG(!a->Send(b->LocalAddress(), max.data(), 100000), "a huge size is refused");
    CHECK(a->Counters().refused == 4 && a->Counters().sent == 0 && a->Counters().bytesSent == 0);
    CHECK_MSG(a->Send(b->LocalAddress(), max.data(), max.size()), "exactly the limit is sent");
    CHECK(a->Counters().sent == 1 && a->Counters().bytesSent == max.size() && a->Counters().refused == 4);
    Datagram got;
    CHECK(receiveWithin(*b, got));
    CHECK(got.bytes == max);
    Datagram none;
    CHECK_MSG(!b->Receive(none), "the refused ones went nowhere");
}

void testAnEmptyOrOversizeDatagramThatArrivesIsDroppedAndCountedAndTheNextIsStillRead() {
    WatchDog guard(60);
    auto b = openOrSkip("invalid datagrams that arrive");
    if (!b) return;
    const Bytes over(Transport::kMaxDatagramBytes + 1, 0x11);
    const Bytes huge(5000, 0x22);
    const Bytes ok{9, 8, 7};
    if (!rawSend(b->LocalAddress(), over.data(), over.size()) || !rawSend(b->LocalAddress(), huge.data(), huge.size()) || !rawSend(b->LocalAddress(), nullptr, 0) ||
        !rawSend(b->LocalAddress(), ok.data(), ok.size())) {
        ::test::notChecked("invalid datagrams that arrive: the test's own raw socket could not send");
        return;
    }
    Datagram got;
    CHECK_MSG(receiveWithin(*b, got), "the valid datagram behind the invalid ones is returned by ONE Receive (the three before it are dropped inside the call)");
    CHECK(got.bytes == ok);
    CHECK_MSG(b->Counters().droppedInvalid == 3, "the 1201-byte, the 5000-byte and the empty datagram are each counted once: " + std::to_string(b->Counters().droppedInvalid));
    CHECK(b->Counters().received == 1 && b->Counters().bytesReceived == ok.size() && b->Counters().errors == 0);
}

void testASendToAPortNobodyHoldsIsNotAnErrorOfTheTransport() {
    WatchDog guard(60);
    auto a = openOrSkip("a send to a closed port");
    if (!a) return;
    Address gone;
    {
        auto b = openOrSkip("the port that closes");
        if (!b) return;
        gone = b->LocalAddress();
    }
    const Bytes data{1, 2, 3, 4};
    for (int i = 0; i < 5; ++i) CHECK_MSG(a->Send(gone, data.data(), data.size()), "UDP says it was sent, and so does Send");
    // The ICMP answer (a reset on Windows, a refusal elsewhere) may come back; it is not a datagram and not an error of the transport.
    Datagram out;
    for (int i = 0; i < 20; ++i) {
        CHECK(!a->Receive(out));
        SleepMicros(500);
    }
    CHECK_MSG(a->Counters().errors == 0 && a->Counters().received == 0, "no error counted and nothing received: errors=" + std::to_string(a->Counters().errors));
    // And the socket still works afterwards.
    auto c = openOrSkip("a peer after the closed port");
    if (!c) return;
    CHECK(a->Send(c->LocalAddress(), data.data(), data.size()));
    CHECK(receiveWithin(*c, out) && out.bytes == data);
}

void testAPortInUseAndAnAddressThatIsNotThisMachinesAreRefusedWithASentence() {
    WatchDog guard(60);
    auto a = openOrSkip("a port in use");
    if (!a) return;
    std::string error;
    auto clash = UdpTransport::Open(kLoopbackHost, a->LocalAddress().port, &error);
    CHECK_MSG(clash == nullptr, "a second socket on the same address and port is refused");
    CHECK_MSG(!error.empty(), "and says why in a sentence");
    // 192.0.2.1 is TEST-NET-1 (RFC 5737): never assigned to a machine, so no socket can bind it.
    error.clear();
    auto foreign = UdpTransport::Open(0xC0000201u, 0, &error);
    CHECK_MSG(foreign == nullptr, "an address that is not this machine's is refused");
    CHECK_MSG(!error.empty(), "with a sentence");
    // A null error pointer is allowed.
    CHECK(UdpTransport::Open(0xC0000201u, 0, nullptr) == nullptr);
    // And the first socket is unharmed.
    auto b = openOrSkip("its neighbour");
    if (!b) return;
    const Bytes data{5};
    CHECK(b->Send(a->LocalAddress(), data.data(), data.size()));
    Datagram out;
    CHECK(receiveWithin(*a, out) && out.bytes == data);
}

void testAPortIsFreeAgainWhenItsSocketIsGone() {
    WatchDog guard(60);
    Address address;
    {
        auto a = openOrSkip("a port that is released");
        if (!a) return;
        address = a->LocalAddress();
    }
    std::string error;
    auto again = UdpTransport::Open(kLoopbackHost, address.port, &error);
    CHECK_MSG(again != nullptr, "the port a closed socket held can be bound again: " + error);
    if (again) CHECK(again->LocalAddress() == address);
}

void testAHundredDatagramsAllArriveOnceAndNothingIsInvented() {
    WatchDog guard(60);
    auto a = openOrSkip("a burst of datagrams");
    if (!a) return;
    auto b = openOrSkip("its receiver");
    if (!b) return;
    for (uint8_t i = 0; i < 100; ++i) {
        const Bytes data{i, uint8_t(i ^ 0xFF), 0x42};
        CHECK(a->Send(b->LocalAddress(), data.data(), data.size()));
    }
    std::set<uint8_t> seen;
    Datagram got;
    for (int i = 0; i < 100; ++i) {
        const bool arrived = receiveWithin(*b, got);
        CHECK_MSG(arrived, "datagram " + std::to_string(i) + " of 100 arrives within 3 s of polling");
        if (!arrived) break;
        if (got.bytes.size() == 3) {
            CHECK(got.bytes[1] == uint8_t(got.bytes[0] ^ 0xFF) && got.bytes[2] == 0x42);
            CHECK_MSG(seen.insert(got.bytes[0]).second, "no datagram arrives twice");
        } else {
            CHECK_MSG(false, "a datagram of a size nobody sent");
        }
    }
    CHECK_EQ(seen.size(), size_t(100));
    CHECK(b->Counters().received == 100 && b->Counters().bytesReceived == 300 && a->Counters().sent == 100);
    CHECK(!b->Receive(got));
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The reliable packet on the wire
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A generator of the test's own (xorshift64*), so that no case depends on a library's.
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

std::string hex(const Bytes& bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (uint8_t b : bytes) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

Bytes unhex(const std::string& text) {
    Bytes out;
    for (size_t i = 0; i + 1 < text.size(); i += 2) {
        auto nibble = [](char c) -> unsigned { return c >= 'a' ? unsigned(c - 'a' + 10) : unsigned(c - '0'); };
        out.push_back(uint8_t(nibble(text[i]) * 16 + nibble(text[i + 1])));
    }
    return out;
}

ReliablePacket makePacket(uint64_t ack, uint64_t first, std::vector<Bytes> messages) {
    ReliablePacket p;
    p.ack = ack;
    p.firstSeq = messages.empty() ? 0 : first;
    p.messages = std::move(messages);
    return p;
}

void testAReliablePacketIsTheseBytes() {
    // Written by hand from the layout (header byte 0x31, ack, count, first number, then each message's length and bytes) and sealed by a second implementation of the CRC (Python's zlib.crc32
    // with the protocol id as its start value), so a layout that the encoder and the decoder agree on and the wire does not would still fail.
    Bytes out;
    CHECK(EncodeReliableBody(makePacket(0, 0, {}), out));
    CHECK_TEXT(hex(out), "310000");
    CHECK(EncodeReliablePacket(makePacket(0, 0, {}), kDefaultProtocolId, out));
    CHECK_TEXT(hex(out), "310000b4c8e6d7");

    const ReliablePacket three = makePacket(5, 3, {{0xAA, 0xBB}, {}, {0x01}});
    CHECK(EncodeReliableBody(three, out));
    CHECK_TEXT(hex(out), "3105030302aabb000101");
    CHECK(EncodeReliablePacket(three, kDefaultProtocolId, out));
    CHECK_TEXT(hex(out), "3105030302aabb0001010a2d3a8e");

    // Numbers past 127 are two bytes of 7 bits, the low group first and a continuation bit on it.
    const ReliablePacket big = makePacket(300, 128, {{0x07}});
    CHECK(EncodeReliablePacket(big, kDefaultProtocolId, out));
    CHECK_TEXT(hex(out), "31ac020180010107a529cd68");

    ReliablePacket back;
    CHECK(DecodeReliablePacket(unhex("3105030302aabb0001010a2d3a8e").data(), 14, kDefaultProtocolId, back) == DecodeStatus::Ok);
    CHECK(back == three);
    CHECK(DecodeReliablePacket(unhex("31ac020180010107a529cd68").data(), 12, kDefaultProtocolId, back) == DecodeStatus::Ok);
    CHECK(back == big);
    // Another game's id reads the same bytes as a bad seal.
    CHECK(DecodeReliablePacket(unhex("310000b4c8e6d7").data(), 7, kDefaultProtocolId + 1, back) == DecodeStatus::BadChecksum);
    CHECK_MSG(back == ReliablePacket{}, "a refused decode leaves nothing behind");
    CHECK_EQ(VarUintBytes(0), size_t(1));
    CHECK_EQ(VarUintBytes(127), size_t(1));
    CHECK_EQ(VarUintBytes(128), size_t(2));
    CHECK_EQ(VarUintBytes(16383), size_t(2));
    CHECK_EQ(VarUintBytes(16384), size_t(3));
    CHECK_EQ(VarUintBytes(UINT64_MAX), size_t(10));
}

ReliablePacket randomPacket(Rng& rng) {
    ReliablePacket p;
    p.ack = rng.below(4) == 0 ? rng.next() % kMaxReliableNumber : rng.below(300);
    const size_t count = static_cast<size_t>(rng.below(kMaxReliableMessages + 1));
    if (count > 0) p.firstSeq = rng.below(2) == 0 ? rng.below(1000) : rng.next() % (kMaxReliableNumber - count);
    size_t budget = 1100;
    for (size_t i = 0; i < count; ++i) {
        size_t len = static_cast<size_t>(rng.below(4) == 0 ? rng.below(kMaxReliableMessageBytes + 1) : rng.below(40));
        if (len + 3 > budget) len = budget > 3 ? budget - 3 : 0;
        budget -= std::min(budget, len + 3);
        Bytes m(len);
        for (uint8_t& b : m) b = uint8_t(rng.next());
        p.messages.push_back(std::move(m));
    }
    return p;
}

void testEveryPacketThatCanBeSaidRoundTripsAndHasOneEncoding() {
    Rng rng(0xBEEF0003);
    size_t sealedChecked = 0;
    for (int i = 0; i < 2000; ++i) {
        const ReliablePacket p = randomPacket(rng);
        Bytes sealed;
        if (!EncodeReliablePacket(p, kDefaultProtocolId, sealed)) continue;   // a random packet may not fit a datagram: refused, and the next case holds that
        ++sealedChecked;
        CHECK(sealed.size() <= Transport::kMaxDatagramBytes);
        ReliablePacket q;
        CHECK(DecodeReliablePacket(sealed.data(), sealed.size(), kDefaultProtocolId, q) == DecodeStatus::Ok);
        CHECK(q == p);
        Bytes again;
        CHECK(EncodeReliablePacket(q, kDefaultProtocolId, again));
        CHECK_MSG(again == sealed, "a decode re-encodes to the bytes it came from");
    }
    CHECK_MSG(sealedChecked > 1500, "most random packets fit a datagram, so the loop did say something: " + std::to_string(sealedChecked));
}

void testWhatCannotBeSaidIsRefusedAndLeavesNothing() {
    Bytes out{1, 2, 3};
    ReliablePacket p = makePacket(0, 0, {});
    p.messages.assign(kMaxReliableMessages + 1, Bytes{1});
    p.firstSeq = 0;
    CHECK_MSG(!EncodeReliableBody(p, out) && out.empty(), "33 messages are too many");
    p.messages.assign(kMaxReliableMessages, Bytes{1});
    CHECK_MSG(EncodeReliableBody(p, out), "32 are the most");
    p = makePacket(0, 0, {Bytes(kMaxReliableMessageBytes + 1, 0)});
    out = {1};
    CHECK_MSG(!EncodeReliableBody(p, out) && out.empty(), "a message of 1025 bytes is refused");
    p = makePacket(0, 0, {Bytes(kMaxReliableMessageBytes, 0)});
    CHECK_MSG(EncodeReliablePacket(p, kDefaultProtocolId, out), "one of 1024 is the most");
    p = makePacket(kMaxReliableNumber, 0, {});
    CHECK_MSG(!EncodeReliableBody(p, out), "an ack of 2^62 is not a message number");
    p = makePacket(kMaxReliableNumber - 1, 0, {});
    CHECK_MSG(EncodeReliableBody(p, out), "one below it is");
    p = makePacket(0, kMaxReliableNumber, {Bytes{1}});
    CHECK_MSG(!EncodeReliableBody(p, out), "a first number of 2^62 is refused");
    p = makePacket(0, kMaxReliableNumber - 2, {Bytes{1}, Bytes{2}, Bytes{3}});
    CHECK_MSG(!EncodeReliableBody(p, out), "a count that carries the numbers past 2^62 is refused");
    p = makePacket(0, kMaxReliableNumber - 3, {Bytes{1}, Bytes{2}, Bytes{3}});
    CHECK_MSG(EncodeReliableBody(p, out), "and one that ends exactly on it is not (numbers up to 2^62 - 1 are held)");
    p.messages.clear();
    p.firstSeq = 7;
    CHECK_MSG(!EncodeReliableBody(p, out) && out.empty(), "a first number with no messages cannot be said");
    p = makePacket(0, 0, std::vector<Bytes>(10, Bytes(200, 7)));
    CHECK_MSG(!EncodeReliablePacket(p, kDefaultProtocolId, out) && out.empty(), "ten messages of 200 bytes do not fit a datagram");
}

void testEveryStrictPrefixAndEveryFlippedBitOfASealedPacketIsRefused() {
    Rng rng(0xBEEF0004);
    for (int i = 0; i < 40; ++i) {
        ReliablePacket p = randomPacket(rng);
        if (p.messages.size() > 6) p.messages.resize(6);
        Bytes sealed;
        if (!EncodeReliablePacket(p, kDefaultProtocolId, sealed)) continue;
        for (size_t n = 0; n < sealed.size(); ++n) {
            ReliablePacket q;
            const DecodeStatus status = DecodeReliablePacket(sealed.data(), n, kDefaultProtocolId, q);
            CHECK_MSG(status != DecodeStatus::Ok, "a prefix of " + std::to_string(n) + " of " + std::to_string(sealed.size()) + " bytes is refused");
            CHECK(q == ReliablePacket{});
        }
        for (size_t byte = 0; byte < sealed.size(); ++byte) {
            for (unsigned bit = 0; bit < 8; ++bit) {
                Bytes flipped = sealed;
                flipped[byte] ^= uint8_t(1u << bit);
                ReliablePacket q;
                CHECK_MSG(DecodeReliablePacket(flipped.data(), flipped.size(), kDefaultProtocolId, q) != DecodeStatus::Ok, "a flipped bit is refused");
            }
        }
    }
}

void testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket() {
    // The seal is what stops a flipped bit; with it taken off, the body's own rule is that what decodes re-encodes to the same bytes, so a flipped bit is a refusal or another canonical packet.
    Rng rng(0xBEEF0005);
    size_t accepted = 0, refused = 0;
    for (int i = 0; i < 30; ++i) {
        ReliablePacket p = randomPacket(rng);
        if (p.messages.size() > 4) p.messages.resize(4);
        Bytes body;
        if (!EncodeReliableBody(p, body)) continue;
        for (size_t byte = 0; byte < body.size(); ++byte) {
            for (unsigned bit = 0; bit < 8; ++bit) {
                Bytes flipped = body;
                flipped[byte] ^= uint8_t(1u << bit);
                ReliablePacket q;
                if (DecodeReliableBody(flipped.data(), flipped.size(), q) == DecodeStatus::Ok) {
                    Bytes again;
                    CHECK(EncodeReliableBody(q, again));
                    CHECK_MSG(again == flipped, "a body that decodes is the one encoding of what it says");
                    ++accepted;
                } else {
                    ++refused;
                }
            }
        }
    }
    CHECK_MSG(accepted > 0 && refused > 0, "both outcomes happened, so the loop could fail: accepted " + std::to_string(accepted) + ", refused " + std::to_string(refused));
}

void testWhatIsNotTheOneEncodingIsMalformedAndTheThreeKindsAreToldApart() {
    ReliablePacket q;
    // Bytes left over after the packet; padding that is not zero cannot occur (every field is whole bytes), so the other way to leave bytes is a count that is too low.
    CHECK(DecodeReliableBody(unhex("31000000").data(), 4, q) == DecodeStatus::Malformed);   // an ack alone, then a stray byte
    CHECK(DecodeReliableBody(unhex("3100010000").data(), 5, q) == DecodeStatus::Ok);           // the control: one message of length 0 (ack 0, one message, first number 0, length 0)
    CHECK(DecodeReliableBody(unhex("310001000005").data(), 6, q) == DecodeStatus::Malformed);  // the same and then a stray byte
    CHECK(DecodeReliableBody(unhex("31000200").data(), 4, q) == DecodeStatus::Malformed);      // two messages promised and the first one's length missing
    CHECK(DecodeReliableBody(unhex("310001000500").data(), 6, q) == DecodeStatus::Malformed);  // a message that is longer than what is left
    CHECK(DecodeReliableBody(unhex("31800000").data(), 4, q) == DecodeStatus::Malformed);      // an ack of 0 written in two bytes where one would do (not the shortest form)
    CHECK(DecodeReliableBody(unhex("31000100808000").data(), 7, q) == DecodeStatus::Malformed); // a message length of 0 written in three bytes
    CHECK(DecodeReliableBody(unhex("3100210000").data(), 5, q) == DecodeStatus::Malformed);    // 33 messages
    CHECK(DecodeReliableBody(unhex("310001008008").data(), 6, q) == DecodeStatus::Malformed);   // a message of 1024 bytes claimed and none present
    CHECK(DecodeReliableBody(unhex("310001008010").data(), 6, q) == DecodeStatus::Malformed);   // a message of 2048 bytes: over the limit before any byte is wanted
    Bytes huge = unhex("31ffffffffffffffff3f00");   // an ack of 2^62 - 1... is held; 2^62 below is not
    CHECK(DecodeReliableBody(huge.data(), huge.size(), q) == DecodeStatus::Ok);
    Bytes over = unhex("31808080808080808040" "00");   // 2^62 exactly
    CHECK(DecodeReliableBody(over.data(), over.size(), q) == DecodeStatus::Malformed);
    // A first number that the count would carry past 2^62 is the same refusal on the way in.
    Bytes carry = unhex("3100" "02" "feffffffffffffff3f" "00" "00");   // first = 2^62 - 2, two messages: the second is number 2^62 - 1, which is held
    CHECK(DecodeReliableBody(carry.data(), carry.size(), q) == DecodeStatus::Ok);
    Bytes past = unhex("3100" "03" "feffffffffffffff3f" "00" "00" "00");   // three: the third would be number 2^62
    CHECK(DecodeReliableBody(past.data(), past.size(), q) == DecodeStatus::Malformed);

    // The three kinds are told apart by sealed bytes, whichever decoder reads them first.
    Bytes reliable, input, sync;
    CHECK(EncodeReliablePacket(makePacket(1, 0, {Bytes{9}}), kDefaultProtocolId, reliable));
    InputPacket ip;
    ip.slot = 1;
    ip.newestTick = 5;
    ip.payloads = {Bytes{1}};
    CHECK(EncodeInputPacket(ip, kDefaultProtocolId, input));
    SyncPacket sp;
    sp.nextNeeded = 3;
    sp.sentAt = 100;
    CHECK(EncodeSyncPacket(sp, kDefaultProtocolId, sync));
    InputPacket ip2;
    SyncPacket sp2;
    ReliablePacket rp2;
    CHECK(DecodeInputPacket(reliable.data(), reliable.size(), kDefaultProtocolId, ip2) == DecodeStatus::BadKind);
    CHECK(DecodeSyncPacket(reliable.data(), reliable.size(), kDefaultProtocolId, sp2) == DecodeStatus::BadKind);
    CHECK(DecodeReliablePacket(input.data(), input.size(), kDefaultProtocolId, rp2) == DecodeStatus::BadKind);
    CHECK(DecodeReliablePacket(sync.data(), sync.size(), kDefaultProtocolId, rp2) == DecodeStatus::BadKind);
    CHECK(DecodeInputPacket(input.data(), input.size(), kDefaultProtocolId, ip2) == DecodeStatus::Ok);
    CHECK(DecodeSyncPacket(sync.data(), sync.size(), kDefaultProtocolId, sp2) == DecodeStatus::Ok);
    CHECK(DecodeReliablePacket(reliable.data(), reliable.size(), kDefaultProtocolId, rp2) == DecodeStatus::Ok);
    // A version this build does not know, sealed properly, is BadVersion (after the seal and before the kind).
    Bytes body = unhex("320000");
    Bytes sealedV2 = SealBody(body, kDefaultProtocolId);
    CHECK(DecodeReliablePacket(sealedV2.data(), sealedV2.size(), kDefaultProtocolId, rp2) == DecodeStatus::BadVersion);
    // And a datagram that is too short or too long is said so before anything is read.
    CHECK(DecodeReliablePacket(reliable.data(), 6, kDefaultProtocolId, rp2) == DecodeStatus::TooShort);
    CHECK(DecodeReliablePacket(nullptr, 20, kDefaultProtocolId, rp2) == DecodeStatus::TooShort);
    Bytes tooLong(Transport::kMaxDatagramBytes + 1, 0x31);
    CHECK(DecodeReliablePacket(tooLong.data(), tooLong.size(), kDefaultProtocolId, rp2) == DecodeStatus::TooLong);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The reliable channel
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Two channels over a loopback network on a virtual clock, each end's endpoint wrapped in a LinkSimulator of the same profile (a link that is bad both ways is two simulators).
struct ChannelRig {
    VirtualTime time;
    LoopbackNetwork net{time};
    LoopbackTransport& ea;
    LoopbackTransport& eb;
    std::unique_ptr<LinkSimulator> la;
    std::unique_ptr<LinkSimulator> lb;
    std::unique_ptr<ReliableChannel> a;
    std::unique_ptr<ReliableChannel> b;

    explicit ChannelRig(const LinkProfile& profile, uint64_t seed = 0x5EED1234, uint64_t resend = 100000, uint64_t timeout = 10000000) : ea(net.Open()), eb(net.Open()) {
        la = std::make_unique<LinkSimulator>(ea, time, profile, seed);
        lb = std::make_unique<LinkSimulator>(eb, time, profile, seed + 1);
        ReliableConfig ca;
        ca.peer = eb.LocalAddress();
        ca.resendMicros = resend;
        ca.timeoutMicros = timeout;
        ReliableConfig cb = ca;
        cb.peer = ea.LocalAddress();
        a = std::make_unique<ReliableChannel>(time, ca);
        b = std::make_unique<ReliableChannel>(time, cb);
    }
    static LinkProfile named(const std::string& preset) {
        LinkProfile p;
        CHECK_MSG(LinkProfile::Named(preset, p), "the preset exists: " + preset);
        return p;
    }
    static void drain(ReliableChannel& c, Transport& t) {
        Datagram d;
        while (t.Receive(d)) c.Accept(d);
    }
    // Both ends read what has come and send what is due.
    void service() {
        drain(*a, *la);
        drain(*b, *lb);
        a->Pump(*la);
        b->Pump(*lb);
    }
    // One millisecond.
    void step() {
        time.Advance(1000);
        service();
    }
};

Bytes messageNumber(uint32_t i, size_t maxFiller = 30) {
    Bytes m{uint8_t(i), uint8_t(i >> 8)};
    const size_t filler = (i * 7u) % (maxFiller + 1);
    for (size_t k = 0; k < filler; ++k) m.push_back(uint8_t(i * 31u + k));
    return m;
}

void testMessagesCrossACleanLinkOnceAndInOrderAndAreAcked() {
    ChannelRig rig(ChannelRig::named("lan"));
    for (uint32_t i = 0; i < 10; ++i) CHECK(rig.a->Send(messageNumber(i)));
    CHECK_EQ(rig.a->Unacked(), size_t(10));
    CHECK_EQ(rig.a->NextSendNumber(), uint64_t(10));
    std::vector<Bytes> got;
    for (int ms = 0; ms < 100 && (got.size() < 10 || rig.a->Unacked() > 0); ++ms) {
        rig.step();
        Bytes m;
        while (rig.b->Receive(m)) got.push_back(m);
    }
    CHECK_EQ(got.size(), size_t(10));
    for (uint32_t i = 0; i < got.size(); ++i) CHECK_MSG(got[i] == messageNumber(i), "message " + std::to_string(i) + " is the one sent, in its place");
    CHECK_MSG(rig.a->Unacked() == 0, "the ack came back and the sender stopped holding them");
    CHECK(rig.b->NextReceiveNumber() == 10);
    const ReliableCounters& ca = rig.a->Counters();
    const ReliableCounters& cb = rig.b->Counters();
    CHECK(ca.messagesSent == 10 && cb.messagesDelivered == 10);
    CHECK_MSG(ca.resends == 0, "on a link of 1 ms the ack beats the resend timer of 100 ms: no resend");
    CHECK(cb.duplicates == 0 && cb.heldEarly == 0 && cb.tooFarAhead == 0 && cb.refusedMalformed == 0 && cb.refusedSource == 0);
    CHECK(!rig.a->Dead() && !rig.b->Dead());
    Bytes none;
    CHECK(!rig.b->Receive(none));
    // A second Pump with nothing due sends nothing.
    const uint64_t sentA = ca.packetsSent, sentB = cb.packetsSent;
    rig.service();
    rig.service();
    CHECK(rig.a->Counters().packetsSent == sentA && rig.b->Counters().packetsSent == sentB);
}

// `count` messages each way on `preset`, sent as fast as the window allows, until every one has been delivered, in order and once, in both directions.
struct Delivery {
    bool finished{false};
    uint64_t atMicros{0};
    ReliableCounters a, b;
    bool deadA{false}, deadB{false};
};

Delivery deliverBothWays(const std::string& preset, uint32_t count, uint64_t seed, size_t maxFiller = 30, uint64_t limitMicros = 600000000) {
    ChannelRig rig(ChannelRig::named(preset), seed);
    uint32_t nextA = 0, nextB = 0;
    std::vector<uint32_t> gotA, gotB;   // what a received (from b) and b received (from a)
    Delivery d;
    while (rig.time.NowMicros() < limitMicros) {
        while (nextA < count && rig.a->Send(messageNumber(nextA, maxFiller))) ++nextA;
        while (nextB < count && rig.b->Send(messageNumber(nextB, maxFiller))) ++nextB;
        rig.step();
        Bytes m;
        while (rig.b->Receive(m)) {
            const uint32_t i = gotB.size();
            CHECK_MSG(m == messageNumber(i, maxFiller), preset + ": b's message " + std::to_string(i) + " is the one a sent, in its place");
            gotB.push_back(i);
        }
        while (rig.a->Receive(m)) {
            const uint32_t i = gotA.size();
            CHECK_MSG(m == messageNumber(i, maxFiller), preset + ": a's message " + std::to_string(i) + " is the one b sent, in its place");
            gotA.push_back(i);
        }
        if (gotA.size() == count && gotB.size() == count && rig.a->Unacked() == 0 && rig.b->Unacked() == 0) {
            d.finished = true;
            break;
        }
        if (rig.a->Dead() || rig.b->Dead()) break;
    }
    d.atMicros = rig.time.NowMicros();
    d.a = rig.a->Counters();
    d.b = rig.b->Counters();
    d.deadA = rig.a->Dead();
    d.deadB = rig.b->Dead();
    return d;
}

void testEveryPresetDeliversEveryMessageOnceAndInOrderBothWays() {
    uint64_t repeated = 0;
    for (const std::string& preset : LinkProfile::PresetNames()) {
        const Delivery d = deliverBothWays(preset, 300, 0xC0FFEE00u + preset.size(), 30);
        CHECK_MSG(d.finished, preset + ": 300 messages each way were all delivered and acked within 600 s of virtual time (ended at " + std::to_string(d.atMicros) + " us)");
        CHECK_MSG(!d.deadA && !d.deadB, preset + ": neither end gave up");
        CHECK_MSG(d.a.messagesSent == 300 && d.b.messagesDelivered == 300 && d.b.messagesSent == 300 && d.a.messagesDelivered == 300, preset + ": every message was sent and delivered exactly once");
        repeated += d.a.resends + d.b.resends + d.a.duplicates + d.b.duplicates;
    }
    CHECK_MSG(repeated > 0, "the lossy presets made the channel repeat itself, so the loop did say something: " + std::to_string(repeated));
}

void testALinkWhoseMtuIsBelowAFullPacketIsGotThroughByShrinkingTheWindow() {
    // `hostile` drops a datagram over 576 bytes. A packet of thirty-odd messages is about 700, so the first windows are lost whole; after a resend or two with no ack the channel sends fewer messages in
    // a packet, and the stream closes. Held with messages up to 100 bytes (a full packet is then far over 576, and so is every one of more than five).
    const Delivery d = deliverBothWays("hostile", 120, 0xFA11u, 100);
    CHECK_MSG(d.finished && !d.deadA && !d.deadB, "120 messages of up to 101 bytes cross a link whose MTU is 576 (ended at " + std::to_string(d.atMicros) + " us)");
    CHECK_MSG(d.a.resends > 0 || d.b.resends > 0, "and it took resends");
}

void testTheWindowIsThirtyTwoAndAMessageIsAtMostAKilobyte() {
    ChannelRig rig(ChannelRig::named("perfect"));
    for (uint32_t i = 0; i < 32; ++i) CHECK_MSG(rig.a->Send(messageNumber(i)), "message " + std::to_string(i) + " fits the window");
    CHECK_MSG(!rig.a->Send(messageNumber(32)), "the 33rd does not: the window is 32 unacknowledged messages");
    CHECK(rig.a->Counters().sendRefused == 1 && rig.a->Counters().messagesSent == 32);
    CHECK_EQ(rig.a->Unacked(), size_t(32));
    for (int ms = 0; ms < 50 && rig.a->Unacked() > 0; ++ms) rig.step();
    CHECK_MSG(rig.a->Unacked() == 0, "acks free the window");
    CHECK_MSG(rig.a->Send(messageNumber(32)), "and then it takes another");

    const Bytes big(ReliableChannel::kMaxMessageBytes, 0xAB);
    const Bytes over(ReliableChannel::kMaxMessageBytes + 1, 0xAB);
    CHECK_MSG(!rig.a->Send(over), "1025 bytes are refused");
    CHECK_MSG(rig.a->Send(big), "1024 are sent");
    CHECK_MSG(rig.a->Send(Bytes{}), "an empty message is a message");
    std::vector<Bytes> got;
    for (int ms = 0; ms < 100; ++ms) {
        rig.step();
        Bytes m;
        while (rig.b->Receive(m)) got.push_back(m);
    }
    CHECK_EQ(got.size(), size_t(35));
    CHECK_MSG(got.size() == 35 && got[33] == big && got[34].empty(), "the kilobyte arrived whole and the empty message arrived empty");
}

void testAnAckOnlyMovesForwardAndAnAckOfWhatWasNeverSentIsIgnored() {
    VirtualTime time;
    ReliableConfig config;
    config.peer = Address{kLoopbackHost, 4242};
    ReliableChannel c(time, config);
    for (uint32_t i = 0; i < 5; ++i) CHECK(c.Send(messageNumber(i)));
    c.AcceptPacket(makePacket(3, 0, {}));
    CHECK_EQ(c.Unacked(), size_t(2));
    c.AcceptPacket(makePacket(1, 0, {}));
    CHECK_MSG(c.Unacked() == 2, "an older ack arriving late changes nothing");
    c.AcceptPacket(makePacket(3, 0, {}));
    CHECK(c.Unacked() == 2);
    c.AcceptPacket(makePacket(6, 0, {}));
    CHECK_MSG(c.Unacked() == 2 && c.Counters().ackBeyondSent == 1, "an ack of a message that was never sent is counted and ignored");
    c.AcceptPacket(makePacket(5, 0, {}));
    CHECK(c.Unacked() == 0);
}

void testAPacketFromAnotherAddressOrOfAnotherGameOrOfNothingIsRefusedAndCounted() {
    VirtualTime time;
    ReliableConfig config;
    config.peer = Address{kLoopbackHost, 4242};
    ReliableChannel c(time, config);
    Bytes sealed;
    CHECK(EncodeReliablePacket(makePacket(0, 0, {Bytes{1, 2, 3}}), kDefaultProtocolId, sealed));
    if (sealed.size() < 8) return;   // nothing to damage: the case above has failed
    Datagram fromStranger{Address{kLoopbackHost, 4243}, sealed};
    CHECK(!c.Accept(fromStranger));
    CHECK(c.Counters().refusedSource == 1);
    Bytes none;
    CHECK_MSG(!c.Receive(none), "what a stranger sent was not read");
    Datagram fromOtherHost{Address{0x0A000001u, 4242}, sealed};
    CHECK_MSG(!c.Accept(fromOtherHost) && c.Counters().refusedSource == 2, "the host counts as much as the port");

    Bytes otherGame;
    CHECK(EncodeReliablePacket(makePacket(0, 0, {Bytes{1, 2, 3}}), kDefaultProtocolId + 1, otherGame));
    CHECK(!c.Accept(Datagram{config.peer, otherGame}) && c.Counters().refusedMalformed == 1);
    Bytes damaged = sealed;
    damaged[3] ^= 0x10;
    CHECK(!c.Accept(Datagram{config.peer, damaged}) && c.Counters().refusedMalformed == 2);
    CHECK(!c.Accept(Datagram{config.peer, Bytes{}}) && c.Counters().refusedMalformed == 3);
    // An input packet is sealed and is not this channel's.
    InputPacket ip;
    ip.payloads = {Bytes{1}};
    Bytes inputBytes;
    CHECK(EncodeInputPacket(ip, kDefaultProtocolId, inputBytes));
    CHECK(!c.Accept(Datagram{config.peer, inputBytes}) && c.Counters().refusedMalformed == 4);
    CHECK_MSG(c.Counters().packetsReceived == 0, "none of it was a packet of this channel");

    CHECK_MSG(c.Accept(Datagram{config.peer, sealed}), "and the same bytes from the peer are read");
    CHECK(c.Counters().packetsReceived == 1);
    CHECK(c.Receive(none) && none == Bytes({1, 2, 3}));
}

void testMessagesThatArriveOutOfOrderAreHeldAndDeliveredInOrderOnce() {
    VirtualTime time;
    ReliableConfig config;
    config.peer = Address{kLoopbackHost, 4242};
    ReliableChannel c(time, config);
    Bytes m;
    c.AcceptPacket(makePacket(0, 1, {Bytes{11}, Bytes{12}}));
    CHECK_MSG(!c.Receive(m), "numbers 1 and 2 are held until 0 comes");
    CHECK(c.Counters().heldEarly == 2 && c.NextReceiveNumber() == 0);
    c.AcceptPacket(makePacket(0, 2, {Bytes{12}, Bytes{13}}));
    CHECK_MSG(c.Counters().heldEarly == 3 && c.Counters().duplicates == 1, "2 again is a duplicate and 3 is held");
    c.AcceptPacket(makePacket(0, 0, {Bytes{10}}));
    std::vector<Bytes> got;
    while (c.Receive(m)) got.push_back(m);
    CHECK_MSG(got == std::vector<Bytes>({{10}, {11}, {12}, {13}}), "0 to 3 come out in order, each once");
    CHECK(c.NextReceiveNumber() == 4 && c.Counters().messagesDelivered == 4);
    c.AcceptPacket(makePacket(0, 1, {Bytes{11}, Bytes{12}}));
    CHECK_MSG(!c.Receive(m) && c.Counters().duplicates == 3, "what was delivered is never delivered again");
    // Past the window from the next expected number: dropped and counted, never held.
    c.AcceptPacket(makePacket(0, 4 + ReliableChannel::kWindow, {Bytes{99}}));
    CHECK_MSG(c.Counters().tooFarAhead == 1 && !c.Receive(m), "a number 32 past the next expected is outside the window");
    c.AcceptPacket(makePacket(0, 4 + ReliableChannel::kWindow - 1, {Bytes{98}}));
    CHECK_MSG(c.Counters().tooFarAhead == 1 && c.Counters().heldEarly == 4, "31 past it is the last one held");
}

void testAChannelThatTheOwnerDoesNotReadStopsTakingMessagesAndTheSenderRepeatsThem() {
    ChannelRig rig(ChannelRig::named("perfect"));
    // 200 messages, one at a time as the window opens; b's owner never calls Receive.
    uint32_t next = 0;
    for (int ms = 0; ms < 3000 && next < 200; ++ms) {
        while (next < 200 && rig.a->Send(messageNumber(next))) ++next;
        rig.step();
    }
    const uint64_t delivered = rig.b->Counters().messagesDelivered;
    CHECK_MSG(delivered == ReliableChannel::kMaxReady, "the channel keeps " + std::to_string(ReliableChannel::kMaxReady) + " unread messages and no more: " + std::to_string(delivered));
    CHECK_MSG(rig.b->Counters().tooFarAhead > 0, "the rest were turned away and counted");
    CHECK_MSG(!rig.a->Dead(), "the sender is not dead: it is waiting, and 3 s is under its timeout");
    // The owner now reads: the sender's repeats are taken and everything arrives in order.
    std::vector<Bytes> got;
    for (int ms = 0; ms < 20000 && got.size() < 200; ++ms) {
        while (next < 200 && rig.a->Send(messageNumber(next))) ++next;
        rig.step();
        Bytes m;
        while (rig.b->Receive(m)) got.push_back(m);
    }
    CHECK_EQ(got.size(), size_t(200));
    for (uint32_t i = 0; i < got.size(); ++i) CHECK(got[i] == messageNumber(i));
}

void testAnUnansweredMessageIsRepeatedEveryInterval() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& ea = net.Open();
    LoopbackTransport& eb = net.Open();
    ReliableConfig config;
    config.peer = eb.LocalAddress();
    config.resendMicros = 100000;
    config.timeoutMicros = 10000000;
    ReliableChannel c(time, config);
    CHECK(c.Send(messageNumber(0)));
    for (int ms = 0; ms <= 350; ++ms) {
        time.Advance(ms == 0 ? 0 : 1000);
        c.Pump(ea);
        c.Pump(ea);   // twice a millisecond: the second finds nothing due
    }
    CHECK_MSG(c.Counters().packetsSent == 4, "sent at 0, 100, 200 and 300 ms and no oftener: " + std::to_string(c.Counters().packetsSent));
    CHECK_MSG(c.Counters().resends == 3, "of which three are repeats: " + std::to_string(c.Counters().resends));
    CHECK(eb.InboxSize() == 4);
}

void testAChannelWithNoProgressIsDeadAfterExactlyItsTimeoutAndStaysDead() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& ea = net.Open();
    LoopbackTransport& eb = net.Open();
    ReliableConfig config;
    config.peer = eb.LocalAddress();
    config.resendMicros = 1000;
    config.timeoutMicros = 10000;
    ReliableChannel c(time, config);
    CHECK(!c.Dead());
    c.Pump(ea);
    CHECK_MSG(!c.Dead(), "a channel with nothing to say is not dead");
    CHECK(c.Send(messageNumber(0)));
    for (int us = 0; us < 10000; us += 1000) {
        c.Pump(ea);
        CHECK_MSG(!c.Dead(), "not dead at " + std::to_string(us) + " us after the first send");
        time.Advance(1000);
    }
    c.Pump(ea);   // now: 10,000 us since the send
    CHECK_MSG(c.Dead(), "dead at exactly its timeout");
    const uint64_t sent = c.Counters().packetsSent;
    CHECK_MSG(!c.Send(messageNumber(1)) && c.Counters().sendRefused == 1, "a dead channel takes no message");
    c.Pump(ea);
    CHECK_MSG(c.Counters().packetsSent == sent, "sends nothing");
    Bytes sealed;
    CHECK(EncodeReliablePacket(makePacket(1, 0, {Bytes{5}}), kDefaultProtocolId, sealed));
    CHECK_MSG(!c.Accept(Datagram{eb.LocalAddress(), sealed}), "and reads nothing");
    CHECK(c.Dead());
    Bytes none;
    CHECK(!c.Receive(none));
}

void testAnAckThatAdvancesRestartsTheTimeout() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& ea = net.Open();
    LoopbackTransport& eb = net.Open();
    ReliableConfig config;
    config.peer = eb.LocalAddress();
    config.resendMicros = 1000;
    config.timeoutMicros = 10000;
    ReliableChannel c(time, config);
    CHECK(c.Send(messageNumber(0)));
    CHECK(c.Send(messageNumber(1)));
    c.Pump(ea);
    time.Advance(8000);
    c.Pump(ea);
    CHECK(!c.Dead());
    c.AcceptPacket(makePacket(1, 0, {}));   // progress at 8,000
    for (int i = 0; i < 9; ++i) {
        time.Advance(1000);
        c.Pump(ea);
        CHECK_MSG(!c.Dead(), "not dead 8 + " + std::to_string(i + 1) + " ms in: the timeout runs from the ack at 8 ms");
    }
    time.Advance(1000);
    c.Pump(ea);
    CHECK_MSG(c.Dead(), "dead 10 ms after the ack");
    // An ack that does not advance (the same one again) does not restart it: held by the ack-only case above, and by this one, which the dead channel above would not show.
}

void testADuplicateIsAckedAgainAndAnAckIsOnlySentWhenOwed() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& ea = net.Open();
    LoopbackTransport& eb = net.Open();
    ReliableConfig config;
    config.peer = eb.LocalAddress();
    ReliableChannel c(time, config);
    c.Pump(ea);
    CHECK_MSG(c.Counters().packetsSent == 0, "nothing to send, nothing sent");
    c.AcceptPacket(makePacket(0, 0, {Bytes{1}}));
    c.Pump(ea);
    CHECK(c.Counters().acksSent == 1 && c.Counters().packetsSent == 1);
    c.Pump(ea);
    CHECK_MSG(c.Counters().packetsSent == 1, "an ack is sent once");
    c.AcceptPacket(makePacket(0, 0, {Bytes{1}}));
    CHECK(c.Counters().duplicates == 1);
    c.Pump(ea);
    CHECK_MSG(c.Counters().acksSent == 2, "the same message again means the first ack was lost, so it is acked again");
    c.AcceptPacket(makePacket(0, 0, {}));
    c.Pump(ea);
    CHECK_MSG(c.Counters().acksSent == 2, "an ack that carries no message is not itself acked (two channels would answer one another for ever)");
    CHECK_MSG(eb.InboxSize() == 2, "and the two acks that were sent are the two datagrams that left");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The demultiplexer
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A transport whose arrivals the case writes.
class ScriptedTransport final : public Transport {
public:
    Address LocalAddress() const override { return Address{kLoopbackHost, 7000}; }
    bool Send(const Address& to, const uint8_t* data, size_t size) override {
        if (data == nullptr || size == 0 || size > kMaxDatagramBytes) {
            ++m_counters.refused;
            return false;
        }
        sentTo.push_back(to);
        sent.emplace_back(data, data + size);
        ++m_counters.sent;
        return true;
    }
    bool Receive(Datagram& out) override {
        out = Datagram{};
        if (inbox.empty()) return false;
        out = inbox.front();
        inbox.pop_front();
        ++m_counters.received;
        ++reads;
        return true;
    }
    const TransportCounters& Counters() const override { return m_counters; }
    void arrive(uint8_t first, uint8_t tag) { inbox.push_back(Datagram{Address{kLoopbackHost, 7001}, Bytes{first, tag}}); }

    std::deque<Datagram> inbox;
    std::vector<Bytes> sent;
    std::vector<Address> sentTo;
    uint64_t reads{0};

private:
    TransportCounters m_counters;
};

void testTheDemuxHandsEachKindToItsViewAndDropsTheRest() {
    ScriptedTransport inner;
    TransportDemux demux(inner);
    inner.arrive(0x11, 1);   // kind 1: an input packet
    inner.arrive(0x31, 2);   // kind 3: the reliable channel's
    inner.arrive(0x21, 3);   // kind 2: a sync packet
    inner.arrive(0x41, 4);   // kind 4: nobody's
    inner.arrive(0x01, 5);   // kind 0
    inner.arrive(0xF1, 6);
    inner.arrive(0x31, 7);
    inner.arrive(0x11, 8);
    Datagram d;
    // Reading the control view first must not take the game's datagrams: they are queued for it.
    CHECK(demux.Control().Receive(d) && d.bytes[1] == 2);
    CHECK_MSG(inner.inbox.size() == 6, "it read only as far as the first datagram of its own kind");
    CHECK(demux.Game().Receive(d) && d.bytes[1] == 1 && d.from == (Address{kLoopbackHost, 7001}));
    CHECK(demux.Game().Receive(d) && d.bytes[1] == 3);
    CHECK_MSG(demux.Game().Receive(d) && d.bytes[1] == 8, "the datagrams of other kinds (4, 0, F) and the control's (7) were skipped over, in one call, and counted");
    CHECK(!demux.Game().Receive(d));
    CHECK(demux.Control().Receive(d) && d.bytes[1] == 7);
    CHECK(!demux.Control().Receive(d));
    const TransportDemux::Stats& s = demux.Routing();
    CHECK_MSG(s.routedGame == 3 && s.routedControl == 2 && s.droppedOtherKind == 3 && s.droppedFull == 0, "routed game " + std::to_string(s.routedGame) + ", control " + std::to_string(s.routedControl) + ", dropped " + std::to_string(s.droppedOtherKind));
    CHECK(demux.Game().Counters().received == 3 && demux.Control().Counters().received == 2);
    CHECK(demux.Game().Counters().bytesReceived == 6 && demux.Control().Counters().bytesReceived == 4);
}

void testTheDemuxViewsSendThroughTheInnerTransportAndShareItsAddress() {
    ScriptedTransport inner;
    TransportDemux demux(inner);
    const Bytes data{0x11, 9, 9};
    CHECK(demux.Game().LocalAddress() == inner.LocalAddress() && demux.Control().LocalAddress() == inner.LocalAddress());
    CHECK(demux.Game().Send(Address{kLoopbackHost, 7777}, data.data(), data.size()));
    CHECK(demux.Control().Send(Address{kLoopbackHost, 7778}, data.data(), 2));
    CHECK(inner.sent.size() == 2 && inner.sentTo[0] == (Address{kLoopbackHost, 7777}) && inner.sentTo[1] == (Address{kLoopbackHost, 7778}));
    CHECK(demux.Game().Counters().sent == 1 && demux.Control().Counters().sent == 1);
    CHECK(demux.Game().Counters().bytesSent == 3 && demux.Control().Counters().bytesSent == 2);
    CHECK(!demux.Game().Send(Address{kLoopbackHost, 1}, data.data(), 0) && demux.Game().Counters().refused == 1);
    CHECK_MSG(demux.Game().Counters().sent == 1, "a refused send is not a sent one");
}

void testAViewsQueueIsBoundedAndAFloodOfOneKindDoesNotStarveTheOther() {
    ScriptedTransport inner;
    TransportDemux demux(inner);
    for (int i = 0; i < 600; ++i) inner.arrive(0x11, uint8_t(i));
    inner.arrive(0x31, 200);
    Datagram d;
    CHECK_MSG(demux.Control().Receive(d) == false, "a call reads at most 512, and the control datagram is the 601st");
    CHECK(demux.Routing().routedGame == 256 && demux.Routing().droppedFull == 256);
    CHECK(demux.Control().Receive(d) && d.bytes[1] == 200);
    size_t got = 0;
    while (demux.Game().Receive(d)) ++got;
    CHECK_MSG(got == TransportDemux::kMaxQueued, "the game view holds 256 and the other 256 of the 512 read were dropped and counted: " + std::to_string(got));
    CHECK_MSG(demux.Routing().droppedFull == 344 && demux.Routing().routedControl == 1, "512 read in the first call and 89 in the second: 600 less the 256 held, dropped for want of room: " + std::to_string(demux.Routing().droppedFull));
}

void testTheSocketRuntimeIsOkAndMayBeMadeAnyNumberOfTimes() {
    SocketRuntime one;
    SocketRuntime two;
    CHECK_MSG(one.Ok() && two.Ok(), "the socket library starts: " + one.Error());
    CHECK(one.Error().empty() && two.Error().empty());
}

void runTests() {
    testAReliablePacketIsTheseBytes();
    testEveryPacketThatCanBeSaidRoundTripsAndHasOneEncoding();
    testWhatCannotBeSaidIsRefusedAndLeavesNothing();
    testEveryStrictPrefixAndEveryFlippedBitOfASealedPacketIsRefused();
    testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket();
    testWhatIsNotTheOneEncodingIsMalformedAndTheThreeKindsAreToldApart();

    testMessagesCrossACleanLinkOnceAndInOrderAndAreAcked();
    testEveryPresetDeliversEveryMessageOnceAndInOrderBothWays();
    testALinkWhoseMtuIsBelowAFullPacketIsGotThroughByShrinkingTheWindow();
    testTheWindowIsThirtyTwoAndAMessageIsAtMostAKilobyte();
    testAnAckOnlyMovesForwardAndAnAckOfWhatWasNeverSentIsIgnored();
    testAPacketFromAnotherAddressOrOfAnotherGameOrOfNothingIsRefusedAndCounted();
    testMessagesThatArriveOutOfOrderAreHeldAndDeliveredInOrderOnce();
    testAChannelThatTheOwnerDoesNotReadStopsTakingMessagesAndTheSenderRepeatsThem();
    testAnUnansweredMessageIsRepeatedEveryInterval();
    testAChannelWithNoProgressIsDeadAfterExactlyItsTimeoutAndStaysDead();
    testAnAckThatAdvancesRestartsTheTimeout();
    testADuplicateIsAckedAgainAndAnAckIsOnlySentWhenOwed();

    testTheDemuxHandsEachKindToItsViewAndDropsTheRest();
    testTheDemuxViewsSendThroughTheInnerTransportAndShareItsAddress();
    testAViewsQueueIsBoundedAndAFloodOfOneKindDoesNotStarveTheOther();

    testAnAddressIsTextAndBackAndOnlyTheOneForm();
    testTheWallClockIsMonotonicStartsAboveZeroAndSleepsAtLeastWhatItWasAsked();
    testTheSocketRuntimeIsOkAndMayBeMadeAnyNumberOfTimes();
    testASocketOnPortZeroSaysWhichPortItGotAndIsLoopback();
    testADatagramCrossesTheSocketAsItLeftAndTheReceiverKnowsWhoSentIt();
    testAReceiveWithNothingWaitingReturnsFalseAtOnceAndLeavesTheOutputEmpty();
    testWhatCannotBeSentIsRefusedAndWhatIsSentIsCounted();
    testAnEmptyOrOversizeDatagramThatArrivesIsDroppedAndCountedAndTheNextIsStillRead();
    testASendToAPortNobodyHoldsIsNotAnErrorOfTheTransport();
    testAPortInUseAndAnAddressThatIsNotThisMachinesAreRefusedWithASentence();
    testAPortIsFreeAgainWhenItsSocketIsGone();
    testAHundredDatagramsAllArriveOnceAndNothingIsInvented();
}

} // namespace

// S26, round 3, step 5: 563,365 checks with a socket on 127.0.0.1 and 562,850 where every socket case says NOT CHECKED (SUPERSONIC_NETSOCK_SKIP_SOCKETS=1 measures it: the smaller is the floor, since a box
// with no socket must still run every check it can), GCC 13.3 Release. (1,677 and 1,162 after the clock, the address text and the sockets; the reliable packet's every-bit loops are the rest.)
TEST_MAIN("test_netsock", 562850)
