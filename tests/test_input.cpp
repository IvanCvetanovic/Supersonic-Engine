// Regression tests for the input layer.
//
// The engine previously had no way for gameplay to read input at all, so every
// failure mode here is new. They are also the quiet kind: an edge that fires
// twice makes a jump double-trigger once in a while, a missing deadzone walks
// the player across the level while the controller sits on the desk, and an
// action that reads a stale frame responds one frame late in a way nobody can
// reproduce on demand.
//
// Input is deliberately GLFW-free, which is what lets this run with no window:
// the test hands over a RawInputState instead of driving real hardware.

#include "TestHarness.hpp"
#include "core/DetMath.hpp"
#include "core/Input.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <vector>
#include <utility>
#include <string>

using namespace Supersonic;

// Feeds one frame of state.
static void frame(const RawInputState& state) {
    Input::Update(state);
}

// Back to a clean slate, bindings AND devices.
//
// ClearBindings deliberately no longer touches who owns the mouse and the
// keyboard - those are not bindings, and resetting them there would mean a
// settings screen reloading the defaults released a locked pointer mid-game.
// So a suite that leaves the pointer locked has to put it back itself, through
// the same public setters a game uses.
static void reset() {
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::SetTextCaptureActive(false);
    Input::SetNavigationCaptureActive(false);

    // Two frames of nothing, so the cursor-mode rebase and the edge detection
    // both settle before the next case starts feeding real input.
    frame(RawInputState{});
    frame(RawInputState{});
}

static RawInputState withKey(int key) {
    RawInputState state{};
    state.keys[key] = true;
    return state;
}

static void testActionRespondsToItsKey() {
    reset();
    Input::BindActionKey("Jump", Key::Space);

    frame(RawInputState{});
    CHECK_MSG(!Input::IsDown("Jump"), "nothing is pressed yet");

    frame(withKey(Key::Space));
    CHECK_MSG(Input::IsDown("Jump"), "the bound key must satisfy the action");
    CHECK_MSG(Input::WasPressed("Jump"), "and register as an edge on the first frame");
}

static void testPressIsAnEdgeNotALevel() {
    // The failure this guards: a jump that fires every frame the button is held
    // rather than once when it goes down.
    reset();
    Input::BindActionKey("Jump", Key::Space);

    frame(RawInputState{});
    frame(withKey(Key::Space));
    CHECK_MSG(Input::WasPressed("Jump"), "first frame down is a press");

    frame(withKey(Key::Space));
    CHECK_MSG(Input::IsDown("Jump"), "still held");
    CHECK_MSG(!Input::WasPressed("Jump"), "but holding must NOT re-fire the press");

    frame(RawInputState{});
    CHECK_MSG(!Input::IsDown("Jump"), "released");
    CHECK_MSG(Input::WasReleased("Jump"), "and the release is its own edge");
    CHECK_MSG(!Input::WasPressed("Jump"), "a release is not a press");

    frame(RawInputState{});
    CHECK_MSG(!Input::WasReleased("Jump"), "and the release does not repeat either");
}

static void testKeyHeldAtStartupIsNotAPress() {
    // With no previous frame to compare against, every key already down when
    // the window opens would otherwise report as pressed on frame one - which
    // fires every bound action the moment the game starts.
    reset();
    Input::BindActionKey("Fire", Key::F);

    frame(withKey(Key::F));
    CHECK_MSG(Input::IsDown("Fire"), "the key is genuinely down");
    CHECK_MSG(!Input::WasPressed("Fire"), "but the first frame must not invent an edge");
}

static void testAnySourceSatisfiesAnAction() {
    reset();
    Input::BindActionKey("Fire", Key::F);
    Input::BindActionMouseButton("Fire", MouseButton::Left);
    Input::BindActionPadButton("Fire", Pad::RightBumper);

    frame(RawInputState{});

    RawInputState mouse{};
    mouse.mouseButtons[MouseButton::Left] = true;
    frame(mouse);
    CHECK_MSG(Input::IsDown("Fire"), "the mouse must satisfy it");

    RawInputState pad{};
    pad.pads[0].connected = true;
    pad.pads[0].buttons[Pad::RightBumper] = true;
    frame(pad);
    CHECK_MSG(Input::IsDown("Fire"), "and so must the gamepad");

    frame(withKey(Key::F));
    CHECK_MSG(Input::IsDown("Fire"), "and the keyboard");
}

static void testDisconnectedPadIsIgnored() {
    // Stale button bytes in a disconnected pad's state must not drive anything.
    reset();
    Input::BindActionPadButton("Fire", Pad::A);

    RawInputState state{};
    state.pads[0].connected = false;
    state.pads[0].buttons[Pad::A] = true;
    frame(state);

    CHECK_MSG(!Input::IsDown("Fire"), "a pad that is not connected cannot press anything");
}

static void testKeyAxisIsBipolar() {
    reset();
    Input::BindAxisKeys("MoveX", Key::D, Key::A);

    frame(withKey(Key::D));
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);

    frame(withKey(Key::A));
    CHECK_NEAR(Input::GetAxis("MoveX"), -1.0f);

    RawInputState both{};
    both.keys[Key::A] = true;
    both.keys[Key::D] = true;
    frame(both);
    CHECK_MSG(std::fabs(Input::GetAxis("MoveX")) < 1e-5f,
              "opposite keys held together must cancel, not pick one");
}

static void testStickDeadzone() {
    // A resting stick reads slightly off centre and drifts as it ages. Without
    // a deadzone the player walks across the level with nobody touching it.
    reset();
    Input::BindAxisPad("MoveX", Pad::LeftX);

    RawInputState resting{};
    resting.pads[0].connected = true;
    resting.pads[0].axes[Pad::LeftX] = 0.1f;   // inside the deadzone
    frame(resting);
    CHECK_MSG(std::fabs(Input::GetAxis("MoveX")) < 1e-5f, "a resting stick must read zero");

    RawInputState pushed{};
    pushed.pads[0].connected = true;
    pushed.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(pushed);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
}

static void testDeadzoneRescalesRatherThanClipping() {
    // Just past the deadzone must start near zero, not jump to the deadzone
    // value - otherwise the control snaps into motion instead of easing in.
    reset();
    Input::BindAxisPad("MoveX", Pad::LeftX);

    RawInputState state{};
    state.pads[0].connected = true;
    state.pads[0].axes[Pad::LeftX] = Input::kStickDeadzone + 0.001f;
    frame(state);

    const float value = Input::GetAxis("MoveX");
    CHECK_MSG(value > 0.0f, "just past the threshold must be live");
    CHECK_MSG(value < 0.02f, "but must start from near zero, not from the deadzone value");
}

static void testPadAxisCanBeInverted() {
    // GLFW reports stick up as negative, so the default bindings invert Y. A
    // scale that did not apply would move the player the wrong way.
    reset();
    Input::BindAxisPad("MoveY", Pad::LeftY, -1.0f);

    RawInputState state{};
    state.pads[0].connected = true;
    state.pads[0].axes[Pad::LeftY] = -1.0f;   // stick pushed up
    frame(state);

    CHECK_NEAR(Input::GetAxis("MoveY"), 1.0f);
}

static void testStrongestSourceWinsRatherThanSumming() {
    reset();
    Input::BindAxisKeys("MoveX", Key::D, Key::A);
    Input::BindAxisPad("MoveX", Pad::LeftX);

    RawInputState both{};
    both.keys[Key::D] = true;        // full deflection from the keyboard
    both.pads[0].connected = true;
    both.pads[0].axes[Pad::LeftX] = 0.5f; // half from the stick
    frame(both);

    CHECK_MSG(Input::GetAxis("MoveX") <= 1.0f + 1e-5f,
              "a key and a stick together must not exceed full deflection");
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
}

static void testUnknownNamesAreInertNotFatal() {
    reset();
    frame(RawInputState{});

    CHECK_MSG(!Input::IsDown("NoSuchAction"), "an unbound action is simply never down");
    CHECK_MSG(!Input::WasPressed("NoSuchAction"), "and never pressed");
    CHECK_NEAR(Input::GetAxis("NoSuchAxis"), 0.0f);
}

static void testMouseDeltaIsPerFrame() {
    reset();

    RawInputState first{};
    first.mousePosition = glm::vec2(100.0f, 100.0f);
    frame(first);

    RawInputState second{};
    second.mousePosition = glm::vec2(140.0f, 90.0f);
    frame(second);

    CHECK_NEAR(Input::MouseDelta().x, 40.0f);
    CHECK_NEAR(Input::MouseDelta().y, -10.0f);
    CHECK_NEAR(Input::MousePosition().x, 140.0f);

    // Standing still must report no movement, not the previous delta.
    frame(second);
    CHECK_NEAR(Input::MouseDelta().x, 0.0f);
    CHECK_NEAR(Input::MouseDelta().y, 0.0f);
}

static void testDefaultBindingsCoverTheBasics() {
    Input::LoadDefaultBindings();

    frame(RawInputState{});
    frame(withKey(Key::Space));
    CHECK_MSG(Input::WasPressed("Jump"), "Space must jump out of the box");

    frame(withKey(Key::W));
    CHECK_NEAR(Input::GetAxis("MoveY"), 1.0f);

    frame(withKey(Key::D));
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);

    CHECK_MSG(!Input::ActionNames().empty(), "the editor needs to be able to list them");
    CHECK_MSG(!Input::AxisNames().empty(), "and the axes too");
}

static void testRebindingAddsRatherThanReplaces() {
    reset();
    Input::BindActionKey("Fire", Key::F);
    Input::BindActionKey("Fire", Key::Enter);

    frame(RawInputState{});
    frame(withKey(Key::F));
    CHECK_MSG(Input::IsDown("Fire"), "the original binding still works");

    frame(withKey(Key::Enter));
    CHECK_MSG(Input::IsDown("Fire"), "and the added one does too");
}

static void testOutOfRangeCodesAreRejected() {
    reset();
    Input::BindActionKey("Bad", 99999);
    Input::BindActionKey("Bad", -5);
    Input::BindActionPadButton("Bad", 400);
    Input::BindActionMouseButton("Bad", 99);
    Input::BindAxisPad("BadAxis", 77);

    frame(RawInputState{});
    CHECK_MSG(!Input::IsDown("Bad"), "a nonsense binding must not index out of bounds");
    CHECK_NEAR(Input::GetAxis("BadAxis"), 0.0f);
}

// --- who owns the pointer ---------------------------------------------------

static void testTheCursorModeIsARequestUntilSomethingVetoesIt() {
    reset();
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Normal,
              "nothing has asked for anything yet");

    Input::SetCursorMode(CursorMode::Locked);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Locked,
              "a game that asks for a locked pointer and is not vetoed gets one");

    // The editor's veto: between plays, or with the pointer somewhere other
    // than the viewport, the editor needs a real pointer back.
    Input::SuppressCursorCapture(true);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Normal,
              "a suppressed capture is a normal pointer whatever the game asked for");
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Locked,
              "and the request survives the veto, or resuming play could not restore it");

    Input::SuppressCursorCapture(false);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Locked,
              "lifting the veto restores what was asked for rather than losing it");
}

static void testTheCursorShapeIsTheEnginesOnlyWhileTheModeIsNotNormal() {
    // THE PURE HALF OF THE ImGui FIX (S9). ImGui's GLFW backend writes the cursor mode every frame (Normal, for anything but a
    // locked pointer) unless it is told the engine owns the shape. The engine owns it exactly when the mode it is about to apply
    // is not Normal: asked for AND not vetoed, since a vetoed request is a normal pointer and the editor then needs ImGui's own
    // (a text caret over a field, the resize arrows at a panel edge). That the backend then leaves the window alone is held
    // against the real backend in test_gpupass.
    reset();
    CHECK_MSG(!Input::CursorShapeIsEngineOwned(), "nothing asked for: ImGui owns the shape, as it always did");

    Input::SetCursorMode(CursorMode::Hidden);
    CHECK_MSG(Input::CursorShapeIsEngineOwned(), "a Hidden pointer is the engine's");
    Input::SetCursorMode(CursorMode::Locked);
    CHECK_MSG(Input::CursorShapeIsEngineOwned(), "and a Locked one");
    Input::SetCursorMode(CursorMode::Confined);
    CHECK_MSG(Input::CursorShapeIsEngineOwned(), "and a Confined one: ImGui would otherwise write Normal over it and release the fence");
    Input::SetCursorMode(CursorMode::Locked);

    // Vetoed down to Normal by the host or by the window's focus: the request survives, the shape is ImGui's again.
    Input::SuppressCursorCapture(true);
    CHECK_MSG(!Input::CursorShapeIsEngineOwned() && Input::RequestedCursorMode() == CursorMode::Locked,
              "a request the host holds back leaves the shape to ImGui (the editor between plays) and is not forgotten");
    Input::SuppressCursorCapture(false);
    CHECK_MSG(Input::CursorShapeIsEngineOwned(), "lifted, it is the engine's again");
    Input::SetWindowFocused(false);
    CHECK_MSG(!Input::CursorShapeIsEngineOwned(), "an unfocused window gives the shape back as it gives the pointer back");
    Input::SetWindowFocused(true);

    // It reads the same effective mode ApplyCursorMode applies, so the two cannot disagree in one iteration.
    for (const CursorMode mode : {CursorMode::Normal, CursorMode::Hidden, CursorMode::Locked, CursorMode::Confined}) {
        Input::SetCursorMode(mode);
        for (const bool suppressed : {false, true}) {
            for (const bool focused : {false, true}) {
                Input::SuppressCursorCapture(suppressed);
                Input::SetWindowFocused(focused);
                CHECK_MSG(Input::CursorShapeIsEngineOwned() == (Input::EffectiveCursorMode() != CursorMode::Normal),
                          "owned exactly when the effective mode is not Normal");
            }
        }
    }
    reset();
}

static void testAConfinedPointerIsRequestedVetoedAndRebasedLikeTheOthers() {
    // CursorMode::Confined (S9): the pointer stays VISIBLE and is fenced inside the window (GLFW's CURSOR_CAPTURED). Everything the
    // engine arbitrates for the other two it arbitrates for this one: a request, vetoed by the host and by the window's focus
    // with the request kept; and the mode change is rebased so it cannot be a jump in the delta. What it adds is NOTHING virtual:
    // the pointer keeps its real window coordinates, so MousePosition is the raw position and no new rebase cause exists.
    reset();
    Input::SetCursorMode(CursorMode::Confined);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Confined, "asked for, focused and not vetoed: confined");
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Confined, "and asked for is what it is");

    Input::SuppressCursorCapture(true);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Normal && Input::RequestedCursorMode() == CursorMode::Confined,
              "the host's veto gives a normal pointer and keeps the request");
    Input::SuppressCursorCapture(false);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Confined, "and restores it");
    Input::SetWindowFocused(false);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Normal && Input::RequestedCursorMode() == CursorMode::Confined,
              "an unfocused window gives the pointer back, whatever GLFW does by itself on blur");
    Input::SetWindowFocused(true);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Confined, "and coming back restores the request");

    // The position is the raw one: no virtual space under a visible pointer.
    reset();
    RawInputState state{};
    state.mousePosition = glm::vec2(100.0f, 50.0f);
    frame(state);
    Input::SetCursorMode(CursorMode::Confined);
    state.mousePosition = glm::vec2(130.0f, 70.0f);
    frame(state);
    CHECK_MSG(Input::MousePosition() == glm::vec2(130.0f, 70.0f), "MousePosition is the window position as reported");
    // The frame the mode changes reports no delta (the baseline moves, as for a lock), and the next is continuous.
    CHECK_MSG(Input::MouseDelta() == glm::vec2(0.0f), "the frame a Confined request takes hold has zero delta");
    state.mousePosition = glm::vec2(135.0f, 72.0f);
    frame(state);
    CHECK_MSG(Input::MouseDelta() == glm::vec2(5.0f, 2.0f), "and the next frame is continuous: " + std::to_string(Input::MouseDelta().x));

    // Locked to Confined is a mode change as well.
    reset();
    Input::SetCursorMode(CursorMode::Locked);
    state.mousePosition = glm::vec2(400.0f, 300.0f);
    frame(state);
    state.mousePosition = glm::vec2(10.0f, 10.0f);   // a locked pointer's virtual coordinates are unrelated to a visible one's
    Input::SetCursorMode(CursorMode::Confined);
    frame(state);
    CHECK_MSG(Input::MouseDelta() == glm::vec2(0.0f), "Locked to Confined reports zero delta too");
    state.mousePosition = glm::vec2(12.0f, 13.0f);
    frame(state);
    CHECK_MSG(Input::MouseDelta() == glm::vec2(2.0f, 3.0f), "and is continuous after");

    // CONTACT 0, the mouse as a finger: made from the held left button while confined, NOT made while the HOST holds the pointer,
    // and still made while only the WINDOW is unfocused (Input::SynthesiseMouseContact gates on the host veto alone).
    reset();
    Input::SetCursorMode(CursorMode::Confined);
    RawInputState held{};
    held.mousePosition = glm::vec2(20.0f, 30.0f);
    held.mouseButtons[MouseButton::Left] = true;
    Input::SynthesiseMouseContact(held);
    CHECK_MSG(held.contactCount == 1 && held.contacts[0].position == glm::vec2(20.0f, 30.0f), "a held left button is contact 0 while confined");
    Input::SuppressCursorCapture(true);
    Input::SynthesiseMouseContact(held);
    CHECK_MSG(held.contactCount == 0, "and is not while the host owns the pointer");
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(false);
    Input::SynthesiseMouseContact(held);
    CHECK_MSG(held.contactCount == 1, "but is while only the window is unfocused: the host's veto alone gates it");
    reset();
}

static void testLosingTheWindowIsAlwaysAWayOut() {
    // The safety mechanism, not a nicety: a locked pointer is invisible and
    // cannot leave the window, so a game that locks it and offers no release
    // would trap whoever ran it. Alt-tab has to work.
    reset();
    Input::SetCursorMode(CursorMode::Locked);

    Input::SetWindowFocused(false);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Normal,
              "an unfocused window gives the pointer back");

    Input::SetWindowFocused(true);
    CHECK_MSG(Input::EffectiveCursorMode() == CursorMode::Locked,
              "and coming back re-captures, because the request was never dropped");

    // Focus defaults to true, so a headless run - which reports focus to
    // nobody - is not silently unable to capture.
    reset();
    CHECK_MSG(Input::WindowFocused(), "focus defaults to present");
}

static void testCapturingTheMouseDoesNotSnapTheView() {
    // The failure this exists for: locking the pointer teleports it - GLFW
    // swaps screen coordinates for unbounded virtual ones - and a teleport
    // differenced against last frame is a delta of several hundred pixels. The
    // camera snaps to face somewhere else entirely on the frame you capture,
    // once, which is exactly the kind of thing that gets blamed on the mouse.
    reset();

    RawInputState at{};
    at.mousePosition = glm::vec2(640.0f, 360.0f);
    frame(at);
    frame(at);
    CHECK_NEAR(Input::MouseDelta().x, 0.0f);

    Input::SetCursorMode(CursorMode::Locked);

    // The polling layer applies the mode and THEN reads the position, so the
    // first frame under the new mode already reports the new coordinate space.
    RawInputState teleported{};
    teleported.mousePosition = glm::vec2(-4211.0f, 90210.0f);
    frame(teleported);
    CHECK_MSG(Input::MouseDelta() == glm::vec2(0.0f),
              "the frame the pointer is captured must report no movement at all");

    // And the very next frame is ordinary again - the baseline moved, it was
    // not suppressed.
    RawInputState moved = teleported;
    moved.mousePosition += glm::vec2(12.0f, -7.0f);
    frame(moved);
    CHECK_NEAR(Input::MouseDelta().x, 12.0f);
    CHECK_NEAR(Input::MouseDelta().y, -7.0f);
}

static void testReleasingTheMouseDoesNotSnapEither() {
    // The same teleport in the other direction: GLFW puts the pointer back
    // where it was before the capture, which is just as far to jump.
    reset();
    Input::SetCursorMode(CursorMode::Locked);

    RawInputState virt{};
    virt.mousePosition = glm::vec2(-4211.0f, 90210.0f);
    frame(virt);
    frame(virt);

    Input::SetCursorMode(CursorMode::Normal);
    RawInputState restored{};
    restored.mousePosition = glm::vec2(640.0f, 360.0f);
    frame(restored);
    CHECK_MSG(Input::MouseDelta() == glm::vec2(0.0f),
              "releasing the pointer must not report the trip back as a look");
}

static void testAVetoedCaptureAlsoRebasesTheDelta() {
    // The veto changes the EFFECTIVE mode, which is what moves the pointer -
    // so it has to rebase too. Keying the correction off the request alone
    // would snap the view every time the editor took the mouse back.
    reset();
    Input::SetCursorMode(CursorMode::Locked);

    RawInputState virt{};
    virt.mousePosition = glm::vec2(-900.0f, 4000.0f);
    frame(virt);
    frame(virt);

    Input::SuppressCursorCapture(true);
    RawInputState back{};
    back.mousePosition = glm::vec2(200.0f, 200.0f);
    frame(back);
    CHECK_MSG(Input::MouseDelta() == glm::vec2(0.0f),
              "the editor taking the pointer back must not read as a look");
}

// --- typing, and who the keyboard belongs to --------------------------------

static void testTypedCharactersArriveAndDoNotLinger() {
    reset();

    RawInputState typed{};
    typed.textCharacters[0] = 'H';
    typed.textCharacters[1] = 0x00E9;   // e-acute, to prove this is not ASCII
    typed.textCharacterCount = 2;
    frame(typed);

    CHECK_EQ(Input::TypedCharacterCount(), 2);
    CHECK_MSG(Input::TypedCharacters()[0] == 'H', "in the order they were typed");
    CHECK_MSG(Input::TypedCharacters()[1] == 0x00E9u,
              "and as codepoints, not bytes - GLFW hands over UTF-32");

    // A frame with no typing must not repeat the last one, or a held key would
    // spell its letter forever.
    frame(RawInputState{});
    CHECK_EQ(Input::TypedCharacterCount(), 0);
}

static void testTypingDoesNotAlsoWalkThePlayer() {
    // The failure this exists for: ImGui's io.WantTextInput only knows about
    // ImGui's own widgets, so a field drawn by the engine's UI canvas is
    // invisible to it. Without a veto of our own, typing a name would spell it
    // and walk the character across the level at the same time.
    reset();
    Input::BindActionKey("Fire", Key::F);
    Input::BindAxisKeys("MoveX", Key::D, Key::A);

    RawInputState pressing{};
    pressing.keys[Key::F] = true;
    pressing.keys[Key::D] = true;
    frame(pressing);
    CHECK_MSG(Input::IsDown("Fire"), "the game has the keyboard to begin with");
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);

    Input::SetTextCaptureActive(true);
    frame(pressing);
    CHECK_MSG(!Input::IsDown("Fire"), "a bound key is a letter while something is being typed into");
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);

    // But the raw queries stay truthful: the field itself has to read Backspace
    // through something, and so does the host's Escape hatch.
    CHECK_MSG(Input::IsKeyDown(Key::D), "the key really is down and must still say so");

    Input::SetTextCaptureActive(false);
    frame(pressing);
    CHECK_MSG(Input::IsDown("Fire"), "and it comes back when the field is done with it");
}

static void testAPadStillDrivesTheGameWhileANameIsTyped() {
    // Only KEY sources are taken away. Nobody types with a thumbstick, and a
    // controller player should not have their game stop because a name box on
    // screen took focus.
    reset();
    Input::BindActionKey("Fire", Key::F);
    Input::BindActionPadButton("Fire", Pad::A);
    Input::BindActionMouseButton("Fire", MouseButton::Left);

    Input::SetTextCaptureActive(true);

    RawInputState pad{};
    pad.pads[0].connected = true;
    pad.pads[0].buttons[Pad::A] = true;
    frame(pad);
    CHECK_MSG(Input::IsDown("Fire"), "the gamepad keeps working while a name is typed");

    RawInputState mouse{};
    mouse.mouseButtons[MouseButton::Left] = true;
    frame(mouse);
    CHECK_MSG(Input::IsDown("Fire"), "and so does the mouse");
}

static void testTakingTheKeyboardIsAnEdgeLikeAnyOther() {
    // The first draft of this suppressed both edges, reasoning that a release
    // nobody performed is not a release. That is the wrong invariant to keep.
    // The LEVEL changes - the action reads false the moment the veto is up - so
    // an edge that did not fire would leave a game tracking movement by edges
    // convinced the player was still walking, with the run animation stuck
    // mid-stride for as long as the name took to type.
    reset();
    Input::BindActionKey("Walk", Key::W);

    RawInputState held{};
    held.keys[Key::W] = true;
    frame(held);
    frame(held);
    CHECK_MSG(Input::IsDown("Walk") && !Input::WasPressed("Walk"), "held, and past its press edge");

    Input::SetTextCaptureActive(true);
    frame(held);
    CHECK_MSG(!Input::IsDown("Walk"), "the action goes quiet, because W is now a letter");
    CHECK_MSG(Input::WasReleased("Walk"),
              "and says so exactly once, so a walk animation can stop");

    frame(held);
    CHECK_MSG(!Input::WasReleased("Walk"), "once, not every frame the name is being typed");

    Input::SetTextCaptureActive(false);
    frame(held);
    CHECK_MSG(Input::IsDown("Walk"), "the action comes back with the keyboard");
    CHECK_MSG(Input::WasPressed("Walk"),
              "and reports the press, because the key really is still down");
}

// --- focus navigation holds the game's input (S14, stage 4) -------------------------------------------------------------------------------

static RawInputState padWith(std::initializer_list<int> buttons) {
    RawInputState state{};
    state.pads[0].connected = true;
    for (const int button : buttons) state.pads[0].buttons[button] = true;
    return state;
}

static void testTheSixNavigationActionsAreBoundWhereTheyAreMissing() {
    reset();
    for (const char* name : {"UIUp", "UIDown", "UILeft", "UIRight", "UIAccept", "UICancel"}) {
        CHECK_MSG(Input::IsNavigationAction(name), std::string(name) + " is a navigation action");
    }
    for (const char* name : {"Jump", "UI", "uiup", "UIUpp", "", "Pause", "UIAcceptX"}) {
        CHECK_MSG(!Input::IsNavigationAction(name), std::string("'") + name + "' is not");
    }

    const size_t before = Input::ActionNames().size();
    Input::EnsureNavigationBindings();
    CHECK_MSG(Input::ActionNames().size() == before + 6, "six actions appear");
    Input::EnsureNavigationBindings();
    CHECK_MSG(Input::ActionNames().size() == before + 6, "and a second call adds none");

    struct Case { const char* action; int key; int button; };
    const Case cases[] = {{"UIUp", Key::Up, Pad::DpadUp}, {"UIDown", Key::Down, Pad::DpadDown}, {"UILeft", Key::Left, Pad::DpadLeft},
                          {"UIRight", Key::Right, Pad::DpadRight}, {"UIAccept", Key::Enter, Pad::A}, {"UICancel", Key::Escape, Pad::B}};
    for (const Case& c : cases) {
        frame(RawInputState{});
        frame(withKey(c.key));
        CHECK_MSG(Input::IsDown(c.action) && Input::WasPressed(c.action), std::string(c.action) + " answers its key");
        frame(RawInputState{});
        frame(padWith({c.button}));
        CHECK_MSG(Input::IsDown(c.action), std::string(c.action) + " answers its pad button");
        // And no other navigation action answers it.
        int down = 0;
        for (const Case& other : cases) down += Input::IsDown(other.action) ? 1 : 0;
        CHECK_MSG(down == 1, std::string(c.action) + " is the only one down");
    }
    reset();
}

static void testARebindingMadeBeforeNavigationIsKept() {
    // S12's rebinding: a game that bound UIAccept to Space has it, and the default Enter is not added beside it. The ones it did not touch are bound as usual.
    reset();
    Input::BindActionKey("UIAccept", Key::Space);
    Input::EnsureNavigationBindings();
    frame(RawInputState{});
    frame(withKey(Key::Space));
    CHECK_MSG(Input::IsDown("UIAccept"), "the game's own key still accepts");
    frame(RawInputState{});
    frame(withKey(Key::Enter));
    CHECK_MSG(!Input::IsDown("UIAccept"), "and Enter was not added to it");
    frame(RawInputState{});
    frame(padWith({Pad::A}));
    CHECK_MSG(!Input::IsDown("UIAccept"), "nor the pad's A");
    frame(withKey(Key::Down));
    CHECK_MSG(Input::IsDown("UIDown"), "while the ones it never bound are the defaults");
    reset();
}

static void testNavigationCaptureHoldsBackTheKeysAndPadButtonsOfEveryOtherAction() {
    reset();
    Input::EnsureNavigationBindings();
    Input::BindActionKey("Jump", Key::Space);
    Input::BindActionPadButton("Jump", Pad::A);
    Input::BindActionKey("Crouch", Key::LeftControl);
    Input::BindActionPadButton("Crouch", Pad::B);
    Input::BindActionMouseButton("Fire", MouseButton::Left);
    Input::BindActionKey("Fire", Key::F);

    RawInputState keys{};
    keys.keys[Key::Space] = true;
    keys.keys[Key::Down] = true;
    frame(keys);
    CHECK_MSG(Input::IsDown("Jump") && Input::IsDown("UIDown"), "before the capture the game has its key and navigation has its own");

    Input::SetNavigationCaptureActive(true);
    CHECK(Input::NavigationCaptureActive());
    frame(keys);
    CHECK_MSG(!Input::IsDown("Jump"), "while the ring shows a key of another action is the navigation's");
    CHECK_MSG(Input::IsDown("UIDown"), "and the navigation actions themselves still answer");
    CHECK_MSG(Input::WasReleased("Jump"), "the game hears the key let go, once, as it does when typing starts");
    frame(keys);
    CHECK_MSG(!Input::WasReleased("Jump"), "only once");
    CHECK_MSG(Input::IsKeyDown(Key::Space), "the raw key query stays truthful");

    // A pad button: A is Jump's and UIAccept's. The game does not get it, the navigation does.
    frame(padWith({Pad::A}));
    CHECK_MSG(!Input::IsDown("Jump") && Input::IsDown("UIAccept"), "a pad button of another action is held back and the accept still reads it");
    frame(padWith({Pad::B}));
    CHECK_MSG(!Input::IsDown("Crouch") && Input::IsDown("UICancel"), "B is Cancel's and not Crouch's while the ring shows");

    // A mouse button is the pointer's, and is not held back.
    RawInputState mouse{};
    mouse.mouseButtons[MouseButton::Left] = true;
    frame(mouse);
    CHECK_MSG(Input::IsDown("Fire"), "the mouse button of an action is not held back");
    RawInputState fireKey{};
    fireKey.keys[Key::F] = true;
    frame(fireKey);
    CHECK_MSG(!Input::IsDown("Fire"), "but the same action's key is");

    Input::SetNavigationCaptureActive(false);
    CHECK(!Input::NavigationCaptureActive());
    frame(keys);
    CHECK_MSG(Input::IsDown("Jump") && Input::WasPressed("Jump"), "and the game has its keys back, with the press it still holds");
    frame(padWith({Pad::A}));
    CHECK_MSG(Input::IsDown("Jump"), "and its pad button");
    reset();
}

static void testNavigationCaptureHoldsBackTheKeyboardOfAnAxisAndNotTheStick() {
    reset();
    Input::EnsureNavigationBindings();
    Input::BindAxisKeys("MoveX", Key::D, Key::A);
    Input::BindAxisPad("MoveX", Pad::LeftX, 1.0f);
    Input::BindAxisKeys("LookY", Key::Up, Key::Down);

    RawInputState keys{};
    keys.keys[Key::D] = true;
    keys.keys[Key::Up] = true;
    frame(keys);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    CHECK_NEAR(Input::GetAxis("LookY"), 1.0f);

    Input::SetNavigationCaptureActive(true);
    frame(keys);
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    CHECK_NEAR(Input::GetAxis("LookY"), 0.0f);
    CHECK_MSG(Input::IsDown("UIUp"), "the arrow key that is the look axis is the navigation's up while the ring shows");

    RawInputState stick{};
    stick.pads[0].connected = true;
    stick.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(stick);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);

    // A stick pushed while a key is held: the key is gone, the stick is read as it is.
    RawInputState both = stick;
    both.keys[Key::A] = true;
    frame(both);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);

    Input::SetNavigationCaptureActive(false);
    frame(keys);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    reset();
}

// The D-pad that moves focus does not also steer: an axis made of two pad buttons is held back with the keys while the ring shows, and the stick that
// shares the axis is not (S14's rule on S12's sources).
static void testNavigationCaptureHoldsBackTheDpadHalfOfAnAxisToo() {
    reset();
    Input::EnsureNavigationBindings();
    Input::BindAxisPadButtons("MoveX", Pad::DpadRight, Pad::DpadLeft);
    Input::BindAxisPad("MoveX", Pad::LeftX, 1.0f);

    RawInputState dpad{};
    dpad.pads[0].connected = true;
    dpad.pads[0].buttons[Pad::DpadRight] = true;
    frame(dpad);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);

    Input::SetNavigationCaptureActive(true);
    frame(dpad);
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    CHECK_MSG(Input::IsDown("UIRight"), "the button that is the axis is the navigation's right while the ring shows");

    RawInputState stick = dpad;
    stick.pads[0].axes[Pad::LeftX] = -1.0f;
    frame(stick);
    CHECK_NEAR(Input::GetAxis("MoveX"), -1.0f);   // the D-pad half stays held back, the stick is read as it is

    Input::SetNavigationCaptureActive(false);
    frame(dpad);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    reset();
}

static void testNavigationCaptureAndTextCaptureAreIndependentAndBothHold() {
    reset();
    Input::EnsureNavigationBindings();
    Input::BindActionKey("Fire", Key::F);
    Input::SetTextCaptureActive(true);
    frame(withKey(Key::Down));
    CHECK_MSG(!Input::IsDown("UIDown"), "typing holds back even the navigation's keys, as it always held back every key");
    Input::SetTextCaptureActive(false);
    Input::SetNavigationCaptureActive(true);
    frame(withKey(Key::F));
    CHECK_MSG(!Input::IsDown("Fire"), "the navigation capture holds the game's");
    Input::SetNavigationCaptureActive(false);
    Input::SetTextCaptureActive(false);
    frame(withKey(Key::F));
    CHECK(Input::IsDown("Fire"));
    reset();
}

static void testAReplayedTickIsNotChangedByTheNavigationCapture() {
    // The tick reads what it was handed; the veto is a live-frame flag.
    reset();
    Input::EnsureNavigationBindings();
    Input::BindActionKey("Jump", Key::Space);
    Input::SetNavigationCaptureActive(true);
    Input::TickInput recorded;
    recorded.down = {"Jump"};
    Input::BeginReplayedTick(recorded);
    CHECK_MSG(Input::IsDown("Jump"), "a replayed tick says what it recorded, with the capture up or not");
    Input::EndReplayedTick();
    reset();
}

// --- contacts ---------------------------------------------------------------
//
// The engine had ONE mouse position, so a two-finger gesture arrived as a
// single point jittering somewhere between the fingers and a machine keyed on
// finger index had no index to key on. These are the tests for the part that
// cannot come from a snapshot: which finger is new, which is still down, and
// which has just lifted - the last of which is not in the current frame at all
// and would otherwise vanish without ever reporting an end.

// A frame with the given fingers down, and nothing else.
static RawInputState touching(std::initializer_list<std::pair<int, glm::vec2>> fingers) {
    RawInputState state;
    int index = 0;
    for (const auto& [id, position] : fingers) {
        if (index >= Touch::kMaxContacts) break;
        state.contacts[index].id = id;
        state.contacts[index].position = position;
        ++index;
    }
    state.contactCount = index;
    return state;
}

static void testAFingerThatJustLandedBegins() {
    reset();
    frame(touching({}));
    frame(touching({{0, glm::vec2(100.0f, 200.0f)}}));

    CHECK_EQ(Input::ContactCount(), 1);
    Contact contact;
    CHECK_MSG(Input::TryGetContact(0, contact), "finger 0 must be findable by its id");
    CHECK(contact.phase == ContactPhase::Began);
    CHECK_NEAR(contact.position.x, 100.0f);

    // Zero, not the distance from wherever the last finger lifted. A gesture
    // that measures movement from the first frame of a touch measures it from
    // here, and a threshold crossed on frame one is a gesture decided before
    // anybody moved.
    CHECK_NEAR(contact.delta.x, 0.0f);
    CHECK_NEAR(contact.delta.y, 0.0f);
}

static void testAFingerThatStaysDownMovesAndCarriesItsDelta() {
    reset();
    frame(touching({{0, glm::vec2(100.0f, 200.0f)}}));
    frame(touching({{0, glm::vec2(112.0f, 195.0f)}}));

    Contact contact;
    CHECK(Input::TryGetContact(0, contact));
    CHECK(contact.phase == ContactPhase::Moved);
    CHECK_NEAR(contact.delta.x, 12.0f);
    CHECK_NEAR(contact.delta.y, -5.0f);
}

static void testAFingerThatHasNotMovedIsStillMovedRatherThanStationary() {
    // "Stationary" is a threshold question and the threshold belongs to
    // whoever is asking: a 12px hold test and a 2px one disagree about the same
    // frame, and neither answer belongs in the engine. Moved with a zero delta
    // says what happened and lets the asker decide what it means.
    reset();
    frame(touching({{0, glm::vec2(100.0f, 200.0f)}}));
    frame(touching({{0, glm::vec2(100.0f, 200.0f)}}));

    Contact contact;
    CHECK(Input::TryGetContact(0, contact));
    CHECK(contact.phase == ContactPhase::Moved);
    CHECK_NEAR(contact.delta.x, 0.0f);
}

static void testALiftedFingerIsReportedOnceAndThenGone() {
    // The case a snapshot cannot express. The finger is not in this frame's
    // state at all, so without synthesising it here a gesture that ends on
    // release never ends: the machine sits in PAN forever with nothing moving.
    reset();
    frame(touching({{0, glm::vec2(100.0f, 200.0f)}}));
    frame(touching({{0, glm::vec2(150.0f, 200.0f)}}));
    frame(touching({}));

    CHECK_EQ(Input::ContactCount(), 1);
    Contact contact;
    CHECK_MSG(Input::TryGetContact(0, contact), "the lift must be reported");
    CHECK(contact.phase == ContactPhase::Ended);

    // At the last place it was seen, not at the origin.
    CHECK_NEAR(contact.position.x, 150.0f);

    // And exactly once. An end that repeats fires whatever the release does -
    // a unit order, a shot - every frame until the next touch.
    frame(touching({}));
    CHECK_EQ(Input::ContactCount(), 0);
}

static void testTwoFingersAreTwoContactsWithTheirOwnDeltas() {
    // The whole reason this exists. One mousePosition cannot say that finger 0
    // went left while finger 1 went right, which is the difference between a
    // pan and a pinch.
    reset();
    frame(touching({{0, glm::vec2(100.0f, 100.0f)}, {1, glm::vec2(300.0f, 100.0f)}}));
    frame(touching({{0, glm::vec2(80.0f, 100.0f)}, {1, glm::vec2(320.0f, 100.0f)}}));

    CHECK_EQ(Input::ContactCount(), 2);

    Contact first, second;
    CHECK(Input::TryGetContact(0, first));
    CHECK(Input::TryGetContact(1, second));
    CHECK_NEAR(first.delta.x, -20.0f);
    CHECK_NEAR(second.delta.x, 20.0f);
}

static void testASecondFingerBeginsWhileTheFirstKeepsMoving() {
    // The phases are per contact, not per frame. A machine that reads "this
    // frame is a Began frame" and applies it to everything restarts the pan the
    // moment a second finger lands.
    reset();
    frame(touching({{0, glm::vec2(100.0f, 100.0f)}}));
    frame(touching({{0, glm::vec2(110.0f, 100.0f)}, {1, glm::vec2(300.0f, 100.0f)}}));

    Contact first, second;
    CHECK(Input::TryGetContact(0, first));
    CHECK(Input::TryGetContact(1, second));
    CHECK(first.phase == ContactPhase::Moved);
    CHECK(second.phase == ContactPhase::Began);
    CHECK_NEAR(first.delta.x, 10.0f);
    CHECK_NEAR(second.delta.x, 0.0f);
}

static void testAnIdIsFollowedRatherThanAPositionInTheList() {
    // Devices do not promise an order, and a finger that lifts closes a gap.
    // A machine that decided PAN on "the second contact" would be panning with
    // a different finger the moment the first one lifted; one that decided on
    // finger 1 still has finger 1.
    reset();
    frame(touching({{0, glm::vec2(100.0f, 100.0f)}, {1, glm::vec2(300.0f, 100.0f)}}));
    // Same two fingers, reported the other way round, and one has moved.
    frame(touching({{1, glm::vec2(340.0f, 100.0f)}, {0, glm::vec2(100.0f, 100.0f)}}));

    Contact tracked;
    CHECK(Input::TryGetContact(1, tracked));
    CHECK_NEAR(tracked.delta.x, 40.0f);
    CHECK(tracked.phase == ContactPhase::Moved);
}

static void testAnUnknownIdIsAbsentRatherThanWrong() {
    reset();
    frame(touching({{0, glm::vec2(100.0f, 100.0f)}}));

    Contact contact;
    CHECK_MSG(!Input::TryGetContact(7, contact), "a finger nobody is touching with must not be found");

    // And an index past the end is a contact that is not there, not a crash:
    // a loop that runs one too far is an ordinary bug and should behave like
    // one.
    CHECK_EQ(Input::GetContact(5).id, -1);
    CHECK_EQ(Input::GetContact(-1).id, -1);
}

static void testAFrameWithNoContactsChangesNothingElse() {
    // The control, and the promise every existing caller depends on: a snapshot
    // that never fills these in is the engine that existed before they did.
    reset();
    RawInputState state;
    state.mousePosition = glm::vec2(42.0f, 43.0f);
    state.mouseButtons[MouseButton::Left] = true;
    frame(state);

    CHECK_EQ(Input::ContactCount(), 0);
    CHECK_MSG(Input::IsMouseButtonDown(MouseButton::Left), "the mouse must be unaffected");
    CHECK_NEAR(Input::MousePosition().x, 42.0f);
}

static void testACountLargerThanTheFilledSlotsProducesNoPhantomFinger() {
    // A platform layer that sets the count before filling the array leaves
    // empty slots behind it. Those hold an id of -1, and a phantom finger at
    // the origin would begin a gesture nobody started.
    reset();
    RawInputState state;
    state.contacts[0].id = 0;
    state.contacts[0].position = glm::vec2(100.0f, 100.0f);
    state.contactCount = 4;
    frame(state);

    CHECK_EQ(Input::ContactCount(), 1);
    CHECK_EQ(Input::GetContact(0).id, 0);
}

static void testACountBeyondTheArrayIsClampedRatherThanReadPast() {
    reset();
    RawInputState state;
    for (int i = 0; i < Touch::kMaxContacts; ++i) {
        state.contacts[i].id = i;
        state.contacts[i].position = glm::vec2(static_cast<float>(i), 0.0f);
    }
    state.contactCount = Touch::kMaxContacts + 40;
    frame(state);

    CHECK_EQ(Input::ContactCount(), Touch::kMaxContacts);
}

static void testTheMouseIsContactZeroForAsLongAsItIsHeld() {
    // The desktop path, end to end. Without it a gesture machine written
    // against contacts is dead code until Android exists, which is the same as
    // untested - and the day it stops being dead code is the worst possible day
    // to find out it was wrong.
    reset();

    RawInputState hovering;
    hovering.mousePosition = glm::vec2(50.0f, 50.0f);
    Input::SynthesiseMouseContact(hovering);
    frame(hovering);
    CHECK_MSG(Input::ContactCount() == 0,
              "hovering is not touching; a contact here begins every gesture on entry");

    RawInputState pressed;
    pressed.mousePosition = glm::vec2(50.0f, 50.0f);
    pressed.mouseButtons[MouseButton::Left] = true;
    Input::SynthesiseMouseContact(pressed);
    frame(pressed);
    Contact contact;
    CHECK(Input::TryGetContact(0, contact));
    CHECK(contact.phase == ContactPhase::Began);

    RawInputState dragged;
    dragged.mousePosition = glm::vec2(62.0f, 50.0f);
    dragged.mouseButtons[MouseButton::Left] = true;
    Input::SynthesiseMouseContact(dragged);
    frame(dragged);
    CHECK(Input::TryGetContact(0, contact));
    CHECK(contact.phase == ContactPhase::Moved);

    // Twelve pixels, which is the threshold Wolf Brigade's gesture machine
    // arbitrates a marquee against a pan on. It reads that from here.
    CHECK_NEAR(contact.delta.x, 12.0f);

    RawInputState released;
    released.mousePosition = glm::vec2(62.0f, 50.0f);
    Input::SynthesiseMouseContact(released);
    frame(released);
    CHECK(Input::TryGetContact(0, contact));
    CHECK(contact.phase == ContactPhase::Ended);
    CHECK_NEAR(contact.position.x, 62.0f);
}

static void testTheHostOwningThePointerMeansNoContacts() {
    // Layers only update in play mode, so an editor gizmo drag reaches nothing
    // today. That is a fact about SupersonicApp, not about this file, and the
    // failure it would cause is nasty enough to guard here: a drag across an
    // inspector field WHILE PLAYING is a marquee the player never drew.
    //
    // The mouse already has this veto. Contacts are a second thing derived from
    // the mouse and would otherwise be the one path around it.
    reset();
    Input::SuppressCursorCapture(true);

    RawInputState held;
    held.mousePosition = glm::vec2(400.0f, 300.0f);
    held.mouseButtons[MouseButton::Left] = true;
    Input::SynthesiseMouseContact(held);
    frame(held);
    CHECK_EQ(Input::ContactCount(), 0);

    // And the moment the host gives it back, without needing a fresh press:
    // the finger begins now, which is the only honest answer - nothing saw the
    // press that started it.
    Input::SuppressCursorCapture(false);
    Input::SynthesiseMouseContact(held);
    frame(held);
    Contact contact;
    CHECK(Input::TryGetContact(0, contact));
    CHECK(contact.phase == ContactPhase::Began);

    Input::SuppressCursorCapture(false);
}

// --- input edges for the fixed tick ---------------------------------------
//
// WasPressed answers "since the last FRAME", which is right for the camera and
// the UI and wrong for anything on the simulation tick, in two directions at
// once. A tick rate below the frame rate means some frames run no tick at all,
// and a press during one of those is gone before a script could see it: a
// dropped jump, on a fast machine, occasionally. A frame running late runs
// several ticks, and a frame-scoped press is reported to every one of them: one
// keystroke, three shots.

static void testAPressSurvivesUntilATickConsumesIt() {
    reset();
    Input::BindActionKey("Fire", Key::Space);
    // An idle frame first. An action observed for the very first time is seeded
    // with whatever it currently reads, so binding and pressing in one frame is
    // deliberately NOT an edge - see the note beside try_emplace in Input.cpp.
    frame(RawInputState{});
    Input::BeginTickInput();

    const RawInputState down = withKey(Key::Space);
    frame(down);   // the frame the key went down

    // Several frames pass with no tick - a 20 Hz simulation on a 144 Hz
    // display does this six times out of seven.
    frame(down);
    frame(down);

    // The first tick to ask still sees it.
    Input::BeginTickInput();
    CHECK_MSG(Input::TickWasPressed("Fire"),
              "a press that happened between ticks is not lost");
}

static void testOnlyOneTickSeesAGivenPress() {
    reset();
    Input::BindActionKey("Fire", Key::Space);
    // An idle frame first. An action observed for the very first time is seeded
    // with whatever it currently reads, so binding and pressing in one frame is
    // deliberately NOT an edge - see the note beside try_emplace in Input.cpp.
    frame(RawInputState{});
    Input::BeginTickInput();

    const RawInputState down = withKey(Key::Space);
    frame(down);

    Input::BeginTickInput();
    CHECK_MSG(Input::TickWasPressed("Fire"), "the first tick of the frame sees it");

    // A frame running late runs several ticks. The rest must see nothing, or
    // one keystroke fires as many shots as the machine happened to be behind.
    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasPressed("Fire"), "and the second tick does not");
    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasPressed("Fire"), "and neither does the third");
}

static void testATickNeverSeesAPressThatDidNotHappen() {
    reset();
    Input::BindActionKey("Fire", Key::Space);
    // An idle frame first. An action observed for the very first time is seeded
    // with whatever it currently reads, so binding and pressing in one frame is
    // deliberately NOT an edge - see the note beside try_emplace in Input.cpp.
    frame(RawInputState{});
    Input::BeginTickInput();

    frame(RawInputState{});
    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasPressed("Fire"), "nothing was pressed, nothing is reported");

    // Held down is not pressed again. An action that reported its edge on every
    // tick while the key was held would fire continuously.
    const RawInputState down = withKey(Key::Space);
    frame(down);
    Input::BeginTickInput();
    CHECK_MSG(Input::TickWasPressed("Fire"), "the edge fires once");

    frame(down);
    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasPressed("Fire"), "and holding is not pressing again");
}

static void testAReleaseIsLatchedTheSameWay() {
    reset();
    Input::BindActionKey("Fire", Key::Space);
    // An idle frame first. An action observed for the very first time is seeded
    // with whatever it currently reads, so binding and pressing in one frame is
    // deliberately NOT an edge - see the note beside try_emplace in Input.cpp.
    frame(RawInputState{});
    Input::BeginTickInput();

    const RawInputState down = withKey(Key::Space);
    frame(down);
    Input::BeginTickInput();

    frame(RawInputState{});
    frame(RawInputState{});   // a frame with no tick in between

    Input::BeginTickInput();
    CHECK_MSG(Input::TickWasReleased("Fire"), "the release survived to the next tick");
    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasReleased("Fire"), "and only one tick saw it");
}

static void testEdgesNobodyIsComingForAreDropped() {
    // The latch holds a press until a tick asks for it, and the only thing that
    // asks is the tick loop - which runs only while the scene is simulating.
    // Input keeps being polled the whole time it is not: in the editor, while
    // paused, on a menu. Those presses did not go anywhere, they QUEUED, and
    // the first tick after Play was handed all of them at once.
    //
    // What that looks like is a character jumping and firing on the first frame
    // of Play from keys touched a minute earlier while the scene was being
    // authored.
    reset();
    Input::BindActionKey("Fire", Key::Space);
    frame(RawInputState{});
    Input::BeginTickInput();

    // A press while nothing is ticking - the editor, say.
    frame(withKey(Key::Space));

    // The host notices no tick is coming and says so, once per frame, exactly
    // as the frame loop does while not simulating.
    Input::DiscardPendingTickInput();

    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasPressed("Fire"),
              "a press made while nothing was ticking does not arrive later");

    // And the latch still works afterwards: dropping what nobody wanted must
    // not break the thing it is part of.
    frame(RawInputState{});
    frame(withKey(Key::Space));
    Input::BeginTickInput();
    CHECK_MSG(Input::TickWasPressed("Fire"), "a press made while ticking still arrives");
}

static void testDiscardingLeavesTheRunningTicksOwnEdgesAlone() {
    // The pending set and the set a tick is currently reading are two different
    // things. Dropping the second would mean a tick that had already been given
    // a press could lose it half way through its own update, which is a far
    // stranger bug than the one being fixed.
    reset();
    Input::BindActionKey("Fire", Key::Space);
    frame(RawInputState{});
    Input::BeginTickInput();

    frame(withKey(Key::Space));
    Input::BeginTickInput();
    CHECK_MSG(Input::TickWasPressed("Fire"), "this tick owns the press");

    Input::DiscardPendingTickInput();
    CHECK_MSG(Input::TickWasPressed("Fire"), "and still owns it after the drop");
}

// The wheel on the tick. Input::Scroll() is the frame's wheel, and it fails a
// tick in the two ways WasPressed does: a notch turned in a frame that ran no
// tick is never seen, and one turned in a frame that ran three is seen three
// times - a zoom that jumps by however far behind the machine happened to be.

static RawInputState withScroll(float notches) {
    RawInputState state{};
    state.scroll = notches;
    return state;
}

static void testTheWheelIsHandedToOneTickLikeAPress() {
    reset();
    frame(RawInputState{});
    Input::BeginTickInput();

    // Two frames turn it and no tick runs between them.
    frame(withScroll(1.0f));
    frame(withScroll(2.0f));
    frame(RawInputState{});

    Input::BeginTickInput();
    CHECK_NEAR(Input::TickScroll(), 3.0f);   // every notch since the last tick
    Input::BeginTickInput();
    CHECK_NEAR(Input::TickScroll(), 0.0f);   // and only one tick gets them
}

static void testAWheelTurnedWhileNothingTicksIsDropped() {
    // The editor, a menu, a paused game: nothing is ticking, so nothing is
    // coming for the notches, and the first tick after Play must not be handed
    // a zoom made a minute earlier.
    reset();
    frame(RawInputState{});
    Input::BeginTickInput();

    frame(withScroll(4.0f));
    Input::DiscardPendingTickInput();
    Input::BeginTickInput();
    CHECK_NEAR(Input::TickScroll(), 0.0f);

    frame(withScroll(-1.0f));
    Input::BeginTickInput();
    CHECK_NEAR(Input::TickScroll(), -1.0f);
}

// The mouse's movement on the tick, latched like the wheel beside it. MouseDelta() is the
// FRAME's difference of two pointer positions - right for the editor camera, which reads it
// once a frame - and wrong on the tick in the same two ways: a frame that runs no tick
// throws its movement away, and a frame that runs three hands the same movement to all
// three, so a look script on a 144 Hz display turned at a fraction of its speed and on a
// 30 fps one turned twice as far per pixel. Three ticks of one frame must share ONE frame's
// movement, once; two frames before one tick must hand that tick both.

static RawInputState pointerAtPosition(float x, float y) {
    RawInputState state{};
    state.mousePosition = glm::vec2(x, y);
    return state;
}

static void testTheMouseDeltaIsHandedToOneTickLikeTheWheel() {
    reset();
    frame(pointerAtPosition(100.0f, 100.0f));
    Input::BeginTickInput();
    Input::BeginTickInput();   // whatever the baseline frame left behind is gone

    // Two frames move the pointer and no tick runs between them.
    frame(pointerAtPosition(110.0f, 100.0f));
    frame(pointerAtPosition(130.0f, 90.0f));
    frame(pointerAtPosition(130.0f, 90.0f));   // and a still frame after them

    Input::BeginTickInput();
    CHECK_NEAR(Input::TickMouseDelta().x, 30.0f);    // every pixel since the last tick
    CHECK_NEAR(Input::TickMouseDelta().y, -10.0f);
    CHECK_MSG(Input::MouseDelta() == glm::vec2(0.0f),
              "the frame's delta is the still frame's, which is what the editor camera reads");

    Input::BeginTickInput();
    CHECK_MSG(Input::TickMouseDelta() == glm::vec2(0.0f), "and only one tick gets them");
    Input::BeginTickInput();
    CHECK_MSG(Input::TickMouseDelta() == glm::vec2(0.0f), "not the third either");
}

static void testOneFramesMovementIsNotRepeatedByEveryTickOfTheFrame() {
    reset();
    frame(pointerAtPosition(0.0f, 0.0f));
    Input::BeginTickInput();

    frame(pointerAtPosition(12.0f, 0.0f));

    // A frame that runs three ticks. MouseDelta() would say 12 three times; the movement
    // happened once.
    float total = 0.0f;
    for (int tick = 0; tick < 3; ++tick) {
        Input::BeginTickInput();
        total += Input::TickMouseDelta().x;
        CHECK_NEAR(Input::MouseDelta().x, 12.0f);
    }
    CHECK_NEAR(total, 12.0f);
}

static void testMouseMovementNothingTicksForIsDropped() {
    // The editor, a menu, a paused game: nothing is coming for the movement, and the first
    // tick after Play must not turn the camera by what the pointer did a minute ago.
    reset();
    frame(pointerAtPosition(0.0f, 0.0f));
    Input::BeginTickInput();

    frame(pointerAtPosition(500.0f, 20.0f));
    Input::DiscardPendingTickInput();
    Input::BeginTickInput();
    CHECK_MSG(Input::TickMouseDelta() == glm::vec2(0.0f), "movement made while nothing ticked is gone");

    frame(pointerAtPosition(505.0f, 20.0f));
    Input::BeginTickInput();
    CHECK_NEAR(Input::TickMouseDelta().x, 5.0f);   // and the latch still works afterwards
}

static void testTheTickMouseDeltaFollowsAReplayedTickAndIsWhatARecordingKeeps() {
    reset();
    frame(pointerAtPosition(0.0f, 0.0f));
    Input::BeginTickInput();

    // A live tick that is handed 7 pixels: the capture stores THIS TICK'S movement. Before,
    // it stored the frame's, which is the number the second tick of a two-tick frame would
    // have stored again.
    frame(pointerAtPosition(7.0f, -3.0f));
    Input::BeginTickInput();
    const Input::TickInput first = Input::CaptureTickInput();
    CHECK_NEAR(first.mouseDelta.x, 7.0f);
    Input::BeginTickInput();   // the second tick of the same frame: the frame's 7 is spent
    const Input::TickInput second = Input::CaptureTickInput();
    CHECK_MSG(second.mouseDelta == glm::vec2(0.0f), "the recording stores each tick's own movement");

    // Replayed: the recorded value stands in for the devices, and nothing live leaks in.
    Input::TickInput recorded;
    recorded.mouseDelta = glm::vec2(-4.0f, 9.0f);
    frame(pointerAtPosition(900.0f, 900.0f));
    Input::BeginReplayedTick(recorded);
    CHECK_NEAR(Input::TickMouseDelta().x, -4.0f);
    CHECK_NEAR(Input::TickMouseDelta().y, 9.0f);
    Input::EndReplayedTick();
    CHECK_MSG(Input::TickMouseDelta() != glm::vec2(-4.0f, 9.0f),
              "a replayed tick does not leave its value standing afterwards");
}

// --- A hidden run reads no live devices ------------------------------------
//
// GLFW answers the cursor position from the OS pointer and XInput answers the
// pad whether or not the window is focused or shown, so a --hidden capture
// followed the mouse and the controller of whoever was at the desk.

static void testAHiddenRunIgnoresThePointerAndThePadItIsHanded() {
    reset();
    Input::LoadDefaultBindings();

    // What the devices report on a desk somebody is using: the pointer over
    // the window, a pad with A held and the left stick pushed, the left
    // button down, a wheel notch and a typed letter.
    RawInputState desk;
    desk.mousePosition = glm::vec2(500.0f, 300.0f);
    desk.mouseButtons[MouseButton::Left] = true;
    desk.pads[0].connected = true;
    desk.pads[0].buttons[Pad::A] = true;
    desk.pads[0].axes[Pad::LeftX] = 1.0f;
    desk.keys[Key::Space] = true;
    desk.scroll = 1.0f;
    desk.textCharacters[0] = 'w';
    desk.textCharacterCount = 1;
    Input::SynthesiseMouseContact(desk);

    // The control: without the flag all of it arrives.
    frame(desk);
    CHECK(Input::IsGamepadConnected());
    CHECK(Input::IsDown("Jump"));
    CHECK_NEAR(Input::MousePosition().x, 500.0f);

    Input::IgnoreLiveDevices(true);
    CHECK(Input::LiveDevicesIgnored());
    frame(desk);
    CHECK_MSG(!Input::IsGamepadConnected(), "a hidden run has no pad");
    CHECK_MSG(!Input::IsDown("Jump"), "nor anything held, by any binding");
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    CHECK_MSG(Input::MousePosition() == Input::PointerAway(), "the pointer is away");
    CHECK_MSG(Input::PointerAway().x < 0.0f && Input::PointerAway().y < 0.0f,
              "which is outside the window");
    CHECK_NEAR(Input::Scroll(), 0.0f);
    CHECK_EQ(Input::TypedCharacterCount(), 0);

    // And stays there while the person's mouse moves: no delta follows it.
    // The held button makes no contact either - the one the control frame
    // began was reported Ended on the frame above, and is gone now.
    RawInputState moved = desk;
    moved.mousePosition = glm::vec2(900.0f, 40.0f);
    frame(moved);
    CHECK_NEAR(Input::MouseDelta().x, 0.0f);
    CHECK_NEAR(Input::MouseDelta().y, 0.0f);
    CHECK_MSG(Input::MousePosition() == Input::PointerAway(), "still away");
    CHECK_EQ(Input::ContactCount(), 0);

    // Off again, the devices are read as before.
    Input::IgnoreLiveDevices(false);
    frame(moved);
    CHECK_NEAR(Input::MousePosition().x, 900.0f);
    CHECK(Input::IsGamepadConnected());

    reset();
}

// =============================================================================
// S12: pads. Four slots, bindings that name a slot, stick and trigger processing.
// =============================================================================

static bool sameBits(float a, float b) {
    std::uint32_t x = 0, y = 0;
    std::memcpy(&x, &a, sizeof x);
    std::memcpy(&y, &b, sizeof y);
    return x == y;
}

// ---- begin oldapi
// Everything between these markers compiles against the engine as it was before S12 (a scratch
// build swaps the three RawInputState field names back), which is how the failing-first run and
// the bit-for-bit guard were taken against the old Input.cpp.

static RawInputState padOne() {
    RawInputState state{};
    state.pads[0].connected = true;
    return state;
}

// A copy of the arithmetic Input.cpp evaluated before S12, written out here so that the guard
// below compares the new code with the OLD numbers and not with itself.
static float oldDeadzone(float value) {
    const float magnitude = std::fabs(value);
    if (magnitude <= Input::kStickDeadzone) return 0.0f;
    const float scaled = (magnitude - Input::kStickDeadzone) / (1.0f - Input::kStickDeadzone);
    return value < 0.0f ? -scaled : scaled;
}

static float oldAxis(float keyboard, bool connected, float rawPad, float scale) {
    const float pad = connected ? oldDeadzone(rawPad) * scale : 0.0f;
    const float result = std::fabs(pad) > std::fabs(keyboard) ? pad : keyboard;
    return std::clamp(result, -1.0f, 1.0f);
}

static void testAPressThatCameAndWentBetweenTwoSnapshotsIsOneFrameDownUnderALimit() {
    // What the desktop poll misses in a long frame, and records so that it can be added while a frame limit is in force.
    reset();
    Input::BindActionKey("Jump", Key::Space);
    Input::BindActionMouseButton("Fire", MouseButton::Left);
    frame(RawInputState{});

    PressLatch latch;
    latch.SetKeeping(true);
    latch.PressKey(Key::Space);
    latch.PressMouseButton(MouseButton::Left);

    // Both were up again by the poll, which saw nothing but a key still held.
    RawInputState polled = withKey(Key::W);
    latch.Drain(polled);
    CHECK(polled.keys[Key::W] && polled.keys[Key::Space] && polled.mouseButtons[MouseButton::Left]);
    // The click is a contact too, made from the button after the record is added.
    Input::SynthesiseMouseContact(polled);
    CHECK_EQ(polled.contactCount, 1);

    frame(polled);
    CHECK(Input::WasPressed("Jump"));
    CHECK(Input::WasPressed("Fire"));

    // A tick that comes later still gets the press, as any press.
    Input::BeginTickInput();
    CHECK(Input::TickWasPressed("Jump"));
    CHECK(Input::TickWasPressed("Fire"));
    Input::EndReplayedTick();

    // The next snapshot is the devices alone, the record having been emptied: released, once, the frame after.
    RawInputState next = withKey(Key::W);
    latch.Drain(next);
    CHECK_MSG(!next.keys[Key::Space] && !next.mouseButtons[MouseButton::Left], "once only");
    frame(next);
    CHECK(Input::WasReleased("Jump") && !Input::IsDown("Jump"));
    CHECK(Input::WasReleased("Fire") && !Input::IsDown("Fire"));
    reset();
}

static void testWithNoLimitThePressRecordAddsNothingAndIsStillEmptied() {
    // Without a limit the snapshot is the levels the devices hold, as it always was, and the record does not pile up to turn
    // into presses the day a limit arrives.
    PressLatch latch;
    latch.PressKey(Key::Space);
    latch.PressMouseButton(MouseButton::Left);
    RawInputState unlimited = withKey(Key::W);
    latch.Drain(unlimited);
    CHECK(unlimited.keys[Key::W]);
    CHECK(!unlimited.keys[Key::Space] && !unlimited.mouseButtons[MouseButton::Left]);
    CHECK_MSG(!latch.keys[Key::Space] && !latch.mouseButtons[MouseButton::Left], "emptied");
    latch.SetKeeping(true);
    RawInputState later{};
    latch.Drain(later);
    CHECK(!later.keys[Key::Space] && !later.mouseButtons[MouseButton::Left]);
}

static void testThePressRecordTakesNothingAwayAndIgnoresCodesOutOfRange() {
    // A key held stays held whatever the record says, and GLFW reports a key it has no name for as -1: nothing outside the
    // ranges is written anywhere, and the ends of both ranges are in them.
    PressLatch odd;
    odd.SetKeeping(true);
    odd.PressKey(-1);
    odd.PressKey(Key::Last + 1);
    odd.PressMouseButton(-1);
    odd.PressMouseButton(MouseButton::Count);
    RawInputState held = withKey(Key::A);
    odd.Drain(held);
    bool anyKey = false;
    for (int key = 0; key <= Key::Last; ++key) anyKey = anyKey || (held.keys[key] && key != Key::A);
    bool anyButton = false;
    for (const bool down : held.mouseButtons) anyButton = anyButton || down;
    CHECK(held.keys[Key::A] && !anyKey && !anyButton);

    odd.PressKey(0);
    odd.PressKey(Key::Last);
    odd.PressMouseButton(MouseButton::Count - 1);
    RawInputState ends{};
    odd.Drain(ends);
    CHECK(ends.keys[0] && ends.keys[Key::Last] && ends.mouseButtons[MouseButton::Count - 1]);
}

static void testAReTapOfAKeyTheLastSnapshotReportedDownDoesNotHoldItDown() {
    // Held at one poll, then let go, tapped and let go again before the next: the device is up at the second poll. The record adds nothing for a code
    // the last snapshot reported down, so the release is seen there and not a frame later.
    reset();
    Input::BindActionKey("Jump", Key::Space);
    Input::BindActionMouseButton("Fire", MouseButton::Left);
    frame(RawInputState{});

    PressLatch latch;
    latch.SetKeeping(true);
    RawInputState held = withKey(Key::Space);
    held.mouseButtons[MouseButton::Left] = true;
    latch.Drain(held);
    frame(held);
    CHECK(Input::IsDown("Jump") && Input::IsDown("Fire"));

    latch.PressKey(Key::Space);
    latch.PressMouseButton(MouseButton::Left);
    RawInputState up{};
    latch.Drain(up);
    CHECK(!up.keys[Key::Space] && !up.mouseButtons[MouseButton::Left]);
    frame(up);
    CHECK(Input::WasReleased("Jump") && !Input::IsDown("Jump"));
    CHECK(Input::WasReleased("Fire") && !Input::IsDown("Fire"));

    // Released, the next tap is a press again.
    latch.PressKey(Key::Space);
    RawInputState again{};
    latch.Drain(again);
    frame(again);
    CHECK(Input::WasPressed("Jump"));

    // The same after a tap the record itself reported down: a second tap before the next poll does not hold it for a second frame.
    latch.PressKey(Key::Space);
    RawInputState twice{};
    latch.Drain(twice);
    CHECK(!twice.keys[Key::Space]);
    reset();
}

static void testAPressFromTheLastLimitedWaitIsKeptByThePollAfterTheLimitGoesOff() {
    // The app applies SetFrameRateLimit(0) before it pumps the events, so what was pressed during the last limited frame's wait is delivered with
    // the limit already off. The poll that reads those events still reports it, and the polls after it are unlimited ones.
    PressLatch latch;
    latch.SetKeeping(true);
    RawInputState limited{};
    latch.Drain(limited);
    latch.SetKeeping(false);
    latch.PressKey(Key::Space);
    latch.PressMouseButton(MouseButton::Left);
    RawInputState polled{};
    latch.Drain(polled);
    CHECK(polled.keys[Key::Space] && polled.mouseButtons[MouseButton::Left]);
    latch.PressKey(Key::W);
    RawInputState after{};
    latch.Drain(after);
    CHECK(!after.keys[Key::W] && !after.keys[Key::Space] && !after.mouseButtons[MouseButton::Left]);

    // Off and on again before a poll: the record of the limited frame is not thrown away.
    PressLatch back;
    back.SetKeeping(true);
    back.PressKey(Key::Space);
    back.SetKeeping(false);
    back.SetKeeping(true);
    RawInputState both{};
    back.Drain(both);
    CHECK(both.keys[Key::Space]);

    // A limit asked for again while none was in force still forgets what nothing was reading.
    PressLatch idle;
    idle.SetKeeping(false);
    idle.PressKey(Key::Space);
    idle.SetKeeping(true);
    RawInputState none{};
    idle.Drain(none);
    CHECK(!none.keys[Key::Space]);
}

static void testATriggerBoundToAnAxisRestsAtZero() {
    // A trigger rests at -1 at the device and travels to +1. Read raw (which is what an axis binding
    // did) a game that bound a trigger to an axis saw -1 on a controller nobody was touching.
    reset();
    Input::BindAxisPad("Throttle", Pad::RightTrigger);
    Input::BindAxisPad("Brake", Pad::LeftTrigger);

    RawInputState state = padOne();
    state.pads[0].axes[Pad::LeftTrigger] = -1.0f;
    state.pads[0].axes[Pad::RightTrigger] = -1.0f;
    frame(state);
    CHECK_MSG(sameBits(Input::GetAxis("Throttle"), 0.0f), "a trigger at rest reads +0.0, not -1");
    CHECK_MSG(sameBits(Input::GetAxis("Brake"), 0.0f), "either trigger");

    state.pads[0].axes[Pad::RightTrigger] = 0.0f;   // half pulled
    frame(state);
    CHECK_NEAR(Input::GetAxis("Throttle"), 0.5f);

    state.pads[0].axes[Pad::RightTrigger] = 1.0f;   // all the way
    frame(state);
    CHECK_NEAR(Input::GetAxis("Throttle"), 1.0f);
    CHECK_MSG(sameBits(Input::GetAxis("Brake"), 0.0f), "the other trigger stays at rest");
}

static void testTwoKeyPairsDriveOneAxis() {
    // Arrows and WASD on one axis. Before S12 the second BindAxisKeys REPLACED the first, so a game
    // had to choose between them.
    reset();
    Input::BindAxisKeys("MoveX", Key::D, Key::A);
    Input::BindAxisKeys("MoveX", Key::Right, Key::Left);

    frame(withKey(Key::D));
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    frame(withKey(Key::Right));
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    frame(withKey(Key::A));
    CHECK_NEAR(Input::GetAxis("MoveX"), -1.0f);
    frame(withKey(Key::Left));
    CHECK_NEAR(Input::GetAxis("MoveX"), -1.0f);

    RawInputState opposed{};
    opposed.keys[Key::D] = true;
    opposed.keys[Key::Left] = true;
    frame(opposed);
    CHECK_MSG(sameBits(Input::GetAxis("MoveX"), 0.0f), "D against Left cancels, to +0.0");

    RawInputState same{};
    same.keys[Key::D] = true;
    same.keys[Key::Right] = true;
    frame(same);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);   // clamped: two keys on one side are not 2
}

static void testGamepadConnectedFollowsTheReplayedTick() {
    // A tick that asks whether a pad is plugged in must be told what the recording saw. Read live, a
    // replay on a desk with a controller on it played a different game from the one recorded.
    reset();
    frame(padOne());
    CHECK(Input::IsGamepadConnected());

    Input::TickInput recordedWithNoPad;   // padMask 0
    Input::BeginReplayedTick(recordedWithNoPad);
    CHECK_MSG(!Input::IsGamepadConnected(), "the replayed tick says there was no pad");
    Input::EndReplayedTick();
    CHECK_MSG(Input::IsGamepadConnected(), "and the live answer is back after it");
}

static void testDefaultStickProcessingIsTodaysFloatsBitForBit() {
    // The default processing must be the old arithmetic to the bit, the sign of a zero included:
    // a replay, a golden and a game's own tests hold numbers made by it. 2001 stick values at both
    // scales, with the pad alone, the keys alone and both, and a resting stick at scale -1 beside
    // a key pair that reads +0.0.
    std::vector<float> values;
    for (int i = -1000; i <= 1000; ++i) values.push_back(static_cast<float>(i) * 0.001f);
    const float dz = Input::kStickDeadzone;
    for (float v : {dz, -dz, std::nextafter(dz, 1.0f), -std::nextafter(dz, 1.0f), std::nextafter(dz, 0.0f),
                    -std::nextafter(dz, 0.0f), 0.0f, -0.0f, 1.0f, -1.0f}) values.push_back(v);
    // What a device or a driver can hand over that no stick makes: not a number, infinity, past full deflection, the smallest numbers and the largest
    // (S12 review: the sweep was only the range of a stick, and a rewrite that handled NaN or an overshoot differently would have passed it).
    const float inf = std::numeric_limits<float>::infinity();
    for (float v : {std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::quiet_NaN(), inf, -inf, 1.5f, -1.5f, 3.0f, -3.0f, 16.0f,
                    std::numeric_limits<float>::denorm_min(), -std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::min(),
                    -std::numeric_limits<float>::min(), std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()}) {
        values.push_back(v);
    }

    struct Keys { bool d, a; float expected; };
    const Keys keyStates[] = {{false, false, 0.0f}, {true, false, 1.0f}, {false, true, -1.0f}, {true, true, 0.0f}};

    int mismatches = 0;
    int compared = 0;
    for (const float scale : {1.0f, -1.0f}) {
        for (const float value : values) {
            // Pad alone.
            reset();
            Input::BindAxisPad("X", Pad::LeftX, scale);
            RawInputState alone = padOne();
            alone.pads[0].axes[Pad::LeftX] = value;
            frame(alone);
            ++compared;
            if (!sameBits(Input::GetAxis("X"), oldAxis(0.0f, true, value, scale))) ++mismatches;

            // Pad beside a key pair, in every state of the keys.
            reset();
            Input::BindAxisKeys("X", Key::D, Key::A);
            Input::BindAxisPad("X", Pad::LeftX, scale);
            for (const Keys& keys : keyStates) {
                RawInputState both = padOne();
                both.pads[0].axes[Pad::LeftX] = value;
                both.keys[Key::D] = keys.d;
                both.keys[Key::A] = keys.a;
                frame(both);
                ++compared;
                if (!sameBits(Input::GetAxis("X"), oldAxis(keys.expected, true, value, scale))) ++mismatches;

                // The same keys with no pad connected: the pad's stale value drives nothing.
                RawInputState keysOnly = both;
                keysOnly.pads[0].connected = false;
                frame(keysOnly);
                ++compared;
                if (!sameBits(Input::GetAxis("X"), oldAxis(keys.expected, false, value, scale))) ++mismatches;
            }
        }
    }
    CHECK_EQ(mismatches, 0);
    CHECK_MSG(compared > 20000, "the guard really compared the values it says it did");

    // The case a naive rewrite breaks: a resting stick at scale -1 is -0.0, and must not take the
    // +0.0 a key pair reads at rest.
    reset();
    Input::BindAxisKeys("X", Key::D, Key::A);
    Input::BindAxisPad("X", Pad::LeftX, -1.0f);
    RawInputState resting = padOne();
    frame(resting);
    CHECK_MSG(sameBits(Input::GetAxis("X"), 0.0f), "-0.0 does not replace the key pair's +0.0");
}
// ---- end oldapi

static RawInputState padInSlot(int slot) {
    RawInputState state{};
    state.pads[slot].connected = true;
    return state;
}

static void testAGamepadIsConnectedByTheMaskTheTickCarries() {
    reset();
    RawInputState two = padInSlot(1);
    two.pads[3].connected = true;
    frame(two);
    CHECK_EQ(Input::PadMask(), 0b1010u);
    CHECK(!Input::PadConnected(0));
    CHECK(Input::PadConnected(1));
    CHECK(!Input::PadConnected(2));
    CHECK(Input::PadConnected(3));
    CHECK_MSG(!Input::PadConnected(-1) && !Input::PadConnected(4) && !Input::PadConnected(99),
              "a slot out of range is not connected");
    CHECK(Input::IsGamepadConnected());

    Input::BeginTickInput();
    const Input::TickInput captured = Input::CaptureTickInput();
    CHECK_EQ(captured.padMask, 0b1010u);

    // Replayed, the recorded mask stands in for the devices - on a machine with no pad at all.
    frame(RawInputState{});
    CHECK_EQ(Input::PadMask(), 0u);
    Input::BeginReplayedTick(captured);
    CHECK_EQ(Input::PadMask(), 0b1010u);
    CHECK(Input::PadConnected(1));
    CHECK(!Input::PadConnected(0));
    CHECK(Input::IsGamepadConnected());
    Input::EndReplayedTick();
    CHECK_EQ(Input::PadMask(), 0u);

    // A mask past the four slots a file could carry is cut to them, not trusted.
    Input::TickInput wide;
    wide.padMask = 0xFFFFFFF3u;
    Input::BeginReplayedTick(wide);
    CHECK_EQ(Input::PadMask(), 0x3u);
    Input::EndReplayedTick();

    // The mask is part of what a tick is: two ticks that differ only in it are different ticks.
    Input::TickInput a, b;
    CHECK(a == b);
    b.padMask = 1;
    CHECK(!(a == b));
}

static void testABindingOnASlotHearsOnlyThatSlot() {
    reset();
    Input::BindActionPadButton("P1Jump", Pad::A, 0);
    Input::BindActionPadButton("P2Jump", Pad::A, 1);
    Input::BindActionPadButton("AnyJump", Pad::A);

    RawInputState second = padInSlot(0);
    second.pads[1].connected = true;
    second.pads[1].buttons[Pad::A] = true;
    frame(second);
    CHECK_MSG(!Input::IsDown("P1Jump"), "slot 0 did not press it");
    CHECK_MSG(Input::IsDown("P2Jump"), "slot 1 did");
    CHECK_MSG(Input::IsDown("AnyJump"), "a binding with no slot hears every pad");

    RawInputState first = padInSlot(0);
    first.pads[0].buttons[Pad::A] = true;
    first.pads[1].connected = true;
    frame(first);
    CHECK(Input::IsDown("P1Jump"));
    CHECK(!Input::IsDown("P2Jump"));
    CHECK(Input::IsDown("AnyJump"));
}

static void testADisconnectedSlotDrivesNothingWhateverItsButtonsSay() {
    reset();
    Input::BindActionPadButton("P2Jump", Pad::A, 1);
    Input::BindActionPadButton("AnyJump", Pad::A);
    Input::BindAxisPad("P2X", Pad::LeftX, 1.0f, 1);
    Input::BindAxisPad("AnyX", Pad::LeftX);

    RawInputState state = padInSlot(0);   // slot 1 is not connected and left stale values behind
    state.pads[1].buttons[Pad::A] = true;
    state.pads[1].axes[Pad::LeftX] = 1.0f;
    frame(state);
    CHECK(!Input::IsDown("P2Jump"));
    CHECK(!Input::IsDown("AnyJump"));
    CHECK_NEAR(Input::GetAxis("P2X"), 0.0f);
    CHECK_NEAR(Input::GetAxis("AnyX"), 0.0f);
}

static void testASlotOutOfRangeBindsNothing() {
    reset();
    Input::BindActionPadButton("Nobody", Pad::A, 4);
    Input::BindActionPadButton("Nobody2", Pad::A, -2);
    Input::BindAxisPad("NobodyX", Pad::LeftX, 1.0f, 7);

    RawInputState state{};
    for (RawPadState& pad : state.pads) {
        pad.connected = true;
        pad.buttons[Pad::A] = true;
        pad.axes[Pad::LeftX] = 1.0f;
    }
    frame(state);
    CHECK(!Input::IsDown("Nobody"));
    CHECK(!Input::IsDown("Nobody2"));
    CHECK_NEAR(Input::GetAxis("NobodyX"), 0.0f);
}

static void testASlotlessAxisTakesTheStrongestPadAndTheLowerSlotWinsATie() {
    reset();
    Input::BindAxisPad("X", Pad::LeftX);

    RawInputState state = padInSlot(0);
    state.pads[1].connected = true;
    state.pads[0].axes[Pad::LeftX] = 0.59f;   // processed 0.5
    state.pads[1].axes[Pad::LeftX] = 1.0f;
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), 1.0f);

    // Equal pushes in opposite directions: the lower slot, not the later one and not their sum.
    state.pads[0].axes[Pad::LeftX] = 0.5f;
    state.pads[1].axes[Pad::LeftX] = -0.5f;
    frame(state);
    CHECK_MSG(Input::GetAxis("X") > 0.0f, "the tie goes to slot 0");

    // One pad's stick against the same stick of another is not a sum either.
    state.pads[0].axes[Pad::LeftX] = 1.0f;
    state.pads[1].axes[Pad::LeftX] = 1.0f;
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), 1.0f);
}

static void testATriggerThresholdMakesAnActionAndTheDpadMakesAnAxis() {
    reset();
    Input::BindActionPadAxis("Aim", Pad::LeftTrigger);              // the default threshold, 0.5
    Input::BindActionPadAxis("Squeeze", Pad::RightTrigger, 0.9f, 0);
    Input::BindActionPadAxis("StickLeft", Pad::LeftX, -0.5f);       // a negative threshold is "at or below"

    RawInputState state = padInSlot(0);
    state.pads[0].axes[Pad::LeftTrigger] = -1.0f;
    state.pads[0].axes[Pad::RightTrigger] = -1.0f;
    frame(state);
    CHECK(!Input::IsDown("Aim"));
    CHECK(!Input::IsDown("Squeeze"));

    state.pads[0].axes[Pad::LeftTrigger] = 0.0f;                    // reads 0.5: down at the threshold
    frame(state);
    CHECK(Input::IsDown("Aim"));
    CHECK_MSG(Input::WasPressed("Aim"), "a trigger pulled past its threshold is a press");

    state.pads[0].axes[Pad::LeftTrigger] = -0.2f;                   // reads 0.4
    frame(state);
    CHECK(!Input::IsDown("Aim"));

    state.pads[0].axes[Pad::RightTrigger] = 0.7f;                   // reads 0.85, under 0.9
    frame(state);
    CHECK(!Input::IsDown("Squeeze"));
    state.pads[0].axes[Pad::RightTrigger] = 0.9f;                   // reads 0.95
    frame(state);
    CHECK(Input::IsDown("Squeeze"));

    state.pads[0].axes[Pad::LeftX] = -1.0f;
    frame(state);
    CHECK_MSG(Input::IsDown("StickLeft"), "a stick pushed left satisfies a negative threshold");
    state.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(state);
    CHECK_MSG(!Input::IsDown("StickLeft"), "and pushed right does not");
    state.pads[0].axes[Pad::LeftX] = -0.2f;                         // inside the dead zone after processing
    frame(state);
    CHECK(!Input::IsDown("StickLeft"));

    // A threshold that is nonsense is the default; one beyond a trigger's reach is reachable.
    reset();
    Input::BindActionPadAxis("Zero", Pad::LeftTrigger, 0.0f);
    Input::BindActionPadAxis("Nan", Pad::RightTrigger, std::nanf(""));
    Input::BindActionPadAxis("Huge", Pad::LeftTrigger, 40.0f);
    RawInputState pulled = padInSlot(0);
    pulled.pads[0].axes[Pad::LeftTrigger] = 1.0f;
    pulled.pads[0].axes[Pad::RightTrigger] = 0.0f;   // exactly 0.5
    frame(pulled);
    CHECK_MSG(Input::IsDown("Zero"), "0 means the default 0.5, which a full pull reaches");
    CHECK_MSG(Input::IsDown("Nan"), "NaN means the default 0.5");
    CHECK_MSG(Input::IsDown("Huge"), "a threshold above 1 is 1: a full pull reaches it");
    pulled.pads[0].axes[Pad::LeftTrigger] = 0.99f;
    frame(pulled);
    CHECK(!Input::IsDown("Huge"));

    // The d-pad as an axis: two buttons make -1, 0 or +1, cancel together and add to a key pair.
    reset();
    Input::BindAxisPadButtons("MoveX", Pad::DpadRight, Pad::DpadLeft);
    Input::BindAxisKeys("MoveX", Key::D, Key::A);
    RawInputState dpad = padInSlot(0);
    dpad.pads[0].buttons[Pad::DpadRight] = true;
    frame(dpad);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    dpad.pads[0].buttons[Pad::DpadRight] = false;
    dpad.pads[0].buttons[Pad::DpadLeft] = true;
    frame(dpad);
    CHECK_NEAR(Input::GetAxis("MoveX"), -1.0f);
    dpad.pads[0].buttons[Pad::DpadRight] = true;
    frame(dpad);
    CHECK_MSG(sameBits(Input::GetAxis("MoveX"), 0.0f), "both d-pad buttons cancel to +0.0");
    dpad.pads[0].buttons[Pad::DpadRight] = false;
    dpad.keys[Key::D] = true;
    frame(dpad);
    CHECK_MSG(sameBits(Input::GetAxis("MoveX"), 0.0f), "D against the d-pad's left cancels too");
    dpad.pads[0].connected = false;
    frame(dpad);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);   // no pad: only the key is left
}

// A source is heard as the kind it is. The switch that evaluates them has one case a kind, and the same index means three different things (mouse button 0, pad button 0 = A and pad
// axis 0 = LeftX), so a case that ran on into the next would hear a mouse click as a pad's A, and a pad button as the left stick pushed right.
static void testASourceIsHeardAsTheKindItIsAndNotTheNextKind() {
    reset();
    Input::BindActionMouseButton("Click", MouseButton::Left);
    Input::BindActionPadButton("Face", Pad::A);
    Input::BindActionKey("Space", Key::Space);
    Input::BindActionPadAxis("Right", Pad::LeftX, 0.5f);

    RawInputState pad = padInSlot(0);
    pad.pads[0].buttons[Pad::A] = true;                // pad button 0 is down: the mouse button 0 is not
    frame(pad);
    CHECK_MSG(Input::IsDown("Face"), "the pad button is heard");
    CHECK_MSG(!Input::IsDown("Click"), "a mouse button is not the pad button of the same number");
    CHECK(!Input::IsDown("Right") && !Input::IsDown("Space"));

    RawInputState stick = padInSlot(0);
    stick.pads[0].axes[Pad::LeftX] = 1.0f;             // pad axis 0 is full: the pad button 0 is not
    frame(stick);
    CHECK_MSG(Input::IsDown("Right"), "the axis is heard");
    CHECK_MSG(!Input::IsDown("Face"), "a pad button is not the pad axis of the same number");
    CHECK(!Input::IsDown("Click") && !Input::IsDown("Space"));

    RawInputState mouse = padInSlot(0);
    mouse.mouseButtons[MouseButton::Left] = true;
    frame(mouse);
    CHECK_MSG(Input::IsDown("Click") && !Input::IsDown("Face") && !Input::IsDown("Right") && !Input::IsDown("Space"), "and a mouse button only the action it is bound to");
    reset();
}

static void testRadialDeadzoneIsCircularAndSaturationAndExponentApply() {
    reset();
    Input::BindAxisPad("X", Pad::LeftX);
    Input::BindAxisPad("Y", Pad::LeftY);

    // The default Axial dead area is a cross: 0.15 on x with 0.9 on y still reads x as rest.
    RawInputState state = padInSlot(0);
    state.pads[0].axes[Pad::LeftX] = 0.15f;
    state.pads[0].axes[Pad::LeftY] = 0.9f;
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), 0.0f);

    StickProcessing radial;
    radial.shape = StickProcessing::Shape::Radial;
    Input::SetStickProcessing(Stick::Left, radial);
    CHECK(Input::GetStickProcessing(Stick::Left).shape == StickProcessing::Shape::Radial);
    CHECK_MSG(Input::GetStickProcessing(Stick::Right).shape == StickProcessing::Shape::Axial,
              "the right stick is its own setting");

    // Radial keeps the direction: the same push now reads on x as well.
    frame(state);
    CHECK_MSG(Input::GetAxis("X") > 0.0f, "radial reads the pair together, so x is live");
    const float length = std::sqrt(0.15f * 0.15f + 0.9f * 0.9f);
    const float scaled = (length - 0.18f) / (1.0f - 0.18f);
    CHECK_NEAR(Input::GetAxis("X"), 0.15f / length * scaled);
    CHECK_NEAR(Input::GetAxis("Y"), 0.9f / length * scaled);

    // Inside the circle is rest, in either axis.
    state.pads[0].axes[Pad::LeftX] = 0.12f;
    state.pads[0].axes[Pad::LeftY] = 0.12f;   // length 0.17: inside 0.18
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), 0.0f);
    CHECK_NEAR(Input::GetAxis("Y"), 0.0f);

    // Saturation: full deflection is reached before the rim. (RADIAL: a fresh StickProcessing is Axial, and the first version of this case set the shape to Axial
    // here without meaning to, so the radial branch's saturation and curve were held by nothing: the statement sweep found it.)
    StickProcessing saturating;
    saturating.shape = StickProcessing::Shape::Radial;
    saturating.saturation = 0.8f;
    Input::SetStickProcessing(Stick::Left, saturating);
    state.pads[0].axes[Pad::LeftX] = 0.8f;
    state.pads[0].axes[Pad::LeftY] = 0.0f;
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), 1.0f);
    state.pads[0].axes[Pad::LeftX] = 0.5f;
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), (0.5f - 0.18f) / (0.8f - 0.18f));
    // Past the saturation the length stays at one: it is held, not extrapolated.
    state.pads[0].axes[Pad::LeftX] = 0.95f;
    frame(state);
    CHECK_EQ(Input::GetAxis("X"), 1.0f);
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftX), 1.0f);
    state.pads[0].axes[Pad::LeftX] = 0.6f;
    state.pads[0].axes[Pad::LeftY] = 0.6f;     // length 0.85, past 0.8: a vector of length one along the diagonal
    frame(state);
    CHECK_NEAR(Input::PadAxisValue(0, Pad::LeftX), 0.70710678f);
    CHECK_NEAR(Input::PadAxisValue(0, Pad::LeftY), 0.70710678f);
    state.pads[0].axes[Pad::LeftY] = 0.0f;

    // The corner of the square a stick's gate may reach is not past one: the default saturation holds a full diagonal to a vector of length one too.
    StickProcessing radialDefault;
    radialDefault.shape = StickProcessing::Shape::Radial;
    Input::SetStickProcessing(Stick::Left, radialDefault);
    state.pads[0].axes[Pad::LeftX] = 1.0f;
    state.pads[0].axes[Pad::LeftY] = 1.0f;
    frame(state);
    {
        const float cx = Input::PadAxisValue(0, Pad::LeftX), cy = Input::PadAxisValue(0, Pad::LeftY);
        CHECK_NEAR(std::sqrt(cx * cx + cy * cy), 1.0f);
        CHECK(cx <= 0.7072f && cy <= 0.7072f);
    }
    state.pads[0].axes[Pad::LeftY] = 0.0f;

    // Exponent 2 is a gentler start: the live part squared.
    StickProcessing gentle;
    gentle.shape = StickProcessing::Shape::Radial;
    gentle.exponent = 2.0f;
    Input::SetStickProcessing(Stick::Left, gentle);
    state.pads[0].axes[Pad::LeftX] = 0.59f;   // linear 0.5
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), 0.25f);
    state.pads[0].axes[Pad::LeftX] = -0.59f;
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), -0.25f);
    // The curve is applied to the LENGTH and the direction kept: a diagonal push squares its length, not each axis.
    state.pads[0].axes[Pad::LeftX] = 0.6f;
    state.pads[0].axes[Pad::LeftY] = 0.3f;
    frame(state);
    {
        const float len = std::sqrt(0.6f * 0.6f + 0.3f * 0.3f);
        const float live = (len - 0.18f) / (1.0f - 0.18f);
        CHECK_NEAR(Input::PadAxisValue(0, Pad::LeftX), 0.6f / len * live * live);
        CHECK_NEAR(Input::PadAxisValue(0, Pad::LeftY), 0.3f / len * live * live);
    }
    state.pads[0].axes[Pad::LeftY] = 0.0f;

    // A custom dead zone moves where rest ends.
    StickProcessing wide;
    wide.deadzone = 0.5f;
    Input::SetStickProcessing(Stick::Left, wide);
    state.pads[0].axes[Pad::LeftX] = 0.4f;
    frame(state);
    CHECK_NEAR(Input::GetAxis("X"), 0.0f);

    // Nonsense is brought into range, never kept: NaN and out-of-range settings are the defaults.
    StickProcessing nonsense;
    nonsense.deadzone = std::nanf("");
    nonsense.saturation = 7.0f;
    nonsense.exponent = -3.0f;
    nonsense.shape = static_cast<StickProcessing::Shape>(9);
    Input::SetStickProcessing(Stick::Right, nonsense);
    const StickProcessing kept = Input::GetStickProcessing(Stick::Right);
    CHECK(kept.shape == StickProcessing::Shape::Axial);
    CHECK_NEAR(kept.deadzone, 0.18f);
    CHECK_NEAR(kept.saturation, 1.0f);
    CHECK_NEAR(kept.exponent, 1.0f);

    // ClearBindings puts both sticks back.
    Input::ClearBindings();
    CHECK(Input::GetStickProcessing(Stick::Left).shape == StickProcessing::Shape::Axial);
    CHECK_NEAR(Input::GetStickProcessing(Stick::Left).deadzone, 0.18f);
    CHECK_NEAR(Input::GetStickProcessing(Stick::Left).exponent, 1.0f);
    reset();
}

static void testStickSettingsAtTheEdgesOfTheirRanges() {
    reset();
    const auto kept = [](const StickProcessing& wanted) {
        Input::SetStickProcessing(Stick::Left, wanted);
        return Input::GetStickProcessing(Stick::Left);
    };

    // The dead zone: 0 to 0.95, both ends in, nothing outside.
    StickProcessing p;
    p.deadzone = 0.95f;
    CHECK_EQ(kept(p).deadzone, 0.95f);
    p.deadzone = std::nextafter(0.95f, 1.0f);
    CHECK_EQ(kept(p).deadzone, 0.18f);
    p.deadzone = 1.0f;
    CHECK_EQ(kept(p).deadzone, 0.18f);
    p.deadzone = 0.0f;
    CHECK_EQ(kept(p).deadzone, 0.0f);
    p.deadzone = -0.001f;
    CHECK_EQ(kept(p).deadzone, 0.18f);

    // The saturation must be PAST the dead zone (equal would divide by nothing) and at most 1.
    p = StickProcessing{};
    p.deadzone = 0.5f;
    p.saturation = 0.5f;
    CHECK_EQ(kept(p).saturation, 1.0f);
    p.saturation = std::nextafter(0.5f, 1.0f);
    CHECK_EQ(kept(p).saturation, std::nextafter(0.5f, 1.0f));
    p.saturation = std::nextafter(1.0f, 2.0f);
    CHECK_EQ(kept(p).saturation, 1.0f);

    // The exponent: 0.25 to 8, both ends in.
    p = StickProcessing{};
    p.exponent = 0.25f;
    CHECK_EQ(kept(p).exponent, 0.25f);
    p.exponent = 8.0f;
    CHECK_EQ(kept(p).exponent, 8.0f);
    p.exponent = std::nextafter(0.25f, 0.0f);
    CHECK_EQ(kept(p).exponent, 1.0f);
    p.exponent = std::nextafter(8.0f, 9.0f);
    CHECK_EQ(kept(p).exponent, 1.0f);

    // A radial stick with NO dead zone, at rest, reads exactly zero (the direction of nothing is not NaN), and a push reads as itself.
    StickProcessing radial;
    radial.shape = StickProcessing::Shape::Radial;
    radial.deadzone = 0.0f;
    Input::SetStickProcessing(Stick::Left, radial);
    RawInputState state = padInSlot(0);
    frame(state);
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftX), 0.0f);
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftY), 0.0f);
    state.pads[0].axes[Pad::LeftX] = 0.3f;
    frame(state);
    CHECK_NEAR(Input::PadAxisValue(0, Pad::LeftX), 0.3f);
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftY), 0.0f);

    // The default (Axial, saturation 1) does not clamp a device that reports past 1, as the arithmetic it replaced did not: GetAxis clamps at the
    // end, and a binding at a scale below 1 sees the unclamped value. A saturation below 1 clamps, to exactly 1.
    Input::SetStickProcessing(Stick::Left, StickProcessing{});
    state.pads[0].axes[Pad::LeftX] = 1.5f;
    frame(state);
    CHECK_MSG(sameBits(Input::PadAxisValue(0, Pad::LeftX), (1.5f - 0.18f) / (1.0f - 0.18f)), "the default keeps the old arithmetic past 1");
    StickProcessing saturating;
    saturating.saturation = 0.9f;
    Input::SetStickProcessing(Stick::Left, saturating);
    frame(state);
    CHECK_EQ(Input::PadAxisValue(0, Pad::LeftX), 1.0f);

    // Exponent 2 is a multiply, to the bit (the engine's pow is for the other exponents).
    StickProcessing squared;
    squared.exponent = 2.0f;
    Input::SetStickProcessing(Stick::Left, squared);
    int notBitEqual = 0;
    for (int i = 19; i <= 100; ++i) {
        const float magnitude = static_cast<float>(i) * 0.01f;
        const float live = (magnitude - 0.18f) / (1.0f - 0.18f);
        for (const float sign : {1.0f, -1.0f}) {
            state.pads[0].axes[Pad::LeftX] = sign * magnitude;
            frame(state);
            if (!sameBits(Input::PadAxisValue(0, Pad::LeftX), sign * (live * live))) ++notBitEqual;
        }
    }
    CHECK_EQ(notBitEqual, 0);

    // The inputs that tell the multiply from a pow through exp and log: n/8192 for odd n from 4097 to 5791, whose square has exactly 25 bits and so falls EXACTLY half way
    // between two floats. The multiply rounds it to even; a pow whose double result is a hair off the tie lands on either side, which a smooth run of magnitudes never shows.
    StickProcessing noDeadzone;
    noDeadzone.deadzone = 0.0f;
    noDeadzone.exponent = 2.0f;
    Input::SetStickProcessing(Stick::Left, noDeadzone);
    int tiesNotBitEqual = 0;
    for (int n = 4097; n < 5792; n += 2) {
        const float magnitude = static_cast<float>(n) / 8192.0f;
        state.pads[0].axes[Pad::LeftX] = magnitude;
        frame(state);
        if (!sameBits(Input::PadAxisValue(0, Pad::LeftX), magnitude * magnitude)) ++tiesNotBitEqual;
    }
    CHECK_EQ(tiesNotBitEqual, 0);

    // Exponent 1 has its own early return in the curve, and no value tells it from the engine's pow: for a float, exp(1 * log m) in double is within 2^-52 of m and
    // rounds back to it. That is why it is a shortcut (it spares an exp and a log on every default stick read) and not a rule; the claim is held here so that a pow
    // which stopped being exact at 1 would turn it into one.
    int powMoved = 0;
    for (int i = 0; i <= 40000; ++i) {
        const float magnitude = static_cast<float>(i) * 0.0001f;
        if (!sameBits(DetMath::pow(magnitude, 1.0f), magnitude)) ++powMoved;
    }
    CHECK_EQ(powMoved, 0);
    reset();
}

static void testGetVectorIsHeldToLengthOne() {
    reset();
    Input::BindAxisKeys("X", Key::D, Key::A);
    Input::BindAxisKeys("Y", Key::W, Key::S);

    RawInputState diagonal{};
    diagonal.keys[Key::D] = true;
    diagonal.keys[Key::W] = true;
    frame(diagonal);
    const glm::vec2 v = Input::GetVector("X", "Y");
    const float length = std::sqrt(v.x * v.x + v.y * v.y);
    CHECK_MSG(length <= 1.0f, "a diagonal of two full keys is held to length 1");
    CHECK_NEAR(length, 1.0f);
    CHECK_NEAR(v.x, v.y);

    frame(withKey(Key::D));
    CHECK_NEAR(Input::GetVector("X", "Y").x, 1.0f);
    CHECK_NEAR(Input::GetVector("X", "Y").y, 0.0f);

    frame(RawInputState{});
    CHECK_MSG(Input::GetVector("X", "Y") == glm::vec2(0.0f), "rest is the zero vector");
    CHECK_MSG(Input::GetVector("NoSuch", "Axes") == glm::vec2(0.0f), "unbound names are rest");

    // Pushed hard on an odd angle never exceeds 1 by an ulp.
    reset();
    Input::BindAxisPad("X", Pad::LeftX);
    Input::BindAxisPad("Y", Pad::LeftY);
    float worst = 0.0f;
    for (int i = 0; i < 720; ++i) {
        const float angle = static_cast<float>(i) * 0.5f * 0.01745329252f;
        RawInputState state = padInSlot(0);
        state.pads[0].axes[Pad::LeftX] = std::cos(angle);
        state.pads[0].axes[Pad::LeftY] = std::sin(angle);
        frame(state);
        const glm::vec2 got = Input::GetVector("X", "Y");
        worst = std::max(worst, std::sqrt(got.x * got.x + got.y * got.y));
    }
    CHECK_MSG(worst <= 1.0f, "no direction of a full stick reads longer than 1");

    // The pairs found by search whose first division by the length leaves one ulp over 1 (the premise is checked on each: a pair that stopped being one would make this
    // vacuous), with no dead zone so that the stick reads the number that was put in.
    StickProcessing bare;
    bare.deadzone = 0.0f;
    Input::SetStickProcessing(Stick::Left, bare);
    const float pairs[][2] = {{0.910613775f, 0.878890157f}, {0.566236973f, 0.899040699f}, {0.823127031f, 0.640440106f},
                              {0.947072625f, 0.814028859f}, {0.867020369f, 0.501312196f}, {0.678331017f, 0.921147704f}};
    for (const auto& pair : pairs) {
        const float rawLength = std::sqrt(pair[0] * pair[0] + pair[1] * pair[1]);
        const float nx = pair[0] / rawLength, ny = pair[1] / rawLength;
        CHECK_MSG(std::sqrt(nx * nx + ny * ny) > 1.0f, "premise: one division leaves this pair one ulp long");
        RawInputState state = padInSlot(0);
        state.pads[0].axes[Pad::LeftX] = pair[0];
        state.pads[0].axes[Pad::LeftY] = pair[1];
        frame(state);
        CHECK_EQ(Input::GetAxis("X"), pair[0]);
        const glm::vec2 got = Input::GetVector("X", "Y");
        CHECK_MSG(std::sqrt(got.x * got.x + got.y * got.y) <= 1.0f, "and the vector read is held to exactly one");
    }
    reset();
}

// What an axis does with its sources (S12's axis evaluation reads three kinds from one list, and a case that ran on into the next would read a pad button pair as a stick).
static void testAnAxisReadsEachOfItsSourcesAsTheKindItIs() {
    reset();
    Input::BindAxisPadButtons("Pair", Pad::A, Pad::B);
    RawInputState stick = padInSlot(0);
    stick.pads[0].axes[Pad::LeftX] = 1.0f;       // pad axis 0 is full; pad button 0 (the pair's positive) is not down
    frame(stick);
    CHECK_MSG(Input::GetAxis("Pair") == 0.0f, "a pad button pair is not the pad axis of the same number");
    RawInputState button = padInSlot(0);
    button.pads[0].buttons[Pad::A] = true;
    frame(button);
    CHECK_EQ(Input::GetAxis("Pair"), 1.0f);

    // Two key pairs held positive make 2 and the digital value is held to 1 BEFORE it meets the stick: a stick at scale -1.5 pushed full is the harder push, not the clamped keys.
    reset();
    Input::BindAxisKeys("Mixed", Key::D, Key::A);
    Input::BindAxisKeys("Mixed", Key::Right, Key::Left);
    Input::BindAxisPad("Mixed", Pad::LeftX, -1.5f);
    RawInputState both = padInSlot(0);
    both.keys[Key::D] = true;
    both.keys[Key::Right] = true;
    both.pads[0].axes[Pad::LeftX] = 1.0f;
    frame(both);
    CHECK_MSG(Input::GetAxis("Mixed") == -1.0f, "the stick (-1.5 at full) beats the keys (2 held to 1), and the result is held to -1");
    reset();
}

static void testAKeyCodeThatIsNoRealKeyIsStillOnlyAKey() {
    // Codes 0 to 31 are in the range a key may be bound to and name no key, which makes them the numbers of mouse buttons and pad buttons too: a source is read as the
    // kind it is, and never as the next kind down the list when its own kind is not met.
    reset();
    Input::BindActionKey("Key0", 0);
    Input::BindAxisKeys("Pair01", 0, 1);
    RawInputState state = padInSlot(0);
    state.mouseButtons[0] = true;
    state.pads[0].buttons[0] = true;
    state.pads[0].buttons[1] = false;
    frame(state);
    CHECK_MSG(!Input::IsDown("Key0"), "key 0 is not mouse button 0");
    CHECK_MSG(Input::GetAxis("Pair01") == 0.0f, "keys 0 and 1 are not pad buttons 0 and 1");
    state.keys[0] = true;
    frame(state);
    CHECK_MSG(Input::IsDown("Key0") && Input::GetAxis("Pair01") == 1.0f, "and they are keys when the keys are down");
    reset();
}

static void testABindingNamesTheSlotItWasGivenAndNothingElse() {
    // The additive Bind* calls keep their order, and a second pad axis on the same axis is another source.
    reset();
    Input::BindAxisPad("Steer", Pad::LeftX, 1.0f, 0);
    Input::BindAxisPad("Steer", Pad::LeftX, 1.0f, 1);

    RawInputState state = padInSlot(1);
    state.pads[1].axes[Pad::LeftX] = 1.0f;
    frame(state);
    CHECK_NEAR(Input::GetAxis("Steer"), 1.0f);   // slot 1's source reads slot 1
    state.pads[1].connected = false;
    frame(state);
    CHECK_NEAR(Input::GetAxis("Steer"), 0.0f);
}

// --- A widget's value is part of the tick (S14, stage 3) ---------------------

static void testAWidgetValueIsPartOfWhatTwoTicksAreCompared() {
    // The delta encoding asks "is this the same tick as the last one", and the answer must see the values: a tick that differs from another only in a slider's level, a
    // toggle's edge or which widget it is would otherwise read as the same and be dropped from the file.
    Input::UiValue base;
    base.key = 7;
    base.bits = 1;
    base.changed = false;
    base.slider = false;

    Input::TickInput a;
    Input::TickInput b;
    CHECK_MSG(a == b && a.uiValues.empty(), "two ticks with no widgets are the same tick");
    a.uiValues = {base};
    CHECK_MSG(a != b && b != a, "a tick that carries a value is not one that carries none");
    b.uiValues = {base};
    CHECK_MSG(a == b, "the same value is the same tick");

    Input::UiValue other = base;
    other.key = 8;
    b.uiValues = {other};
    CHECK_MSG(a != b, "another widget is another tick");
    other = base;
    other.bits = 0x3f800000u;
    b.uiValues = {other};
    CHECK_MSG(a != b, "another level is another tick");
    other = base;
    other.changed = true;
    b.uiValues = {other};
    CHECK_MSG(a != b, "an edge is another tick");
    other = base;
    other.slider = true;
    b.uiValues = {other};
    CHECK_MSG(a != b, "a slider is not a toggle of the same key");
    b.uiValues = {base, base};
    CHECK_MSG(a != b, "and the count counts");
}

static void runTests() {
    testTheWheelIsHandedToOneTickLikeAPress();
    testAWheelTurnedWhileNothingTicksIsDropped();
    testTheMouseDeltaIsHandedToOneTickLikeTheWheel();
    testOneFramesMovementIsNotRepeatedByEveryTickOfTheFrame();
    testMouseMovementNothingTicksForIsDropped();
    testTheTickMouseDeltaFollowsAReplayedTickAndIsWhatARecordingKeeps();
    testEdgesNobodyIsComingForAreDropped();
    testDiscardingLeavesTheRunningTicksOwnEdgesAlone();
    testAPressSurvivesUntilATickConsumesIt();
    testOnlyOneTickSeesAGivenPress();
    testATickNeverSeesAPressThatDidNotHappen();
    testAReleaseIsLatchedTheSameWay();
    testActionRespondsToItsKey();
    testPressIsAnEdgeNotALevel();
    testKeyHeldAtStartupIsNotAPress();
    testAnySourceSatisfiesAnAction();
    testDisconnectedPadIsIgnored();
    testKeyAxisIsBipolar();
    testStickDeadzone();
    testDeadzoneRescalesRatherThanClipping();
    testPadAxisCanBeInverted();
    testStrongestSourceWinsRatherThanSumming();
    testUnknownNamesAreInertNotFatal();
    testMouseDeltaIsPerFrame();
    testDefaultBindingsCoverTheBasics();
    testRebindingAddsRatherThanReplaces();
    testOutOfRangeCodesAreRejected();

    testTheCursorModeIsARequestUntilSomethingVetoesIt();
    testTheCursorShapeIsTheEnginesOnlyWhileTheModeIsNotNormal();
    testAConfinedPointerIsRequestedVetoedAndRebasedLikeTheOthers();
    testLosingTheWindowIsAlwaysAWayOut();
    testCapturingTheMouseDoesNotSnapTheView();
    testReleasingTheMouseDoesNotSnapEither();
    testAVetoedCaptureAlsoRebasesTheDelta();

    testTypedCharactersArriveAndDoNotLinger();
    testTypingDoesNotAlsoWalkThePlayer();
    testAPadStillDrivesTheGameWhileANameIsTyped();
    testTakingTheKeyboardIsAnEdgeLikeAnyOther();

    // S14, stage 4: focus navigation holds the game's input while the ring shows.
    testTheSixNavigationActionsAreBoundWhereTheyAreMissing();
    testARebindingMadeBeforeNavigationIsKept();
    testNavigationCaptureHoldsBackTheKeysAndPadButtonsOfEveryOtherAction();
    testNavigationCaptureHoldsBackTheKeyboardOfAnAxisAndNotTheStick();
    testNavigationCaptureHoldsBackTheDpadHalfOfAnAxisToo();
    testNavigationCaptureAndTextCaptureAreIndependentAndBothHold();
    testAReplayedTickIsNotChangedByTheNavigationCapture();
    testAFingerThatJustLandedBegins();
    testAFingerThatStaysDownMovesAndCarriesItsDelta();
    testAFingerThatHasNotMovedIsStillMovedRatherThanStationary();
    testALiftedFingerIsReportedOnceAndThenGone();
    testTwoFingersAreTwoContactsWithTheirOwnDeltas();
    testASecondFingerBeginsWhileTheFirstKeepsMoving();
    testAnIdIsFollowedRatherThanAPositionInTheList();
    testAnUnknownIdIsAbsentRatherThanWrong();
    testAFrameWithNoContactsChangesNothingElse();
    testACountLargerThanTheFilledSlotsProducesNoPhantomFinger();
    testACountBeyondTheArrayIsClampedRatherThanReadPast();
    testTheMouseIsContactZeroForAsLongAsItIsHeld();
    testTheHostOwningThePointerMeansNoContacts();

    testAHiddenRunIgnoresThePointerAndThePadItIsHanded();

    testAPressThatCameAndWentBetweenTwoSnapshotsIsOneFrameDownUnderALimit();
    testWithNoLimitThePressRecordAddsNothingAndIsStillEmptied();
    testThePressRecordTakesNothingAwayAndIgnoresCodesOutOfRange();
    testAReTapOfAKeyTheLastSnapshotReportedDownDoesNotHoldItDown();
    testAPressFromTheLastLimitedWaitIsKeptByThePollAfterTheLimitGoesOff();

    testATriggerBoundToAnAxisRestsAtZero();
    testTwoKeyPairsDriveOneAxis();
    testGamepadConnectedFollowsTheReplayedTick();
    testDefaultStickProcessingIsTodaysFloatsBitForBit();
    testAGamepadIsConnectedByTheMaskTheTickCarries();
    testABindingOnASlotHearsOnlyThatSlot();
    testADisconnectedSlotDrivesNothingWhateverItsButtonsSay();
    testASlotOutOfRangeBindsNothing();
    testASlotlessAxisTakesTheStrongestPadAndTheLowerSlotWinsATie();
    testATriggerThresholdMakesAnActionAndTheDpadMakesAnAxis();
    testASourceIsHeardAsTheKindItIsAndNotTheNextKind();
    testRadialDeadzoneIsCircularAndSaturationAndExponentApply();
    testStickSettingsAtTheEdgesOfTheirRanges();
    testGetVectorIsHeldToLengthOne();
    testAnAxisReadsEachOfItsSourcesAsTheKindItIs();
    testAKeyCodeThatIsNoRealKeyIsStillOnlyAKey();
    testABindingNamesTheSlotItWasGivenAndNothingElse();
    testAWidgetValueIsPartOfWhatTwoTicksAreCompared();
}

TEST_MAIN("test_input", 450)
