#include "core/net/ReliableChannel.hpp"

#include <algorithm>
#include <utility>

namespace Supersonic::Net {

namespace {

// The seal that ends every packet, and the bytes before the first message: version and kind, an ack, a count and a first number, each of the last three at its widest this packet could need.
constexpr size_t kFixedBytes = 1 + kSealBytes;

} // namespace

ReliableChannel::ReliableChannel(const NetTimeSource& time, ReliableConfig config) : m_time(time), m_config(std::move(config)) {}

bool ReliableChannel::Send(const std::vector<uint8_t>& message) {
    if (m_dead || message.size() > kMaxMessageBytes || m_queue.size() >= kWindow) {
        ++m_counters.sendRefused;
        return false;
    }
    // The timeout runs from the first message that nobody has acknowledged.
    if (m_queue.empty()) m_progressAt = m_time.NowMicros();
    m_queue.push_back(message);
    ++m_nextSeq;
    ++m_counters.messagesSent;
    return true;
}

bool ReliableChannel::Receive(std::vector<uint8_t>& message) {
    message.clear();
    if (m_ready.empty()) return false;
    message = std::move(m_ready.front());
    m_ready.pop_front();
    return true;
}

bool ReliableChannel::Accept(const Datagram& datagram) {
    if (m_dead) return false;
    if (datagram.from != m_config.peer) {
        ++m_counters.refusedSource;
        return false;
    }
    ReliablePacket packet;
    if (DecodeReliablePacket(datagram.bytes.data(), datagram.bytes.size(), m_config.protocolId, packet) != DecodeStatus::Ok) {
        ++m_counters.refusedMalformed;
        return false;
    }
    AcceptPacket(packet);
    return true;
}

void ReliableChannel::onAck(uint64_t ack) {
    if (ack > m_nextSeq) {
        ++m_counters.ackBeyondSent;   // an ack of a message that was never sent: not the peer's to give, and not applied
        return;
    }
    if (ack <= m_sendBase) return;    // nothing new: an old ack arriving late, or the same one again
    while (m_sendBase < ack) {
        m_queue.pop_front();
        ++m_sendBase;
    }
    if (m_sentUpTo < m_sendBase) m_sentUpTo = m_sendBase;
    m_progressAt = m_time.NowMicros();
    m_streak = 0;
}

void ReliableChannel::AcceptPacket(const ReliablePacket& packet) {
    if (m_dead) return;
    ++m_counters.packetsReceived;
    onAck(packet.ack);
    if (packet.messages.empty()) return;
    // Whatever messages a packet brings, even ones already held, are acked: the ack that answered the first copy may be the datagram that was lost.
    m_ackOwed = true;
    auto deliver = [&](const std::vector<uint8_t>& message) {
        m_ready.push_back(message);
        ++m_expected;
        ++m_counters.messagesDelivered;
    };
    for (size_t i = 0; i < packet.messages.size(); ++i) {
        const uint64_t seq = packet.firstSeq + i;
        const std::vector<uint8_t>& message = packet.messages[i];
        if (seq < m_expected) {
            ++m_counters.duplicates;
        } else if (seq == m_expected) {
            if (m_ready.size() >= kMaxReady) {
                ++m_counters.tooFarAhead;   // the owner has not read what it has: not taken, not acked, so the sender repeats it
                continue;
            }
            deliver(message);
            // A copy held under this number (it was reached while the owner's queue was full, and this is the sender's repeat) is behind us now, and at the front of the map, where the drain looks: it goes.
            m_early.erase(m_early.begin(), m_early.lower_bound(m_expected));
            // What was held for this number's sake comes out now, in order, while the owner's queue has room.
            while (!m_early.empty() && m_early.begin()->first == m_expected && m_ready.size() < kMaxReady) {
                deliver(m_early.begin()->second);
                m_early.erase(m_early.begin());
            }
        } else if (seq - m_expected < kWindow) {
            if (m_early.emplace(seq, message).second) ++m_counters.heldEarly;
            else ++m_counters.duplicates;
        } else {
            ++m_counters.tooFarAhead;
        }
    }
}

bool ReliableChannel::sendFrom(Transport& transport, uint64_t first, uint64_t& sentCount) {
    sentCount = 0;
    if (first < m_sendBase || first >= m_nextSeq) return false;
    // After a resend that was not answered the path may be smaller than a full packet (a link whose MTU is under 1,200 drops a big datagram whole, every time): the packet carries fewer messages
    // for every unanswered repeat, down to one, and a window that is answered goes back to full.
    const size_t cap = std::max<size_t>(1, kWindow >> std::min<uint32_t>(m_streak, 5));
    ReliablePacket packet;
    packet.ack = m_expected;
    packet.firstSeq = first;
    size_t bytes = kFixedBytes + VarUintBytes(packet.ack) + VarUintBytes(kWindow) + VarUintBytes(first);
    for (uint64_t seq = first; seq < m_nextSeq && packet.messages.size() < cap; ++seq) {
        const std::vector<uint8_t>& message = m_queue[static_cast<size_t>(seq - m_sendBase)];
        const size_t cost = VarUintBytes(message.size()) + message.size();
        if (!packet.messages.empty() && bytes + cost > Transport::kMaxDatagramBytes) break;
        bytes += cost;
        packet.messages.push_back(message);
    }
    std::vector<uint8_t> datagram;
    if (!EncodeReliablePacket(packet, m_config.protocolId, datagram)) return false;
    transport.Send(m_config.peer, datagram.data(), datagram.size());
    ++m_counters.packetsSent;
    sentCount = packet.messages.size();
    return true;
}

void ReliableChannel::sendAck(Transport& transport) {
    ReliablePacket packet;
    packet.ack = m_expected;
    std::vector<uint8_t> datagram;
    if (!EncodeReliablePacket(packet, m_config.protocolId, datagram)) return;
    transport.Send(m_config.peer, datagram.data(), datagram.size());
    ++m_counters.packetsSent;
    ++m_counters.acksSent;
    m_ackOwed = false;
}

void ReliableChannel::Pump(Transport& transport) {
    if (m_dead) return;
    const uint64_t now = m_time.NowMicros();
    const uint64_t sinceProgress = now >= m_progressAt ? now - m_progressAt : 0;
    if (!m_queue.empty() && sinceProgress >= m_config.timeoutMicros) {
        m_dead = true;
        return;
    }
    bool sent = false;
    // New messages go at once.
    for (int packets = 0; m_sentUpTo < m_nextSeq && packets < 64; ++packets) {
        uint64_t count = 0;
        if (!sendFrom(transport, m_sentUpTo, count) || count == 0) break;
        m_sentUpTo += count;
        m_lastSendAt = now;
        m_ackOwed = false;   // every packet carries the ack
        sent = true;
    }
    // The oldest window again, when nothing has come back for a while.
    const uint64_t sinceSend = now >= m_lastSendAt ? now - m_lastSendAt : 0;
    if (!sent && !m_queue.empty() && sinceSend >= m_config.resendMicros) {
        uint64_t count = 0;
        if (sendFrom(transport, m_sendBase, count) && count > 0) {
            ++m_counters.resends;
            ++m_streak;
            m_lastSendAt = now;
            m_ackOwed = false;
            sent = true;
        }
    }
    if (!sent && m_ackOwed) sendAck(transport);
}

} // namespace Supersonic::Net
