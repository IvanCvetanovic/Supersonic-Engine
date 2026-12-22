#pragma once

#include "core/net/TickCommand.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Supersonic::Net {

// THE ACK AND THE CLOCK ON THE WIRE (S26, round 2): one small datagram that says "I hold your inputs for every tick below `nextNeeded`" and carries the four times a clock estimate needs.
//
// It is the input packet's sibling and not a new version of it: the same four-bit version and kind at the front (kind 2), the same CRC-32 seal with the game's protocol id, the same rule of
// ONE ENCODING (a packet that decodes re-encodes to the bytes it came from), and the input packet's bytes are untouched, so round 1's goldens stand. A receiver tries DecodeInputPacket and,
// for a sealed packet that is not an input packet (BadKind), DecodeSyncPacket; a corrupted datagram is BadChecksum from both.
//
// WHAT IT CARRIES.
//   slot         the sender's own, as in the input packet (and as little to be trusted: the session binds it to the source address)
//   nextNeeded   the ACK. The lowest tick of the RECEIVER's stream that the sender does not yet hold, with everything below it held. The receiver stops repeating what is below it.
//   sentAt       the sender's own clock when it made this packet, in microseconds (NetTimeSource), a number that means nothing to anyone else until a NetClock reads it
//   echo         optional: `echoSentAt` is the `sentAt` of the last sync packet the sender received from the receiver (so, in the RECEIVER's clock), and `echoRecvAt` is when the sender
//                received it (in the SENDER's clock). With the receiver's own receive time of this packet they are the four times of a round trip (NetClock).

constexpr unsigned kKindSync = 2;

struct SyncPacket {
    uint8_t slot{0};
    uint64_t nextNeeded{0};
    uint64_t sentAt{0};
    bool hasEcho{false};
    uint64_t echoSentAt{0};
    uint64_t echoRecvAt{0};

    bool operator==(const SyncPacket& other) const {
        return slot == other.slot && nextNeeded == other.nextNeeded && sentAt == other.sentAt && hasEcho == other.hasEcho && echoSentAt == other.echoSentAt && echoRecvAt == other.echoRecvAt;
    }
};

// The packet without its seal. False (and `out` empty) for a slot of 16 or more, an echo's numbers set without the flag (they could not be said), or a body that would not leave room for its seal.
bool EncodeSyncBody(const SyncPacket& packet, std::vector<uint8_t>& out);
DecodeStatus DecodeSyncBody(const uint8_t* data, size_t size, SyncPacket& out);

// The body and its CRC-32 seeded with `protocolId`, as EncodeInputPacket does for an input packet. The order of the decoder's checks is the input decoder's: size, seal, version, kind.
bool EncodeSyncPacket(const SyncPacket& packet, uint32_t protocolId, std::vector<uint8_t>& out);
DecodeStatus DecodeSyncPacket(const uint8_t* data, size_t size, uint32_t protocolId, SyncPacket& out);

} // namespace Supersonic::Net
