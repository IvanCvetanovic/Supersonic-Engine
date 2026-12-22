#include "core/net/BitStream.hpp"

#include <algorithm>

namespace Supersonic::Net {

namespace {

// A stream is at most this many bytes whatever it was asked for, so that a bit count (eight times it) cannot overflow and a cap nobody could allocate is not a promise.
constexpr size_t kHardCapBytes = size_t(16) << 20;

// The number of bits that hold every value up to `span`: none for 0, 1 for 1, 3 for 5, 64 for the largest.
unsigned WidthOf(uint64_t span) {
    unsigned width = 0;
    while (span != 0) {
        ++width;
        span >>= 1;
    }
    return width;
}

// 0, -1, 1, -2, 2 as 0, 1, 2, 3, 4, with no signed shift and no signed overflow: the sign bit spread over the word by an unsigned subtraction.
uint64_t ZigZag(int64_t value) {
    const uint64_t u = static_cast<uint64_t>(value);
    return (u << 1) ^ (uint64_t(0) - (u >> 63));
}

int64_t UnZigZag(uint64_t coded) {
    return static_cast<int64_t>((coded >> 1) ^ (uint64_t(0) - (coded & 1)));
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// BitWriter
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

BitWriter::BitWriter(size_t maxBytes) : m_maxBits(std::min(maxBytes, kHardCapBytes) * 8) {}

bool BitWriter::WriteBits(uint64_t value, unsigned bits) {
    if (m_failed) return false;
    if (bits > 64) return fail();
    if (bits < 64 && (value >> bits) != 0) return fail();   // it does not fit its width: a failure, never a truncation
    if (bits > m_maxBits - m_bitCount) return fail();       // m_bitCount never passes m_maxBits, so the subtraction cannot wrap

    unsigned done = 0;
    while (done < bits) {
        const size_t index = m_bitCount >> 3;
        const unsigned offset = static_cast<unsigned>(m_bitCount & 7);
        if (index == m_bytes.size()) m_bytes.push_back(0);
        const unsigned take = std::min(bits - done, 8u - offset);
        const unsigned chunk = static_cast<unsigned>((value >> done) & ((uint64_t(1) << take) - 1));
        m_bytes[index] = static_cast<uint8_t>(m_bytes[index] | (chunk << offset));
        m_bitCount += take;
        done += take;
    }
    return true;
}

bool BitWriter::WriteBool(bool value) {
    return WriteBits(value ? 1u : 0u, 1);
}

bool BitWriter::WriteVarUint(uint64_t value) {
    if (m_failed) return false;
    for (unsigned group = 0; group < 10; ++group) {
        const uint64_t low = value & 0x7F;
        value >>= 7;
        if (!WriteBits(value != 0 ? (low | 0x80) : low, 8)) return false;
        if (value == 0) return true;
    }
    return fail();   // not reached: nine groups carry 63 bits and the tenth holds the last one
}

bool BitWriter::WriteVarInt(int64_t value) {
    return WriteVarUint(ZigZag(value));
}

bool BitWriter::WriteRange(int64_t value, int64_t lo, int64_t hi) {
    if (m_failed) return false;
    if (lo > hi || value < lo || value > hi) return fail();
    // In unsigned arithmetic, which wraps by definition: hi - lo and value - lo are correct even when the signed ones would overflow.
    const uint64_t span = static_cast<uint64_t>(hi) - static_cast<uint64_t>(lo);
    return WriteBits(static_cast<uint64_t>(value) - static_cast<uint64_t>(lo), WidthOf(span));
}

void BitWriter::AlignToByte() {
    if (m_failed) return;
    // The unused bits of the last byte are already zero (the byte was made zero), and the cap is a whole number of bytes, so aligning cannot pass it.
    m_bitCount = (m_bitCount + 7) & ~size_t(7);
}

bool BitWriter::WriteBytes(const uint8_t* data, size_t size) {
    AlignToByte();
    if (m_failed) return false;
    if (size > (m_maxBits - m_bitCount) / 8) return fail();
    if (size != 0 && data == nullptr) return fail();
    m_bytes.insert(m_bytes.end(), data, data + size);
    m_bitCount += size * 8;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// BitReader
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

BitReader::BitReader(const uint8_t* data, size_t size)
    : m_data(data), m_bitSize(data != nullptr ? std::min(size, SIZE_MAX / 8) * 8 : 0) {}

uint64_t BitReader::ReadBits(unsigned bits) {
    if (m_failed) return 0;
    if (bits > 64 || bits > m_bitSize - m_bitPosition) {
        fail();
        return 0;
    }
    uint64_t value = 0;
    unsigned done = 0;
    while (done < bits) {
        const size_t index = m_bitPosition >> 3;
        const unsigned offset = static_cast<unsigned>(m_bitPosition & 7);
        const unsigned take = std::min(bits - done, 8u - offset);
        const uint64_t chunk = (static_cast<uint64_t>(m_data[index]) >> offset) & ((uint64_t(1) << take) - 1);
        value |= chunk << done;
        m_bitPosition += take;
        done += take;
    }
    return value;
}

bool BitReader::ReadBool() {
    return ReadBits(1) != 0;
}

uint64_t BitReader::ReadVarUint() {
    uint64_t value = 0;
    for (unsigned group = 0; group < 10; ++group) {
        const uint64_t unit = ReadBits(8);
        if (m_failed) return 0;
        const uint64_t payload = unit & 0x7F;
        if (group == 9 && payload > 1) {   // the tenth group holds the 64th bit and no more
            fail();
            return 0;
        }
        value |= payload << (7 * group);
        if ((unit & 0x80) == 0) {
            if (group > 0 && payload == 0) {   // a last group of nothing: the same number could have been said in fewer groups
                fail();
                return 0;
            }
            return value;
        }
    }
    fail();   // a tenth group that goes on
    return 0;
}

int64_t BitReader::ReadVarInt() {
    return UnZigZag(ReadVarUint());
}

int64_t BitReader::ReadRange(int64_t lo, int64_t hi) {
    if (m_failed) return lo;
    if (lo > hi) {
        fail();
        return lo;
    }
    const uint64_t span = static_cast<uint64_t>(hi) - static_cast<uint64_t>(lo);
    const uint64_t code = ReadBits(WidthOf(span));
    if (m_failed) return lo;
    if (code > span) {
        fail();
        return lo;
    }
    return static_cast<int64_t>(static_cast<uint64_t>(lo) + code);
}

void BitReader::AlignToByte() {
    if (m_failed) return;
    const unsigned padding = static_cast<unsigned>((8 - (m_bitPosition & 7)) & 7);
    if (padding != 0 && ReadBits(padding) != 0) fail();
}

bool BitReader::ReadBytes(uint8_t* out, size_t size) {
    AlignToByte();
    if (m_failed) return false;
    if (size > BitsRemaining() / 8 || (size != 0 && out == nullptr)) {
        fail();
        return false;
    }
    const size_t first = m_bitPosition >> 3;
    for (size_t i = 0; i < size; ++i) out[i] = m_data[first + i];
    m_bitPosition += size * 8;
    return true;
}

bool BitReader::FinishedCleanly() const {
    if (m_failed) return false;
    const size_t remaining = m_bitSize - m_bitPosition;
    if (remaining >= 8) return false;
    if (remaining == 0) return true;
    return (static_cast<unsigned>(m_data[m_bitPosition >> 3]) >> (m_bitPosition & 7)) == 0;
}

} // namespace Supersonic::Net
