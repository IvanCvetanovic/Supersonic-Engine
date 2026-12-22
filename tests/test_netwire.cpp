// Tests for the network's wire basics (S26, step 2): the bit stream, the datagram transport on a virtual clock and the per-tick command's encoding.
//
// There is no wall clock, no thread and no socket in this file or in what it tests: the loopback network is handed a VirtualTime that these cases move by hand, so a result here
// is the same on every machine, which is the only way a test of a network can be one that fails for a reason.
//
// What is held, and why it is shaped as it is:
//  - THE BYTES, with literals written by hand (and the CRC-32 ones by a second implementation, in Python), so a layout that changed in a way the reader and the writer agree on
//    still fails. A round trip alone says the two halves agree with each other and nothing about the wire.
//  - NEVER OUT OF BOUNDS. Every strict prefix of a valid message and a flip of every bit of it, and the byte replaced by every other value, must be refused or read as a defined
//    value; the build that runs this suite under the sanitizers is what turns "never out of bounds" from a claim into a measurement.
//  - ONE ENCODING. A message that decodes re-encodes to the bytes it came from, so a flipped byte cannot be a second way to say the same thing.

#include "TestHarness.hpp"
#include "core/net/BitStream.hpp"
#include "core/net/LoopbackTransport.hpp"
#include "core/net/TickCommand.hpp"
#include "core/net/Transport.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace Supersonic::Net;

namespace {

using Bytes = std::vector<uint8_t>;

// The harness's CHECK_EQ prints with std::to_string, which a string has not got.
#define CHECK_TEXT(got, want) \
    do { \
        const std::string _textGot = (got); \
        const std::string _textWant = (want); \
        ::test::report(_textGot == _textWant, #got " == " #want, __FILE__, __LINE__, "got '" + _textGot + "', expected '" + _textWant + "'"); \
    } while (false)

constexpr uint64_t kMax64 = std::numeric_limits<uint64_t>::max();

// A generator of the test's own, so that no case depends on a library's: xorshift64*.
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    uint64_t next() {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        return state * 0x2545F4914F6CDD1Dull;
    }
    uint64_t below(uint64_t n) { return next() % n; }
};

std::string hex(const Bytes& bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    for (uint8_t b : bytes) {
        s += digits[b >> 4];
        s += digits[b & 15];
    }
    return s;
}

Bytes fromHex(const std::string& s) {
    Bytes out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        auto nibble = [](char c) -> unsigned { return c >= 'a' ? unsigned(c - 'a' + 10) : unsigned(c - '0'); };
        out.push_back(uint8_t(nibble(s[i]) * 16 + nibble(s[i + 1])));
    }
    return out;
}

Bytes asBytes(const char* text) {
    Bytes out;
    for (const char* p = text; *p; ++p) out.push_back(uint8_t(*p));
    return out;
}

// All ones in the low `bits` bits.
uint64_t lowMask(unsigned bits) { return bits >= 64 ? kMax64 : (uint64_t(1) << bits) - 1; }

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The bit stream
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testTheBitsAreWhereTheLayoutSaysTheyAre() {
    BitWriter w(64);
    CHECK(w.WriteBits(5, 3));
    CHECK(w.WriteBool(true));
    CHECK(w.WriteBits(0xAB, 8));
    CHECK(w.WriteVarUint(300));
    CHECK(!w.Failed());
    // 5 in three bits is 1,0,1; the bool is a 1; 0xAB follows low bit first; 300 is the groups 0xAC and 0x02: 3 + 1 + 8 + 16 = 28 bits, four bytes, the last four bits zero.
    CHECK_EQ(w.BitCount(), size_t(28));
    CHECK_EQ(w.ByteCount(), size_t(4));
    CHECK_TEXT(hex(w.Bytes()), "bdca2a00");

    BitReader r(w.Bytes().data(), w.Bytes().size());
    CHECK_EQ(r.ReadBits(3), uint64_t(5));
    CHECK(r.ReadBool());
    CHECK_EQ(r.ReadBits(8), uint64_t(0xAB));
    CHECK_EQ(r.ReadVarUint(), uint64_t(300));
    CHECK(!r.Failed());
    CHECK_EQ(r.BitPosition(), size_t(28));
    CHECK_EQ(r.BitsRemaining(), size_t(4));
    CHECK(r.FinishedCleanly());
}

void testEveryWidthRoundTripsAtEveryStartingOffset() {
    // A value is written after `offset` bits of filler, so it starts at every position in a byte; the widths are 0 to 64 and the values are the ones a shift or a mask gets
    // wrong: zero, one, all ones, the top bit alone, and two patterns of alternating bits.
    for (unsigned offset = 0; offset < 8; ++offset) {
        for (unsigned bits = 0; bits <= 64; ++bits) {
            const uint64_t mask = lowMask(bits);
            const uint64_t values[] = {0, 1 & mask, mask, bits ? uint64_t(1) << (bits - 1) : 0, 0xAAAAAAAAAAAAAAAAull & mask, 0x5555555555555555ull & mask, 0x0123456789ABCDEFull & mask};
            for (uint64_t value : values) {
                BitWriter w(64);
                CHECK(w.WriteBits(0x55 & lowMask(offset), offset));
                const bool wrote = w.WriteBits(value, bits);
                CHECK(wrote);
                CHECK(!w.Failed());
                CHECK_EQ(w.BitCount(), size_t(offset + bits));
                CHECK_EQ(w.ByteCount(), size_t((offset + bits + 7) / 8));
                BitReader r(w.Bytes().data(), w.Bytes().size());
                CHECK_EQ(r.ReadBits(offset), uint64_t(0x55 & lowMask(offset)));
                const uint64_t got = r.ReadBits(bits);
                CHECK(got == value);
                CHECK(!r.Failed());
                CHECK(r.FinishedCleanly());
            }
        }
    }
}

void testAValueThatDoesNotFitIsAFailureAndNotATruncation() {
    BitWriter w(16);
    CHECK(w.WriteBits(7, 3));
    CHECK(!w.WriteBits(8, 3));      // needs four
    CHECK(w.Failed());
    CHECK_EQ(w.BitCount(), size_t(3));
    // Sticky: nothing more is written, whatever it is.
    CHECK(!w.WriteBits(1, 1));
    CHECK(!w.WriteBool(true));
    CHECK(!w.WriteVarUint(1));
    CHECK_EQ(w.BitCount(), size_t(3));

    BitWriter wide(16);
    CHECK(!wide.WriteBits(0, 65));   // there is no such width
    CHECK(wide.Failed());

    BitWriter zero(16);
    CHECK(zero.WriteBits(0, 0));     // a width of nothing holds nothing
    CHECK(!zero.Failed());
    CHECK_EQ(zero.BitCount(), size_t(0));
    CHECK(!zero.WriteBits(1, 0));    // and is not a place to put a one
    CHECK(zero.Failed());

    BitWriter full(16);
    CHECK(full.WriteBits(kMax64, 64));
    CHECK(!full.Failed());
    CHECK_EQ(full.BitCount(), size_t(64));
}

void testAFailedStreamStaysFailedInEveryCallAndANullBufferIsRefused() {
    // The mutation pass's survivors: what a failed writer does when it is asked for something else.
    BitWriter w(16);
    CHECK(w.WriteBits(7, 3));
    CHECK(!w.WriteBits(8, 3));
    CHECK(w.Failed());
    w.AlignToByte();                       // a failed stream does not move on to the next byte
    CHECK_EQ(w.BitCount(), size_t(3));
    const Bytes two = {1, 2};
    CHECK(!w.WriteBytes(two.data(), two.size()));
    CHECK(!w.WriteRange(1, 0, 5));
    CHECK(!w.WriteVarInt(-1));
    CHECK_EQ(w.BitCount(), size_t(3));
    CHECK_EQ(w.ByteCount(), size_t(1));

    BitWriter nowhere(16);
    CHECK(!nowhere.WriteBytes(nullptr, 3));   // three bytes from no buffer: a failure, and nothing read from it
    CHECK(nowhere.Failed());
    CHECK_EQ(nowhere.BitCount(), size_t(0));
    BitWriter nothing(16);
    CHECK(nothing.WriteBytes(nullptr, 0));    // and nothing from no buffer is fine
    CHECK(!nothing.Failed());
}

void testTheCapIsAHardLimit() {
    BitWriter two(2);
    CHECK(two.WriteBits(0xFFFF, 16));
    CHECK(!two.Failed());
    CHECK(!two.WriteBits(1, 1));
    CHECK(two.Failed());
    CHECK_EQ(two.BitCount(), size_t(16));
    CHECK_EQ(two.ByteCount(), size_t(2));

    BitWriter none(0);
    CHECK(none.WriteBits(0, 0));
    CHECK(!none.Failed());
    CHECK(!none.WriteBool(false));
    CHECK(none.Failed());

    // A cap nobody could allocate is a cap the writer lowers for itself; a write that fits still does.
    BitWriter huge(std::numeric_limits<size_t>::max());
    CHECK(huge.WriteBits(0x1234, 16));
    CHECK(!huge.Failed());

    // One bit past the byte boundary needs the byte, and the cap counts bytes.
    BitWriter edge(1);
    CHECK(edge.WriteBits(0x7F, 7));
    CHECK(edge.WriteBool(true));
    CHECK(!edge.Failed());
    CHECK(!edge.WriteBool(true));
    CHECK(edge.Failed());
}

void testVarUintIsTheShortestFormAndNothingElse() {
    struct Case { uint64_t value; const char* bytes; };
    const Case cases[] = {
        {0, "00"},
        {1, "01"},
        {127, "7f"},
        {128, "8001"},
        {300, "ac02"},
        {16383, "ff7f"},
        {16384, "808001"},
        {0xFFFFFFFFull, "ffffffff0f"},
        {uint64_t(1) << 63, "80808080808080808001"},
        {kMax64, "ffffffffffffffffff01"},
    };
    for (const Case& c : cases) {
        BitWriter w(16);
        CHECK(w.WriteVarUint(c.value));
        CHECK_TEXT(hex(w.Bytes()), c.bytes);
        BitReader r(w.Bytes().data(), w.Bytes().size());
        const uint64_t got = r.ReadVarUint();
        CHECK(got == c.value);
        CHECK(!r.Failed());
        CHECK(r.FinishedCleanly());
    }

    // What a reader refuses: the same number said at greater length, a tenth group that is more than a 64th bit, an eleventh group, and a stream that ends in a group that goes on.
    const char* refused[] = {
        "8000",                    // 0, in two groups
        "ff00",                    // 127, in two groups
        "808000",                  // 0, in three
        "ffffffffffffffffff02",    // the tenth group above 1: 65 bits
        "ffffffffffffffffffff01",  // eleven groups
        "80",                      // ends on a continuation
        "",                        // nothing at all
        "ffffffffffffffffff",      // nine groups and the stream ends
    };
    for (const char* text : refused) {
        const Bytes bytes = fromHex(text);
        BitReader r(bytes.data(), bytes.size());
        const uint64_t got = r.ReadVarUint();
        CHECK_MSG(r.Failed(), std::string("a varint of '") + text + "' was read");
        CHECK_EQ(got, uint64_t(0));
    }
}

void testZigzagKeepsTheSmallNumbersSmall() {
    struct Case { int64_t value; const char* bytes; };
    const Case cases[] = {
        {0, "00"},
        {-1, "01"},
        {1, "02"},
        {-2, "03"},
        {2, "04"},
        {63, "7e"},
        {-64, "7f"},
        {64, "8001"},
        {std::numeric_limits<int64_t>::max(), "feffffffffffffffff01"},
        {std::numeric_limits<int64_t>::min(), "ffffffffffffffffff01"},
    };
    for (const Case& c : cases) {
        BitWriter w(16);
        CHECK(w.WriteVarInt(c.value));
        CHECK_TEXT(hex(w.Bytes()), c.bytes);
        BitReader r(w.Bytes().data(), w.Bytes().size());
        const int64_t got = r.ReadVarInt();
        CHECK(got == c.value);
        CHECK(!r.Failed());
    }
}

void testARangeIsTheFewestBitsThatHoldItsWidth() {
    {
        BitWriter w(16);
        CHECK(w.WriteRange(5, 3, 10));      // 8 values: three bits, the code 2
        CHECK_EQ(w.BitCount(), size_t(3));
        CHECK_TEXT(hex(w.Bytes()), "02");
        BitReader r(w.Bytes().data(), w.Bytes().size());
        CHECK_EQ(r.ReadRange(3, 10), int64_t(5));
        CHECK(!r.Failed());
    }
    {
        BitWriter w(16);
        CHECK(w.WriteRange(7, 7, 7));       // one value: no bits at all
        CHECK_EQ(w.BitCount(), size_t(0));
        BitReader r(nullptr, 0);
        CHECK_EQ(r.ReadRange(7, 7), int64_t(7));
        CHECK(!r.Failed());
    }
    {
        BitWriter w(16);
        CHECK(w.WriteRange(-3, -3, 12));    // the first value is code 0, the last is 15 in four bits
        CHECK(w.WriteRange(12, -3, 12));
        CHECK_EQ(w.BitCount(), size_t(8));
        BitReader r(w.Bytes().data(), w.Bytes().size());
        CHECK_EQ(r.ReadRange(-3, 12), int64_t(-3));
        CHECK_EQ(r.ReadRange(-3, 12), int64_t(12));
        CHECK(!r.Failed());
    }
    {
        // The whole of int64: the width is 64 bits and the arithmetic must not overflow on the way.
        const int64_t lo = std::numeric_limits<int64_t>::min();
        const int64_t hi = std::numeric_limits<int64_t>::max();
        const int64_t values[] = {lo, lo + 1, -1, 0, 1, hi - 1, hi};
        for (int64_t v : values) {
            BitWriter w(16);
            CHECK(w.WriteRange(v, lo, hi));
            CHECK_EQ(w.BitCount(), size_t(64));
            BitReader r(w.Bytes().data(), w.Bytes().size());
            const int64_t got = r.ReadRange(lo, hi);
            CHECK(got == v);
            CHECK(!r.Failed());
        }
    }
    {
        BitWriter below(16);
        CHECK(!below.WriteRange(2, 3, 10));
        CHECK(below.Failed());
        BitWriter above(16);
        CHECK(!above.WriteRange(11, 3, 10));
        CHECK(above.Failed());
        BitWriter inverted(16);
        CHECK(!inverted.WriteRange(5, 10, 3));
        CHECK(inverted.Failed());
    }
    {
        // A value past the top that still FITS the bits the range takes (0..5 is three bits, and 6 and 7 are three-bit numbers): refused by the range, not by the width.
        for (int64_t value = 6; value < 8; ++value) {
            BitWriter w(16);
            CHECK(!w.WriteRange(value, 0, 5));
            CHECK(w.Failed());
            CHECK(w.Bytes().empty());
        }
        BitWriter below(16);
        CHECK(!below.WriteRange(-1, 0, 5));
        CHECK(below.Failed());
    }
    {
        // 0..4 is three bits, and the codes 5, 6 and 7 are not values: a reader refuses them and says the low end.
        for (uint64_t code = 5; code < 8; ++code) {
            BitWriter w(16);
            CHECK(w.WriteBits(code, 3));
            BitReader r(w.Bytes().data(), w.Bytes().size());
            CHECK_EQ(r.ReadRange(0, 4), int64_t(0));
            CHECK(r.Failed());
        }
        BitWriter w(16);
        CHECK(w.WriteBits(4, 3));
        BitReader r(w.Bytes().data(), w.Bytes().size());
        CHECK_EQ(r.ReadRange(0, 4), int64_t(4));
        CHECK(!r.Failed());
    }
}

void testAReaderIsNeverHandedMoreThanItHas() {
    {
        BitReader empty(nullptr, 0);
        CHECK_EQ(empty.ReadBits(1), uint64_t(0));
        CHECK(empty.Failed());
        CHECK(!empty.FinishedCleanly());           // a failed stream never ended where it said it did
        CHECK_EQ(empty.ReadBits(0), uint64_t(0));
        CHECK_EQ(empty.ReadVarUint(), uint64_t(0));
        CHECK(empty.Failed());
    }
    {
        BitReader nothing(nullptr, 0);
        CHECK(nothing.FinishedCleanly());          // an empty message that asked for nothing is a message
        CHECK_EQ(nothing.ReadBits(0), uint64_t(0));
        CHECK(!nothing.Failed());
    }
    {
        const Bytes two = {0xFF, 0xFF};
        BitReader r(two.data(), two.size());
        CHECK_EQ(r.ReadBits(17), uint64_t(0));     // one bit more than it has: nothing is returned and no bit is consumed past the end
        CHECK(r.Failed());
        CHECK_EQ(r.ReadBits(1), uint64_t(0));      // sticky
        CHECK(r.Failed());
    }
    {
        const Bytes two = {0xFF, 0xFF};
        BitReader r(two.data(), two.size());
        CHECK_EQ(r.ReadBits(16), uint64_t(0xFFFF));
        CHECK(!r.Failed());
        CHECK_EQ(r.ReadBits(1), uint64_t(0));
        CHECK(r.Failed());
    }
    {
        const Bytes eight(8, 0xFF);
        BitReader r(eight.data(), eight.size());
        CHECK_EQ(r.ReadBits(65), uint64_t(0));     // no such width, even with the bits there
        CHECK(r.Failed());
        BitReader whole(eight.data(), eight.size());
        CHECK(whole.ReadBits(64) == kMax64);
        CHECK(!whole.Failed());
    }
    {
        const Bytes three = {1, 2, 3};
        BitReader r(three.data(), three.size());
        Bytes out(4, 0xEE);
        CHECK(!r.ReadBytes(out.data(), 4));        // four bytes of three
        CHECK(r.Failed());
        CHECK(out == Bytes(4, 0xEE));              // untouched
    }
}

void testAVarintThatNeverEndsAndAnInvertedRangeAreFailuresOfTheReader() {
    {
        Bytes endless(9, 0xFF);
        endless.push_back(0x81);              // the tenth group holds 1 and says another follows
        BitReader r(endless.data(), endless.size());
        CHECK_EQ(r.ReadVarUint(), uint64_t(0));
        CHECK(r.Failed());
    }
    {
        const Bytes zeros(8, 0x00);
        BitReader r(zeros.data(), zeros.size());
        CHECK_EQ(r.ReadRange(10, 3), int64_t(10));   // lo above hi: lo back, failed, and not one bit read
        CHECK(r.Failed());
        CHECK_EQ(r.BitPosition(), size_t(0));
    }
}

void testAlignmentAndWholeBytes() {
    BitWriter w(16);
    CHECK(w.WriteBits(5, 3));
    const Bytes payload = {0x01, 0x02, 0x03};
    CHECK(w.WriteBytes(payload.data(), payload.size()));
    CHECK(!w.Failed());
    CHECK_TEXT(hex(w.Bytes()), "05010203");
    CHECK_EQ(w.BitCount(), size_t(32));

    BitReader r(w.Bytes().data(), w.Bytes().size());
    CHECK_EQ(r.ReadBits(3), uint64_t(5));
    Bytes out(3, 0);
    CHECK(r.ReadBytes(out.data(), out.size()));
    CHECK(out == payload);
    CHECK(r.FinishedCleanly());

    // Padding that is not zero is a second way to say the same thing, and is refused.
    const Bytes dirty = {0x0D, 0x01, 0x02, 0x03};     // bits 3.. of the first byte are 1,0,0,0,0 ... with bit 3 set
    BitReader d(dirty.data(), dirty.size());
    CHECK_EQ(d.ReadBits(3), uint64_t(5));
    Bytes sink(3, 0);
    CHECK(!d.ReadBytes(sink.data(), sink.size()));
    CHECK(d.Failed());

    // Aligning when already aligned writes and skips nothing.
    BitWriter a(16);
    CHECK(a.WriteBits(0xFF, 8));
    a.AlignToByte();
    CHECK_EQ(a.BitCount(), size_t(8));
    a.AlignToByte();
    CHECK_EQ(a.BitCount(), size_t(8));
    // Zero length is a whole-bytes write of nothing, and aligns.
    BitWriter z(16);
    CHECK(z.WriteBool(true));
    CHECK(z.WriteBytes(nullptr, 0));
    CHECK_EQ(z.BitCount(), size_t(8));
    // The cap applies to whole bytes too.
    BitWriter cap(3);
    CHECK(cap.WriteBytes(payload.data(), payload.size()));
    CHECK(!cap.Failed());
    const Bytes four = {1, 2, 3, 4};
    BitWriter tight(3);
    CHECK(!tight.WriteBytes(four.data(), four.size()));
    CHECK(tight.Failed());
    CHECK_EQ(tight.BitCount(), size_t(0));
}

void testAMessageEndsWhereItSaidItDid() {
    const Bytes clean = {0x07};
    BitReader a(clean.data(), clean.size());
    CHECK_EQ(a.ReadBits(3), uint64_t(7));
    CHECK(a.FinishedCleanly());            // five zero bits of padding

    const Bytes dirty = {0x0F};
    BitReader b(dirty.data(), dirty.size());
    CHECK_EQ(b.ReadBits(3), uint64_t(7));
    CHECK(!b.FinishedCleanly());           // a one in the padding

    const Bytes extra = {0x07, 0x00};
    BitReader c(extra.data(), extra.size());
    CHECK_EQ(c.ReadBits(3), uint64_t(7));
    CHECK(!c.FinishedCleanly());           // a whole byte nobody asked for, even a zero one

    const Bytes exact = {0xAB, 0xCD};
    BitReader d(exact.data(), exact.size());
    CHECK_EQ(d.ReadBits(16), uint64_t(0xCDAB));
    CHECK(d.FinishedCleanly());

    BitReader e(exact.data(), exact.size());
    CHECK_EQ(e.ReadBits(8), uint64_t(0xAB));
    CHECK(!e.FinishedCleanly());           // a byte is left
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The checksum and the packet
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testTheChecksumIsTheOneEverythingElseCallsCrc32() {
    // Values from a second implementation (zlib's, through Python), not from this one.
    const Bytes check = asBytes("123456789");
    CHECK_EQ(Crc32(check.data(), check.size()), uint32_t(0xCBF43926u));
    const Bytes a = asBytes("a");
    CHECK_EQ(Crc32(a.data(), a.size()), uint32_t(0xE8B7BE43u));
    const Bytes zero = {0};
    CHECK_EQ(Crc32(zero.data(), zero.size()), uint32_t(0xD202EF8Du));
    CHECK_EQ(Crc32(nullptr, 0), uint32_t(0));

    // The seed is xored into the start: nothing at all gives the seed back, and a seeded run differs from the plain one.
    CHECK_EQ(Crc32(nullptr, 0, 0x31535353u), uint32_t(0x31535353u));
    CHECK_EQ(Crc32(check.data(), check.size(), 0x31535353u), uint32_t(0x86999792u));
    CHECK(Crc32(check.data(), check.size(), 1) != Crc32(check.data(), check.size(), 2));
    CHECK_EQ(Crc32(check.data(), check.size(), 0), Crc32(check.data(), check.size()));
}

InputPacket goldenPacket() {
    InputPacket p;
    p.slot = 3;
    p.newestTick = 5;
    p.payloads = {{0xAA, 0xBB}, {}, {0x01}};
    return p;
}

void testThePacketIsTheBytesTheWireFormatSays() {
    const InputPacket p = goldenPacket();
    Bytes body;
    CHECK(EncodeInputBody(p, body));
    // 0x11 is version 1 in the low four bits and kind 1 in the high four; 0x23 is slot 3 and count - 1 = 2; the tick 5; then a length and its bytes for each, newest first.
    CHECK_TEXT(hex(body), "11230502aabb000101");

    Bytes wire;
    CHECK(EncodeInputPacket(p, kDefaultProtocolId, wire));
    CHECK_TEXT(hex(wire), "11230502aabb0001014a482ee6");     // the seal is the CRC-32 of the body seeded with the protocol id, little-endian

    InputPacket back;
    CHECK(DecodeInputPacket(wire.data(), wire.size(), kDefaultProtocolId, back) == DecodeStatus::Ok);
    CHECK(back == p);

    InputPacket bodyBack;
    CHECK(DecodeInputBody(body.data(), body.size(), bodyBack) == DecodeStatus::Ok);
    CHECK(bodyBack == p);

    // A second, with a slot that fills its four bits, a count of one and a tick that needs two groups.
    InputPacket q;
    q.slot = 15;
    q.newestTick = 300;
    q.payloads = {{1, 2, 3}};
    Bytes wire2;
    CHECK(EncodeInputPacket(q, kDefaultProtocolId, wire2));
    CHECK_TEXT(hex(wire2), "110fac02030102034106e250");
    InputPacket back2;
    CHECK(DecodeInputPacket(wire2.data(), wire2.size(), kDefaultProtocolId, back2) == DecodeStatus::Ok);
    CHECK(back2 == q);

    CHECK_TEXT(DecodeStatusName(DecodeStatus::Ok), "ok");
    CHECK_TEXT(DecodeStatusName(DecodeStatus::BadChecksum), "bad checksum");
}

InputPacket randomPacket(Rng& rng) {
    InputPacket p;
    p.slot = uint8_t(rng.below(kMaxSlots));
    const size_t count = size_t(1 + rng.below(kMaxRedundancy));
    const uint64_t choice = rng.below(6);
    uint64_t newest = 0;
    switch (choice) {
        case 0: newest = count - 1; break;
        case 1: newest = rng.below(200); break;
        case 2: newest = 127 + rng.below(3); break;
        case 3: newest = rng.below(uint64_t(1) << 32); break;
        case 4: newest = kMax64 - rng.below(4); break;
        default: newest = rng.next(); break;
    }
    if (newest < count - 1) newest = count - 1;
    p.newestTick = newest;
    for (size_t i = 0; i < count; ++i) {
        size_t length = size_t(rng.below(8));
        if (rng.below(8) == 0) length = size_t(rng.below(kMaxPayloadBytes + 1));
        Bytes payload(length);
        for (uint8_t& b : payload) b = uint8_t(rng.next());
        p.payloads.push_back(payload);
    }
    return p;
}

void testEveryPacketThatCanBeSaidRoundTripsAndHasOneEncoding() {
    Rng rng(12345);
    unsigned encoded = 0;
    for (int i = 0; i < 1500; ++i) {
        const InputPacket p = randomPacket(rng);
        Bytes wire;
        if (!EncodeInputPacket(p, kDefaultProtocolId, wire)) {
            // Only what does not fit a datagram is refused here, and then it is refused with nothing left behind.
            CHECK(wire.empty());
            continue;
        }
        ++encoded;
        CHECK(wire.size() <= Transport::kMaxDatagramBytes);
        InputPacket back;
        CHECK(DecodeInputPacket(wire.data(), wire.size(), kDefaultProtocolId, back) == DecodeStatus::Ok);
        CHECK(back == p);
        Bytes again;
        CHECK(EncodeInputPacket(back, kDefaultProtocolId, again));
        CHECK(again == wire);
    }
    CHECK(encoded > 1000);   // the generator makes mostly packets that fit, or this case holds little
}

void testEveryStrictPrefixIsRefused() {
    Rng rng(777);
    std::vector<InputPacket> packets = {goldenPacket()};
    for (int i = 0; i < 40; ++i) {
        InputPacket p = randomPacket(rng);
        Bytes probe;
        if (EncodeInputPacket(p, kDefaultProtocolId, probe)) packets.push_back(p);
    }
    for (const InputPacket& p : packets) {
        Bytes body;
        CHECK(EncodeInputBody(p, body));
        Bytes wire;
        CHECK(EncodeInputPacket(p, kDefaultProtocolId, wire));
        for (size_t n = 0; n < wire.size(); ++n) {
            InputPacket out;
            const DecodeStatus s = DecodeInputPacket(wire.data(), n, kDefaultProtocolId, out);
            CHECK_MSG(s != DecodeStatus::Ok, "a datagram cut to " + std::to_string(n) + " of " + std::to_string(wire.size()) + " bytes was accepted");
            if (n < 8) CHECK(s == DecodeStatus::TooShort);   // the smallest sealed packet is four bytes of body and the four of the seal
        }
        for (size_t n = 0; n < body.size(); ++n) {
            InputPacket out;
            const DecodeStatus s = DecodeInputBody(body.data(), n, out);
            CHECK_MSG(s != DecodeStatus::Ok, "a body cut to " + std::to_string(n) + " of " + std::to_string(body.size()) + " bytes was accepted");
        }
    }
}

void testEveryFlippedBitOfADatagramIsRefused() {
    Rng rng(4242);
    std::vector<InputPacket> packets = {goldenPacket()};
    for (int i = 0; i < 30; ++i) {
        InputPacket p = randomPacket(rng);
        Bytes probe;
        if (EncodeInputPacket(p, kDefaultProtocolId, probe)) packets.push_back(p);
    }
    for (const InputPacket& p : packets) {
        Bytes wire;
        CHECK(EncodeInputPacket(p, kDefaultProtocolId, wire));
        for (size_t byte = 0; byte < wire.size(); ++byte) {
            for (unsigned bit = 0; bit < 8; ++bit) {
                Bytes hurt = wire;
                hurt[byte] = uint8_t(hurt[byte] ^ (1u << bit));
                InputPacket out;
                const DecodeStatus s = DecodeInputPacket(hurt.data(), hurt.size(), kDefaultProtocolId, out);
                // A CRC-32 sees every single-bit error, so the seal refuses all of them, and it is the checksum's word and not a coincidence of the body's layout.
                CHECK_MSG(s == DecodeStatus::BadChecksum, "bit " + std::to_string(bit) + " of byte " + std::to_string(byte) + " read as " + DecodeStatusName(s));
            }
        }
    }
}

void testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket() {
    // Without the seal there is nothing but the layout to refuse a hurt message, so what is held is the weaker and still total claim: every flip of every bit, and every byte
    // replaced by every other value, is either refused or a packet that says itself in exactly the bytes it was read from.
    Rng rng(99);
    std::vector<InputPacket> packets = {goldenPacket()};
    InputPacket q; q.slot = 15; q.newestTick = 300; q.payloads = {{1, 2, 3}};
    packets.push_back(q);
    for (int i = 0; i < 6; ++i) {
        InputPacket p = randomPacket(rng);
        Bytes probe;
        if (EncodeInputBody(p, probe) && probe.size() < 200) packets.push_back(p);
    }
    unsigned accepted = 0, refused = 0;
    for (const InputPacket& p : packets) {
        Bytes body;
        CHECK(EncodeInputBody(p, body));
        for (size_t byte = 0; byte < body.size(); ++byte) {
            for (unsigned value = 0; value < 256; ++value) {
                if (value == body[byte]) continue;
                Bytes hurt = body;
                hurt[byte] = uint8_t(value);
                InputPacket out;
                const DecodeStatus s = DecodeInputBody(hurt.data(), hurt.size(), out);
                if (s != DecodeStatus::Ok) { ++refused; continue; }
                ++accepted;
                Bytes again;
                CHECK(EncodeInputBody(out, again));
                CHECK_MSG(again == hurt, "a body that read did not say itself in the same bytes");
                CHECK(!(out == p));
            }
        }
    }
    CHECK(accepted > 0);   // a payload byte changed is another packet: if nothing was ever accepted the loop is not looking at what it thinks
    CHECK(refused > 0);
}

void testAnotherGamesDatagramIsRefusedWhole() {
    const InputPacket p = goldenPacket();
    Bytes wire;
    CHECK(EncodeInputPacket(p, kDefaultProtocolId, wire));
    InputPacket out;
    CHECK(DecodeInputPacket(wire.data(), wire.size(), kDefaultProtocolId + 1, out) == DecodeStatus::BadChecksum);
    CHECK(DecodeInputPacket(wire.data(), wire.size(), 0, out) == DecodeStatus::BadChecksum);
    // The protocol id is the seed of the checksum and nothing else: the same bytes sealed under 7 read under 7.
    Bytes body;
    CHECK(EncodeInputBody(p, body));
    const Bytes sealed7 = SealBody(body, 7);
    CHECK(DecodeInputPacket(sealed7.data(), sealed7.size(), 7, out) == DecodeStatus::Ok);
    CHECK(out == p);
    CHECK(DecodeInputPacket(sealed7.data(), sealed7.size(), kDefaultProtocolId, out) == DecodeStatus::BadChecksum);
    CHECK_EQ(sealed7.size(), body.size() + kSealBytes);
    CHECK(Bytes(sealed7.begin(), sealed7.begin() + std::ptrdiff_t(body.size())) == body);
}

void testAVersionAndAKindThisBuildDoesNotKnowAreNamedBeforeTheBodyIsRead() {
    InputPacket probe;
    const Bytes good = fromHex("11230502aabb000101");
    auto status = [&](const Bytes& body) {
        const Bytes sealed = SealBody(body, kDefaultProtocolId);
        return DecodeInputPacket(sealed.data(), sealed.size(), kDefaultProtocolId, probe);
    };
    CHECK(status(good) == DecodeStatus::Ok);
    Bytes v2 = good; v2[0] = 0x12;
    CHECK(status(v2) == DecodeStatus::BadVersion);
    Bytes v0 = good; v0[0] = 0x10;
    CHECK(status(v0) == DecodeStatus::BadVersion);
    Bytes k2 = good; k2[0] = 0x21;
    CHECK(status(k2) == DecodeStatus::BadKind);
    Bytes k0 = good; k0[0] = 0x01;
    CHECK(status(k0) == DecodeStatus::BadKind);
    Bytes both = good; both[0] = 0x22;
    CHECK(status(both) == DecodeStatus::BadVersion);   // the version is read first: a kind means nothing in a version one does not know

    // WHAT COMES BEFORE THEM (S26 review: the case's old name said "before anything else", and the README with it): a datagram's size and its seal are judged first, so a packet of a version
    // this build does not know that is sealed another way reads BadChecksum and not BadVersion. A body with no seal has nothing before its version.
    const Bytes otherSeal = SealBody(v2, kDefaultProtocolId + 1);
    CHECK(DecodeInputPacket(otherSeal.data(), otherSeal.size(), kDefaultProtocolId, probe) == DecodeStatus::BadChecksum);
    CHECK(DecodeInputBody(v2.data(), v2.size(), probe) == DecodeStatus::BadVersion);
    CHECK(DecodeInputBody(k2.data(), k2.size(), probe) == DecodeStatus::BadKind);
}

void testWhatIsNotTheOneEncodingIsMalformed() {
    InputPacket out;
    auto status = [&](const char* bodyHex) {
        const Bytes sealed = SealBody(fromHex(bodyHex), kDefaultProtocolId);
        return DecodeInputPacket(sealed.data(), sealed.size(), kDefaultProtocolId, out);
    };
    CHECK(status("11230502aabb000101") == DecodeStatus::Ok);
    CHECK(status("11230502aabb00010100") == DecodeStatus::Malformed);        // a byte after the last payload
    CHECK(status("11230502aabb0001") == DecodeStatus::Malformed);            // the last payload's byte is missing
    CHECK(status("1123850002aabb000101") == DecodeStatus::Malformed);        // the tick 5 in two groups
    CHECK(status("11230102aabb000101") == DecodeStatus::Malformed);          // three payloads and a newest tick of 1: tick -1 is not a tick
    CHECK(status("11230002aabb000101") == DecodeStatus::Malformed);          // and a newest tick of 0
    CHECK(status("11230500") == DecodeStatus::Malformed);                    // the count says three and one payload is all there is
    CHECK(status("1123ffffffffffffffffffff01") == DecodeStatus::Malformed);  // a tick of eleven groups
    // A payload length that is more than is left.
    CHECK(status("112005ff00") == DecodeStatus::Malformed);
    // The smallest packet there can be: slot 0, one payload of nothing, at tick 0.
    CHECK(status("11000000") == DecodeStatus::Ok);
    CHECK(out.slot == 0 && out.newestTick == 0 && out.payloads.size() == 1 && out.payloads[0].empty());
}

void testSizesAreBoundedBothWays() {
    InputPacket out;
    CHECK(DecodeInputPacket(nullptr, 0, kDefaultProtocolId, out) == DecodeStatus::TooShort);
    CHECK(DecodeInputBody(nullptr, 0, out) == DecodeStatus::TooShort);
    const Bytes three(3, 0x11);
    CHECK(DecodeInputBody(three.data(), three.size(), out) == DecodeStatus::TooShort);
    const Bytes seven(7, 0x11);
    CHECK(DecodeInputPacket(seven.data(), seven.size(), kDefaultProtocolId, out) == DecodeStatus::TooShort);

    // One byte over a datagram is named before the checksum is computed, whatever the bytes are.
    const Bytes big(Transport::kMaxDatagramBytes + 1, 0);
    CHECK(DecodeInputPacket(big.data(), big.size(), kDefaultProtocolId, out) == DecodeStatus::TooLong);
    const Bytes bigBody(Transport::kMaxDatagramBytes - kSealBytes + 1, 0);
    CHECK(DecodeInputBody(bigBody.data(), bigBody.size(), out) == DecodeStatus::TooLong);
    // A hugely long claim is not read (nor allocated for): the size alone is enough.
    CHECK(DecodeInputPacket(big.data(), size_t(1) << 40, kDefaultProtocolId, out) == DecodeStatus::TooLong);

    // A null buffer that claims bytes holds none (S26 review: the packet's decoder read its seal through it, a crash where the body's decoder and the reader answer with a status): too
    // short, from both, with nothing left in `out`. And a claim over a datagram is still named by its size, whatever the pointer is.
    out = goldenPacket();
    CHECK(DecodeInputPacket(nullptr, 100, kDefaultProtocolId, out) == DecodeStatus::TooShort);
    CHECK(out == InputPacket{});
    out = goldenPacket();
    CHECK(DecodeInputBody(nullptr, 100, out) == DecodeStatus::TooShort);
    CHECK(out == InputPacket{});
    CHECK(DecodeInputPacket(nullptr, Transport::kMaxDatagramBytes + 1, kDefaultProtocolId, out) == DecodeStatus::TooLong);
    CHECK(DecodeInputBody(nullptr, Transport::kMaxDatagramBytes - kSealBytes + 1, out) == DecodeStatus::TooLong);

    // The largest packet that is a datagram: sixteen payloads, 1,200 bytes with the seal. One byte more is refused to encode.
    for (size_t extra = 8; extra <= 10; ++extra) {
        InputPacket p;
        p.slot = 1;
        p.newestTick = 100;
        for (unsigned i = 0; i < kMaxRedundancy; ++i) p.payloads.push_back(Bytes(73, uint8_t(i)));
        p.payloads[0].resize(73 + extra, 0x5A);
        Bytes wire;
        const bool ok = EncodeInputPacket(p, kDefaultProtocolId, wire);
        const size_t size = 3 + kSealBytes + (kMaxRedundancy * 74 + extra);
        CHECK_EQ(size, size_t(1191 + extra));
        if (size <= Transport::kMaxDatagramBytes) {
            CHECK_MSG(ok, "a packet of " + std::to_string(size) + " bytes was refused");
            CHECK_EQ(wire.size(), size);
            InputPacket back;
            CHECK(DecodeInputPacket(wire.data(), wire.size(), kDefaultProtocolId, back) == DecodeStatus::Ok);
            CHECK(back == p);
        } else {
            CHECK_MSG(!ok, "a packet of " + std::to_string(size) + " bytes was encoded");
            CHECK(wire.empty());
        }
    }
}

void testADecodeThatRefusesLeavesNothingBehind() {
    // A caller's packet from the last datagram is not still there after a refused one.
    const Bytes junk = {0x00};
    InputPacket stale = goldenPacket();
    CHECK(DecodeInputBody(junk.data(), junk.size(), stale) == DecodeStatus::TooShort);
    CHECK(stale == InputPacket{});
    stale = goldenPacket();
    CHECK(DecodeInputPacket(junk.data(), junk.size(), kDefaultProtocolId, stale) == DecodeStatus::TooShort);
    CHECK(stale == InputPacket{});
}

void testWhatCannotBeSaidIsRefusedAndLeavesNothing() {
    Bytes out = {1, 2, 3};
    InputPacket p = goldenPacket();
    CHECK(EncodeInputBody(p, out));
    CHECK(!out.empty());

    InputPacket slot16 = p; slot16.slot = 16;
    out = {9};
    CHECK(!EncodeInputBody(slot16, out));
    CHECK(out.empty());
    InputPacket slot255 = p; slot255.slot = 255;
    CHECK(!EncodeInputBody(slot255, out));
    InputPacket slot15 = p; slot15.slot = 15;
    CHECK(EncodeInputBody(slot15, out));

    InputPacket none = p; none.payloads.clear();
    CHECK(!EncodeInputBody(none, out));
    CHECK(out.empty());

    InputPacket seventeen = p; seventeen.newestTick = 100; seventeen.payloads.assign(17, Bytes{1});
    CHECK(!EncodeInputBody(seventeen, out));
    InputPacket sixteen = p; sixteen.newestTick = 100; sixteen.payloads.assign(16, Bytes{1});
    CHECK(EncodeInputBody(sixteen, out));

    InputPacket longPayload = p; longPayload.payloads[0] = Bytes(256, 0);
    CHECK(!EncodeInputBody(longPayload, out));
    InputPacket longestPayload = p; longestPayload.payloads[0] = Bytes(255, 0);
    CHECK(EncodeInputBody(longestPayload, out));

    InputPacket early = p; early.newestTick = 1;   // three payloads reach back to tick -1
    CHECK(!EncodeInputBody(early, out));
    InputPacket firstTicks = p; firstTicks.newestTick = 2;
    CHECK(EncodeInputBody(firstTicks, out));

    Bytes sealed = {7};
    CHECK(!EncodeInputPacket(slot16, kDefaultProtocolId, sealed));
    CHECK(sealed.empty());
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The loopback network, on a clock moved by hand
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

void testEndpointsAreNumberedFromOneOnTheLoopbackHost() {
    VirtualTime time;
    LoopbackNetwork net(time);
    CHECK_EQ(net.Endpoints(), size_t(0));
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    LoopbackTransport& c = net.Open();
    CHECK_EQ(net.Endpoints(), size_t(3));
    CHECK(a.LocalAddress() == (Address{kLoopbackHost, 1}));
    CHECK(b.LocalAddress() == (Address{kLoopbackHost, 2}));
    CHECK(c.LocalAddress() == (Address{kLoopbackHost, 3}));
    CHECK(a.LocalAddress() != b.LocalAddress());
    CHECK_EQ(kLoopbackHost, uint32_t(127u << 24 | 1));
    const Address low{1, 5}, samePortHigher{1, 6}, otherHostLow{1, 9}, otherHost{2, 0};
    CHECK(low < samePortHigher);
    CHECK(otherHostLow < otherHost);
    CHECK(!(otherHost < otherHostLow));
    CHECK(!(low < low));
}

void testADatagramArrivesWhenItsTimeHasComeAndNotBefore() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    net.SetLatency(5000);
    CHECK_EQ(net.Latency(), uint64_t(5000));

    const Bytes payload = {1, 2, 3, 4};
    CHECK(a.Send(b.LocalAddress(), payload.data(), payload.size()));
    CHECK_EQ(b.InboxSize(), size_t(1));      // in flight counts as in the inbox
    Datagram d;
    CHECK(!b.Receive(d));
    time.Advance(4999);
    CHECK(!b.Receive(d));
    CHECK_EQ(b.Counters().received, uint64_t(0));
    time.Advance(1);
    CHECK(b.Receive(d));
    CHECK(d.bytes == payload);
    CHECK(d.from == a.LocalAddress());
    CHECK(!b.Receive(d));                    // once
    CHECK_EQ(b.InboxSize(), size_t(0));
    CHECK(!a.Receive(d));                    // and nobody else's
}

void testZeroLatencyIsImmediate() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    const Bytes payload = {42};
    CHECK(a.Send(b.LocalAddress(), payload.data(), payload.size()));
    Datagram d;
    CHECK(b.Receive(d));
    CHECK(d.bytes == payload);
}

void testDatagramsComeOutByArrivalThenByTheOrderTheyWereSent() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    net.SetLatency(5000);
    const Bytes first = {1}, second = {2}, third = {3}, fourth = {4};
    CHECK(a.Send(b.LocalAddress(), first.data(), 1));       // arrives at 5000
    time.Advance(1000);
    net.SetLatency(1000);                                   // changes what is sent from now on and not what is in flight
    CHECK(a.Send(b.LocalAddress(), second.data(), 1));      // arrives at 2000: overtakes the first
    CHECK(a.Send(b.LocalAddress(), third.data(), 1));       // arrives at 2000 too, and was sent after the second
    net.SetLatency(4000);
    CHECK(a.Send(b.LocalAddress(), fourth.data(), 1));      // arrives at 5000, with the first, and was sent after it

    Datagram d;
    CHECK(!b.Receive(d));
    time.Advance(1000);                                     // 2000
    CHECK(b.Receive(d)); CHECK(d.bytes == second);
    CHECK(b.Receive(d)); CHECK(d.bytes == third);
    CHECK(!b.Receive(d));
    time.Advance(2999);                                     // 4999
    CHECK(!b.Receive(d));
    time.Advance(1);                                        // 5000
    CHECK(b.Receive(d)); CHECK(d.bytes == first);
    CHECK(b.Receive(d)); CHECK(d.bytes == fourth);
    CHECK(!b.Receive(d));
}

void testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();

    const Bytes max(Transport::kMaxDatagramBytes, 0x7E);
    CHECK(a.Send(b.LocalAddress(), max.data(), max.size()));
    const Bytes over(Transport::kMaxDatagramBytes + 1, 0x7E);
    CHECK(!a.Send(b.LocalAddress(), over.data(), over.size()));
    CHECK(!a.Send(b.LocalAddress(), max.data(), 0));
    CHECK(!a.Send(b.LocalAddress(), nullptr, 0));
    CHECK_EQ(a.Counters().sent, uint64_t(1));
    CHECK_EQ(a.Counters().bytesSent, uint64_t(Transport::kMaxDatagramBytes));
    CHECK_EQ(a.Counters().refused, uint64_t(3));
    CHECK_EQ(b.InboxSize(), size_t(1));

    // An address nobody has: the datagram is accepted, as UDP accepts it, and is counted as gone.
    const Bytes one = {9};
    CHECK(a.Send(Address{kLoopbackHost, 99}, one.data(), one.size()));
    CHECK(a.Send(Address{0x0A000001u, 1}, one.data(), one.size()));      // port 1 of another host is not port 1 of this one
    CHECK(a.Send(Address{kLoopbackHost, 0}, one.data(), one.size()));    // ports start at 1: port 0 is nobody's, and not the first endpoint's
    CHECK_EQ(a.Counters().sent, uint64_t(4));
    CHECK_EQ(a.Counters().droppedNoRoute, uint64_t(3));
    CHECK_EQ(a.InboxSize(), size_t(0));
    CHECK_EQ(a.Counters().refused, uint64_t(3));
    CHECK_EQ(b.InboxSize(), size_t(1));
    CHECK_EQ(net.Endpoints(), size_t(2));
}

void testAnInboxThatIsFullDropsAndCountsAndTheRestIsKept() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    for (size_t i = 0; i < LoopbackTransport::kMaxInbox + 5; ++i) {
        const Bytes payload = {uint8_t(i), uint8_t(i >> 8)};
        CHECK(a.Send(b.LocalAddress(), payload.data(), payload.size()));
    }
    CHECK_EQ(b.InboxSize(), LoopbackTransport::kMaxInbox);
    CHECK_EQ(b.Counters().droppedFull, uint64_t(5));
    CHECK_EQ(a.Counters().sent, uint64_t(LoopbackTransport::kMaxInbox + 5));
    // The ones that were kept are the first ones, in order, and nothing of the dropped ones is in them.
    for (size_t i = 0; i < LoopbackTransport::kMaxInbox; ++i) {
        Datagram d;
        CHECK(b.Receive(d));
        CHECK(d.bytes == (Bytes{uint8_t(i), uint8_t(i >> 8)}));
    }
    Datagram d;
    CHECK(!b.Receive(d));
    CHECK_EQ(b.Counters().received, uint64_t(LoopbackTransport::kMaxInbox));
    // The room is back once they are read.
    const Bytes again = {1};
    CHECK(a.Send(b.LocalAddress(), again.data(), 1));
    CHECK(b.Receive(d));
}

void testCountersAddUp() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    const Bytes five(5, 1), seven(7, 2);
    CHECK(a.Send(b.LocalAddress(), five.data(), five.size()));
    CHECK(a.Send(b.LocalAddress(), seven.data(), seven.size()));
    CHECK(b.Send(a.LocalAddress(), five.data(), five.size()));
    Datagram d;
    CHECK(b.Receive(d));
    CHECK(a.Receive(d));
    CHECK_EQ(a.Counters().sent, uint64_t(2));
    CHECK_EQ(a.Counters().bytesSent, uint64_t(12));
    CHECK_EQ(a.Counters().received, uint64_t(1));
    CHECK_EQ(a.Counters().bytesReceived, uint64_t(5));
    CHECK_EQ(b.Counters().sent, uint64_t(1));
    CHECK_EQ(b.Counters().bytesSent, uint64_t(5));
    CHECK_EQ(b.Counters().received, uint64_t(1));
    CHECK_EQ(b.Counters().bytesReceived, uint64_t(5));
    CHECK_EQ(b.InboxSize(), size_t(1));      // the seven are still there
}

void testASendCopiesItsBytesAndAnEndpointMaySendToItself() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& a = net.Open();
    Bytes payload = {1, 2, 3};
    CHECK(a.Send(a.LocalAddress(), payload.data(), payload.size()));
    payload[0] = 99;                          // the caller's buffer is its own again
    Datagram d;
    CHECK(a.Receive(d));
    CHECK(d.bytes == (Bytes{1, 2, 3}));
    CHECK(d.from == a.LocalAddress());
}

void testTimeNeverWrapsAndNeitherDoesAnArrival() {
    VirtualTime time;
    time.Advance(kMax64 - 10);
    time.Advance(5);
    CHECK_EQ(time.NowMicros(), kMax64 - 5);
    time.Advance(kMax64);
    CHECK_EQ(time.NowMicros(), kMax64);
    time.Advance(1);
    CHECK_EQ(time.NowMicros(), kMax64);

    VirtualTime late;
    late.Advance(kMax64 - 10);
    LoopbackNetwork net(late);
    LoopbackTransport& a = net.Open();
    LoopbackTransport& b = net.Open();
    net.SetLatency(100);                      // arrival would be past the largest time: it is that time and not a small one
    const Bytes one = {1};
    CHECK(a.Send(b.LocalAddress(), one.data(), 1));
    Datagram d;
    CHECK(!b.Receive(d));                     // a wrapped arrival would be long ago, and read at once
    late.Advance(10);
    CHECK(b.Receive(d));
}

void testThereAreOnlySoManyEndpoints() {
    VirtualTime time;
    LoopbackNetwork net(time);
    for (size_t i = 0; i < LoopbackNetwork::kMaxEndpoints; ++i) net.Open();
    CHECK_EQ(net.Endpoints(), LoopbackNetwork::kMaxEndpoints);
    bool threw = false;
    try {
        net.Open();
    } catch (const std::length_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK_EQ(net.Endpoints(), LoopbackNetwork::kMaxEndpoints);
}

void testAPacketCrossesTheNetworkAsItLeftIt() {
    VirtualTime time;
    LoopbackNetwork net(time);
    LoopbackTransport& sender = net.Open();
    LoopbackTransport& receiver = net.Open();
    net.SetLatency(16667);

    Rng rng(2024);
    std::vector<InputPacket> sent;
    for (int i = 0; i < 20; ++i) {
        InputPacket p = randomPacket(rng);
        Bytes wire;
        if (!EncodeInputPacket(p, kDefaultProtocolId, wire)) continue;
        CHECK(sender.Send(receiver.LocalAddress(), wire.data(), wire.size()));
        sent.push_back(p);
        time.Advance(1000);
    }
    time.Advance(16667);
    size_t got = 0;
    Datagram d;
    while (receiver.Receive(d)) {
        InputPacket p;
        CHECK(DecodeInputPacket(d.bytes.data(), d.bytes.size(), kDefaultProtocolId, p) == DecodeStatus::Ok);
        CHECK(got < sent.size() && p == sent[got]);
        ++got;
    }
    CHECK_EQ(got, sent.size());
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// No clock, no thread, no socket
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// The tokens of a clock, a sleep, a thread or a socket, looked for in the code of the wire's files with their comments removed (a comment may say what a file does not do).
// The socket's own tokens: its name, its system calls and types and the headers that bring them in. The review of round 3 found that a file that named none of "socket", "<winsock" and "<sys/" (a
// `::sendto` after `<netinet/in.h>`, a `SOCKET` after `<ws2tcpip.h>`, a `::recvfrom` after `<arpa/inet.h>`) passed the scan. Case-sensitive, on the code with its comments removed.
std::vector<std::string> socketTokens() {
    return {"socket", "<winsock", "<sys/", "<ws2tcpip", "<netinet/", "<arpa/", "<netdb.h>", "<fcntl.h>", "<unistd.h>", "<poll.h>", "sendto", "recvfrom", "sockaddr", "AF_INET", "SOCK_", "SOCKET", "WSA",
            "getaddrinfo", "bind(", "::connect("};
}

std::vector<std::string> forbiddenTokens() {
    std::vector<std::string> tokens = {"chrono", "steady_clock", "system_clock", "high_resolution_clock", "gettimeofday", "clock_gettime", "QueryPerformance", "GetTickCount", "timeGetTime", "sleep",
                                       "this_thread", "<thread>", "<ctime>", "<time.h>", "std::time", "<mutex>", "<atomic>", "<windows.h>"};
    for (const std::string& token : socketTokens()) tokens.push_back(token);
    return tokens;
}

// What no file may name, the exemptions below or not: a thread is never CREATED in the network code (so nothing is added to the tsan list and no thread's timing reaches a tick). `<thread>` and
// `this_thread` are allowed to the one file that sleeps, for `sleep_for`; making a thread is none of its business.
std::vector<std::string> neverTokens() {
    return {"std::thread", "std::jthread", "std::async", "pthread", "_beginthread", "CreateThread", "<future>", "std::condition_variable", "<condition_variable>"};
}

// THE TWO EXEMPTIONS (S26, round 3): the wall-time source reads a clock and sleeps, and is the ONE file of the folder that may; the UDP transport names a socket and Winsock and its system headers,
// and is the one that may. Each is exempt from its own category only: WallTime names no socket and UdpTransport no clock, which is the claim ("the wall clock may only decide WHEN a tick runs,
// and a socket is drained once per frame") put where a scan can hold it. A new file of the folder that wants either is a decision for this table, with a reason.
std::vector<std::string> allowedTokensOf(const std::string& file) {
    if (file == "WallTime.cpp") return {"chrono", "steady_clock", "sleep", "this_thread", "<thread>"};
    if (file == "UdpTransport.cpp") return socketTokens();
    if (file == "UdpTransport.hpp") return {"socket"};
    return {};
}

// `text` without its line and block comments.
std::string withoutComments(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        if (text.compare(i, 2, "//") == 0) {
            while (i < text.size() && text[i] != '\n') ++i;
        } else if (text.compare(i, 2, "/*") == 0) {
            const size_t end = text.find("*/", i + 2);
            i = end == std::string::npos ? text.size() : end + 2;
        } else {
            out += text[i++];
        }
    }
    return out;
}

// The first token `text` names that it may not, or empty: the forbidden ones less `allowed`, then the ones nobody may.
std::string firstForbidden(const std::string& text, const std::vector<std::string>& allowed = {}) {
    const std::string code = withoutComments(text);
    for (const std::string& token : forbiddenTokens()) {
        if (std::find(allowed.begin(), allowed.end(), token) != allowed.end()) continue;
        if (code.find(token) != std::string::npos) return token;
    }
    for (const std::string& token : neverTokens())
        if (code.find(token) != std::string::npos) return token;
    return {};
}

void testTheWireCodeHasNoClockNoThreadAndNoSocket() {
    // The scan can see: planted text of each kind is found.
    CHECK_TEXT(firstForbidden("auto t = std::chrono::steady_clock::now();"), "chrono");
    CHECK_TEXT(firstForbidden("std::this_thread::sleep_for(x);"), "sleep");
    CHECK_TEXT(firstForbidden("int s = ::socket(AF_INET, SOCK_DGRAM, 0);"), "socket");
    CHECK_TEXT(firstForbidden("QueryPerformanceCounter(&c);"), "QueryPerformance");
    CHECK_TEXT(firstForbidden("uint32_t NowMicros() const override { return m_now; }"), "");
    CHECK_TEXT(firstForbidden("// no std::chrono and no socket here\nint x; /* sleep */ int y;"), "");   // a comment is not code
    CHECK_TEXT(firstForbidden("int x; // fine\nauto t = std::chrono::steady_clock::now();"), "chrono");
    CHECK_TEXT(firstForbidden("#include <thread>\nvoid f() {}"), "<thread>");
    // The exemptions are of their own category only: a clock is allowed to the clock's file and a socket is not, a socket to the socket's and a clock is not, and a thread to nobody.
    CHECK_TEXT(firstForbidden("auto t = std::chrono::steady_clock::now();", allowedTokensOf("WallTime.cpp")), "");
    CHECK_TEXT(firstForbidden("std::this_thread::sleep_for(x);", allowedTokensOf("WallTime.cpp")), "");
    CHECK_TEXT(firstForbidden("int s = ::socket(AF_INET, SOCK_DGRAM, 0);", allowedTokensOf("WallTime.cpp")), "socket");
    CHECK_TEXT(firstForbidden("int s = ::socket(AF_INET, SOCK_DGRAM, 0);\n#include <sys/socket.h>\n#include <winsock2.h>", allowedTokensOf("UdpTransport.cpp")), "");
    CHECK_TEXT(firstForbidden("auto t = std::chrono::steady_clock::now();", allowedTokensOf("UdpTransport.cpp")), "chrono");
    CHECK_TEXT(firstForbidden("QueryPerformanceCounter(&c);", allowedTokensOf("UdpTransport.cpp")), "QueryPerformance");
    // The socket's calls, types and headers are the socket's whether or not the text says "socket" (the review: a file with `::sendto` after `<netinet/in.h>` passed the scan), each one found on its own,
    // each allowed to the transport's file and to no other, and `<windows.h>`, which is nobody's, found even there.
    // THE SPEC, spelled out a second time (a mutant that dropped a token from the list took its own planted case with it): these twenty are the socket's, in this order.
    const std::vector<std::string> expectedSocketTokens = {"socket", "<winsock", "<sys/", "<ws2tcpip", "<netinet/", "<arpa/", "<netdb.h>", "<fcntl.h>", "<unistd.h>", "<poll.h>",
                                                          "sendto", "recvfrom", "sockaddr", "AF_INET", "SOCK_", "SOCKET", "WSA", "getaddrinfo", "bind(", "::connect("};
    CHECK_MSG(socketTokens() == expectedSocketTokens, "the socket's tokens are the twenty the scan is specified to look for");
    for (const std::string& literal : expectedSocketTokens) CHECK_MSG(firstForbidden("int use = " + literal + ";") == literal, "'" + literal + "' is found by the scan, spelled out here and not read from its list");
    for (const std::string& token : socketTokens()) {
        const std::string planted = "int use = " + token + ";";
        CHECK_MSG(firstForbidden(planted) == token, "the scan finds '" + token + "' in code");
        CHECK_MSG(firstForbidden(planted, allowedTokensOf("UdpTransport.cpp")).empty(), "and the transport's file may name '" + token + "'");
        CHECK_MSG(firstForbidden(planted, allowedTokensOf("WallTime.cpp")) == token, "and the clock's file may not name '" + token + "'");
        CHECK_MSG(firstForbidden("// " + token + " in a comment\nint x;").empty(), "and a comment may");
    }
    CHECK_TEXT(firstForbidden("#include <windows.h>\nint x;", allowedTokensOf("UdpTransport.cpp")), "<windows.h>");
    CHECK_TEXT(firstForbidden("#include <windows.h>\nint x;", allowedTokensOf("WallTime.cpp")), "<windows.h>");
    CHECK_TEXT(firstForbidden("::sendto(s, p, n, 0, a, l);\n#include <netinet/in.h>", allowedTokensOf("TransportDemux.cpp")), "<netinet/");
    CHECK_TEXT(firstForbidden("std::thread t(f);", allowedTokensOf("WallTime.cpp")), "std::thread");
    CHECK_TEXT(firstForbidden("std::thread t(f);", allowedTokensOf("UdpTransport.cpp")), "std::thread");
    CHECK_TEXT(firstForbidden("auto f = std::async(g);"), "std::async");
    CHECK_TEXT(firstForbidden("// std::thread is not used here\nint x;", allowedTokensOf("WallTime.cpp")), "");
    CHECK(allowedTokensOf("LockstepSession.cpp").empty() && allowedTokensOf("WallTime.hpp").empty() && allowedTokensOf("Transport.hpp").empty());

    // The provider's two files are scanned too (S26 review: the card said "the provider reads no wall clock" and this scan looked only at src/core/net): the queue a round-2 ring pushes
    // into is where a clock would be tempting (an arrival time, a timeout on a missing tick), and the lockstep claim is that nothing but the tick count decides what a tick is handed.
    for (const char* path : {"src/core/TickInputProvider.hpp", "src/core/TickInputProvider.cpp"}) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        CHECK_MSG(!text.str().empty(), std::string(path) + " was not read: this suite runs from the repository root");
        const std::string bad = firstForbidden(text.str());
        CHECK_MSG(bad.empty(), std::string(path) + " names '" + bad + "': the provider's answer is the tick's and no clock's, thread's or socket's");
    }

    const std::filesystem::path dir = "src/core/net";
    size_t files = 0;
    bool listed = false;
    std::error_code ec;
    if (std::filesystem::is_directory(dir, ec)) {
        listed = true;
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            const std::string name = entry.path().filename().string();
            const std::string ext = entry.path().extension().string();
            if (ext != ".cpp" && ext != ".hpp") continue;
            std::ifstream in(entry.path(), std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            CHECK_MSG(!text.str().empty(), name + " was not read");
            const std::string bad = firstForbidden(text.str(), allowedTokensOf(name));
            CHECK_MSG(bad.empty(), name + " names '" + bad + "': a clock, a thread or a socket in the wire code, where only WallTime.cpp may read a clock and sleep, only the UDP transport's files may name a socket, and no file may make a thread");
            ++files;
        }
    }
    CHECK_MSG(listed, "src/core/net was not found: this suite runs from the repository root");
    // The wire's own files, so a scan of an empty folder cannot pass: BitStream, Transport, LoopbackTransport, TickCommand, LinkSimulator, NetClock, SyncPacket and LockstepSession, with their sources
    // (Transport.hpp has none): eight headers and seven sources, FIFTEEN; round 3 adds WallTime, UdpTransport, TransportDemux, ReliablePacket, ReliableChannel and Handshake (a header and a source each:
    // TWENTY-SEVEN). The scan's check count is the floor below; this says how many files it must have seen, so that a scan that stopped reading most of the folder (the extension test, the directory
    // walk) cannot pass on the few files it still reads. A later round that adds a file raises it.
    CHECK_MSG(files >= 27, "the scan read " + std::to_string(files) + " files of src/core/net, fewer than the twenty-seven it holds");
}

void runTests() {
    testTheBitsAreWhereTheLayoutSaysTheyAre();
    testEveryWidthRoundTripsAtEveryStartingOffset();
    testAValueThatDoesNotFitIsAFailureAndNotATruncation();
    testAFailedStreamStaysFailedInEveryCallAndANullBufferIsRefused();
    testTheCapIsAHardLimit();
    testVarUintIsTheShortestFormAndNothingElse();
    testZigzagKeepsTheSmallNumbersSmall();
    testARangeIsTheFewestBitsThatHoldItsWidth();
    testAReaderIsNeverHandedMoreThanItHas();
    testAVarintThatNeverEndsAndAnInvertedRangeAreFailuresOfTheReader();
    testAlignmentAndWholeBytes();
    testAMessageEndsWhereItSaidItDid();

    testTheChecksumIsTheOneEverythingElseCallsCrc32();
    testThePacketIsTheBytesTheWireFormatSays();
    testEveryPacketThatCanBeSaidRoundTripsAndHasOneEncoding();
    testEveryStrictPrefixIsRefused();
    testEveryFlippedBitOfADatagramIsRefused();
    testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket();
    testAnotherGamesDatagramIsRefusedWhole();
    testAVersionAndAKindThisBuildDoesNotKnowAreNamedBeforeTheBodyIsRead();
    testWhatIsNotTheOneEncodingIsMalformed();
    testSizesAreBoundedBothWays();
    testADecodeThatRefusesLeavesNothingBehind();
    testWhatCannotBeSaidIsRefusedAndLeavesNothing();

    testEndpointsAreNumberedFromOneOnTheLoopbackHost();
    testADatagramArrivesWhenItsTimeHasComeAndNotBefore();
    testZeroLatencyIsImmediate();
    testDatagramsComeOutByArrivalThenByTheOrderTheyWereSent();
    testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError();
    testAnInboxThatIsFullDropsAndCountsAndTheRestIsKept();
    testCountersAddUp();
    testASendCopiesItsBytesAndAnEndpointMaySendToItself();
    testTimeNeverWrapsAndNeitherDoesAnArrival();
    testThereAreOnlySoManyEndpoints();
    testAPacketCrossesTheNetworkAsItLeftIt();

    testTheWireCodeHasNoClockNoThreadAndNoSocket();
}

} // namespace

// S26, step 2: 361,014 checks, measured on GCC 13.3, Release (360,981 as first written; the mutation pass and the statement sweep added the rest: a range's value past the top that fits its
// bits, port 0, a failed stream that stays failed, a null buffer, a varint that never ends, an inverted range, and a refused decode that leaves nothing behind). Nothing in the suite depends
// on the machine or the configuration: the cases that vary are driven by the suite's own generator.
// S26's review pass: a null buffer that claims bytes is TooShort from both decoders (four checks, and two that a claim over a datagram is still TooLong), and an `out` that held a packet
// is empty after it: 361,020, measured the same way. And the no-clock scan reads the provider's two files too, with one more planted token: 361,025. The version and kind case now also pins
// what comes BEFORE them (a size and a seal: a version this build does not know that is sealed another way is BadChecksum): three more, 361,028 (GCC 13.3 Release; Clang 18.1.3 measured the same).
// S26, round 2, step 4: the no-clock scan reads every file under src/core/net, and steps 3 and 4 added eight (LinkSimulator, SyncPacket, NetClock and LockstepSession, a header and a source each): 361,044
// (GCC 13.3 Release and Clang 18.1.3 measured the same).
// S26, round 3, steps 5 and 6: the scan is per file (the clock only in WallTime, the socket only in the two UdpTransport files, no thread anywhere), its planted cases are eleven more, and it reads the twelve new
// files (27 in all): 361,079 (GCC 13.3 Release).
// S26's round 3 review: the socket's calls, types and headers are scanned for too (twenty tokens, each planted four ways, and the list itself spelled out a second time), and `<windows.h>` is nobody's:
// 361,183 (GCC 13.3 Release; the suite reads source files and never a socket, so the count is the same with and without one).
TEST_MAIN("test_netwire", 361183)
