#pragma once

#include "core/net/TickCommand.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Supersonic::Net {

// THE RELIABLE CHANNEL'S PACKET ON THE WIRE (S26, round 3, step 5): the input packet's and the sync packet's sibling (kind 3), with the same four-bit version and kind at the front, the same
// CRC-32 seal with the game's protocol id and the same rule of ONE ENCODING (a packet that decodes re-encodes to the bytes it came from).
//
//   ack        the lowest message number the SENDER has not yet received in order: everything below it is held. The receiver stops repeating what is below it.
//   firstSeq   the number of the first message in this packet; the others are the numbers after it. Present only when there are messages.
//   messages   0 to kMaxReliableMessages of them, each up to kMaxReliableMessageBytes: the handshake's and the control channel's own bytes, which this layer never looks inside.
//
// A packet with no message is an ack alone. Numbers are below 2^62 (a number past that is not a message number, it is a corrupt packet that happened to keep its seal), so a count of messages
// added to a number never wraps.
//
// WHAT IT IS NOT. It is not authentication (the seal is a checksum keyed with a public id; who a packet is FROM is the source address the channel checks), and it is not a place for input: the
// input exchange rides the unreliable packets with redundancy, because a reliable stream would hold a tick's input behind a lost older one.

constexpr unsigned kKindReliable = 3;
constexpr size_t kMaxReliableMessages = 32;          // in one packet, and so the sender's window
constexpr size_t kMaxReliableMessageBytes = 1024;
constexpr uint64_t kMaxReliableNumber = uint64_t(1) << 62;

struct ReliablePacket {
    uint64_t ack{0};
    uint64_t firstSeq{0};
    std::vector<std::vector<uint8_t>> messages;

    bool operator==(const ReliablePacket& other) const { return ack == other.ack && firstSeq == other.firstSeq && messages == other.messages; }
};

// The packet without its seal. False (and `out` empty) for one that cannot be said: too many messages, a message over kMaxReliableMessageBytes, a number at or above 2^62 (or one that the count
// would carry past it), a `firstSeq` set with no messages, or a body that would not leave room for its seal in a datagram.
bool EncodeReliableBody(const ReliablePacket& packet, std::vector<uint8_t>& out);
DecodeStatus DecodeReliableBody(const uint8_t* data, size_t size, ReliablePacket& out);

// The body and its CRC-32 seeded with `protocolId`, as for the other two kinds. The decoder's order of checks is theirs: size, seal, version, kind, then the body.
bool EncodeReliablePacket(const ReliablePacket& packet, uint32_t protocolId, std::vector<uint8_t>& out);
DecodeStatus DecodeReliablePacket(const uint8_t* data, size_t size, uint32_t protocolId, ReliablePacket& out);

// How many bytes a varint of `value` takes (the channel packs a packet to the datagram limit by arithmetic and then encodes it once).
size_t VarUintBytes(uint64_t value);

} // namespace Supersonic::Net
