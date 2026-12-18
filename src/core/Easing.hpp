#pragma once

// The easing table: 31 curves from [0, 1] to (about) [0, 1], the same bits on every platform.
//
// A tween runs on the simulation tick and is in the state hash while it exists (core/TweenSystem.hpp), so the curve
// it reads is part of what a replay reproduces: it may not call libm. Every curve here is + - * / and sqrt (exactly
// rounded) plus DetMath::sin, cos and pow, all evaluated in double and rounded to float ONCE at the end, so any
// conforming build computes the same bits. tests/test_tween.cpp pins the bits of every curve at twenty inputs
// against tools/easing_ref.py, a transcription of the same operations in Python (regenerate with
// `python3 tools/easing_ref.py --write tests/test_tween.cpp`; tools/check.sh docs runs `--check`).
//
// The kind is a number so that the script ABI and the scene tooling can name one without this header:
//   kind 0              Linear
//   kind 1 + 3 f + m    family f (Quad 0, Cubic 1, Quart 2, Quint 3, Sine 4, Expo 5, Circ 6, Back 7, Elastic 8,
//                       Bounce 9) in mode m (In 0, Out 1, InOut 2): kind 1 is InQuad, kind 30 is InOutBounce.
// These numbers are the ABI's (script block 14.12) and never change; a new curve is appended after kind 30.

#include <cstdint>

namespace Supersonic::Easing {

constexpr uint32_t kLinear = 0;
constexpr uint32_t kFamilyCount = 10;
// Linear and ten families in three modes.
constexpr uint32_t kCount = 1 + 3 * kFamilyCount;

enum Mode : uint32_t { In = 0, Out = 1, InOut = 2 };
enum Family : uint32_t { Quad = 0, Cubic, Quart, Quint, Sine, Expo, Circ, Back, Elastic, Bounce };

constexpr uint32_t Kind(Family family, Mode mode) { return 1u + 3u * static_cast<uint32_t>(family) + static_cast<uint32_t>(mode); }

// The curve at t. t is clamped to [0, 1] first (a NaN reads as 0), and the ends are exact: Evaluate(k, 0) is 0 and
// Evaluate(k, 1) is 1 for every kind, which is what lets a tween land on its target to the bit. Back and Elastic
// overshoot between the ends, by design. A kind past kCount reads as Linear: a script handing in a number this
// engine does not know gets a straight line, not a crash.
float Evaluate(uint32_t kind, float t);

// "InOutBounce", "Linear"; "Unknown" past kCount. A static string.
const char* Name(uint32_t kind);

} // namespace Supersonic::Easing
