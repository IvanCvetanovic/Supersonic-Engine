#include "core/net/Handshake.hpp"

#include "core/net/BitStream.hpp"

#include <algorithm>
#include <utility>

namespace Supersonic::Net {

namespace {

// A handshake message is at most this long (a Start for 16 players is 5 + 16 * 6 bytes and two varints): the channel carries up to a kilobyte, and these never come near it.
constexpr size_t kMaxMessageBytes = 255;
// How many joiners that were turned away the host keeps a channel for, so that the Reject it sent is repeated until acked; more are not answered.
constexpr size_t kMaxRejected = 8;

bool IsTime(uint64_t t) { return t < NetClock::kMaxMicros; }
bool IsPlayerCount(uint64_t n) { return n >= 2 && n <= kMaxSlots; }

} // namespace

bool EncodeHandshakeMessage(const HandshakeMessage& m, std::vector<uint8_t>& out) {
    out.clear();
    const unsigned type = static_cast<unsigned>(m.type);
    if (type < 1 || type > 7) return false;
    BitWriter w(kMaxMessageBytes);
    w.WriteBits(type, 4);
    switch (m.type) {
        case HandshakeType::Hello:
            w.WriteBits(m.worldHash, 64);
            break;
        case HandshakeType::Welcome:
            if (!IsPlayerCount(m.playerCount) || m.slot < 1 || m.slot >= m.playerCount) return false;
            w.WriteBits(m.slot, 4);
            w.WriteBits(m.playerCount, 5);
            break;
        case HandshakeType::Reject: {
            const unsigned reason = static_cast<unsigned>(m.reason);
            if (reason < 1 || reason > 2) return false;
            w.WriteBits(reason, 4);
            break;
        }
        case HandshakeType::Ping:
            if (!IsTime(m.t0)) return false;
            w.WriteVarUint(m.t0);
            break;
        case HandshakeType::Pong:
            if (!IsTime(m.t0) || !IsTime(m.t1) || !IsTime(m.t2)) return false;
            w.WriteVarUint(m.t0);
            w.WriteVarUint(m.t1);
            w.WriteVarUint(m.t2);
            break;
        case HandshakeType::Report:
            if (!IsTime(m.rtt) || !IsTime(m.jitter)) return false;
            w.WriteVarUint(m.rtt);
            w.WriteVarUint(m.jitter);
            break;
        case HandshakeType::Start:
            if (m.startTick >= kMaxReliableNumber || !IsTime(m.startAtHost) || !IsPlayerCount(m.playerCount) || m.peers.size() != m.playerCount) return false;
            w.WriteVarUint(m.startTick);
            w.WriteVarUint(m.startAtHost);
            w.WriteBits(m.playerCount, 5);
            for (const Address& a : m.peers) {
                w.WriteBits(a.host, 32);
                w.WriteBits(a.port, 16);
            }
            break;
    }
    if (w.Failed()) return false;
    out = w.Bytes();
    return true;
}

bool DecodeHandshakeMessage(const uint8_t* data, size_t size, HandshakeMessage& out) {
    out = HandshakeMessage{};
    if (data == nullptr || size == 0 || size > kMaxMessageBytes) return false;
    BitReader r(data, size);
    const unsigned type = static_cast<unsigned>(r.ReadBits(4));
    if (type < 1 || type > 7) return false;
    HandshakeMessage m;
    m.type = static_cast<HandshakeType>(type);
    switch (m.type) {
        case HandshakeType::Hello:
            m.worldHash = r.ReadBits(64);
            break;
        case HandshakeType::Welcome:
            m.slot = static_cast<uint8_t>(r.ReadBits(4));
            m.playerCount = static_cast<uint8_t>(r.ReadBits(5));
            if (r.Failed() || !IsPlayerCount(m.playerCount) || m.slot < 1 || m.slot >= m.playerCount) return false;
            break;
        case HandshakeType::Reject: {
            const unsigned reason = static_cast<unsigned>(r.ReadBits(4));
            if (reason < 1 || reason > 2) return false;
            m.reason = static_cast<RejectReason>(reason);
            break;
        }
        case HandshakeType::Ping:
            m.t0 = r.ReadVarUint();
            if (r.Failed() || !IsTime(m.t0)) return false;
            break;
        case HandshakeType::Pong:
            m.t0 = r.ReadVarUint();
            m.t1 = r.ReadVarUint();
            m.t2 = r.ReadVarUint();
            if (r.Failed() || !IsTime(m.t0) || !IsTime(m.t1) || !IsTime(m.t2)) return false;
            break;
        case HandshakeType::Report:
            m.rtt = r.ReadVarUint();
            m.jitter = r.ReadVarUint();
            if (r.Failed() || !IsTime(m.rtt) || !IsTime(m.jitter)) return false;
            break;
        case HandshakeType::Start: {
            m.startTick = r.ReadVarUint();
            m.startAtHost = r.ReadVarUint();
            m.playerCount = static_cast<uint8_t>(r.ReadBits(5));
            if (r.Failed() || m.startTick >= kMaxReliableNumber || !IsTime(m.startAtHost) || !IsPlayerCount(m.playerCount)) return false;
            for (uint8_t i = 0; i < m.playerCount; ++i) {
                Address a;
                a.host = static_cast<uint32_t>(r.ReadBits(32));
                a.port = static_cast<uint16_t>(r.ReadBits(16));
                m.peers.push_back(a);
            }
            break;
        }
    }
    if (r.Failed() || !r.FinishedCleanly()) return false;
    out = std::move(m);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The host
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

struct HandshakeHost::Joiner {
    std::unique_ptr<ReliableChannel> channel;
    uint8_t slot{0};   // 0 until welcomed
    bool welcomed{false};
    bool rejected{false};
    bool reported{false};
    uint64_t rtt{0};
    uint64_t jitter{0};
};

HandshakeHost::HandshakeHost(Transport& control, const NetTimeSource& time, HandshakeConfig config) : m_control(control), m_time(time), m_config(std::move(config)) {
    if (!IsPlayerCount(m_config.playerCount)) {
        m_state = HandshakeState::Failed;
        m_failure = "playerCount must be 2 to 16";
    }
}

HandshakeHost::~HandshakeHost() = default;

size_t HandshakeHost::Joined() const {
    size_t n = 0;
    for (const auto& j : m_joiners)
        if (j->welcomed) ++n;
    return n;
}

void HandshakeHost::send(Joiner& joiner, const HandshakeMessage& message) {
    std::vector<uint8_t> bytes;
    if (EncodeHandshakeMessage(message, bytes)) joiner.channel->Send(bytes);
}

void HandshakeHost::route(const Datagram& datagram) {
    for (auto& j : m_joiners) {
        if (j->channel->Peer() == datagram.from) {
            j->channel->Accept(datagram);
            return;
        }
    }
    // A stranger begins a channel only with a packet of this game's that carries the first message, and the first message is a Hello: a stray ack, another game's datagram, a repeat from a channel that
    // was given up on and a packet whose first message is anything else (a joiner's first message is always its Hello) are not beginnings. A place that nobody is ever welcomed into is not given back,
    // so one datagram of junk would otherwise leave a game of two with no room for its real joiner.
    ReliablePacket packet;
    HandshakeMessage first;
    if (DecodeReliablePacket(datagram.bytes.data(), datagram.bytes.size(), m_config.protocolId, packet) != DecodeStatus::Ok || packet.messages.empty() || packet.firstSeq != 0 ||
        !DecodeHandshakeMessage(packet.messages[0].data(), packet.messages[0].size(), first) || first.type != HandshakeType::Hello) {
        ++m_ignored;
        return;
    }
    size_t active = 0, turnedAway = 0;
    for (const auto& j : m_joiners) (j->rejected ? turnedAway : active) += 1;
    if (m_startSent || active >= static_cast<size_t>(m_config.playerCount) - 1 || turnedAway >= kMaxRejected) {
        ++m_ignored;   // a game that is full or has started does not answer a stranger: a reply would tell anyone who sends a datagram that something is here
        return;
    }
    auto joiner = std::make_unique<Joiner>();
    ReliableConfig rc;
    rc.peer = datagram.from;
    rc.protocolId = m_config.protocolId;
    rc.resendMicros = m_config.resendMicros;
    rc.timeoutMicros = m_config.timeoutMicros;
    joiner->channel = std::make_unique<ReliableChannel>(m_time, rc);
    joiner->channel->AcceptPacket(packet);
    m_joiners.push_back(std::move(joiner));
}

void HandshakeHost::handle(Joiner& joiner, const std::vector<uint8_t>& bytes) {
    HandshakeMessage m;
    if (!DecodeHandshakeMessage(bytes.data(), bytes.size(), m)) {
        ++m_ignored;
        return;
    }
    switch (m.type) {
        case HandshakeType::Hello: {
            if (joiner.welcomed || joiner.rejected) return;
            if (m.worldHash != m_config.worldHash) {
                HandshakeMessage reject;
                reject.type = HandshakeType::Reject;
                reject.reason = RejectReason::WorldDiffers;
                send(joiner, reject);
                joiner.rejected = true;
                ++m_rejected;
                return;
            }
            joiner.slot = static_cast<uint8_t>(1 + Joined());
            joiner.welcomed = true;
            HandshakeMessage welcome;
            welcome.type = HandshakeType::Welcome;
            welcome.slot = joiner.slot;
            welcome.playerCount = m_config.playerCount;
            send(joiner, welcome);
            break;
        }
        case HandshakeType::Ping: {
            if (!joiner.welcomed) return;
            HandshakeMessage pong;
            pong.type = HandshakeType::Pong;
            pong.t0 = m.t0;
            pong.t1 = m_time.NowMicros();
            pong.t2 = m_time.NowMicros();
            send(joiner, pong);
            break;
        }
        case HandshakeType::Report:
            if (!joiner.welcomed || joiner.reported) return;
            joiner.rtt = m.rtt;
            joiner.jitter = m.jitter;
            joiner.reported = true;
            break;
        default:
            ++m_ignored;   // a message that only a host sends
            break;
    }
}

void HandshakeHost::maybeStart(uint64_t now) {
    size_t active = 0;
    uint64_t rtt = 0, jitter = 0;
    for (const auto& j : m_joiners) {
        if (j->rejected) continue;
        if (!j->welcomed || !j->reported) return;
        ++active;
        rtt = std::max(rtt, j->rtt);
        jitter = std::max(jitter, j->jitter);
    }
    if (active != static_cast<size_t>(m_config.playerCount) - 1) return;
    // The Start goes to every joiner or to none: a joiner whose window of unacknowledged messages is full (it asked for answers it has not read) cannot be given one, and a Start that the channel
    // refused and the host marked sent would end with the host Done on a Start that never went out. The host waits, and the timeouts end the wait.
    for (const auto& j : m_joiners)
        if (!j->rejected && j->channel->Unacked() >= ReliableChannel::kWindow) return;

    const StartPlan plan = PlanStart(now, m_config.startTick, rtt, jitter, m_config.marginMicros);
    HandshakeMessage start;
    start.type = HandshakeType::Start;
    start.startTick = plan.startTick;
    start.startAtHost = plan.startAtHostMicros;
    start.playerCount = m_config.playerCount;
    start.peers.assign(m_config.playerCount, Address{});
    start.peers[0] = m_control.LocalAddress();
    for (const auto& j : m_joiners)
        if (!j->rejected) start.peers[j->slot] = j->channel->Peer();
    std::vector<uint8_t> bytes;
    if (!EncodeHandshakeMessage(start, bytes)) {
        m_state = HandshakeState::Failed;
        m_failure = "the start could not be said: a start tick or a time out of range";
        return;
    }
    for (const auto& j : m_joiners)
        if (!j->rejected) j->channel->Send(bytes);
    m_startSent = true;
    m_result = HandshakeResult{};
    m_result.slot = 0;
    m_result.playerCount = m_config.playerCount;
    m_result.startTick = plan.startTick;
    m_result.startAtMicros = plan.startAtHostMicros;
    m_result.peers = start.peers;
    m_result.worldHash = m_config.worldHash;
    m_result.decidedAtMicros = now;
    m_result.rttMicros = rtt;
    m_result.jitterMicros = jitter;
    m_result.hostOffsetMicros = 0;
}

void HandshakeHost::Step() {
    if (m_state == HandshakeState::Failed) return;
    const uint64_t now = m_time.NowMicros();
    if (!m_began) {
        m_began = true;
        m_beganAt = now;
    }
    // At most this many datagrams a Step: a flood is taken a slice at a time and does not hold the frame.
    Datagram datagram;
    for (int taken = 0; taken < 512 && m_control.Receive(datagram); ++taken) route(datagram);
    // A joiner may be added while this loop runs only by route(), which is not called here, so the vector is stable.
    for (const auto& j : m_joiners) {
        std::vector<uint8_t> message;
        while (j->channel->Receive(message)) handle(*j, message);
    }
    if (m_state == HandshakeState::Running && !m_startSent) maybeStart(now);
    for (const auto& j : m_joiners) j->channel->Pump(m_control);
    if (m_state != HandshakeState::Running) return;

    for (const auto& j : m_joiners) {
        if (j->channel->Dead() && !j->rejected) {
            m_state = HandshakeState::Failed;
            m_failure = "joiner " + std::to_string(j->slot) + " at " + FormatAddress(j->channel->Peer()) + " is not answering: its channel made no progress for " + std::to_string(m_config.timeoutMicros) + " us";
            return;
        }
    }
    if (m_startSent) {
        bool allAcked = true;
        for (const auto& j : m_joiners)
            if (!j->rejected && j->channel->Unacked() != 0) allAcked = false;
        if (allAcked) m_state = HandshakeState::Done;
    } else if (now >= m_beganAt && now - m_beganAt >= m_config.timeoutMicros) {
        m_state = HandshakeState::Failed;
        size_t reported = 0;
        for (const auto& j : m_joiners)
            if (j->reported) ++reported;
        m_failure = "only " + std::to_string(reported) + " of " + std::to_string(m_config.playerCount - 1) + " joiners had joined and reported within " + std::to_string(m_config.timeoutMicros) + " us (" +
                    std::to_string(Joined()) + " welcomed)";
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The joiner
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

HandshakeClient::HandshakeClient(Transport& control, const NetTimeSource& time, const Address& host, HandshakeConfig config)
    : m_control(control), m_time(time), m_host(host), m_config(config), m_channel(time, ReliableConfig{host, config.protocolId, config.resendMicros, config.timeoutMicros}) {
    m_config.pingRounds = std::clamp<uint32_t>(m_config.pingRounds, 1, 32);
}

void HandshakeClient::send(const HandshakeMessage& message) {
    std::vector<uint8_t> bytes;
    if (EncodeHandshakeMessage(message, bytes)) m_channel.Send(bytes);
}

void HandshakeClient::handle(const std::vector<uint8_t>& bytes, uint64_t now) {
    HandshakeMessage m;
    if (!DecodeHandshakeMessage(bytes.data(), bytes.size(), m)) return;
    switch (m.type) {
        case HandshakeType::Welcome: {
            if (m_welcomed) return;
            m_welcomed = true;
            m_result.slot = m.slot;
            m_result.playerCount = m.playerCount;
            HandshakeMessage ping;
            ping.type = HandshakeType::Ping;
            m_pingSentAt = now;
            m_pingOutstanding = true;
            ping.t0 = now;
            send(ping);
            break;
        }
        case HandshakeType::Pong: {
            // An answer to the ping that is out, and to no other (a repeat of an old one, or a datagram that was not for this exchange).
            if (!m_welcomed || m_reported || !m_pingOutstanding || m.t0 != m_pingSentAt) return;
            m_pingOutstanding = false;
            m_clock.AddSample(ClockSample{m.t0, m.t1, m.t2, now});
            ++m_pongs;
            if (m_pongs < m_config.pingRounds) {
                HandshakeMessage ping;
                ping.type = HandshakeType::Ping;
                m_pingSentAt = now;
                m_pingOutstanding = true;
                ping.t0 = now;
                send(ping);
            } else {
                HandshakeMessage report;
                report.type = HandshakeType::Report;
                report.rtt = m_clock.RttMicros();
                report.jitter = m_clock.JitterMicros();
                send(report);
                m_reported = true;
            }
            break;
        }
        case HandshakeType::Reject:
            m_state = HandshakeState::Failed;
            m_failure = m.reason == RejectReason::WorldDiffers ? "the host refused this world: the hash of what this machine loaded is not the host's"
                                                                : "the host refused this joiner";
            break;
        case HandshakeType::Start: {
            if (!m_reported || m_state != HandshakeState::Running) return;
            if (m.playerCount != m_result.playerCount || m.peers.size() != m.playerCount) {
                m_state = HandshakeState::Failed;
                m_failure = "the host's Start does not match its Welcome (a different number of players)";
                return;
            }
            m_result.startTick = m.startTick;
            m_result.startAtMicros = m_clock.LocalFromRemote(m.startAtHost);
            m_result.peers = m.peers;
            m_result.peers[0] = m_host;   // the host's own entry is where it was dialed: it cannot know how a joiner reaches it
            m_result.worldHash = m_config.worldHash;
            m_result.decidedAtMicros = now;
            m_result.rttMicros = m_clock.RttMicros();
            m_result.jitterMicros = m_clock.JitterMicros();
            m_result.hostOffsetMicros = m_clock.OffsetMicros();
            m_state = HandshakeState::Done;
            break;
        }
        default:
            break;   // Hello, Ping and Report are a joiner's to send, never to read
    }
}

void HandshakeClient::Step() {
    if (m_state == HandshakeState::Failed) return;
    const uint64_t now = m_time.NowMicros();
    if (!m_began) {
        m_began = true;
        m_beganAt = now;
        HandshakeMessage hello;
        hello.type = HandshakeType::Hello;
        hello.worldHash = m_config.worldHash;
        send(hello);
    }
    Datagram datagram;
    for (int taken = 0; taken < 512 && m_control.Receive(datagram); ++taken) m_channel.Accept(datagram);
    std::vector<uint8_t> message;
    while (m_channel.Receive(message)) handle(message, now);
    m_channel.Pump(m_control);
    if (m_state != HandshakeState::Running) return;
    if (m_channel.Dead()) {
        m_state = HandshakeState::Failed;
        m_failure = "the host at " + FormatAddress(m_host) + " did not answer: nothing acknowledged for " + std::to_string(m_config.timeoutMicros) + " us";
    } else if (now >= m_beganAt && now - m_beganAt >= m_config.timeoutMicros) {
        m_state = HandshakeState::Failed;
        m_failure = "no Start from the host at " + FormatAddress(m_host) + " within " + std::to_string(m_config.timeoutMicros) + " us";
    }
}

} // namespace Supersonic::Net
