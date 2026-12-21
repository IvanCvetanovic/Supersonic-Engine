#pragma once

#include "core/net/Transport.hpp"

#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace Supersonic::Net {

class LoopbackNetwork;

// ONE END OF AN IN-MEMORY NETWORK (S26, step 2). Made by LoopbackNetwork::Open and owned by it. A Send puts the datagram in the destination's inbox with the time it will arrive
// (now plus the network's latency); a Receive hands out the datagrams whose time the clock has reached, the earliest first and, for two with one time, in the order they were sent.
class LoopbackTransport final : public Transport {
public:
    // An inbox holds this many datagrams; one that arrives at a full inbox is dropped and counted.
    static constexpr size_t kMaxInbox = 256;

    Address LocalAddress() const override { return m_address; }
    bool Send(const Address& to, const uint8_t* data, size_t size) override;
    bool Receive(Datagram& out) override;
    const TransportCounters& Counters() const override { return m_counters; }

    // How many datagrams are in the inbox, arrived or still in flight.
    size_t InboxSize() const { return m_inbox.size(); }

private:
    friend class LoopbackNetwork;
    LoopbackTransport(LoopbackNetwork& network, Address address) : m_network(network), m_address(address) {}

    LoopbackNetwork& m_network;
    Address m_address;
    TransportCounters m_counters;
    // Keyed by (arrival time, the network's send number): iteration is delivery order.
    std::map<std::pair<uint64_t, uint64_t>, Datagram> m_inbox;
};

// THE NETWORK: endpoints on 127.0.0.1 with ports from 1, and a latency every datagram takes. It owns its endpoints, so a reference from Open lives as long as the network does.
class LoopbackNetwork {
public:
    static constexpr size_t kMaxEndpoints = 4096;

    explicit LoopbackNetwork(const NetTimeSource& time) : m_time(time) {}
    LoopbackNetwork(const LoopbackNetwork&) = delete;
    LoopbackNetwork& operator=(const LoopbackNetwork&) = delete;

    // The next endpoint. Throws std::length_error past kMaxEndpoints, which is a setup mistake and not a condition of the network.
    LoopbackTransport& Open();

    // One way, in microseconds, for datagrams sent from now on (the ones in flight keep the time they were given). 0 by default.
    void SetLatency(uint64_t micros) { m_latencyMicros = micros; }
    uint64_t Latency() const { return m_latencyMicros; }
    size_t Endpoints() const { return m_endpoints.size(); }

private:
    friend class LoopbackTransport;
    // Routes one datagram of `from` to `to`; the transport counts it.
    void deliver(LoopbackTransport& from, const Address& to, const uint8_t* data, size_t size);

    const NetTimeSource& m_time;
    uint64_t m_latencyMicros{0};
    uint64_t m_sendNumber{0};
    std::vector<std::unique_ptr<LoopbackTransport>> m_endpoints;
};

} // namespace Supersonic::Net
