#include "platform/Gamepads.hpp"

#include "platform/GamepadScan.hpp"

#if defined(_WIN32)
#include "platform/GamepadsWin32.hpp"
#endif

#include <cstring>

#include <GLFW/glfw3.h>

#include "core/Log.hpp"
#include "core/PadSlots.hpp"

namespace Supersonic::Gamepads {

namespace {

constexpr int kJoystickCount = GLFW_JOYSTICK_LAST + 1;

PadSlots g_slots;
// The GLFW joystick id behind each slot, as of the last scan.
int g_jidOfSlot[kMaxGamepads] = {-1, -1, -1, -1};
// What the log last said about each slot, so a change is said once and a steady pad never repeats.
int g_loggedJidOfSlot[kMaxGamepads] = {-1, -1, -1, -1};
// Whether Poll has scanned: until it has, a query scans for itself. After it, the frame's scan is the answer.
bool g_polled = false;

// A device's identity for PadSlots: a hash of its GLFW GUID (the model, which is what stays the same when a
// pad is unplugged and comes back on another joystick id, GLFW handing out the lowest free one) mixed with its
// ordinal among the present devices of the same GUID. Two pads of one model are told apart by their order only,
// which GLFW's ids do not make stable; that is as far as the platform's own numbering goes (the card's risks
// say so, and the XInput user index it would take is private to GLFW). Not a security hash: FNV-1a, positive.
int identityOf(const char* guid, int ordinal) {
    uint32_t hash = 2166136261u;
    for (const char* c = guid != nullptr ? guid : ""; *c != '\0'; ++c) {
        hash = (hash ^ static_cast<uint8_t>(*c)) * 16777619u;
    }
    hash ^= static_cast<uint32_t>(ordinal) * 0x9E3779B1u;
    return static_cast<int>(hash & 0x7FFFFFFFu);
}

#if defined(_WIN32)
// The GUID prefix GLFW gives an XInput pad (win32_joystick.c writes "78696e707574", the ASCII of "xinput", at the head of it).
constexpr char kXInputGuidPrefix[] = "78696e707574";

// Rumble (S12): how many joysticks GLFW lists whose GUID says XInput, and which one when it is only one. EVERY present joystick, not
// only the ones the slots hold: a second XInput pad that did not fit a slot still makes "which user index is mine" unanswerable.
void refreshRumbleBackend() {
    int xinputCount = 0;
    int onlyJid = -1;
    for (int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; ++jid) {
        if (glfwJoystickPresent(jid) != GLFW_TRUE) continue;
        const char* guid = glfwGetJoystickGUID(jid);
        if (guid == nullptr || std::strncmp(guid, kXInputGuidPrefix, sizeof(kXInputGuidPrefix) - 1) != 0) continue;
        ++xinputCount;
        onlyJid = jid;
    }
    Win32::Refresh(xinputCount, xinputCount == 1 ? onlyJid : -1);
}
#endif

void scan() {
    int keys[kJoystickCount];
    int jids[kJoystickCount];
    const char* guids[kJoystickCount];
    int count = 0;

    for (int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; ++jid) {
        if (glfwJoystickIsGamepad(jid) != GLFW_TRUE) continue;
        const char* guid = glfwGetJoystickGUID(jid);
        int ordinal = 0;
        for (int earlier = 0; earlier < count; ++earlier) {
            if (guid != nullptr && guids[earlier] != nullptr && std::strcmp(guids[earlier], guid) == 0) ++ordinal;
        }
        keys[count] = identityOf(guid, ordinal);
        jids[count] = jid;
        guids[count] = guid;
        ++count;
    }

    g_slots.Update(keys, count);

    for (int slot = 0; slot < kMaxGamepads; ++slot) {
        g_jidOfSlot[slot] = -1;
        const int key = g_slots.IdAt(slot);
        if (key < 0) continue;
        for (int i = 0; i < count; ++i) {
            if (keys[i] == key) g_jidOfSlot[slot] = jids[i];
        }
    }

#if defined(_WIN32)
    refreshRumbleBackend();
#endif

    // A slot that gained, lost or changed its pad is said once: the one place a person can see that the second
    // controller stayed the second controller (docs/planning/2026-12-09-s12-local-handoff.md, step 4).
    for (int slot = 0; slot < kMaxGamepads; ++slot) {
        if (g_jidOfSlot[slot] == g_loggedJidOfSlot[slot]) continue;
        g_loggedJidOfSlot[slot] = g_jidOfSlot[slot];
        if (g_jidOfSlot[slot] < 0) {
            SUPERSONIC_LOG_INFO("Input") << "Pad slot " << slot << " is free." << std::endl;
        } else {
            const char* name = glfwGetGamepadName(g_jidOfSlot[slot]);
            SUPERSONIC_LOG_INFO("Input") << "Pad slot " << slot << ": " << (name != nullptr ? name : "a gamepad")
                                         << " (joystick " << g_jidOfSlot[slot] << ")." << std::endl;
        }
    }
}


// Whether the pad in a slot has a motor this backend can drive: XInput on Windows, nothing elsewhere.
bool slotCanRumble(int slot) {
#if defined(_WIN32)
    return Win32::CanRumble(g_jidOfSlot[slot]);
#else
    (void)slot;
    return false;
#endif
}

// What a query answers from: the frame's scan, or one of its own if nobody has polled yet.
void ensureScanned() {
    if (!g_polled) scan();
}

bool readState(int jid, GamepadState& out) {
    GLFWgamepadstate state{};
    if (jid < 0 || glfwGetGamepadState(jid, &state) != GLFW_TRUE) return false;

    // Pad's values mirror GLFW's (Input.hpp), so this is a copy.
    for (int button = 0; button < Pad::ButtonCount; ++button) {
        out.buttons[button] = state.buttons[button] == GLFW_PRESS;
    }
    for (int axis = 0; axis < Pad::AxisCount; ++axis) {
        out.axes[axis] = state.axes[axis];
    }
    return true;
}

} // namespace

void PollSlots(RawInputState& state) {
    scan();
    g_polled = true;

    for (int slot = 0; slot < kMaxGamepads; ++slot) {
        const int jid = g_jidOfSlot[slot];
        GamepadState pad;
        if (!readState(jid, pad)) continue;
        RawPadState& out = state.pads[slot];
        out.connected = true;
        out.deviceId = jid;
        out.canRumble = slotCanRumble(slot);
        for (int button = 0; button < Pad::ButtonCount; ++button) out.buttons[button] = pad.buttons[button];
        for (int axis = 0; axis < Pad::AxisCount; ++axis) out.axes[axis] = pad.axes[axis];
    }
}

// Under Input::IgnoreLiveDevices (--hidden) there is no pad: XInput answers
// whoever holds one, focus or not, and that is not this run's player.
int Count() {
    if (Input::LiveDevicesIgnored()) return 0;
    ensureScanned();
    int count = 0;
    for (int slot = 0; slot < kMaxGamepads; ++slot) {
        if (g_jidOfSlot[slot] >= 0) ++count;
    }
    return count;
}

bool Get(int index, GamepadState& out) {
    if (Input::LiveDevicesIgnored()) return false;
    ensureScanned();
    int seen = 0;
    for (int slot = 0; slot < kMaxGamepads; ++slot) {
        if (g_jidOfSlot[slot] < 0) continue;
        if (seen++ == index) return readState(g_jidOfSlot[slot], out);
    }
    return false;
}

bool GetSlot(int slot, GamepadState& out, GamepadInfo* info) {
    if (Input::LiveDevicesIgnored()) return false;
    if (slot < 0 || slot >= kMaxGamepads) return false;
    ensureScanned();
    const int jid = g_jidOfSlot[slot];
    if (jid < 0 || !readState(jid, out)) return false;
    if (info != nullptr) {
        *info = GamepadInfo{};
        info->deviceId = jid;
        info->mapped = true;
        info->rumble = slotCanRumble(slot);
        const char* name = glfwGetGamepadName(jid);
        if (name == nullptr) name = glfwGetJoystickName(jid);
        if (name != nullptr) std::strncpy(info->name, name, sizeof(info->name) - 1);
    }
    return true;
}

uint32_t SlotMask() {
    if (Input::LiveDevicesIgnored()) return 0;
    ensureScanned();
    uint32_t mask = 0;
    for (int slot = 0; slot < kMaxGamepads; ++slot) {
        if (g_jidOfSlot[slot] >= 0) mask |= 1u << slot;
    }
    return mask;
}

// Rumble (S12). Desktop has no portable motor API: GLFW exposes none. The one backend is XInput on Windows (platform/GamepadsWin32.cpp),
// and it drives a pad only when exactly one XInput pad is connected (it cannot know which user index is which joystick otherwise);
// everywhere else a pad does not shake and the phone's motor is not there, which the pump takes as "not taken" and goes on.
bool SetMotors(int slot, float low, float high) {
    if (Input::LiveDevicesIgnored() || slot < 0 || slot >= kMaxGamepads) return false;
#if defined(_WIN32)
    return Win32::SetMotors(g_jidOfSlot[slot], low, high);
#else
    (void)low;
    (void)high;
    return false;
#endif
}

void Vibrate(float, float) {}

} // namespace Supersonic::Gamepads
