#pragma once

#include <string>

namespace Supersonic::InputNames {

// Stable names for the things an input source listens to (S12), for the .inputmap file and for the editor's
// panel: a person writes "Space" and "LeftTrigger" in a file and reads them back in a menu, so the spelling is
// part of the format and never changes once a map has been written with it.
//
// Four tables, each a pure function of the code that names it (Key::, MouseButton::, Pad:: in core/Input.hpp):
//   keys           "A".."Z", "Num0".."Num9" (the digit row), "Space", "Escape", "F1".."F25", "Keypad0"..., and so on
//   mouse buttons  "Left", "Right", "Middle", "Button4".."Button8"
//   pad buttons    "A", "B", "X", "Y", "LeftBumper", "RightBumper", "Back", "Start", "Guide", "LeftThumb",
//                  "RightThumb", "DpadUp", "DpadRight", "DpadDown", "DpadLeft"
//   pad axes       "LeftX", "LeftY", "RightX", "RightY", "LeftTrigger", "RightTrigger"
//
// XName(code) answers the name, or nullptr for a code the table has no word for (a key GLFW defines that this
// engine has not named, or a number out of range): a writer then falls back to the bare number, which
// KeyFromName accepts. XFromName(text, out) is the way back: false, and `out` untouched, for a word that is not
// in the table - an unknown name is an error and never a guess, so a typo is a refused file and not a dead
// control. Names are matched exactly (case matters: "a" is not "A"), and a key may also be a bare decimal number
// of a valid code, which is how a key this table does not name still travels in a file.

const char* KeyName(int key);
bool KeyFromName(const std::string& name, int& out);

const char* MouseButtonName(int button);
bool MouseButtonFromName(const std::string& name, int& out);

const char* PadButtonName(int button);
bool PadButtonFromName(const std::string& name, int& out);

const char* PadAxisName(int axis);
bool PadAxisFromName(const std::string& name, int& out);

} // namespace Supersonic::InputNames
