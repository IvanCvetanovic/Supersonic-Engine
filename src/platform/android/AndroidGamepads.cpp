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

// S12 stage E: rumble and the phone's motor, through SupersonicActivity.vibrateDevice.
bool SetMotors(int slot, float low, float high) { return Android::SetPadMotors(slot, low, high); }

void Vibrate(float seconds, float strength) { Android::Vibrate(seconds, strength); }

} // namespace Supersonic::Gamepads
