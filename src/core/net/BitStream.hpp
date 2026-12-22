#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Supersonic::Net {

// A BIT STREAM WITH ONE ENCODING (S26, step 2): the bytes of a message are the same on every machine, a reader can be handed anything and never leaves its bytes, and a
// message that reads has exactly one way it could have been written.
//
// LAYOUT. Bits are packed least significant first: the first bit written is bit 0 of byte 0, a value of n bits puts its low bit first, and bytes are in index order. Nothing
// here copies an integer's bytes (no `memcpy` of a `uint32_t`, no cast of a byte pointer), so the layout does not depend on the host's endianness or alignment.
//
// FAILURE IS STICKY AND SILENT. A write that does not fit its width, a write past the cap, a read past the end, or a read of something that is not the one encoding (a varint
// that is longer than it needs to be, a range code outside its range, a padding bit that is set) sets Failed(). After that every write writes nothing, every read returns 0,
// and Failed() stays set, so a caller checks once at the end. There is no exception and no read beyond the bytes it was given.
//
// WIDTH IS 0 TO 64 BITS. A value that does not fit its width is a failure and never a truncation: it is the caller's bug on the way out and a corrupt message on the way in.

class BitWriter {
public:
    // The most bytes the stream may hold (a datagram's size, for the wire): a write past it fails. Capped at 16 MiB so the bit count cannot overflow.
    explicit BitWriter(size_t maxBytes);

    // `bits` in 0..64; false and failed when `value` needs more than `bits`.
    bool WriteBits(uint64_t value, unsigned bits);
    bool WriteBool(bool value);

    // 7 bits a group with a continuation flag, at most ten groups, the SHORTEST form only (what ReadVarUint requires).
    bool WriteVarUint(uint64_t value);
    // Zigzag over WriteVarUint: 0, -1, 1, -2 are 0, 1, 2, 3.
    bool WriteVarInt(int64_t value);
    // `value` in [lo, hi] as value - lo in the fewest bits that hold hi - lo (none at all when lo == hi). False and failed outside the range or when lo > hi.
    bool WriteRange(int64_t value, int64_t lo, int64_t hi);

    // Zero bits up to the next byte boundary.
    void AlignToByte();
    // Whole bytes, after aligning.
    bool WriteBytes(const uint8_t* data, size_t size);

    bool Failed() const { return m_failed; }
    size_t BitCount() const { return m_bitCount; }
    // The bytes holding the bits written so far: BitCount() rounded up, the last byte's unused bits zero. Meaningless when Failed().
    const std::vector<uint8_t>& Bytes() const { return m_bytes; }
    size_t ByteCount() const { return m_bytes.size(); }

private:
    bool fail() { m_failed = true; return false; }

    std::vector<uint8_t> m_bytes;
    size_t m_bitCount{0};
    size_t m_maxBits{0};
    bool m_failed{false};
};

class BitReader {
public:
    BitReader(const uint8_t* data, size_t size);

    // 0 and failed past the end or for `bits` above 64.
    uint64_t ReadBits(unsigned bits);
    bool ReadBool();
    // Failed for more than ten groups, a tenth group above 1 (it would not fit 64 bits) and a longer form than the shortest.
    uint64_t ReadVarUint();
    int64_t ReadVarInt();
    // `lo` on failure; failed for a code above hi - lo.
    int64_t ReadRange(int64_t lo, int64_t hi);

    // Skips to the next byte boundary; failed when a skipped bit is not zero (one message, one encoding).
    void AlignToByte();
    // Whole bytes, after aligning. False and failed when fewer remain.
    bool ReadBytes(uint8_t* out, size_t size);

    bool Failed() const { return m_failed; }
    size_t BitPosition() const { return m_bitPosition; }
    size_t BitsRemaining() const { return m_bitSize - m_bitPosition; }
    // True when nothing failed and everything that is left is the zero padding of the last byte: the message ended where it said it did.
    bool FinishedCleanly() const;

private:
    void fail() { m_failed = true; }

    const uint8_t* m_data;
    size_t m_bitSize;
    size_t m_bitPosition{0};
    bool m_failed{false};
};

} // namespace Supersonic::Net
