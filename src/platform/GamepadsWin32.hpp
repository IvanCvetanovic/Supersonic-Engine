#pragma once

// Rumble for XInput pads on Windows (S12, stage E). Compiled to nothing anywhere else.
//
// GLFW lists an XInput pad as a joystick whose GUID begins "78696e707574" ("xinput"), and gives no way to ask which XInput USER INDEX
// (0 to 3) it holds: the index is private to GLFW (third_party/glfw-3.4/src/win32_joystick.c, which hands out the lowest free joystick id
// per index, so after an unplug and a replug the k-th XInput joystick by id is not the k-th by index). The one pairing that cannot be
// wrong is the only one this file makes: when EXACTLY ONE GLFW joystick is an XInput pad and EXACTLY ONE user index answers
// XInputGetCapabilities, they are the same pad. With two XInput pads the engine cannot say which is which, so neither rumbles (one line is
// logged saying so); a DirectInput-class pad (a GUID that does not begin with the prefix) has no motor here.
//
// xinput is loaded with LoadLibrary (xinput1_4.dll, then 1_3, then 9_1_0), as GLFW does, so the engine gains no link dependency and a
// machine without it simply has no rumble.

#if defined(_WIN32)

namespace Supersonic::Gamepads::Win32 {

// What the scan found, once per frame: how many joysticks GLFW lists whose GUID begins with the XInput prefix, and, when exactly one does,
// its joystick id (otherwise -1). Cheap while nothing changed: the user indices are probed again only when the set of XInput joysticks
// did, or when a command found the index gone.
void Refresh(int xinputJoystickCount, int onlyJoystick);

// Whether the pad behind GLFW joystick `jid` is the one pad this file can drive.
bool CanRumble(int jid);

// Drives the pad behind `jid` with `low` (heavy) and `high` (light), 0 to 1 each. False when it is not the pad CanRumble means or the device
// did not take the command.
bool SetMotors(int jid, float low, float high);

} // namespace Supersonic::Gamepads::Win32

#endif
