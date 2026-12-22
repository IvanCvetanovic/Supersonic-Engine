#include "core/net/TickCommand.hpp"

#include "core/net/BitStream.hpp"
#include "core/net/Transport.hpp"

#include <array>
#include <utility>

namespace Supersonic::Net {

namespace {

// What a body may hold: a datagram less the seal that follows it.
constexpr size_t kMaxBodyBytes = Transport::kMaxDatagramBytes - kSealBytes;
// The smallest packet there is: version and kind, slot and count, a tick under 128, and a payload length (of nothing).
constexpr size_t kMinBodyBytes = 4;

constexpr std::array<uint32_t, 256> MakeCrcTable() {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) c = (c & 1u) != 0 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        table[i] = c;
    }
    return table;
}

constexpr std::array<uint32_t, 256> kCrcTable = MakeCrcTable();

} // namespace

const char* DecodeStatusName(DecodeStatus status) {
    switch (status) {
        case DecodeStatus::Ok: return "ok";
        case DecodeStatus::TooShort: return "too short";
        case DecodeStatus::TooLong: return "too long";
        case DecodeStatus::BadChecksum: return "bad checksum";
        case DecodeStatus::BadVersion: return "bad version";
        case DecodeStatus::BadKind: return "bad kind";
        case DecodeStatus::Malformed: return "malformed";
    }
    return "unknown";
}

uint32_t Crc32(const uint8_t* data, size_t size, uint32_t seed) {
    uint32_t crc = 0xFFFFFFFFu ^ seed;
    for (size_t i = 0; i < size; ++i) crc = kCrcTable[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

bool EncodeInputBody(const InputPacket& packet, std::vector<uint8_t>& out) {
    out.clear();
    const size_t count = packet.payloads.size();
    if (packet.slot >= kMaxSlots) return false;
    if (count < 1 || count > kMaxRedundancy) return false;
    if (packet.newestTick < count - 1) return false;
    for (const std::vector<uint8_t>& payload : packet.payloads)
        if (payload.size() > kMaxPayloadBytes) return false;

    BitWriter w(kMaxBodyBytes);
    w.WriteBits(kProtocolVersion, 4);
    w.WriteBits(kKindInput, 4);
    w.WriteBits(packet.slot, 4);
    w.WriteBits(count - 1, 4);
    w.WriteVarUint(packet.newestTick);
    for (const std::vector<uint8_t>& payload : packet.payloads) {
        w.WriteBits(payload.size(), 8);
        w.WriteBytes(payload.data(), payload.size());
    }
    if (w.Failed()) return false;   // over what a datagram holds
    out = w.Bytes();
    return true;
}

DecodeStatus DecodeInputBody(const uint8_t* data, size_t size, InputPacket& out) {
    out = InputPacket{};
    if (size > kMaxBodyBytes) return DecodeStatus::TooLong;
    if (size < kMinBodyBytes) return DecodeStatus::TooShort;
    if (data == nullptr) return DecodeStatus::TooShort;   // a buffer that is not there holds nothing, whatever size it claims

    BitReader r(data, size);
    if (r.ReadBits(4) != kProtocolVersion) return DecodeStatus::BadVersion;
    if (r.ReadBits(4) != kKindInput) return DecodeStatus::BadKind;
    InputPacket packet;
    packet.slot = static_cast<uint8_t>(r.ReadBits(4));
    const size_t count = static_cast<size_t>(r.ReadBits(4)) + 1;
    packet.newestTick = r.ReadVarUint();
    if (r.Failed() || packet.newestTick < count - 1) return DecodeStatus::Malformed;
    packet.payloads.resize(count);
    for (std::vector<uint8_t>& payload : packet.payloads) {
        payload.resize(static_cast<size_t>(r.ReadBits(8)));
        if (!r.ReadBytes(payload.data(), payload.size())) return DecodeStatus::Malformed;
    }
    if (!r.FinishedCleanly()) return DecodeStatus::Malformed;
    out = std::move(packet);
    return DecodeStatus::Ok;
}

std::vector<uint8_t> SealBody(const std::vector<uint8_t>& body, uint32_t protocolId) {
    std::vector<uint8_t> sealed = body;
    const uint32_t crc = Crc32(body.data(), body.size(), protocolId);
    for (unsigned i = 0; i < kSealBytes; ++i) sealed.push_back(static_cast<uint8_t>((crc >> (8 * i)) & 0xFFu));
    return sealed;
}

bool EncodeInputPacket(const InputPacket& packet, uint32_t protocolId, std::vector<uint8_t>& out) {
    out.clear();
    std::vector<uint8_t> body;
    if (!EncodeInputBody(packet, body)) return false;
    out = SealBody(body, protocolId);   // a body is at most a datagram less its seal, so the sealed packet is at most a datagram
    return true;
}

DecodeStatus DecodeInputPacket(const uint8_t* data, size_t size, uint32_t protocolId, InputPacket& out) {
    out = InputPacket{};
    if (size > Transport::kMaxDatagramBytes) return DecodeStatus::TooLong;
    if (size < kMinBodyBytes + kSealBytes) return DecodeStatus::TooShort;
    if (data == nullptr) return DecodeStatus::TooShort;   // as for a body: no buffer, no bytes (the seal is read from it next)
    const size_t bodySize = size - kSealBytes;
    uint32_t stored = 0;
    for (unsigned i = 0; i < kSealBytes; ++i) stored |= static_cast<uint32_t>(data[bodySize + i]) << (8 * i);
    if (Crc32(data, bodySize, protocolId) != stored) return DecodeStatus::BadChecksum;
    return DecodeInputBody(data, bodySize, out);
}

} // namespace Supersonic::Net
