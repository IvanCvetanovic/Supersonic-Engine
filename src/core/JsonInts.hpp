#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace Supersonic {

// Integers out of JSON numbers.
//
// A JSON number is a double, and converting a double to an integer type it does not fit
// is undefined behaviour in C++: a negative to unsigned, 1e20, NaN. `static_cast` at
// about twenty sites in this file did exactly that on whatever a scene said, and a
// scene can say anything.
//
// What the cast DID in practice on x86 - both MSVC and GCC, since the hardware
// instruction is the same - is kept, and made defined, so no scene that loads today
// loads differently:
//   unsigned: a value that fits in 64 bits wraps modulo 2^32 ("Layer": -1 is every
//             bit set, which is how a hand-written "all layers" gets written), and
//             anything else, NaN included, is 0.
//   signed:   a value that fits is truncated toward zero, as always. One that does
//             not used to be INT_MIN whatever its sign; it now saturates to the end it
//             is past, so "MaxLength": 1e10 is a very long field and not a negative
//             one. NaN is 0.
inline uint32_t asU32(double value) {
    // 2^63: the first double a 64-bit signed integer cannot hold.
    constexpr double kLimit = 9223372036854775808.0;
    if (!(value > -kLimit && value < kLimit)) return 0u;   // false for NaN as well
    return static_cast<uint32_t>(static_cast<int64_t>(value));
}

// A COUNT out of a JSON number (a burst's particles, its cycles): the number of things, which is never negative and never wraps. A negative
// value or NaN is 0 ("none"; `asU32` would read -5 as four billion, the bit pattern a layer mask wants), a value past what a uint32 holds is
// the most it holds (`asU32` would wrap 1e10 to 1410065408 and exactly 2^32 to 0), and a fraction is cut toward zero as it always was.
inline uint32_t asCount(double value) {
    if (!(value > 0.0)) return 0u;   // false for NaN as well
    if (value >= 4294967295.0) return std::numeric_limits<uint32_t>::max();
    return static_cast<uint32_t>(value);
}

inline int32_t asI32(double value) {
    if (value != value) return 0;
    if (value >= 2147483647.0) return std::numeric_limits<int32_t>::max();
    if (value <= -2147483648.0) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(value);
}

// An index out of a JSON number: the value if it names one, and SIZE_MAX - which is
// past the end of any array, so "no such element" - for a negative, a NaN or anything
// too big. `-1` means "none" in several places in the file formats, and
// static_cast<size_t>(-1.0) was undefined behaviour that happened to give it.
inline size_t asIndex(double value) {
    constexpr double kLimit = 9223372036854775808.0;
    if (!(value >= 0.0 && value < kLimit)) return std::numeric_limits<size_t>::max();
    return static_cast<size_t>(value);
}

// A stable entity id out of a JSON number: the value if it is an integer from 1 to
// 2^53 - 1 (the last integer a double holds exactly, which is what a scene file can
// say), and 0 - "no id" - for everything else: zero, a negative, a fraction, 2^53 and
// beyond, NaN. A file that says anything else is refused by the loader and never reaches
// the registry, so the 0 is how a validator asks the question.
inline uint64_t asId(double value) {
    constexpr double kLast = 9007199254740991.0;   // 2^53 - 1
    if (!(value >= 1.0 && value <= kLast)) return 0;   // false for NaN as well
    const auto whole = static_cast<uint64_t>(value);
    return static_cast<double>(whole) == value ? whole : 0;
}

// The same for a scene's NextEntityId, which is one past the last id handed out and so
// may be 2^53 itself: an integer from 1 to 2^53 inclusive, else 0. 2^53 is exactly
// representable, and is what a file holding the last id (2^53 - 1) writes.
inline uint64_t asNextId(double value) {
    constexpr double kLimit = 9007199254740992.0;   // 2^53
    if (!(value >= 1.0 && value <= kLimit)) return 0;
    const auto whole = static_cast<uint64_t>(value);
    return static_cast<double>(whole) == value ? whole : 0;
}

} // namespace Supersonic
