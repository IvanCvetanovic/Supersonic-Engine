#include "platform/GamepadsWin32.hpp"

#if defined(_WIN32)

#include <algorithm>
#include <cmath>
#include <cstdint>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xinput.h>

#include "core/Log.hpp"

namespace Supersonic::Gamepads::Win32 {

namespace {

// The two entry points, by their ordinary names (no link against xinput.lib).
using GetCapabilitiesFn = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);
using SetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);

HMODULE g_library = nullptr;
GetCapabilitiesFn g_getCapabilities = nullptr;
SetStateFn g_setState = nullptr;
bool g_triedLoading = false;

constexpr int kUserCount = 4;     // XUSER_MAX_COUNT

// What the last Refresh decided.
int g_rumbleJid = -1;             // the GLFW joystick id of the one pad that can rumble, or -1
int g_userIndex = -1;             // its XInput user index
// What Refresh last saw, so the probe runs only when it changed.
int g_seenCount = -1;
int g_seenJid = -2;
bool g_probeAgain = true;

void load() {
    if (g_triedLoading) return;
    g_triedLoading = true;
    for (const char* name : {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"}) {
        g_library = LoadLibraryA(name);
        if (g_library != nullptr) break;
    }
    if (g_library == nullptr) {
        SUPERSONIC_LOG_INFO("Input") << "XInput is not available on this machine: no pad will rumble." << std::endl;
        return;
    }
    g_getCapabilities = reinterpret_cast<GetCapabilitiesFn>(reinterpret_cast<void*>(GetProcAddress(g_library, "XInputGetCapabilities")));
    g_setState = reinterpret_cast<SetStateFn>(reinterpret_cast<void*>(GetProcAddress(g_library, "XInputSetState")));
    if (g_getCapabilities == nullptr || g_setState == nullptr) {
        SUPERSONIC_LOG_INFO("Input") << "The XInput library lacks XInputGetCapabilities or XInputSetState: no pad will rumble." << std::endl;
        g_getCapabilities = nullptr;
        g_setState = nullptr;
    }
}

// The user indices that answer, as a count and the index of the last one that did.
int probeUsers(int& lastAnswering) {
    int answering = 0;
    lastAnswering = -1;
    if (g_getCapabilities == nullptr) return 0;
    for (int user = 0; user < kUserCount; ++user) {
        XINPUT_CAPABILITIES capabilities{};
        if (g_getCapabilities(static_cast<DWORD>(user), 0, &capabilities) == ERROR_SUCCESS) {
            ++answering;
            lastAnswering = user;
        }
    }
    return answering;
}

} // namespace

void Refresh(int xinputJoystickCount, int onlyJoystick) {
    const int jid = xinputJoystickCount == 1 ? onlyJoystick : -1;
    if (xinputJoystickCount == g_seenCount && jid == g_seenJid && !g_probeAgain) return;
    g_seenCount = xinputJoystickCount;
    g_seenJid = jid;
    g_probeAgain = false;

    const int previousJid = g_rumbleJid;
    const int previousUser = g_userIndex;
    g_rumbleJid = -1;
    g_userIndex = -1;

    if (xinputJoystickCount == 0) {
        // Nothing of ours to drive. Does not even load the library.
    } else if (xinputJoystickCount > 1) {
        SUPERSONIC_LOG_INFO("Input") << xinputJoystickCount
                                     << " XInput pads are connected, and GLFW does not say which XInput user index is which joystick: none will rumble." << std::endl;
    } else {
        load();
        int user = -1;
        const int answering = probeUsers(user);
        if (answering == 1) {
            g_rumbleJid = jid;
            g_userIndex = user;
        } else if (g_getCapabilities != nullptr) {
            SUPERSONIC_LOG_INFO("Input") << "One XInput joystick is listed and " << answering << " XInput user index(es) answer: it does not rumble." << std::endl;
        }
    }

    if (g_rumbleJid != previousJid && g_rumbleJid >= 0) {
        SUPERSONIC_LOG_INFO("Input") << "Rumble: joystick " << g_rumbleJid << " is XInput user " << g_userIndex << "." << std::endl;
    }

    // A pad that could be driven and now cannot (a second XInput pad appeared, so which user index is whose is unknown, or the probe no
    // longer finds exactly one) may still be shaking: the rumble policy forgets a slot that cannot rumble WITHOUT a stop, since it sends
    // nothing to a device that is not there, and a motor left running keeps running until the pad is told. Told once, here, best
    // effort (the pad may be the one that went: the call then fails and nothing is lost).
    if (previousJid >= 0 && g_rumbleJid != previousJid && previousUser >= 0 && g_setState != nullptr) {
        XINPUT_VIBRATION none{};
        g_setState(static_cast<DWORD>(previousUser), &none);
    }
}

bool CanRumble(int jid) {
    return jid >= 0 && jid == g_rumbleJid && g_userIndex >= 0 && g_setState != nullptr;
}

bool SetMotors(int jid, float low, float high) {
    if (!CanRumble(jid)) return false;
    const auto to16 = [](float value) -> WORD {
        const float clamped = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
        return static_cast<WORD>(std::lround(clamped * 65535.0f));
    };
    XINPUT_VIBRATION vibration{};
    vibration.wLeftMotorSpeed = to16(low);      // the heavy, low-frequency motor
    vibration.wRightMotorSpeed = to16(high);    // the light, high-frequency one
    const DWORD result = g_setState(static_cast<DWORD>(g_userIndex), &vibration);
    if (result != ERROR_SUCCESS) {
        // The pad went away between the scan and the command (or the user index moved). Look again at the next frame's scan.
        g_probeAgain = true;
        return false;
    }
    return true;
}

} // namespace Supersonic::Gamepads::Win32

#endif
