#pragma once

#include "core/Input.hpp"
#include "core/TickInputProvider.hpp"
#include "core/net/NetClock.hpp"
#include "core/net/SyncPacket.hpp"
#include "core/net/TickCommand.hpp"
#include "core/net/Transport.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Supersonic::Net {

// THE INPUT EXCHANGE OF A LOCKSTEP GAME (S26, round 2, step 4): every player sends the input it sampled for each tick, every player collects everyone's, and a tick is handed to the
// simulation only when ALL of them are held. Over datagrams that are lost, doubled, late and out of order, with each player's ticks repeated until the other side says it has them.
//
// WHAT IT IS AND WHAT IT IS NOT. It is the model of a lockstep game and nothing about the game: the payload is the game's own bytes (the engine never looks inside), and the one place a game
// decides what they mean is the compose function. It is not a handshake (the peers' addresses and slots come in the configuration; round 3's reliable channel will fill them), not a
// lobby, not drop-in, not a desync check, not rollback: a player who goes silent leaves the run stalled, and the session REPORTS that and never invents an input for them. The one way out is
// THE AGREED DROP below, which the host (slot 0) starts and every peer ends at the same tick.
//
// THE RULE IT EXISTS FOR: the simulation does not advance without every player's input for the tick. A tick is composed and pushed to the QueuedInputProvider only when every slot's payload for it
// is in the ring, in tick order, never earlier, and never with a placeholder; the provider answers false for a tick that is not there, and the driver's `input-phase` step ends the tick on that.
// The wall clock may decide WHEN a tick runs (the session reads its NetTimeSource at Pump, for stamps, resend and ack intervals, stall durations and silence) and none of it reaches what a tick
// computes: a datagram's arrival time reaches the simulation only as which tick is complete.
//
// WHAT THE RULE DOES NOT COVER (round 2's review pass; measured against the real driver by test_simdriver's stall-history case, held and not repaired). The session makes a tick's INPUT a function of the
// tick. It cannot make the WORLD a function of the ticks alone, because the engine's frame still reaches a tick or a checkpoint in three ways, and a lockstep game has to know them:
//   - H1 (HU17): a collider under a PARENT that moves reads the parent's cached world matrix as the last FRAME left it, so the same ticks run in other frames (a refused tick, a burst of catch-up ticks,
//     a machine at another frame rate) are another world. On tests/smoke/driver_parented.scene every stall history tried gave another hash at some tick; MainScene's hash at every tick was the unstalled
//     run's for all of them. A world with such a collider is NOT lockstep-safe until H1 is repaired, which is a Behaviour change that re-pins the corpus's K9 to K12 and so is not this item's.
//   - H3 (HU17): the hash of the world AFTER a frame (SimulationHost::Hash, a run's final checkpoint) reads the DRAWN pose of an interpolated entity, which is the last frame's alpha. Two peers whose
//     hashes agree at every tick can differ after their last frame: compare checkpoints taken INSIDE a tick (a layer's OnFixedUpdate, the recording's checkpoint lines), never a hash after RunFrame.
//   - A tick the provider REFUSES has already spent its frame's latches (core/TickInputProvider.hpp): the game reads the local player's LEVELS (Input::IsDown, GetAxis) for the tick it pushes,
//     never the latched edges of a tick that may be refused.
//
// THE FRAME. The game calls Pump(runTick) at the top of the frame (receive, compose, send) and again after the frame's ticks (so what those ticks pushed goes out in the same frame); Pump is
// idempotent, because every send is gated by new data or an interval. Between them, for every tick it is about to run, the game calls PushLocal with the bytes of the local player's input
// for that tick, which are scheduled `inputDelayTicks` ahead. The game samples the local player from LEVEL reads (Input::IsDown, GetAxis) before the tick, never from the latched edges of a
// tick that may be refused: a refused tick has already spent the frame's latches (core/TickInputProvider.hpp, measured by test_simdriver).
//
// PushLocal's FALSE IS FLOW CONTROL, not an error (round 3, found by tools/verify-net-udp.sh: one run in four of two processes deadlocked at tick 255). The stream is bounded to a ring (255 ticks) ahead of
// the slowest ack; when it is full the push is refused and counted (`localRefused`), and the acks that make room arrive in a later Pump. So a game pushes AFTER EVERY PUMP as well as after every tick: a game
// that pushes only from inside a tick has nothing to push from once the tick is waiting for ITS OWN input (tests/NetPeer.hpp's TopUpLocal is the loop). `sink` is borrowed for as long as the session is
// Pumped: a QueuedInputProvider handed to RecordingSession::SetInputProvider (or SetRecordableInputProvider) is freed with the host, so a game that pumps after its host is gone (a linger at the end, to repeat a datagram the other
// peer lost) does it from a layer's OnDetach, while the host is whole, as net_peer_host does.
//
// THE LOCAL INPUT DELAY is each player's own and is not agreed: the input sampled while the run is at tick t is for tick t + delay, and the ticks [startTick, startTick + delay) are neutral
// (empty payloads) for this player, made by the session and sent like any other. A player with a worse link chooses a larger delay and costs nobody else a tick.
//
// THE RING. Per player, kRingTicks cells indexed by tick % kRingTicks and tagged with the tick; a tick is taken from the lowest tick not yet composed up to kRingTicks - 1 ahead of it and no
// further. FIRST WINS: a tick that is already held is kept (a repeat that DIFFERS is counted as a conflict and never applied). Everything that arrives is checked in this order: the seal (and with it
// the size), the kind, a slot that is below the player count and is not the local one, the SOURCE ADDRESS equal to the one the configuration gives that slot (the seal is a checksum and not
// authentication, and a slot is the sender's own word; a datagram from another address, or naming another player's slot, is refused and counted), and then each tick (before the start, already
// composed, or past the window: ignored and counted).
//
// REDUNDANCY AND ACK. To each peer the session sends, whenever there is a new local tick or `resendMicros` has passed with anything unacked, the NEWEST window [max(needed, newest - R + 1), newest]
// (R = redundancy, at most 16), where `needed` is what the peer last acked, so a datagram lost on the way costs nothing when the next one repeats it; and, when the peer is more than R behind, the
// OLDEST window [needed, needed + R - 1] once per `resendMicros`, so a long loss still closes. A window that does not fit a datagram is cut (the newest window keeps its newest ticks, the oldest
// its oldest). The peer's ack comes back in a SyncPacket (ack and clock samples in one datagram), sent when an ack has advanced (at most once per `ackMicros`) and at least every `syncMicros`.
// Local payloads are kept until every peer has acked them, which is also the flow control: PushLocal fails when the stream is a ring ahead of the slowest ack.
//
// THE PATH'S MTU IS NOT KNOWN TO THE SESSION, which cuts a window to kMaxDatagramBytes (1,200) and to nothing smaller. A path whose MTU is below the datagram a window needs (a LinkProfile's `mtuBytes`; a
// real path's, round 3) drops every such window, and a game whose payload times redundancy does not fit it never completes a tick: the window is about 16 bytes plus one length byte and the payload for each
// of its `redundancy` ticks (the proof's one-byte payloads at 16 ticks are about 50 bytes), so size the two against the path, or lower `redundancy`.
//
// THE ECHO of the clock exchange is the newest sync the peer sent, by the peer's own stamp. A stamp that is not a time (past NetClock::kMaxMicros) is never the newest, so one such sync cannot pin the echo;
// a peer whose clock is set back INSIDE the range is, by that rule, not echoed until it passes the old stamp (held, not repaired: a clock is monotonic and a peer that starts over is a new session).

// THE AGREED DROP (HS16). A player who has stopped can be taken out, and every peer must take it out at the same tick or their worlds part. Only the host (slot 0) starts it, and never for
// itself (a host that goes silent stalls everyone: there is no host migration). RequestDrop isolates the slot: nothing more is taken from it or sent to it. The host says so in its sync
// packets with what it holds of that player's stream; every peer that reads it isolates the slot too and says what IT holds. When the host has heard from all of them it chooses THE CUT,
// the highest of those holdings, and every tick below it is real for everybody (a peer that lacks some is sent them by a peer that has them, as input packets naming the dropped slot, taken
// only while that slot is being dropped and only from another player's address) and every tick from it on is empty for that player. No peer can have composed a tick at or after the cut with
// that player's bytes, because it composes a tick only when it holds them and nobody held one there. Holdings differ by no more than the ticks in flight, far inside the ring. A second player
// may be dropped while the first drop is running; a player being dropped is no longer asked about another. If that second player was the only one holding up to the cut, the host lowers the cut
// to what those left hold, once each of them has said it knows of both drops (so it takes nothing more from the second): none of them can have composed past it. A player that isolates a slot
// forgets the ticks of it that it holds beyond a gap, so that what it holds only grows with what another player who stays has. The dropped player, if it is still listening, reads the host's word and Removed()
// is true from then on. The `policy` byte is the game's own and travels with the cut.
struct LockstepConfig {
    uint8_t localSlot{0};
    uint8_t playerCount{2};                  // 2 to 16
    uint64_t startTick{0};                   // the RUN tick at which the first networked input is needed (the agreed start). At 1,024 or more it costs ONE stall frame (counted) at the start: see composeRefused
    uint32_t inputDelayTicks{2};             // 0 to kMaxInputDelayTicks
    uint32_t redundancy{16};                 // payloads in a window, 1 to kMaxRedundancy
    uint32_t protocolId{kDefaultProtocolId};
    uint64_t resendMicros{50000};            // a window is repeated no oftener than this while anything is unacked
    uint64_t syncMicros{100000};             // a sync packet at least this often
    uint64_t ackMicros{16000};               // an advanced ack is sent no oftener than this
    uint64_t silenceMicros{0};               // a peer not heard from for this long is REPORTED silent; 0 never
    std::vector<Address> peers;              // by slot: playerCount addresses, the local slot's unused
};

// What the run is waiting for, as of the last Pump. It is about the INPUT's availability, not the pacer's debt.
struct StallReport {
    bool stalled{false};              // the tick the run needs next is not complete
    uint64_t tick{0};                 // that tick (the lowest not yet composed)
    uint32_t missingSlots{0};         // bit s set: slot s has not supplied `tick`
    uint32_t frames{0};               // consecutive Pumps stalled, now
    uint64_t micros{0};               // from the first stalled Pump of this episode to the last one, now
    uint64_t episodes{0};             // stalls begun, ever
    uint64_t framesTotal{0};          // Pumps stalled, ever
    uint64_t microsTotal{0};          // time stalled, ever: an episode counts from its first stalled Pump to the first Pump that is not
    uint32_t longestFrames{0};
    uint64_t longestMicros{0};
    uint32_t silentSlots{0};          // bit s set: nothing heard from slot s for silenceMicros
};

struct LockstepCounters {
    uint64_t datagramsReceived{0};
    uint64_t inputPackets{0};         // accepted input packets
    uint64_t syncPackets{0};          // accepted sync packets
    uint64_t refusedMalformed{0};     // seal, size, version, kind, body
    uint64_t refusedSource{0};        // a slot that is out of range, is the local one, or whose source address is not the configured one
    uint64_t ticksStored{0};
    uint64_t ticksDuplicate{0};       // a tick already held, the same bytes
    uint64_t ticksConflict{0};        // a tick already held, other bytes: never applied
    uint64_t ticksStale{0};           // below the lowest tick not yet composed
    uint64_t ticksAhead{0};           // past the ring's window
    uint64_t ticksBeforeStart{0};
    uint64_t composed{0};             // ticks pushed to the provider
    uint64_t composeRefused{0};       // pushes the provider refused, tried again at every Pump. A tick below the provider's floor or already queued there, or one past its window of 1,024: and a provider that
                                      // has not yet been asked for a tick has its window at 0, so a run that begins at a start tick of 1,024 or more is refused until the driver's first BeginTick (a
                                      // refusal moves the window to that tick), which is one frame that the report counts as stalled
    uint64_t localPushed{0};
    uint64_t localRefused{0};         // PushLocal answered false
    uint64_t inputPacketsSent{0};
    uint64_t syncPacketsSent{0};
    uint64_t bytesSent{0};
    uint64_t ackBeyondNewest{0};      // a peer acked a tick that was never scheduled: clamped
    uint64_t relayPacketsSent{0};     // ticks of a dropped player sent on to a peer that lacked them
    uint64_t relayedTicks{0};         // ticks of a dropped player stored from another peer
    uint64_t refusedDropped{0};       // a packet from a player being dropped, or naming one from an address that may not
};

class LockstepSession {
public:
    // How many ticks a player's ring holds, and so how far ahead of the lowest uncomposed tick a tick is taken.
    static constexpr size_t kRingTicks = 256;
    // Datagrams taken out of the transport by one Pump; the rest wait for the next.
    static constexpr size_t kMaxReceivePerPump = 512;

    // What turns the players' payloads for a tick into what the tick is handed: `payloads[slot]` is the bytes that player sent for `tick` (empty for a tick before their first input). The one
    // place a game decides what its bytes mean; it must be a pure function of its arguments, as every peer runs it on the same bytes.
    using ComposeFn = std::function<Input::TickInput(uint64_t tick, const std::vector<std::vector<uint8_t>>& payloads)>;

    // `transport`, `time` and `sink` are borrowed and must outlive the session (or its last Pump). `sink` is the provider the run is fed from (RecordingSession::SetInputProvider, or
    // SetRecordableInputProvider for a run that may be recorded, takes ownership of a provider, so a game keeps a pointer to it, as test_replay does). A configuration that is out of range leaves the session inert and Problem() says why.
    LockstepSession(Transport& transport, const NetTimeSource& time, QueuedInputProvider& sink, LockstepConfig config, ComposeFn compose);

    bool Valid() const { return m_problem.empty(); }
    const std::string& Problem() const { return m_problem; }

    // Schedules the local player's input for the next unscheduled tick (the first is startTick + inputDelayTicks). False, and counted, for a payload over kMaxPayloadBytes, for a stream that is a
    // ring ahead of the slowest ack or of the lowest uncomposed tick, and for an inert session.
    bool PushLocal(const std::vector<uint8_t>& payload);
    // The tick the next PushLocal is for.
    uint64_t NextLocalTick() const { return m_localNext; }

    // Whether the run, at `runTick`, still needs a local payload scheduled: the stream is to reach runTick + inputDelayTicks. A game pushes while this is true, before the tick it is about to run.
    bool NeedsLocal(uint64_t runTick) const { return m_problem.empty() && m_localNext <= runTick + m_config.inputDelayTicks; }

    // Receive, compose, send, report. `runTick` is the run's tick (SimulationClock::runTick), which is what a stall is measured against: one Pump is one frame of the report.
    void Pump(uint64_t runTick);
    // Send only (what a frame's ticks pushed, and what is due again): no receive, no report, so a frame that pumps at its top and flushes after its ticks counts once.
    void Flush();

    // Starts the agreed drop of `slot` (above). False, and nothing changed, unless this is slot 0 and `slot` is another player that is not already being dropped.
    bool RequestDrop(uint8_t slot, uint8_t policy);
    // Whether `slot` is being or has been dropped; the first tick it says nothing for, once the host has chosen it; and the byte the host sent with it.
    bool Dropping(uint8_t slot) const { return slot < m_drops.size() && m_drops[slot].active; }
    std::optional<uint64_t> DroppedFrom(uint8_t slot) const {
        if (!Dropping(slot) || !m_drops[slot].hasCut) return std::nullopt;
        return m_drops[slot].cut;
    }
    uint8_t DroppedPolicy(uint8_t slot) const { return static_cast<uint8_t>(Dropping(slot) ? m_drops[slot].policy : 0); }
    // The host has dropped this player.
    bool Removed() const { return m_removed; }

    // Whether every player's payload for `tick` is held, or the tick has already been composed.
    bool Complete(uint64_t tick) const;
    // The lowest tick not yet composed; and, per REMOTE slot, the lowest tick of theirs not yet held contiguously (the ack that goes out). The local slot's entry is not kept: it reads startTick.
    uint64_t ComposedThrough() const { return m_floor; }
    uint64_t NextNeeded(uint8_t slot) const { return slot < m_nextNeeded.size() ? m_nextNeeded[slot] : 0; }
    // What a REMOTE peer has acked of this player's stream (the local slot's entry is not kept either: it reads startTick). NextLocalTick() is where this player's own stream stands.
    uint64_t PeerAck(uint8_t slot) const { return slot < m_peerAck.size() ? m_peerAck[slot] : 0; }

    const StallReport& Report() const { return m_report; }
    const LockstepCounters& Counters() const { return m_counters; }
    const NetClock& Clock(uint8_t slot) const;
    const LockstepConfig& Config() const { return m_config; }

private:
    struct Cell {
        uint64_t tick{0};
        bool present{false};
        std::vector<uint8_t> payload;
    };
    struct Drop {
        bool active{false};
        bool hasCut{false};
        uint64_t cut{0};
        uint8_t policy{0};
        std::vector<uint64_t> have;          // by slot: what that player said it holds of this one ...
        std::vector<bool> heard;             // ... and whether it has said
        std::vector<uint64_t> relayedFrom;   // by slot: where the last relay to that player began ...
        std::vector<uint64_t> relayedAt;     // ... and when
    };
    struct Peer {
        uint32_t knows{0};          // bit s set: a sync of theirs has listed the drop of slot s
        bool news{false};           // something of a drop changed: say so soon
        bool inputSent{false};
        bool gapSent{false};
        bool syncSent{false};
        uint64_t lastHeard{0};
        uint64_t lastInputSent{0};
        uint64_t lastGapSent{0};
        uint64_t lastSync{0};
        uint64_t newestSent{0};
        uint64_t lastAckSent{0};
        bool dupSeen{false};        // the peer repeated what we hold: our ack did not reach it (or has not yet)
        bool hasEcho{false};
        uint64_t echoSentAt{0};     // the last sync's sentAt from this peer (its clock) ...
        uint64_t echoRecvAt{0};     // ... and when it arrived (ours)
        bool haveSample{false};
        uint64_t lastSampleEcho{0};
    };

    Cell& cell(uint8_t slot, uint64_t tick) { return m_ring[slot][static_cast<size_t>(tick % kRingTicks)]; }
    const Cell& cell(uint8_t slot, uint64_t tick) const { return m_ring[slot][static_cast<size_t>(tick % kRingTicks)]; }
    bool holds(uint8_t slot, uint64_t tick) const;
    // The tick is in the ring (not a tick that is empty because its player was dropped).
    bool stored(uint8_t slot, uint64_t tick) const {
        const Cell& c = cell(slot, tick);
        return c.present && c.tick == tick;
    }
    // A player another player's drop is counted with: not the local one, not the one being dropped, and not itself being dropped.
    bool participant(uint8_t slot, uint8_t dropped) const { return slot != m_config.localSlot && slot != dropped && !Dropping(slot); }
    void startDrop(uint8_t slot, uint8_t policy);
    void settleDrops();
    void tellNews();
    void relay(uint64_t now);
    void storeTicks(uint8_t slot, const InputPacket& packet, bool relayed);
    bool bindSlot(const Address& from, uint8_t slot, uint64_t now);
    void receiveAll(uint64_t now);
    void handleInput(const Address& from, const InputPacket& packet, uint64_t now);
    void handleSync(const Address& from, const SyncPacket& packet, uint64_t now);
    void trimLocal();
    void compose();
    void sendAll(uint64_t now);
    // The window [first, last] of this player's stream as one sealed datagram, shrunk until it fits: from the OLD end (keepNewest) or the NEW end. `first` and `last` come back as what was kept;
    // false for a window with nothing left (a payload cannot be larger than a datagram holds, so this is only an empty range).
    bool window(uint64_t& first, uint64_t& last, bool keepNewest, std::vector<uint8_t>& bytes) const;
    void sendBytes(uint8_t slot, const std::vector<uint8_t>& bytes);
    void sendSync(uint8_t slot, uint64_t now);
    void updateReport(uint64_t runTick, uint64_t now);
    const std::vector<uint8_t>& localPayload(uint64_t tick) const;

    Transport& m_transport;
    const NetTimeSource& m_time;
    QueuedInputProvider& m_sink;
    LockstepConfig m_config;
    ComposeFn m_compose;
    std::string m_problem;

    std::vector<std::vector<Cell>> m_ring;      // [slot][tick % kRingTicks]
    std::vector<uint64_t> m_nextNeeded;         // per slot: the lowest tick not yet held contiguously (the local slot's entry is never updated or read: it stays at startTick, and the local stream is m_localBase to m_localNext)
    std::vector<uint64_t> m_peerAck;            // per slot: what that peer has acked of this player's stream
    std::vector<Peer> m_peers;
    std::vector<Drop> m_drops;                  // by slot
    bool m_removed{false};
    std::vector<NetClock> m_clocks;
    uint64_t m_floor{0};                        // the lowest tick not yet composed
    std::deque<std::vector<uint8_t>> m_local;   // this player's payloads from m_localBase (the slowest ack) to m_localNext
    uint64_t m_localBase{0};
    uint64_t m_localNext{0};

    StallReport m_report;
    bool m_wasStalled{false};
    uint64_t m_episodeStart{0};
    uint64_t m_closedMicros{0};
    LockstepCounters m_counters;
};

} // namespace Supersonic::Net
