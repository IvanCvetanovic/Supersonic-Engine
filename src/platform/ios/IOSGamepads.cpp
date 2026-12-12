// platform/Gamepads.hpp on iOS: the extended gamepads GameController lists
// (IOSApp.mm reads them).

#include "platform/Gamepads.hpp"

#include "platform/ios/IOSApp.hpp"

namespace Supersonic::Gamepads {

int Count() { return IOS::GamepadCount(); }

bool Get(int index, GamepadState& out) { return IOS::GetGamepad(index, out); }

// S12: the same pads addressed by slot (the index in GameController's list). Not gated on Input::LiveDevicesIgnored(), as Count and Get are not.
bool GetSlot(int slot, GamepadState& out, GamepadInfo* info) { return IOS::GetGamepadSlot(slot, out, info); }

uint32_t SlotMask() { return IOS::GamepadSlotMask(); }

// S12 stage E: rumble. Not wired yet in this commit; the iOS commit that follows replaces both.
bool SetMotors(int, float, float) { return false; }

void Vibrate(float, float) {}

} // namespace Supersonic::Gamepads
