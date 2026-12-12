// platform/Gamepads.hpp on Android: the pads AndroidApp.cpp has heard from.

#include "platform/Gamepads.hpp"

#include "platform/android/AndroidApp.hpp"

namespace Supersonic::Gamepads {

int Count() { return Android::GamepadCount(); }

bool Get(int index, GamepadState& out) { return Android::GetGamepad(index, out); }

// S12: the same pads addressed by slot. Neither gates on Input::LiveDevicesIgnored(), as Count and Get do not: it is never
// raised on a phone (SupersonicApp.cpp raises it only on the desktop).
bool GetSlot(int slot, GamepadState& out, GamepadInfo* info) { return Android::GetGamepadSlot(slot, out, info); }

uint32_t SlotMask() { return Android::GamepadSlotMask(); }

// S12 stage E: rumble and the phone's motor. Not wired yet in this commit; the Android commit that follows replaces both.
bool SetMotors(int, float, float) { return false; }

void Vibrate(float, float) {}

} // namespace Supersonic::Gamepads
