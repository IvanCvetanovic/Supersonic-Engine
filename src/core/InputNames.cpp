#include "core/InputNames.hpp"

#include "core/Input.hpp"

#include <cstddef>

namespace Supersonic::InputNames {

namespace {

struct Entry {
    int code;
    const char* name;
};

// One row per named key. Order does not matter (lookups scan), but it is kept in code order so a reader can see what is missing.
constexpr Entry kKeys[] = {
    {Key::Space, "Space"}, {Key::Apostrophe, "Apostrophe"}, {Key::Comma, "Comma"}, {Key::Minus, "Minus"},
    {Key::Period, "Period"}, {Key::Slash, "Slash"},
    {Key::Num0, "Num0"}, {Key::Num1, "Num1"}, {Key::Num2, "Num2"}, {Key::Num3, "Num3"}, {Key::Num4, "Num4"},
    {Key::Num5, "Num5"}, {Key::Num6, "Num6"}, {Key::Num7, "Num7"}, {Key::Num8, "Num8"}, {Key::Num9, "Num9"},
    {Key::Semicolon, "Semicolon"}, {Key::Equal, "Equal"},
    {Key::A, "A"}, {Key::B, "B"}, {Key::C, "C"}, {Key::D, "D"}, {Key::E, "E"}, {Key::F, "F"}, {Key::G, "G"},
    {Key::H, "H"}, {Key::I, "I"}, {Key::J, "J"}, {Key::K, "K"}, {Key::L, "L"}, {Key::M, "M"}, {Key::N, "N"},
    {Key::O, "O"}, {Key::P, "P"}, {Key::Q, "Q"}, {Key::R, "R"}, {Key::S, "S"}, {Key::T, "T"}, {Key::U, "U"},
    {Key::V, "V"}, {Key::W, "W"}, {Key::X, "X"}, {Key::Y, "Y"}, {Key::Z, "Z"},
    {Key::LeftBracket, "LeftBracket"}, {Key::Backslash, "Backslash"}, {Key::RightBracket, "RightBracket"},
    {Key::GraveAccent, "GraveAccent"},
    {Key::Escape, "Escape"}, {Key::Enter, "Enter"}, {Key::Tab, "Tab"}, {Key::Backspace, "Backspace"},
    {Key::Insert, "Insert"}, {Key::Delete, "Delete"},
    {Key::Right, "Right"}, {Key::Left, "Left"}, {Key::Down, "Down"}, {Key::Up, "Up"},
    {Key::PageUp, "PageUp"}, {Key::PageDown, "PageDown"}, {Key::Home, "Home"}, {Key::End, "End"},
    {Key::CapsLock, "CapsLock"}, {Key::ScrollLock, "ScrollLock"}, {Key::NumLock, "NumLock"},
    {Key::PrintScreen, "PrintScreen"}, {Key::Pause, "Pause"},
    {Key::F1, "F1"}, {Key::F2, "F2"}, {Key::F3, "F3"}, {Key::F4, "F4"}, {Key::F5, "F5"}, {Key::F6, "F6"},
    {Key::F7, "F7"}, {Key::F8, "F8"}, {Key::F9, "F9"}, {Key::F10, "F10"}, {Key::F11, "F11"}, {Key::F12, "F12"},
    {Key::F13, "F13"}, {Key::F14, "F14"}, {Key::F15, "F15"}, {Key::F16, "F16"}, {Key::F17, "F17"},
    {Key::F18, "F18"}, {Key::F19, "F19"}, {Key::F20, "F20"}, {Key::F21, "F21"}, {Key::F22, "F22"},
    {Key::F23, "F23"}, {Key::F24, "F24"}, {Key::F25, "F25"},
    {Key::Keypad0, "Keypad0"}, {Key::Keypad1, "Keypad1"}, {Key::Keypad2, "Keypad2"}, {Key::Keypad3, "Keypad3"},
    {Key::Keypad4, "Keypad4"}, {Key::Keypad5, "Keypad5"}, {Key::Keypad6, "Keypad6"}, {Key::Keypad7, "Keypad7"},
    {Key::Keypad8, "Keypad8"}, {Key::Keypad9, "Keypad9"},
    {Key::KeypadDecimal, "KeypadDecimal"}, {Key::KeypadDivide, "KeypadDivide"},
    {Key::KeypadMultiply, "KeypadMultiply"}, {Key::KeypadSubtract, "KeypadSubtract"},
    {Key::KeypadAdd, "KeypadAdd"}, {Key::KeypadEnter, "KeypadEnter"}, {Key::KeypadEqual, "KeypadEqual"},
    {Key::LeftShift, "LeftShift"}, {Key::LeftControl, "LeftControl"}, {Key::LeftAlt, "LeftAlt"},
    {Key::LeftSuper, "LeftSuper"},
    {Key::RightShift, "RightShift"}, {Key::RightControl, "RightControl"}, {Key::RightAlt, "RightAlt"},
    {Key::RightSuper, "RightSuper"}, {Key::Menu, "Menu"},
};

constexpr Entry kMouseButtons[] = {
    {MouseButton::Left, "Left"}, {MouseButton::Right, "Right"}, {MouseButton::Middle, "Middle"},
    {3, "Button4"}, {4, "Button5"}, {5, "Button6"}, {6, "Button7"}, {7, "Button8"},
};

constexpr Entry kPadButtons[] = {
    {Pad::A, "A"}, {Pad::B, "B"}, {Pad::X, "X"}, {Pad::Y, "Y"},
    {Pad::LeftBumper, "LeftBumper"}, {Pad::RightBumper, "RightBumper"},
    {Pad::Back, "Back"}, {Pad::Start, "Start"}, {Pad::Guide, "Guide"},
    {Pad::LeftThumb, "LeftThumb"}, {Pad::RightThumb, "RightThumb"},
    {Pad::DpadUp, "DpadUp"}, {Pad::DpadRight, "DpadRight"}, {Pad::DpadDown, "DpadDown"}, {Pad::DpadLeft, "DpadLeft"},
};

constexpr Entry kPadAxes[] = {
    {Pad::LeftX, "LeftX"}, {Pad::LeftY, "LeftY"}, {Pad::RightX, "RightX"}, {Pad::RightY, "RightY"},
    {Pad::LeftTrigger, "LeftTrigger"}, {Pad::RightTrigger, "RightTrigger"},
};

template <std::size_t N>
const char* nameIn(const Entry (&table)[N], int code) {
    for (const Entry& entry : table) {
        if (entry.code == code) return entry.name;
    }
    return nullptr;
}

template <std::size_t N>
bool codeIn(const Entry (&table)[N], const std::string& name, int& out) {
    for (const Entry& entry : table) {
        if (name == entry.name) {
            out = entry.code;
            return true;
        }
    }
    return false;
}

}  // namespace

const char* KeyName(int key) { return nameIn(kKeys, key); }

bool KeyFromName(const std::string& name, int& out) {
    if (codeIn(kKeys, name, out)) return true;

    // A bare decimal number of a valid code: the way a key this table has no word for travels in a file. Digits
    // only (no sign, no space, no hex) and a bounded length, so "0x41", "-1", "6 5" and "65abc" are all refused.
    if (name.empty() || name.size() > 4) return false;
    int value = 0;
    for (const char c : name) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (value < Key::Space || value > Key::Last) return false;   // GLFW's first key is Space (32); below it is nothing
    out = value;
    return true;
}

const char* MouseButtonName(int button) { return nameIn(kMouseButtons, button); }
bool MouseButtonFromName(const std::string& name, int& out) { return codeIn(kMouseButtons, name, out); }

const char* PadButtonName(int button) { return nameIn(kPadButtons, button); }
bool PadButtonFromName(const std::string& name, int& out) { return codeIn(kPadButtons, name, out); }

const char* PadAxisName(int axis) { return nameIn(kPadAxes, axis); }
bool PadAxisFromName(const std::string& name, int& out) { return codeIn(kPadAxes, name, out); }

}  // namespace Supersonic::InputNames
