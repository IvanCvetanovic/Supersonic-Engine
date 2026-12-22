#pragma once

#include "core/net/ReliablePacket.hpp"
#include "core/net/Transport.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <vector>

namespace Supersonic::Net {

// A MINIMAL RELIABLE ORDERED MESSAGE CHANNEL TO ONE PEER (S26, round 3, step 5), for the handshake and for control. Messages are bytes the owner chose; each is delivered ONCE, IN ORDER, or the
// channel says it has given up. Inputs never ride it: the input exchange sends redundant copies over unreliable datagrams, because a reliable stream would hold a tick's input behind a lost older one.
//
// HOW. Messages are numbered from 0. Every packet carries a CUMULATIVE ACK (the lowest number the sender has not received in order) and up to 32 messages from a given number. The sender
// transmits a message when it is queued, and, while anything is unacknowledged, repeats the OLDEST window every `resendMicros` until the ack passes it (go back N: no selective ack, no
// congestion window, a fixed interval, on the NetTimeSource it is handed, virtual or wall). The receiver delivers a message when every one before it has been, holds up to 32 that arrive early,
// and acks whatever it was sent, a duplicate included (its earlier ack may be what was lost). A WINDOW OF 32 unacknowledged messages is the flow control: Send answers false past it.
// A message held early whose turn comes while the owner's queue is full (kMaxReady) stays held and is not acked; the sender's repeat of that number is then taken from the packet and the held copy
// is dropped with it, so what was held behind it still comes out in order when ITS gap closes.
//
// IT DOES NOT READ THE TRANSPORT. Its owner hands it each datagram that came from its peer (Accept) and the transport to send on (Pump), so one owner can route the datagrams of many peers to
// many channels, and a host that serves several joiners reads its socket once. A datagram from any other address than the peer's is refused and counted (the seal is a checksum and not
// authentication, as TickCommand.hpp says: the address is what says who a packet is from).
//
// IT GIVES UP. A channel with anything unacknowledged that has made no progress (an ack that advanced) for `timeoutMicros` is DEAD, for good: Send answers false, nothing is sent, nothing is
// read. That is how a bounded wait for a peer that is not there ends, and nothing in the engine waits for a channel without asking Dead().
//
// MINIMAL ON PURPOSE. A handshake is a handful of messages; a channel that was cleverer would have more to get wrong than the thing it carries. A game that streams over it will find its limits.

struct ReliableConfig {
    Address peer;
    uint32_t protocolId{kDefaultProtocolId};
    uint64_t resendMicros{100000};      // the oldest window is repeated no oftener than this while anything is unacknowledged
    uint64_t timeoutMicros{10000000};   // unacknowledged and no progress for this long: Dead()
};

struct ReliableCounters {
    uint64_t messagesSent{0};        // accepted by Send
    uint64_t messagesDelivered{0};   // handed in order to the owner's queue (Receive reads it)
    uint64_t packetsSent{0};
    uint64_t resends{0};             // packets sent only because resendMicros had passed
    uint64_t acksSent{0};            // packets that carried no message
    uint64_t packetsReceived{0};     // accepted
    uint64_t duplicates{0};          // a message already delivered or already held, received again
    uint64_t heldEarly{0};           // arrived ahead of order and was kept
    uint64_t tooFarAhead{0};         // arrived past the window (or with the owner's queue full): dropped, and the sender repeats it
    uint64_t sendRefused{0};         // Send answered false
    uint64_t refusedSource{0};       // a datagram from another address than the peer's
    uint64_t refusedMalformed{0};    // a datagram that is not a packet of this channel (seal, size, version, kind, body)
    uint64_t ackBeyondSent{0};       // an ack of a message that was never sent: ignored
};

class ReliableChannel {
public:
    static constexpr size_t kWindow = kMaxReliableMessages;
    static constexpr size_t kMaxMessageBytes = kMaxReliableMessageBytes;
    // Messages delivered to the owner and not yet read: past this the channel stops taking new ones (and does not ack them), so the sender repeats them.
    static constexpr size_t kMaxReady = 64;

    // `time` is borrowed and must outlive the channel.
    ReliableChannel(const NetTimeSource& time, ReliableConfig config);

    // Queues a message. False (and counted) for one over kMaxMessageBytes, for a full window, and once the channel is dead.
    bool Send(const std::vector<uint8_t>& message);
    // The next message in order, or false when there is none.
    bool Receive(std::vector<uint8_t>& message);

    // A datagram the owner read. False (and counted) for one from another address, one that does not decode, or a dead channel; true when it was a packet of this channel's.
    bool Accept(const Datagram& datagram);
    // The same for a packet the owner decoded itself (a host decodes before it decides whether a stranger's first packet makes a channel); the source is the caller's to have checked.
    void AcceptPacket(const ReliablePacket& packet);

    // Sends what is due on `transport` to the peer: new messages at once, the oldest window again after resendMicros, an ack for what arrived. Idempotent: with nothing due it sends nothing.
    void Pump(Transport& transport);

    size_t Unacked() const { return m_queue.size(); }
    // The number the next Send will be given, and the number of the next message to arrive in order.
    uint64_t NextSendNumber() const { return m_nextSeq; }
    uint64_t NextReceiveNumber() const { return m_expected; }
    bool Dead() const { return m_dead; }
    const Address& Peer() const { return m_config.peer; }
    const ReliableCounters& Counters() const { return m_counters; }

private:
    // One packet of the messages from `first` on, as many as fit a datagram and the window, with the current ack.
    bool sendFrom(Transport& transport, uint64_t first, uint64_t& sentCount);
    void sendAck(Transport& transport);
    void onAck(uint64_t ack);

    const NetTimeSource& m_time;
    ReliableConfig m_config;
    bool m_dead{false};

    // The sender's side: the messages from m_sendBase (the oldest unacknowledged) to m_nextSeq, of which those below m_sentUpTo have been transmitted at least once.
    std::deque<std::vector<uint8_t>> m_queue;
    uint64_t m_sendBase{0};
    uint64_t m_nextSeq{0};
    uint64_t m_sentUpTo{0};
    uint64_t m_lastSendAt{0};
    uint64_t m_progressAt{0};
    uint32_t m_streak{0};   // resends since an ack last advanced

    // The receiver's side.
    uint64_t m_expected{0};
    std::map<uint64_t, std::vector<uint8_t>> m_early;
    std::deque<std::vector<uint8_t>> m_ready;
    bool m_ackOwed{false};

    ReliableCounters m_counters;
};

} // namespace Supersonic::Net
