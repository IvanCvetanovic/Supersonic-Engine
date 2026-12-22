#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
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

// "a.b.c.d:port" and back, for a command line, a port file and a log line. Pure text: nothing here touches a socket. ParseAddress is strict (four decimal fields of at most three digits and
// each at most 255, one colon, a port of 0 to 65535 in at most five digits, nothing else, no spaces) and leaves `out` alone on a failure.
inline std::string FormatAddress(const Address& address) {
    return std::to_string((address.host >> 24) & 0xFFu) + "." + std::to_string((address.host >> 16) & 0xFFu) + "." + std::to_string((address.host >> 8) & 0xFFu) + "." +
           std::to_string(address.host & 0xFFu) + ":" + std::to_string(address.port);
}

inline bool ParseAddress(const std::string& text, Address& out) {
    uint32_t host = 0;
    size_t i = 0;
    for (int field = 0; field < 4; ++field) {
        size_t digits = 0;
        uint32_t value = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 3) {
            value = value * 10 + static_cast<uint32_t>(text[i] - '0');
            ++i;
            ++digits;
        }
        if (digits == 0 || value > 255) return false;
        host = (host << 8) | value;
        if (field < 3) {
            if (i >= text.size() || text[i] != '.') return false;
            ++i;
        }
    }
    if (i >= text.size() || text[i] != ':') return false;
    ++i;
    size_t digits = 0;
    uint32_t port = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 5) {
        port = port * 10 + static_cast<uint32_t>(text[i] - '0');
        ++i;
        ++digits;
    }
    if (digits == 0 || port > 65535 || i != text.size()) return false;
    out.host = host;
    out.port = static_cast<uint16_t>(port);
    return true;
}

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
    uint64_t droppedInvalid{0};  // a socket received an empty datagram or one over kMaxDatagramBytes, which no sender of this engine makes (UdpTransport; the in-memory transports never count it)
    uint64_t errors{0};          // the operating system failed a send or a receive for a reason that is not "nothing there" (UdpTransport; the in-memory transports never count it)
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
