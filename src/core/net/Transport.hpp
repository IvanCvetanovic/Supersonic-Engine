#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Supersonic::Net {

// THE DATAGRAM TRANSPORT (S26, step 2): what the rest of the network code talks to, and the only thing that changes between a test and a game. A datagram is a bounded
// run of bytes that arrives whole, late, out of order, twice or never; nothing here is reliable and nothing here is ordered.

// An IPv4 address and a port as NUMBERS (the host in host order), the same for the loopback network of a test and a real socket, so a test's address book is the game's.
struct Address {
    uint32_t host{0};
    uint16_t port{0};

    bool operator==(const Address& other) const { return host == other.host && port == other.port; }
    bool operator!=(const Address& other) const { return !(*this == other); }
    bool operator<(const Address& other) const { return host != other.host ? host < other.host : port < other.port; }
};

// 127.0.0.1.
constexpr uint32_t kLoopbackHost = 0x7F000001u;

struct Datagram {
    Address from;
    std::vector<uint8_t> bytes;
};

// What a transport counted, for a test to read and a game to show. Every datagram is one of: sent and then received, dropped for one named reason, or still in flight.
struct TransportCounters {
    uint64_t sent{0};            // accepted by Send
    uint64_t received{0};        // handed out by Receive
    uint64_t bytesSent{0};
    uint64_t bytesReceived{0};
    uint64_t refused{0};         // Send said false: empty or larger than kMaxDatagramBytes
    uint64_t droppedNoRoute{0};  // sent to an address nobody has: UDP says it was sent, and so does Send
    uint64_t droppedFull{0};     // arrived at an inbox that had no room
};

class Transport {
public:
    // What a datagram may hold: the IPv6 minimum MTU (1280) less the IP and UDP headers and a margin, so nothing the engine sends is fragmented on any path it has seen.
    static constexpr size_t kMaxDatagramBytes = 1200;

    virtual ~Transport() = default;

    virtual Address LocalAddress() const = 0;

    // Queues a datagram for `to`. False only for a datagram this transport will never send (empty, or over kMaxDatagramBytes), which is counted in `refused`; a datagram that is
    // lost on the way is not a failure of Send, as it is not for a socket.
    virtual bool Send(const Address& to, const uint8_t* data, size_t size) = 0;

    // The next datagram that has arrived, without waiting: false when there is none now.
    virtual bool Receive(Datagram& out) = 0;

    virtual const TransportCounters& Counters() const = 0;
};

// WHAT TIME IT IS, for the parts of the network code that have to wait for one (a datagram in flight, a resend): microseconds from an origin nobody reads. The engine's
// simulation never asks. A test hands the network a VirtualTime and moves it by hand, so no test of this code has a wall clock in it; the one that reads a real clock
// arrives with the UDP transport, in the one file that is allowed to.
class NetTimeSource {
public:
    virtual ~NetTimeSource() = default;
    virtual uint64_t NowMicros() const = 0;
};

class VirtualTime final : public NetTimeSource {
public:
    uint64_t NowMicros() const override { return m_now; }
    // Moves time forward by `micros`, stopping at the largest number rather than wrapping.
    void Advance(uint64_t micros) { m_now = micros > UINT64_MAX - m_now ? UINT64_MAX : m_now + micros; }

private:
    uint64_t m_now{0};
};

} // namespace Supersonic::Net
