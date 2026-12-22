#pragma once

#include "core/net/NetClock.hpp"
#include "core/net/ReliableChannel.hpp"
#include "core/net/Transport.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Supersonic::Net {

// THE HANDSHAKE (S26, round 3, step 5): how a game's peers find out WHO they are and WHEN to begin, over the reliable channel, before the first networked tick. It delivers what round 2's LockstepConfig took
// by hand: a slot for each player, the table of addresses by slot, the agreed start tick, and the instant to begin on each machine's own clock.
//
// WHO. One host (slot 0) and 1 to 15 joiners. A joiner is given the host's address (from a command line, a lobby, a friend), sends `Hello` with the 64-bit hash of the world it loaded, and the host answers
// `Welcome` with the joiner's slot (joiners are slotted in the order their `Hello` arrived) or `Reject` for a world that differs, which takes no slot. The hash is the GAME's number (the engine's own
// StateHash of the freshly loaded scene is the natural one): two peers that did not load the same world would run the same ticks into two worlds, and the handshake is the cheapest place to find out.
//
// WHEN. A joiner then takes `pingRounds` clock samples from the host, one at a time (`Ping`, `Pong`: the four times of NetClock, so it knows how far the host's clock is from its own), and reports its
// round trip and jitter. When every joiner has reported, the host chooses the start with PlanStart (round 2: its clock now, plus the slowest joiner's one-way time, plus the jitter, plus a margin) and sends
// `Start` (the tick, the instant on the HOST's clock, the address table). A joiner converts the instant with NetClock::LocalFromRemote, so the peers begin within the clock estimate's error of one
// another. THE WALL CLOCK DECIDES WHEN EACH PEER BEGINS TO RUN TICK `startTick` AND NOTHING ABOUT WHAT A TICK COMPUTES.
//
// DONE. A joiner is Done when it holds `Start`. The host is Done when every joiner has ACKNOWLEDGED it (the channel says so), so it never starts running on a Start that did not arrive. Both objects keep being
// stepped after Done, because the channel is also how a late repeat of `Start` is acknowledged; a game steps them once a frame for as long as it plays (and so has the control channel for what comes next).
//
// FAILED, in words (Failure()): a host that is answered by nobody, a joiner whose channel went dead, a world that differs, a start that did not come. Every wait ends: `timeoutMicros` bounds the whole
// handshake and, through ReliableConfig, each peer.
//
// WHAT IT IS NOT. A handshake and not a lobby: no join after the start, no leaving, no reconnecting, no choosing a slot, no NAT traversal, no relay, no authentication (the seal is a checksum, an address is
// whatever the datagram says, and a hostile peer that knows the protocol id can join: Open question 2 of the card). A peer with ANOTHER protocol id is not answered at all, because its seal cannot be read
// (so it times out), and a game that is full or already started does not answer a late joiner either (it times out, too: a reply would be an answer to a stranger).
//
// WHO BEGINS A CHANNEL. A stranger's packet makes a channel only if it begins at message 0 and that message is a `Hello` (a joiner's first message always is): junk, a stray ack, another game's
// datagram and a `Ping` or a `Report` begin nothing and take no place, so one datagram of junk cannot fill a game of two (the review of round 3 found it). WHAT REMAINS, and is the no-authentication
// limit above and not a defect to repair here: a peer that knows the protocol id and the world hash can send a well-formed `Hello`, be welcomed into a place and then say nothing, and the host's
// handshake fails at its timeout for want of that joiner's report (a `Hello` of another world is turned away and counted against the cap on turned-away peers, not against the places).
// THE START IS SAID TO EVERY JOINER OR TO NONE: a joiner that asked for answers it did not read (its window of 32 unacknowledged messages is full) cannot be handed one, so the host waits for room
// and the timeouts end the wait; it never marks a Start sent that a channel refused.

enum class HandshakeState { Running, Done, Failed };

struct HandshakeConfig {
    uint32_t protocolId{kDefaultProtocolId};
    uint8_t playerCount{2};            // the host's: players in all, itself included, 2 to 16
    uint64_t worldHash{0};             // what this machine loaded; a joiner whose number differs from the host's is rejected
    uint64_t startTick{0};             // the host's: the RUN tick at which the first networked input is needed
    uint64_t marginMicros{50000};      // the host's: added to the planned start
    uint32_t pingRounds{8};            // a joiner's: clock samples taken before it reports, 1 to 32
    uint64_t resendMicros{100000};     // the channel's
    uint64_t timeoutMicros{10000000};  // the whole handshake, and the channel's
};

// What both ends know when it is Done.
struct HandshakeResult {
    uint8_t slot{0};
    uint8_t playerCount{0};
    uint64_t startTick{0};
    uint64_t startAtMicros{0};           // when to begin, on THIS machine's NetTimeSource
    std::vector<Address> peers;          // by slot. The host's entry is the address its joiners dialed; a joiner's own entry is the address the host saw its Hello from
    uint64_t worldHash{0};
    uint64_t decidedAtMicros{0};         // the host: its clock when it chose the start. A joiner: its clock when Start arrived
    uint64_t rttMicros{0};               // the host: the slowest joiner's. A joiner: its own estimate to the host
    uint64_t jitterMicros{0};            // likewise
    int64_t hostOffsetMicros{0};         // a joiner: the host's clock minus its own, as estimated. The host: 0
};

// THE MESSAGES, inside a channel message each (at most 255 bytes, one encoding, strict).
enum class HandshakeType : uint8_t { Hello = 1, Welcome = 2, Reject = 3, Ping = 4, Pong = 5, Report = 6, Start = 7 };
enum class RejectReason : uint8_t { WorldDiffers = 1, Other = 2 };

struct HandshakeMessage {
    HandshakeType type{HandshakeType::Hello};
    uint64_t worldHash{0};              // Hello
    uint8_t slot{0};                    // Welcome
    uint8_t playerCount{0};             // Welcome, Start
    RejectReason reason{RejectReason::Other};   // Reject
    uint64_t t0{0}, t1{0}, t2{0};       // Ping (t0), Pong
    uint64_t rtt{0}, jitter{0};         // Report
    uint64_t startTick{0};              // Start
    uint64_t startAtHost{0};            // Start
    std::vector<Address> peers;         // Start

    bool operator==(const HandshakeMessage& o) const {
        return type == o.type && worldHash == o.worldHash && slot == o.slot && playerCount == o.playerCount && reason == o.reason && t0 == o.t0 && t1 == o.t1 && t2 == o.t2 && rtt == o.rtt &&
               jitter == o.jitter && startTick == o.startTick && startAtHost == o.startAtHost && peers == o.peers;
    }
};

// False (and `out` empty) for a message that cannot be said: a slot or count out of range, a time at or above NetClock::kMaxMicros, a tick at or above 2^62, a peer table that is not `playerCount` long.
bool EncodeHandshakeMessage(const HandshakeMessage& message, std::vector<uint8_t>& out);
// False for anything that is not exactly one encoding of a message (a prefix, a flipped bit that makes another message and not the same bytes, bytes left over, a number out of range).
bool DecodeHandshakeMessage(const uint8_t* data, size_t size, HandshakeMessage& out);

class HandshakeHost {
public:
    // `control` is the transport the channel packets arrive on (TransportDemux::Control(), or a plain transport when nothing else shares it); `time` is borrowed.
    HandshakeHost(Transport& control, const NetTimeSource& time, HandshakeConfig config);
    ~HandshakeHost();
    HandshakeHost(const HandshakeHost&) = delete;
    HandshakeHost& operator=(const HandshakeHost&) = delete;

    // Reads what has come, answers, sends what is due. Once a frame (or a loop with a bounded wait).
    void Step();

    HandshakeState State() const { return m_state; }
    const std::string& Failure() const { return m_failure; }
    const HandshakeResult& Result() const { return m_result; }
    // Joiners welcomed so far, and strangers or joiners turned away (a world that differs).
    size_t Joined() const;
    uint64_t Rejected() const { return m_rejected; }
    // Datagrams that were not a packet of the handshake from a known joiner and did not begin one (another game's, a late joiner's when the game is full, a stranger's ack, a first message that is not a Hello),
    // and the messages of a joiner that could not be read or that only a host sends.
    uint64_t Ignored() const { return m_ignored; }

private:
    struct Joiner;
    void route(const Datagram& datagram);
    void handle(Joiner& joiner, const std::vector<uint8_t>& message);
    void send(Joiner& joiner, const HandshakeMessage& message);
    void maybeStart(uint64_t now);

    Transport& m_control;
    const NetTimeSource& m_time;
    HandshakeConfig m_config;
    HandshakeState m_state{HandshakeState::Running};
    std::string m_failure;
    HandshakeResult m_result;
    std::vector<std::unique_ptr<Joiner>> m_joiners;
    bool m_began{false};
    bool m_startSent{false};
    uint64_t m_beganAt{0};
    uint64_t m_rejected{0};
    uint64_t m_ignored{0};
};

class HandshakeClient {
public:
    // `host` is where the host's control channel is. `control` and `time` as for the host.
    HandshakeClient(Transport& control, const NetTimeSource& time, const Address& host, HandshakeConfig config);
    HandshakeClient(const HandshakeClient&) = delete;
    HandshakeClient& operator=(const HandshakeClient&) = delete;

    void Step();

    HandshakeState State() const { return m_state; }
    const std::string& Failure() const { return m_failure; }
    const HandshakeResult& Result() const { return m_result; }
    const NetClock& Clock() const { return m_clock; }
    // The channel to the host, for a game that goes on to use it for control.
    ReliableChannel& Channel() { return m_channel; }

private:
    void send(const HandshakeMessage& message);
    void handle(const std::vector<uint8_t>& message, uint64_t now);

    Transport& m_control;
    const NetTimeSource& m_time;
    Address m_host;
    HandshakeConfig m_config;
    ReliableChannel m_channel;
    NetClock m_clock;
    HandshakeState m_state{HandshakeState::Running};
    std::string m_failure;
    HandshakeResult m_result;
    bool m_began{false};
    bool m_welcomed{false};
    bool m_reported{false};
    uint64_t m_beganAt{0};
    uint32_t m_pongs{0};
    uint64_t m_pingSentAt{0};
    bool m_pingOutstanding{false};
};

} // namespace Supersonic::Net
