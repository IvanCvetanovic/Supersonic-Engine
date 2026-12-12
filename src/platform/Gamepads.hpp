#pragma once

#include "core/Input.hpp"

namespace Supersonic {

// Every connected gamepad, for a game that needs more than the first.
//
// Until S12 Input's snapshot carried ONE pad, and two players on one screen
// needed to call GLFW directly - which a game did, and which left it with
// nothing to call on a platform that has no GLFW. The snapshot now carries four
// (RawInputState::pads, in SLOT order) and this lists the same four.
//
// SLOTS are the stable thing: a pad keeps its slot for as long as it is
// connected, and one that comes back takes the slot it had if it is free
// (core/PadSlots.hpp). Count and Get are the older, index-based view of the
// same pads: the occupied slots in ascending slot order, which is the order the
// pads were first connected in until one is unplugged and another takes its
// slot. GetSlot and SlotMask are the addressable view a co-op game wants.
//
// EVERY function here answers nothing under Input::LiveDevicesIgnored() (a
// --hidden run): XInput answers whoever holds a pad, focus or not, and that is
// not this run's player.
//
// In Pad's standard layout on every platform: buttons by meaning (A is the
// bottom face button), sticks with y down, triggers resting at -1 and pressed
// at +1. A pad the platform cannot map to that layout is not listed.
//
// Main thread, inside the frame, like everything the polling layer reads.
// Desktop answers from GLFW (Gamepads.cpp), Android from the input events the
// activity delivered (platform/android/).
struct GamepadState {
    bool buttons[Pad::ButtonCount]{};
    float axes[Pad::AxisCount]{};
};

namespace Gamepads {

// Defined from Pad::kMaxPads so the two cannot drift: the snapshot and this list are the same four slots.
constexpr int kMaxGamepads = Pad::kMaxPads;

// What a backend can say about the pad in a slot, besides its state. `name` is the pad's own name where the
// platform gives one, and empty otherwise; a tool's label, never a key.
struct GamepadInfo {
    int deviceId{-1};
    bool mapped{true};
    bool rumble{false};
    char name[64]{};
};

// How many pads are connected now, at most kMaxGamepads.
int Count();

// The index-th connected pad, in ascending SLOT order (a slot is kept for as long as its pad stays
// connected; see the note above). False, and `out` untouched, for an index nobody has.
bool Get(int index, GamepadState& out);

// The pad in a slot, 0 to kMaxGamepads - 1. False, and `out` and `info` untouched, for an empty slot.
// `info` may be null.
bool GetSlot(int slot, GamepadState& out, GamepadInfo* info = nullptr);

// Bit i is set when slot i has a pad.
uint32_t SlotMask();

} // namespace Gamepads

} // namespace Supersonic
