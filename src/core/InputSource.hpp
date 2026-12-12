#pragma once

// No dependency on Input.hpp, which includes this: the two constants every pad-aware type below needs
// are defined here and Input.hpp reopens the namespace for the rest of Pad.

namespace Supersonic {

namespace Pad {
// How many pads the engine tracks, and the slot a binding names when it names none (every connected pad).
constexpr int kMaxPads = 4;
constexpr int kAnyPad = -1;
} // namespace Pad

// One thing an action or an axis listens to (S12).
//
// The binding tables are ordered lists of these, one list per action and per axis, and an
// action or axis is whatever those sources add up to (core/Input.cpp). The Bind* calls
// append one, and the .inputmap asset (core/InputMap.hpp) is the same list written down, so
// the two cannot disagree about what a binding is. Plain data and no behaviour: it lives
// beside Input rather than in the map header because Input's rebinding calls (BeginListening,
// PollListened, Conflicts) hand one back, and Input.hpp must not include the map.
//
// What `a`, `b` and `value` mean depends on the kind, and the unused ones stay as they are:
//   Key            a = key code (Key::), for an action.
//   MouseButton    a = button, for an action.
//   PadButton      a = Pad:: button, for an action.
//   PadAxis        a = Pad:: axis. For an ACTION `value` is the threshold (positive: down at
//                  or above it, negative: down at or below it; a trigger reads 0..1); for an
//                  AXIS `value` is the scale (1, or -1 to invert).
//   KeyPair        a = positive key, b = negative key, for an axis. -1 leaves a side empty.
//   PadButtonPair  a = positive Pad:: button, b = negative one, for an axis (a d-pad).
// `pad` is the slot the source listens to, or Pad::kAnyPad for every connected one.
struct InputSource {
    enum class Kind { Key, MouseButton, PadButton, PadAxis, KeyPair, PadButtonPair };

    Kind kind{Kind::Key};
    int a{-1};
    int b{-1};
    int pad{Pad::kAnyPad};
    float value{1.0f};

    bool operator==(const InputSource& other) const {
        return kind == other.kind && a == other.a && b == other.b && pad == other.pad && value == other.value;
    }
    bool operator!=(const InputSource& other) const { return !(*this == other); }
};

} // namespace Supersonic
