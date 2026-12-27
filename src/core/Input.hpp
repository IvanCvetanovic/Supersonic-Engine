#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "core/InputSource.hpp"
#include "core/PadRumble.hpp"

namespace Supersonic {

// Named input actions and axes.
//
// Before this the engine had no way for gameplay to read input at all: exactly
// two files polled GLFW directly, both of them cameras, and a script could not
// ask whether a key was down without reaching past the engine into the windowing
// library. Anything a game needs - "jump", "fire", "move forward" - had nowhere
// to live.
//
// Deliberately free of GLFW. Key codes are plain ints whose values mirror
// GLFW's, so the polling layer can pass them straight through, but nothing here
// includes a windowing header. That keeps the mapping and edge detection - the
// part with the actual logic in it - testable without a window.

namespace Key {
// Values mirror GLFW's, so the polling layer passes them through unchanged.
constexpr int Space = 32;
constexpr int Apostrophe = 39;
constexpr int Comma = 44;
constexpr int Minus = 45;
constexpr int Period = 46;
constexpr int Slash = 47;
constexpr int Num0 = 48, Num1 = 49, Num2 = 50, Num3 = 51, Num4 = 52;
constexpr int Num5 = 53, Num6 = 54, Num7 = 55, Num8 = 56, Num9 = 57;
constexpr int A = 65, B = 66, C = 67, D = 68, E = 69, F = 70, G = 71, H = 72;
constexpr int I = 73, J = 74, K = 75, L = 76, M = 77, N = 78, O = 79, P = 80;
constexpr int Q = 81, R = 82, S = 83, T = 84, U = 85, V = 86, W = 87, X = 88;
constexpr int Y = 89, Z = 90;
constexpr int Escape = 256;
constexpr int Enter = 257;
constexpr int Tab = 258;
constexpr int Backspace = 259;
constexpr int Right = 262, Left = 263, Down = 264, Up = 265;
constexpr int LeftShift = 340, LeftControl = 341, LeftAlt = 342;
constexpr int RightShift = 344, RightControl = 345, RightAlt = 346;

// The rest of GLFW's key table, which the polling layer has always read and which a game could only name by a bare
// number until S12's input map had to say them in a file (core/InputNames.hpp). Each mirrors GLFW's value, as the
// ones above do, and nothing that exists moves.
constexpr int Semicolon = 59, Equal = 61;
constexpr int LeftBracket = 91, Backslash = 92, RightBracket = 93, GraveAccent = 96;
constexpr int Insert = 260, Delete = 261;
constexpr int PageUp = 266, PageDown = 267, Home = 268, End = 269;
constexpr int CapsLock = 280, ScrollLock = 281, NumLock = 282, PrintScreen = 283, Pause = 284;
constexpr int F1 = 290, F2 = 291, F3 = 292, F4 = 293, F5 = 294, F6 = 295, F7 = 296, F8 = 297, F9 = 298;
constexpr int F10 = 299, F11 = 300, F12 = 301, F13 = 302, F14 = 303, F15 = 304, F16 = 305, F17 = 306;
constexpr int F18 = 307, F19 = 308, F20 = 309, F21 = 310, F22 = 311, F23 = 312, F24 = 313, F25 = 314;
constexpr int Keypad0 = 320, Keypad1 = 321, Keypad2 = 322, Keypad3 = 323, Keypad4 = 324;
constexpr int Keypad5 = 325, Keypad6 = 326, Keypad7 = 327, Keypad8 = 328, Keypad9 = 329;
constexpr int KeypadDecimal = 330, KeypadDivide = 331, KeypadMultiply = 332, KeypadSubtract = 333;
constexpr int KeypadAdd = 334, KeypadEnter = 335, KeypadEqual = 336;
constexpr int LeftSuper = 343, RightSuper = 347, Menu = 348;
constexpr int Last = 348;
} // namespace Key

namespace MouseButton {
constexpr int Left = 0, Right = 1, Middle = 2;
constexpr int Count = 8;
} // namespace MouseButton

namespace Pad {
// Gamepad buttons, mirroring GLFW's standard mapping.
constexpr int A = 0, B = 1, X = 2, Y = 3;
constexpr int LeftBumper = 4, RightBumper = 5;
constexpr int Back = 6, Start = 7, Guide = 8;
constexpr int LeftThumb = 9, RightThumb = 10;
constexpr int DpadUp = 11, DpadRight = 12, DpadDown = 13, DpadLeft = 14;
constexpr int ButtonCount = 15;

// Axes. Triggers rest at -1 and travel to +1 AT THE DEVICE; a binding reads them as 0..1 (see
// Input::BindAxisPad). Pad::kMaxPads and Pad::kAnyPad are in core/InputSource.hpp.
constexpr int LeftX = 0, LeftY = 1, RightX = 2, RightY = 3;
constexpr int LeftTrigger = 4, RightTrigger = 5;
constexpr int AxisCount = 6;
} // namespace Pad

namespace Touch {
// How many contacts one frame can carry.
//
// Eight, which is more than any gesture worth writing and fewer than a screen
// can physically report. Android's NativeActivity will hand over as many
// pointers as the panel tracks; a machine that reports a tenth finger loses it
// here rather than growing the snapshot for a case nobody has.
//
// The number that actually matters is two. A one-finger drag and a two-finger
// drag are different gestures on every touch device ever made, and telling
// them apart is the whole reason a contact COUNT exists rather than a single
// position - which is what this engine had.
constexpr int kMaxContacts = 8;
} // namespace Touch

// The six named actions focus navigation reads (S14, stage 4). Registered by Input::EnsureNavigationBindings the first time a game turns navigation on, so S12's rebinding
// and deadzone apply to them like any other action, and exempt from the capture veto below.
namespace NavAction {
inline constexpr const char* Up = "UIUp";
inline constexpr const char* Down = "UIDown";
inline constexpr const char* Left = "UILeft";
inline constexpr const char* Right = "UIRight";
inline constexpr const char* Accept = "UIAccept";
inline constexpr const char* Cancel = "UICancel";
} // namespace NavAction

// One finger, as the device reports it.
//
// No phase here, deliberately. This is a snapshot of what is touching the
// screen right now, exactly as `keys` is a snapshot of what is held right now -
// and "began" and "ended" are not things a snapshot contains, they are things a
// comparison between two snapshots produces. Input::Update does that comparison,
// which keeps the part with the logic in it testable without a device.
struct RawContact {
    // Stable for as long as the finger stays down, and reused freely after it
    // lifts. Godot spells it `index` on InputEventScreenTouch and so does
    // Android; a gesture machine keyed on it is keyed on the same thing there.
    //
    // -1 means the slot is empty, which only matters for the ones past
    // `contactCount`.
    int id{-1};
    glm::vec2 position{0.0f};
};

namespace Text {
// How many characters one frame can carry.
//
// A cap, not a queue. Typing produces a handful per frame and a frame that
// takes two seconds - a level load - drops what will not fit, which is the
// right trade for a name box and the wrong one the day a paste path is added.
constexpr int kMaxCharacters = 32;
} // namespace Text

// One pad, as the device reports it.
//
// A SLOT of RawInputState::pads. `connected` is the one flag a reader must look at first: a
// disconnected slot's buttons and axes are whatever the backend left there and drive nothing.
// `deviceId` is the platform's own number for the device (a GLFW joystick id, an Android input
// device id), for a tool that wants to say which pad it means; a binding never uses it, it
// names the SLOT. `canRumble` is whether the backend can move this pad's motors, a fact about
// the machine that belongs to the frame and not to a tick (Input::PadCanRumble).
struct RawPadState {
    bool connected{false};
    bool canRumble{false};
    int deviceId{-1};
    bool buttons[Pad::ButtonCount]{};
    float axes[Pad::AxisCount]{};
};

// One frame of raw device state, filled by the polling layer.
//
// A plain snapshot rather than a set of callbacks: edge detection needs the
// previous frame to compare against, and a snapshot per frame is the simplest
// thing that gives it. It is also what makes this testable - a test hands over
// a struct instead of driving a window.
struct RawInputState {
    bool keys[Key::Last + 1]{};
    bool mouseButtons[MouseButton::Count]{};
    glm::vec2 mousePosition{0.0f};
    float scroll{0.0f};

    // Up to four pads, in SLOT order: slot 0 is the first pad that was plugged in and keeps being
    // the same pad until it is unplugged (core/PadSlots.hpp). These replace the single padConnected,
    // padButtons and padAxes of before S12, which were slot 0.
    RawPadState pads[Pad::kMaxPads]{};

    // What was TYPED this frame, as Unicode codepoints in the order they
    // arrived. Almost always empty.
    //
    // The one part of this snapshot that is not polled, because text cannot be:
    // shift, dead keys, Caps Lock and the keyboard layout all sit between a key
    // going down and a character existing, and none of that is recoverable from
    // an array of booleans. GLFW delivers characters through a callback, so the
    // polling layer accumulates them and drains them into here - after which
    // they are an ordinary field a test fills in by hand.
    unsigned int textCharacters[Text::kMaxCharacters]{};
    int textCharacterCount{0};

    // What is touching the screen this frame, in no particular order.
    //
    // A count of zero is the desktop case and must stay indistinguishable from
    // this field not existing: nothing above changes meaning, and a caller that
    // never fills these in gets exactly the engine it had.
    //
    // Unlike `textCharacters`, which the polling layer DRAINS into each frame,
    // these are compared against the previous frame's - so this snapshot is
    // kept, not consumed. They are closer to `keys` than to typing.
    RawContact contacts[Touch::kMaxContacts]{};
    int contactCount{0};
};

// KEYS AND BUTTONS THAT WENT DOWN BETWEEN TWO SNAPSHOTS.
//
// A snapshot holds the levels at the moment it is taken, so a press and release that both land
// between two of them - a touchpad tap in a long frame - is no press at all. A frame-rate limit
// (WindowControl::SetFrameRateLimit, --max-fps) makes the frames long on purpose. The polling
// layer's callbacks record what went down here, and while a limit is in force it is added to the
// snapshot: down for that one frame, up in the next, which is what the phones' backends do with
// their events. The first snapshot after the limit goes off still adds it, its events being from
// the last limited frame. Keys and mouse buttons only; a pad is read as it is.
//
// A record of presses only, and it adds nothing for a code the last snapshot reported down, so a
// release is not delayed: a key let go, tapped and let go again between two polls reads up at the
// second, and that tap is not seen as a press.
struct PressLatch {
    bool keys[Key::Last + 1]{};
    bool mouseButtons[MouseButton::Count]{};
    // What the last drained snapshot reported down.
    bool reportedKeys[Key::Last + 1]{};
    bool reportedMouseButtons[MouseButton::Count]{};
    // Whether a frame limit is in force, and whether it went off since the last drain.
    bool keeping{false};
    bool owed{false};

    // A code outside the range is ignored: GLFW reports a key it has no name for as -1.
    void PressKey(int key) {
        if (key >= 0 && key <= Key::Last) keys[key] = true;
    }
    void PressMouseButton(int button) {
        if (button >= 0 && button < MouseButton::Count) mouseButtons[button] = true;
    }

    // A limit turned on or off. The app turns it off before it pumps the events, so what was pressed during the last limited
    // frame's wait is recorded after this and the next drain still adds it.
    void SetKeeping(bool keep) {
        // What was recorded while nothing was reading it belongs to a frame that has gone.
        if (keep && !keeping && !owed) Clear();
        if (!keep && keeping) owed = true;
        keeping = keep;
    }

    // Marks down in `state` whatever was recorded and was up in the last snapshot; takes nothing away from it.
    void AddTo(RawInputState& state) const {
        for (int key = 0; key <= Key::Last; ++key) {
            state.keys[key] = state.keys[key] || (keys[key] && !reportedKeys[key]);
        }
        for (int button = 0; button < MouseButton::Count; ++button) {
            state.mouseButtons[button] = state.mouseButtons[button] || (mouseButtons[button] && !reportedMouseButtons[button]);
        }
    }
    // Forgets what was recorded, not what the last snapshot reported.
    void Clear() {
        for (bool& pressed : keys) pressed = false;
        for (bool& pressed : mouseButtons) pressed = false;
    }

    // The end of one poll: the record is added to the snapshot if a limit wants it, and emptied either
    // way, being of the time since the last poll and no longer. Here rather than in the poll, so that
    // the order - added, then emptied - is one a suite can hold.
    void Drain(RawInputState& state) {
        if (keeping || owed) AddTo(state);
        owed = false;
        for (int key = 0; key <= Key::Last; ++key) reportedKeys[key] = state.keys[key];
        for (int button = 0; button < MouseButton::Count; ++button) reportedMouseButtons[button] = state.mouseButtons[button];
        Clear();
    }
};

// What a contact is doing, which only a pair of frames can say.
enum class ContactPhase {
    // Down this frame and not last. Its delta is zero - there is nothing to
    // subtract from - and a gesture machine that measures movement from the
    // first frame of a touch measures it from here.
    Began,

    // Still down. Includes not having moved, because "stationary" is a
    // threshold question and the threshold belongs to whoever is asking: a 12px
    // hold test and a 2px one disagree, and neither belongs in the engine.
    Moved,

    // Lifted. Reported for exactly one frame, at the last position it was seen
    // at, and then gone. A gesture that ends on release has to see this frame
    // or it never ends at all.
    Ended,
};

// One contact, with the part a snapshot cannot carry filled in.
struct Contact {
    int id{-1};
    glm::vec2 position{0.0f};

    // Since the previous frame. Zero on Began and on Ended: a finger that has
    // just landed has not moved, and one that has lifted did not move to get
    // there.
    glm::vec2 delta{0.0f};

    ContactPhase phase{ContactPhase::Began};

    // Here so a recorded tick can be compared with the tick it came from.
    // Bitwise on the floats is what that question wants, but plain equality is
    // what it gets: both sides of any comparison this serves have been through
    // the recording's hex encoding, which is bit-exact, so the one case the two
    // disagree about - a negative zero against a positive one - cannot arise.
    bool operator==(const Contact& other) const {
        return id == other.id && position == other.position && delta == other.delta &&
               phase == other.phase;
    }
    bool operator!=(const Contact& other) const { return !(*this == other); }
};

// What the pointer is doing, in the terms a game means them.
//
// Deliberately NOT GLFW's names, which are a trap in both directions: GLFW's
// `CURSOR_DISABLED` is what everyone else calls locked, `CURSOR_HIDDEN` is
// hidden, and its `CURSOR_CAPTURED` confines a still-VISIBLE pointer to the
// window, which is what Confined means here. Mapping one onto the other lives in
// InputPolling, which is the only file allowed to know how GLFW spells anything.
enum class CursorMode {
    // Visible, and free to leave the window. What an editor wants.
    Normal,

    // Invisible over the window and otherwise unchanged - still bounded by the
    // screen, still meaningful as a position. For a game drawing its own
    // pointer.
    Hidden,

    // Invisible and held. The pointer stops having a position anyone should
    // read: it cannot reach the screen edge, so `MouseDelta` keeps working
    // through a turn that would otherwise have run out of desk. This is the one
    // a mouse-look game wants, and the reason this enum exists.
    Locked,

    // Visible and fenced: the pointer cannot leave the window's client area, and
    // keeps its real window coordinates, so MousePosition means exactly what it
    // does in Normal and nothing is virtual (no new reason to rebase a delta).
    // For a strategy or builder game that scrolls the view at the screen edge and
    // must not lose the pointer to a second monitor, or to the title bar. GLFW's
    // CURSOR_CAPTURED. It gives the pointer back on its own when the window loses
    // focus and takes it again on a click back (on Win32), and the engine's own
    // vetoes (the host, the window's focus) apply as they do to the others.
    // Appended after Locked, so every value that existed keeps its number.
    Confined,
};

// Which stick of a pad.
enum class Stick { Left, Right };

// How a stick's raw position becomes the number a binding reads (S12).
//
// The defaults are what the engine always did, bit for bit: Axial, a dead zone of 0.18 per axis
// (so the dead area is a cross), rescaled so a stick leaving the dead zone starts at zero, no
// saturation and no curve. A game that wants a circular dead zone, a stick that reaches full
// deflection short of the rim, or a gentler response near the centre sets its own through
// Input::SetStickProcessing, and the .inputmap asset carries the same four numbers.
struct StickProcessing {
    enum class Shape {
        Axial,    // each axis on its own: a cross-shaped dead area
        Radial,   // the pair together: a circular dead area, and the direction kept
    };

    Shape shape{Shape::Axial};
    float deadzone{0.18f};     // 0..0.95: how far from the centre counts as rest
    float saturation{1.0f};    // above the dead zone, up to 1: where full deflection is reached
    float exponent{1.0f};      // 0.25..8: 1 is linear, 2 is a gentler start (x squared)
};

// What a source that is not a device holds this frame (card HU14): an on-screen stick or button, or a game's own. It joins the devices' input by NAME. An action is held if a
// binding or the source holds it; an axis reads whichever of the two is pushed further (a tie is the binding's). Both are recorded and replayed like any other. A name that is
// empty or holds a line break is ignored (the recording is line based), and an axis value is held to [-1, 1] (not a number reads as 0).
// Who holds it: the game's own code, or the engine's on-screen widgets (core/TouchControls.hpp). Each replaces only its own word, so one does not undo the other.
enum class VirtualSource : uint8_t { Game = 0, Widgets = 1 };

struct VirtualInput {
    std::vector<std::string> actions;
    std::vector<std::pair<std::string, float>> axes;
    // Contacts the source takes. A claimed contact is the source's until it lifts, whatever a later call says: ContactCount/GetContact, the recording and so gestures do not
    // see it, and where it is the pointer its left button and movement are hidden too.
    std::vector<int> claimedContacts;
};

struct InputMap;   // core/InputMap.hpp: the bindings as data, which includes this header

// What a rebinding screen is listening for (Input::BeginListening). All four on is "anything", which is what a
// "press the control you want" prompt wants; a prompt for a pad button only turns the rest off. `pad` limits a
// listen to one slot (and the source it returns names that slot); Pad::kAnyPad hears every connected pad and names none.
struct ListenFilter {
    bool keys{true};
    bool mouseButtons{true};
    bool padButtons{true};
    bool padAxes{true};
    int pad{Pad::kAnyPad};
};

class Input {
public:
    // Installs a default set of bindings: WASD/arrows and the left stick for
    // movement, the arrow keys and the right stick for look, Space/A to jump,
    // and so on.
    //
    // The mouse is NOT bound to the look axes, and that is not an omission. An
    // axis is bipolar and clamped to -1..1, which is what a stick reports and
    // exactly what a mouse does not: a mouse reports how far it moved, the
    // magnitude IS the movement, and there is no maximum to clamp to. Mouse
    // look on the FRAME reads MouseDelta below, and look on the TICK - which is
    // where every script runs, and the script ABI's mouseDelta - reads
    // TickMouseDelta. The two are different numbers on purpose. This comment used
    // to claim the mouse was bound to the look axes, which is the wrong thing to
    // believe while writing a first-person controller.
    static void LoadDefaultBindings();

    // Binds an additional source to an action. Any bound source being down
    // satisfies the action, so keyboard and gamepad coexist without either
    // knowing about the other.
    //
    // A pad source names a SLOT (0 to Pad::kMaxPads - 1) or, left at Pad::kAnyPad, hears every
    // connected pad. A slot that is not connected drives nothing, whatever its stale buttons say;
    // a slot out of range binds nothing. So P1Jump on slot 0 and P2Jump on slot 1 are two actions
    // two players drive, and a slotless Jump is satisfied by either.
    static void BindActionKey(const std::string& action, int key);
    static void BindActionMouseButton(const std::string& action, int button);
    static void BindActionPadButton(const std::string& action, int button, int pad = Pad::kAnyPad);

    // A pad axis as an action: down while it is pushed past `threshold`, which carries the
    // direction (0.5 is down at or above half, -0.5 at or below minus half - a stick pushed left)
    // and is read on the PROCESSED value, so a trigger is 0..1 and a stick has its dead zone. A
    // threshold of 0 or NaN is 0.5, and one beyond 1 is 1. This is how a trigger is a button.
    static void BindActionPadAxis(const std::string& action, int padAxis, float threshold = 0.5f,
                                  int pad = Pad::kAnyPad);

    // An axis reads from positive/negative key pairs, gamepad axes, d-pad buttons, or any of them,
    // and every call ADDS a source (before S12 a second BindAxisKeys replaced the first, which made
    // arrows and WASD on one axis impossible). They resolve in two groups:
    //   - DIGITAL: every key pair and every d-pad pair adds +1 for its positive input and -1 for its
    //     negative one, and the sum is clamped to -1..1 - so D with Left cancels, and D with Right
    //     reads +1 and not 2;
    //   - ANALOG: every pad axis source, on its slot or on each connected slot, gives its processed
    //     value times its scale, and the one pushed STRICTLY hardest wins (the earliest source and
    //     the lowest slot win a tie, and a -0.0 never beats the +0.0 baseline).
    // and the axis reads whichever group is pushed strictly harder, digital on a tie: holding a key
    // while a stick is half deflected does not make 1.5.
    //
    // A trigger bound as an axis reads 0..1, +0.0 at rest. The device reports -1..1 and the binding
    // converts, which is what a trigger always meant and what the old reading (-1 at rest) was not.
    static void BindAxisKeys(const std::string& axis, int positiveKey, int negativeKey);
    static void BindAxisPad(const std::string& axis, int padAxis, float scale = 1.0f, int pad = Pad::kAnyPad);
    static void BindAxisPadButtons(const std::string& axis, int positiveButton, int negativeButton,
                                   int pad = Pad::kAnyPad);

    // How the sticks turn raw positions into numbers. Global, like the bindings: not in a scene, not in
    // a hash, not restored by Play/Stop. Values are sanitised (NaN or out of range is the default), and
    // ClearBindings puts both sticks back to the defaults.
    static void SetStickProcessing(Stick stick, const StickProcessing& processing);
    static StickProcessing GetStickProcessing(Stick stick);

    // The bindings as DATA (core/InputMap.hpp): ApplyMap makes a map the live bindings and the live sticks, and
    // CurrentMap reads them back, in binding order, so CurrentMap() after LoadDefaultBindings is the default map
    // (assets/input/default.inputmap, which test_inputmap holds equal). ApplyMap is the one place a hand-edited or
    // player-edited file becomes controls, so it trusts nothing: a source of the wrong kind for its list, a key or
    // button out of range or a threshold that is not a number is skipped (the rest of the map applies), an empty
    // name is skipped and two entries of one name merge. It returns false and changes NOTHING while a replay is
    // feeding the ticks (ReplayingTick): the recording's actions would be answered from other controls. An action
    // that the new map no longer has loses its held flag and pending edges. Neither call is in a scene, a recording or
    // a hash.
    static bool ApplyMap(const InputMap& map);
    static InputMap CurrentMap();

    // What the game's OWN CODE added, as opposed to what a map says (S12 review). A source the Bind* calls really added (one already
    // there is not added twice, so a call is idempotent) is remembered as the code's until ClearBindings, or until an ApplyMap leaves
    // it out; SetStickProcessing likewise marks a stick. SaveControlOverrides leaves these out of the player's file, so a game that
    // binds an extra key in OnAttach does not see it written down as the player's choice and bound a second time at every start,
    // and ResetControlOverrides puts them back through ApplyMapKeepingBinds. LoadDefaultBindings records nothing: the defaults are
    // not a game's code. CodeBoundMap is in binding order, a name with nothing from code left out, the sticks at the default.
    // StickSetByCode is true until an ApplyMap gives that stick a value other than the one it has.
    static InputMap CodeBoundMap();
    static bool StickSetByCode(Stick stick);

    // ApplyMap, and then every source CodeBoundMap held before the call that the map lacks is added again, and a stick the code set
    // keeps the code's value. For "put the controls back": the map's own bindings, with what the game's code adds on top as at
    // startup. False, and nothing changed, while a replay is feeding the ticks, as ApplyMap.
    static bool ApplyMapKeepingBinds(const InputMap& map);

    // --- Rebinding: FRAME level, never for a tick ----------------------------
    //
    // "Press the control you want", for a controls screen in OnUpdate. They read the LIVE devices (the frame's
    // snapshot), so, like the pad queries below, they are NOT for a tick and NOT on the script table, and both
    // answer false while ReplayingTick(): a replay never reads the devices of the machine it plays on.
    //
    // BeginListening arms. What is held at that moment is IGNORED until it is let go (the Enter that opened the
    // screen is not the answer), so PollListened returns the first key, mouse button, pad button or pad axis that
    // crosses into pressed after arming, ONCE, and disarms. A key is pressed when down, a button likewise, and a pad
    // axis when its PROCESSED value (the stick's dead zone, a trigger as 0..1) is at or past 0.5 either way (a resting
    // drift is not): the source it returns carries the direction in `value` (+0.5 or -0.5, an action's threshold; an
    // axis binding wants a scale, which the caller chooses from the sign) and names the filter's slot. Escape disarms
    // without an answer (PollListened false, Listening false): a prompt that can be cancelled needs no other key for
    // it, and if keys are filtered out Escape is not special. CancelListening disarms by hand. All four are live-device
    // state in no scene, recording or hash.
    static void BeginListening(const ListenFilter& filter = ListenFilter{});
    static bool PollListened(InputSource& out);
    static void CancelListening();
    static bool Listening();

    // Every action and axis other than `exceptName` that already listens to the physical input `source` names: the
    // same key (alone or as a side of a key pair), the same mouse button, the same pad button (alone or in a d-pad
    // pair) on an overlapping slot, the same pad axis on an overlapping slot (a pad axis is the same input in either
    // direction). Binding order, actions first, each name once. A pure function of the binding tables, so a screen can
    // warn before it applies a rebind.
    static std::vector<std::string> Conflicts(const InputSource& source, const std::string& exceptName);

    static void ClearBindings();

    // Advances one frame: the current state becomes the previous state and the
    // snapshot becomes current. Must be called exactly once per frame, before
    // anything queries, or edge detection reports the same press twice.
    //
    // While IgnoreLiveDevices is on, the snapshot it is handed is not used:
    // see below.
    static void Update(const RawInputState& state);

    // --- A run nobody is at ------------------------------------------------
    //
    // `--hidden` runs a capture on a desk somebody is using, and two devices
    // answer a window that has no focus and is not shown: on Windows GLFW
    // reads the cursor position from the OS pointer wherever it is, and XInput
    // reads the first pad whoever is holding it. So a hidden run's pointer
    // followed that person's mouse, and every pad-bound action and axis their
    // controller - a capture that depended on what somebody else was doing.
    //
    // While this is on, Update takes a snapshot with nothing held, no pad, no
    // contacts, no text or scroll, and the pointer at PointerAway(), whatever
    // it is handed; Gamepads, which a game calls directly, lists no pad. A
    // hidden run reads no live input at all. A --replay still drives its
    // ticks: BeginReplayedTick is not a device. Off by default; SupersonicApp
    // turns it on for --hidden, on the desktop, before the first frame.
    //
    // Here rather than in the polling layer so a suite can check it: the
    // polling layer is GLFW's, and nothing a suite links reaches it.
    static void IgnoreLiveDevices(bool ignore);
    static bool LiveDevicesIgnored();

    // Where the pointer is while live devices are ignored: (-1, -1), one pixel
    // above and left of the window. Outside it, so nothing is hovered, and
    // finite, so a game mapping the pointer into its world gets a number.
    static glm::vec2 PointerAway();

    // --- Edges for the FIXED TICK, which is not the frame -----------------
    //
    // WasPressed below answers "did this action go down since the last frame",
    // which is the right question for anything that runs once per frame - the
    // camera, the editor, the UI. It is the wrong question for anything running
    // on the simulation tick, and wrong in two directions at once.
    //
    // A tick rate below the frame rate means some frames run NO tick, and the
    // press that happened during one of them is gone before anything on the
    // tick could see it - a dropped jump, on a fast machine, occasionally.
    // A frame that runs SEVERAL ticks reports the same press to every one of
    // them, so one keystroke fires three shots.
    //
    // So a press is LATCHED when it happens and handed to the first tick that
    // asks. Held until a tick consumes it, seen by exactly one tick, and no
    // tick ever sees a press that did not happen.
    static void BeginTickInput();
    static bool TickWasPressed(const std::string& action);
    static bool TickWasReleased(const std::string& action);

    // The wheel, latched the same way: the notches turned since the last tick
    // asked, handed whole to exactly one tick. Scroll() below is the FRAME's
    // wheel - right for the editor camera, and wrong on the tick in both of the
    // ways WasPressed is. Replayed like the edges.
    static float TickScroll();

    // The pointer's movement in pixels, y growing downward, latched the same way: every
    // pixel it moved since the last tick asked, handed whole to exactly one tick, and
    // zero to the ticks after it. MouseDelta() below is the FRAME's movement - the
    // difference of two positions, right for the editor camera, which reads it once a
    // frame - and fails a tick in the same two directions the edges and the wheel did: a
    // frame that runs no tick throws its movement away, and a frame that runs three hands
    // the same movement to all three. A mouse-look script on a 144 Hz display against a
    // 60 Hz tick turned by a fraction of what the player moved, and on a 30 fps display
    // by twice as much, so how far a look turned depended on the refresh rate.
    //
    // This is what the script ABI's mouseDelta reports from version 14 and what a
    // recording stores, so a replayed tick is handed the movement the tick was handed.
    // While a recorded tick is replayed this is the recorded value.
    static glm::vec2 TickMouseDelta();

    // Throw away edges nothing is going to consume.
    //
    // The latch above holds a press until a tick asks for it, and the only
    // thing that asks is the tick loop - which runs only while the scene is
    // simulating. Everything else about input keeps running: the devices are
    // polled every frame, in the editor, while paused, on the menu. So the
    // presses made in all that time did not go anywhere. They QUEUED, and the
    // first tick after Play was handed the lot.
    //
    // The symptom is a player pressing keys in the editor, hitting Play, and
    // the character jumping and firing on frame one from input given a minute
    // earlier - and, less visibly, a recorded run and a replay that entered
    // Play by different routes starting from different input on tick zero.
    //
    // Called every frame the simulation is not running, which is the honest
    // shape of it: a latch is only correct if something is definitely coming to
    // empty it, and while nothing is ticking nothing is.
    static void DiscardPendingTickInput();

    // One toggle or slider as a tick was handed it (S14, stage 3). Declared before TickInput, which holds a list of them.
    struct UiValue {
        // The widget's key, as a click's: its stable id, or UIInput::kIndexKeyFlag plus its index (UIInput::ClickKeyOf). A toggle and a slider on one entity share a key,
        // and `slider` tells them apart.
        uint64_t key{0};
        // A toggle: 1 when checked, 0 when not. A slider: the float's bits, never a decimal and never snapped (a replay hands the exact value back).
        uint32_t bits{0};
        // The EDGE: the value changed since the tick before, on a frame that was heard by exactly this tick (UIToggleComponent::changedThisTick). It is NOT "bits differs from the
        // last tick's": a value moved away and back between two ticks changed, and a value moved while nothing ticked did not change on any tick.
        bool changed{false};
        // True for a slider, false for a toggle.
        bool slider{false};

        bool operator==(const UiValue& other) const {
            return key == other.key && bits == other.bits && changed == other.changed && slider == other.slider;
        }
        bool operator!=(const UiValue& other) const { return !(*this == other); }
    };

    // --- One tick's input, as a value ---------------------------------------
    //
    // Everything above answers a question about global state that only exists
    // while the devices are being polled. A recording needs the same answers as
    // something it can keep, write to a file, and hand back to a tick that runs
    // a week later on a different machine.
    //
    // RESOLVED, not raw. The obvious alternative is to record RawInputState -
    // the keys, the buttons, the stick positions - and let replay derive the
    // rest, and it cannot work, for a reason that is easy to miss: some of what
    // a tick reads is derived per FRAME rather than per tick. MouseDelta is the
    // clear case. A frame that runs three ticks hands the same delta to all
    // three; a frame that runs none hands it to nobody. Re-deriving that on a
    // machine whose frames fall differently produces different numbers for the
    // same recording, which is a divergence nobody caused.
    //
    // So this is what the tick was actually handed, frozen. It is also why a
    // replay survives a rebind: the recording says the player moved, not that
    // they held W.
    //
    // Keyed by NAME rather than by index, because that is how the rest of this
    // file works and because an index would be a second, silent contract about
    // the order of ActionNames(). InputRecording turns names into indices when
    // it writes a file, where the saving is worth the bookkeeping.
    struct TickInput {
        std::vector<std::string> down;      // actions held for the whole tick
        std::vector<std::string> pressed;   // the latched edges this tick owns
        std::vector<std::string> released;
        std::vector<std::pair<std::string, float>> axes;
        glm::vec2 mouseDelta{0.0f};

        // WHERE the pointer is, which is a different kind of thing from the
        // delta above and is encoded differently for it.
        //
        // A LEVEL. Absent from a tick line means UNCHANGED, and the first tick
        // writes it whatever it reads. The delta's rule - skip it when it is
        // zero, because a mouse that did not move contributes nothing - is
        // exactly wrong here: a pointer that stops moving still has a position,
        // and borrowing that rule would snap it to the origin on the first
        // still tick and aim every gesture after it somewhere else.
        glm::vec2 mousePosition{0.0f};

        // The wheel, as this tick OWNS it: every notch turned since the tick
        // before, summed. Latched like the presses and for the same reason - a
        // frame can run no tick or several, and a notch turned in any frame
        // still happened, once. A DELTA like mouseDelta, so absent means zero.
        float scroll{0.0f};

        // The touches this tick was handed, in the order Input reports them.
        //
        // Absent means NO contacts. That is the common case - nobody is
        // pressing anything - so it costs nothing on almost every tick, and any
        // tick with a touch writes all of them. The other convention, unchanged,
        // would be cheaper for a finger held across many ticks and would leave
        // no way to say "they all lifted" without inventing a marker for the
        // empty list.
        std::vector<Contact> contacts;

        // WHERE THE PICTURE WAS, which a pointer position is meaningless
        // without.
        //
        // A game turns a screen position into a world one through the rectangle
        // its viewport occupies, so the same recorded pixel aims somewhere else
        // in a window of another size, or one whose panels are dragged to
        // different widths. Four floats that cost one line per session and buy
        // a recording that reproduces on a layout it was not made on.
        //
        // Plain floats and a flag rather than the ViewportInfo struct, for the
        // same reason `clicked` above is plain integers rather than an EnTT
        // type: the value passes straight through, and this file does not have
        // to learn what a UI rectangle is. RecordingSession::Step translates in
        // both directions (core/ViewportInfo.hpp), exactly as UIInput does for
        // the clicks.
        //
        // hasViewport IS NOT "the size is zero". A tick where nothing published
        // a viewport must replay as nothing published one - not as a rectangle
        // of no width, which would reach a ray cast and divide by it.
        bool hasViewport{false};
        glm::vec2 viewportMin{0.0f};
        glm::vec2 viewportSize{0.0f};
        bool pointerOverGame{false};

        // UI buttons this tick was handed, as 64-bit KEYS: a button's stable id, or
        // 2^62 plus its index for a button that has none (UIInput::ClickKeyOf).
        //
        // Plain integers rather than an EnTT type, for the reason the key codes
        // at the top of this file are plain ints whose values mirror GLFW's:
        // the value passes straight through, and nothing here has to include a
        // header describing what it means. UIInput fills this and reads it
        // back, because a click belongs to an entity and this file does not
        // know what one is.
        //
        // Here at all because a script reads clicks from inside the tick, so
        // they are part of what a tick was handed and a recording that left
        // them out would not reproduce a menu.
        //
        // Keys rather than indices because an index is a slot and slots are
        // reused: it named a different button in a process that had churned
        // before it loaded the scene. 64 bits because an id is.
        std::vector<uint64_t> clicked;

        // Which pad slots were connected when this tick was handed its input, bit i for slot i
        // (S12). Here because a game reads WHETHER a second controller exists from inside the tick
        // (PadConnected, PadMask, IsGamepadConnected), and a replay on a machine with no pad has to
        // be told what the recorded run was. A level like `down`: written to the file when it
        // changes. 0 by default (and `uiValues` after it is empty by default), so a TickInput built by hand and assigned field by field
        // still compiles and means no pad.
        uint32_t padMask{0};
        // A toggle's or a slider's VALUE as this tick was handed it, and whether it CHANGED on this tick (S14, stage 3). Plain integers for the reason `clicked` is: this file
        // knows nothing of the registry. UIInput fills the list (ValuesThisTick) and reads it back (BeginReplayedTickValues).
        //
        // One entry per toggle and per slider the world has, every tick - a LEVEL, as `down` is - so a recording that holds none has none and the file is the one it always was.
        // CANONICAL ORDER, which the file's reader produces and operator== relies on: toggles first, then sliders, each by ascending key.
        std::vector<UiValue> uiValues;

        bool operator==(const TickInput& other) const;
        bool operator!=(const TickInput& other) const { return !(*this == other); }
    };

    // What the tick about to run would read, as a value. Call after
    // BeginTickInput, which is what decides which edges this tick owns.
    //
    // Every action and axis that has a binding, including the ones that are not
    // doing anything: an absent name and a name reading zero have to be the
    // same thing on the way back in, or a replay would leave the previous
    // tick's value standing.
    static TickInput CaptureTickInput();

    // Replace the devices with a recorded tick, for the duration of that tick.
    //
    // Only the queries a simulation makes are diverted: IsDown, the two tick
    // edges, TickScroll, GetAxis, MouseDelta, MousePosition and the contacts. The raw key and button queries are NOT,
    // and that is deliberate - the editor camera, the UI canvas and ImGui all
    // read input once per frame, from OUTSIDE the tick, and a replay that fed
    // them recorded values would stop the person watching it from being able to
    // move the camera or press stop.
    //
    // Bracketed rather than latched for the same reason: live between Begin and
    // End, which is exactly the span the tick occupies, so nothing that runs
    // per frame can see a replayed value even by accident.
    static void BeginReplayedTick(const TickInput& input);
    // Also says that the tick BeginTickInput began is over, replayed or not, so it is called at the end of every tick (SetVirtualInput waits for it).
    static void EndReplayedTick();
    static bool ReplayingTick();

    static bool IsDown(const std::string& action);
    static bool WasPressed(const std::string& action);
    static bool WasReleased(const std::string& action);

    // HOLD-TO-TOGGLE (HU10). A player who cannot hold a button makes an action a switch: the level a script reads is turned over by each press of the joined device and
    // widget level (a press being a change from up to down that was observed), and the edges follow that level. It is applied where the levels are joined, before the edges
    // are latched, so a tick and a recording see the toggled action and a replay needs no setting (the recording names the switches in its header, for a reader). A frame
    // whose input is discarded (DiscardPendingTickInput: a pause, edit mode, a rewind) flips nothing; on such a frame a switch's WasPressed and WasReleased answer for
    // the key itself, so a menu still sees it, and IsDown is where the switch stands. The navigation actions are refused, and so is a name a recording
    // cannot carry (empty, or with a CR or LF). The set is the player's choice and survives ClearBindings; the switches' state does not.
    static void SetToggleActions(const std::vector<std::string>& actions);
    static std::vector<std::string> ToggleActions();   // sorted
    // Every switch off, without an edge. A key held over it is not a new press. PlayMode does this at Play and Stop.
    static void ResetToggles();

    // -1..1 for a key pair, deadzoned for a stick. Returns 0 for an unbound
    // name rather than failing, so a typo is a dead control rather than a crash.
    static float GetAxis(const std::string& axis);

    // An axis pair as one vector, for a movement or a look: GetAxis of each, with the length held to
    // at most 1 (a diagonal of two full keys is 0.7, not 1.4). Recorded, so safe in a tick.
    static glm::vec2 GetVector(const std::string& xAxis, const std::string& yAxis);

    // In a tick, and so in a recording, PointerAway() while PointerWithheld().
    static glm::vec2 MousePosition();
    static glm::vec2 MouseDelta();
    static float Scroll();

    // --- Pads: what a tick may ask ------------------------------------------
    //
    // Whether a slot has a pad, from the tick's recorded input: a replay is told what the recording
    // saw, not what is plugged in on the machine that plays it back. PadMask is bit i for slot i.
    // IsGamepadConnected is any slot. All three are TICK queries: live they read the frame's snapshot,
    // replayed the recorded padMask.
    static bool PadConnected(int slot);
    static uint32_t PadMask();
    static bool IsGamepadConnected();

    // --- Pads: FRAME level, never for a tick --------------------------------
    //
    // The device itself, live: the buttons and sticks of a slot as the polling layer last read them,
    // and whether it can rumble. For a menu, a tool or the editor's input monitor. NOT recorded and
    // answered the same during a replayed tick, so nothing that decides what the simulation does may
    // call them (a replay would read the pad of the machine it plays on). Not on the script table.
    // An out-of-range slot answers an empty, disconnected pad.
    static const RawPadState& PadDevice(int slot);

    // What a binding reads from one pad's axis right now: a stick through its dead zone, saturation and curve, a trigger as 0 to 1
    // (the number GetAxis would see from a source on that slot with a scale of 1). FRAME level like PadDevice: the live snapshot,
    // not a recorded tick, for the editor's pad monitor and a controls screen; not on the script table. 0 for a slot with no pad
    // and for a slot or an axis out of range.
    static float PadAxisValue(int slot, int padAxis);

    // --- Pads: rumble and the phone's motor, OUTPUTS ------------------------
    //
    // A request to a motor, and nothing comes back. That is the whole determinism argument: Rumble, StopRumble and Vibrate
    // return void, so no tick can branch on whether a motor exists or ran, and a replayed tick that made the same request on
    // a machine with no motor is the same tick (tests/test_pads.cpp holds it with a script that rumbles, live and replayed,
    // to one hash). Nothing here is recorded; nothing here reaches StateHash.
    //
    // Rumble asks the pad in `slot` to shake: `low` is its heavy motor and `high` its light one, 0 to 1 each, for `seconds`
    // (held to PadRumble::kMaxSeconds; a game that wants longer asks again). A later request for the slot replaces the
    // earlier. A request is DROPPED, silently, for a slot with no pad or a pad that cannot rumble, for NaN, for no length or
    // no strength (no strength is a stop), while a recorded tick is being replayed (a replay is not a player's hand: nothing
    // shakes while somebody watches one) and while live devices are ignored (a hidden run has no player).
    // The seconds are counted on the FRAME clock, from the first frame after the request, and run only while the window has
    // focus (core/PadRumble.hpp). A tick, a script or a layer may call it; so may a menu.
    static void Rumble(int slot, float low, float high, float seconds);

    // Stops one slot, or every slot for -1. A stop reaches a motor only if this process had commanded it something.
    static void StopRumble(int slot = -1);

    // The phone's own motor (Android; a no-op elsewhere), for `strength` 0 to 1 over `seconds`. The same rules as Rumble,
    // with no slot to be empty. One pending request, the newest.
    static void Vibrate(float seconds, float strength);

    // Whether the pad in `slot` has a motor the backend can drive. FRAME level, for a menu that shows or hides a "vibration"
    // option and for tools: read from the device snapshot, so it is not recorded, and a tick that asked would learn the
    // machine it runs on. Not on the script table. False for an empty slot, an out-of-range one and a hidden run.
    static bool PadCanRumble(int slot);

    // The frame pump's two halves, called by the app once a frame directly after the devices were read (PumpRumble does both).
    // AdvanceRumble moves the rumble clock to `nowSeconds` (a steady clock, any origin) and reports the slots whose command
    // changed: bit i of the result is set when out[i] is to be sent to slot i. It does not reach a device itself. A slot
    // that is not connected and able to rumble loses its request, nothing is commanded in a hidden run, and while the window
    // is not focused every commanded slot is told to stop.
    static uint32_t AdvanceRumble(double nowSeconds, RumbleCommand (&out)[Pad::kMaxPads]);
    // The pending phone vibrate, once. False when there is none.
    static bool TakeVibrate(float& seconds, float& strength);

    // What a backend can do for the pump. Either may be null. `setMotors` returns whether the device took the command (it
    // may not, and the pump asks again at the next frame a few times (PadRumble::kMaxAttempts) and then goes on: rumble is best effort); `vibrate` is the phone's own motor.
    struct RumbleSink {
        bool (*setMotors)(int slot, float low, float high){nullptr};
        void (*vibrate)(float seconds, float strength){nullptr};
    };
    // AdvanceRumble, then each changed slot to `sink.setMotors`, then a pending vibrate to `sink.vibrate` if the window has
    // focus (a phone in a pocket that lost focus is not shaken by what the game it left asked for).
    static void PumpRumble(double nowSeconds, const RumbleSink& sink);

    // ---- The pointer ------------------------------------------------------
    //
    // A REQUEST, not an action: this file cannot call GLFW and would not know
    // whether a window exists. `InputPolling` reads the effective mode once a
    // frame and applies it. Kept here anyway, rather than on the window,
    // because a script has to be able to ask - and because the arbitration
    // below is the part with a decision in it, which makes it the part worth
    // testing without a device.

    static void SetCursorMode(CursorMode mode);
    static CursorMode RequestedCursorMode();

    // The host's veto, for when something other than the game owns the mouse:
    // the editor between plays, a viewport that is not focused, a window that
    // is not focused at all. Suppressed means Normal no matter what the game
    // asked for, and un-suppressing restores the request rather than losing it,
    // so alt-tabbing away and back does not leave a game unable to look.
    //
    // A veto rather than the host calling SetCursorMode(Normal) itself: that
    // would overwrite what the game asked for, and there would be nothing left
    // to restore.
    static void SuppressCursorCapture(bool suppressed);
    static bool CursorCaptureSuppressed();

    // Whether the window has focus, reported by the polling layer each frame.
    //
    // The second veto, and the one that is a safety mechanism rather than a
    // policy: a locked pointer is invisible and cannot leave the window, so a
    // game that locks it and offers no way out would trap whoever ran it.
    // Alt-tab has to work. Defaults to true so a headless or test caller that
    // never reports focus is not silently unable to capture.
    static void SetWindowFocused(bool focused);
    static bool WindowFocused();

    // What should actually be applied to the window this frame: the request,
    // unless either veto is in force.
    static CursorMode EffectiveCursorMode();

    // Whether the engine, and not ImGui, owns the pointer's SHAPE this frame: exactly when the effective mode is not Normal.
    // ImGui's GLFW backend writes the cursor mode every frame from NewFrame (Normal, or Hidden when ImGui wants no cursor) for
    // any mode but a locked pointer, unless ImGuiConfigFlags_NoMouseCursorChange is set; so a Hidden or a Confined pointer the
    // engine applied once would be undone within the frame. The app sets that flag from this, before NewImGuiFrame
    // (core/CursorShape.hpp), and clears it in Normal so the editor keeps ImGui's text caret and resize arrows. Reads the same
    // effective mode ApplyCursorMode applies in the same iteration, so the two cannot disagree. A vetoed request is Normal.
    static bool CursorShapeIsEngineOwned();

    // ---- Typing -----------------------------------------------------------

    // The characters typed this frame, valid until the next Update. Empty on
    // almost every frame.
    static const unsigned int* TypedCharacters();
    static int TypedCharacterCount();

    // Something is accepting a typed name, so the keyboard is not the game's.
    //
    // The mirror of the cursor veto, and needed for the same reason at the
    // other end: ImGui's own io.WantTextInput only knows about ImGui's widgets,
    // so a field drawn by the engine's UI canvas is invisible to it and typing
    // "Walter" would also walk the player forward and trip every editor
    // shortcut on the way.
    //
    // While raised, KEY-derived sources contribute nothing to actions and axes.
    // Pad and mouse sources are untouched - nobody types with a thumbstick -
    // and the raw IsKeyDown/WasKeyPressed queries stay truthful, because the
    // field itself has to read Backspace through something.
    static void SetTextCaptureActive(bool active);
    static bool TextCaptureActive();

    // Focus navigation holds the game's input (S14, stage 4).
    //
    // Raised by the frame owner while the focus ring is visible and UINavigationSettings::captureGameInput is set, so that the arrow keys and D-pad that move
    // focus do not also move the player. While raised, the KEY sources and the PAD BUTTONS of every action but the six NavAction ones, and the keyboard part of every
    // axis, contribute nothing (the D-pad half of an axis bound with BindAxisPadButtons included: it is the same buttons that move focus). Not vetoed: the mouse buttons, the sticks (a pad axis), and the six navigation actions themselves. The tick reads what these answer,
    // and the tick's input is what a recording keeps, so a replay is unaffected. It is a frame-level flag set once per frame like the text capture, never recorded.
    // The press that REVEALS the ring is read before the flag goes up, so the game also hears that one press.
    static void SetNavigationCaptureActive(bool active);
    // The left stick too (UINavigationSettings::leftStick): while raised, the LeftX and LeftY sources of every action but the six NavAction ones, and of every axis,
    // contribute nothing. PadAxisValue and PadDevice, the device queries, still answer. Set and recorded as the flag above is.
    static void SetNavigationStickCapture(bool active);
    static bool NavigationCaptureActive();
    // Whether `action` is one of the six NavAction names.
    static bool IsNavigationAction(const std::string& action);
    // Binds the six navigation actions that are not bound yet and leaves any that are (a game that rebound UIAccept keeps its binding): UIUp Key::Up and Pad::DpadUp,
    // UIDown Key::Down and Pad::DpadDown, UILeft Key::Left and Pad::DpadLeft, UIRight Key::Right and Pad::DpadRight, UIAccept Key::Enter and Pad::A, UICancel
    // Key::Escape and Pad::B.
    static void EnsureNavigationBindings();

    // ---- Contacts ---------------------------------------------------------
    //
    // What the engine could not express before: `mousePosition` is ONE point,
    // so a two-finger gesture arrived as a single jittering pointer somewhere
    // between the fingers, and a machine keyed on finger index had no index to
    // key on.
    //
    // These are DERIVED, not passed through. Every frame the current snapshot
    // is compared against the previous one to work out which contacts are new,
    // which are still down, and which have just lifted - the last of which does
    // not appear in the current snapshot at all and would otherwise vanish
    // without ever reporting an end.
    //
    // Ordering: everything still down first, in the order the device reported
    // it, then everything that lifted this frame. Stable enough to iterate,
    // and not something to index into by position - use the id.

    // What a desktop reports instead of fingers: the mouse, as contact 0,
    // while its left button is held.
    //
    // Lives here rather than in the polling layer so it can be tested. Without
    // it a gesture machine written against contacts is dead code until Android
    // exists, which is the same as untested - and the day it stops being dead
    // code is the worst possible day to find out it was wrong.
    //
    // Held, not hovering. A finger that is not touching the screen is not
    // reported at all, and a contact that existed whenever the pointer was over
    // the window would make every gesture begin the moment the mouse entered
    // it. Overwrites whatever was in slot 0, so a platform that reports real
    // contacts must not call this.
    //
    // Silent while CursorCaptureSuppressed() is raised, which is the same veto
    // the cursor mode obeys and is here for the same reason: while the host
    // owns the pointer - the editor between plays, a viewport that is not
    // focused, a player who pressed Escape - a drag across an inspector field
    // is not a gesture anybody made. The mouse has that veto already; contacts
    // are a second thing derived from the mouse and would otherwise be the one
    // path around it.
    static void SynthesiseMouseContact(RawInputState& state);

    // ---- A source that is not a device ----
    // Replaces what this source held and adds its claims; call it from any point of the frame, and each press and release it makes reaches one tick, once. After
    // Update and before the ticks, or after them (a layer's OnUpdate), it takes effect at once. Inside a tick (BeginTickInput to EndReplayedTick, so a layer's
    // OnFixedUpdate) the tick in progress keeps its input and the next one is handed the word. On a frame whose input was discarded the levels follow it, no edge is
    // delivered and no switch turns. ApplyMap keeps it; ClearBindings drops it.
    static void SetVirtualInput(const VirtualInput& input, VirtualSource source = VirtualSource::Game);
    // Does this source hold any action or axis?
    static bool HasVirtualInput(VirtualSource source);
    // Every contact the devices report this frame, claimed or not (the other contact queries leave the claimed ones out).
    static const std::vector<Contact>& DeviceContacts();
    static bool ContactClaimed(int id);
    // Claims these contacts (those that are down and unclaimed) as a source's claimedContacts does, without touching what any source holds. A frame call, before the
    // ticks; inside a tick it does nothing. A claim lasts until the finger lifts.
    static void ClaimContacts(const std::vector<int>& ids);
    // Is the contact that is the pointer a claimed one? A UI must not press with it.
    static bool PointerClaimed();
    // Is the pointer's place a claimed finger's: PointerClaimed, and after that finger has lifted until the pointer moves or is pressed again (a touch screen leaves
    // it where the finger was). A frame still reads the place (MousePosition); a tick is told there is none, and a camera that edge-scrolls asks.
    static bool PointerWithheld();

    static int ContactCount();

    // By position in that list. Returns a contact with an id of -1 for an index
    // nobody has, rather than failing, so a loop that runs one past the end is
    // a contact that is not there instead of a crash.
    static Contact GetContact(int index);

    // By id, which is what a gesture machine actually holds: it decided PAN on
    // finger 1 and needs finger 1 again next frame, not "whatever is second in
    // the list now".
    static bool TryGetContact(int id, Contact& out);

    // Raw access, for the few places that legitimately want a specific key
    // rather than an action.
    static bool IsKeyDown(int key);
    static bool WasKeyPressed(int key);
    static bool IsMouseButtonDown(int button);

    // Sticks rest slightly off centre and drift with age; without a deadzone a
    // resting controller walks the player across the level.
    static constexpr float kStickDeadzone = 0.18f;

    static const std::vector<std::string>& ActionNames();
    static const std::vector<std::string>& AxisNames();

    // The binding tables themselves live entirely in the .cpp. Nothing outside
    // needs their layout, and keeping them out means adding a new source type
    // does not recompile everything that reads input.
private:
    // Whichever contact list is in force - the devices', or the recorded tick's.
    // Every public contact query goes through this, so a replay cannot reach one
    // of them and miss another.
    static const std::vector<Contact>& contactsNow();
};

} // namespace Supersonic
