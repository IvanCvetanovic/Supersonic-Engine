#include "core/net/LockstepSession.hpp"

#include <algorithm>
#include <utility>

namespace Supersonic::Net {

namespace {

// `now` less `then`, and 0 when the clock has not moved forward (a clock that is handed back must not make an interval of 2^64).
uint64_t since(uint64_t now, uint64_t then) {
    return now >= then ? now - then : 0;
}

// The farthest a start tick may be: far enough that a run of any length never reaches the end of the 64-bit tick, near enough that ticks added to it do not wrap.
constexpr uint64_t kMaxStartTick = uint64_t(1) << 62;

} // namespace

LockstepSession::LockstepSession(Transport& transport, const NetTimeSource& time, QueuedInputProvider& sink, LockstepConfig config, ComposeFn compose)
    : m_transport(transport), m_time(time), m_sink(sink), m_config(std::move(config)), m_compose(std::move(compose)) {
    const LockstepConfig& c = m_config;
    if (c.playerCount < 2 || c.playerCount > kMaxSlots) {
        m_problem = "playerCount must be 2 to 16";
    } else if (c.localSlot >= c.playerCount) {
        m_problem = "localSlot must be below playerCount";
    } else if (c.inputDelayTicks > kMaxInputDelayTicks) {
        m_problem = "inputDelayTicks must be at most 32";
    } else if (c.redundancy < 1 || c.redundancy > kMaxRedundancy) {
        m_problem = "redundancy must be 1 to 16";
    } else if (c.startTick > kMaxStartTick) {
        m_problem = "startTick is past 2^62";
    } else if (c.resendMicros == 0 || c.syncMicros == 0) {
        m_problem = "resendMicros and syncMicros must not be 0";
    } else if (c.peers.size() != c.playerCount) {
        m_problem = "peers must hold one address for each player";
    } else {
        // Two other players on one address could not be told apart: the address is what says who a datagram is from.
        for (size_t a = 0; a < c.peers.size() && m_problem.empty(); ++a) {
            if (a == c.localSlot) continue;
            for (size_t b = a + 1; b < c.peers.size(); ++b) {
                if (b != c.localSlot && c.peers[a] == c.peers[b]) {
                    m_problem = "two players share an address";
                    break;
                }
            }
        }
    }
    if (!m_problem.empty()) return;

    const size_t players = c.playerCount;
    m_ring.assign(players, std::vector<Cell>(kRingTicks));
    m_nextNeeded.assign(players, c.startTick);
    m_peerAck.assign(players, c.startTick);
    m_peers.assign(players, Peer{});
    m_drops.assign(players, Drop{});
    m_clocks.assign(players, NetClock{});
    m_floor = c.startTick;
    m_localBase = c.startTick;
    m_localNext = c.startTick;
    // The ticks before the first real input are neutral, which is an empty payload, and are sent like any other.
    for (uint32_t i = 0; i < c.inputDelayTicks; ++i) {
        m_local.emplace_back();
        ++m_localNext;
    }
    const uint64_t now = m_time.NowMicros();
    for (Peer& peer : m_peers) {
        peer.lastHeard = now;
        peer.lastAckSent = c.startTick;
    }
}

const NetClock& LockstepSession::Clock(uint8_t slot) const {
    static const NetClock none;
    return slot < m_clocks.size() ? m_clocks[slot] : none;
}

bool LockstepSession::holds(uint8_t slot, uint64_t tick) const {
    if (slot == m_config.localSlot) return tick >= m_localBase && tick < m_localNext;
    if (m_drops[slot].active && m_drops[slot].hasCut && tick >= m_drops[slot].cut) return true;   // from the cut on the player says nothing
    return stored(slot, tick);
}

const std::vector<uint8_t>& LockstepSession::localPayload(uint64_t tick) const {
    return m_local[static_cast<size_t>(tick - m_localBase)];
}

bool LockstepSession::Complete(uint64_t tick) const {
    if (!Valid()) return false;
    if (tick < m_floor) return true;
    if (tick - m_floor >= kRingTicks) return false;
    for (uint8_t slot = 0; slot < m_config.playerCount; ++slot)
        if (!holds(slot, tick)) return false;
    return true;
}

bool LockstepSession::PushLocal(const std::vector<uint8_t>& payload) {
    if (!Valid() || payload.size() > kMaxPayloadBytes || m_localNext - m_localBase >= kRingTicks - 1) {
        ++m_counters.localRefused;
        return false;
    }
    m_local.push_back(payload);
    ++m_localNext;
    ++m_counters.localPushed;
    compose();
    return true;
}

void LockstepSession::Pump(uint64_t runTick) {
    if (!Valid()) return;
    const uint64_t now = m_time.NowMicros();
    receiveAll(now);
    compose();
    sendAll(now);
    updateReport(runTick, now);
}

void LockstepSession::Flush() {
    if (!Valid()) return;
    sendAll(m_time.NowMicros());
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Receive
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void LockstepSession::receiveAll(uint64_t now) {
    for (size_t taken = 0; taken < kMaxReceivePerPump; ++taken) {
        Datagram datagram;
        if (!m_transport.Receive(datagram)) break;
        ++m_counters.datagramsReceived;
        InputPacket input;
        const DecodeStatus status = DecodeInputPacket(datagram.bytes.data(), datagram.bytes.size(), m_config.protocolId, input);
        if (status == DecodeStatus::Ok) {
            handleInput(datagram.from, input, now);
            continue;
        }
        // A sealed packet of another kind is the sync packet's to read; anything else that does not decode is not a packet of this game.
        if (status == DecodeStatus::BadKind) {
            SyncPacket sync;
            if (DecodeSyncPacket(datagram.bytes.data(), datagram.bytes.size(), m_config.protocolId, sync) == DecodeStatus::Ok) {
                handleSync(datagram.from, sync, now);
                continue;
            }
        }
        ++m_counters.refusedMalformed;
    }
}

bool LockstepSession::bindSlot(const Address& from, uint8_t slot, uint64_t now) {
    // The slot is the sender's own word and the seal a checksum: a packet is from the player it names only if it came from the address that player was given.
    if (slot >= m_config.playerCount || slot == m_config.localSlot || from != m_config.peers[slot]) {
        ++m_counters.refusedSource;
        return false;
    }
    m_peers[slot].lastHeard = now;
    return true;
}

void LockstepSession::handleInput(const Address& from, const InputPacket& packet, uint64_t now) {
    if (Dropping(packet.slot)) {
        // Only a relay from a player that stays may speak for one that is being dropped, and it speaks of the ticks it holds.
        for (uint8_t slot = 0; slot < m_config.playerCount; ++slot) {
            if (participant(slot, packet.slot) && from == m_config.peers[slot]) {
                m_peers[slot].lastHeard = now;
                ++m_counters.inputPackets;
                storeTicks(packet.slot, packet, true);
                return;
            }
        }
        ++m_counters.refusedDropped;
        return;
    }
    if (!bindSlot(from, packet.slot, now)) return;
    ++m_counters.inputPackets;
    storeTicks(packet.slot, packet, false);
}

void LockstepSession::storeTicks(uint8_t slot, const InputPacket& packet, bool relayed) {
    Peer& peer = m_peers[slot];
    const uint64_t needed = m_nextNeeded[slot];
    for (size_t k = 0; k < packet.payloads.size(); ++k) {
        const uint64_t tick = packet.newestTick - k;
        if (tick < m_config.startTick) {
            ++m_counters.ticksBeforeStart;
            continue;
        }
        if (tick < m_floor) {
            // Repeating what has been composed: the sender did not get my ack.
            ++m_counters.ticksStale;
            peer.dupSeen = true;
            continue;
        }
        if (tick - m_floor >= kRingTicks) {
            ++m_counters.ticksAhead;
            continue;
        }
        // Nothing past the cut of a dropped player is wanted: from there on it says nothing.
        if (relayed && m_drops[slot].hasCut && tick >= m_drops[slot].cut) continue;
        Cell& c = cell(slot, tick);
        if (c.present && c.tick == tick) {
            // FIRST WINS. The same bytes again is what redundancy and a doubling link make; other bytes are counted and never applied.
            if (c.payload == packet.payloads[k]) {
                ++m_counters.ticksDuplicate;
                peer.dupSeen = true;
            } else {
                ++m_counters.ticksConflict;
            }
            continue;
        }
        c.present = true;
        c.tick = tick;
        c.payload = packet.payloads[k];
        ++m_counters.ticksStored;
        if (relayed) ++m_counters.relayedTicks;
    }
    // The ack is the first tick of theirs not held, with everything below it held.
    while (stored(slot, m_nextNeeded[slot])) ++m_nextNeeded[slot];
    if (relayed && m_nextNeeded[slot] != needed) tellNews();
}

void LockstepSession::handleSync(const Address& from, const SyncPacket& packet, uint64_t now) {
    if (Dropping(packet.slot)) {
        ++m_counters.refusedDropped;
        return;
    }
    if (!bindSlot(from, packet.slot, now)) return;
    ++m_counters.syncPackets;
    Peer& peer = m_peers[packet.slot];

    // THE DROPS the sender sees. Only the host starts one or chooses its cut; every participant says what it holds.
    for (const SyncDrop& d : packet.drops) {
        if (d.slot < m_config.playerCount) peer.knows |= uint32_t(1) << d.slot;
        if (d.slot == m_config.localSlot) {
            if (packet.slot == 0) m_removed = true;
            continue;
        }
        if (d.slot >= m_config.playerCount || d.slot == 0 || d.slot == packet.slot) continue;
        Drop& drop = m_drops[d.slot];
        if (!drop.active) {
            if (packet.slot != 0) continue;
            startDrop(d.slot, d.policy);
        }
        drop.have[packet.slot] = drop.heard[packet.slot] ? std::max(drop.have[packet.slot], d.have) : d.have;
        drop.heard[packet.slot] = true;
        // The host's cut, or a lower one: it comes down when the only player holding up to it is dropped too.
        if (packet.slot == 0 && d.hasCut && (!drop.hasCut || d.cut < drop.cut)) {
            drop.hasCut = true;
            drop.cut = d.cut;
            drop.policy = d.policy;
            tellNews();
        }
    }

    // THE ACK moves forward only (a late datagram carries an old one), and cannot go past what was scheduled.
    uint64_t ack = packet.nextNeeded;
    if (ack > m_localNext) {
        ++m_counters.ackBeyondNewest;
        ack = m_localNext;
    }
    if (ack > m_peerAck[packet.slot]) {
        m_peerAck[packet.slot] = ack;
        trimLocal();
    }

    // THE CLOCK. The echo is the last sync I sent that the sender received, in the sender's own words: the four times of a round trip, once for each echo.
    if (packet.hasEcho && (!peer.haveSample || packet.echoSentAt != peer.lastSampleEcho)) {
        ClockSample sample;
        sample.t0 = packet.echoSentAt;
        sample.t1 = packet.echoRecvAt;
        sample.t2 = packet.sentAt;
        sample.t3 = now;
        if (m_clocks[packet.slot].AddSample(sample)) {
            peer.haveSample = true;
            peer.lastSampleEcho = packet.echoSentAt;
        }
    }
    // What I echo back is the NEWEST sync of theirs (a datagram that arrives late must not take the echo back to an older one). A stamp that is not a time (past NetClock::kMaxMicros, which no clock
    // sample may hold) is never the newest: nothing could be newer than 2^64 - 1, so one such sync would pin the echo for ever and the peer's clock would never take another sample.
    if (packet.sentAt <= NetClock::kMaxMicros && (!peer.hasEcho || packet.sentAt > peer.echoSentAt)) {
        peer.hasEcho = true;
        peer.echoSentAt = packet.sentAt;
        peer.echoRecvAt = now;
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Compose
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The agreed drop
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

bool LockstepSession::RequestDrop(uint8_t slot, uint8_t policy) {
    if (!Valid() || m_config.localSlot != 0 || slot == 0 || slot >= m_config.playerCount || Dropping(slot)) return false;
    startDrop(slot, policy);
    return true;
}

void LockstepSession::startDrop(uint8_t slot, uint8_t policy) {
    Drop& drop = m_drops[slot];
    const size_t players = m_config.playerCount;
    drop.active = true;
    drop.policy = policy;
    drop.have.assign(players, 0);
    drop.heard.assign(players, false);
    drop.relayedFrom.assign(players, 0);
    drop.relayedAt.assign(players, 0);
    // What is held beyond a gap is forgotten: from here what this player holds of it grows only with what another one has (THE AGREED DROP).
    for (Cell& c : m_ring[slot])
        if (c.present && c.tick >= m_nextNeeded[slot]) c.present = false;
    tellNews();
    trimLocal();
}

void LockstepSession::tellNews() {
    for (Peer& peer : m_peers) peer.news = true;
}

void LockstepSession::settleDrops() {
    if (m_config.localSlot != 0) return;
    uint32_t dropping = 0;
    for (uint8_t slot = 1; slot < m_config.playerCount; ++slot)
        if (m_drops[slot].active) dropping |= uint32_t(1) << slot;
    for (uint8_t slot = 1; slot < m_config.playerCount; ++slot) {
        Drop& drop = m_drops[slot];
        if (!drop.active) continue;
        uint64_t highest = m_nextNeeded[slot];
        bool all = true;
        for (uint8_t other = 0; other < m_config.playerCount && all; ++other) {
            if (!participant(other, slot)) continue;
            // A chosen cut comes down only on the word of players who take nothing more from anybody now being dropped.
            if (!drop.heard[other] || (drop.hasCut && (m_peers[other].knows & dropping) != dropping)) all = false;
            else highest = std::max(highest, drop.have[other]);
        }
        if (!all || (drop.hasCut && highest >= drop.cut)) continue;
        drop.hasCut = true;
        drop.cut = highest;
        tellNews();
    }
}

void LockstepSession::relay(uint64_t now) {
    for (uint8_t dropped = 0; dropped < m_config.playerCount; ++dropped) {
        Drop& drop = m_drops[dropped];
        if (!drop.active || !drop.hasCut) continue;
        const uint64_t limit = std::min(m_nextNeeded[dropped], drop.cut);
        for (uint8_t slot = 0; slot < m_config.playerCount; ++slot) {
            if (!participant(slot, dropped) || !drop.heard[slot] || drop.have[slot] >= limit) continue;
            const uint64_t first = drop.have[slot];
            if (first == drop.relayedFrom[slot] && drop.relayedAt[slot] != 0 && since(now, drop.relayedAt[slot]) < m_config.resendMicros) continue;
            uint64_t last = std::min(first + m_config.redundancy, limit) - 1;
            std::vector<uint8_t> bytes;
            for (;;) {
                InputPacket packet;
                packet.slot = dropped;
                packet.newestTick = last;
                bool whole = true;
                for (uint64_t tick = last + 1; tick > first && whole; --tick) {
                    if (stored(dropped, tick - 1)) packet.payloads.push_back(cell(dropped, tick - 1).payload);
                    else whole = false;
                }
                if (whole && EncodeInputPacket(packet, m_config.protocolId, bytes)) break;
                bytes.clear();
                if (last == first) break;
                --last;   // too big for a datagram, or older than the ring holds: ask for less
            }
            if (bytes.empty()) continue;
            sendBytes(slot, bytes);
            ++m_counters.relayPacketsSent;
            drop.relayedFrom[slot] = first;
            drop.relayedAt[slot] = now == 0 ? 1 : now;
        }
    }
}

void LockstepSession::trimLocal() {
    uint64_t limit = m_floor;
    for (uint8_t slot = 0; slot < m_config.playerCount; ++slot)
        if (slot != m_config.localSlot && !Dropping(slot)) limit = std::min(limit, m_peerAck[slot]);
    while (m_localBase < limit && !m_local.empty()) {
        m_local.pop_front();
        ++m_localBase;
    }
}

void LockstepSession::compose() {
    const size_t players = m_config.playerCount;
    settleDrops();
    // THE RULE: a tick is composed only when EVERY player's payload for it is held, in tick order, and never with a payload that is not theirs.
    while (Complete(m_floor)) {
        std::vector<std::vector<uint8_t>> payloads(players);
        for (uint8_t slot = 0; slot < players; ++slot) {
            if (slot == m_config.localSlot) payloads[slot] = localPayload(m_floor);
            else if (const std::optional<uint64_t> cut = DroppedFrom(slot); !cut || m_floor < *cut) payloads[slot] = cell(slot, m_floor).payload;
        }
        Input::TickInput input = m_compose ? m_compose(m_floor, payloads) : Input::TickInput{};
        if (!m_sink.Push(m_floor, std::move(input))) {
            ++m_counters.composeRefused;
            break;
        }
        ++m_counters.composed;
        ++m_floor;
    }
    trimLocal();
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Send
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

bool LockstepSession::window(uint64_t& first, uint64_t& last, bool keepNewest, std::vector<uint8_t>& bytes) const {
    while (first <= last) {
        InputPacket packet;
        packet.slot = m_config.localSlot;
        packet.newestTick = last;
        for (uint64_t tick = last + 1; tick > first; --tick) packet.payloads.push_back(localPayload(tick - 1));
        if (EncodeInputPacket(packet, m_config.protocolId, bytes)) return true;
        // Too big for a datagram: drop from the end the caller can spare.
        if (keepNewest) {
            ++first;
        } else {
            if (last == 0) break;
            --last;
        }
    }
    bytes.clear();
    return false;
}

void LockstepSession::sendBytes(uint8_t slot, const std::vector<uint8_t>& bytes) {
    if (m_transport.Send(m_config.peers[slot], bytes.data(), bytes.size())) m_counters.bytesSent += bytes.size();
}

void LockstepSession::sendSync(uint8_t slot, uint64_t now) {
    Peer& peer = m_peers[slot];
    SyncPacket packet;
    packet.slot = m_config.localSlot;
    packet.nextNeeded = m_nextNeeded[slot];
    packet.sentAt = now;
    for (uint8_t dropped = 0; dropped < m_config.playerCount; ++dropped) {
        const Drop& drop = m_drops[dropped];
        if (drop.active) packet.drops.push_back(SyncDrop{dropped, m_nextNeeded[dropped], drop.hasCut, drop.hasCut ? drop.cut : 0, drop.policy});
    }
    if (peer.hasEcho) {
        packet.hasEcho = true;
        packet.echoSentAt = peer.echoSentAt;
        packet.echoRecvAt = peer.echoRecvAt;
    }
    std::vector<uint8_t> bytes;
    if (!EncodeSyncPacket(packet, m_config.protocolId, bytes)) return;
    sendBytes(slot, bytes);
    ++m_counters.syncPacketsSent;
    peer.syncSent = true;
    peer.lastSync = now;
    peer.lastAckSent = packet.nextNeeded;
    peer.dupSeen = false;
    peer.news = false;
}

void LockstepSession::sendAll(uint64_t now) {
    const uint64_t redundancy = m_config.redundancy;
    for (uint8_t slot = 0; slot < m_config.playerCount; ++slot) {
        if (slot == m_config.localSlot) continue;
        Peer& peer = m_peers[slot];

        // THE INPUT. What the peer has not acked, newest first: the newest window whenever there is a new tick or the resend interval has passed, and, when the peer is more than a window
        // behind, the oldest tick it needs, once an interval, so that a long loss closes.
        const uint64_t needed = m_peerAck[slot];
        if (!Dropping(slot) && needed < m_localNext) {
            const uint64_t newest = m_localNext - 1;
            uint64_t first = std::max(needed, newest + 1 > redundancy ? newest + 1 - redundancy : uint64_t(0));
            uint64_t last = newest;
            std::vector<uint8_t> bytes;
            if (window(first, last, true, bytes)) {
                const bool fresh = !peer.inputSent || newest != peer.newestSent;
                const bool due = peer.inputSent && since(now, peer.lastInputSent) >= m_config.resendMicros;
                if (fresh || due) {
                    sendBytes(slot, bytes);
                    ++m_counters.inputPacketsSent;
                    peer.inputSent = true;
                    peer.newestSent = newest;
                    peer.lastInputSent = now;
                }
                if (needed < first && (!peer.gapSent || since(now, peer.lastGapSent) >= m_config.resendMicros)) {
                    uint64_t gapFirst = needed;
                    uint64_t gapLast = std::min(needed + redundancy - 1, first - 1);
                    std::vector<uint8_t> gap;
                    if (window(gapFirst, gapLast, false, gap)) {
                        sendBytes(slot, gap);
                        ++m_counters.inputPacketsSent;
                        peer.gapSent = true;
                        peer.lastGapSent = now;
                    }
                }
            }
        }

        // THE ACK AND THE CLOCK. When an ack has advanced or the peer repeated what I hold (at most once an ack interval), and at least every sync interval.
        const bool ackWanted = m_nextNeeded[slot] != peer.lastAckSent || peer.dupSeen || peer.news;
        const uint64_t quiet = since(now, peer.lastSync);
        if (!peer.syncSent || quiet >= m_config.syncMicros || (ackWanted && quiet >= m_config.ackMicros)) sendSync(slot, now);
    }
    relay(now);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Report
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void LockstepSession::updateReport(uint64_t runTick, uint64_t now) {
    StallReport& r = m_report;
    // The run needs tick `runTick`; it is stalled when that tick is not composed (the lowest tick not composed is at or below it). Before the start nothing is awaited.
    const bool stalled = runTick >= m_config.startTick && m_floor <= runTick;
    r.tick = m_floor;
    if (stalled) {
        if (!m_wasStalled) {
            ++r.episodes;
            m_episodeStart = now;
            r.frames = 0;
        }
        ++r.frames;
        ++r.framesTotal;
        r.micros = since(now, m_episodeStart);
        r.microsTotal = m_closedMicros + r.micros;
        r.longestFrames = std::max(r.longestFrames, r.frames);
        r.longestMicros = std::max(r.longestMicros, r.micros);
        r.missingSlots = 0;
        for (uint8_t slot = 0; slot < m_config.playerCount; ++slot)
            if (!holds(slot, m_floor)) r.missingSlots |= uint32_t(1) << slot;
    } else {
        if (m_wasStalled) {
            const uint64_t episode = since(now, m_episodeStart);
            m_closedMicros += episode;
            r.microsTotal = m_closedMicros;
            r.longestMicros = std::max(r.longestMicros, episode);
        }
        r.frames = 0;
        r.micros = 0;
        r.missingSlots = 0;
    }
    r.stalled = stalled;
    m_wasStalled = stalled;

    // Who has not been heard from (a packet that was bound to its slot) for the silence interval. Only reported: nothing is composed for them.
    r.silentSlots = 0;
    if (m_config.silenceMicros != 0) {
        for (uint8_t slot = 0; slot < m_config.playerCount; ++slot)
            if (slot != m_config.localSlot && !Dropping(slot) && since(now, m_peers[slot].lastHeard) >= m_config.silenceMicros) r.silentSlots |= uint32_t(1) << slot;
    }
}

} // namespace Supersonic::Net
