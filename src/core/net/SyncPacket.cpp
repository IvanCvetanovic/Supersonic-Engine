#include "core/net/SyncPacket.hpp"

#include "core/net/BitStream.hpp"
#include "core/net/Transport.hpp"

#include <utility>

namespace Supersonic::Net {

namespace {

// What a body may hold: a datagram less the seal that follows it.
constexpr size_t kMaxBodyBytes = Transport::kMaxDatagramBytes - kSealBytes;
// The smallest sync packet there is: version and kind, slot and flags, and one byte for each of the two varints.
constexpr size_t kMinBodyBytes = 4;
// The flags nibble: bit 0 says the echo's two numbers follow. The other three are not meant yet, and a packet that sets one is not read as if it did not.
constexpr uint64_t kFlagEcho = 1;

} // namespace

bool EncodeSyncBody(const SyncPacket& packet, std::vector<uint8_t>& out) {
    out.clear();
    if (packet.slot >= kMaxSlots) return false;
    if (!packet.hasEcho && (packet.echoSentAt != 0 || packet.echoRecvAt != 0)) return false;

    BitWriter w(kMaxBodyBytes);
    w.WriteBits(kProtocolVersion, 4);
    w.WriteBits(kKindSync, 4);
    w.WriteBits(packet.slot, 4);
    w.WriteBits(packet.hasEcho ? kFlagEcho : 0, 4);
    w.WriteVarUint(packet.nextNeeded);
    w.WriteVarUint(packet.sentAt);
    if (packet.hasEcho) {
        w.WriteVarUint(packet.echoSentAt);
        w.WriteVarUint(packet.echoRecvAt);
    }
    if (w.Failed()) return false;
    out = w.Bytes();
    return true;
}

DecodeStatus DecodeSyncBody(const uint8_t* data, size_t size, SyncPacket& out) {
    out = SyncPacket{};
    if (size > kMaxBodyBytes) return DecodeStatus::TooLong;
    if (size < kMinBodyBytes) return DecodeStatus::TooShort;
    if (data == nullptr) return DecodeStatus::TooShort;

    BitReader r(data, size);
    if (r.ReadBits(4) != kProtocolVersion) return DecodeStatus::BadVersion;
    if (r.ReadBits(4) != kKindSync) return DecodeStatus::BadKind;
    SyncPacket packet;
    packet.slot = static_cast<uint8_t>(r.ReadBits(4));
    const uint64_t flags = r.ReadBits(4);
    if ((flags & ~kFlagEcho) != 0) return DecodeStatus::Malformed;
    packet.hasEcho = (flags & kFlagEcho) != 0;
    packet.nextNeeded = r.ReadVarUint();
    packet.sentAt = r.ReadVarUint();
    if (packet.hasEcho) {
        packet.echoSentAt = r.ReadVarUint();
        packet.echoRecvAt = r.ReadVarUint();
    }
    if (r.Failed() || !r.FinishedCleanly()) return DecodeStatus::Malformed;
    out = packet;
    return DecodeStatus::Ok;
}

bool EncodeSyncPacket(const SyncPacket& packet, uint32_t protocolId, std::vector<uint8_t>& out) {
    out.clear();
    std::vector<uint8_t> body;
    if (!EncodeSyncBody(packet, body)) return false;
    out = SealBody(body, protocolId);   // a body is at most a datagram less its seal
    return true;
}

DecodeStatus DecodeSyncPacket(const uint8_t* data, size_t size, uint32_t protocolId, SyncPacket& out) {
    out = SyncPacket{};
    if (size > Transport::kMaxDatagramBytes) return DecodeStatus::TooLong;
    if (size < kMinBodyBytes + kSealBytes) return DecodeStatus::TooShort;
    if (data == nullptr) return DecodeStatus::TooShort;
    const size_t bodySize = size - kSealBytes;
    uint32_t stored = 0;
    for (unsigned i = 0; i < kSealBytes; ++i) stored |= static_cast<uint32_t>(data[bodySize + i]) << (8 * i);
    if (Crc32(data, bodySize, protocolId) != stored) return DecodeStatus::BadChecksum;
    return DecodeSyncBody(data, bodySize, out);
}

} // namespace Supersonic::Net
