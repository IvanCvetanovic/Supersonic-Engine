#include "core/net/ReliablePacket.hpp"

#include "core/net/BitStream.hpp"
#include "core/net/Transport.hpp"

#include <utility>

namespace Supersonic::Net {

namespace {

// What a body may hold: a datagram less the seal that follows it.
constexpr size_t kMaxBodyBytes = Transport::kMaxDatagramBytes - kSealBytes;
// The smallest reliable packet there is: version and kind, an ack under 128 and a count of 0.
constexpr size_t kMinBodyBytes = 3;

// Whether `count` messages from `first` are all numbers below 2^62: the last is first + count - 1, so first + count may be 2^62 and no more. Both are below 2^62 and a count is at most 32,
// so the sum cannot wrap.
bool NumbersFit(uint64_t first, uint64_t count) {
    return first < kMaxReliableNumber && first + count <= kMaxReliableNumber;
}

} // namespace

size_t VarUintBytes(uint64_t value) {
    size_t bytes = 1;
    while (value >= 0x80) {
        value >>= 7;
        ++bytes;
    }
    return bytes;
}

bool EncodeReliableBody(const ReliablePacket& packet, std::vector<uint8_t>& out) {
    out.clear();
    const size_t count = packet.messages.size();
    if (count > kMaxReliableMessages) return false;
    if (packet.ack >= kMaxReliableNumber) return false;
    if (count == 0) {
        if (packet.firstSeq != 0) return false;   // there is no first message to number
    } else if (!NumbersFit(packet.firstSeq, count)) {
        return false;
    }
    for (const std::vector<uint8_t>& message : packet.messages)
        if (message.size() > kMaxReliableMessageBytes) return false;

    BitWriter w(kMaxBodyBytes);
    w.WriteBits(kProtocolVersion, 4);
    w.WriteBits(kKindReliable, 4);
    w.WriteVarUint(packet.ack);
    w.WriteVarUint(count);
    if (count > 0) w.WriteVarUint(packet.firstSeq);
    for (const std::vector<uint8_t>& message : packet.messages) {
        w.WriteVarUint(message.size());
        w.WriteBytes(message.data(), message.size());
    }
    if (w.Failed()) return false;   // over what a datagram holds
    out = w.Bytes();
    return true;
}

DecodeStatus DecodeReliableBody(const uint8_t* data, size_t size, ReliablePacket& out) {
    out = ReliablePacket{};
    if (size > kMaxBodyBytes) return DecodeStatus::TooLong;
    if (size < kMinBodyBytes) return DecodeStatus::TooShort;
    if (data == nullptr) return DecodeStatus::TooShort;

    BitReader r(data, size);
    if (r.ReadBits(4) != kProtocolVersion) return DecodeStatus::BadVersion;
    if (r.ReadBits(4) != kKindReliable) return DecodeStatus::BadKind;
    ReliablePacket packet;
    packet.ack = r.ReadVarUint();
    const uint64_t count = r.ReadVarUint();
    if (r.Failed() || packet.ack >= kMaxReliableNumber || count > kMaxReliableMessages) return DecodeStatus::Malformed;
    if (count > 0) {
        packet.firstSeq = r.ReadVarUint();
        if (r.Failed() || !NumbersFit(packet.firstSeq, count)) return DecodeStatus::Malformed;
    }
    packet.messages.resize(static_cast<size_t>(count));
    for (std::vector<uint8_t>& message : packet.messages) {
        const uint64_t length = r.ReadVarUint();
        // The length is checked BEFORE the message is allocated, so a packet cannot ask for more than the limit.
        if (r.Failed() || length > kMaxReliableMessageBytes) return DecodeStatus::Malformed;
        message.resize(static_cast<size_t>(length));
        if (!r.ReadBytes(message.data(), message.size())) return DecodeStatus::Malformed;
    }
    if (!r.FinishedCleanly()) return DecodeStatus::Malformed;
    out = std::move(packet);
    return DecodeStatus::Ok;
}

bool EncodeReliablePacket(const ReliablePacket& packet, uint32_t protocolId, std::vector<uint8_t>& out) {
    out.clear();
    std::vector<uint8_t> body;
    if (!EncodeReliableBody(packet, body)) return false;
    out = SealBody(body, protocolId);   // a body is at most a datagram less its seal
    return true;
}

DecodeStatus DecodeReliablePacket(const uint8_t* data, size_t size, uint32_t protocolId, ReliablePacket& out) {
    out = ReliablePacket{};
    if (size > Transport::kMaxDatagramBytes) return DecodeStatus::TooLong;
    if (size < kMinBodyBytes + kSealBytes) return DecodeStatus::TooShort;
    if (data == nullptr) return DecodeStatus::TooShort;
    const size_t bodySize = size - kSealBytes;
    uint32_t stored = 0;
    for (unsigned i = 0; i < kSealBytes; ++i) stored |= static_cast<uint32_t>(data[bodySize + i]) << (8 * i);
    if (Crc32(data, bodySize, protocolId) != stored) return DecodeStatus::BadChecksum;
    return DecodeReliableBody(data, bodySize, out);
}

} // namespace Supersonic::Net
