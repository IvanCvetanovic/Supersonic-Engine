#include "core/net/LoopbackTransport.hpp"

#include <stdexcept>

namespace Supersonic::Net {

bool LoopbackTransport::Send(const Address& to, const uint8_t* data, size_t size) {
    if (data == nullptr || size == 0 || size > kMaxDatagramBytes) {
        ++m_counters.refused;
        return false;
    }
    ++m_counters.sent;
    m_counters.bytesSent += size;
    m_network.deliver(*this, to, data, size);
    return true;
}

bool LoopbackTransport::Receive(Datagram& out) {
    if (m_inbox.empty()) return false;
    const auto first = m_inbox.begin();
    // The inbox is in delivery order, so if the earliest has not arrived none has.
    if (first->first.first > m_network.m_time.NowMicros()) return false;
    out = std::move(first->second);
    m_inbox.erase(first);
    ++m_counters.received;
    m_counters.bytesReceived += out.bytes.size();
    return true;
}

LoopbackTransport& LoopbackNetwork::Open() {
    if (m_endpoints.size() >= kMaxEndpoints) throw std::length_error("LoopbackNetwork: too many endpoints");
    // Ports from 1: the endpoint made nth has port n, so an address is found by indexing.
    const Address address{kLoopbackHost, static_cast<uint16_t>(m_endpoints.size() + 1)};
    m_endpoints.emplace_back(new LoopbackTransport(*this, address));
    return *m_endpoints.back();
}

void LoopbackNetwork::deliver(LoopbackTransport& from, const Address& to, const uint8_t* data, size_t size) {
    LoopbackTransport* target = nullptr;
    if (to.host == kLoopbackHost && to.port >= 1 && to.port <= m_endpoints.size()) target = m_endpoints[to.port - 1].get();
    if (target == nullptr) {
        ++from.m_counters.droppedNoRoute;   // sent to nobody: as for UDP, the sender is not told
        return;
    }
    if (target->m_inbox.size() >= LoopbackTransport::kMaxInbox) {
        ++target->m_counters.droppedFull;   // the receiver's inbox is what had no room, so it is the one that counts it
        return;
    }
    const uint64_t now = m_time.NowMicros();
    const uint64_t arrival = m_latencyMicros > UINT64_MAX - now ? UINT64_MAX : now + m_latencyMicros;   // saturating: an arrival never wraps to the past
    Datagram datagram;
    datagram.from = from.m_address;
    datagram.bytes.assign(data, data + size);
    target->m_inbox.emplace(std::make_pair(arrival, m_sendNumber++), std::move(datagram));
}

} // namespace Supersonic::Net
