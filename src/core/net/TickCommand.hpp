#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Supersonic::Net {

// THE PER-TICK COMMAND ON THE WIRE (S26, step 2): what one player did on each of the last few ticks, as bytes the game chose, in one datagram.
//
// A packet carries the sender's slot, the NEWEST tick it has an input for and the payloads of that tick and the ones before it (REDUNDANCY: a datagram lost on the way costs
// nothing when the next one repeats it). The payload is the game's own bytes (a few bits of buttons, a quantised direction, a command): the engine never looks inside.
// TickInput's strings and its window-pixel pointer are NOT on the wire.
//
// ONE ENCODING. A packet that decodes re-encodes to the bytes it came from, so there is no second way to say the same thing and a flipped byte is either refused or a
// different packet that is itself canonical.

constexpr unsigned kProtocolVersion = 1;
constexpr unsigned kKindInput = 1;
constexpr unsigned kMaxSlots = 16;           // a slot is 4 bits
constexpr unsigned kMaxRedundancy = 16;      // ticks in one packet
constexpr size_t kMaxPayloadBytes = 255;     // a payload's length is 8 bits
constexpr size_t kSealBytes = 4;             // the CRC-32 that follows the body

// A game's own number, mixed into the checksum so that a datagram of another game (or of another version of this one that changed the payload) is refused whole.
//
// WHAT THE SEAL IS NOT: authentication. It is a CRC-32 keyed with a number that is public (this default, or a game's own, which ships in its binary), and the slot in the packet is
// whatever the sender wrote. It catches a corrupted datagram and another game's, and it cannot tell a forged packet from a real one: anyone who can send to the port can make a packet
// that decodes Ok for any slot, any tick and any payload. Who a datagram is FROM is the transport's to say (the source address) and the ring that consumes the packets (S26,
// round 2) must bind a slot to the address it first came from, refuse a packet that names another player's slot, and window the tick (a tick far past the run's is refused before it
// is queued, as QueuedInputProvider::Push does) before anything it holds reaches a tick.
constexpr uint32_t kDefaultProtocolId = 0x31535353u;

struct InputPacket {
    uint8_t slot{0};
    uint64_t newestTick{0};     // the RUN tick (SimulationClock::runTick) of payloads[0]
    // payloads[k] is the input of tick newestTick - k. At least one and at most kMaxRedundancy.
    std::vector<std::vector<uint8_t>> payloads;

    bool operator==(const InputPacket& other) const { return slot == other.slot && newestTick == other.newestTick && payloads == other.payloads; }
};

enum class DecodeStatus {
    Ok,
    TooShort,       // fewer bytes than the smallest packet
    TooLong,        // more than a datagram may hold
    BadChecksum,    // the seal does not match: a flipped byte, a truncated datagram, or another game's
    BadVersion,
    BadKind,
    Malformed,      // everything else: counts and ticks that cannot be, a varint that is not the shortest, padding that is not zero, bytes left over
};

const char* DecodeStatusName(DecodeStatus status);

// CRC-32 (IEEE 802.3: reflected, polynomial 0xEDB88320, initial and final xor 0xFFFFFFFF), with `seed` xored into the initial value so a game's id is part of it. With seed 0
// it is the CRC-32 everything else calls CRC-32: the check value of "123456789" is 0xCBF43926.
uint32_t Crc32(const uint8_t* data, size_t size, uint32_t seed = 0);

// The packet without its seal. False (and `out` empty) for one that cannot be said: a slot of 16 or more, no payloads or more than kMaxRedundancy, a payload over
// kMaxPayloadBytes, a newestTick below count - 1 (there is no tick before tick 0), or a body that would not leave room for its seal in a datagram.
bool EncodeInputBody(const InputPacket& packet, std::vector<uint8_t>& out);
DecodeStatus DecodeInputBody(const uint8_t* data, size_t size, InputPacket& out);

// The body and its CRC-32 (little-endian) seeded with `protocolId`. False for what EncodeInputBody refuses and for a datagram that would be over Transport::kMaxDatagramBytes.
bool EncodeInputPacket(const InputPacket& packet, uint32_t protocolId, std::vector<uint8_t>& out);
DecodeStatus DecodeInputPacket(const uint8_t* data, size_t size, uint32_t protocolId, InputPacket& out);

// `body` with its seal appended: what EncodeInputPacket does after the body, for a case that wants to seal a body of its own making.
std::vector<uint8_t> SealBody(const std::vector<uint8_t>& body, uint32_t protocolId);

} // namespace Supersonic::Net
