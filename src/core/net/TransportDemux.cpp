#include "core/net/TransportDemux.hpp"

#include <utility>

namespace Supersonic::Net {

TransportDemux::TransportDemux(Transport& inner) : m_inner(inner), m_game(*this, true), m_control(*this, false) {}

Address TransportDemux::View::LocalAddress() const {
    return m_owner.m_inner.LocalAddress();
}

bool TransportDemux::View::Send(const Address& to, const uint8_t* data, size_t size) {
    if (!m_owner.m_inner.Send(to, data, size)) {
        ++m_counters.refused;
        return false;
    }
    ++m_counters.sent;
    m_counters.bytesSent += size;
    return true;
}

bool TransportDemux::View::Receive(Datagram& out) {
    out = Datagram{};
    if (m_queue.empty()) m_owner.pull(*this);
    if (m_queue.empty()) return false;
    out = std::move(m_queue.front());
    m_queue.pop_front();
    ++m_counters.received;
    m_counters.bytesReceived += out.bytes.size();
    return true;
}

void TransportDemux::pull(View& wanted) {
    for (size_t read = 0; read < kMaxPerCall && wanted.m_queue.empty(); ++read) {
        Datagram datagram;
        if (!m_inner.Receive(datagram)) return;
        const unsigned kind = datagram.bytes.empty() ? 0u : static_cast<unsigned>(datagram.bytes[0] >> 4);
        View* target = nullptr;
        if (kind == 1 || kind == 2) target = &m_game;
        else if (kind == 3) target = &m_control;
        if (target == nullptr) {
            ++m_stats.droppedOtherKind;
            continue;
        }
        if (target->m_queue.size() >= kMaxQueued) {
            ++m_stats.droppedFull;
            continue;
        }
        target->m_queue.push_back(std::move(datagram));
        if (target == &m_game) ++m_stats.routedGame;
        else ++m_stats.routedControl;
    }
}

} // namespace Supersonic::Net
