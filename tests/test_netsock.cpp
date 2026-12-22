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
#include "core/net/Transport.hpp"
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

void testTheSocketRuntimeIsOkAndMayBeMadeAnyNumberOfTimes() {
    SocketRuntime one;
    SocketRuntime two;
    CHECK_MSG(one.Ok() && two.Ok(), "the socket library starts: " + one.Error());
    CHECK(one.Error().empty() && two.Error().empty());
}

void runTests() {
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

// S26, round 3, step 5 (the clock, the address text and the UDP socket): 1,677 checks with a socket, 1,162 where every socket case says NOT CHECKED (SUPERSONIC_NETSOCK_SKIP_SOCKETS=1 measures it:
// the smaller is the floor, since a box with no socket must still run every check it can), GCC 13.3 Release. Later parts of the suite raise it.
TEST_MAIN("test_netsock", 1162)
