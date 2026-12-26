#include "platform/InputPolling.hpp"

#include <chrono>
#include <vector>

#include <GLFW/glfw3.h>

#include "platform/GamepadScan.hpp"
#include "platform/Window.hpp"
#include "core/Log.hpp"

namespace Supersonic {

namespace {
float g_pendingScroll = 0.0f;

// Characters since the last Poll. GLFW hands them over one at a time from a
// callback, and the snapshot wants them all together.
unsigned int g_pendingCharacters[Text::kMaxCharacters]{};
int g_pendingCharacterCount = 0;

// Whether the first poll, which makes GLFW look for game controllers, has happened.
bool g_gamepadScanned = false;

// What went down since the last Poll, and whether Poll reports it (InputPolling.hpp).
PressLatch g_presses;
bool g_keepShortPresses = false;

// What was last handed to GLFW. Compared rather than set every frame:
// glfwSetInputMode is not free, and under GLFW_CURSOR_DISABLED re-setting the
// same mode is not documented as a no-op on every platform.
int g_appliedCursorMode = GLFW_CURSOR_NORMAL;
// What the engine last logged: the mode the game is given, which a drawn cursor's hiding of the system's does not change (HS21).
int g_loggedCursorMode = GLFW_CURSOR_NORMAL;
bool g_appliedRawMotion = false;

// How often the window held something else than g_appliedCursorMode when it was looked at (InputPolling::CursorModeOverrides).
int g_cursorModeOverrides = 0;

// The game's word for the mode, translated into GLFW's. This is the only place
// that knows the two vocabularies disagree: GLFW_CURSOR_DISABLED is what
// CursorMode::Locked means (invisible, held, unbounded virtual coordinates), and
// GLFW_CURSOR_CAPTURED is what CursorMode::Confined means - a VISIBLE pointer
// fenced inside the window's client area, which keeps its real coordinates. An
// earlier version of this comment said CAPTURED "is not what anything here
// wants"; the strategy-game cursor of S9 is exactly that, so it is mapped.
int glfwCursorFor(CursorMode mode) {
    switch (mode) {
        case CursorMode::Hidden: return GLFW_CURSOR_HIDDEN;
        case CursorMode::Locked: return GLFW_CURSOR_DISABLED;
        case CursorMode::Confined: return GLFW_CURSOR_CAPTURED;
        case CursorMode::Normal: break;
    }
    return GLFW_CURSOR_NORMAL;
}

// This engine's word, not GLFW's, for a log line somebody has to read.
const char* cursorModeName(int glfwMode) {
    switch (glfwMode) {
        case GLFW_CURSOR_HIDDEN:   return "hidden";
        case GLFW_CURSOR_DISABLED: return "locked";
        case GLFW_CURSOR_CAPTURED: return "confined";
        default:                   return "free";
    }
}


// The key codes GLFW defines, built once. Anything absent here is a code GLFW
// would reject rather than report as released.
const std::vector<int>& validKeys() {
    static const std::vector<int> keys = [] {
        std::vector<int> result;
        const auto add = [&result](int first, int last) {
            for (int key = first; key <= last; ++key) result.push_back(key);
        };
        add(GLFW_KEY_SPACE, GLFW_KEY_SPACE);
        add(GLFW_KEY_APOSTROPHE, GLFW_KEY_APOSTROPHE);
        add(GLFW_KEY_COMMA, GLFW_KEY_SLASH);          // , - . /
        add(GLFW_KEY_0, GLFW_KEY_9);
        add(GLFW_KEY_SEMICOLON, GLFW_KEY_SEMICOLON);
        add(GLFW_KEY_EQUAL, GLFW_KEY_EQUAL);
        add(GLFW_KEY_A, GLFW_KEY_RIGHT_BRACKET);      // A..Z plus [ \\ ]
        add(GLFW_KEY_GRAVE_ACCENT, GLFW_KEY_GRAVE_ACCENT);
        add(GLFW_KEY_ESCAPE, GLFW_KEY_END);
        add(GLFW_KEY_CAPS_LOCK, GLFW_KEY_PAUSE);
        add(GLFW_KEY_F1, GLFW_KEY_F25);
        add(GLFW_KEY_KP_0, GLFW_KEY_KP_EQUAL);
        add(GLFW_KEY_LEFT_SHIFT, GLFW_KEY_MENU);
        return result;
    }();
    return keys;
}

// GLFW's key and button codes are what Key:: and MouseButton:: mirror, so the
// bridge is a straight copy. These asserts are what keep that true.
static_assert(Key::Space == GLFW_KEY_SPACE, "key codes must mirror GLFW");
static_assert(Key::W == GLFW_KEY_W, "key codes must mirror GLFW");
static_assert(Key::Escape == GLFW_KEY_ESCAPE, "key codes must mirror GLFW");
static_assert(Key::LeftShift == GLFW_KEY_LEFT_SHIFT, "key codes must mirror GLFW");
static_assert(Key::Last == GLFW_KEY_LAST, "key range must mirror GLFW");
static_assert(MouseButton::Left == GLFW_MOUSE_BUTTON_LEFT, "mouse codes must mirror GLFW");
static_assert(Pad::A == GLFW_GAMEPAD_BUTTON_A, "pad buttons must mirror GLFW");
static_assert(Pad::DpadLeft == GLFW_GAMEPAD_BUTTON_DPAD_LEFT, "pad buttons must mirror GLFW");
static_assert(Pad::ButtonCount == GLFW_GAMEPAD_BUTTON_LAST + 1, "pad button count must mirror GLFW");
static_assert(Pad::AxisCount == GLFW_GAMEPAD_AXIS_LAST + 1, "pad axis count must mirror GLFW");
} // namespace

void InputPolling::ApplyCursorMode(Window& window, bool hidePointer) {
    GLFWwindow* native = window.GetNativeWindow();
    if (!native) return;

    // Reported rather than decided here: the arbitration between what a game
    // asked for, what the host allows and whether the window even has focus is
    // the part with a decision in it, and it lives in Input where it can be
    // tested without a window.
    Input::SetWindowFocused(glfwGetWindowAttrib(native, GLFW_FOCUSED) == GLFW_TRUE);

    const int asked = glfwCursorFor(Input::EffectiveCursorMode());
    const int desired = hidePointer && asked == GLFW_CURSOR_NORMAL ? GLFW_CURSOR_HIDDEN : asked;

    // What the window HOLDS, which is what GLFW stored the last time anything wrote it (no call into the OS), against what the
    // engine last applied. They differ only if something else wrote the cursor mode in between: ImGui's GLFW backend does, every
    // frame, from ImGui_ImplGlfw_NewFrame (ImGui_ImplGlfw_UpdateMouseCursor ends in glfwSetInputMode(GLFW_CURSOR, NORMAL) for
    // any mode but DISABLED, unless ImGuiConfigFlags_NoMouseCursorChange is set), and an engine that applied the mode once and
    // remembered it would never see it undone. Counted, said once, and applied again.
    const int held = glfwGetInputMode(native, GLFW_CURSOR);
    const bool overridden = held != g_appliedCursorMode;
    if (overridden) {
        ++g_cursorModeOverrides;
        if (g_cursorModeOverrides == 1) {
            SUPERSONIC_LOG_WARN("Input")
                << "The cursor mode was changed behind the engine's back: applied " << cursorModeName(g_appliedCursorMode) << ", found "
                << cursorModeName(held) << ". It is put back, and the count is logged when the run ends; this line is written once."
                << std::endl;
        }
    }

    if (desired != g_appliedCursorMode || overridden) {
        glfwSetInputMode(native, GLFW_CURSOR, desired);
        g_appliedCursorMode = desired;
    }

    // Logged because it is otherwise invisible and it is the first thing to
    // check when a game "will not let go of the mouse" or "will not take
    // it": the request, the veto and the window's focus all feed one
    // decision, and only the outcome is observable from outside. Only for a
    // CHANGE of what the game is given: putting a mode back that something
    // else undid is the warning above, not a line a frame, and hiding the
    // pointer under a drawn cursor is not the game's mode changing.
    if (asked != g_loggedCursorMode) {
        g_loggedCursorMode = asked;
        SUPERSONIC_LOG_INFO("Input")
            << "Cursor " << cursorModeName(asked)
            << " (asked for " << cursorModeName(glfwCursorFor(Input::RequestedCursorMode()))
            << (Input::CursorCaptureSuppressed() ? ", host holds it" : "")
            << (Input::WindowFocused() ? "" : ", window unfocused") << ")." << std::endl;
    }

    // Raw motion only means anything while the pointer is locked, and GLFW says
    // so: it is ignored in every other mode. Unaccelerated, unscaled deltas are
    // what a look should be made of - the desktop's pointer curve is tuned for
    // hitting a menu item, not for aiming.
    const bool wantRaw = desired == GLFW_CURSOR_DISABLED && glfwRawMouseMotionSupported();
    if (wantRaw != g_appliedRawMotion) {
        glfwSetInputMode(native, GLFW_RAW_MOUSE_MOTION, wantRaw ? GLFW_TRUE : GLFW_FALSE);
        g_appliedRawMotion = wantRaw;
    }
}

int InputPolling::CursorModeOverrides() { return g_cursorModeOverrides; }

void InputPolling::AccumulateScroll(float delta) {
    g_pendingScroll += delta;
}

void InputPolling::AccumulateCharacter(unsigned int codepoint) {
    // Full when a frame has run long enough to collect thirty-two keystrokes,
    // which typing does not do. Dropping the newest keeps what was typed in
    // order; a ring buffer would keep the count and reorder the name.
    if (g_pendingCharacterCount >= Text::kMaxCharacters) return;
    g_pendingCharacters[g_pendingCharacterCount++] = codepoint;
}

void InputPolling::SetKeepShortPresses(bool keep) {
    // What was recorded while nothing was reading it belongs to a frame that has gone.
    if (keep && !g_keepShortPresses) g_presses.Clear();
    g_keepShortPresses = keep;
}

void InputPolling::AccumulateKeyPress(int key) {
    g_presses.PressKey(key);
}

void InputPolling::AccumulateMouseButtonPress(int button) {
    g_presses.PressMouseButton(button);
}

void InputPolling::InstallCallbacks(Window& window) {
    GLFWwindow* native = window.GetNativeWindow();
    if (!native) return;

    // GLFW returns whatever was installed before. Non-null here means something
    // else - ImGui - already owns it, and this call has just taken it away:
    // every text box in the editor would stop accepting characters, and the
    // mouse wheel would stop scrolling panels, with nothing to connect the
    // symptom to the cause. Ordering cannot be enforced at compile time, so it
    // is reported at run time instead.
    const auto previousChar = glfwSetCharCallback(native, [](GLFWwindow*, unsigned int codepoint) {
        InputPolling::AccumulateCharacter(codepoint);
    });
    const auto previousScroll = glfwSetScrollCallback(native, [](GLFWwindow*, double, double y) {
        InputPolling::AccumulateScroll(static_cast<float>(y));
    });
    // Keys and buttons are polled; these only remember what went down, for the press that is up
    // again before the poll. GLFW's sticky modes would remember it too, and would also report every
    // release one poll late - and ImGui's backend asks glfwGetKey for the modifiers inside its own
    // callbacks, which would spend a sticky modifier key before Poll saw it.
    const auto previousKey = glfwSetKeyCallback(native, [](GLFWwindow*, int key, int, int action, int) {
        if (action == GLFW_PRESS) InputPolling::AccumulateKeyPress(key);
    });
    const auto previousButton = glfwSetMouseButtonCallback(native, [](GLFWwindow*, int button, int action, int) {
        if (action == GLFW_PRESS) InputPolling::AccumulateMouseButtonPress(button);
    });

    if (previousChar || previousScroll || previousKey || previousButton) {
        SUPERSONIC_LOG_ERROR("Input")
            << "Input callbacks were installed after something else claimed them; "
               "that something else will stop receiving events. InstallCallbacks "
               "must run before the ImGui backend is initialised." << std::endl;
    }
}

void InputPolling::Poll(Window& window) {
    GLFWwindow* native = window.GetNativeWindow();
    if (!native) return;

    // ApplyCursorMode has already run this frame, earlier than this, so the
    // cursor position read below is in whatever coordinate space it left the
    // window in - which is the frame Input::Update corrects its baseline on.
    RawInputState state{};

    // Only the codes GLFW actually defines. Its key range is sparse - nothing
    // below 32, and gaps throughout - and glfwGetKey on an undefined code does
    // not return "released", it raises GLFW_INVALID_VALUE. Walking the range
    // blindly floods the error callback with hundreds of lines every frame.
    for (const int key : validKeys()) {
        state.keys[key] = glfwGetKey(native, key) == GLFW_PRESS;
    }

    for (int button = 0; button < MouseButton::Count; ++button) {
        state.mouseButtons[button] = glfwGetMouseButton(native, button) == GLFW_PRESS;
    }

    // Before the mouse contact is made from the button below, so that a click too short for the
    // poll is a contact too.
    g_presses.Drain(state, g_keepShortPresses);

    double x = 0.0;
    double y = 0.0;
    glfwGetCursorPos(native, &x, &y);
    state.mousePosition = glm::vec2(static_cast<float>(x), static_cast<float>(y));

    state.scroll = g_pendingScroll;
    g_pendingScroll = 0.0f;

    // The mouse, as contact 0, so a gesture machine has something to run on
    // before Android exists. The rule itself lives in Input, where it can be
    // tested; this file only says that a desktop has no fingers.
    Input::SynthesiseMouseContact(state);

    // Drained, not copied: the accumulators belong to the callbacks and the
    // snapshot belongs to the frame, and a character delivered twice is a
    // letter typed twice.
    state.textCharacterCount = g_pendingCharacterCount;
    for (int i = 0; i < g_pendingCharacterCount; ++i) {
        state.textCharacters[i] = g_pendingCharacters[i];
    }
    g_pendingCharacterCount = 0;

    // Every gamepad GLFW has a mapping for, up to four, in SLOT order: one enumeration of the joystick ids
    // here (Gamepads::PollSlots, which the Gamepads queries then answer from), a pad keeping its slot while
    // it stays connected. Before S12 this read GLFW joystick 1 only, which is a different pad from the first
    // MAPPED one whenever an unmapped device (a keyboard-with-a-stick, a wheel) sits at id 1.
    //
    // The first joystick call of the process: GLFW finds every game controller the system knows -
    // DirectInput and XInput, each device opened - inside it, on this thread, with the window already shown.
    // Timed and logged once, so a start that is slow or stalls there says so.
    const bool firstGamepadScan = !g_gamepadScanned;
    std::chrono::steady_clock::time_point scanStart;
    if (firstGamepadScan) {
        g_gamepadScanned = true;
        SUPERSONIC_LOG_INFO("Input") << "Looking for gamepads (the first poll)." << std::endl;
        scanStart = std::chrono::steady_clock::now();
    }
    Gamepads::PollSlots(state);
    if (firstGamepadScan) {
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - scanStart);
        const bool any = state.pads[0].connected || state.pads[1].connected || state.pads[2].connected || state.pads[3].connected;
        SUPERSONIC_LOG_INFO("Input") << "Gamepad scan done in " << took.count() << " ms; "
                                     << (any ? "a gamepad is connected." : "no gamepad.") << std::endl;
    }

    Input::Update(state);
}

} // namespace Supersonic
