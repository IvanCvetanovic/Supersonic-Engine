#pragma once

#include "core/Input.hpp"

namespace Supersonic::Gamepads {

// The desktop (GLFW) backend's seam to the polling layer (S12), declared apart from Gamepads.hpp because
// the mobile backends do not have it: they keep their slots in their own state (AndroidApp.cpp, IOSApp.mm)
// and fill the snapshot from there.
//
// ONE enumeration of the joystick ids per frame, done here by InputPolling::Poll and cached in Gamepads.cpp,
// so that Count, Get, GetSlot and SlotMask answer from the same slots the snapshot was filled from and the
// per-frame cost is one scan and not four. The values are read live from glfwGetGamepadState; only WHICH
// device is in which slot is cached.
//
// Scans, assigns the slots (PadSlots) and fills state.pads from the devices: connected, deviceId, buttons
// and axes. Before the first call of it, the query functions scan on demand.
void PollSlots(RawInputState& state);

} // namespace Supersonic::Gamepads
