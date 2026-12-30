// The input map (S12 stage B): the engine's bindings as a file.
//
// An InputMap is the list of sources the Bind* calls build, written down: parsed from JSON that may be hand-edited
// or hostile, applied as the live bindings without wiping the input state, and read back. What this suite holds:
//   - the names (core/InputNames.hpp) are a bijection with the codes they name, and an unknown one is an error;
//   - a valid map parses, a bad one is refused with the path of the first bad element, and a refused parse leaves
//     the destination exactly as it was;
//   - Serialize is a fixed point (Serialize(Parse(x)) written again is the same bytes) and numbers survive it as the
//     same floats;
//   - assets/input/default.inputmap is the default bindings, byte for byte what Serialize makes of them, so the file
//     cannot drift from LoadDefaultBindings;
//   - ApplyMap swaps the tables without the wipe ClearBindings does (a held key makes no phantom edge, a removed name is
//     gone) and is refused while a tick is replayed;
//   - the startup rule: a manifest's map is applied, one that cannot be read leaves the defaults, a packaged game that
//     names none gets none.
// WORKING_DIRECTORY is the repository root: it reads assets/input/default.inputmap.

#include "TestHarness.hpp"
#include "core/AssetWatcher.hpp"
#include "core/ExportPreset.hpp"
#include "core/Input.hpp"
#include "core/InputMap.hpp"
#include "core/InputNames.hpp"
#include "core/Json.hpp"
#include "core/Log.hpp"
#include "editor/InputMapPanel.hpp"
#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

void frame(const RawInputState& state) { Input::Update(state); }

void reset() {
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::SetTextCaptureActive(false);
    frame(RawInputState{});
    frame(RawInputState{});
}

RawInputState withKey(int key) {
    RawInputState state{};
    state.keys[key] = true;
    return state;
}

bool sameBits(float a, float b) {
    std::uint32_t x = 0, y = 0;
    std::memcpy(&x, &a, sizeof x);
    std::memcpy(&y, &b, sizeof y);
    return x == y;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

// A small map that uses one of every source kind.
const char* kSampleMap = R"({
  "Version": 1,
  "Sticks": {
    "Left": { "Shape": "Radial", "Deadzone": 0.25, "Saturation": 0.9, "Exponent": 2 },
    "Right": { "Deadzone": 0.1 }
  },
  "Actions": [
    { "Name": "Jump", "Sources": [
      { "Type": "Key", "Key": "Space" },
      { "Type": "PadButton", "Button": "A", "Pad": 0 },
      { "Type": "MouseButton", "Button": "Right" },
      { "Type": "PadAxis", "Axis": "RightTrigger", "Threshold": 0.75, "Pad": 1 } ] },
    { "Name": "Back", "Sources": [ { "Type": "Key", "Key": 340 } ] },
    { "Name": "Empty", "Sources": [] }
  ],
  "Axes": [
    { "Name": "MoveX", "Sources": [
      { "Type": "KeyPair", "Positive": "D", "Negative": "A" },
      { "Type": "PadAxis", "Axis": "LeftX", "Scale": -1 },
      { "Type": "PadButtonPair", "Positive": "DpadRight", "Negative": "DpadLeft", "Pad": 2 } ] }
  ]
})";

// The text of the sample with one piece swapped, to make a bad map out of a good one.
std::string sampleWith(const std::string& from, const std::string& to) {
    std::string text = kSampleMap;
    const std::size_t at = text.find(from);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

InputSource keySource(int key) { return InputSource{InputSource::Kind::Key, key, -1, Pad::kAnyPad, 1.0f}; }

} // namespace

static void testTheNamesAreABijectionWithTheCodes() {
    int named = 0;
    for (int key = 0; key <= Key::Last; ++key) {
        const char* name = InputNames::KeyName(key);
        if (name == nullptr) continue;
        ++named;
        int back = -1;
        CHECK_MSG(InputNames::KeyFromName(name, back) && back == key, std::string("key ") + name);
    }
    CHECK_MSG(named > 100, "the table names the keys the polling layer reads");
    CHECK_MSG(InputNames::KeyName(-1) == nullptr && InputNames::KeyName(Key::Last + 1) == nullptr, "no name outside the range");

    // Spot checks of the spelling, which is part of the file format.
    const std::pair<const char*, int> spellings[] = {{"Space", Key::Space}, {"A", Key::A}, {"Num0", Key::Num0},
                                                     {"Escape", Key::Escape}, {"LeftShift", Key::LeftShift},
                                                     {"F11", Key::F11}, {"F25", Key::F25}, {"Keypad5", Key::Keypad5},
                                                     {"Menu", Key::Menu}, {"PageDown", Key::PageDown}};
    for (const auto& [name, code] : spellings) {
        int out = -1;
        CHECK_MSG(InputNames::KeyFromName(name, out) && out == code, name);
    }

    // Unknown words are errors, case matters, and a bare number is a key only when it is a plausible code.
    int out = 12345;
    CHECK(!InputNames::KeyFromName("Spcae", out));
    CHECK(!InputNames::KeyFromName("space", out));
    CHECK(!InputNames::KeyFromName("", out));
    CHECK(!InputNames::KeyFromName("0x41", out));
    CHECK(!InputNames::KeyFromName("-1", out));
    CHECK(!InputNames::KeyFromName("31", out));
    CHECK(!InputNames::KeyFromName("349", out));
    CHECK(!InputNames::KeyFromName("65536", out));
    CHECK_MSG(!InputNames::KeyFromName("00065", out) && !InputNames::KeyFromName("000065", out), "a number is at most four digits, so leading zeros do not make a longer spelling of a key");
    CHECK_MSG(!InputNames::KeyFromName("99999999999999999999", out), "and a very long one is refused before it can overflow");
    // Digits only: a character below '0' (a sign, a space, a point...) in any place is refused, whatever number its
    // code would make ("7/" would add up to 69 if it were counted as a digit).
    for (int c = 1; c < '0'; ++c) {
        const std::string before = std::string(1, static_cast<char>(c)) + "65";
        const std::string between = std::string("6") + static_cast<char>(c) + "5";
        const std::string after = std::string("7") + static_cast<char>(c);
        CHECK_MSG(!InputNames::KeyFromName(before, out) && !InputNames::KeyFromName(between, out) && !InputNames::KeyFromName(after, out),
                  std::string("a name with the character ") + std::to_string(c) + " in it is not a number");
    }
    CHECK(!InputNames::KeyFromName("6 5", out));
    CHECK_EQ(out, 12345);   // untouched on every refusal
    CHECK(InputNames::KeyFromName("65", out));
    CHECK_MSG(InputNames::KeyFromName("0065", out) && out == 65, "four digits are enough for the largest code, with a zero in front");
    CHECK_EQ(out, 65);
    CHECK(InputNames::KeyFromName("32", out) && out == 32);
    CHECK(InputNames::KeyFromName("348", out) && out == 348);

    // A code the table has no word for still travels as a number: 33 is no key GLFW defines.
    CHECK(InputNames::KeyName(33) == nullptr);

    for (int button = 0; button < MouseButton::Count; ++button) {
        const char* name = InputNames::MouseButtonName(button);
        CHECK_MSG(name != nullptr, "every mouse button the engine reads has a name");
        int back = -1;
        CHECK(name != nullptr && InputNames::MouseButtonFromName(name, back) && back == button);
    }
    for (int button = 0; button < Pad::ButtonCount; ++button) {
        const char* name = InputNames::PadButtonName(button);
        CHECK_MSG(name != nullptr, "every pad button has a name");
        int back = -1;
        CHECK(name != nullptr && InputNames::PadButtonFromName(name, back) && back == button);
    }
    for (int axis = 0; axis < Pad::AxisCount; ++axis) {
        const char* name = InputNames::PadAxisName(axis);
        CHECK_MSG(name != nullptr, "every pad axis has a name");
        int back = -1;
        CHECK(name != nullptr && InputNames::PadAxisFromName(name, back) && back == axis);
    }
    CHECK(InputNames::PadButtonName(Pad::ButtonCount) == nullptr && InputNames::PadButtonName(-1) == nullptr);
    CHECK(InputNames::PadAxisName(Pad::AxisCount) == nullptr);
    CHECK(InputNames::MouseButtonName(MouseButton::Count) == nullptr);
    CHECK(!InputNames::PadButtonFromName("a", out) && !InputNames::PadAxisFromName("LeftTriggers", out));
    CHECK(!InputNames::MouseButtonFromName("Button9", out));
    CHECK(InputNames::PadButtonFromName("DpadLeft", out) && out == Pad::DpadLeft);
    CHECK(InputNames::PadAxisFromName("RightTrigger", out) && out == Pad::RightTrigger);
    CHECK(InputNames::MouseButtonFromName("Middle", out) && out == MouseButton::Middle);
}

static void testAValidMapParses() {
    InputMap map;
    std::string error;
    CHECK_MSG(InputMap::Parse(kSampleMap, map, error), error);

    CHECK_EQ(static_cast<int>(map.actions.size()), 3);
    CHECK_EQ(static_cast<int>(map.axes.size()), 1);
    if (map.actions.size() == 3 && map.axes.size() == 1) {
        CHECK_MSG(map.actions[0].name == "Jump" && map.actions[1].name == "Back" && map.actions[2].name == "Empty", "file order is kept");
        const std::vector<InputSource>& jump = map.actions[0].sources;
        CHECK_EQ(static_cast<int>(jump.size()), 4);
        if (jump.size() == 4) {
            CHECK(jump[0].kind == InputSource::Kind::Key && jump[0].a == Key::Space && jump[0].pad == Pad::kAnyPad);
            CHECK(jump[1].kind == InputSource::Kind::PadButton && jump[1].a == Pad::A && jump[1].pad == 0);
            CHECK(jump[2].kind == InputSource::Kind::MouseButton && jump[2].a == MouseButton::Right);
            CHECK(jump[3].kind == InputSource::Kind::PadAxis && jump[3].a == Pad::RightTrigger && jump[3].value == 0.75f && jump[3].pad == 1);
        }
        CHECK_MSG(map.actions[1].sources.size() == 1 && map.actions[1].sources[0].a == Key::LeftShift, "a bare number is a key code");
        CHECK(map.actions[2].sources.empty());

        const std::vector<InputSource>& moveX = map.axes[0].sources;
        CHECK_EQ(static_cast<int>(moveX.size()), 3);
        if (moveX.size() == 3) {
            CHECK(moveX[0].kind == InputSource::Kind::KeyPair && moveX[0].a == Key::D && moveX[0].b == Key::A);
            CHECK(moveX[1].kind == InputSource::Kind::PadAxis && moveX[1].a == Pad::LeftX && moveX[1].value == -1.0f);
            CHECK(moveX[2].kind == InputSource::Kind::PadButtonPair && moveX[2].a == Pad::DpadRight && moveX[2].b == Pad::DpadLeft && moveX[2].pad == 2);
        }
    }
    CHECK(map.sticks[0].shape == StickProcessing::Shape::Radial);
    CHECK(map.sticks[0].deadzone == 0.25f && map.sticks[0].saturation == 0.9f && map.sticks[0].exponent == 2.0f);
    CHECK_MSG(map.sticks[1].shape == StickProcessing::Shape::Axial && map.sticks[1].deadzone == 0.1f &&
                  map.sticks[1].saturation == 1.0f && map.sticks[1].exponent == 1.0f,
              "a stick that names some keys keeps the defaults of the others");

    // A threshold that is not written is half (an action's pad axis), and a scale that is not written is one (an axis's).
    {
        InputMap defaults;
        const std::string text = R"({"Actions": [ {"Name": "T", "Sources": [ {"Type": "PadAxis", "Axis": "RightTrigger"} ]} ],
                                     "Axes": [ {"Name": "S", "Sources": [ {"Type": "PadAxis", "Axis": "LeftX"} ]} ]})";
        CHECK_MSG(InputMap::Parse(text, defaults, error), error);
        CHECK(defaults.actions.size() == 1 && defaults.actions[0].sources.size() == 1 && defaults.actions[0].sources[0].value == 0.5f);
        CHECK(defaults.axes.size() == 1 && defaults.axes[0].sources.size() == 1 && defaults.axes[0].sources[0].value == 1.0f);
    }

    // The smallest map, and a map with nothing but a version, are maps.
    InputMap tiny;
    CHECK_MSG(InputMap::Parse("{}", tiny, error), error);
    CHECK(tiny.actions.empty() && tiny.axes.empty() && tiny.sticks[0].deadzone == 0.18f);
    CHECK(InputMap::Parse(R"({"Version": 1})", tiny, error));
    CHECK_MSG(InputMap::Parse("\xEF\xBB\xBF{}", tiny, error), "a byte order mark is read through, as the other JSON assets are");
}

static void testABadMapIsRefusedWithThePathOfTheFirstBadElement() {
    struct Case {
        std::string text;
        const char* mentions;
        const char* why;
    };
    const std::string deep = std::string(100, '[') + std::string(100, ']');
    const Case cases[] = {
        {"", "not valid JSON", "empty text"},
        {"{", "not valid JSON", "truncated"},
        {"[1,2]", "(root)", "a non-object root"},
        {"3", "(root)", "a number root"},
        {sampleWith("\"Key\": \"Space\"", "\"Key\": \"Spcae\""), "Actions[0].Sources[0].Key", "an unknown key name"},
        {sampleWith("\"Key\": \"Space\"", "\"Key\": 7"), "Actions[0].Sources[0].Key", "a key code below the table"},
        {sampleWith("\"Key\": \"Space\"", "\"Key\": 65.5"), "Actions[0].Sources[0].Key", "a fractional key code"},
        {sampleWith("\"Key\": \"Space\"", "\"Key\": true"), "Actions[0].Sources[0].Key", "a key that is not a name or a number"},
        {sampleWith("\"Pad\": 0 }", "\"Pad\": 7 }"), "Actions[0].Sources[1].Pad", "a pad slot of 7"},
        {sampleWith("\"Pad\": 0 }", "\"Pad\": -1 }"), "Actions[0].Sources[1].Pad", "a pad slot of -1 (absent means every pad)"},
        {sampleWith("\"Pad\": 0 }", "\"Pad\": 0.5 }"), "Actions[0].Sources[1].Pad", "a fractional pad slot"},
        {sampleWith("\"Pad\": 0 }", "\"Pad\": \"0\" }"), "Actions[0].Sources[1].Pad", "a pad slot that is a string"},
        {sampleWith("\"Threshold\": 0.75", "\"Threshold\": 1e999"), "Actions[0].Sources[3].Threshold", "a threshold that is not finite"},
        {sampleWith("\"Threshold\": 0.75", "\"Threshold\": 0"), "Actions[0].Sources[3].Threshold", "a threshold of zero"},
        {sampleWith("\"Threshold\": 0.75", "\"Threshold\": 2"), "Actions[0].Sources[3].Threshold", "a threshold past 1"},
        {sampleWith("\"Threshold\": 0.75", "\"Threshold\": \"x\""), "Actions[0].Sources[3].Threshold", "a threshold that is a string"},
        {sampleWith("\"Scale\": -1", "\"Scale\": 99"), "Axes[0].Sources[1].Scale", "a scale far outside 16"},
        {sampleWith("\"Scale\": -1", "\"Threshold\": 0.5"), "Axes[0].Sources[1].Threshold", "a threshold on an axis's source"},
        {sampleWith("\"Threshold\": 0.75", "\"Scale\": 1"), "Actions[0].Sources[3].Scale", "a scale on an action's source"},
        {sampleWith("\"Axis\": \"RightTrigger\"", "\"Axis\": \"RightTriger\""), "Actions[0].Sources[3].Axis", "an unknown pad axis"},
        {sampleWith("\"Button\": \"A\"", "\"Button\": \"a\""), "Actions[0].Sources[1].Button", "an unknown pad button"},
        {sampleWith("\"Button\": \"Right\"", "\"Button\": \"Fourth\""), "Actions[0].Sources[2].Button", "an unknown mouse button"},
        {sampleWith("\"Type\": \"KeyPair\"", "\"Type\": \"Key\""), "Axes[0].Sources[0].Type", "an action's source in an axis"},
        {sampleWith("\"Type\": \"PadButton\"", "\"Type\": \"PadButtonPair\""), "Actions[0].Sources[1].Type", "an axis's source in an action"},
        {sampleWith("\"Type\": \"Key\"", "\"Type\": \"Keyboard\""), "Actions[0].Sources[0].Type", "an unknown source type"},
        {sampleWith("{ \"Type\": \"Key\", \"Key\": \"Space\" }", "{ \"Key\": \"Space\" }"), "Actions[0].Sources[0].Type", "a source with no type"},
        {sampleWith("\"Key\": \"Space\" }", "\"Key\": \"Space\", \"Extra\": 1 }"), "Actions[0].Sources[0].Extra", "a member nothing reads"},
        {sampleWith("{ \"Type\": \"Key\", \"Key\": \"Space\" }", "3"), "Actions[0].Sources[0]", "a source that is a number"},
        {sampleWith("{ \"Type\": \"Key\", \"Key\": \"Space\" }", "{ \"Type\": \"Key\" }"), "Actions[0].Sources[0].Key", "a Key source with no key"},
        {sampleWith("{ \"Type\": \"MouseButton\", \"Button\": \"Right\" }", "{ \"Type\": \"MouseButton\" }"), "Actions[0].Sources[2].Button", "a MouseButton source with no button"},
        {sampleWith("\"Button\": \"A\", \"Pad\": 0 }", "\"Pad\": 0 }"), "Actions[0].Sources[1].Button", "a PadButton source with no button"},
        {sampleWith("\"Axis\": \"RightTrigger\", ", ""), "Actions[0].Sources[3].Axis", "a PadAxis source with no axis"},
        {sampleWith("\"Button\": \"Right\" }", "\"Button\": \"Right\", \"Extra\": 1 }"), "Actions[0].Sources[2].Extra", "a member nothing reads on a MouseButton"},
        {sampleWith("\"Button\": \"Right\" }", "\"Button\": \"Right\", \"Pad\": 0 }"), "Actions[0].Sources[2].Pad", "a mouse button has no pad"},
        {sampleWith("\"Button\": \"A\", \"Pad\": 0 }", "\"Button\": \"A\", \"Pad\": 0, \"Extra\": 1 }"), "Actions[0].Sources[1].Extra", "a member nothing reads on a PadButton"},
        {sampleWith("\"Negative\": \"A\" }", "\"Negative\": \"A\", \"Pad\": 0 }"), "Axes[0].Sources[0].Pad", "a key pair has no pad"},
        {sampleWith("\"Negative\": \"A\" }", "\"Negative\": \"A\", \"Extra\": 1 }"), "Axes[0].Sources[0].Extra", "a member nothing reads on a key pair"},
        {sampleWith("\"Negative\": \"DpadLeft\", \"Pad\": 2 }", "\"Negative\": \"DpadLeft\", \"Pad\": 2, \"Extra\": 1 }"), "Axes[0].Sources[2].Extra", "a member nothing reads on a pad button pair"},
        {R"({"Actions": [3]})", "Actions[0]", "an action that is a number"},
        {R"({"Axes": ["x"]})", "Axes[0]", "an axis that is a string"},
        {sampleWith("\"Name\": \"Empty\", \"Sources\": []", "\"Name\": \"Empty\", \"Sources\": [], \"Extra\": 1"), "Actions[2].Extra", "a member nothing reads on an action"},
        {sampleWith("\"Name\": \"Back\"", "\"Name\": \"Jump\""), "Actions[1].Name", "a duplicate action"},
        {sampleWith("\"Name\": \"Back\"", "\"Name\": \"\""), "Actions[1].Name", "an empty name"},
        {sampleWith("\"Name\": \"Back\"", "\"Name\": 4"), "Actions[1].Name", "a name that is a number"},
        {sampleWith("\"Name\": \"Back\"", "\"Name\": \"" + std::string(65, 'n') + "\""), "Actions[1].Name", "a name past 64 characters"},
        {sampleWith("\"Sources\": [] }", "\"Sources\": 3 }"), "Actions[2].Sources", "sources that are not an array"},
        {sampleWith("\"Name\": \"Empty\", \"Sources\": []", "\"Name\": \"Empty\""), "Actions[2].Sources", "no sources key"},
        {sampleWith("\"Actions\": [", "\"Actions\": {}, \"X\": ["), "(root).X", "a root member nothing reads"},
        {R"({"Actions": 3})", "Actions", "actions that are not an array"},
        {R"({"Axes": {"Name": "x"}})", "Axes", "axes that are not an array"},
        {sampleWith("\"Deadzone\": 0.25", "\"Deadzone\": 0.99"), "Sticks.Left.Deadzone", "a dead zone past 0.95"},
        {sampleWith("\"Deadzone\": 0.25", "\"Deadzone\": -0.1"), "Sticks.Left.Deadzone", "a negative dead zone"},
        {sampleWith("\"Saturation\": 0.9", "\"Saturation\": 0.2"), "Sticks.Left.Saturation", "a saturation under the dead zone"},
        {sampleWith("\"Exponent\": 2", "\"Exponent\": 9"), "Sticks.Left.Exponent", "an exponent past 8"},
        {sampleWith("\"Exponent\": 2", "\"Exponent\": 0"), "Sticks.Left.Exponent", "an exponent of zero"},
        {sampleWith("\"Shape\": \"Radial\"", "\"Shape\": \"Round\""), "Sticks.Left.Shape", "an unknown shape"},
        {sampleWith("\"Left\": {", "\"Middle\": {"), "Sticks.Middle", "a stick nothing reads"},
        {sampleWith("\"Deadzone\": 0.1 }", "\"Deadzone\": 0.1, \"Extra\": 1 }"), "Sticks.Right.Extra", "a member nothing reads on a stick"},
        {R"({"Sticks": [1]})", "Sticks", "sticks that are not an object"},
        {R"({"Sticks": {"Left": 3}})", "Sticks.Left", "a stick that is not an object"},
        {sampleWith("\"Positive\": \"D\", \"Negative\": \"A\"", "\"Type2\": 1"), "Axes[0].Sources[0]", "a key pair with a member nothing reads"},
        {sampleWith(", \"Positive\": \"D\", \"Negative\": \"A\"", ""), "Axes[0].Sources[0]", "a key pair naming neither key"},
        {sampleWith(", \"Positive\": \"DpadRight\", \"Negative\": \"DpadLeft\"", ""), "Axes[0].Sources[2]", "a pad button pair naming neither button"},
        {sampleWith("\"Pad\": 0 }", "\"Pad\": 4 }"), "Actions[0].Sources[1].Pad", "a pad slot of 4, one past the last"},
        {sampleWith("\"Pad\": 2 }", "\"Pad\": 4 }"), "Axes[0].Sources[2].Pad", "a pad slot of 4 on a button pair"},
        {sampleWith("\"Positive\": \"DpadRight\", \"Negative\": \"DpadLeft\"", "\"Positive\": \"DpadLeftt\""), "Axes[0].Sources[2].Positive", "an unknown button in a pair"},
        {deep, "not valid JSON", "nesting past the parser's limit"},
    };
    for (const Case& c : cases) {
        InputMap map;
        map.actions.push_back({"Untouched", {}});
        std::string error;
        const bool ok = InputMap::Parse(c.text, map, error);
        CHECK_MSG(!ok, std::string("refused: ") + c.why);
        CHECK_MSG(contains(error, c.mentions), std::string(c.why) + " says where: " + error);
        CHECK_MSG(map.actions.size() == 1 && map.actions[0].name == "Untouched", std::string("a refused parse leaves the destination alone: ") + c.why);
    }

    // A source missing its one required member says it is missing (and the error is not left empty).
    {
        InputMap incomplete;
        std::string missing;
        CHECK(!InputMap::Parse(sampleWith("{ \"Type\": \"Key\", \"Key\": \"Space\" }", "{ \"Type\": \"Key\" }"), incomplete, missing));
        CHECK_MSG(contains(missing, "is missing"), missing);
        CHECK(!InputMap::Parse(sampleWith("{ \"Type\": \"MouseButton\", \"Button\": \"Right\" }", "{ \"Type\": \"MouseButton\" }"), incomplete, missing));
        CHECK_MSG(contains(missing, "is missing"), missing);
        CHECK(!InputMap::Parse(sampleWith("{ \"Type\": \"Key\", \"Key\": \"Space\" }", "3"), incomplete, missing));
        CHECK_MSG(contains(missing, "is not an object"), missing);
    }

    // A pair that names nothing says so in its own words (the table above only holds where it points).
    {
        InputMap pairless;
        std::string pairError;
        CHECK(!InputMap::Parse(sampleWith(", \"Positive\": \"D\", \"Negative\": \"A\"", ""), pairless, pairError));
        CHECK_MSG(contains(pairError, "neither a Positive nor a Negative key"), pairError);
        CHECK(!InputMap::Parse(sampleWith(", \"Positive\": \"DpadRight\", \"Negative\": \"DpadLeft\"", ""), pairless, pairError));
        CHECK_MSG(contains(pairError, "neither a Positive nor a Negative button"), pairError);
        CHECK(!InputMap::Parse(sampleWith("\"Pad\": 0 }", "\"Pad\": 4 }"), pairless, pairError));
        CHECK_MSG(contains(pairError, "not a pad slot (0 to 3)"), pairError);
        // One member is enough: a pair with only a Negative key, and the last slot, are read.
        CHECK_MSG(InputMap::Parse(sampleWith("\"Positive\": \"D\", ", ""), pairless, pairError), pairError);
        CHECK_MSG(InputMap::Parse(sampleWith("\"Pad\": 0 }", "\"Pad\": 3 }"), pairless, pairError), pairError);
    }

    // The control: the unmodified sample is accepted, so every refusal above is its edit's.
    InputMap control;
    std::string error;
    CHECK_MSG(InputMap::Parse(kSampleMap, control, error), error);

    // A map with more bindings or more sources than anything real asks for is refused.
    std::string many = "{\"Actions\":[";
    for (std::size_t i = 0; i <= InputMap::kMaxBindings; ++i) {
        many += std::string(i == 0 ? "" : ",") + "{\"Name\":\"n" + std::to_string(i) + "\",\"Sources\":[]}";
    }
    many += "]}";
    InputMap big;
    CHECK_MSG(!InputMap::Parse(many, big, error) && contains(error, "Actions"), "too many bindings: " + error);
    std::string crowded = "{\"Actions\":[{\"Name\":\"a\",\"Sources\":[";
    for (std::size_t i = 0; i <= InputMap::kMaxSources; ++i) crowded += std::string(i == 0 ? "" : ",") + "{\"Type\":\"Key\",\"Key\":\"A\"}";
    crowded += "]}]}";
    CHECK_MSG(!InputMap::Parse(crowded, big, error) && contains(error, "Actions[0].Sources"), "too many sources: " + error);
}

// A dead zone of exactly 0.95 is the top of its range (and the panel's slider can be dragged all the way there). The reader compared the parsed double with the float bound
// widened to double, and 0.95 as a double is above 0.95f widened, so the top of the range was refused, and Save, which reads what it writes, refused with
// "is 0.95, outside 0..0.95". Every other bound of the file is exactly representable, which is why only this one failed.
static void testTheEdgesOfEveryRangeSaveAndLoad() {
    InputMap top;
    top.sticks[0].deadzone = 0.95f;
    top.sticks[0].saturation = 1.0f;
    top.sticks[1].deadzone = 0.0f;
    top.sticks[1].saturation = 0.01f;
    top.sticks[1].exponent = 8.0f;
    top.sticks[0].exponent = 0.25f;
    top.actions.push_back({"Hi", {InputSource{InputSource::Kind::PadAxis, Pad::LeftTrigger, -1, Pad::kAnyPad, 1.0f},
                                  InputSource{InputSource::Kind::PadAxis, Pad::RightTrigger, -1, Pad::kAnyPad, -1.0f}}});
    top.axes.push_back({"Wide", {InputSource{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, 16.0f},
                                 InputSource{InputSource::Kind::PadAxis, Pad::LeftY, -1, Pad::kAnyPad, -16.0f}}});
    const std::string text = InputMap::Serialize(top);
    InputMap back;
    std::string error;
    CHECK_MSG(InputMap::Parse(text, back, error), "the text of a map at the edge of every range reads back: " + error);
    CHECK_MSG(back == top, "and is the same map");
    CHECK_MSG(sameBits(back.sticks[0].deadzone, 0.95f), "the dead zone is the float 0.95 exactly");

    // The way a person writes it.
    InputMap written;
    CHECK_MSG(InputMap::Parse(R"({"Sticks": {"Left": {"Deadzone": 0.95}}})", written, error), "a hand-written 0.95: " + error);
    CHECK(sameBits(written.sticks[0].deadzone, 0.95f));
    // Past it is still refused, by the smallest step a float can take and by a hundredth.
    CHECK(!InputMap::Parse(R"({"Sticks": {"Left": {"Deadzone": 0.9500001}}})", written, error));
    CHECK_MSG(contains(error, "Sticks.Left.Deadzone"), error);
    CHECK(!InputMap::Parse(R"({"Sticks": {"Left": {"Deadzone": 0.96}}})", written, error));
    CHECK(!InputMap::Parse(R"({"Sticks": {"Left": {"Deadzone": 1e300}}})", written, error));
    CHECK(!InputMap::Parse(R"({"Sticks": {"Left": {"Deadzone": -1e300}}})", written, error));

    // The same through a file, which is where the panel's Save goes.
    const std::string path = "inputmap_edge_test.inputmap";
    CHECK_MSG(InputMap::Save(top, path, error), "Save: " + error);
    InputMap loaded;
    CHECK_MSG(InputMap::Load(path, loaded, error) && loaded == top, "Load: " + error);
    std::remove(path.c_str());
}

// Repeated members. The parser keeps the last value of a repeated key (documented, and what other readers do), so {"Version": 99, "Version": 1} read as a version 1 map and a
// repeated "Actions" dropped the first list with no word, which is the failure a typo'd file is refused for everywhere else in this reader.
static void testARepeatedMemberIsARefusedFile() {
    struct Case {
        std::string text;
        const char* names;
        const char* why;
    };
    const Case cases[] = {
        {R"({"Version": 99, "Version": 1})", "Version", "a too-new version hidden by a later one"},
        {R"({"Version": 1, "Version": 1})", "Version", "a version said twice"},
        {R"({"Actions": [{"Name": "A", "Sources": []}], "Actions": []})", "Actions", "an action list said twice"},
        {R"({"Axes": [], "Axes": []})", "Axes", "an axis list said twice"},
        {R"({"Sticks": {}, "Sticks": {}})", "Sticks", "the sticks said twice"},
        {R"({"Sticks": {"Left": {}, "Left": {}}})", "Left", "a stick said twice"},
        {R"({"Sticks": {"Left": {"Deadzone": 0.1, "Deadzone": 0.2}}})", "Deadzone", "a dead zone said twice"},
        {R"({"Actions": [{"Name": "A", "Name": "B", "Sources": []}]})", "Name", "a name said twice"},
        {R"({"Actions": [{"Name": "A", "Sources": [], "Sources": []}]})", "Sources", "sources said twice"},
        {R"({"Actions": [{"Name": "A", "Sources": [{"Type": "Key", "Key": "A", "Key": "B"}]}]})", "Key", "a key said twice"},
    };
    for (const Case& c : cases) {
        InputMap map;
        map.actions.push_back({"Untouched", {}});
        std::string error;
        CHECK_MSG(!InputMap::Parse(c.text, map, error), std::string("refused: ") + c.why);
        CHECK_MSG(contains(error, c.names) && contains(error, "twice"), std::string(c.why) + " says which: " + error);
        CHECK_MSG(map.actions.size() == 1 && map.actions[0].name == "Untouched", std::string("a refused parse leaves the destination alone: ") + c.why);
    }
    // The control: the same members said once.
    InputMap fine;
    std::string error;
    CHECK_MSG(InputMap::Parse(R"({"Version": 1, "Actions": [{"Name": "A", "Sources": [{"Type": "Key", "Key": "A"}]}], "Axes": [], "Sticks": {"Left": {"Deadzone": 0.1}, "Right": {}}})", fine, error), error);
    // And the one thing the reader of the engine's other files still does (the shared parser's documented rule): the LAST of a repeated key wins there.
    Json::Value loose;
    std::string looseError;
    CHECK(Json::Parse(R"({"a": 1, "a": 2})", loose, looseError) && loose["a"].AsNumber() == 2.0);
}

// A name is one line of a recording ("action <name>" is written rest-of-line), so a name with a newline or a carriage return in it writes a replay file that is two lines
// there, and one that names "ticks 7" or "checkpoint 0 deadbeefdeadbeef" in its second line is a forged header. A map file can carry one ("A\nB" in a JSON string), and so can
// Input::Bind* from C++. Neither is a name any control has: refused in a file, ignored by a bind call and skipped by ApplyMap, the way an empty name is.
static void testANameWithAControlCharacterIsRefusedAndNeverBound() {
    const char* bad[] = {"A\\nB", "A\\rB", "A\\u0000B", "A\\u0001", "\\u007f", "\\nticks 7", "A\\ncheckpoint 0 deadbeefdeadbeef"};
    for (const char* name : bad) {
        const std::string text = std::string(R"({"Actions": [{"Name": ")") + name + R"(", "Sources": []}]})";
        InputMap map;
        std::string error;
        CHECK_MSG(!InputMap::Parse(text, map, error), std::string("refused: ") + name);
        CHECK_MSG(contains(error, "Actions[0].Name") && contains(error, "control"), std::string(name) + " says where and why: " + error);
        const std::string axisText = std::string(R"({"Axes": [{"Name": ")") + name + R"(", "Sources": []}]})";
        CHECK_MSG(!InputMap::Parse(axisText, map, error) && contains(error, "Axes[0].Name"), std::string("an axis too: ") + name);
    }
    // A space, a dash and a non-ASCII byte are names (the recorder writes rest-of-line, so a space was always allowed).
    InputMap fine;
    std::string error;
    CHECK_MSG(InputMap::Parse(R"({"Actions": [{"Name": "Move Left - é", "Sources": []}]})", fine, error), error);

    reset();
    Input::BindActionKey("A\nB", Key::A);
    Input::BindActionKey("A\rB", Key::A);
    Input::BindActionMouseButton("A\nB", MouseButton::Left);
    Input::BindActionPadButton("A\nB", Pad::A);
    Input::BindActionPadAxis("A\nB", Pad::LeftTrigger, 0.5f);
    Input::BindAxisKeys("A\nB", Key::D, Key::A);
    Input::BindAxisPad("A\nB", Pad::LeftX, 1.0f);
    Input::BindAxisPadButtons("A\nB", Pad::DpadRight, Pad::DpadLeft);
    CHECK_MSG(Input::ActionNames().empty() && Input::AxisNames().empty(), "no Bind call keeps a name that a recording could not write");
    InputMap hand;
    hand.actions.push_back({"X\nY", {InputSource{InputSource::Kind::Key, Key::Q, -1, Pad::kAnyPad, 1.0f}}});
    hand.actions.push_back({"Fine", {InputSource{InputSource::Kind::Key, Key::W, -1, Pad::kAnyPad, 1.0f}}});
    hand.axes.push_back({"X\rY", {InputSource{InputSource::Kind::KeyPair, Key::D, Key::A, Pad::kAnyPad, 1.0f}}});
    CHECK(Input::ApplyMap(hand));
    CHECK_MSG(Input::ActionNames().size() == 1 && Input::ActionNames()[0] == "Fine" && Input::AxisNames().empty(), "ApplyMap skips them and keeps the rest");
    reset();
}

// "Bounded size" is in Parse's contract, and nothing bounded the text: a file of any length was read into memory and handed to the parser. The most a map can say within its own
// limits (512 bindings of 32 sources, in each list) is a few megabytes of text.
static void testATextPastTheLimitIsRefusedWithoutBeingParsed() {
    std::string big = "{\"Version\": 1, \"Actions\": [], \"Pad\": \"";
    big.append(9u * 1024u * 1024u, 'x');
    big += "\"}";
    InputMap map;
    map.actions.push_back({"Untouched", {}});
    std::string error;
    CHECK_MSG(!InputMap::Parse(big, map, error), "a text of nine megabytes is refused");
    CHECK_MSG(contains(error, "bytes") && contains(error, "too large"), error);
    CHECK_MSG(map.actions.size() == 1 && map.actions[0].name == "Untouched", "and the destination is as it was");
    const std::string path = "inputmap_huge_test.inputmap";
    {
        std::ofstream file(path, std::ios::binary);
        file << big;
    }
    CHECK_MSG(!InputMap::Load(path, map, error) && contains(error, "too large"), "a file of that size is refused by Load before it is read: " + error);
    CHECK_MSG(contains(error, path), "and the refusal is Load's own, which names the file (Parse's, after the whole file was read, cannot): " + error);
    std::remove(path.c_str());

    // The limit is exact: a text of kMaxTextBytes reads and one byte more does not (the mutation pass: a `>=` for the `>` was noticed by nothing).
    std::string atLimit = "{\"Version\": 1}";
    atLimit.resize(InputMap::kMaxTextBytes, ' ');
    InputMap fresh;
    CHECK_MSG(InputMap::Parse(atLimit, fresh, error), "a text of exactly the limit reads: " + error);
    std::string pastLimit = atLimit + " ";
    CHECK_MSG(!InputMap::Parse(pastLimit, fresh, error) && contains(error, "too large"), "one byte more is refused: " + error);

    // The biggest map the limits allow is far under it, and saves and loads.
    InputMap most;
    for (std::size_t b = 0; b < InputMap::kMaxBindings; ++b) {
        InputBinding binding;
        binding.name = std::string(InputMap::kMaxNameLength - 4, 'n') + std::to_string(1000 + b);   // 64 characters, none repeated
        for (std::size_t i = 0; i < InputMap::kMaxSources; ++i) {
            binding.sources.push_back(InputSource{InputSource::Kind::PadButton, static_cast<int>(i % Pad::ButtonCount), -1, 3, 1.0f});
        }
        most.actions.push_back(binding);
        for (InputSource& source : binding.sources) source = InputSource{InputSource::Kind::KeyPair, Key::RightControl, Key::LeftControl, Pad::kAnyPad, 1.0f};
        most.axes.push_back(binding);
    }
    const std::string text = InputMap::Serialize(most);
    CHECK_MSG(text.size() < 8u * 1024u * 1024u, "the biggest map a file may hold is " + std::to_string(text.size()) + " bytes");
    InputMap again;
    CHECK_MSG(InputMap::Parse(text, again, error) && again == most, error);
}

static void testANewerVersionIsRefusedAndAnOlderOneReads() {
    InputMap map;
    std::string error;
    CHECK(!InputMap::Parse(R"({"Version": 2})", map, error));
    CHECK_MSG(contains(error, "written by a newer build") && contains(error, "format version 2") && contains(error, "up to 1"), error);
    CHECK(!InputMap::Parse(R"({"Version": 1e20})", map, error));
    CHECK_MSG(InputMap::Parse(R"({"Version": 0})", map, error), "a file from before there was a version reads");
    CHECK_MSG(InputMap::Parse(R"({})", map, error), "and so does one that says nothing");
    // The version is checked before anything else: a future file with a shape this build cannot read says "newer", not "bad element".
    CHECK_MSG(!InputMap::Parse(R"({"Version": 3, "Actions": 7})", map, error) && contains(error, "newer build"), error);
}

static void testSerializeIsAFixedPointAndKeepsEveryValue() {
    InputMap first;
    std::string error;
    CHECK_MSG(InputMap::Parse(kSampleMap, first, error), error);
    const std::string once = InputMap::Serialize(first);
    InputMap second;
    CHECK_MSG(InputMap::Parse(once, second, error), error);
    CHECK_MSG(first == second, "the same map comes back");
    CHECK_MSG(InputMap::Serialize(second) == once, "and writes the same bytes again");
    CHECK_MSG(contains(once, "\"Version\": 1"), "the writer says the newest version");
    CHECK_MSG(contains(once, "\"Key\": 340") == false && contains(once, "\"Key\": \"LeftShift\""), "a key with a name is written by its name");

    // A key the table has no word for is written as its number and reads back.
    InputMap odd;
    odd.actions.push_back({"Odd", {InputSource{InputSource::Kind::Key, 33, -1, Pad::kAnyPad, 1.0f}}});
    const std::string oddText = InputMap::Serialize(odd);
    CHECK(contains(oddText, "\"Key\": 33"));
    InputMap oddBack;
    CHECK_MSG(InputMap::Parse(oddText, oddBack, error) && oddBack == odd, error);

    // Floats are the same bits after a round trip, including ones with no short decimal.
    InputMap floats;
    StickProcessing stick;
    stick.deadzone = 0.3333333f;
    stick.saturation = 0.9999999f;
    stick.exponent = 1.0000001f;
    floats.sticks[0] = stick;
    floats.axes.push_back({"A", {InputSource{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, -0.3f}}});
    floats.actions.push_back({"B", {InputSource{InputSource::Kind::PadAxis, Pad::LeftTrigger, -1, 2, 0.1f}}});
    InputMap floatsBack;
    CHECK_MSG(InputMap::Parse(InputMap::Serialize(floats), floatsBack, error), error);
    CHECK_MSG(sameBits(floatsBack.sticks[0].deadzone, stick.deadzone) && sameBits(floatsBack.sticks[0].saturation, stick.saturation) &&
                  sameBits(floatsBack.sticks[0].exponent, stick.exponent),
              "stick numbers are the same floats");
    CHECK(floatsBack == floats);

    // A name with characters JSON escapes survives.
    InputMap named;
    named.actions.push_back({"Quote\"Back\\slash\tTab", {InputSource{InputSource::Kind::Key, Key::A, -1, Pad::kAnyPad, 1.0f}}});
    InputMap namedBack;
    CHECK_MSG(InputMap::Parse(InputMap::Serialize(named), namedBack, error) && namedBack == named, error);

    // A value that is not a number (a map built by hand) is written as its field's default, never as text no reader accepts.
    InputMap nan;
    nan.sticks[1].deadzone = std::nanf("");
    nan.axes.push_back({"X", {InputSource{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, std::nanf("")}}});
    InputMap nanBack;
    CHECK_MSG(InputMap::Parse(InputMap::Serialize(nan), nanBack, error), "what Serialize writes always parses: " + error);
    CHECK(nanBack.sticks[1].deadzone == 0.18f && nanBack.axes.size() == 1 && nanBack.axes[0].sources[0].value == 1.0f);

    // Empty lists are written as empty lists.
    CHECK_MSG(InputMap::Parse(InputMap::Serialize(InputMap{}), nanBack, error) && nanBack == InputMap{}, error);
}

// The writer says a point whatever the locale of the C library says: a game that calls setlocale(LC_ALL, "") on a machine set to German or Serbian would otherwise write
// "0,25", which is not JSON, and the player's controls file would not read back. This case runs where a locale with a comma for a decimal point is installed (the cloud box has
// none, and makes one for this with `localedef -i de_DE -f UTF-8 <dir>/de_DE.UTF-8` and LOCPATH=<dir>); without one it says so and checks nothing, which is a line in the log and not
// a pass of the statement that forces the point (the handoff lists it for a machine that has the locale).
static void testTheWriterSaysAPointWhateverTheLocaleSays() {
    const char* names[] = {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "fr_FR.UTF-8", "fr_FR", "sr_RS@latin", "German_Germany.1252", "German"};
    const char* before = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = before ? before : "C";
    bool commaLocale = false;
    for (const char* name : names) {
        if (std::setlocale(LC_NUMERIC, name) && *std::localeconv()->decimal_point == ',') {
            commaLocale = true;
            break;
        }
    }
    if (!commaLocale) {
        std::setlocale(LC_NUMERIC, saved.c_str());
        // Not a pass: the suite ends Skipped (77) with this line, so a machine that cannot make the point is not read as one that did.
        ::test::notChecked("test_inputmap: no locale with a decimal comma is installed here, so the writer's forced decimal point was not exercised");
        return;
    }
    InputMap map;
    map.sticks[0].deadzone = 0.25f;
    map.sticks[0].saturation = 0.9f;
    map.actions.push_back({"T", {InputSource{InputSource::Kind::PadAxis, Pad::LeftTrigger, -1, Pad::kAnyPad, 0.75f}}});
    map.axes.push_back({"S", {InputSource{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, -1.5f}}});
    const std::string text = InputMap::Serialize(map);
    InputMap back;
    std::string error;
    const bool parsed = InputMap::Parse(text, back, error);
    std::setlocale(LC_NUMERIC, saved.c_str());
    CHECK_MSG(text.find("0.25") != std::string::npos && text.find("0,") == std::string::npos && text.find("1,5") == std::string::npos, text);
    CHECK_MSG(parsed && back == map, error);
}

static void testTheShippedDefaultMapIsTheDefaultBindings() {
    Input::LoadDefaultBindings();
    const InputMap defaults = Input::CurrentMap();

    InputMap shipped;
    std::string error;
    CHECK_MSG(InputMap::Load("assets/input/default.inputmap", shipped, error), error);
    CHECK_MSG(shipped == defaults, "assets/input/default.inputmap is what LoadDefaultBindings binds, in the same order");
    CHECK_MSG(readFile("assets/input/default.inputmap") == InputMap::Serialize(defaults),
              "and it is exactly the text Serialize makes of them, so it cannot drift by a comma");

    // It names every default the engine has had since the start.
    const char* actions[] = {"Jump", "Fire", "AltFire", "Sprint", "Interact", "Crouch", "Pause"};
    for (const char* name : actions) {
        bool found = false;
        for (const InputBinding& binding : shipped.actions) found = found || binding.name == name;
        CHECK_MSG(found, name);
    }
    CHECK_EQ(static_cast<int>(shipped.axes.size()), 4);

    // And applying it to a state of defaults changes no answer, over every key and stick a default reads.
    reset();
    Input::LoadDefaultBindings();
    CHECK(Input::ApplyMap(shipped));
    CHECK(Input::CurrentMap() == defaults);
    CHECK_MSG(Input::ActionNames().size() == defaults.actions.size() && Input::ActionNames()[0] == defaults.actions[0].name,
              "the names keep the order a recording writes them in");
}

static void testApplyMapReplacesTheBindingsWithoutWipingTheState() {
    reset();
    Input::BindActionKey("Old", Key::Z);
    Input::BindActionKey("Held", Key::H);
    Input::BindAxisKeys("OldAxis", Key::Q, Key::E);

    // H is held and was already down, so its action is down with no edge pending.
    RawInputState heldH{};
    heldH.keys[Key::H] = true;
    frame(heldH);
    frame(heldH);
    CHECK(Input::IsDown("Held"));
    Input::BeginTickInput();
    CHECK(!Input::TickWasPressed("Held"));

    // A key is pressed in a frame no tick has consumed, for a name the new map drops: its edge goes with it.
    RawInputState both = heldH;
    both.keys[Key::Z] = true;
    frame(both);
    CHECK(Input::WasPressed("Old"));

    InputMap map;
    map.actions.push_back({"Held", {InputSource{InputSource::Kind::Key, Key::H, -1, Pad::kAnyPad, 1.0f}}});
    map.actions.push_back({"New", {InputSource{InputSource::Kind::Key, Key::N, -1, Pad::kAnyPad, 1.0f}}});
    map.axes.push_back({"NewAxis", {InputSource{InputSource::Kind::KeyPair, Key::D, Key::A, Pad::kAnyPad, 1.0f}}});
    CHECK(Input::ApplyMap(map));

    CHECK_MSG(Input::ActionNames().size() == 2 && Input::ActionNames()[0] == "Held" && Input::ActionNames()[1] == "New", "the map's names, in the map's order");
    CHECK_MSG(Input::AxisNames().size() == 1 && Input::AxisNames()[0] == "NewAxis", "and its axes");
    CHECK_MSG(Input::IsDown("Held"), "the held state of a name that survives is kept");
    CHECK_MSG(!Input::IsDown("Old") && !Input::WasPressed("Old"), "a removed name is gone, and so is its pending edge");
    CHECK_MSG(sameBits(Input::GetAxis("OldAxis"), 0.0f), "a removed axis reads as unbound");

    // The next frame: H is still held, and a surviving name has no phantom press; N is new and seeds from what it sees.
    RawInputState next = heldH;
    next.keys[Key::N] = true;   // held at the moment the name first exists: no press either
    frame(next);
    CHECK_MSG(!Input::WasPressed("Held"), "no phantom press for a key held across the swap");
    CHECK_MSG(Input::IsDown("Held") && Input::IsDown("New"), "both are down");
    CHECK_MSG(!Input::WasPressed("New"), "a name first seen already held makes no press (the seeding every new name has)");
    Input::BeginTickInput();
    const Input::TickInput captured = Input::CaptureTickInput();
    bool anyPressed = !captured.pressed.empty();
    CHECK_MSG(!anyPressed, "and the tick is handed none");
    CHECK_EQ(static_cast<int>(captured.axes.size()), 1);

    // Releasing a key the new map no longer binds to anything: the action it drove goes up, once.
    InputMap rebound;
    rebound.actions.push_back({"Held", {InputSource{InputSource::Kind::Key, Key::J, -1, Pad::kAnyPad, 1.0f}}});
    CHECK(Input::ApplyMap(rebound));
    frame(heldH);
    CHECK_MSG(!Input::IsDown("Held") && Input::WasReleased("Held"), "rebinding the held key away releases the action: that is an edge somebody did cause");

    // The sticks are the map's.
    InputMap sticky;
    sticky.sticks[0].shape = StickProcessing::Shape::Radial;
    sticky.sticks[0].deadzone = 0.4f;
    sticky.sticks[1].exponent = 2.0f;
    CHECK(Input::ApplyMap(sticky));
    CHECK(Input::GetStickProcessing(Stick::Left).shape == StickProcessing::Shape::Radial && Input::GetStickProcessing(Stick::Left).deadzone == 0.4f);
    CHECK(Input::GetStickProcessing(Stick::Right).exponent == 2.0f);
    CHECK_MSG(Input::CurrentMap().sticks[0].deadzone == 0.4f, "and CurrentMap reads them back");
    reset();
}

static void testApplyMapSkipsWhatABindCallWouldRefuse() {
    reset();
    InputMap map;
    map.actions.push_back({"Mixed", {InputSource{InputSource::Kind::Key, 9999, -1, Pad::kAnyPad, 1.0f},
                                     InputSource{InputSource::Kind::Key, Key::M, -1, Pad::kAnyPad, 1.0f},
                                     InputSource{InputSource::Kind::PadButton, Pad::A, -1, 9, 1.0f},
                                     InputSource{InputSource::Kind::KeyPair, Key::D, Key::A, Pad::kAnyPad, 1.0f},
                                     InputSource{InputSource::Kind::PadAxis, Pad::LeftTrigger, -1, Pad::kAnyPad, std::nanf("")},
                                     // And what no Bind call would take: an axis, a button and a mouse button that are not there, a slot below the first, a threshold that is not a number.
                                     InputSource{InputSource::Kind::PadAxis, 99, -1, Pad::kAnyPad, 0.5f},
                                     InputSource{InputSource::Kind::PadAxis, -1, -1, Pad::kAnyPad, 0.5f},
                                     InputSource{InputSource::Kind::PadButton, 99, -1, Pad::kAnyPad, 1.0f},
                                     InputSource{InputSource::Kind::PadButton, -1, -1, Pad::kAnyPad, 1.0f},
                                     InputSource{InputSource::Kind::MouseButton, 99, -1, Pad::kAnyPad, 1.0f},
                                     InputSource{InputSource::Kind::PadAxis, Pad::LeftX, -1, -2, 0.5f}}});
    map.actions.push_back({"Mixed", {InputSource{InputSource::Kind::Key, Key::N, -1, Pad::kAnyPad, 1.0f}}});   // a repeated name adds to the first
    map.actions.push_back({"", {InputSource{InputSource::Kind::Key, Key::Q, -1, Pad::kAnyPad, 1.0f}}});        // a name that is empty is no name
    map.axes.push_back({"Look", {InputSource{InputSource::Kind::PadAxis, Pad::RightX, -1, Pad::kAnyPad, 20.0f},          // a scale past 16
                                 InputSource{InputSource::Kind::PadAxis, 99, -1, Pad::kAnyPad, 1.0f},                   // an axis that is not there
                                 InputSource{InputSource::Kind::PadAxis, -1, -1, Pad::kAnyPad, 1.0f},
                                 InputSource{InputSource::Kind::PadAxis, Pad::RightX, -1, Pad::kAnyPad, std::numeric_limits<float>::infinity()},   // a scale that is not a number
                                 InputSource{InputSource::Kind::PadAxis, Pad::RightX, -1, Pad::kAnyPad, std::nanf("")},
                                 InputSource{InputSource::Kind::KeyPair, -1, -1, Pad::kAnyPad, 1.0f},                   // a pair of nothing
                                 InputSource{InputSource::Kind::PadButtonPair, 99, -1, Pad::kAnyPad, 1.0f},             // a button that is not there
                                 InputSource{InputSource::Kind::PadButtonPair, Pad::DpadRight, -1, Pad::kAnyPad, 1.0f}}});
    CHECK(Input::ApplyMap(map));
    const InputMap now = Input::CurrentMap();
    CHECK_MSG(now.axes.size() == 1 && now.axes[0].name == "Look" && now.axes[0].sources.size() == 1 && now.axes[0].sources[0].kind == InputSource::Kind::PadButtonPair,
              "an axis keeps only the one source it can read");
    {
        // And the live table holds no more than the map says: the right stick pushed reads nothing on "Look" (its scale-20 and not-a-number sources were not kept).
        RawInputState pushed{};
        pushed.pads[0].connected = true;
        pushed.pads[0].axes[Pad::RightX] = 0.6f;
        frame(pushed);
        CHECK_EQ(Input::GetAxis("Look"), 0.0f);
        pushed.pads[0].buttons[Pad::DpadRight] = true;
        frame(pushed);
        CHECK_EQ(Input::GetAxis("Look"), 1.0f);
    }
    CHECK_EQ(static_cast<int>(now.actions.size()), 1);
    if (now.actions.size() == 1) {
        CHECK_MSG(now.actions[0].sources.size() == 3, "the out-of-range key, the slot 9 and the axis kind are skipped; the NaN threshold becomes 0.5");
        if (now.actions[0].sources.size() == 3) {
            CHECK(now.actions[0].sources[0].a == Key::M && now.actions[0].sources[1].kind == InputSource::Kind::PadAxis && now.actions[0].sources[1].value == 0.5f &&
                  now.actions[0].sources[2].a == Key::N);
        }
    }
    reset();
}

// A Bind call that is refused leaves nothing behind, the NAME included: the list a name stands for is made by the call that adds to it, and a name with no source is a binding
// the map would then carry and the panel would show (a hand-written action nobody can press).
static void testABindCallThatIsRefusedLeavesNoNameBehind() {
    reset();
    Input::ClearBindings();
    Input::BindActionKey("BadKey", 9999);
    Input::BindActionMouseButton("BadMouse", 99);
    Input::BindActionPadButton("BadButton", 99);
    Input::BindActionPadButton("BadButtonLow", -1);
    Input::BindActionPadButton("BadSlot", Pad::A, 7);
    Input::BindActionPadAxis("BadAxis", 99);
    Input::BindActionPadAxis("BadAxisLow", -1);
    Input::BindActionPadAxis("BadAxisSlot", Pad::LeftX, 0.5f, 7);
    Input::BindAxisPad("BadScaleAxis", 99);
    Input::BindAxisPad("BadScaleAxisLow", -1);
    Input::BindAxisPad("BadScaleSlot", Pad::LeftX, 1.0f, 7);
    Input::BindAxisPadButtons("BadPairSlot", Pad::DpadRight, Pad::DpadLeft, 7);
    const InputMap map = Input::CurrentMap();
    CHECK_MSG(map.actions.empty() && map.axes.empty(), "no name was made by a call that was refused");
    // The control: the same calls in range make their names.
    Input::BindActionPadButton("Good", Pad::A, 3);
    Input::BindAxisPadButtons("GoodPair", Pad::DpadRight, Pad::DpadLeft, 3);
    const InputMap after = Input::CurrentMap();
    CHECK(after.actions.size() == 1 && after.axes.size() == 1);
    reset();
}

static void testApplyMapIsRefusedWhileATickIsReplayed() {
    reset();
    Input::BindActionKey("Keep", Key::K);
    InputMap map;
    map.actions.push_back({"Other", {InputSource{InputSource::Kind::Key, Key::O, -1, Pad::kAnyPad, 1.0f}}});

    Input::BeginReplayedTick(Input::TickInput{});
    CHECK_MSG(!Input::ApplyMap(map), "a replay reads recorded values by name: rebinding under it would change which names exist");
    Input::EndReplayedTick();
    CHECK_MSG(Input::ActionNames().size() == 1 && Input::ActionNames()[0] == "Keep", "and nothing was changed");
    CHECK(Input::ApplyMap(map));
    reset();
}

static void testAFailedParseChangesNoBinding() {
    reset();
    Input::LoadDefaultBindings();
    const InputMap before = Input::CurrentMap();
    InputMap map;
    std::string error;
    CHECK(!InputMap::Parse(sampleWith("\"Key\": \"Space\"", "\"Key\": \"Spcae\""), map, error));
    CHECK(Input::CurrentMap() == before);
    reset();
}

static std::filesystem::path scratchFolder(const char* name) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_inputmap" / name;
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder, ec);
    return folder;
}

static void testSaveAndLoadRoundTripThroughAFile() {
    const std::filesystem::path folder = scratchFolder("saveload");
    InputMap map;
    std::string error;
    CHECK(InputMap::Parse(kSampleMap, map, error));

    const std::string path = (folder / "deeper" / "controls.inputmap").string();
    CHECK_MSG(InputMap::Save(map, path, error), error);   // makes the folder
    CHECK_MSG(readFile(path) == ::test::textModeBytes(InputMap::Serialize(map)), "the file is the serialized text");
    InputMap back;
    CHECK_MSG(InputMap::Load(path, back, error) && back == map, error);

    // A file that is not there, a directory and a file of garbage are errors, and leave the destination alone.
    InputMap untouched;
    untouched.actions.push_back({"Mine", {}});
    CHECK_MSG(!InputMap::Load((folder / "nothing.inputmap").string(), untouched, error) && contains(error, "cannot open"), error);
    {
        std::ofstream garbage(folder / "garbage.inputmap", std::ios::binary);
        garbage << "\x01\x02 not json";
    }
    CHECK_MSG(!InputMap::Load((folder / "garbage.inputmap").string(), untouched, error), error);
    CHECK(untouched.actions.size() == 1 && untouched.actions[0].name == "Mine");

    // A save over an existing file replaces it whole; a path that cannot be made says so.
    InputMap other;
    other.actions.push_back({"Other", {}});
    CHECK(InputMap::Save(other, path, error));
    CHECK(InputMap::Load(path, back, error) && back == other);
    const std::string blocked = (folder / "garbage.inputmap" / "inside.inputmap").string();   // a file where a folder is needed
    CHECK_MSG(!InputMap::Save(other, blocked, error) && !error.empty(), "a path that cannot be written is a false with a reason");

    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static void testTheStartupRuleAppliesAManifestsMapAndNothingElse() {
    const std::filesystem::path folder = scratchFolder("startup");
    const std::string good = (folder / "game.inputmap").string();
    const std::string bad = (folder / "bad.inputmap").string();
    std::string error;
    InputMap map;
    CHECK(InputMap::Parse(kSampleMap, map, error));
    CHECK(InputMap::Save(map, good, error));
    {
        std::ofstream broken(bad, std::ios::binary);
        broken << sampleWith("\"Key\": \"Space\"", "\"Key\": \"Spcae\"");
    }

    // A manifest that names a map gets it, over the defaults.
    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(good, true));
    CHECK_MSG(Input::ActionNames().size() == 3 && Input::ActionNames()[0] == "Jump" && Input::AxisNames().size() == 1, "the map replaced the defaults");

    // One that is refused, or missing, leaves the defaults exactly as they were: LOGGED, never half applied.
    Input::LoadDefaultBindings();
    const InputMap defaults = Input::CurrentMap();
    CHECK(!ApplyStartupInputMap(bad, true));
    CHECK(Input::CurrentMap() == defaults);
    CHECK(!ApplyStartupInputMap((folder / "missing.inputmap").string(), true));
    CHECK(Input::CurrentMap() == defaults);

    // A packaged game that names none has none: nothing is applied, whatever sits in assets/input.
    CHECK_MSG(!ApplyStartupInputMap("", true), "a game that names no map gets no map");
    CHECK(Input::CurrentMap() == defaults);

    // The editor (not a game) applies the shipped default when it is there, which is the defaults.
    Input::LoadDefaultBindings();
    CHECK_MSG(ApplyStartupInputMap("", false), "the editor applies assets/input/default.inputmap");
    CHECK_MSG(Input::CurrentMap() == defaults, "which changes nothing, as a test above holds");

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static void testAnAppliedMapDrivesTheAxesLikeTheBindCallsDo() {
    reset();
    InputMap map;
    std::string error;
    CHECK(InputMap::Parse(kSampleMap, map, error));
    CHECK(Input::ApplyMap(map));

    // MoveX: D is +1 on the key pair; the stick is bound at scale -1.
    frame(withKey(Key::D));
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    frame(withKey(Key::A));
    CHECK_NEAR(Input::GetAxis("MoveX"), -1.0f);

    // The d-pad pair names slot 2 only.
    RawInputState dpad{};
    dpad.pads[0].connected = true;
    dpad.pads[0].buttons[Pad::DpadRight] = true;
    frame(dpad);
    CHECK_MSG(sameBits(Input::GetAxis("MoveX"), 0.0f), "slot 0's d-pad is not slot 2's");
    dpad.pads[0].buttons[Pad::DpadRight] = false;
    dpad.pads[2].connected = true;
    dpad.pads[2].buttons[Pad::DpadRight] = true;
    frame(dpad);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);

    // Jump: the trigger source names slot 1 and a threshold of 0.75.
    RawInputState trigger{};
    trigger.pads[1].connected = true;
    trigger.pads[1].axes[Pad::RightTrigger] = 0.4f;   // reads 0.7
    frame(trigger);
    CHECK(!Input::IsDown("Jump"));
    trigger.pads[1].axes[Pad::RightTrigger] = 0.6f;   // reads 0.8
    frame(trigger);
    CHECK(Input::IsDown("Jump"));

    // The left stick is Radial with the dead zone the map gave it.
    CHECK(Input::GetStickProcessing(Stick::Left).shape == StickProcessing::Shape::Radial);
    reset();
}

// A packaged game is the folders of assets/ the packager lists: a map the manifest names lives in assets/input, so a folder
// list that forgot it would ship a game whose map is missing. The list is kDefaultExportTrees, one for the packager and the
// export preset; that the packager takes it when told no trees is read from the source, because its copy needs a built
// engine and an output folder (test_packaging holds the files a package really gets).
static void testThePackagerCopiesTheInputFolder() {
    CHECK_MSG(std::any_of(std::begin(kDefaultExportTrees), std::end(kDefaultExportTrees),
                          [](const char* tree) { return std::string(tree) == "input"; }),
              "the packager's list of asset folders names input, where a manifest's InputMap lives");
    const std::string packager = readFile("src/editor/GamePackager.cpp");
    CHECK_MSG(!packager.empty(), "src/editor/GamePackager.cpp is read from the repository root");
    CHECK_MSG(packager.find("std::begin(kDefaultExportTrees), std::end(kDefaultExportTrees)") != std::string::npos,
              "with no trees named, the packager copies that list");
}

// ---- Rebinding (stage C) ------------------------------------------------------------------------------------------

namespace {

// A pad in slot `slot` with its triggers at rest (-1 at the device, which reads 0 once processed) and its sticks centred.
RawInputState restingPad(int slot) {
    RawInputState state{};
    state.pads[slot].connected = true;
    state.pads[slot].axes[Pad::LeftTrigger] = -1.0f;
    state.pads[slot].axes[Pad::RightTrigger] = -1.0f;
    return state;
}

}

static void testListeningIgnoresWhatWasHeldAndReturnsTheFirstNewPressOnce() {
    reset();
    frame(withKey(Key::Enter));   // the key that opened the screen is still down when it arms
    Input::BeginListening();
    CHECK(Input::Listening());
    InputSource got;
    CHECK_MSG(!Input::PollListened(got), "nothing new has been pressed");
    frame(withKey(Key::Enter));
    CHECK_MSG(!Input::PollListened(got), "the held key is not an answer, frame after frame");
    RawInputState two = withKey(Key::Enter);
    two.keys[Key::G] = true;
    frame(two);
    CHECK(Input::PollListened(got));
    CHECK_MSG(got.kind == InputSource::Kind::Key && got.a == Key::G && got.pad == Pad::kAnyPad, "the first NEW press, as a key source");
    CHECK_MSG(!Input::Listening(), "it disarmed itself");
    CHECK_MSG(!Input::PollListened(got), "and answers once");

    // What was held at arming counts again once it has been let go.
    reset();
    frame(withKey(Key::Enter));
    Input::BeginListening();
    frame(RawInputState{});
    CHECK(!Input::PollListened(got));
    frame(withKey(Key::Enter));
    CHECK_MSG(Input::PollListened(got) && got.a == Key::Enter, "released and pressed again is a press");

    // A pad button held at arming counts again once it has been let go, as a key does.
    reset();
    frame(restingPad(1));
    {
        RawInputState held = restingPad(1);
        held.pads[1].buttons[Pad::X] = true;
        frame(held);
        Input::BeginListening();
        frame(held);
        CHECK_MSG(!Input::PollListened(got), "the button that was down when it armed is not an answer");
        frame(restingPad(1));
        CHECK(!Input::PollListened(got));
        frame(held);
        CHECK_MSG(Input::PollListened(got) && got.kind == InputSource::Kind::PadButton && got.a == Pad::X, "let go and pressed again is a press");
    }

    // Two new presses in one frame: the lower key code wins, which is the order the frame reads them in.
    reset();
    Input::BeginListening();
    RawInputState both = withKey(Key::W);
    both.keys[Key::A] = true;
    frame(both);
    CHECK(Input::PollListened(got) && got.a == Key::A);

    // A mouse button, a pad button and the filter.
    reset();
    Input::BeginListening();
    RawInputState mouse{};
    mouse.mouseButtons[MouseButton::Right] = true;
    frame(mouse);
    CHECK(Input::PollListened(got) && got.kind == InputSource::Kind::MouseButton && got.a == MouseButton::Right);

    reset();
    ListenFilter padOnly;
    padOnly.keys = false;
    padOnly.mouseButtons = false;
    padOnly.padAxes = false;
    Input::BeginListening(padOnly);
    RawInputState pad = restingPad(2);
    pad.keys[Key::G] = true;
    pad.mouseButtons[MouseButton::Left] = true;
    frame(pad);
    CHECK_MSG(!Input::PollListened(got) && Input::Listening(), "a key and a mouse button are not heard by a pad-button prompt");
    pad.pads[2].buttons[Pad::Y] = true;
    frame(pad);
    CHECK(Input::PollListened(got));
    CHECK_MSG(got.kind == InputSource::Kind::PadButton && got.a == Pad::Y && got.pad == Pad::kAnyPad, "any pad, so the source names none");

    // One slot only: the other pad's button is not heard, and the source names the slot.
    reset();
    ListenFilter slotOne;
    slotOne.pad = 1;
    Input::BeginListening(slotOne);
    RawInputState two2 = restingPad(0);
    two2.pads[1] = restingPad(1).pads[1];
    two2.pads[0].buttons[Pad::A] = true;
    frame(two2);
    CHECK(!Input::PollListened(got));
    two2.pads[1].buttons[Pad::B] = true;
    frame(two2);
    CHECK(Input::PollListened(got));
    CHECK(got.kind == InputSource::Kind::PadButton && got.a == Pad::B && got.pad == 1);

    // A slot that does not exist hears no pad at all (and not every pad).
    reset();
    ListenFilter nowhere;
    nowhere.pad = 9;
    Input::BeginListening(nowhere);
    RawInputState any = restingPad(0);
    any.pads[0].buttons[Pad::A] = true;
    frame(any);
    CHECK(!Input::PollListened(got));
    any.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(any);
    CHECK_MSG(!Input::PollListened(got), "nor does it hear a pad's stick");
    frame(withKey(Key::T));
    CHECK_MSG(Input::PollListened(got) && got.a == Key::T, "the keys still answer");

    // A pad that is unplugged while a prompt is waiting says nothing: its axes read as zero, which a trigger (rest -1) would otherwise turn into half a press.
    reset();
    frame(restingPad(0));
    Input::BeginListening();
    frame(RawInputState{});
    CHECK_MSG(!Input::PollListened(got) && Input::Listening(), "an unplugged pad is not a trigger pulled half way");

    // A listen begun again starts from nothing: what the first one had seen held is not carried into the second. A stick held at the first arming and let go before the
    // second is a new push when it is pushed again.
    reset();
    RawInputState pushed = restingPad(0);
    pushed.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(pushed);
    Input::BeginListening();               // armed with the stick held
    frame(restingPad(0));                  // let go, with nobody asking
    Input::BeginListening();               // armed again, now at rest
    frame(pushed);
    CHECK_MSG(Input::PollListened(got) && got.kind == InputSource::Kind::PadAxis && got.a == Pad::LeftX, "the second listen heard the push as new");
    reset();
}

static void testAStickPastItsThresholdCountsAndADriftDoesNot() {
    reset();
    InputSource got;
    Input::BeginListening();
    RawInputState state = restingPad(0);
    state.pads[0].axes[Pad::RightX] = 0.1f;     // inside the dead zone
    state.pads[0].axes[Pad::LeftY] = 0.4f;      // outside it, but processed (0.4 - 0.18) / 0.82 is about 0.27
    frame(state);
    CHECK_MSG(!Input::PollListened(got), "a resting drift and a half-pushed stick are not an answer");
    state.pads[0].axes[Pad::RightX] = -0.9f;
    frame(state);
    CHECK(Input::PollListened(got));
    CHECK_MSG(got.kind == InputSource::Kind::PadAxis && got.a == Pad::RightX && got.value == -0.5f,
              "the stick pushed left: the axis, and its direction as a negative threshold");

    // A trigger is 0..1: part-pulled is not an answer, fully pulled is, and it is positive.
    reset();
    Input::BeginListening();
    state = restingPad(0);
    state.pads[0].axes[Pad::LeftTrigger] = -0.2f;   // reads 0.4
    frame(state);
    CHECK(!Input::PollListened(got));
    state.pads[0].axes[Pad::LeftTrigger] = 1.0f;
    frame(state);
    CHECK(Input::PollListened(got) && got.kind == InputSource::Kind::PadAxis && got.a == Pad::LeftTrigger && got.value == 0.5f);

    // A stick held past the threshold when it armed is not an answer until it has returned to the centre.
    reset();
    state = restingPad(0);
    state.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(state);
    Input::BeginListening();
    frame(state);
    CHECK(!Input::PollListened(got));
    state.pads[0].axes[Pad::LeftX] = 0.0f;
    frame(state);
    CHECK(!Input::PollListened(got));
    state.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(state);
    CHECK(Input::PollListened(got) && got.a == Pad::LeftX && got.value == 0.5f);

    // The stick's own processing is what is compared: a radial stick with a large dead zone needs a longer push.
    reset();
    StickProcessing wide;
    wide.shape = StickProcessing::Shape::Radial;
    wide.deadzone = 0.6f;
    Input::SetStickProcessing(Stick::Left, wide);
    Input::BeginListening();
    state = restingPad(0);
    state.pads[0].axes[Pad::LeftX] = 0.7f;   // past the default dead zone, inside this one's reach of half
    frame(state);
    CHECK_MSG(!Input::PollListened(got), "0.7 on a 0.6 dead zone processes to a quarter");
    state.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(state);
    CHECK(Input::PollListened(got) && got.a == Pad::LeftX);
    reset();
}

static void testEscapeAndCancelDisarmAndAReplayIsNeverListenedTo() {
    InputSource got;
    reset();
    Input::BeginListening();
    frame(withKey(Key::Escape));
    CHECK_MSG(!Input::PollListened(got), "Escape is not an answer");
    CHECK_MSG(!Input::Listening(), "it disarms");

    // Escape held when it armed is the key that opened the screen: it cancels only once pressed again.
    reset();
    frame(withKey(Key::Escape));
    Input::BeginListening();
    CHECK(!Input::PollListened(got) && Input::Listening());
    frame(RawInputState{});
    CHECK(!Input::PollListened(got) && Input::Listening());
    frame(withKey(Key::Escape));
    CHECK(!Input::PollListened(got) && !Input::Listening());

    // With keys filtered out, Escape is nobody's business.
    reset();
    ListenFilter noKeys;
    noKeys.keys = false;
    Input::BeginListening(noKeys);
    frame(withKey(Key::Escape));
    CHECK(!Input::PollListened(got) && Input::Listening());

    reset();
    Input::BeginListening();
    Input::CancelListening();
    CHECK(!Input::Listening());
    frame(withKey(Key::G));
    CHECK_MSG(!Input::PollListened(got), "a disarmed listen answers nothing");

    // Rebinding while listening wipes it: the table it was for is gone.
    Input::BeginListening();
    Input::ClearBindings();
    CHECK(!Input::Listening());

    // A replayed tick never reads the live devices: false, and still armed for the frame after.
    reset();
    Input::BeginListening();
    frame(withKey(Key::G));
    Input::BeginReplayedTick(Input::TickInput{});
    CHECK_MSG(!Input::PollListened(got), "a replay does not listen");
    Input::EndReplayedTick();
    CHECK_MSG(Input::Listening() && Input::PollListened(got) && got.a == Key::G, "and the live frame after it does");

    // A hidden run reads no live device, so it hears nothing.
    reset();
    Input::IgnoreLiveDevices(true);
    Input::BeginListening();
    frame(withKey(Key::G));
    CHECK_MSG(!Input::PollListened(got), "with the devices ignored the snapshot is the away state");
    Input::IgnoreLiveDevices(false);
    reset();
}

static void testConflictsNameEveryOtherUserOfAnInput() {
    reset();
    Input::LoadDefaultBindings();
    const auto key = [](int code) { return InputSource{InputSource::Kind::Key, code, -1, Pad::kAnyPad, 1.0f}; };
    const auto names = [](const std::vector<std::string>& list) {
        std::string out;
        for (const std::string& name : list) out += (out.empty() ? "" : ",") + name;
        return out;
    };

    CHECK_MSG(names(Input::Conflicts(key(Key::Space), "Fire")) == "Jump", "Space is Jump's");
    CHECK_MSG(Input::Conflicts(key(Key::Space), "Jump").empty(), "the action being rebound is not its own conflict");
    CHECK_MSG(names(Input::Conflicts(key(Key::D), "")) == "MoveX", "a key is found as a side of a key pair, in the axes");
    CHECK_MSG(Input::Conflicts(key(Key::Z), "").empty(), "a free key conflicts with nothing");
    CHECK_MSG(names(Input::Conflicts(InputSource{InputSource::Kind::KeyPair, Key::D, Key::Left, Pad::kAnyPad, 1.0f}, "")) == "MoveX,LookX",
              "a pair is found by either side, once per name");
    CHECK_MSG(names(Input::Conflicts(InputSource{InputSource::Kind::MouseButton, MouseButton::Left, -1, Pad::kAnyPad, 1.0f}, "")) == "Fire", "a mouse button");
    CHECK_MSG(names(Input::Conflicts(InputSource{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, 0.5f}, "")) == "MoveX", "a pad axis, in either direction");
    CHECK_MSG(Input::Conflicts(InputSource{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, -0.5f}, "MoveX").empty(), "except the name asked about");

    // Slots: a binding on slot 1 does not conflict with one on slot 0, and a slotless one conflicts with both.
    Input::BindActionPadButton("P1Jump", Pad::A, 0);
    Input::BindActionPadButton("P2Jump", Pad::A, 1);
    const InputSource a1{InputSource::Kind::PadButton, Pad::A, -1, 1, 1.0f};
    CHECK_MSG(names(Input::Conflicts(a1, "")) == "Jump,P2Jump", "slot 1's A is the slotless Jump's and P2Jump's, not P1Jump's: " + names(Input::Conflicts(a1, "")));
    const InputSource aAny{InputSource::Kind::PadButton, Pad::A, -1, Pad::kAnyPad, 1.0f};
    CHECK_MSG(names(Input::Conflicts(aAny, "")) == "Jump,P1Jump,P2Jump", "a slotless A is everyone's");

    // A d-pad pair on an axis is found by its buttons.
    Input::BindAxisPadButtons("Dpad", Pad::DpadRight, Pad::DpadLeft);
    CHECK(names(Input::Conflicts(InputSource{InputSource::Kind::PadButton, Pad::DpadLeft, -1, Pad::kAnyPad, 1.0f}, "")) == "Dpad");

    // A name that is both an action and an axis is listed once; a source with nothing in it conflicts with nothing.
    Input::BindActionKey("Dual", Key::U);
    Input::BindAxisKeys("Dual", Key::U, Key::I);
    CHECK(names(Input::Conflicts(key(Key::U), "")) == "Dual");
    // A name whose two sources both share the input is still listed once.
    Input::BindActionKey("Twice", Key::Y);
    Input::BindActionKey("Twice", Key::Y);
    CHECK_MSG(names(Input::Conflicts(key(Key::Y), "")) == "Twice", "a name is listed once however many of its sources share the input: " + names(Input::Conflicts(key(Key::Y), "")));
    CHECK(Input::Conflicts(InputSource{InputSource::Kind::KeyPair, -1, -1, Pad::kAnyPad, 1.0f}, "").empty());
    reset();
}

// A deterministic pseudo-random sequence (the test's own: no <random>, whose engines differ between standard libraries).
struct Lcg {
    std::uint64_t state;
    explicit Lcg(std::uint64_t seed) : state(seed) {}
    std::uint32_t next() {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<std::uint32_t>(state >> 33);
    }
    int below(int n) { return static_cast<int>(next() % static_cast<std::uint32_t>(n)); }
};

static InputSource randomSource(Lcg& rng, bool forAxis) {
    InputSource source;
    const int pad = rng.below(6) - 1;              // -1 (any) and the four slots, and 4 once more for good measure
    source.pad = pad > 3 ? 3 : pad;
    const int choice = rng.below(forAxis ? 4 : 4);
    if (forAxis) {
        switch (choice) {
            case 0: source.kind = InputSource::Kind::KeyPair; source.a = rng.below(4) + 65; source.b = rng.below(5) == 0 ? -1 : rng.below(4) + 65; source.pad = Pad::kAnyPad; break;
            case 1: source.kind = InputSource::Kind::PadAxis; source.a = rng.below(Pad::AxisCount); source.value = 1.0f; break;
            case 2: source.kind = InputSource::Kind::PadButtonPair; source.a = rng.below(3) + Pad::DpadUp; source.b = rng.below(4) == 0 ? -1 : rng.below(3) + Pad::DpadUp; break;
            default: source.kind = InputSource::Kind::KeyPair; source.a = -1; source.b = rng.below(4) + 65; source.pad = Pad::kAnyPad; break;
        }
    } else {
        switch (choice) {
            case 0: source.kind = InputSource::Kind::Key; source.a = rng.below(4) + 65; source.pad = Pad::kAnyPad; break;
            case 1: source.kind = InputSource::Kind::MouseButton; source.a = rng.below(MouseButton::Count); source.pad = Pad::kAnyPad; break;
            case 2: source.kind = InputSource::Kind::PadButton; source.a = rng.below(5); break;
            default: source.kind = InputSource::Kind::PadAxis; source.a = rng.below(Pad::AxisCount); source.value = 0.5f; break;
        }
    }
    return source;
}

static void testTheConflictIndexAnswersLikeTheMapDoes() {
    Lcg rng(0x5eed12ULL);
    long questions = 0;
    long nonEmpty = 0;
    for (int round = 0; round < 80; ++round) {
        InputMap map;
        const int actions = rng.below(9);
        const int axes = rng.below(7);
        for (int i = 0; i < actions; ++i) {
            InputBinding binding;
            binding.name = "N" + std::to_string(rng.below(7));       // names collide inside a list on purpose, and across the two lists
            const int count = rng.below(6);
            for (int s = 0; s < count; ++s) binding.sources.push_back(randomSource(rng, false));
            map.actions.push_back(std::move(binding));
        }
        for (int i = 0; i < axes; ++i) {
            InputBinding binding;
            binding.name = "N" + std::to_string(rng.below(7));
            const int count = rng.below(6);
            for (int s = 0; s < count; ++s) binding.sources.push_back(randomSource(rng, true));
            map.axes.push_back(std::move(binding));
        }
        const ConflictIndex index(map);
        std::vector<InputSource> asked;
        for (const InputBinding& b : map.actions) asked.insert(asked.end(), b.sources.begin(), b.sources.end());
        for (const InputBinding& b : map.axes) asked.insert(asked.end(), b.sources.begin(), b.sources.end());
        for (int i = 0; i < 12; ++i) asked.push_back(randomSource(rng, rng.below(2) == 0));
        for (const InputSource& source : asked) {
            for (int except = 0; except < 3; ++except) {
                const std::string name = except == 0 ? "" : except == 1 ? "N" + std::to_string(rng.below(7)) : "Nobody";
                const std::vector<std::string> expected = map.Conflicts(source, name);
                const std::vector<std::string> got = index.Of(source, name);
                ++questions;
                nonEmpty += expected.empty() ? 0 : 1;
                if (got != expected) {
                    CHECK_MSG(false, "round " + std::to_string(round) + ": the index and the map disagree on " + DescribeInputSource(source, false) + " except '" + name + "'");
                    return;
                }
            }
        }
    }
    CHECK_MSG(questions > 5000 && nonEmpty > 1000, "the differential asked enough questions, and enough of them had an answer: " + std::to_string(questions) + ", " + std::to_string(nonEmpty));

    // By hand: the order is actions first and then axes, a name once, the asking name never, a slot overlaps itself and "any" and nothing else.
    InputMap map;
    map.actions.push_back({"A", {InputSource{InputSource::Kind::PadButton, Pad::A, -1, 0, 1.0f}}});
    map.actions.push_back({"B", {InputSource{InputSource::Kind::PadButton, Pad::A, -1, 1, 1.0f}, keySource(Key::Space)}});
    map.actions.push_back({"C", {InputSource{InputSource::Kind::PadButton, Pad::A, -1, Pad::kAnyPad, 1.0f}}});
    map.axes.push_back({"X", {InputSource{InputSource::Kind::PadButtonPair, Pad::A, Pad::B, 0, 1.0f}}});
    map.axes.push_back({"A", {InputSource{InputSource::Kind::KeyPair, Key::Space, -1, Pad::kAnyPad, 1.0f}}});
    const ConflictIndex index(map);
    const InputSource onZero{InputSource::Kind::PadButton, Pad::A, -1, 0, 1.0f};
    CHECK_MSG((index.Of(onZero, "") == std::vector<std::string>{"A", "C", "X"}), "pad 0's A: A, the slotless C, and the d-pad pair X (A once though two lists have it), in map order");
    CHECK_MSG((index.Of(onZero, "A") == std::vector<std::string>{"C", "X"}), "the asking name is left out of both lists");
    CHECK_MSG((index.Of(InputSource{InputSource::Kind::PadButton, Pad::A, -1, 1, 1.0f}, "") == std::vector<std::string>{"B", "C"}), "pad 1's A: B and the slotless C");
    CHECK_MSG((index.Of(keySource(Key::Space), "") == std::vector<std::string>{"B", "A"}), "Space: B, then the axis A");
    CHECK_MSG(index.Of(InputSource{InputSource::Kind::KeyPair, -1, -1, Pad::kAnyPad, 1.0f}, "").empty(), "a source of no input conflicts with nothing");
    CHECK_MSG(ConflictIndex(InputMap{}).Of(keySource(Key::A), "").empty(), "an empty map has no conflict");
}

static void testDiffAgainstAndOverlayAreInversesOverTheNamesTheBaseHas() {
    InputMap base;
    std::string error;
    CHECK(InputMap::Parse(kSampleMap, base, error));
    CHECK(base.DiffAgainst(base).IsEmpty());
    CHECK_MSG(InputMap{}.IsEmpty() && !base.IsEmpty(), "IsEmpty is no bindings and the default sticks");
    CHECK_MSG(base.Overlay(InputMap{}) == base, "no changes is the base");

    InputMap changed = base;
    changed.actions[0].sources.push_back(InputSource{InputSource::Kind::Key, Key::Q, -1, Pad::kAnyPad, 1.0f});   // Jump
    changed.actions.push_back({"Added", {InputSource{InputSource::Kind::Key, Key::Z, -1, Pad::kAnyPad, 1.0f}}});
    changed.sticks[0].deadzone = 0.4f;

    const InputMap diff = changed.DiffAgainst(base);
    CHECK_EQ(static_cast<int>(diff.actions.size()), 2);
    if (diff.actions.size() == 2) CHECK_MSG(diff.actions[0].name == "Jump" && diff.actions[1].name == "Added", "only the names that changed or are new, whole");
    CHECK_MSG(diff.axes.empty(), "an axis nobody touched is not in it");
    CHECK_MSG(diff.sticks[0].deadzone == 0.4f && diff.sticks[1] .deadzone == StickProcessing{}.deadzone, "the stick that changed, and the other at the default");
    CHECK_MSG(base.Overlay(diff) == changed, "Overlay(base, Diff(x)) is x");

    // Axes go the same way: a changed one whole, a new one at the end.
    InputMap axisChanged = base;
    axisChanged.axes[0].sources.pop_back();
    axisChanged.axes.push_back({"NewAxis", {InputSource{InputSource::Kind::KeyPair, Key::J, Key::L, Pad::kAnyPad, 1.0f}}});
    const InputMap axisDiff = axisChanged.DiffAgainst(base);
    CHECK_MSG(axisDiff.actions.empty() && axisDiff.axes.size() == 2 && axisDiff.axes[0].name == "MoveX" && axisDiff.axes[1].name == "NewAxis", "the axes that changed or are new, and no action");
    CHECK_MSG(base.Overlay(axisDiff) == axisChanged, "and Overlay puts them back");

    // Whole replacement: a name overlaid is replaced, not merged.
    InputMap emptied = base;
    emptied.actions[0].sources.clear();
    CHECK_MSG(base.Overlay(emptied.DiffAgainst(base)).actions[0].sources.empty(), "a name's sources are replaced whole, an empty list included");

    // A name the base has and the changes lack stays; a name only the changes have is added at the end.
    InputMap extra;
    extra.actions.push_back({"Brand", {}});
    const InputMap overlaid = base.Overlay(extra);
    CHECK(overlaid.actions.size() == base.actions.size() + 1 && overlaid.actions.back().name == "Brand");
    CHECK(overlaid.actions[0] == base.actions[0]);

    // Through the file: a diff survives Serialize and Parse.
    InputMap reread;
    CHECK(InputMap::Parse(InputMap::Serialize(diff), reread, error));
    CHECK_MSG(reread == diff, "the diff is a map like any other: " + error);
}

static bool sameStick(const StickProcessing& a, const StickProcessing& b) {
    return a.shape == b.shape && a.deadzone == b.deadzone && a.saturation == b.saturation && a.exponent == b.exponent;
}

static void testEachFieldOfAStickIsSeenByDiffAgainstAndOverlay() {
    // A stick differs from the base in ANY of its four fields, and the player's file carries it; each is tried alone, on each stick.
    const std::function<void(StickProcessing&)> edits[] = {
        [](StickProcessing& s) { s.shape = StickProcessing::Shape::Radial; },
        [](StickProcessing& s) { s.deadzone = 0.4f; },
        [](StickProcessing& s) { s.saturation = 0.9f; },
        [](StickProcessing& s) { s.exponent = 2.0f; },
    };
    for (int field = 0; field < 4; ++field) {
        for (int i = 0; i < 2; ++i) {
            const InputMap base;
            InputMap changed;
            edits[field](changed.sticks[i]);
            const std::string what = "field " + std::to_string(field) + " of stick " + std::to_string(i);
            const InputMap diff = changed.DiffAgainst(base);
            CHECK_MSG(sameStick(diff.sticks[i], changed.sticks[i]) && !diff.IsEmpty(), "the diff carries " + what);
            CHECK_MSG(sameStick(diff.sticks[1 - i], StickProcessing{}), "and nothing of the other stick, " + what);
            CHECK_MSG(base.Overlay(diff) == changed, "overlay puts back " + what);

            // Against a base that already moved the stick: the field that differs from THE BASE is what counts, not what differs from the default.
            InputMap moved = changed;
            moved.sticks[i].deadzone = 0.3f;
            moved.sticks[i].exponent = 3.0f;
            InputMap again = moved;
            edits[field](again.sticks[i]);
            const bool same = sameStick(again.sticks[i], moved.sticks[i]);
            CHECK_MSG(again.DiffAgainst(moved).IsEmpty() == same, "the diff against a moved base is empty exactly when the stick is the same: " + what);
        }
    }
}

static void testARemovedNameLeavesNoEdgeInThePendingSetsOrTheTicksLatches() {
    InputMap other;
    other.actions.push_back({"Other", {InputSource{InputSource::Kind::Key, Key::N, -1, Pad::kAnyPad, 1.0f}}});
    InputMap back;
    back.actions.push_back({"Old", {InputSource{InputSource::Kind::Key, Key::Z, -1, Pad::kAnyPad, 1.0f}}});
    RawInputState z{};
    z.keys[Key::Z] = true;

    // A press and a release of a name that has been seen before (a name first seen held makes no press), pending for the next tick.
    const auto pressAndRelease = [&] {
        reset();
        Input::BindActionKey("Old", Key::Z);
        frame(RawInputState{});
        frame(z);
        frame(RawInputState{});
    };

    // The control: nothing in between, and the next tick is handed both.
    pressAndRelease();
    Input::BeginTickInput();
    CHECK_MSG(Input::TickWasPressed("Old") && Input::TickWasReleased("Old"), "control: the tick is handed the press and the release");

    // Pending: an edge a tick has not taken yet goes with the name, and the next tick is not handed it.
    pressAndRelease();
    CHECK(Input::ApplyMap(other));
    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasPressed("Old"), "the pending press of a removed name is not handed to the next tick");
    CHECK_MSG(!Input::TickWasReleased("Old"), "nor its pending release");

    // Latched: a tick that already began is not left with a name the swap removed.
    pressAndRelease();
    Input::BeginTickInput();
    CHECK(Input::TickWasPressed("Old") && Input::TickWasReleased("Old"));
    CHECK(Input::ApplyMap(other));
    CHECK_MSG(!Input::TickWasPressed("Old"), "a removed name's press is not in the tick's latch");
    CHECK_MSG(!Input::TickWasReleased("Old"), "a removed name's release is not in the tick's latch");

    // A name that comes back later does not report the press from before.
    CHECK(Input::ApplyMap(back));
    CHECK_MSG(!Input::TickWasPressed("Old") && !Input::TickWasReleased("Old") && !Input::WasPressed("Old"), "and a name that returns starts clean");

    // Nor does it report the RELEASE of a key that was down when the name went: its last frame's state goes with it, so the first frame after it returns has no "before" to
    // compare with (a name seen first makes no edge).
    reset();
    Input::BindActionKey("Old", Key::Z);
    frame(z);
    frame(z);                                  // held for two frames: the last frame's state is "down"
    CHECK(Input::ApplyMap(other));
    CHECK_MSG(!Input::WasReleased("Old") && !Input::WasPressed("Old") && !Input::IsDown("Old"), "a name that is gone answers no edge before the next frame either (its last frame's state went with it)");
    frame(RawInputState{});                    // let go while the name is not there
    CHECK(Input::ApplyMap(back));
    frame(RawInputState{});
    CHECK_MSG(!Input::WasReleased("Old") && !Input::WasPressed("Old") && !Input::IsDown("Old"), "a returning name makes no release for a key let go while it was away");
    reset();
}

static void testTheControlsFileHasNoPlaceWhenTheGameHasNoUsableName() {
    // SUPERSONIC_USER_DATA moves every player folder (S20), so a developer's own would answer for the platform's root below.
    ::test::ScopedUnsetEnv ambient("SUPERSONIC_USER_DATA");
    // A title with nothing usable in it has no user-data folder, and "no place" is the empty path: a file called controls.inputmap in whatever folder the game was
    // started from is the answer this must never give.
    CHECK_MSG(ControlOverridesPath("").empty(), "no title, no place");
    CHECK_MSG(ControlOverridesPath(" .. ").empty(), "a title of dots and spaces is no title");
#if defined(__linux__) && !defined(__ANDROID__)
    // Where the folder is (XDG_DATA_HOME, when absolute, else under HOME), through a scratch one so that a run leaves nothing in the user's own data.
    const char* old = std::getenv("XDG_DATA_HOME");
    const std::string saved = old ? old : "";
    const std::filesystem::path base = scratchFolder("userdata");
    setenv("XDG_DATA_HOME", base.string().c_str(), 1);
    const std::string path = ControlOverridesPath("S12 Controls Test");
    if (old) setenv("XDG_DATA_HOME", saved.c_str(), 1);
    else unsetenv("XDG_DATA_HOME");
    CHECK_MSG(std::filesystem::path(path) == base / "S12 Controls Test" / "controls.inputmap", path);
#endif
}

static void testTheOverridesFileIsTheDifferenceFromTheAuthoredMapAndIsOptIn() {
    const std::filesystem::path folder = scratchFolder("overrides");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "user" / "controls.inputmap").string();
    std::string error;
    InputMap authored;
    CHECK(InputMap::Parse(kSampleMap, authored, error));
    CHECK(InputMap::Save(authored, authoredPath, error));

    // Nothing to find yet: the authored map as it is.
    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "Test Game", overridesPath));
    CHECK(Input::CurrentMap() == authored);
    CHECK(AuthoredInputMap() == authored);

    // The player rebinds Jump and the left stick; SaveControlOverrides writes only that.
    InputMap player = Input::CurrentMap();
    player.actions[0].sources.clear();
    player.actions[0].sources.push_back(InputSource{InputSource::Kind::Key, Key::Q, -1, Pad::kAnyPad, 1.0f});
    player.sticks[0].deadzone = 0.35f;
    CHECK(Input::ApplyMap(player));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    InputMap onDisk;
    CHECK_MSG(InputMap::Load(overridesPath, onDisk, error), error);
    CHECK_MSG(onDisk == player.DiffAgainst(authored) && onDisk.actions.size() == 1 && onDisk.axes.empty(), "the file holds the difference, not the whole map");

    // The next start: the authored map, then the player's changes over it.
    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "Test Game", overridesPath));
    CHECK_MSG(Input::CurrentMap() == player, "the player's controls come back");
    CHECK_MSG(AuthoredInputMap() == authored, "and the authored map is still what a difference is taken from");

    // A corrupt file is logged and ignored WHOLE: the authored map, not half of anything.
    {
        std::ofstream broken(overridesPath, std::ios::binary);
        broken << "{ \"Version\": 1, \"Actions\": [ { \"Name\": \"Jump\", \"Sources\": [ { \"Type\": \"Key\", \"Key\": \"Spcae\" } ] } ] }";
    }
    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "Test Game", overridesPath));
    CHECK_MSG(Input::CurrentMap() == authored, "a refused overrides file changes nothing");

    // Not opt-in unless the manifest names a map: a game with none reads no controls file, whatever is on disk.
    CHECK(InputMap::Save(player.DiffAgainst(authored), overridesPath, error));
    Input::LoadDefaultBindings();
    const InputMap defaults = Input::CurrentMap();
    CHECK(!ApplyStartupInputMap("", true, "Test Game", overridesPath));
    CHECK_MSG(Input::CurrentMap() == defaults, "no map named, no controls file read");
    CHECK_MSG(AuthoredInputMap().IsEmpty(), "and no authored map is kept");
    error.clear();
    CHECK_MSG(!SaveControlOverrides(overridesPath, error) && contains(error, "no authored map"), "so there is nothing for a save to differ from, and it says so: " + error);
    error.clear();
    CHECK_MSG(!ResetControlOverrides(overridesPath, error) && contains(error, "no authored map"), "nor for a reset to put back: " + error);

    // Putting the controls back removes the file and applies the authored map.
    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "Test Game", overridesPath));
    CHECK(Input::CurrentMap() == player);
    error.clear();
    CHECK_MSG(!SaveControlOverrides("", error) && contains(error, "nowhere to save"), "with an authored map and no place to write, a save says so: " + error);
    CHECK_MSG(ResetControlOverrides(overridesPath, error), error);
    CHECK(Input::CurrentMap() == authored);
    CHECK_MSG(!std::filesystem::exists(overridesPath), "the player's file is gone");

    // Saving when nothing differs removes a stale file too.
    CHECK(InputMap::Save(player.DiffAgainst(authored), overridesPath, error));
    CHECK(SaveControlOverrides(overridesPath, error));
    CHECK_MSG(!std::filesystem::exists(overridesPath), "no difference, no file");

    // A reset during a replay is refused and changes nothing.
    Input::BeginReplayedTick(Input::TickInput{});
    error.clear();
    CHECK_MSG(!ResetControlOverrides(overridesPath, error) && contains(error, "replay"), "a reset during a replay says why: " + error);
    Input::EndReplayedTick();

    // Save will not write what would not read back.
    InputMap huge;
    for (std::size_t i = 0; i <= InputMap::kMaxBindings; ++i) huge.actions.push_back({"A" + std::to_string(i), {}});
    const std::string hugePath = (folder / "huge.inputmap").string();
    CHECK_MSG(!InputMap::Save(huge, hugePath, error) && contains(error, "read back") && !std::filesystem::exists(hugePath),
              "a map past the limits is refused at Save, and no file is left: " + error);

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

// ---- What the game's code binds is not the player's (S12 review) ----------------------------------------------------------

static std::size_t sourcesOf(const InputMap& map, bool axes, const std::string& name) {
    for (const InputBinding& binding : axes ? map.axes : map.actions) {
        if (binding.name == name) return binding.sources.size();
    }
    return 0;
}

static void testTheCodeBoundMapPutsEachSourceUnderTheNameItWasBoundTo() {
    reset();
    Input::BindActionKey("Jump", Key::F1);
    Input::BindActionKey("DebugMenu", Key::F9);
    Input::BindActionMouseButton("DebugMenu", MouseButton::Right);
    Input::BindAxisKeys("MoveX", Key::Right, Key::Left);
    Input::BindAxisPad("MoveY", Pad::LeftY, -1.0f);
    const InputMap code = Input::CodeBoundMap();
    CHECK_EQ(static_cast<int>(code.actions.size()), 2);
    CHECK_EQ(static_cast<int>(code.axes.size()), 2);
    CHECK_EQ(static_cast<int>(sourcesOf(code, false, "Jump")), 1);
    CHECK_EQ(static_cast<int>(sourcesOf(code, false, "DebugMenu")), 2);
    CHECK_EQ(static_cast<int>(sourcesOf(code, true, "MoveX")), 1);
    CHECK_EQ(static_cast<int>(sourcesOf(code, true, "MoveY")), 1);
    for (const InputBinding& binding : code.actions) {
        if (binding.name == "Jump") CHECK_MSG(binding.sources[0] == keySource(Key::F1), "Jump has F1 and nothing of DebugMenu's");
    }
    // An action and an axis of one name are two lists: what was bound to the one is not in the other.
    Input::BindActionKey("Same", Key::Z);
    Input::BindAxisKeys("Same", Key::X, Key::C);
    const InputMap both = Input::CodeBoundMap();
    CHECK_EQ(static_cast<int>(sourcesOf(both, false, "Same")), 1);
    CHECK_EQ(static_cast<int>(sourcesOf(both, true, "Same")), 1);
    reset();
}

static void testABindCallThatIsMadeTwiceIsOneSource() {
    reset();
    // The sum of the key pairs of an axis is clamped, so a pair bound three times and another that points the other way
    // used to read +1 where one of each reads 0: a call made twice is not a call made once, unless the table says so.
    for (int i = 0; i < 3; ++i) Input::BindAxisKeys("X", Key::D, Key::A);
    Input::BindAxisKeys("X", Key::Right, Key::Left);
    Input::BindAxisPad("X", Pad::LeftX, 1.0f);
    Input::BindAxisPad("X", Pad::LeftX, 1.0f);
    Input::BindAxisPad("X", Pad::LeftX, -1.0f);
    Input::BindAxisPadButtons("X", Pad::DpadRight, Pad::DpadLeft);
    Input::BindAxisPadButtons("X", Pad::DpadRight, Pad::DpadLeft);
    Input::BindAxisPadButtons("X", Pad::DpadRight, Pad::DpadLeft, 1);
    for (int i = 0; i < 2; ++i) {
        Input::BindActionKey("Jump", Key::Space);
        Input::BindActionMouseButton("Jump", MouseButton::Left);
        Input::BindActionPadButton("Jump", Pad::A);
        Input::BindActionPadAxis("Jump", Pad::RightTrigger, 0.5f);
        Input::BindActionPadAxis("Jump", Pad::RightTrigger, 0.0f);   // 0 is the default, 0.5: the same source
    }
    Input::BindActionPadAxis("Jump", Pad::RightTrigger, 0.75f);
    Input::BindActionPadButton("Jump", Pad::A, 2);
    const InputMap map = Input::CurrentMap();
    CHECK_EQ(static_cast<int>(sourcesOf(map, true, "X")), 6);   // two key pairs, two scales of LeftX, a d-pad on any pad and one on pad 2
    CHECK_EQ(static_cast<int>(sourcesOf(map, false, "Jump")), 6);

    // D and Left held: +1 and -1, the way one of each reads. Three D/A pairs used to add up to +2 before the clamp.
    RawInputState held = withKey(Key::D);
    held.keys[Key::Left] = true;
    frame(held);
    CHECK_MSG(sameBits(Input::GetAxis("X"), 0.0f), "D and Left cancel, however many times the pair was bound");
    reset();
}

// One run of a game that follows the documented pattern: the defaults, the authored map with the player's file over it,
// and then the game's own Bind* calls, which add on top.
static void startTheGame(const std::string& authoredPath, const std::string& overridesPath) {
    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "Test Game", overridesPath));
    Input::BindActionKey("Jump", Key::F1);                   // an extra jump key the game always adds
    Input::BindAxisKeys("MoveX", Key::Right, Key::Left);     // arrows on an axis the map gives WASD
    Input::BindAxisPad("MoveX", Pad::RightX, 1.0f);
    Input::BindActionKey("DebugMenu", Key::F9);              // a name no map has
}

static void testWhatTheCodeBindsIsNotSavedAsThePlayersAndDoesNotGrow() {
    const std::filesystem::path folder = scratchFolder("codebound");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "user" / "controls.inputmap").string();
    std::string error;
    InputMap authored;
    CHECK(InputMap::Parse(kSampleMap, authored, error));
    CHECK(InputMap::Save(authored, authoredPath, error));

    // A run in which the player changes nothing leaves no file, though the code added a source to three names.
    startTheGame(authoredPath, overridesPath);
    const std::size_t jump = sourcesOf(Input::CurrentMap(), false, "Jump");
    const std::size_t move = sourcesOf(Input::CurrentMap(), true, "MoveX");
    CHECK_EQ(static_cast<int>(jump), 5);
    CHECK_EQ(static_cast<int>(move), 5);
    CHECK_EQ(static_cast<int>(sourcesOf(Input::CurrentMap(), false, "DebugMenu")), 1);
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    CHECK_MSG(!std::filesystem::exists(overridesPath), "a save with no change of the player's writes no file: what the code binds is not a change");

    // Then the player rebinds Back, and every later run saves again (a controls screen saves when it closes, and some games on every exit).
    InputMap player = Input::CurrentMap();
    for (InputBinding& binding : player.actions) {
        if (binding.name == "Back") binding.sources = {keySource(Key::X)};
    }
    CHECK(Input::ApplyMap(player));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    InputMap onDisk;
    CHECK_MSG(InputMap::Load(overridesPath, onDisk, error), error);
    CHECK_MSG(onDisk.actions.size() == 1 && onDisk.actions[0].name == "Back" && onDisk.axes.empty(),
              "the file holds Back and nothing the code added");
    const std::string firstFile = readFile(overridesPath);

    for (int session = 1; session <= 36; ++session) {
        startTheGame(authoredPath, overridesPath);
        const InputMap live = Input::CurrentMap();
        CHECK_MSG(sourcesOf(live, false, "Jump") == jump && sourcesOf(live, true, "MoveX") == move &&
                      sourcesOf(live, false, "DebugMenu") == 1 && sourcesOf(live, false, "Back") == 1,
                  "session " + std::to_string(session) + ": the counts are what they were at the first run");
        CHECK_MSG(SaveControlOverrides(overridesPath, error), "session " + std::to_string(session) + ": " + error);
        if (readFile(overridesPath) != firstFile) {
            CHECK_MSG(false, "session " + std::to_string(session) + ": the file is not what the first save wrote");
            break;
        }
    }
    CHECK_MSG(sourcesOf(Input::CurrentMap(), false, "Jump") == jump, "no growth over 36 runs");

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static void testThePlayerEditsABindingTheCodeAddedTo() {
    const std::filesystem::path folder = scratchFolder("codebound-edit");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "user" / "controls.inputmap").string();
    std::string error;
    InputMap authored;
    CHECK(InputMap::Parse(kSampleMap, authored, error));
    CHECK(InputMap::Save(authored, authoredPath, error));

    startTheGame(authoredPath, overridesPath);
    // The player takes Space off Jump and gives it Q; the F1 the code added is still in the live list, and goes through the edit as it is.
    InputMap player = Input::CurrentMap();
    for (InputBinding& binding : player.actions) {
        if (binding.name != "Jump") continue;
        std::vector<InputSource> kept;
        for (const InputSource& source : binding.sources) {
            if (!(source.kind == InputSource::Kind::Key && source.a == Key::Space)) kept.push_back(source);
        }
        kept.push_back(keySource(Key::Q));
        binding.sources = kept;
    }
    // ...and a name of the code's own gets a second key from the player.
    for (InputBinding& binding : player.actions) {
        if (binding.name == "DebugMenu") binding.sources.push_back(keySource(Key::F10));
    }
    CHECK(Input::ApplyMap(player));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    InputMap onDisk;
    CHECK_MSG(InputMap::Load(overridesPath, onDisk, error), error);
    const auto find = [&](const std::string& name) -> const InputBinding* {
        for (const InputBinding& binding : onDisk.actions) {
            if (binding.name == name) return &binding;
        }
        return nullptr;
    };
    const InputBinding* jump = find("Jump");
    CHECK_MSG(jump && jump->sources.size() == 4 && jump->sources.back() == keySource(Key::Q), "Jump in the file is the player's four, F1 not among them");
    bool f1 = false;
    if (jump) {
        for (const InputSource& source : jump->sources) f1 = f1 || source == keySource(Key::F1);
    }
    CHECK_MSG(!f1, "the code's F1 is not written as the player's");
    const InputBinding* debug = find("DebugMenu");
    CHECK_MSG(debug && debug->sources.size() == 1 && debug->sources[0] == keySource(Key::F10), "a name only the code has: the player's key alone");

    // The next run has the code's source again, after the player's.
    startTheGame(authoredPath, overridesPath);
    const InputMap live = Input::CurrentMap();
    for (const InputBinding& binding : live.actions) {
        if (binding.name == "Jump") {
            CHECK_MSG(binding.sources.size() == 5 && binding.sources[3] == keySource(Key::Q) && binding.sources[4] == keySource(Key::F1),
                      "the player's sources, then the code's");
        }
        if (binding.name == "DebugMenu") {
            CHECK_MSG(binding.sources.size() == 2 && binding.sources[0] == keySource(Key::F10) && binding.sources[1] == keySource(Key::F9),
                      "DebugMenu: the player's F10, then the code's F9");
        }
    }

    // A player who empties a name the authored map has, and the code bound a source to, saves the empty list for the part that is the map's.
    InputMap emptied = Input::CurrentMap();
    for (InputBinding& binding : emptied.actions) {
        if (binding.name == "Back") binding.sources.clear();
    }
    CHECK(Input::ApplyMap(emptied));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    InputMap again;
    CHECK_MSG(InputMap::Load(overridesPath, again, error), error);
    bool backEmpty = false;
    for (const InputBinding& binding : again.actions) {
        if (binding.name == "Back" && binding.sources.empty()) backEmpty = true;
    }
    CHECK_MSG(backEmpty, "a deliberate unbinding of an authored name is still a change");

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static void testResetPutsTheMapBackAndKeepsWhatTheCodeBound() {
    const std::filesystem::path folder = scratchFolder("codebound-reset");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "user" / "controls.inputmap").string();
    std::string error;
    InputMap authored;
    CHECK(InputMap::Parse(kSampleMap, authored, error));
    CHECK(InputMap::Save(authored, authoredPath, error));

    startTheGame(authoredPath, overridesPath);
    const InputMap beforeAnything = Input::CurrentMap();
    InputMap player = Input::CurrentMap();
    for (InputBinding& binding : player.actions) {
        if (binding.name == "Back") binding.sources = {keySource(Key::X)};
    }
    player.sticks[0].deadzone = 0.4f;
    CHECK(Input::ApplyMap(player));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    CHECK(std::filesystem::exists(overridesPath));

    CHECK_MSG(ResetControlOverrides(overridesPath, error), error);
    CHECK_MSG(!std::filesystem::exists(overridesPath), "the player's file is gone");
    CHECK_MSG(Input::CurrentMap() == beforeAnything, "the controls are the authored map's, with the code's F1, F9 and arrows still on top");
    CHECK_MSG(sourcesOf(Input::CurrentMap(), false, "DebugMenu") == 1, "a name only the code has survives a reset");

    // And a save after a reset has nothing to write.
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    CHECK(!std::filesystem::exists(overridesPath));

    // A reset during a replay refuses and keeps what was there.
    Input::BeginReplayedTick(Input::TickInput{});
    CHECK_MSG(!Input::ApplyMapKeepingBinds(authored), "no map is applied while a tick is replayed");
    Input::EndReplayedTick();

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

// The mutation pass: a source the authored map has, that the player took off and the game's code then bound again, is in the authored map a reset
// applies. It is there once, and it is the code's once (a reset that listed it again would grow the registry by it at every reset).
static void testAResetDoesNotDoubleASourceTheAuthoredMapAlreadyHas() {
    const std::filesystem::path folder = scratchFolder("codebound-reset-twice");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "user" / "controls.inputmap").string();
    std::string error;
    InputMap authored;
    CHECK(InputMap::Parse(kSampleMap, authored, error));
    CHECK(InputMap::Save(authored, authoredPath, error));

    // The player's file took Space off Jump (it keeps one pad button on it).
    InputMap overrides;
    InputBinding jump;
    jump.name = "Jump";
    jump.sources.push_back(InputSource{InputSource::Kind::PadButton, Pad::A, -1, 0, 1.0f});
    overrides.actions.push_back(jump);
    CHECK_MSG(InputMap::Save(overrides, overridesPath, error), error);

    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "Test Game", overridesPath));
    CHECK_EQ(static_cast<int>(sourcesOf(Input::CurrentMap(), false, "Jump")), 1);
    Input::BindActionKey("Jump", Key::Space);   // the game's code binds what the player took off
    CHECK_EQ(static_cast<int>(sourcesOf(Input::CurrentMap(), false, "Jump")), 2);
    CHECK_EQ(static_cast<int>(sourcesOf(Input::CodeBoundMap(), false, "Jump")), 1);

    for (int round = 0; round < 3; ++round) {
        CHECK_MSG(ResetControlOverrides(overridesPath, error), error);
        CHECK_MSG(sourcesOf(Input::CurrentMap(), false, "Jump") == sourcesOf(authored, false, "Jump"), "Jump is the authored Jump, Space once (round " + std::to_string(round) + ")");
        CHECK_MSG(sourcesOf(Input::CodeBoundMap(), false, "Jump") == 1, "and Space is the code's once, not once more at every reset (round " + std::to_string(round) + ")");
    }

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

// The mutation pass: a name the authored map has, that the player emptied (all but what the code added), is a change of the player's and is saved empty.
static void testAnAuthoredNameThePlayerEmptiedIsSavedEmptyWhateverTheCodeAdded() {
    const std::filesystem::path folder = scratchFolder("codebound-emptied");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "user" / "controls.inputmap").string();
    std::string error;
    InputMap authored;
    CHECK(InputMap::Parse(kSampleMap, authored, error));
    CHECK(InputMap::Save(authored, authoredPath, error));

    startTheGame(authoredPath, overridesPath);          // the code added F1 to Jump
    InputMap player = Input::CurrentMap();
    for (InputBinding& binding : player.actions) {
        if (binding.name == "Jump") binding.sources = {keySource(Key::F1)};   // the player took off every authored source
    }
    CHECK(Input::ApplyMap(player));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    InputMap onDisk;
    CHECK_MSG(InputMap::Load(overridesPath, onDisk, error), error);
    bool found = false;
    for (const InputBinding& binding : onDisk.actions) {
        if (binding.name == "Jump") {
            found = true;
            CHECK_MSG(binding.sources.empty(), "Jump is saved with no source of the player's: the authored ones are gone and F1 is the code's");
        }
    }
    CHECK_MSG(found, "the emptied name is in the file, or the next start would give the player their Space back");

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static bool sameStickValues(const StickProcessing& a, const StickProcessing& b) {
    return a.shape == b.shape && a.deadzone == b.deadzone && a.saturation == b.saturation && a.exponent == b.exponent;
}

// A stick put back to the engine's default over an authored one cannot be written (the file records what differs from the default), and a save says so
// once for that stick. The mutation pass: the words of the warning were held by nothing, so a stick that differs only in its curve, or a warning for every stick,
// would have passed.
static std::size_t warningsAbout(const char* stickName) {
    std::size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.category == "InputMap" && entry.message.find(std::string("The ") + stickName + " stick was put back") != std::string::npos) ++count;
    }
    return count;
}

static void testAStickPutBackToTheDefaultOverAnAuthoredOneIsSaidOutLoud() {
    const std::filesystem::path folder = scratchFolder("codebound-warning");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "user" / "controls.inputmap").string();
    std::string error;

    // The authored left stick differs from the default only in its curve; the right one is the default.
    InputMap authored;
    authored.sticks[0].exponent = 2.0f;
    CHECK(InputMap::Save(authored, authoredPath, error));
    Input::LoadDefaultBindings();
    CHECK(ApplyStartupInputMap(authoredPath, true, "Test Game", overridesPath));
    CHECK_EQ(Input::GetStickProcessing(Stick::Left).exponent, 2.0f);

    Log::Clear();
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    CHECK_MSG(warningsAbout("left") == 0 && warningsAbout("right") == 0, "a save of the authored map as it is says nothing");

    InputMap player = Input::CurrentMap();
    player.sticks[0] = StickProcessing{};
    CHECK(Input::ApplyMap(player));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    CHECK_MSG(warningsAbout("left") == 1, "the left stick back at the default over a curved authored one cannot be written, and the save says so");
    CHECK_MSG(warningsAbout("right") == 0, "and says nothing of the right stick, which is the default over a default");
    CHECK_MSG(!std::filesystem::exists(overridesPath), "(the file cannot carry it: the authored curve returns at the next start)");

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static void testASticksTheCodeSetIsNotSavedAsThePlayers() {
    const std::filesystem::path folder = scratchFolder("codebound-sticks");
    const std::string authoredPath = (folder / "game.inputmap").string();
    const std::string overridesPath = (folder / "user" / "controls.inputmap").string();
    std::string error;
    InputMap authored;
    CHECK(InputMap::Parse(kSampleMap, authored, error));
    CHECK(InputMap::Save(authored, authoredPath, error));

    Input::LoadDefaultBindings();
    CHECK(!Input::StickSetByCode(Stick::Left) && !Input::StickSetByCode(Stick::Right));
    CHECK(ApplyStartupInputMap(authoredPath, true, "Test Game", overridesPath));
    StickProcessing mine;
    mine.deadzone = 0.33f;
    Input::SetStickProcessing(Stick::Right, mine);
    CHECK(Input::StickSetByCode(Stick::Right) && !Input::StickSetByCode(Stick::Left));
    CHECK(sameStickValues(Input::GetStickProcessing(Stick::Right), mine));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    CHECK_MSG(!std::filesystem::exists(overridesPath), "the code's own stick is no change of the player's");

    // The player changes the left stick; the right one passes through the controls screen unchanged and stays the code's.
    InputMap player = Input::CurrentMap();
    player.sticks[0].deadzone = 0.35f;
    CHECK(Input::ApplyMap(player));
    CHECK_MSG(!Input::StickSetByCode(Stick::Left), "the left stick was never the code's");
    CHECK_MSG(Input::StickSetByCode(Stick::Right), "a stick the map hands back unchanged is still the code's");
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    InputMap onDisk;
    CHECK_MSG(InputMap::Load(overridesPath, onDisk, error), error);
    CHECK_MSG(onDisk.sticks[0].deadzone == 0.35f && sameStickValues(onDisk.sticks[1], StickProcessing{}), "only the left stick is in the file");

    // A reset puts the authored sticks back and keeps the code's.
    CHECK_MSG(ResetControlOverrides(overridesPath, error), error);
    CHECK(sameStickValues(Input::GetStickProcessing(Stick::Left), authored.sticks[0]));
    CHECK_MSG(sameStickValues(Input::GetStickProcessing(Stick::Right), mine) && Input::StickSetByCode(Stick::Right), "the code's stick survives the reset");

    // The player changing the right stick takes it from the code (the player's value is saved).
    InputMap takes = Input::CurrentMap();
    takes.sticks[1].deadzone = 0.5f;
    CHECK(Input::ApplyMap(takes));
    CHECK(!Input::StickSetByCode(Stick::Right));
    CHECK_MSG(SaveControlOverrides(overridesPath, error), error);
    InputMap onDisk2;
    CHECK_MSG(InputMap::Load(overridesPath, onDisk2, error), error);
    CHECK_MSG(onDisk2.sticks[1].deadzone == 0.5f, "now the right stick is the player's and is saved");

    // A stick is the same stick only when all four of its numbers are (the mutation pass: a comparison that skipped the curve took a player's change of it for the
    // code's own stick, and the next save dropped it).
    for (int field = 0; field < 4; ++field) {
        StickProcessing coded;
        coded.deadzone = 0.3f;
        coded.saturation = 0.9f;
        coded.exponent = 2.0f;
        Input::SetStickProcessing(Stick::Right, coded);
        CHECK(Input::StickSetByCode(Stick::Right));
        InputMap same = Input::CurrentMap();
        CHECK(Input::ApplyMap(same));
        CHECK_MSG(Input::StickSetByCode(Stick::Right), "the same four numbers are still the code's");
        InputMap other = Input::CurrentMap();
        if (field == 0) other.sticks[1].shape = StickProcessing::Shape::Radial;
        if (field == 1) other.sticks[1].deadzone = 0.31f;
        if (field == 2) other.sticks[1].saturation = 0.95f;
        if (field == 3) other.sticks[1].exponent = 3.0f;
        CHECK(Input::ApplyMap(other));
        CHECK_MSG(!Input::StickSetByCode(Stick::Right), "a map that changes the " + std::string(field == 0 ? "shape" : field == 1 ? "dead zone" : field == 2 ? "saturation" : "curve") + " of the code's stick is the player's choice");
    }

    // The registry is the code's alone: ClearBindings and LoadDefaultBindings forget it.
    Input::SetStickProcessing(Stick::Left, mine);
    Input::BindActionKey("Zed", Key::Z);
    CHECK(Input::StickSetByCode(Stick::Left) && sourcesOf(Input::CodeBoundMap(), false, "Zed") == 1);
    Input::LoadDefaultBindings();
    CHECK_MSG(!Input::StickSetByCode(Stick::Left) && Input::CodeBoundMap().actions.empty() && Input::CodeBoundMap().axes.empty(),
              "the defaults are not the code's, and a new load forgets the old run");

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static void testTheCodeBoundMapIsFilteredByWhatTheNextMapKeeps() {
    reset();
    Input::BindActionKey("Jump", Key::F1);
    Input::BindActionKey("Jump", Key::F2);
    Input::BindAxisKeys("MoveX", Key::D, Key::A);
    Input::BindActionKey("Jump", Key::F1);   // already there: not a second entry
    InputMap code = Input::CodeBoundMap();
    CHECK_MSG(code.actions.size() == 1 && code.actions[0].name == "Jump" && code.actions[0].sources.size() == 2 && code.axes.size() == 1,
              "two sources of Jump, one of MoveX, in binding order");
    CHECK(sameStickValues(code.sticks[0], StickProcessing{}) && sameStickValues(code.sticks[1], StickProcessing{}));

    // A map that drops F2 and keeps F1 and the axis: F2 is gone, and it is not the code's if it comes back through a map.
    InputMap map = Input::CurrentMap();
    map.actions[0].sources.erase(map.actions[0].sources.begin() + 1);
    CHECK(Input::ApplyMap(map));
    code = Input::CodeBoundMap();
    CHECK_MSG(code.actions.size() == 1 && code.actions[0].sources.size() == 1 && code.actions[0].sources[0] == keySource(Key::F1) && code.axes.size() == 1,
              "what the map kept is still the code's");
    map.actions[0].sources.push_back(keySource(Key::F2));
    CHECK(Input::ApplyMap(map));
    code = Input::CodeBoundMap();
    CHECK_MSG(code.actions.size() == 1 && code.actions[0].sources.size() == 1, "F2 back by a map is the player's");

    // A map that drops the name altogether takes the code's source with it; ClearBindings forgets the rest.
    CHECK(Input::ApplyMap(InputMap{}));
    CHECK_MSG(Input::CodeBoundMap().actions.empty() && Input::CodeBoundMap().axes.empty(), "no name, no code-bound source");
    Input::BindActionKey("Late", Key::L);
    CHECK(Input::CodeBoundMap().actions.size() == 1);
    Input::ClearBindings();
    CHECK(Input::CodeBoundMap().actions.empty());

    // A source that is refused is not remembered, nor is one the table has from a map.
    Input::BindActionKey("Jump", 100000);
    CHECK(Input::CodeBoundMap().actions.empty());
    InputMap fromFile;
    fromFile.actions.push_back({"Jump", {keySource(Key::Space)}});
    CHECK(Input::ApplyMap(fromFile));
    Input::BindActionKey("Jump", Key::Space);
    CHECK_MSG(Input::CodeBoundMap().actions.empty() && sourcesOf(Input::CurrentMap(), false, "Jump") == 1,
              "a source the map already has is neither added again nor the code's");
    reset();
}

// ---- The editor's Input Map panel (stage D) -------------------------------------------------------------------------------

static void testDescribeReadsASourceTheWayAPersonWould() {
    const auto key = [](int code) { return InputSource{InputSource::Kind::Key, code, -1, Pad::kAnyPad, 1.0f}; };
    CHECK(DescribeInputSource(key(Key::Space), false) == "Key Space");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::MouseButton, MouseButton::Right, -1, Pad::kAnyPad, 1.0f}, false) == "Mouse Right");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::PadButton, Pad::A, -1, Pad::kAnyPad, 1.0f}, false) == "Pad A");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::PadButton, Pad::B, -1, 1, 1.0f}, false) == "Pad B (pad 2)");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::PadAxis, Pad::RightTrigger, -1, Pad::kAnyPad, 0.5f}, false) == "Pad RightTrigger at or above 0.5");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, -0.5f}, false) == "Pad LeftX at or below -0.5");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::PadAxis, Pad::LeftY, -1, 0, -1.0f}, true) == "Pad LeftY x-1 (pad 1)");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::KeyPair, Key::D, Key::A, Pad::kAnyPad, 1.0f}, true) == "Keys +D -A");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::KeyPair, Key::D, -1, Pad::kAnyPad, 1.0f}, true) == "Keys +D -none");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::PadButtonPair, Pad::DpadRight, Pad::DpadLeft, Pad::kAnyPad, 1.0f}, true) == "Pad buttons +DpadRight -DpadLeft");
    CHECK(DescribeInputSource(key(1000), false) == "Key 1000");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::PadButtonPair, -1, Pad::DpadLeft, Pad::kAnyPad, 1.0f}, true) == "Pad buttons +none -DpadLeft");
    CHECK(DescribeInputSource(InputSource{InputSource::Kind::PadButtonPair, Pad::DpadRight, -1, 2, 1.0f}, true) == "Pad buttons +DpadRight -none (pad 3)");
}

static void testAdoptingAHeardControlMakesTheKindTheListWants() {
    InputMap map;
    map.actions.push_back({"Jump", {InputSource{InputSource::Kind::Key, Key::Space, -1, Pad::kAnyPad, 1.0f}}});
    map.axes.push_back({"MoveX", {}});
    std::string why;
    const InputSource heardKey{InputSource::Kind::Key, Key::G, -1, Pad::kAnyPad, 1.0f};
    const InputSource heardMouse{InputSource::Kind::MouseButton, MouseButton::Left, -1, Pad::kAnyPad, 1.0f};
    const InputSource heardButton{InputSource::Kind::PadButton, Pad::X, -1, 1, 1.0f};
    const InputSource heardLeft{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, -0.5f};
    const InputSource heardRight{InputSource::Kind::PadAxis, Pad::LeftX, -1, Pad::kAnyPad, 0.5f};

    // An action takes every kind as heard, replacing a source or adding one.
    CHECK(AdoptListenedSource(map, false, 0, 0, SourcePart::Whole, heardMouse, why));
    CHECK(map.actions[0].sources.size() == 1 && map.actions[0].sources[0] == heardMouse);
    if (map.actions[0].sources.size() != 1) return;   // the rest indexes what the first step made
    CHECK(AdoptListenedSource(map, false, 0, -1, SourcePart::Whole, heardLeft, why));
    CHECK_MSG(map.actions[0].sources.size() == 2 && map.actions[0].sources[1] == heardLeft, "a pad axis keeps its direction as the threshold's sign");
    if (map.actions[0].sources.size() != 2) return;

    // An axis: a key is one side of a pair, and the other side completes it.
    CHECK(AdoptListenedSource(map, true, 0, -1, SourcePart::Positive, heardKey, why));
    CHECK(map.axes[0].sources.size() == 1 && map.axes[0].sources[0].kind == InputSource::Kind::KeyPair && map.axes[0].sources[0].a == Key::G && map.axes[0].sources[0].b == -1);
    const InputSource heardH{InputSource::Kind::Key, Key::H, -1, Pad::kAnyPad, 1.0f};
    CHECK(AdoptListenedSource(map, true, 0, 0, SourcePart::Negative, heardH, why));
    CHECK_MSG(map.axes[0].sources.size() == 1 && map.axes[0].sources[0].a == Key::G && map.axes[0].sources[0].b == Key::H, "the second side completes the same pair");
    if (map.axes[0].sources.size() != 1) return;

    // The way the player pushed is the way the axis reads positive; a scale already there keeps its size.
    CHECK(AdoptListenedSource(map, true, 0, -1, SourcePart::Whole, heardLeft, why));
    if (map.axes[0].sources.size() != 2) return;
    CHECK_MSG(map.axes[0].sources[1].kind == InputSource::Kind::PadAxis && map.axes[0].sources[1].value == -1.0f, "pushed left reads positive with a scale of -1");
    map.axes[0].sources[1].value = 2.5f;
    CHECK(AdoptListenedSource(map, true, 0, 1, SourcePart::Whole, heardLeft, why));
    CHECK_MSG(map.axes[0].sources[1].value == -2.5f, "the size of an existing scale is kept, the direction is the new push's");
    CHECK(AdoptListenedSource(map, true, 0, 1, SourcePart::Whole, heardRight, why));
    CHECK(map.axes[0].sources[1].value == 2.5f);

    // A pad button is one side of a d-pad pair, on the slot it was heard on.
    CHECK(AdoptListenedSource(map, true, 0, -1, SourcePart::Positive, heardButton, why));
    if (map.axes[0].sources.size() != 3) return;
    CHECK(map.axes[0].sources[2].kind == InputSource::Kind::PadButtonPair && map.axes[0].sources[2].a == Pad::X && map.axes[0].sources[2].pad == 1);

    // Refusals say why, in words that name the cause, and change nothing.
    const InputMap before = map;
    const auto refused = [&](bool isAxis, std::size_t binding, int index, SourcePart part, const InputSource& heard, const char* phrase, const char* label) {
        why.clear();
        const bool taken = AdoptListenedSource(map, isAxis, binding, index, part, heard, why);
        CHECK_MSG(!taken && contains(why, phrase), std::string(label) + ": '" + why + "'");
    };
    refused(true, 0, -1, SourcePart::Whole, heardMouse, "not a mouse button", "an axis has no use for a mouse button");
    refused(true, 0, -1, SourcePart::Whole, heardKey, "choose the positive or the negative side", "a key on an axis is one side of a pair");
    refused(true, 0, -1, SourcePart::Whole, heardButton, "choose the positive or the negative side", "and so is a pad button");
    refused(true, 0, 1, SourcePart::Positive, heardKey, "not a pair of keys", "a pad axis is not a pair of keys");
    refused(true, 0, 0, SourcePart::Positive, heardButton, "not a pair of pad buttons", "a pair of keys is not a pair of pad buttons");
    refused(true, 0, 0, SourcePart::Whole, heardLeft, "not a pad axis", "a pair of keys is not a pad axis");
    refused(true, 7, -1, SourcePart::Whole, heardLeft, "binding does not exist", "a binding that is not there");
    refused(false, 0, 9, SourcePart::Whole, heardKey, "source does not exist", "a source that is not there");
    refused(false, 0, static_cast<int>(map.actions[0].sources.size()), SourcePart::Whole, heardKey, "source does not exist", "the index one past the last source (adding is -1)");
    refused(false, 0, -1, SourcePart::Whole, InputSource{InputSource::Kind::KeyPair, Key::A, Key::B, Pad::kAnyPad, 1.0f}, "an action listens to", "an action has no use for a pair");
    CHECK_MSG(map == before, "none of them touched the map");
}

static void testThePanelKeepsItsOwnCopyUntilSaved() {
    const std::filesystem::path folder = scratchFolder("panel");
    const std::string path = (folder / "pad.inputmap").string();
    std::string error;
    InputMap map;
    CHECK(InputMap::Parse(kSampleMap, map, error));
    CHECK(InputMap::Save(map, path, error));

    InputMapPanel panel;
    CHECK(!panel.IsOpen());
    CHECK_MSG(!panel.Open((folder / "missing.inputmap").string(), error) && !error.empty() && !panel.IsOpen(), "a file that is not there does not open");
    error.clear();
    CHECK_MSG(!panel.Save(error) && contains(error, "no file is open"), "there is nothing to save before a file is open");
    CHECK_MSG(panel.Open(path, error), error);
    CHECK(panel.IsOpen() && panel.Path() == path && !panel.Dirty() && panel.Working() == map);

    // A refused file leaves the copy that was open.
    {
        std::ofstream broken((folder / "bad.inputmap").string(), std::ios::binary);
        broken << sampleWith("\"Key\": \"Space\"", "\"Key\": \"Spcae\"");
    }
    CHECK(!panel.Open((folder / "bad.inputmap").string(), error) && contains(error, "Spcae"));
    CHECK(panel.Path() == path && panel.Working() == map);

    // Editing is the panel's own: the running bindings do not move until Apply.
    Input::LoadDefaultBindings();
    const InputMap running = Input::CurrentMap();
    panel.Working().actions[0].sources.clear();
    panel.MarkDirty();
    CHECK(panel.Dirty() && Input::CurrentMap() == running);
    CHECK(panel.ApplyToRunning(error));
    CHECK_MSG(Input::CurrentMap() == panel.Working(), "Apply makes the copy the live bindings");
    Input::BeginReplayedTick(Input::TickInput{});
    error.clear();
    CHECK_MSG(!panel.ApplyToRunning(error) && contains(error, "replay"), "and is refused while a replay runs, and says why");
    Input::EndReplayedTick();

    // Save writes the file and the copy is clean; what is on disk is what the panel holds.
    CHECK_MSG(panel.Save(error), error);
    CHECK(!panel.Dirty());
    InputMap onDisk;
    CHECK(InputMap::Load(path, onDisk, error) && onDisk == panel.Working());

    // A path that cannot be written (its folder is a file) is refused with the path in the words.
    {
        const std::string blocked = (folder / "pad.inputmap" / "inside.inputmap").string();
        error.clear();
        CHECK_MSG(!InputMap::Save(map, blocked, error) && contains(error, "cannot write"), error);
    }

    // A copy that will not read back is refused at Save, the file stays, and the panel stays dirty.
    for (std::size_t i = 0; i <= InputMap::kMaxBindings; ++i) panel.Working().axes.push_back({"A" + std::to_string(i), {}});
    panel.MarkDirty();
    CHECK(!panel.Save(error) && contains(error, "read back") && panel.Dirty());
    CHECK_MSG(InputMap::Load(path, onDisk, error) && onDisk.axes.size() == 1, "the file on disk is the last good one");
    panel.Working().axes.resize(1);

    // The file changed behind the panel's back: a clean copy follows it, an edited one is kept and says so.
    InputMap theirs = onDisk;
    theirs.actions.push_back({"Theirs", {}});
    CHECK(panel.Save(error));
    CHECK(InputMap::Save(theirs, path, error));
    panel.OnFileChanged((folder / "elsewhere.inputmap").string());
    CHECK_MSG(panel.Working() != theirs, "a change to another path is none of its business");
    panel.OnFileChanged(path);
    CHECK_MSG(panel.Working() == theirs && !panel.ChangedOnDisk(), "a clean copy reloads");
    panel.Working().actions.push_back({"Mine", {}});
    panel.MarkDirty();
    InputMap other = theirs;
    other.actions.push_back({"Other", {}});
    CHECK(InputMap::Save(other, path, error));
    panel.OnFileChanged(path);
    CHECK_MSG(panel.ChangedOnDisk() && panel.Dirty() && panel.Working().actions.back().name == "Mine", "an edited copy is not replaced under the person's hands");
    CHECK(panel.Reload(error) && panel.Working() == other && !panel.Dirty() && !panel.ChangedOnDisk());
    {
        std::ofstream broken(path, std::ios::binary);
        broken << "{ not json";
    }
    panel.OnFileChanged(path);
    CHECK_MSG(panel.Working() == other && panel.ChangedOnDisk(), "a file left half written is not taken over the copy");
    // The file is made whole again: the next change to it is read, and the note that the disk had moved on is gone.
    CHECK(InputMap::Save(theirs, path, error));
    panel.OnFileChanged(path);
    CHECK_MSG(panel.Working() == theirs && !panel.ChangedOnDisk(), "a whole file after a half written one is taken, and the note goes");
    // A note on an edited copy goes when the copy is saved (it is now what the disk says).
    panel.Working().actions.push_back({"Mine", {}});
    panel.MarkDirty();
    CHECK(InputMap::Save(other, path, error));
    panel.OnFileChanged(path);
    CHECK(panel.ChangedOnDisk() && panel.Dirty());
    CHECK_MSG(panel.Save(error) && !panel.ChangedOnDisk() && !panel.Dirty(), "saving takes the note away");

    // Close leaves nothing listening. (Source -1 is "add one": the copy at this point may have no source to rebind, and a listen for one that is not there is not armed.)
    panel.Listen(false, 0, -1, SourcePart::Whole);
    CHECK(panel.Listening() && Input::Listening());
    panel.Close();
    CHECK(!panel.IsOpen() && !panel.Listening() && !Input::Listening());

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

// The panel and the engine's AssetWatcher, the way the editor wires them: opening a file watches it, somebody else's write reaches a clean copy through the watcher's own poll,
// and the panel's own Save is not read back as somebody else's write. A reload ends a listen that was armed over the map it replaced.
static void testThePanelWatchesItsFileAndDoesNotReadItsOwnSaveBackAsAChange() {
    namespace fs = std::filesystem;
    const fs::path folder = scratchFolder("panelwatch");
    const std::string path = (folder / "pad.inputmap").string();
    std::string error;
    InputMap map;
    CHECK(InputMap::Parse(kSampleMap, map, error));
    CHECK(InputMap::Save(map, path, error));

    // The watcher reports a change one settle delay after it saw it (S31): it runs on a clock this case moves, a frame at a time, and `pollFor` is how many files fired.
    double now = 100.0;
    AssetWatcher watcher;
    watcher.SetClock([&now] { return now; });
    const auto pollFor = [&](double seconds) {
        size_t fired = 0;
        for (const double end = now + seconds; now < end - 1e-9;) {
            now += 1.0 / 64.0;
            fired += watcher.Poll();
        }
        return fired;
    };
    InputMapPanel panel;
    watcher.SetCallback([&panel](const std::string& changed) { panel.OnFileChanged(changed); });
    panel.SetAssetWatcher(&watcher);
    CHECK(watcher.WatchedCount() == 0);
    CHECK_MSG(panel.Open(path, error), error);
    CHECK_MSG(watcher.WatchedCount() == 1 && watcher.WatchedPaths()[0] == path, "opening the file watches it");
    CHECK_MSG(pollFor(1.0) == 0, "and the first polls find nothing to say");

    // Somebody else writes the file (its time moved well past the one recorded: file systems keep it coarsely): the clean copy follows.
    InputMap theirs = map;
    theirs.actions.push_back({"Theirs", {}});
    CHECK(InputMap::Save(theirs, path, error));
    std::error_code ec;
    fs::last_write_time(path, fs::last_write_time(path, ec) + std::chrono::seconds(30), ec);
    CHECK_MSG(pollFor(1.0) == 1 && panel.Working() == theirs && !panel.ChangedOnDisk(), "a write by somebody else reaches the panel through the poll");
    CHECK(pollFor(1.0) == 0);

    // The panel's own save is acknowledged: the time the file has now is the one the watcher holds, though it is not the one it had.
    panel.Working().actions.push_back({"Mine", {}});
    panel.MarkDirty();
    CHECK_MSG(panel.Save(error), error);
    CHECK_MSG(pollFor(2.0) == 0, "the panel's own Save is not a change somebody made");
    CHECK(!panel.Dirty() && !panel.ChangedOnDisk());

    // A reload takes the file over the copy, and takes a listen that was armed over the replaced map with it.
    reset();
    panel.Listen(false, 0, 0, SourcePart::Whole);
    CHECK(panel.Listening() && Input::Listening());
    CHECK_MSG(panel.Reload(error), error);
    CHECK_MSG(!panel.Listening() && !Input::Listening(), "a reload leaves no listen armed over the map it replaced");
    // A reload that fails (the file is gone) changes nothing, the listen included.
    panel.Listen(false, 0, 0, SourcePart::Whole);
    fs::remove(path, ec);
    CHECK(!panel.Reload(error) && panel.Listening());
    panel.Close();
    CHECK(!Input::Listening());

    reset();
    fs::remove_all(folder, ec);
}

// Opening a file starts a clean session: whatever the last file left (edits not saved, a note that the disk moved on, a listen armed for one of its sources) is not
// carried to the next.
static void testOpeningAnotherFileLeavesNothingOfTheLastOne() {
    const std::filesystem::path folder = scratchFolder("panelopen");
    const std::string first = (folder / "first.inputmap").string();
    const std::string second = (folder / "second.inputmap").string();
    std::string error;
    InputMap one, two;
    CHECK(InputMap::Parse(kSampleMap, one, error));
    two = one;
    two.actions.push_back({"Second", {}});
    CHECK(InputMap::Save(one, first, error));
    CHECK(InputMap::Save(two, second, error));

    InputMapPanel panel;
    CHECK(panel.Open(first, error));
    panel.Working().actions.push_back({"Edited", {}});
    panel.MarkDirty();
    panel.Listen(false, 0, 0, SourcePart::Whole);
    CHECK(panel.Dirty() && panel.Listening() && Input::Listening());
    // Unsaved edits are not replaced by another file (S12 review: Open used to discard them): it waits until they are saved, and nothing moves meanwhile.
    CHECK_MSG(!panel.Open(second, error) && panel.Path() == first && panel.Dirty() && panel.Listening() && Input::Listening(), "a refused Open leaves the copy and its listen as they were");
    CHECK_MSG(panel.Save(error), error);
    CHECK_MSG(panel.Open(second, error), error);
    CHECK_MSG(panel.Working() == two && panel.Path() == second, "the second file is what the panel holds");
    CHECK_MSG(!panel.Dirty(), "the first file's edits were saved, and are not the second file's");
    CHECK_MSG(!panel.Listening() && !Input::Listening(), "and its listen is not armed over it");
    // And a note that the file changed on disk is not one about the next file: a clean copy whose file was left half written keeps the copy and says so.
    {
        std::ofstream broken(second, std::ios::binary);
        broken << "{ \"Version\": ";
    }
    panel.OnFileChanged(second);
    CHECK(panel.ChangedOnDisk() && !panel.Dirty());
    CHECK(panel.Open(first, error));
    CHECK_MSG(!panel.ChangedOnDisk() && !panel.Dirty(), "a fresh session starts with no note");
    panel.Close();
    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static void testAListenFromThePanelRebindsTheSourceItWasAskedFor() {
    const std::filesystem::path folder = scratchFolder("panellisten");
    const std::string path = (folder / "pad.inputmap").string();
    std::string error;
    InputMap map;
    CHECK(InputMap::Parse(kSampleMap, map, error));
    CHECK(InputMap::Save(map, path, error));
    InputMapPanel panel;
    CHECK(panel.Open(path, error));

    reset();
    panel.Listen(false, 0, 0, SourcePart::Whole);   // Jump's first source
    CHECK(panel.Listening());
    CHECK(panel.Pump().empty() && panel.Listening());
    frame(withKey(Key::J));
    CHECK(panel.Pump().empty());
    CHECK_MSG(!panel.Listening() && panel.Dirty(), "it heard a key and stopped");
    CHECK(!panel.Working().actions[0].sources.empty() && panel.Working().actions[0].sources[0] == (InputSource{InputSource::Kind::Key, Key::J, -1, Pad::kAnyPad, 1.0f}));
    CHECK_MSG(panel.Working().actions[0].sources.size() == map.actions[0].sources.size(), "one source was replaced, none added");

    // The listen is for the binding it was asked for (not the first): Back is the second action, and its one source (Left Shift) becomes the key that was pressed.
    reset();
    const InputMap beforeBack = panel.Working();
    panel.Listen(false, 1, 0, SourcePart::Whole);
    frame(withKey(Key::H));
    CHECK(panel.Pump().empty());
    CHECK_MSG(panel.Working().actions[1].name == "Back" && panel.Working().actions[1].sources.size() == 1 &&
                  panel.Working().actions[1].sources[0] == (InputSource{InputSource::Kind::Key, Key::H, -1, Pad::kAnyPad, 1.0f}),
              "the second action took the key");
    CHECK_MSG(panel.Working().actions[0] == beforeBack.actions[0], "and the first was left alone");

    // An axis's key is one SIDE of a pair, the side the listen was asked for: positive sets the first, negative the second, and the other side stays.
    reset();
    panel.Listen(true, 0, 0, SourcePart::Negative);   // MoveX's first source is the key pair D and A
    frame(withKey(Key::J));
    CHECK(panel.Pump().empty());
    CHECK_MSG(panel.Working().axes[0].sources[0] == (InputSource{InputSource::Kind::KeyPair, Key::D, Key::J, Pad::kAnyPad, 1.0f}), "the negative side took the key and the positive stayed");
    reset();
    panel.Listen(true, 0, 0, SourcePart::Positive);
    frame(withKey(Key::K));
    CHECK(panel.Pump().empty());
    CHECK_MSG(panel.Working().axes[0].sources[0] == (InputSource{InputSource::Kind::KeyPair, Key::K, Key::J, Pad::kAnyPad, 1.0f}), "the positive side took the key and the negative stayed");

    // A panel that is not listening leaves another listener's answer alone.
    reset();
    Input::BeginListening();
    frame(withKey(Key::M));
    CHECK(panel.Pump().empty() && !panel.Listening());
    InputSource theirs;
    CHECK_MSG(Input::PollListened(theirs) && theirs.a == Key::M, "the press is still there for whoever armed the listen");
    reset();

    // What does not suit says so, and the copy is as it was.
    reset();
    const InputMap before = panel.Working();
    panel.Listen(true, 0, -1, SourcePart::Whole);   // an axis, which has no use for a mouse button (the panel does not listen for one)
    RawInputState mouse{};
    mouse.mouseButtons[MouseButton::Left] = true;
    frame(mouse);
    CHECK_MSG(panel.Pump().empty() && panel.Listening(), "the panel's listen on an axis does not hear a mouse button at all");
    frame(withKey(Key::K));
    const std::string why = panel.Pump();
    CHECK_MSG(!why.empty() && panel.Working() == before, "a key with no side chosen is refused with a reason: " + why);

    // Escape ends it with no answer and no change.
    reset();
    panel.Listen(false, 0, 0, SourcePart::Whole);
    frame(withKey(Key::Escape));
    CHECK(panel.Pump().empty() && !panel.Listening() && panel.Working() == before);

    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static InputSource mouseSource(int button) { return InputSource{InputSource::Kind::MouseButton, button, -1, Pad::kAnyPad, 1.0f}; }

static std::string panelFile(const char* folderName, InputMap& map) {
    const std::filesystem::path folder = scratchFolder(folderName);
    const std::string path = (folder / "pad.inputmap").string();
    std::string error;
    CHECK(InputMap::Parse(kSampleMap, map, error));
    CHECK(InputMap::Save(map, path, error));
    return path;
}

static void testAMouseClickOverThePanelIsNotTheControlThatWasWanted() {
    InputMap map;
    const std::string path = panelFile("panelclick", map);
    std::string error;
    InputMapPanel panel;
    CHECK(panel.Open(path, error));

    // An action listens for a mouse button, and the buttons that end a listen (Cancel, Remove, Delete) are clicked with one: a click on the
    // panel's own window is the click on a button, and is not heard as the answer.
    reset();
    panel.Listen(false, 0, 0, SourcePart::Whole);
    RawInputState click{};
    click.mouseButtons[MouseButton::Left] = true;
    frame(click);
    CHECK_MSG(panel.Pump(true).empty(), "a click over the panel says nothing");
    CHECK_MSG(panel.Working() == map && !panel.Dirty(), "and binds nothing");
    CHECK_MSG(panel.Listening() && Input::Listening(), "the listen is still waiting for the control");
    frame(RawInputState{});
    CHECK(panel.Pump(true).empty() && panel.Listening());
    frame(click);
    CHECK_MSG(panel.Pump(true).empty() && panel.Working() == map && panel.Listening(), "the second click over the panel is no answer either");

    // A key is an answer wherever the pointer is.
    frame(RawInputState{});
    frame(withKey(Key::J));
    CHECK(panel.Pump(true).empty());
    CHECK_MSG(!panel.Listening() && panel.Dirty() && panel.Working().actions[0].sources[0] == keySource(Key::J), "a key is heard with the pointer over the panel");

    // A mouse button pressed anywhere else (the viewport, over the panel's window not) is the answer.
    reset();
    panel.Listen(false, 0, 0, SourcePart::Whole);
    frame(click);
    CHECK(panel.Pump(false).empty());
    CHECK_MSG(!panel.Listening() && panel.Working().actions[0].sources[0] == mouseSource(MouseButton::Left), "a click away from the panel is bound");

    // Cancel (the model's half of the button) is what a click on it does.
    reset();
    const InputMap before = panel.Working();
    panel.Listen(false, 0, 0, SourcePart::Whole);
    panel.CancelListen();
    CHECK(!panel.Listening() && !Input::Listening() && panel.Working() == before);

    panel.Close();
    reset();
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(path).parent_path(), ec);
}

static void testAListThatChangedUnderAListenBindsNothing() {
    InputMap map;
    const std::string path = panelFile("panelmoved", map);
    std::string error;
    InputMapPanel panel;
    CHECK(panel.Open(path, error));

    // Add source on Back (the second action), then the first action is deleted: index 1 is now "Empty", which must not take the key.
    reset();
    panel.Listen(false, 1, -1, SourcePart::Whole);
    CHECK(panel.RemoveBinding(false, 0));
    CHECK_MSG(!panel.Listening() && !Input::Listening(), "an edit of the list ends the listen: its indices mean something else now");
    frame(withKey(Key::Q));
    CHECK(panel.Pump().empty());
    bool q = false;
    for (const InputBinding& binding : panel.Working().actions) {
        for (const InputSource& source : binding.sources) q = q || source == keySource(Key::Q);
    }
    CHECK_MSG(!q, "nothing took the key");

    // Even when something else moves the list without the panel's edit functions (a caller that edits Working() and calls MarkDirty, as the
    // panel's contract allows), the listen is checked against the binding it was armed for and the source it was to replace.
    reset();
    panel.Working() = map;
    panel.Listen(false, 1, -1, SourcePart::Whole);   // Back
    CHECK(panel.Listening());
    panel.Working().actions.erase(panel.Working().actions.begin());
    panel.MarkDirty();
    frame(withKey(Key::R));
    const std::string why = panel.Pump();
    CHECK_MSG(!why.empty() && contains(why, "changed"), "the list changed while listening, and the panel says so: " + why);
    CHECK_MSG(!panel.Listening() && panel.Working().actions[1].name == "Empty" && panel.Working().actions[1].sources.empty(),
              "the binding at the old index (Empty) is untouched");

    reset();
    panel.Working() = map;
    panel.Listen(false, 0, 1, SourcePart::Whole);   // Jump's second source, a pad button
    panel.Working().actions[0].sources.erase(panel.Working().actions[0].sources.begin());   // the first goes: index 1 is the third source now
    frame(withKey(Key::T));
    const InputMap shifted = panel.Working();
    const std::string why2 = panel.Pump();
    CHECK_MSG(!why2.empty() && panel.Working() == shifted, "a source that moved is not replaced by what was heard: " + why2);

    // A listen for a binding or a source that is not there is not armed.
    reset();
    panel.Working() = map;
    panel.Listen(false, 99, -1, SourcePart::Whole);
    CHECK(!panel.Listening() && !Input::Listening());
    panel.Listen(false, 0, 99, SourcePart::Whole);
    CHECK(!panel.Listening() && !Input::Listening());

    // The file reloading under a listen (a clean copy follows the file) ends it too.
    reset();
    CHECK(panel.Reload(error));   // clean again: the copy is the file's
    CHECK(panel.Working() == map && !panel.Dirty());
    panel.Listen(false, 0, 0, SourcePart::Whole);
    InputMap edited = map;
    edited.actions.push_back({"FromDisk", {}});
    CHECK(InputMap::Save(edited, path, error));
    panel.OnFileChanged(path);
    CHECK_MSG(panel.Working() == edited && !panel.Listening() && !Input::Listening(), "a reload ends the listen");

    panel.Close();
    reset();
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(path).parent_path(), ec);
}

static void testTheEditsOfTheListsRefuseWhatWouldNotReadBack() {
    InputMap map;
    const std::string path = panelFile("paneledits", map);
    std::string error;
    InputMapPanel panel;
    CHECK(panel.Open(path, error));

    std::string why;
    CHECK(!panel.AddBinding(false, "", why) && contains(why, "Name"));
    why.clear();
    CHECK(!panel.AddBinding(false, "Jump", why) && contains(why, "already"));
    why.clear();
    CHECK(!panel.AddBinding(false, std::string(InputMap::kMaxNameLength + 1, 'x'), why) && contains(why, "at most"));
    why.clear();
    CHECK_MSG(!panel.AddBinding(false, "Bad\nName", why) && contains(why, "control"), "a name with a line break is refused here, as the file refuses it: " + why);
    CHECK_MSG(panel.Working() == map && !panel.Dirty(), "a refusal changes nothing");
    why.clear();
    CHECK(panel.AddBinding(false, "Fresh", why) && panel.Dirty() && panel.Working().actions.back().name == "Fresh");
    CHECK_MSG(panel.AddBinding(true, "Jump", why), "an axis may share a name with an action: they are two lists");
    for (std::size_t i = panel.Working().axes.size(); i < InputMap::kMaxBindings; ++i) {
        CHECK(panel.AddBinding(true, "A" + std::to_string(i), why));
    }
    why.clear();
    CHECK(!panel.AddBinding(true, "OneMore", why) && contains(why, "at most"));

    // Removing is by position, and only what is there.
    CHECK(!panel.RemoveBinding(false, 9999) && !panel.RemoveSource(false, 9999, 0) && !panel.RemoveSource(false, 0, 9999));
    const std::size_t sources = panel.Working().actions[0].sources.size();
    CHECK(panel.RemoveSource(false, 0, 0) && panel.Working().actions[0].sources.size() == sources - 1);
    const std::size_t actions = panel.Working().actions.size();
    CHECK(panel.RemoveBinding(false, 0) && panel.Working().actions.size() == actions - 1 && panel.Working().actions[0].name == "Back");

    panel.Close();
    reset();
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(path).parent_path(), ec);
}

// The mutation pass: each of the three edits ends a listen that was armed over the list it moves (the first version had that for one of them), marks the copy
// changed, and a refusal does neither; and a listen is armed only for a binding and a source that are there, to the last one and not one past it.
static void testEveryEditOfTheListsEndsAListenAndMarksTheCopyChanged() {
    InputMap map;
    const std::string path = panelFile("paneledits2", map);
    std::string error;
    std::string why;
    InputMapPanel panel;
    CHECK(panel.Open(path, error));
    CHECK(!panel.Dirty());

    panel.Listen(false, 0, 0, SourcePart::Whole);
    CHECK(panel.Listening());
    CHECK(panel.RemoveSource(false, 0, 1));
    CHECK_MSG(!panel.Listening() && panel.Dirty(), "removing a source ends the listen and marks the copy");
    CHECK(panel.Reload(error) && !panel.Dirty());

    panel.Listen(false, 0, 0, SourcePart::Whole);
    CHECK(panel.RemoveBinding(false, 1));
    CHECK_MSG(!panel.Listening() && panel.Dirty(), "removing a binding ends the listen and marks the copy");
    CHECK(panel.Reload(error) && !panel.Dirty());

    panel.Listen(false, 0, 0, SourcePart::Whole);
    CHECK(panel.AddBinding(false, "Fresh", why));
    CHECK_MSG(!panel.Listening() && panel.Dirty(), "adding a binding ends the listen and marks the copy");
    CHECK(panel.Reload(error) && !panel.Dirty());

    // A refusal changes nothing, and the listen it did not touch goes on.
    panel.Listen(false, 0, 0, SourcePart::Whole);
    CHECK(!panel.AddBinding(false, "", why) && !panel.RemoveBinding(false, panel.Working().actions.size()) && !panel.RemoveSource(false, 0, 9999));
    CHECK_MSG(panel.Listening() && !panel.Dirty() && panel.Working() == map, "a refused edit leaves the copy, the mark and the listen as they were");
    panel.CancelListen();

    // A listen is for a binding and a source that are there.
    const std::size_t sources = panel.Working().actions[0].sources.size();
    const std::size_t actions = panel.Working().actions.size();
    // (Each request for what is not there comes while an earlier listen is armed, which it ends: a listen for nothing is no listen, and the old one is not left running.)
    panel.Listen(false, 0, static_cast<int>(sources) - 1, SourcePart::Whole);
    CHECK_MSG(panel.Listening(), "the last source is there");
    panel.Listen(false, 0, static_cast<int>(sources), SourcePart::Whole);
    CHECK_MSG(!panel.Listening(), "one past the last source is not");
    panel.Listen(false, 0, 0, SourcePart::Whole);
    CHECK(panel.Listening());
    panel.Listen(false, 0, -2, SourcePart::Whole);
    CHECK_MSG(!panel.Listening(), "and -2 is not 'a new source' (that is -1)");
    panel.Listen(false, 0, -1, SourcePart::Whole);
    CHECK_MSG(panel.Listening(), "-1 adds one");
    panel.Listen(false, actions, -1, SourcePart::Whole);
    CHECK_MSG(!panel.Listening(), "a binding one past the last is not there");
    panel.Listen(false, 0, 0, SourcePart::Whole);
    CHECK(panel.Listening());
    panel.Listen(true, panel.Working().axes.size(), -1, SourcePart::Positive);
    CHECK_MSG(!panel.Listening(), "nor on an axis");

    panel.Close();
    reset();
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(path).parent_path(), ec);
}

static void testOpeningTheFileAgainKeepsTheEditsAndAnotherFileWaitsForThem() {
    const std::filesystem::path folder = scratchFolder("panelreopen");
    const std::string first = (folder / "first.inputmap").string();
    const std::string second = (folder / "second.inputmap").string();
    std::string error;
    InputMap one;
    CHECK(InputMap::Parse(kSampleMap, one, error));
    InputMap two = one;
    two.actions.push_back({"Second", {}});
    CHECK(InputMap::Save(one, first, error));
    CHECK(InputMap::Save(two, second, error));

    InputMapPanel panel;
    CHECK(panel.Open(first, error));
    std::string why;
    CHECK(panel.AddBinding(false, "Mine", why));
    const InputMap edited = panel.Working();
    panel.Close();
    // Window > Input Map closes and opens the same file: the copy was the person's, and a toggle of the window is not a reason to lose it.
    CHECK_MSG(panel.Open(first, error) && panel.IsOpen(), error);
    CHECK_MSG(panel.Working() == edited && panel.Dirty(), "reopening the file the panel holds edits of keeps them");

    // Another file does not replace unsaved edits: the refusal names both files.
    error.clear();
    CHECK_MSG(!panel.Open(second, error), "another file is refused while this copy has unsaved edits");
    CHECK_MSG(contains(error, "first.inputmap") && contains(error, "second.inputmap") && contains(error, "unsaved"), "and says which: " + error);
    CHECK_MSG(panel.Path() == first && panel.Working() == edited && panel.Dirty(), "the copy is as it was");

    // Saved (or reverted), the other file opens.
    CHECK(panel.Save(error));
    CHECK_MSG(panel.Open(second, error) && panel.Path() == second && panel.Working() == two && !panel.Dirty(), error);
    CHECK(panel.AddBinding(false, "Again", why));
    CHECK_MSG(panel.Reload(error) && panel.Working() == two && !panel.Dirty(), "Revert (Reload) puts the file back");
    CHECK(panel.Open(first, error));

    // A file that cannot be read is an error and keeps what is open, as before.
    CHECK(panel.AddBinding(false, "Kept", why));
    const InputMap kept = panel.Working();
    CHECK(!panel.Open((folder / "missing.inputmap").string(), error) && panel.Working() == kept);

    panel.Close();
    reset();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

static void testApplyingFromThePanelIsRefusedOnlyInsideAReplayedTick() {
    InputMap map;
    const std::string path = panelFile("panelapply", map);
    std::string error;
    InputMapPanel panel;
    CHECK(panel.Open(path, error));
    reset();

    // A frame-level call runs between ticks, and a replay's ticks read the names the recording holds, not these tables: applying a map
    // between ticks of a replay changes nothing the replay answers from, and is allowed. Only a call inside a replayed tick is refused.
    CHECK_MSG(panel.ApplyToRunning(error), error);
    CHECK(Input::CurrentMap() == map);
    Input::BeginReplayedTick(Input::TickInput{});
    const InputMap during = Input::CurrentMap();
    error.clear();
    CHECK_MSG(!panel.ApplyToRunning(error) && contains(error, "replayed tick"), "inside a replayed tick, and the sentence says what it is: " + error);
    CHECK(Input::CurrentMap() == during);
    Input::EndReplayedTick();
    CHECK_MSG(panel.ApplyToRunning(error), "and between ticks again, allowed");

    panel.Close();
    reset();
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(path).parent_path(), ec);
}

namespace {

// ImGui with no backend, as test_collideredit makes it.
struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

int drawnVertices() {
    int total = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int n = 0; n < data->CmdListsCount; ++n) total += data->CmdLists[n]->VtxBuffer.Size;
    return total;
}

}

static void testThePadMonitorReadsTheLiveSticksAndButtons() {
    reset();
    RawInputState state;
    state.pads[1].connected = true;
    state.pads[1].axes[Pad::LeftX] = 0.59f;
    state.pads[1].axes[Pad::LeftY] = -1.0f;
    state.pads[1].axes[Pad::RightX] = 0.1f;                  // inside the default 0.18 dead zone
    state.pads[1].buttons[Pad::A] = true;
    state.pads[1].buttons[Pad::LeftBumper] = true;
    frame(state);

    const StickReading left = ReadStick(1, Stick::Left);
    CHECK(left.connected);
    CHECK_EQ(left.raw.x, 0.59f);
    CHECK_EQ(left.raw.y, -1.0f);
    CHECK_EQ(left.processed.x, Input::PadAxisValue(1, Pad::LeftX));
    CHECK_EQ(left.processed.y, -1.0f);
    CHECK(left.processed.x > 0.49f && left.processed.x < 0.51f);
    CHECK_EQ(left.deadzone, StickProcessing{}.deadzone);
    CHECK(!left.radial && !left.inDeadzone);

    const StickReading right = ReadStick(1, Stick::Right);
    CHECK(right.connected && right.inDeadzone);
    CHECK_EQ(right.raw.x, 0.1f);
    CHECK_EQ(right.processed.x, 0.0f);
    CHECK_EQ(right.processed.y, 0.0f);

    // A stick pushed along ONE axis is out of its dead zone: the other axis at rest does not put it back (inside means both axes read zero).
    for (const bool alongX : {true, false}) {
        RawInputState one;
        one.pads[1].connected = true;
        one.pads[1].axes[alongX ? Pad::RightX : Pad::RightY] = 0.9f;
        frame(one);
        const StickReading single = ReadStick(1, Stick::Right);
        CHECK_MSG(!single.inDeadzone, alongX ? "pushed along x only" : "pushed along y only");
        CHECK((alongX ? single.processed.x : single.processed.y) > 0.8f);
        CHECK_EQ(alongX ? single.processed.y : single.processed.x, 0.0f);
    }
    frame(state);

    // The settings drawn are the live stick's: a ring in the shape and the size the running game has.
    StickProcessing radial;
    radial.shape = StickProcessing::Shape::Radial;
    radial.deadzone = 0.3f;
    Input::SetStickProcessing(Stick::Right, radial);
    const StickReading changed = ReadStick(1, Stick::Right);
    CHECK(changed.radial);
    CHECK_EQ(changed.deadzone, 0.3f);
    CHECK(!ReadStick(1, Stick::Left).radial);
    Input::SetStickProcessing(Stick::Right, StickProcessing{});

    // An empty slot and slots that do not exist read as a pad that is not there.
    for (const int slot : {0, 3, -1, Pad::kMaxPads}) {
        const StickReading nobody = ReadStick(slot, Stick::Left);
        CHECK(!nobody.connected && nobody.inDeadzone);
        CHECK_EQ(nobody.raw.x, 0.0f);
        CHECK_EQ(nobody.processed.y, 0.0f);
        CHECK(DescribePadButtonsDown(slot) == "no pad");
    }

    CHECK(DescribePadButtonsDown(1) == "A, LeftBumper");
    state.pads[1].buttons[Pad::A] = false;
    state.pads[1].buttons[Pad::LeftBumper] = false;
    frame(state);
    CHECK(DescribePadButtonsDown(1) == "none");
    state.pads[1].buttons[Pad::DpadUp] = true;
    state.pads[1].buttons[Pad::Start] = true;
    frame(state);
    CHECK(DescribePadButtonsDown(1) == "Start, DpadUp");

    // Frame level: a replayed tick does not change what the monitor shows (it is the device's, not the tick's).
    Input::TickInput recorded;
    Input::BeginReplayedTick(recorded);
    CHECK(DescribePadButtonsDown(1) == "Start, DpadUp");
    CHECK(ReadStick(1, Stick::Left).connected);
    Input::EndReplayedTick();
    reset();
}

static void testThePanelDrawsAndSurvivesAFrameOfEverything() {
    InputMapPanel closed;
    bool isError = false;
    CHECK_MSG(closed.OnImGuiRender(isError).empty() && !isError, "a closed panel draws nothing and says nothing");

    std::string error;
    InputMapPanel panel;
    CHECK(panel.Open("assets/input/default.inputmap", error));
    panel.Working().axes.push_back({"Dpad", {InputSource{InputSource::Kind::PadButtonPair, Pad::DpadRight, Pad::DpadLeft, Pad::kAnyPad, 1.0f}}});
    HeadlessImGui imgui;
    panel.SetPadMonitorOpen(true);   // before the first frame: ImGui keeps a header's state once it has drawn it
    for (int frames = 0; frames < 3; ++frames) {
        ImGui::NewFrame();
        const std::string said = panel.OnImGuiRender(isError);
        ImGui::Render();
        CHECK_MSG(said.empty() && !isError, "an idle frame says nothing: " + said);
        CHECK_MSG(drawnVertices() > 100, "the panel draws something: " + std::to_string(drawnVertices()));
    }
    // The pad monitor, open: a free slot is a line of text, a connected pad adds its two sticks, its trigger bars and its buttons. A window as tall as
    // the whole panel, so that what the monitor pushes down is still drawn and the two frames differ by what the pad added and nothing else.
    ImGui::GetIO().DisplaySize = ImVec2(1280.0f, 4000.0f);
    ImGui::SetWindowSize("Input Map", ImVec2(560.0f, 3500.0f));
    ImGui::NewFrame();
    panel.OnImGuiRender(isError);
    ImGui::Render();
    const int withNoPad = drawnVertices();
    RawInputState pad;
    pad.pads[0].connected = true;
    pad.pads[0].axes[Pad::LeftX] = 0.7f;
    pad.pads[0].buttons[Pad::B] = true;
    frame(pad);
    ImGui::NewFrame();
    const std::string saidWithPad = panel.OnImGuiRender(isError);
    ImGui::Render();
    CHECK_MSG(saidWithPad.empty() && !isError, "a frame with a pad says nothing: " + saidWithPad);
    CHECK_MSG(drawnVertices() > withNoPad + 100, "a connected pad draws its sticks: " + std::to_string(withNoPad) + " then " + std::to_string(drawnVertices()));
    // A listening panel draws its prompt, and a frame with the listen running does not disturb the copy.
    reset();
    panel.Listen(false, 0, 0, SourcePart::Whole);
    const InputMap before = panel.Working();
    ImGui::NewFrame();
    panel.OnImGuiRender(isError);
    ImGui::Render();
    CHECK(panel.Listening() && panel.Working() == before);

    // The wiring of the pointer: with it over the panel's own window a mouse button that Input hears is a click on one of the panel's buttons (what
    // the Cancel and Remove buttons are pressed with), so the listen goes on and binds nothing; with it elsewhere the same click is the answer.
    {
        const auto drawFrames = [&](int count) {
            for (int i = 0; i < count; ++i) {
                ImGui::NewFrame();
                panel.OnImGuiRender(isError);
                ImGui::Render();
            }
        };
        ImGuiIO& io = ImGui::GetIO();
        ImGui::SetWindowPos("Input Map", ImVec2(100.0f, 100.0f));
        io.AddMousePosEvent(300.0f, 300.0f);
        drawFrames(3);
        reset();
        panel.Listen(false, 0, 0, SourcePart::Whole);
        RawInputState click{};
        click.mouseButtons[MouseButton::Left] = true;
        frame(click);
        drawFrames(1);
        CHECK_MSG(panel.PointerOver(), "the panel knows the pointer is over its window");
        CHECK_MSG(panel.Listening() && panel.Working() == before, "a click with the pointer over the panel's window does not bind");
        io.AddMousePosEvent(1100.0f, 50.0f);
        drawFrames(3);
        frame(RawInputState{});
        drawFrames(1);   // the button let go is seen by the listen (what was held at arming is ignored until then)
        CHECK_MSG(!panel.PointerOver() && panel.Listening(), "the pointer is away from the window now");
        frame(click);
        drawFrames(1);
        CHECK_MSG(!panel.Listening() && panel.Working().actions[0].sources[0] == mouseSource(MouseButton::Left), "the same click away from it is the answer");
    }

    // While a mouse button is HELD on one of the panel's own widgets (here its close button, which a press activates and only a release over it uses), that widget is
    // the active item, and the window still counts as under the pointer: a second button pressed then is a click on the panel as well. (The mutation pass: without
    // ImGuiHoveredFlags_AllowWhenBlockedByActiveItem the pointer reads as away exactly then, and the second press was bound.)
    {
        const auto drawFrames = [&](int count) {
            for (int i = 0; i < count; ++i) {
                ImGui::NewFrame();
                panel.OnImGuiRender(isError);
                ImGui::Render();
            }
        };
        ImGuiIO& io = ImGui::GetIO();
        reset();
        io.AddMousePosEvent(649.0f, 110.0f);                    // the close button of a 560 wide window at (100, 100)
        drawFrames(2);
        frame(RawInputState{});
        const InputMap held = panel.Working();
        panel.Listen(false, 0, 0, SourcePart::Whole);
        io.AddMouseButtonEvent(0, true);
        drawFrames(2);
        CHECK_MSG(ImGui::IsAnyItemActive(), "the held press made a widget of the panel the active item (else this leg is vacuous)");
        RawInputState second{};
        second.mouseButtons[MouseButton::Right] = true;
        frame(second);
        drawFrames(1);
        CHECK_MSG(panel.Listening() && panel.Working() == held, "a second mouse button pressed while one is held on the panel is the panel's click as well");
        io.AddMousePosEvent(900.0f, 600.0f);                    // away from the button before it is let go, so that the release is not a click on it
        drawFrames(2);
        io.AddMouseButtonEvent(0, false);
        drawFrames(2);
        CHECK(!ImGui::IsAnyItemActive());
        panel.CancelListen();
    }
    panel.Close();
    ImGui::NewFrame();
    CHECK(panel.OnImGuiRender(isError).empty());
    ImGui::Render();
    reset();
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("inputmap");
    testTheNamesAreABijectionWithTheCodes();
    testAValidMapParses();
    testABadMapIsRefusedWithThePathOfTheFirstBadElement();
    testTheEdgesOfEveryRangeSaveAndLoad();
    testARepeatedMemberIsARefusedFile();
    testANameWithAControlCharacterIsRefusedAndNeverBound();
    testATextPastTheLimitIsRefusedWithoutBeingParsed();
    testANewerVersionIsRefusedAndAnOlderOneReads();
    testSerializeIsAFixedPointAndKeepsEveryValue();
    testTheWriterSaysAPointWhateverTheLocaleSays();
    testTheShippedDefaultMapIsTheDefaultBindings();
    testApplyMapReplacesTheBindingsWithoutWipingTheState();
    testARemovedNameLeavesNoEdgeInThePendingSetsOrTheTicksLatches();
    testApplyMapSkipsWhatABindCallWouldRefuse();
    testABindCallThatIsRefusedLeavesNoNameBehind();
    testApplyMapIsRefusedWhileATickIsReplayed();
    testAFailedParseChangesNoBinding();
    testSaveAndLoadRoundTripThroughAFile();
    testTheStartupRuleAppliesAManifestsMapAndNothingElse();
    testAnAppliedMapDrivesTheAxesLikeTheBindCallsDo();
    testThePackagerCopiesTheInputFolder();
    testListeningIgnoresWhatWasHeldAndReturnsTheFirstNewPressOnce();
    testAStickPastItsThresholdCountsAndADriftDoesNot();
    testEscapeAndCancelDisarmAndAReplayIsNeverListenedTo();
    testConflictsNameEveryOtherUserOfAnInput();
    testTheConflictIndexAnswersLikeTheMapDoes();
    testDiffAgainstAndOverlayAreInversesOverTheNamesTheBaseHas();
    testEachFieldOfAStickIsSeenByDiffAgainstAndOverlay();
    testTheControlsFileHasNoPlaceWhenTheGameHasNoUsableName();
    testTheOverridesFileIsTheDifferenceFromTheAuthoredMapAndIsOptIn();
    testABindCallThatIsMadeTwiceIsOneSource();
    testTheCodeBoundMapIsFilteredByWhatTheNextMapKeeps();
    testWhatTheCodeBindsIsNotSavedAsThePlayersAndDoesNotGrow();
    testThePlayerEditsABindingTheCodeAddedTo();
    testResetPutsTheMapBackAndKeepsWhatTheCodeBound();
    testTheCodeBoundMapPutsEachSourceUnderTheNameItWasBoundTo();
    testAResetDoesNotDoubleASourceTheAuthoredMapAlreadyHas();
    testAnAuthoredNameThePlayerEmptiedIsSavedEmptyWhateverTheCodeAdded();
    testASticksTheCodeSetIsNotSavedAsThePlayers();
    testAStickPutBackToTheDefaultOverAnAuthoredOneIsSaidOutLoud();
    testDescribeReadsASourceTheWayAPersonWould();
    testAdoptingAHeardControlMakesTheKindTheListWants();
    testThePanelKeepsItsOwnCopyUntilSaved();
    testOpeningAnotherFileLeavesNothingOfTheLastOne();
    testThePanelWatchesItsFileAndDoesNotReadItsOwnSaveBackAsAChange();
    testAListenFromThePanelRebindsTheSourceItWasAskedFor();
    testAMouseClickOverThePanelIsNotTheControlThatWasWanted();
    testAListThatChangedUnderAListenBindsNothing();
    testTheEditsOfTheListsRefuseWhatWouldNotReadBack();
    testEveryEditOfTheListsEndsAListenAndMarksTheCopyChanged();
    testOpeningTheFileAgainKeepsTheEditsAndAnotherFileWaitsForThem();
    testApplyingFromThePanelIsRefusedOnlyInsideAReplayedTick();
    testThePadMonitorReadsTheLiveSticksAndButtons();
    testThePanelDrawsAndSurvivesAFrameOfEverything();
}

TEST_MAIN("test_inputmap", 1893)
