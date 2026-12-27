// Tests for the network's real edges (S26, round 3, step 5): the wall clock, the UDP socket on 127.0.0.1, the demultiplexer that shares one socket between the input exchange and the control
// channel, the reliable ordered channel, and the handshake that delivers the agreed start.
//
// WHAT A TEST OF A SOCKET MAY AND MAY NOT BE.
//  - It binds 127.0.0.1 and port 0 (the system's choice) and nothing else, with one exception: a case that asks for an address that is NOT the machine's (TEST-NET-1) and expects the system to refuse it,
//    which a system that binds any address (Linux with net.ipv4.ip_nonlocal_bind=1) answers by closing it and ending that case Skipped by its own line. No case makes a socket another machine can reach,
//    so none can raise a firewall's prompt.
//  - EVERY WAIT HAS A BOUND, and a failure names the bound and what was waited for. No assertion is about how long something took (a shared box is slow for reasons that are not the code's);
//    a lower bound on a sleep is the one duration that is held, because a sleep that returns early is a defect, and an upper bound never is.
//  - A case that cannot get a socket (no network namespace, no permission) or whose socket cannot carry a datagram to itself (a loopback interface that is down, which binds and then fails every send)
//    ends Skipped by its own `NOT CHECKED` line and the suite exits 77: a socket that was never opened, or never carried anything, is not a pass.
//    SUPERSONIC_NETSOCK_SKIP_SOCKETS=1 makes every socket case say that, so the skip path and the smaller check count (the suite's floor is measured in both) are themselves tested.
//  - The pure cases (the codecs, the channel and the handshake on a virtual clock) need no socket and run everywhere; they are the ones that can fail for a reason in the code.

#include "TestHarness.hpp"
#include "core/net/BitStream.hpp"
#include "core/net/Handshake.hpp"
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
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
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

// Empty when a datagram sent to 127.0.0.1 from one socket arrives at another within a second, or why it does not: bind() succeeds on a machine whose loopback interface is down (a fresh network namespace)
// and every send then fails with "Network is unreachable", so that a socket was opened proves nothing about a path. Asked once; the answer is the same for every case.
const std::string& loopbackProbe();

// A socket on 127.0.0.1 and a port of the system's choosing, or the case's own NOT CHECKED line and a null.
std::unique_ptr<UdpTransport> openOrSkip(const char* what) {
    if (const auto skip = ::test::environmentValue("SUPERSONIC_NETSOCK_SKIP_SOCKETS"); skip && skip->rfind('1', 0) == 0) {
        ::test::notChecked(std::string(what) + ": SUPERSONIC_NETSOCK_SKIP_SOCKETS=1");
        return nullptr;
    }
    if (const std::string& why = loopbackProbe(); !why.empty()) {
        ::test::notChecked(std::string(what) + ": " + why);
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

const std::string& loopbackProbe() {
    static const std::string verdict = [] {
        std::string error;
        auto a = UdpTransport::Open(kLoopbackHost, 0, &error);
        auto b = a ? UdpTransport::Open(kLoopbackHost, 0, &error) : nullptr;
        if (!a || !b) return "no UDP socket on 127.0.0.1 here (" + error + ")";
        const uint8_t byte = 0x5A;
        a->Send(b->LocalAddress(), &byte, 1);
        Datagram d;
        if (!receiveWithin(*b, d, 1000000) || d.bytes.size() != 1) return "a datagram sent to 127.0.0.1 did not arrive within 1 s (loopback down or filtered): '" + a->LastError() + "'";
        return std::string();
    }();
    return verdict;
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

void testTheWallClockRunsAtTheRateOfTheSystemsOwnClock() {
    // Held against an independent reading of the same interval (the system's own steady clock, read in this test and nowhere in the engine's network code): over a sleep, whatever its length, the two clocks
    // measure the same span to within 50 ms. A clock that ran ten times fast or slow is off by more than that over 20 ms of sleep; a sleep that ran long moves BOTH. No duration is asserted.
    WallClockTime clock;
    const auto systemBefore = std::chrono::steady_clock::now();
    const uint64_t wallBefore = clock.NowMicros();
    SleepMicros(20000);
    const uint64_t wallAfter = clock.NowMicros();
    const auto systemAfter = std::chrono::steady_clock::now();
    const int64_t wallSpan = static_cast<int64_t>(wallAfter - wallBefore);
    const int64_t systemSpan = std::chrono::duration_cast<std::chrono::microseconds>(systemAfter - systemBefore).count();
    const int64_t difference = wallSpan > systemSpan ? wallSpan - systemSpan : systemSpan - wallSpan;
    CHECK_MSG(wallSpan >= 20000, "at least the 20 ms asked for: " + std::to_string(wallSpan));
    CHECK_MSG(difference <= 50000, "the two clocks agree on the span to 50 ms: wall " + std::to_string(wallSpan) + " us, system " + std::to_string(systemSpan) + " us");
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

void testASendTheSystemFailsIsCountedAndItsSentenceKept() {
    WatchDog guard(60);
    auto a = openOrSkip("a send the system fails");
    if (!a) return;
    const Bytes data{1, 2, 3};
    // Port 0 is no destination: the system refuses the send. UDP says it was sent anyway, and so does Send; the counter and the sentence say what happened.
    CHECK_MSG(a->Send(Address{kLoopbackHost, 0}, data.data(), data.size()), "Send says true for a datagram the system would not take (it is lost, as a path loses one)");
    if (a->Counters().errors == 0) {
        ::test::notChecked("a send the system fails: this system accepts a send to port 0");
        return;
    }
    CHECK_MSG(a->Counters().errors == 1 && a->Counters().sent == 0 && a->Counters().bytesSent == 0, "counted as an error and not as sent");
    CHECK_MSG(!a->LastError().empty() && a->LastError().find("send") != std::string::npos, "and the sentence is kept: '" + a->LastError() + "'");
}

void testAPortInUseAndAnAddressThatIsNotThisMachinesAreRefusedWithASentence() {
    WatchDog guard(60);
    auto a = openOrSkip("a port in use");
    if (!a) return;
    std::string error;
    auto clash = UdpTransport::Open(kLoopbackHost, a->LocalAddress().port, &error);
    CHECK_MSG(clash == nullptr, "a second socket on the same address and port is refused");
    CHECK_MSG(!error.empty(), "and says why in a sentence");
    // 192.0.2.1 is TEST-NET-1 (RFC 5737): never assigned to a machine, so a system refuses to bind it, unless it binds ANY address (Linux with net.ipv4.ip_nonlocal_bind=1, as a load balancer's host has
    // it): there the refusal cannot be had, and what is not checked is said so by this case's own line, below, and not failed.
    error.clear();
    auto foreign = UdpTransport::Open(0xC0000201u, 0, &error);
    if (foreign != nullptr) {
        foreign.reset();
        ::test::notChecked("an address that is not this machine's: this system binds addresses that are not its own");
    } else {
        CHECK_MSG(!error.empty() && error.find("could not bind") != std::string::npos, "an address that is not this machine's is refused with a sentence: '" + error + "'");
        // A null error pointer is allowed.
        CHECK(UdpTransport::Open(0xC0000201u, 0, nullptr) == nullptr);
    }
    // And the first socket is unharmed.
    auto b = openOrSkip("its neighbour");
    if (!b) return;
    const Bytes data{5};
    CHECK(b->Send(a->LocalAddress(), data.data(), data.size()));
    Datagram out;
    CHECK(receiveWithin(*a, out) && out.bytes == data);
}

// The review of round 3 found that nothing noticed an Open that kept its socket when it failed: the descriptor a failed bind leaves is the lowest free one no longer, which a descriptor-numbered system
// shows without /proc. (Windows hands out SOCKET values that say nothing of this, so the case is the POSIX builds'; the handoff says so for MSVC.)
void testAnOpenThatFailsLeavesNoSocketBehind() {
#if !defined(_WIN32)
    WatchDog guard(60);
    auto a = openOrSkip("an open that fails");
    if (!a) return;
    auto lowestFree = [] {
        const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd >= 0) ::close(fd);
        return fd;
    };
    const int before = lowestFree();
    CHECK_MSG(before >= 0, "a descriptor is to be had");
    for (int i = 0; i < 20; ++i) {
        std::string error;
        CHECK_MSG(UdpTransport::Open(kLoopbackHost, a->LocalAddress().port, &error) == nullptr, "the port is in use: " + error);
    }
    const int after = lowestFree();
    CHECK_MSG(after == before, "twenty refused opens left the lowest free descriptor where it was (" + std::to_string(before) + "): " + std::to_string(after));
#endif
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
    out = {1, 2, 3};
    CHECK_MSG(!EncodeReliablePacket(p, kDefaultProtocolId, out) && out.empty(), "ten messages of 200 bytes do not fit a datagram, and the output a caller handed in is emptied");
    {
        // The body decoder's own bounds (the sealed decoder checks the datagram's before it gets here): a body too short, too long or not there, and an output that held a packet is emptied by a refusal.
        ReliablePacket held = makePacket(9, 4, {Bytes{1}});
        const Bytes tiny{0x31, 0x00};
        CHECK_MSG(DecodeReliableBody(tiny.data(), tiny.size(), held) == DecodeStatus::TooShort && held == ReliablePacket{}, "two bytes are too short for a body, and the output is emptied");
        held = makePacket(9, 4, {Bytes{1}});
        const Bytes huge(Transport::kMaxDatagramBytes - kSealBytes + 1, 0x31);
        CHECK_MSG(DecodeReliableBody(huge.data(), huge.size(), held) == DecodeStatus::TooLong && held == ReliablePacket{}, "one byte over a datagram less its seal is too long");
        held = makePacket(9, 4, {Bytes{1}});
        CHECK_MSG(DecodeReliableBody(nullptr, 10, held) == DecodeStatus::TooShort && held == ReliablePacket{}, "no buffer is no bytes, whatever size it claims");
    }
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
    {
        // 33 messages that are all there (each of length 0): refused by the COUNT, not by running out of bytes.
        Bytes thirtyThree = unhex("3100" "21" "00");
        thirtyThree.insert(thirtyThree.end(), 33, 0x00);
        CHECK_MSG(DecodeReliableBody(thirtyThree.data(), thirtyThree.size(), q) == DecodeStatus::Malformed, "33 messages that are all there are refused for being 33");
        Bytes thirtyTwo = unhex("3100" "20" "00");
        thirtyTwo.insert(thirtyTwo.end(), 32, 0x00);
        CHECK_MSG(DecodeReliableBody(thirtyTwo.data(), thirtyTwo.size(), q) == DecodeStatus::Ok && q.messages.size() == 32, "and 32 are the most");
    }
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
            const uint32_t i = static_cast<uint32_t>(gotB.size());
            CHECK_MSG(m == messageNumber(i, maxFiller), preset + ": b's message " + std::to_string(i) + " is the one a sent, in its place");
            gotB.push_back(i);
        }
        while (rig.a->Receive(m)) {
            const uint32_t i = static_cast<uint32_t>(gotA.size());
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

// How many messages the newest datagram `peer` holds carries, or -1 when there is none.
int messagesInNewestDatagram(LoopbackTransport& peer) {
    Datagram d;
    int count = -1;
    while (peer.Receive(d)) {
        ReliablePacket p;
        if (DecodeReliablePacket(d.bytes.data(), d.bytes.size(), kDefaultProtocolId, p) == DecodeStatus::Ok) count = static_cast<int>(p.messages.size());
    }
    return count;
}

void testAnAckOfMessagesThatWereQueuedButNeverTransmittedMovesTheSendPointerOn() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& sender = net.Open();
    LoopbackTransport& peer = net.Open();
    ReliableConfig config;
    config.peer = peer.LocalAddress();
    config.resendMicros = 100000;
    ReliableChannel c(time, config);
    for (uint32_t i = 0; i < 5; ++i) CHECK(c.Send(Bytes{uint8_t(i)}));
    c.AcceptPacket(makePacket(3, 0, {}));   // an ack of three messages this channel has not yet put on the wire (a forged or a confused peer's): they are gone from the queue
    c.Pump(sender);
    CHECK_MSG(c.Counters().packetsSent == 1 && messagesInNewestDatagram(peer) == 2, "the two that are left go out at once, and the three that were acked are not sent");
    time.Advance(100000);
    c.Pump(sender);
    CHECK_MSG(c.Counters().resends == 1 && c.Counters().packetsSent == 2, "and the first repeat is a repeat of those two, one interval later");
}

void testAnAckIsFoldedIntoWhateverPacketIsSentAndAnAckOnlyPacketSaysWhatWasReceived() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& sender = net.Open();
    LoopbackTransport& peer = net.Open();
    ReliableConfig config;
    config.peer = peer.LocalAddress();
    config.resendMicros = 100000;
    config.timeoutMicros = 100000000;
    // A message arrives (an ack is owed) and one is queued: ONE packet carries both, and nothing is sent after it.
    {
        ReliableChannel c(time, config);
        c.AcceptPacket(makePacket(0, 0, {Bytes{1}, Bytes{2}, Bytes{3}}));
        CHECK(c.Send(Bytes{9}));
        c.Pump(sender);
        c.Pump(sender);
        CHECK_MSG(c.Counters().packetsSent == 1 && c.Counters().acksSent == 0, "one packet, with the message and the ack in it, and no ack-only packet after it");
        Datagram d;
        ReliablePacket p;
        CHECK(peer.Receive(d) && DecodeReliablePacket(d.bytes.data(), d.bytes.size(), kDefaultProtocolId, p) == DecodeStatus::Ok);
        CHECK_MSG(p.ack == 3 && p.messages.size() == 1, "and its ack is 3: everything below the next expected number is held");
    }
    // The same with a REPEAT that falls due while an ack is owed.
    {
        ReliableChannel c(time, config);
        CHECK(c.Send(Bytes{5}));
        c.Pump(sender);
        time.Advance(100000);
        c.AcceptPacket(makePacket(0, 0, {Bytes{1}}));
        c.Pump(sender);
        CHECK_MSG(c.Counters().resends == 1 && c.Counters().acksSent == 0, "a repeat that falls due while an ack is owed carries the ack");
        c.Pump(sender);
        CHECK_MSG(c.Counters().packetsSent == 2, "and nothing is sent after it");
    }
    // An ack-only packet says what was received.
    {
        while (peer.InboxSize() > 0) {
            Datagram drop;
            peer.Receive(drop);
        }
        ReliableChannel c(time, config);
        c.AcceptPacket(makePacket(0, 0, {Bytes{1}, Bytes{2}}));
        c.Pump(sender);
        Datagram d;
        ReliablePacket p;
        CHECK(peer.Receive(d) && DecodeReliablePacket(d.bytes.data(), d.bytes.size(), kDefaultProtocolId, p) == DecodeStatus::Ok);
        CHECK_MSG(p.messages.empty() && p.ack == 2, "an ack-only packet carries the next number expected: 2");
    }
    // The first send of a channel that has existed for a while: the repeat is an interval after the SEND and not after the channel was made.
    {
        VirtualTime lateTime;
        LoopbackNetwork lateNet(lateTime);
        LoopbackTransport& lateSender = lateNet.Open();
        LoopbackTransport& latePeer = lateNet.Open();
        ReliableConfig lateConfig = config;
        lateConfig.peer = latePeer.LocalAddress();
        ReliableChannel late(lateTime, lateConfig);
        lateTime.Advance(50000);
        CHECK(late.Send(Bytes{1}));
        late.Pump(lateSender);
        lateTime.Advance(99999);
        late.Pump(lateSender);
        CHECK_MSG(late.Counters().packetsSent == 1, "99,999 us after a send made 50 ms into the channel's life: not yet repeated");
        lateTime.Advance(1);
        late.Pump(lateSender);
        CHECK_MSG(late.Counters().packetsSent == 2, "and repeated at exactly the interval after it");
    }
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

// The review of round 3 found it: a held message whose number is reached while the owner's queue is full stays held (the drain stops at the bound, as it must), and when the sender's repeat of that number
// then arrives it is taken from the PACKET. The held copy was left behind the next expected number for ever, at the front of the map, where the drain looks, so every later early message waited for
// a repeat instead of coming out when its gap closed.
void testAHeldMessageWhoseNumberIsReachedWithTheOwnersQueueFullDoesNotBlockTheOnesAfterIt() {
    VirtualTime time;
    ReliableConfig config;
    config.peer = Address{kLoopbackHost, 4242};
    ReliableChannel c(time, config);
    const size_t full = ReliableChannel::kMaxReady;
    for (uint64_t i = 0; i + 1 < full; ++i) c.AcceptPacket(makePacket(0, i, {Bytes{uint8_t(i)}}));   // numbers 0 to 62, unread: the owner's queue has one place left
    c.AcceptPacket(makePacket(0, full, {Bytes{uint8_t(full)}}));                                      // number 64 comes early and is held
    CHECK_MSG(c.Counters().heldEarly == 1 && c.NextReceiveNumber() == full - 1, "number 64 is held behind the gap at 63");
    c.AcceptPacket(makePacket(0, full - 1, {Bytes{uint8_t(full - 1)}}));                              // 63 closes the gap and fills the queue
    CHECK_MSG(c.NextReceiveNumber() == full, "the queue is full, so the drain stops at the bound and 64 is still held: " + std::to_string(c.NextReceiveNumber()));
    CHECK_EQ(c.Counters().messagesDelivered, uint64_t(full));
    Bytes m;
    std::vector<Bytes> got;
    while (c.Receive(m)) got.push_back(m);
    CHECK_EQ(got.size(), full);
    // The sender repeats 64 (nothing was acknowledged past 63): it is taken from the packet, and the held copy is gone with it.
    c.AcceptPacket(makePacket(0, full, {Bytes{uint8_t(full)}}));
    CHECK_MSG(c.NextReceiveNumber() == full + 1, "64 is delivered from the repeat");
    // Now 66 comes early, then 65: both must come out in order at once.
    c.AcceptPacket(makePacket(0, full + 2, {Bytes{uint8_t(full + 2)}}));
    c.AcceptPacket(makePacket(0, full + 1, {Bytes{uint8_t(full + 1)}}));
    CHECK_MSG(c.NextReceiveNumber() == full + 3, "65 closes the gap before 66 and 66 comes out with it, without a repeat: " + std::to_string(c.NextReceiveNumber()));
    got.clear();
    while (c.Receive(m)) got.push_back(m);
    CHECK_MSG(got == std::vector<Bytes>({{uint8_t(full)}, {uint8_t(full + 1)}, {uint8_t(full + 2)}}), "64, 65 and 66 in order, each once");
    CHECK_MSG(c.Counters().duplicates == 0 && c.Counters().messagesDelivered == full + 3, "nothing was counted twice and nothing was lost");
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
    {
        // The edge: not one microsecond early, and exactly at the interval.
        VirtualTime edgeTime;
        LoopbackNetwork edgeNet(edgeTime);
        LoopbackTransport& sender = edgeNet.Open();
        LoopbackTransport& peer = edgeNet.Open();
        ReliableConfig edgeConfig;
        edgeConfig.peer = peer.LocalAddress();
        edgeConfig.resendMicros = 100000;
        ReliableChannel edge(edgeTime, edgeConfig);
        CHECK(edge.Send(messageNumber(0)));
        edge.Pump(sender);
        edgeTime.Advance(99999);
        edge.Pump(sender);
        CHECK_MSG(edge.Counters().packetsSent == 1, "99,999 us after the send: nothing repeated");
        edgeTime.Advance(1);
        edge.Pump(sender);
        CHECK_MSG(edge.Counters().packetsSent == 2 && edge.Counters().resends == 1, "exactly the interval after it: repeated");
    }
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
    const uint64_t sentBeforeDeath = c.Counters().packetsSent;
    c.Pump(ea);   // now: 10,000 us since the send
    CHECK_MSG(c.Dead(), "dead at exactly its timeout");
    CHECK_MSG(c.Counters().packetsSent == sentBeforeDeath, "and the Pump that finds it dead sends nothing");
    const uint64_t sent = c.Counters().packetsSent;
    const uint64_t receivedBefore = c.Counters().packetsReceived;
    c.AcceptPacket(makePacket(1, 0, {Bytes{6}}));
    CHECK_MSG(c.Counters().packetsReceived == receivedBefore, "a packet handed to a dead channel is not counted");
    CHECK_MSG(!c.Send(messageNumber(1)) && c.Counters().sendRefused == 1, "a dead channel takes no message");
    c.Pump(ea);
    CHECK_MSG(c.Counters().packetsSent == sent, "sends nothing");
    Bytes sealed;
    CHECK(EncodeReliablePacket(makePacket(1, 0, {Bytes{5}}), kDefaultProtocolId, sealed));
    CHECK_MSG(!c.Accept(Datagram{eb.LocalAddress(), sealed}), "and reads nothing");
    CHECK(c.Dead());
    Bytes none{7, 7};
    CHECK(!c.Receive(none));
    CHECK_MSG(none.empty(), "a Receive that finds nothing leaves the message empty, not what it held");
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

void testAWindowThatIsUnansweredShrinksAndAnAnsweredOneGoesBackToFull() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& sender = net.Open();
    LoopbackTransport& peer = net.Open();
    ReliableConfig config;
    config.peer = peer.LocalAddress();
    config.resendMicros = 100000;
    config.timeoutMicros = 100000000;
    ReliableChannel c(time, config);
    for (uint32_t i = 0; i < 32; ++i) CHECK(c.Send(Bytes{uint8_t(i)}));
    c.Pump(sender);
    CHECK_MSG(messagesInNewestDatagram(peer) == 32, "the first packet carries all 32 (they are one byte each)");
    time.Advance(100000);
    c.Pump(sender);
    CHECK_MSG(messagesInNewestDatagram(peer) == 32, "the first repeat is still full: one loss is not a small path");
    time.Advance(100000);
    c.Pump(sender);
    CHECK_MSG(messagesInNewestDatagram(peer) == 16, "the second repeat, with the first unanswered, carries 16");
    time.Advance(100000);
    c.Pump(sender);
    CHECK_MSG(messagesInNewestDatagram(peer) == 8, "the third 8");
    time.Advance(100000);
    c.Pump(sender);
    CHECK_MSG(messagesInNewestDatagram(peer) == 4, "the fourth 4");
    c.AcceptPacket(makePacket(2, 0, {}));   // an ack that advanced: the path carries what was sent
    time.Advance(100000);
    c.Pump(sender);
    CHECK_MSG(messagesInNewestDatagram(peer) == 30, "and after an answer the window is full again (the 30 messages left)");
    // The shrinking stops at one message, whatever the streak.
    for (int i = 0; i < 12; ++i) {
        time.Advance(100000);
        c.Pump(sender);
    }
    CHECK_MSG(messagesInNewestDatagram(peer) == 1, "and goes no lower than one message a packet");
}

void testAnAckThatDoesNotAdvanceDoesNotRestartTheTimeoutAndAnIdleChannelGetsItsFullTimeoutFromTheFirstSend() {
    {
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
        c.Pump(ea);
        time.Advance(8000);
        c.AcceptPacket(makePacket(0, 0, {}));   // the same ack as before: the peer has not got message 0, and says so
        time.Advance(2000);
        c.Pump(ea);
        CHECK_MSG(c.Dead(), "dead 10 ms after the send: an ack that did not advance is not progress");
    }
    {
        // Idle for a long time (nothing to say, nothing owed), then a message: the timeout is its own, counted from the send and not from when the channel was made.
        VirtualTime time;
        LoopbackNetwork net(time);
        LoopbackTransport& ea = net.Open();
        LoopbackTransport& eb = net.Open();
        ReliableConfig config;
        config.peer = eb.LocalAddress();
        config.resendMicros = 1000;
        config.timeoutMicros = 10000;
        ReliableChannel c(time, config);
        for (int i = 0; i < 50; ++i) {
            time.Advance(1000);
            c.Pump(ea);
        }
        CHECK_MSG(!c.Dead(), "50 ms of silence with nothing to send is not a dead channel");
        CHECK(c.Send(messageNumber(0)));
        c.Pump(ea);
        CHECK_MSG(!c.Dead(), "and the first message is not dead on arrival");
        time.Advance(9000);
        c.Pump(ea);
        CHECK_MSG(!c.Dead(), "nor 9 ms after it");
        time.Advance(1000);
        c.Pump(ea);
        CHECK_MSG(c.Dead(), "but 10 ms after it");
    }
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
// The handshake
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// A machine whose clock is `offset` microseconds ahead of the network's.
class OffsetTime final : public NetTimeSource {
public:
    OffsetTime(const NetTimeSource& base, uint64_t offset) : m_base(base), m_offset(offset) {}
    uint64_t NowMicros() const override { return m_base.NowMicros() + m_offset; }

private:
    const NetTimeSource& m_base;
    uint64_t m_offset;
};

constexpr uint64_t kSixHours = 21600000000ull;

// A host and joiners over a loopback network on a virtual clock, every endpoint behind a LinkSimulator of one preset, each machine's clock its own.
struct HandshakeRig {
    VirtualTime time;
    LoopbackNetwork net{time};
    std::vector<LoopbackTransport*> ends;
    std::vector<std::unique_ptr<LinkSimulator>> links;
    std::vector<std::unique_ptr<OffsetTime>> clocks;
    std::unique_ptr<HandshakeHost> host;
    std::vector<std::unique_ptr<HandshakeClient>> clients;
    std::vector<size_t> clientEnd;
    std::vector<bool> active;

    HandshakeRig(const std::string& preset, size_t endpoints, const std::vector<uint64_t>& offsets = {}, uint64_t seed = 0x4A110000ull) {
        LinkProfile profile;
        CHECK_MSG(LinkProfile::Named(preset, profile), "the preset exists: " + preset);
        for (size_t i = 0; i < endpoints; ++i) {
            ends.push_back(&net.Open());
            links.push_back(std::make_unique<LinkSimulator>(*ends[i], time, profile, seed + i));
            clocks.push_back(std::make_unique<OffsetTime>(time, i < offsets.size() ? offsets[i] : 0));
        }
    }
    void startHost(const HandshakeConfig& config) { host = std::make_unique<HandshakeHost>(*links[0], *clocks[0], config); }
    HandshakeClient& addClient(size_t endpoint, const HandshakeConfig& config, const Address* dial = nullptr) {
        clients.push_back(std::make_unique<HandshakeClient>(*links[endpoint], *clocks[endpoint], dial != nullptr ? *dial : ends[0]->LocalAddress(), config));
        clientEnd.push_back(endpoint);
        active.push_back(true);
        return *clients.back();
    }
    void step() {
        time.Advance(1000);
        for (auto& link : links) link->Pump();
        if (host) host->Step();
        for (size_t i = 0; i < clients.size(); ++i)
            if (active[i]) clients[i]->Step();
    }
    bool done() const {
        if (host && host->State() != HandshakeState::Done) return false;
        for (const auto& c : clients)
            if (c->State() != HandshakeState::Done) return false;
        return true;
    }
    // Steps until `finished()` or `limitMicros` of virtual time; returns whether it finished.
    template <class F>
    bool runUntil(F finished, uint64_t limitMicros) {
        while (time.NowMicros() < limitMicros) {
            step();
            if (finished()) return true;
        }
        return false;
    }
};

HandshakeConfig hostConfig(uint8_t players, uint64_t world, uint64_t startTick = 0) {
    HandshakeConfig c;
    c.playerCount = players;
    c.worldHash = world;
    c.startTick = startTick;
    return c;
}

bool contains(const std::string& text, const std::string& word) {
    return text.find(word) != std::string::npos;
}

void testEveryHandshakeMessageIsTheseBytesAndHasOneEncoding() {
    struct Golden {
        HandshakeMessage message;
        const char* bytes;
    };
    HandshakeMessage hello;
    hello.type = HandshakeType::Hello;
    hello.worldHash = 0x0123456789ABCDEFull;
    HandshakeMessage welcome;
    welcome.type = HandshakeType::Welcome;
    welcome.slot = 3;
    welcome.playerCount = 5;
    HandshakeMessage reject;
    reject.type = HandshakeType::Reject;
    reject.reason = RejectReason::WorldDiffers;
    HandshakeMessage ping;
    ping.type = HandshakeType::Ping;
    ping.t0 = 1000000;
    HandshakeMessage pong;
    pong.type = HandshakeType::Pong;
    pong.t0 = 1000000;
    pong.t1 = 6000000000ull;
    pong.t2 = 6000000100ull;
    HandshakeMessage report;
    report.type = HandshakeType::Report;
    report.rtt = 40000;
    report.jitter = 5000;
    HandshakeMessage start;
    start.type = HandshakeType::Start;
    start.startTick = 7;
    start.startAtHost = 123456789;
    start.playerCount = 3;
    start.peers = {Address{kLoopbackHost, 4000}, Address{kLoopbackHost, 4001}, Address{kLoopbackHost, 4002}};
    // Written by hand from the layout (a 4-bit type, then each field in the order the header says, bits packed least significant first, a varint of 7 bits and a continuation bit) and packed by a second
    // implementation in Python, so a layout that the encoder and the decoder agree on and the wire does not would still fail.
    const Golden goldens[] = {
        {hello, "f1debc9a7856341200"},
        {welcome, "3205"},
        {reject, "13"},
        {ping, "044cd803"},
        {pong, "054cd803882fd86a418e2fd86a01"},
        {report, "068c2b807802"},
        {start, "7750a9f9ae33020000fe401f020000fe421f020000fe441f00"},
    };
    for (const Golden& g : goldens) {
        Bytes out;
        CHECK_MSG(EncodeHandshakeMessage(g.message, out), std::string("encodes: ") + g.bytes);
        CHECK_TEXT(hex(out), g.bytes);
        HandshakeMessage back;
        CHECK_MSG(DecodeHandshakeMessage(out.data(), out.size(), back) && back == g.message, std::string("decodes back: ") + g.bytes);
        // Every strict prefix is refused (a message ends where it said it did), and a byte more is refused.
        for (size_t n = 0; n < out.size(); ++n) {
            HandshakeMessage prefix;
            CHECK_MSG(!DecodeHandshakeMessage(out.data(), n, prefix), std::string("a prefix of ") + std::to_string(n) + " bytes of " + g.bytes + " is refused");
        }
        Bytes longer = out;
        longer.push_back(0);
        HandshakeMessage extra;
        CHECK_MSG(!DecodeHandshakeMessage(longer.data(), longer.size(), extra), std::string("a stray byte after ") + g.bytes + " is refused");
        // A flipped bit is refused, or is another message whose own encoding is the flipped bytes.
        for (size_t byte = 0; byte < out.size(); ++byte) {
            for (unsigned bit = 0; bit < 8; ++bit) {
                Bytes flipped = out;
                flipped[byte] ^= uint8_t(1u << bit);
                HandshakeMessage other;
                if (DecodeHandshakeMessage(flipped.data(), flipped.size(), other)) {
                    Bytes again;
                    CHECK(EncodeHandshakeMessage(other, again));
                    CHECK_MSG(again == flipped, "what decodes is the one encoding of what it says");
                }
            }
        }
    }
    // What cannot be said and what is not a message.
    Bytes out{1};
    HandshakeMessage m = welcome;
    m.slot = 16;
    CHECK_MSG(!EncodeHandshakeMessage(m, out) && out.empty(), "a slot of 16");
    m = welcome;
    m.playerCount = 17;
    CHECK(!EncodeHandshakeMessage(m, out));
    m.playerCount = 1;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a game of one player");
    m = welcome;
    m.slot = 5;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a slot that is not below the count");
    m = pong;
    m.t0 = NetClock::kMaxMicros;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a Pong whose t0 is not a time");
    m = pong;
    m.t1 = NetClock::kMaxMicros;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a Pong whose t1 is not a time");
    m = pong;
    m.t2 = NetClock::kMaxMicros;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a Pong whose t2 is not a time");
    m = report;
    m.rtt = NetClock::kMaxMicros;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a Report whose round trip is not a time");
    m = report;
    m.jitter = NetClock::kMaxMicros;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a Report whose jitter is not a time");
    m = start;
    m.startAtHost = NetClock::kMaxMicros;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a Start whose instant is not a time");
    m = ping;
    m.t0 = NetClock::kMaxMicros;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a time that is not a time");
    m.t0 = NetClock::kMaxMicros - 1;
    CHECK(EncodeHandshakeMessage(m, out));
    m = start;
    m.peers.pop_back();
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a table that is not playerCount long");
    m = start;
    m.startTick = kMaxReliableNumber;
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a start tick of 2^62");
    m = reject;
    m.reason = static_cast<RejectReason>(0);
    CHECK_MSG(!EncodeHandshakeMessage(m, out), "a reason of 0");
    m = hello;
    m.type = static_cast<HandshakeType>(0);
    CHECK(!EncodeHandshakeMessage(m, out));
    m.type = static_cast<HandshakeType>(8);
    CHECK(!EncodeHandshakeMessage(m, out));
    // The same ranges on the way IN (a time past 2^60 is not a time; a tick past 2^62, a player count out of 2 to 16, a slot that is not a joiner's), from bytes written by hand with the bit stream.
    auto raw = [](unsigned type, std::initializer_list<uint64_t> varints, unsigned extraBits = 0, uint64_t extra = 0) {
        BitWriter w(255);
        w.WriteBits(type, 4);
        for (uint64_t v : varints) w.WriteVarUint(v);
        if (extraBits != 0) w.WriteBits(extra, extraBits);
        return w.Bytes();
    };
    const uint64_t kTime = NetClock::kMaxMicros;
    HandshakeMessage back;
    back.type = HandshakeType::Report;
    back.rtt = 5;
    CHECK_MSG(DecodeHandshakeMessage(raw(4, {kTime - 1}).data(), raw(4, {kTime - 1}).size(), back) && back.t0 == kTime - 1, "a Ping at the last time there is reads");
    CHECK_MSG(!DecodeHandshakeMessage(raw(4, {kTime}).data(), raw(4, {kTime}).size(), back) && back == HandshakeMessage{}, "a Ping at 2^60 is refused, and the output a caller handed in is emptied");
    CHECK_MSG(DecodeHandshakeMessage(raw(5, {1, 2, 3}).data(), raw(5, {1, 2, 3}).size(), back), "a Pong of small times reads");
    CHECK(!DecodeHandshakeMessage(raw(5, {kTime, 2, 3}).data(), raw(5, {kTime, 2, 3}).size(), back));
    CHECK(!DecodeHandshakeMessage(raw(5, {1, kTime, 3}).data(), raw(5, {1, kTime, 3}).size(), back));
    CHECK_MSG(!DecodeHandshakeMessage(raw(5, {1, 2, kTime}).data(), raw(5, {1, 2, kTime}).size(), back), "each of a Pong's three times is checked");
    CHECK(DecodeHandshakeMessage(raw(6, {1, 2}).data(), raw(6, {1, 2}).size(), back));
    CHECK(!DecodeHandshakeMessage(raw(6, {kTime, 2}).data(), raw(6, {kTime, 2}).size(), back));
    CHECK_MSG(!DecodeHandshakeMessage(raw(6, {1, kTime}).data(), raw(6, {1, kTime}).size(), back), "and a Report's two");
    for (unsigned count : {0u, 1u, 17u, 31u}) {
        const Bytes body = raw(7, {7, 8}, 5, count);
        CHECK_MSG(!DecodeHandshakeMessage(body.data(), body.size(), back), "a Start for " + std::to_string(count) + " players is refused");
    }
    {
        BitWriter good(255);
        good.WriteBits(7, 4);
        good.WriteVarUint(7);
        good.WriteVarUint(8);
        good.WriteBits(2, 5);
        for (int i = 0; i < 2; ++i) {
            good.WriteBits(kLoopbackHost, 32);
            good.WriteBits(4000 + i, 16);
        }
        CHECK_MSG(DecodeHandshakeMessage(good.Bytes().data(), good.Bytes().size(), back) && back.peers.size() == 2, "a Start for two players with two addresses reads");
        BitWriter badTick(255);
        badTick.WriteBits(7, 4);
        badTick.WriteVarUint(kMaxReliableNumber);
        badTick.WriteVarUint(8);
        badTick.WriteBits(2, 5);
        for (int i = 0; i < 2; ++i) {
            badTick.WriteBits(kLoopbackHost, 32);
            badTick.WriteBits(4000 + i, 16);
        }
        CHECK_MSG(!DecodeHandshakeMessage(badTick.Bytes().data(), badTick.Bytes().size(), back), "a start tick of 2^62");
        BitWriter badAt(255);
        badAt.WriteBits(7, 4);
        badAt.WriteVarUint(7);
        badAt.WriteVarUint(kTime);
        badAt.WriteBits(2, 5);
        for (int i = 0; i < 2; ++i) {
            badAt.WriteBits(kLoopbackHost, 32);
            badAt.WriteBits(4000 + i, 16);
        }
        CHECK_MSG(!DecodeHandshakeMessage(badAt.Bytes().data(), badAt.Bytes().size(), back), "a start instant of 2^60");
    }
    for (unsigned slot : {0u, 2u, 3u, 15u}) {   // a Welcome of a game of two: only slot 1 is a joiner's
        BitWriter w(255);
        w.WriteBits(2, 4);
        w.WriteBits(slot, 4);
        w.WriteBits(2, 5);
        CHECK_MSG(!DecodeHandshakeMessage(w.Bytes().data(), w.Bytes().size(), back), "a Welcome with slot " + std::to_string(slot) + " in a game of two is refused");
    }
    CHECK(!DecodeHandshakeMessage(nullptr, 3, back));
    CHECK(!DecodeHandshakeMessage(out.data(), 0, back));
    const Bytes unknownType{0x08};
    CHECK_MSG(!DecodeHandshakeMessage(unknownType.data(), unknownType.size(), back), "a type of 8");
    const Bytes zeroType{0x00, 0x00};
    CHECK(!DecodeHandshakeMessage(zeroType.data(), zeroType.size(), back));
    const Bytes padded{0x04, 0x4c, 0xd8, 0x13};   // the Ping of the golden above with a bit set in the padding nibble of its last byte: not the one encoding
    CHECK(!DecodeHandshakeMessage(padded.data(), padded.size(), back));
    const Bytes unpadded{0x04, 0x4c, 0xd8, 0x03};
    CHECK_MSG(DecodeHandshakeMessage(unpadded.data(), unpadded.size(), back) && back.t0 == 1000000, "and the golden itself reads");
    const Bytes overlong{0x04, 0x08, 0x00};   // type 4, then a varint of 0 written as 0x80 0x00: two groups where one would do
    CHECK_MSG(!DecodeHandshakeMessage(overlong.data(), overlong.size(), back), "a varint that is not the shortest form");
}

// The two players agree, on every preset, on who is who, what the table is, the tick and the instant, with the second machine's clock six hours ahead of the first's.
void testTwoPlayersAgreeOnSlotsTheTableTheTickAndTheInstantOnEveryPreset() {
    for (const std::string& preset : LinkProfile::PresetNames()) {
        HandshakeRig rig(preset, 2, {0, kSixHours});
        HandshakeConfig host = hostConfig(2, 0xABCDEF0123456789ull, 17);
        host.marginMicros = 30000;
        rig.startHost(host);
        HandshakeClient& client = rig.addClient(1, hostConfig(2, 0xABCDEF0123456789ull));
        const bool finished = rig.runUntil([&] { return rig.done(); }, 120000000);
        CHECK_MSG(finished, preset + ": the handshake is Done on both sides within 120 s of virtual time: host " + rig.host->Failure() + " / client " + client.Failure());
        if (!finished) continue;
        const HandshakeResult& h = rig.host->Result();
        const HandshakeResult& c = client.Result();
        CHECK_MSG(h.slot == 0 && c.slot == 1 && h.playerCount == 2 && c.playerCount == 2, preset + ": slots 0 and 1 of 2");
        CHECK_MSG(h.startTick == 17 && c.startTick == 17, preset + ": the start tick is the host's");
        CHECK_MSG(h.worldHash == 0xABCDEF0123456789ull && c.worldHash == h.worldHash, preset + ": the world both loaded");
        CHECK_MSG(h.peers.size() == 2 && h.peers == c.peers, preset + ": one table");
        CHECK_MSG(h.peers.size() == 2 && h.peers[0] == rig.ends[0]->LocalAddress() && h.peers[1] == rig.ends[1]->LocalAddress(), preset + ": the table is the endpoints' addresses by slot");
        // The host's start is PlanStart of its clock when it decided, the slowest joiner's one-way time, the jitter and the margin: exactly.
        CHECK_MSG(h.startAtMicros == h.decidedAtMicros + h.rttMicros / 2 + h.jitterMicros + 30000, preset + ": the host begins at PlanStart's instant");
        CHECK_MSG(h.hostOffsetMicros == 0, preset + ": the host's own offset to itself is nothing");
        CHECK_MSG(c.decidedAtMicros >= kSixHours && c.decidedAtMicros < kSixHours + 120000000, preset + ": the joiner's Start arrived on its own clock, six hours in: " + std::to_string(c.decidedAtMicros));
        // The joiner's instant is the host's on the joiner's clock, to within the estimate's error, which is under the round trip it measured (the two machines' clocks are six hours apart).
        const int64_t wanted = static_cast<int64_t>(h.startAtMicros + kSixHours);
        const int64_t error = static_cast<int64_t>(c.startAtMicros) - wanted;
        CHECK_MSG((error < 0 ? -error : error) <= static_cast<int64_t>(c.rttMicros) + 1, preset + ": the joiner begins within its round trip of the host: error " + std::to_string(error) + " us, rtt " + std::to_string(c.rttMicros));
        CHECK_MSG(c.hostOffsetMicros < 0 && -c.hostOffsetMicros >= int64_t(kSixHours) - int64_t(c.rttMicros) - 1 && -c.hostOffsetMicros <= int64_t(kSixHours) + int64_t(c.rttMicros) + 1,
                  preset + ": the host's clock is six hours behind the joiner's, as estimated: " + std::to_string(c.hostOffsetMicros));
        LinkProfile profile;
        LinkProfile::Named(preset, profile);
        CHECK_MSG(c.rttMicros >= 2 * profile.latencyMicros, preset + ": no round trip is shorter than two one-way latencies");
        CHECK_MSG(client.Clock().Samples() > 0 && client.Clock().Accepted() == 8, preset + ": eight clock samples were taken and accepted: " + std::to_string(client.Clock().Accepted()));
    }
}

void testAHostOfAnImpossibleSizeIsFailedFromTheStartAndAnswersNobody() {
    for (unsigned players : {0u, 1u, 17u, 40u}) {
        HandshakeRig rig("perfect", 2);
        HandshakeConfig c = hostConfig(0, 1);
        c.playerCount = static_cast<uint8_t>(players);
        rig.startHost(c);
        CHECK_MSG(rig.host->State() == HandshakeState::Failed && contains(rig.host->Failure(), "playerCount"), "a host of " + std::to_string(players) + " players is Failed at once, saying why: '" + rig.host->Failure() + "'");
        HandshakeClient& client = rig.addClient(1, hostConfig(2, 1));
        for (int i = 0; i < 300; ++i) rig.step();
        CHECK_MSG(client.State() == HandshakeState::Running && rig.host->Joined() == 0, "and it answers no joiner");
    }
}

void testAHandshakeOnALanIsDoneInAboutFortyMillisecondsOfVirtualTimeAndIgnoresNothing() {
    // Exact in virtual time, so a bound is a statement and not a guess: eight ping rounds of about 3 ms each, a report, the start and its ack. The host reads the joiner's FIRST packet (the Hello
    // does not wait for a repeat of 100 ms), reads the datagrams of a joiner it knows through that joiner's channel, and ignores nothing on a clean link.
    HandshakeRig rig("lan", 2);
    HandshakeConfig host = hostConfig(2, 0x99);
    host.protocolId = 0x12345678u;   // a game's own id, on both sides: the channels the host makes for its joiners use it too
    host.resendMicros = 50000;
    rig.startHost(host);
    HandshakeConfig joiner = hostConfig(2, 0x99);
    joiner.protocolId = 0x12345678u;
    rig.addClient(1, joiner);
    const bool finished = rig.runUntil([&] { return rig.done(); }, 5000000);
    CHECK_MSG(finished, "Done with a protocol id of the game's own: " + rig.host->Failure());
    CHECK_MSG(rig.time.NowMicros() < 90000, "within 90 ms of virtual time: " + std::to_string(rig.time.NowMicros()) + " us");
    CHECK_MSG(rig.host->Ignored() == 0, "the host ignored nothing on a clean link: " + std::to_string(rig.host->Ignored()));
}

void testAHostThatIsHandedGarbageAndOutOfOrderMessagesByAJoinerIgnoresThemExactly() {
    // A scripted joiner: a channel of its own to the host, and the messages it chooses. The host counts what it cannot read, answers a Ping only after a Hello, welcomes once, and takes a joiner's FIRST report.
    HandshakeRig rig("perfect", 2);
    rig.startHost(hostConfig(2, 0x55));
    ReliableConfig rc;
    rc.peer = rig.ends[0]->LocalAddress();
    ReliableChannel joiner(rig.time, rc);
    auto say = [&](const HandshakeMessage& m) {
        Bytes bytes;
        CHECK(EncodeHandshakeMessage(m, bytes));
        CHECK(joiner.Send(bytes));
    };
    auto hello = [&](uint64_t world) {
        HandshakeMessage m;
        m.type = HandshakeType::Hello;
        m.worldHash = world;
        return m;
    };
    auto ping = [&](uint64_t t0) {
        HandshakeMessage m;
        m.type = HandshakeType::Ping;
        m.t0 = t0;
        return m;
    };
    auto report = [&](uint64_t rtt, uint64_t jitter) {
        HandshakeMessage m;
        m.type = HandshakeType::Report;
        m.rtt = rtt;
        m.jitter = jitter;
        return m;
    };
    say(hello(0x55));                        // the first message of a channel is a Hello (a first message that is not one begins nothing, and takes no slot: see testAStrangerWhoseFirstMessageIsNotAHello...)
    CHECK(joiner.Send(Bytes{0xFF, 0xFF}));   // a message that is not a handshake message at all
    say(hello(0x55));                        // a second Hello: no second Welcome
    say(ping(22));                           // a Pong
    say(report(1000, 7));                    // the first report
    say(report(999999, 999));                // and a second one, which changes nothing
    {
        HandshakeMessage welcomeFromAJoiner;   // a message only a host sends
        welcomeFromAJoiner.type = HandshakeType::Welcome;
        welcomeFromAJoiner.slot = 1;
        welcomeFromAJoiner.playerCount = 2;
        say(welcomeFromAJoiner);
    }
    std::vector<HandshakeMessage> heard;
    for (int ms = 0; ms < 300; ++ms) {
        rig.time.Advance(1000);
        rig.links[0]->Pump();
        rig.host->Step();
        Datagram d;
        while (rig.links[1]->Receive(d)) joiner.Accept(d);
        joiner.Pump(*rig.links[1]);
        Bytes bytes;
        while (joiner.Receive(bytes)) {
            HandshakeMessage m;
            if (DecodeHandshakeMessage(bytes.data(), bytes.size(), m)) heard.push_back(m);
        }
    }
    size_t welcomes = 0, pongs = 0, starts = 0;
    uint64_t pongOf = 0;
    for (const HandshakeMessage& m : heard) {
        if (m.type == HandshakeType::Welcome) ++welcomes;
        if (m.type == HandshakeType::Pong) {
            ++pongs;
            pongOf = m.t0;
        }
        if (m.type == HandshakeType::Start) ++starts;
    }
    CHECK_MSG(welcomes == 1, "one Welcome, however many Hellos: " + std::to_string(welcomes));
    CHECK_MSG(pongs == 1 && pongOf == 22, "one Pong, for the Ping that came after the Hello (the one before it got none): " + std::to_string(pongs));
    CHECK_MSG(starts == 1, "and the start: " + std::to_string(starts));
    CHECK_MSG(rig.host->Result().peers.size() == 2 && rig.host->Result().peers[1] == rig.ends[1]->LocalAddress(), "and the joiner is still slot 1 in the table after its second Hello");
    CHECK_MSG(rig.host->Ignored() == 2, "the host counted the message it could not read and the one only a host sends, and nothing else: " + std::to_string(rig.host->Ignored()));
    CHECK_MSG(rig.host->Result().rttMicros == 1000 && rig.host->Result().jitterMicros == 7, "and planned the start from the joiner's first report, not the early one or the repeat: " + std::to_string(rig.host->Result().rttMicros) +
                                                                                              " and " + std::to_string(rig.host->Result().jitterMicros));
}

void testThreePlayersAreSlottedInTheOrderTheirHellosArriveAndShareOneTable() {
    HandshakeRig rig("lan", 3, {0, kSixHours, 2 * kSixHours});
    {
        // The second joiner's uplink is a mobile link: its round trip is far longer than the first's, so "the slowest joiner's" is a different number from "the fastest's".
        LinkProfile mobile;
        LinkProfile::Named("mobile", mobile);
        rig.links[2]->SetProfile(mobile);
    }
    rig.startHost(hostConfig(3, 0x77, 100));
    HandshakeClient& first = rig.addClient(1, hostConfig(3, 0x77));
    for (int i = 0; i < 20; ++i) rig.step();   // the first joiner's Hello is a long way ahead of the second's
    HandshakeClient& second = rig.addClient(2, hostConfig(3, 0x77));
    const bool finished = rig.runUntil([&] { return rig.done(); }, 60000000);
    CHECK_MSG(finished, "three players are Done within 60 s");
    if (!finished) return;
    CHECK_MSG(first.Result().slot == 1 && second.Result().slot == 2 && rig.host->Result().slot == 0, "slots in the order the Hellos arrived");
    CHECK(first.Result().peers == rig.host->Result().peers && second.Result().peers == rig.host->Result().peers);
    CHECK(rig.host->Result().peers.size() == 3);
    CHECK(rig.host->Result().peers[1] == rig.ends[1]->LocalAddress() && rig.host->Result().peers[2] == rig.ends[2]->LocalAddress());
    CHECK(first.Result().startTick == 100 && second.Result().startTick == 100 && first.Result().playerCount == 3);
    // The slowest joiner's numbers are what the host planned with.
    CHECK_MSG(second.Result().rttMicros > 2 * first.Result().rttMicros, "the two joiners' round trips differ a good deal: " + std::to_string(first.Result().rttMicros) + " and " + std::to_string(second.Result().rttMicros));
    CHECK_MSG(rig.host->Result().rttMicros == std::max(first.Result().rttMicros, second.Result().rttMicros), "the host's round trip is the slowest joiner's");
    CHECK_MSG(rig.host->Result().jitterMicros == std::max(first.Result().jitterMicros, second.Result().jitterMicros), "and its jitter is the largest");
    CHECK(rig.host->Joined() == 2);
    // Each joiner's instant is the host's on its own clock.
    const int64_t e1 = int64_t(first.Result().startAtMicros) - int64_t(rig.host->Result().startAtMicros + kSixHours);
    const int64_t e2 = int64_t(second.Result().startAtMicros) - int64_t(rig.host->Result().startAtMicros + 2 * kSixHours);
    CHECK_MSG((e1 < 0 ? -e1 : e1) <= int64_t(first.Result().rttMicros) + 1 && (e2 < 0 ? -e2 : e2) <= int64_t(second.Result().rttMicros) + 1, "each begins within its own round trip of the host");
}

// A transport that says it is bound to every interface (host 0), as a socket opened on 0.0.0.0 does, whatever the one it wraps says.
class AnyInterface final : public Transport {
public:
    explicit AnyInterface(Transport& inner) : m_inner(inner) {}
    Address LocalAddress() const override { return Address{0, m_inner.LocalAddress().port}; }
    bool Send(const Address& to, const uint8_t* data, size_t size) override { return m_inner.Send(to, data, size); }
    bool Receive(Datagram& out) override { return m_inner.Receive(out); }
    const TransportCounters& Counters() const override { return m_inner.Counters(); }

private:
    Transport& m_inner;
};

void testAHostBoundToEveryInterfaceIsTheAddressTheJoinerDialedInTheTable() {
    HandshakeRig rig("lan", 2);
    AnyInterface any(*rig.links[0]);
    rig.host = std::make_unique<HandshakeHost>(any, *rig.clocks[0], hostConfig(2, 0x42));
    HandshakeClient& client = rig.addClient(1, hostConfig(2, 0x42));
    const bool finished = rig.runUntil([&] { return rig.done(); }, 30000000);
    CHECK_MSG(finished, "Done on both sides");
    if (!finished) return;
    CHECK_MSG(rig.host->Result().peers[0] == (Address{0, rig.ends[0]->LocalAddress().port}), "the host's own table entry is what it says it is bound to: 0.0.0.0 and its port");
    CHECK_MSG(client.Result().peers[0] == rig.ends[0]->LocalAddress(), "and the joiner's is the address it DIALED, which is the one that reaches the host");
    CHECK(client.Result().peers[1] == rig.ends[1]->LocalAddress());
}

void testPingRoundsAreClampedToOneAndThirtyTwo() {
    for (const auto& [asked, taken] : std::vector<std::pair<uint32_t, uint64_t>>{{0, 1}, {1, 1}, {5, 5}, {32, 32}, {33, 32}, {100, 32}}) {
        HandshakeRig rig("perfect", 2);
        rig.startHost(hostConfig(2, 3));
        HandshakeConfig c = hostConfig(2, 3);
        c.pingRounds = asked;
        HandshakeClient& client = rig.addClient(1, c);
        CHECK(rig.runUntil([&] { return rig.done(); }, 60000000));
        CHECK_MSG(client.Clock().Accepted() + client.Clock().Refused() == taken, std::to_string(asked) + " ping rounds asked: " + std::to_string(taken) + " samples taken, got " + std::to_string(client.Clock().Accepted() + client.Clock().Refused()));
    }
}

void testAStartThatCannotBeSaidFailsTheHostWithASentence() {
    HandshakeRig rig("perfect", 2);
    HandshakeConfig host = hostConfig(2, 3);
    host.startTick = kMaxReliableNumber;   // a tick the packet cannot say
    rig.startHost(host);
    HandshakeClient& client = rig.addClient(1, hostConfig(2, 3));
    const bool failed = rig.runUntil([&] { return rig.host->State() == HandshakeState::Failed; }, 30000000);
    CHECK_MSG(failed && contains(rig.host->Failure(), "start could not be said"), "the host fails with the sentence: '" + rig.host->Failure() + "'");
    CHECK_MSG(client.State() == HandshakeState::Running, "and the joiner was never told a start");
    CHECK_MSG(client.Channel().Counters().messagesDelivered == 9, "nothing at all was sent to it after its last Pong (a Welcome and eight Pongs, and not an empty message): " + std::to_string(client.Channel().Counters().messagesDelivered));
}

void testAScriptedHostThatSendsWhatItShouldNotIsIgnoredOrRefusedByTheJoiner() {
    // A second Welcome does not start the clock samples again; a Start before the joiner has reported is not taken; a Start that disagrees with the Welcome about how many play fails the joiner by name.
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& hostEnd = net.Open();
    LoopbackTransport& clientEnd = net.Open();
    ReliableConfig rc;
    rc.peer = clientEnd.LocalAddress();
    ReliableChannel host(time, rc);
    HandshakeConfig config = hostConfig(2, 5);
    config.pingRounds = 1;
    HandshakeClient client(clientEnd, time, hostEnd.LocalAddress(), config);
    auto say = [&](const HandshakeMessage& m) {
        Bytes bytes;
        CHECK(EncodeHandshakeMessage(m, bytes));
        CHECK(host.Send(bytes));
    };
    auto start = [&](uint8_t players) {
        HandshakeMessage m;
        m.type = HandshakeType::Start;
        m.startTick = 3;
        m.startAtHost = 1000000;
        m.playerCount = players;
        for (uint8_t i = 0; i < players; ++i) m.peers.push_back(Address{kLoopbackHost, uint16_t(5000 + i)});
        return m;
    };
    int pings = 0;
    bool stateAtReportWasRunning = false, sawReport = false;
    for (int ms = 0; ms < 100; ++ms) {
        time.Advance(1000);
        Datagram d;
        while (hostEnd.Receive(d)) host.Accept(d);
        Bytes message;
        while (host.Receive(message)) {
            HandshakeMessage m;
            if (!DecodeHandshakeMessage(message.data(), message.size(), m)) continue;
            if (m.type == HandshakeType::Hello) {
                HandshakeMessage welcome;
                welcome.type = HandshakeType::Welcome;
                welcome.slot = 1;
                welcome.playerCount = 2;
                say(welcome);
                say(welcome);        // a second Welcome
                say(start(2));       // and a Start before the joiner has taken a sample or reported
            } else if (m.type == HandshakeType::Ping) {
                ++pings;
                HandshakeMessage pong;
                pong.type = HandshakeType::Pong;
                pong.t0 = m.t0;
                pong.t1 = time.NowMicros();
                pong.t2 = time.NowMicros();
                say(pong);
            } else if (m.type == HandshakeType::Report) {
                sawReport = true;
                stateAtReportWasRunning = client.State() == HandshakeState::Running;
                say(start(3));       // a Start for three players, when the Welcome said two
            }
        }
        host.Pump(hostEnd);
        client.Step();
    }
    CHECK_MSG(pings == 1, "one Ping, however many Welcomes: " + std::to_string(pings));
    CHECK_MSG(sawReport && stateAtReportWasRunning, "the early Start did not finish the joiner: it was still Running when it reported");
    CHECK_MSG(client.State() == HandshakeState::Failed && contains(client.Failure(), "does not match"), "and a Start for another number of players fails it: '" + client.Failure() + "'");
}

void testAWorldThatDiffersIsRejectedTakesNoSlotAndLeavesTheHostRunning() {
    HandshakeRig rig("lan", 3);
    rig.startHost(hostConfig(2, 0x1111));
    HandshakeClient& bad = rig.addClient(1, hostConfig(2, 0x2222));
    const bool refused = rig.runUntil([&] { return bad.State() != HandshakeState::Running; }, 30000000);
    CHECK_MSG(refused && bad.State() == HandshakeState::Failed, "the joiner with another world ends Failed");
    CHECK_MSG(contains(bad.Failure(), "world"), "and the sentence names the world: '" + bad.Failure() + "'");
    CHECK_MSG(rig.host->State() == HandshakeState::Running && rig.host->Rejected() == 1 && rig.host->Joined() == 0, "the host is still waiting, with one turned away and nobody joined");
    HandshakeClient& good = rig.addClient(2, hostConfig(2, 0x1111));
    const bool finished = rig.runUntil([&] { return good.State() == HandshakeState::Done && rig.host->State() == HandshakeState::Done; }, 60000000);
    CHECK_MSG(finished, "a joiner with the right world is welcomed after it and the host is Done");
    CHECK_MSG(good.Result().slot == 1, "and takes slot 1: the rejected one took none");
    CHECK(rig.host->Result().peers.size() == 2 && rig.host->Result().peers[1] == rig.ends[2]->LocalAddress());
}

void testNobodyAnsweringEndsInAFailureWithASentenceAtTheTimeoutAndNeverEarlier() {
    // A joiner told an address that nobody holds.
    {
        HandshakeRig rig("perfect", 2);
        HandshakeConfig c = hostConfig(2, 1);
        c.timeoutMicros = 2000000;
        const Address nowhere{kLoopbackHost, 9};
        HandshakeClient& client = rig.addClient(1, c, &nowhere);
        uint64_t failedAt = 0;
        for (int ms = 0; ms < 2100 && failedAt == 0; ++ms) {
            rig.step();
            if (client.State() == HandshakeState::Failed) failedAt = rig.time.NowMicros();
            else CHECK_MSG(client.State() == HandshakeState::Running, "Running until the end");
        }
        CHECK_MSG(failedAt != 0, "the joiner gives up");
        CHECK_MSG(failedAt >= 2000000, "and not before its timeout: failed at " + std::to_string(failedAt) + " us");
        CHECK_MSG(failedAt <= 2010000, "and at it, not after: failed at " + std::to_string(failedAt) + " us");
        CHECK_MSG(contains(client.Failure(), "host"), "the sentence names the host: '" + client.Failure() + "'");
        CHECK(client.Result().playerCount == 0 && client.Result().peers.empty());
        const uint64_t sentWhenFailed = client.Channel().Counters().packetsSent;
        for (int i = 0; i < 100; ++i) rig.step();
        CHECK_MSG(client.State() == HandshakeState::Failed, "and stays failed");
        CHECK_MSG(client.Channel().Counters().packetsSent == sentWhenFailed, "and sends nothing more");
    }
    // A host that nobody joins.
    {
        HandshakeRig rig("perfect", 2);
        HandshakeConfig c = hostConfig(3, 1);
        c.timeoutMicros = 1500000;
        rig.startHost(c);
        uint64_t failedAt = 0;
        for (int ms = 0; ms < 1600 && failedAt == 0; ++ms) {
            rig.step();
            if (rig.host->State() == HandshakeState::Failed) failedAt = rig.time.NowMicros();
        }
        CHECK_MSG(failedAt == 1501000, "the host gives up at its timeout counted from its first step (1,000 us in), exactly: " + std::to_string(failedAt) + " us");
        CHECK_MSG(contains(rig.host->Failure(), "joiner") && contains(rig.host->Failure(), "0 of 2"), "and says how many joined: '" + rig.host->Failure() + "'");
    }
}

void testAJoinerThatGoesSilentEndsTheHostsHandshakeInFailureWithASentence() {
    // Silent after the host has chosen the start: only the channel's own give-up can end this, since the handshake's wait for joiners is over. The joiner that never acknowledges Start is named.
    {
        HandshakeRig rig("lan", 2);
        HandshakeConfig c = hostConfig(2, 5);
        c.timeoutMicros = 3000000;
        rig.startHost(c);
        HandshakeClient& client = rig.addClient(1, hostConfig(2, 5));
        CHECK(rig.runUntil([&] { return rig.host->Result().peers.size() == 2; }, 30000000));
        rig.active[0] = false;   // the joiner is gone: it is never stepped again, so nothing it was sent is ever acknowledged
        const uint64_t silentSince = rig.time.NowMicros();
        uint64_t failedAt = 0;
        for (int ms = 0; ms < 4000 && failedAt == 0; ++ms) {
            rig.step();
            if (rig.host->State() == HandshakeState::Failed) failedAt = rig.time.NowMicros();
        }
        CHECK_MSG(failedAt != 0, "the host gives up");
        CHECK_MSG(failedAt - silentSince >= 2900000 && failedAt - silentSince <= 3100000, "about its timeout after the last ack, not before: " + std::to_string(failedAt - silentSince) + " us");
        CHECK_MSG(contains(rig.host->Failure(), "joiner 1") && contains(rig.host->Failure(), "not answering"), "and names the joiner: '" + rig.host->Failure() + "'");
        CHECK(client.State() == HandshakeState::Running);
    }
    // Silent before it reported: the wait for joiners runs out, and says how many reported.
    {
        HandshakeRig rig("lan", 2);
        HandshakeConfig c = hostConfig(2, 5);
        c.timeoutMicros = 3000000;
        rig.startHost(c);
        rig.addClient(1, hostConfig(2, 5));
        for (int ms = 0; ms < 3; ++ms) rig.step();
        rig.active[0] = false;
        uint64_t failedAt = 0;
        for (int ms = 0; ms < 4000 && failedAt == 0; ++ms) {
            rig.step();
            if (rig.host->State() == HandshakeState::Failed) failedAt = rig.time.NowMicros();
        }
        CHECK_MSG(failedAt >= 3000000 && failedAt <= 3050000, "the host gives up at its timeout: " + std::to_string(failedAt) + " us");
        CHECK_MSG(contains(rig.host->Failure(), "of 1 joiners"), "and says how many reported: '" + rig.host->Failure() + "'");
    }
}

void testAFullGameAndAnotherProtocolAreNotAnsweredAndHarmNothing() {
    HandshakeRig rig("lan", 4);
    rig.startHost(hostConfig(2, 9));
    HandshakeConfig otherGame = hostConfig(2, 9);
    otherGame.protocolId = kDefaultProtocolId + 1;
    otherGame.timeoutMicros = 1000000;
    HandshakeClient& stranger = rig.addClient(3, otherGame);
    HandshakeClient& joiner = rig.addClient(1, hostConfig(2, 9));
    const bool done = rig.runUntil([&] { return joiner.State() == HandshakeState::Done && rig.host->State() == HandshakeState::Done; }, 30000000);
    CHECK_MSG(done, "a joiner of the right game is Done whatever the stranger does");
    CHECK_MSG(stranger.State() == HandshakeState::Running, "the joiner of another game has had no answer yet");
    rig.runUntil([&] { return stranger.State() != HandshakeState::Running; }, rig.time.NowMicros() + 5000000);
    CHECK_MSG(stranger.State() == HandshakeState::Failed, "the joiner of another game is not answered and ends Failed at its own timeout: '" + stranger.Failure() + "'");
    CHECK_MSG(rig.host->Ignored() > 0, "the host counted what it could not read");
    // A late joiner to a game that is full is not answered either.
    HandshakeConfig late = hostConfig(2, 9);
    late.timeoutMicros = 1000000;
    HandshakeClient& third = rig.addClient(2, late);
    const bool timedOut = rig.runUntil([&] { return third.State() != HandshakeState::Running; }, rig.time.NowMicros() + 5000000);
    CHECK_MSG(timedOut && third.State() == HandshakeState::Failed, "a joiner to a full game ends Failed by its timeout");
    CHECK_MSG(rig.host->State() == HandshakeState::Done && rig.host->Result().peers.size() == 2, "and the host's Done game is as it was");
}

void testAWelcomedJoinerThatNeverGetsStartEndsAtItsOwnTimeout() {
    // Three players and one joiner: the host welcomes it, takes its report and waits for a second joiner that never comes. The joiner's channel is acknowledged all the while, so only the handshake's own
    // wait can end it, and it ends at exactly its timeout, with the sentence that says what it was waiting for.
    HandshakeRig rig("perfect", 2);
    HandshakeConfig host = hostConfig(3, 7);
    host.timeoutMicros = 60000000;
    rig.startHost(host);
    HandshakeConfig c = hostConfig(3, 7);
    c.timeoutMicros = 1500000;
    HandshakeClient& client = rig.addClient(1, c);
    uint64_t firstStep = 0, failedAt = 0;
    for (int ms = 0; ms < 1700 && failedAt == 0; ++ms) {
        rig.step();
        if (firstStep == 0) firstStep = rig.time.NowMicros();
        if (client.State() == HandshakeState::Failed) failedAt = rig.time.NowMicros();
    }
    CHECK_MSG(failedAt != 0, "the joiner gives up");
    CHECK_MSG(failedAt - firstStep == 1500000, "exactly its timeout after its first step: " + std::to_string(failedAt - firstStep) + " us");
    CHECK_MSG(contains(client.Failure(), "no Start"), "and says it had no Start: '" + client.Failure() + "'");
    CHECK_MSG(rig.host->State() == HandshakeState::Running && rig.host->Joined() == 1, "the host is still waiting for its other joiner");
}

void testAPongThatIsNotForThePingThatIsOutIsIgnored() {
    // A scripted host: it welcomes the joiner and answers its ping with a Pong for ANOTHER t0 first. The joiner takes no sample from it, and takes the right one when it comes.
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& hostEnd = net.Open();
    LoopbackTransport& clientEnd = net.Open();
    ReliableConfig rc;
    rc.peer = clientEnd.LocalAddress();
    ReliableChannel host(time, rc);
    HandshakeConfig config = hostConfig(2, 5);
    config.pingRounds = 1;
    HandshakeClient client(clientEnd, time, hostEnd.LocalAddress(), config);
    auto say = [&](const HandshakeMessage& m) {
        Bytes bytes;
        CHECK(EncodeHandshakeMessage(m, bytes));
        CHECK(host.Send(bytes));
    };
    uint64_t pingT0 = 0;
    bool sentWrong = false, sentRight = false;
    for (int ms = 0; ms < 200; ++ms) {
        time.Advance(1000);
        Datagram d;
        while (hostEnd.Receive(d)) host.Accept(d);
        Bytes message;
        while (host.Receive(message)) {
            HandshakeMessage m;
            if (!DecodeHandshakeMessage(message.data(), message.size(), m)) continue;
            if (m.type == HandshakeType::Hello) {
                HandshakeMessage welcome;
                welcome.type = HandshakeType::Welcome;
                welcome.slot = 1;
                welcome.playerCount = 2;
                say(welcome);
            } else if (m.type == HandshakeType::Ping) {
                pingT0 = m.t0;
                HandshakeMessage wrong;
                wrong.type = HandshakeType::Pong;
                wrong.t0 = m.t0 + 1;
                wrong.t1 = time.NowMicros();
                wrong.t2 = time.NowMicros();
                say(wrong);
                sentWrong = true;
            }
        }
        host.Pump(hostEnd);
        client.Step();
        if (sentWrong && !sentRight && ms > 20) {
            CHECK_MSG(client.Clock().Accepted() == 0 && client.Clock().Refused() == 0, "a Pong for another t0 gave no sample, accepted or refused");
            HandshakeMessage right;
            right.type = HandshakeType::Pong;
            right.t0 = pingT0;
            right.t1 = time.NowMicros();
            right.t2 = time.NowMicros();
            say(right);
            sentRight = true;
        }
    }
    CHECK(sentWrong && sentRight);
    CHECK_MSG(client.Clock().Accepted() == 1, "and the right one gave one: " + std::to_string(client.Clock().Accepted()));
}

void testAPacketThatDoesNotBeginAtMessageZeroReservesNothing() {
    // The host has room for one joiner. A stranger's datagram that carries message number 5 (not a first message) must not take it.
    HandshakeRig rig("lan", 3);
    rig.startHost(hostConfig(2, 11));
    ReliablePacket stray;
    stray.ack = 0;
    stray.firstSeq = 5;
    stray.messages = {Bytes{1, 2, 3}};
    Bytes bytes;
    CHECK(EncodeReliablePacket(stray, kDefaultProtocolId, bytes));
    rig.ends[2]->Send(rig.ends[0]->LocalAddress(), bytes.data(), bytes.size());
    for (int i = 0; i < 5; ++i) rig.step();
    CHECK_MSG(rig.host->Ignored() >= 1, "the host counted it as not a beginning");
    HandshakeClient& real = rig.addClient(1, hostConfig(2, 11));
    const bool finished = rig.runUntil([&] { return rig.done(); }, 30000000);
    CHECK_MSG(finished && real.Result().slot == 1, "the one joiner that did begin is welcomed: the stranger took nothing");
}

// The review of round 3 found it: a stranger's packet that began at message 0 made a channel and took one of the game's places whatever its first message was, and a place that is never welcomed is
// never given back, so one 14-byte datagram of junk (sealed with the protocol id, which is public) left a game of two with no room for its real joiner. A channel now begins with a Hello.
void testAStrangerWhoseFirstMessageIsNotAHelloReservesNothing() {
    HandshakeRig rig("lan", 3);
    rig.startHost(hostConfig(2, 11));
    HandshakeMessage ping;
    ping.type = HandshakeType::Ping;
    ping.t0 = 1;
    HandshakeMessage report;
    report.type = HandshakeType::Report;
    report.rtt = 2;
    HandshakeMessage welcome;
    welcome.type = HandshakeType::Welcome;
    welcome.slot = 1;
    welcome.playerCount = 2;
    Bytes pingBytes, reportBytes, welcomeBytes;
    CHECK(EncodeHandshakeMessage(ping, pingBytes) && EncodeHandshakeMessage(report, reportBytes) && EncodeHandshakeMessage(welcome, welcomeBytes));
    const std::vector<Bytes> firsts = {Bytes{0xFF}, Bytes{}, pingBytes, reportBytes, welcomeBytes};
    for (const Bytes& first : firsts) {
        ReliablePacket stray;
        stray.ack = 0;
        stray.firstSeq = 0;
        stray.messages = {first};
        Bytes bytes;
        CHECK(EncodeReliablePacket(stray, kDefaultProtocolId, bytes));
        CHECK(rig.ends[2]->Send(rig.ends[0]->LocalAddress(), bytes.data(), bytes.size()));
    }
    for (int i = 0; i < 5; ++i) rig.step();
    CHECK_MSG(rig.host->Ignored() == firsts.size(), "the host counted each of them as not a beginning: " + std::to_string(rig.host->Ignored()));
    CHECK_MSG(rig.host->Joined() == 0 && rig.host->Rejected() == 0, "and welcomed and rejected nobody");
    HandshakeClient& real = rig.addClient(1, hostConfig(2, 11));
    const bool finished = rig.runUntil([&] { return rig.done(); }, 30000000);
    CHECK_MSG(finished && real.Result().slot == 1, "the one joiner that began with a Hello is welcomed: the strangers took nothing (" + rig.host->Failure() + ")");
}

// What a joiner that was turned away may and may not ask: its Hello made a channel, and the channel is answered with the Reject and with nothing else (a Ping is not given a Pong).
void testAJoinerThatWasRejectedIsNotGivenAPong() {
    HandshakeRig rig("perfect", 2);
    rig.startHost(hostConfig(2, 0x55));
    ReliableConfig rc;
    rc.peer = rig.ends[0]->LocalAddress();
    ReliableChannel joiner(rig.time, rc);
    for (const HandshakeType type : {HandshakeType::Hello, HandshakeType::Ping, HandshakeType::Report, HandshakeType::Hello}) {
        HandshakeMessage m;
        m.type = type;
        m.worldHash = 0x1234;   // another world than the host's
        m.t0 = 9;
        Bytes bytes;
        CHECK(EncodeHandshakeMessage(m, bytes));
        CHECK(joiner.Send(bytes));
    }
    std::vector<HandshakeMessage> heard;
    for (int ms = 0; ms < 300; ++ms) {
        rig.time.Advance(1000);
        for (auto& link : rig.links) link->Pump();
        rig.host->Step();
        Datagram d;
        while (rig.links[1]->Receive(d)) joiner.Accept(d);
        joiner.Pump(*rig.links[1]);
        Bytes bytes;
        while (joiner.Receive(bytes)) {
            HandshakeMessage m;
            if (DecodeHandshakeMessage(bytes.data(), bytes.size(), m)) heard.push_back(m);
        }
    }
    CHECK_MSG(heard.size() == 1 && heard[0].type == HandshakeType::Reject, "one Reject and nothing else: " + std::to_string(heard.size()) + " message(s)");
    CHECK_MSG(rig.host->Rejected() == 1 && rig.host->Joined() == 0 && rig.host->State() == HandshakeState::Running, "the host counted one rejection, welcomed nobody and is still waiting for a real joiner");
}

// The review of round 3 found it: a joiner that says Hello and 31 Pings and then reads nothing fills the host's window to it (the Welcome and 31 Pongs make 32), so the Start was refused by the
// channel, and the host marked it SENT all the same and was Done as soon as the joiner acknowledged what it did have. A host never runs on a Start that did not go out. With one Ping fewer the
// window has ONE place left and the Start takes it at once: the boundary is held from both sides.
void joinerThatReadsNothingFillsTheHostsWindow(uint64_t pings, bool startFitsAtOnce) {
    HandshakeRig rig("perfect", 2);
    rig.startHost(hostConfig(2, 0x77));
    ReliableConfig rc;
    rc.peer = rig.ends[0]->LocalAddress();
    ReliableChannel joiner(rig.time, rc);
    auto say = [&](const HandshakeMessage& m) {
        Bytes bytes;
        CHECK(EncodeHandshakeMessage(m, bytes));
        CHECK(joiner.Send(bytes));
    };
    const std::string what = std::to_string(pings) + " pings: ";
    HandshakeMessage hello;
    hello.type = HandshakeType::Hello;
    hello.worldHash = 0x77;
    say(hello);
    for (uint64_t i = 1; i <= pings; ++i) {
        HandshakeMessage ping;
        ping.type = HandshakeType::Ping;
        ping.t0 = i;
        say(ping);
    }
    CHECK_EQ(joiner.Unacked(), size_t(pings + 1));
    std::vector<HandshakeMessage> heard;
    bool listening = false;
    auto tick = [&] {
        rig.time.Advance(1000);
        for (auto& link : rig.links) link->Pump();
        rig.host->Step();
        Datagram d;
        while (rig.links[1]->Receive(d))
            if (listening) joiner.Accept(d);   // a joiner that is not reading takes nothing the host sends, and so acknowledges nothing
        joiner.Pump(*rig.links[1]);
        Bytes bytes;
        while (joiner.Receive(bytes)) {
            HandshakeMessage m;
            if (DecodeHandshakeMessage(bytes.data(), bytes.size(), m)) heard.push_back(m);
        }
    };
    for (int ms = 0; ms < 100; ++ms) tick();
    // The host's acknowledgment of all of them is made by hand, so that the joiner has room to say its Report; it still reads nothing the host sends.
    joiner.AcceptPacket(makePacket(pings + 1, 0, {}));
    CHECK_EQ(joiner.Unacked(), size_t(0));
    HandshakeMessage report;
    report.type = HandshakeType::Report;
    report.rtt = 1000;
    report.jitter = 5;
    say(report);
    for (int ms = 0; ms < 200; ++ms) tick();
    CHECK_MSG(rig.host->State() == HandshakeState::Running && rig.host->Failure().empty(), what + "the host has the Report and has not failed or finished (" + rig.host->Failure() + ")");
    if (startFitsAtOnce) CHECK_MSG(rig.host->Result().peers.size() == 2, what + "one place is left in the window and the Start took it, deaf joiner or not");
    else CHECK_MSG(rig.host->Result().peers.empty(), what + "no place is left and the host has decided nothing yet");
    listening = true;
    for (int ms = 0; ms < 600 && rig.host->State() == HandshakeState::Running; ++ms) tick();
    for (int ms = 0; ms < 100; ++ms) tick();
    size_t welcomes = 0, pongs = 0, starts = 0;
    for (const HandshakeMessage& m : heard) {
        if (m.type == HandshakeType::Welcome) ++welcomes;
        if (m.type == HandshakeType::Pong) ++pongs;
        if (m.type == HandshakeType::Start) ++starts;
    }
    CHECK_MSG(welcomes == 1 && pongs == pings, what + "the joiner reads the Welcome and its Pongs: " + std::to_string(welcomes) + " and " + std::to_string(pongs));
    CHECK_MSG(starts == 1, what + "and the Start, once, queued when there was room: " + std::to_string(starts));
    CHECK_MSG(rig.host->State() == HandshakeState::Done && rig.host->Failure().empty(), what + "and the host is Done because it was acknowledged (" + rig.host->Failure() + ")");
}

void testAHostWhoseWindowToAJoinerIsFullStartsOnlyWhenTheStartCanBeQueued() {
    joinerThatReadsNothingFillsTheHostsWindow(ReliableChannel::kWindow - 1, false);   // the Welcome and 31 Pongs: 32 in the window
    joinerThatReadsNothingFillsTheHostsWindow(ReliableChannel::kWindow - 2, true);    // the Welcome and 30 Pongs: 31, and one place for the Start
}

void testAJoinerThatArrivesWhenTheGameIsFullButNotStartedIsNotAnswered() {
    // Two players: the first joiner is still taking its clock samples (the game is not started) when a second one says Hello. The game is full, so it is not answered, and the first goes on.
    HandshakeRig rig("lan", 3);
    rig.startHost(hostConfig(2, 21));
    HandshakeClient& first = rig.addClient(1, hostConfig(2, 21));
    for (int i = 0; i < 4; ++i) rig.step();
    HandshakeConfig lateConfig = hostConfig(2, 21);
    lateConfig.timeoutMicros = 1000000;
    HandshakeClient& late = rig.addClient(2, lateConfig);
    const bool done = rig.runUntil([&] { return first.State() == HandshakeState::Done && rig.host->State() == HandshakeState::Done; }, 30000000);
    CHECK_MSG(done, "the first joiner and the host are Done: the late one did not hold them up (" + rig.host->Failure() + ")");
    CHECK_MSG(done && first.Result().slot == 1 && rig.host->Result().peers.size() == 2, "a game of two");
    rig.runUntil([&] { return late.State() != HandshakeState::Running; }, rig.time.NowMicros() + 5000000);
    CHECK_MSG(late.State() == HandshakeState::Failed, "the late joiner ended Failed, unanswered");
    CHECK_MSG(rig.host->Ignored() > 0, "and the host counted what it ignored");
}

void testALateRepeatOfStartIsAcknowledgedAndTheHostFinishesWhenTheFirstAckWasLost() {
    // The joiner's first acknowledgment of Start is lost: the host repeats Start, the joiner (still stepped) acknowledges again, and the host is Done. A channel that was not stepped after
    // Done would leave the host waiting for ever, which is why both objects are stepped for as long as the game plays.
    HandshakeRig rig("lan", 2);
    HandshakeConfig shortResend = hostConfig(2, 3, 5);
    shortResend.resendMicros = 10000;   // the host's channels repeat every 10 ms, so a 300 ms blackout makes many repeats and not three
    rig.startHost(shortResend);
    HandshakeClient& client = rig.addClient(1, hostConfig(2, 3));
    // The moment the host has chosen the start (its table is filled), the joiner's link loses everything it sends: the Start that is on its way arrives and its ack is lost, and so is the ack of every repeat.
    CHECK(rig.runUntil([&] { return rig.host->Result().peers.size() == 2; }, 30000000));
    CHECK_MSG(client.State() == HandshakeState::Running, "Start is still on its way");
    LinkProfile blackout;
    LinkProfile::Named("lan", blackout);
    blackout.lossPpm = 1000000;
    rig.links[1]->SetProfile(blackout);
    for (int ms = 0; ms < 300; ++ms) rig.step();
    CHECK_MSG(client.State() == HandshakeState::Done, "the joiner holds Start");
    CHECK_MSG(rig.host->State() == HandshakeState::Running, "and the host, which has had no ack for 300 ms, is still waiting for one");
    CHECK_MSG(rig.host->Failure().empty(), "without having given up");
    LinkProfile clear;
    LinkProfile::Named("lan", clear);
    rig.links[1]->SetProfile(clear);
    const bool done = rig.runUntil([&] { return rig.host->State() == HandshakeState::Done; }, rig.time.NowMicros() + 5000000);
    CHECK_MSG(done, "the host is Done once a repeat of Start gets its ack through: " + rig.host->Failure());
    CHECK_MSG(client.Channel().Counters().duplicates >= 10, "the joiner saw Start repeated every 10 ms of the blackout: " + std::to_string(client.Channel().Counters().duplicates));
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
    d.bytes = {1, 2};
    d.from = Address{5, 5};
    CHECK_MSG(!demux.Game().Receive(d) && d.bytes.empty() && d.from == Address{}, "a view's Receive that finds nothing leaves the output empty, not what it held");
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
    testAnAckOfMessagesThatWereQueuedButNeverTransmittedMovesTheSendPointerOn();
    testAnAckIsFoldedIntoWhateverPacketIsSentAndAnAckOnlyPacketSaysWhatWasReceived();
    testAnAckOnlyMovesForwardAndAnAckOfWhatWasNeverSentIsIgnored();
    testAPacketFromAnotherAddressOrOfAnotherGameOrOfNothingIsRefusedAndCounted();
    testMessagesThatArriveOutOfOrderAreHeldAndDeliveredInOrderOnce();
    testAHeldMessageWhoseNumberIsReachedWithTheOwnersQueueFullDoesNotBlockTheOnesAfterIt();
    testAChannelThatTheOwnerDoesNotReadStopsTakingMessagesAndTheSenderRepeatsThem();
    testAnUnansweredMessageIsRepeatedEveryInterval();
    testAChannelWithNoProgressIsDeadAfterExactlyItsTimeoutAndStaysDead();
    testAnAckThatAdvancesRestartsTheTimeout();
    testAWindowThatIsUnansweredShrinksAndAnAnsweredOneGoesBackToFull();
    testAnAckThatDoesNotAdvanceDoesNotRestartTheTimeoutAndAnIdleChannelGetsItsFullTimeoutFromTheFirstSend();
    testADuplicateIsAckedAgainAndAnAckIsOnlySentWhenOwed();

    testEveryHandshakeMessageIsTheseBytesAndHasOneEncoding();
    testTwoPlayersAgreeOnSlotsTheTableTheTickAndTheInstantOnEveryPreset();
    testAHostOfAnImpossibleSizeIsFailedFromTheStartAndAnswersNobody();
    testAHandshakeOnALanIsDoneInAboutFortyMillisecondsOfVirtualTimeAndIgnoresNothing();
    testAHostThatIsHandedGarbageAndOutOfOrderMessagesByAJoinerIgnoresThemExactly();
    testThreePlayersAreSlottedInTheOrderTheirHellosArriveAndShareOneTable();
    testAHostBoundToEveryInterfaceIsTheAddressTheJoinerDialedInTheTable();
    testPingRoundsAreClampedToOneAndThirtyTwo();
    testAStartThatCannotBeSaidFailsTheHostWithASentence();
    testAScriptedHostThatSendsWhatItShouldNotIsIgnoredOrRefusedByTheJoiner();
    testAWorldThatDiffersIsRejectedTakesNoSlotAndLeavesTheHostRunning();
    testNobodyAnsweringEndsInAFailureWithASentenceAtTheTimeoutAndNeverEarlier();
    testAJoinerThatGoesSilentEndsTheHostsHandshakeInFailureWithASentence();
    testAFullGameAndAnotherProtocolAreNotAnsweredAndHarmNothing();
    testALateRepeatOfStartIsAcknowledgedAndTheHostFinishesWhenTheFirstAckWasLost();
    testAWelcomedJoinerThatNeverGetsStartEndsAtItsOwnTimeout();
    testAPongThatIsNotForThePingThatIsOutIsIgnored();
    testAPacketThatDoesNotBeginAtMessageZeroReservesNothing();
    testAStrangerWhoseFirstMessageIsNotAHelloReservesNothing();
    testAJoinerThatWasRejectedIsNotGivenAPong();
    testAHostWhoseWindowToAJoinerIsFullStartsOnlyWhenTheStartCanBeQueued();
    testAJoinerThatArrivesWhenTheGameIsFullButNotStartedIsNotAnswered();

    testTheDemuxHandsEachKindToItsViewAndDropsTheRest();
    testTheDemuxViewsSendThroughTheInnerTransportAndShareItsAddress();
    testAViewsQueueIsBoundedAndAFloodOfOneKindDoesNotStarveTheOther();

    testAnAddressIsTextAndBackAndOnlyTheOneForm();
    testTheWallClockIsMonotonicStartsAboveZeroAndSleepsAtLeastWhatItWasAsked();
    testTheWallClockRunsAtTheRateOfTheSystemsOwnClock();
    testTheSocketRuntimeIsOkAndMayBeMadeAnyNumberOfTimes();
    testASocketOnPortZeroSaysWhichPortItGotAndIsLoopback();
    testADatagramCrossesTheSocketAsItLeftAndTheReceiverKnowsWhoSentIt();
    testAReceiveWithNothingWaitingReturnsFalseAtOnceAndLeavesTheOutputEmpty();
    testWhatCannotBeSentIsRefusedAndWhatIsSentIsCounted();
    testAnEmptyOrOversizeDatagramThatArrivesIsDroppedAndCountedAndTheNextIsStillRead();
    testASendToAPortNobodyHoldsIsNotAnErrorOfTheTransport();
    testASendTheSystemFailsIsCountedAndItsSentenceKept();
    testAPortInUseAndAnAddressThatIsNotThisMachinesAreRefusedWithASentence();
    testAnOpenThatFailsLeavesNoSocketBehind();
    testAPortIsFreeAgainWhenItsSocketIsGone();
    testAHundredDatagramsAllArriveOnceAndNothingIsInvented();
}

} // namespace

// S26, round 3, step 5 and its review pass: 566,820 checks with a socket on 127.0.0.1, 566,819 on a system that binds addresses that are not its own (that one sub-case is NOT CHECKED), and 566,283 where
// every socket case says NOT CHECKED (SUPERSONIC_NETSOCK_SKIP_SOCKETS=1 measures it, and so does a network namespace whose loopback is down): the smallest is the floor, since a box with no socket must
// still run every check it can. GCC 13.3 Release, measured in all three. (1,677 and 1,162 after the clock, the address text and the sockets, 563,365 and 562,850 after the reliable packet, channel and
// demux, whose every-prefix and every-bit loops are most of the count; the handshake and the cases the mutation runs, the sweep and the review asked for are the rest.)
TEST_MAIN("test_netsock", 566283)
