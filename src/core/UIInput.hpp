#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/Input.hpp"
#include "core/UICanvas.hpp"
#include "core/UIFieldText.hpp"

namespace Supersonic {

struct UITextFieldComponent;

// Runs the pointer over the scene's interactive UI.
//
// Separate from UISystem, which draws, for one reason: drawing needs ImGui and
// therefore a window, a device and a frame in flight, and none of that can be
// linked into a test. Whether a click lands on the right button is not a
// question about a renderer, and it is the question most worth answering
// without one.
//
// UISystem::Render calls this before it draws, so the two always agree about
// where an element is: both place it with UICanvas::Place from the same
// component, rather than each working it out its own way.
namespace UIInput {

// Updates the hovered/pressed/clicked flags on every UIButtonComponent, and
// runs focus and typing over every UITextFieldComponent.
//
// With the HUD hidden (UICanvas::UIHudSettings, HK15) it clears every one of them, takes the focus off every field and forgets the focus ring, whatever the pointer
// says; PointerOwnerNeeded, AnyTextFieldFocused and NavigationCapturesGameInput answer false in the same state.
//
// This used to return the number of buttons clicked, as a guard a game could
// ask before letting a click through to the world underneath. Nothing ever
// called it, and NO CORRECT GUARD COULD HAVE BEEN BUILT FROM IT - which is why
// it is gone rather than wired up.
//
// It was wrong about the edge. A click lands on the RELEASE, and everything
// that needs guarding fires on the PRESS, so on the frame a guard would read
// the count it is zero for every button. Gating on it would have been a no-op
// that looked like a fix.
//
// It was wrong about the set. Only buttons were counted, and a full-screen
// backdrop panel - the thing this file supports on purpose so a menu swallows
// clicks meant for the game behind it - is not a button. The count read zero in
// exactly the case the guard existed for.
//
// The question a guard has to ask is who owned the pointer when it went DOWN.
// `topmostUnderPointer` below computes that, over panels, fields, buttons, toggles and
// sliders, and the guard is built on it (S14): ResolvePointerOwner, once a frame before
// the ticks, answers it into the registry's UIPointerOwnership, and the tick reads it as
// ViewportInfo::pointerOverGame, which the recording already carries. Anything the
// SIMULATION reads from the UI itself still has to come off what a tick was handed
// (clickedThisTick, a widget's value and changedThisTick) and never off a frame's flag,
// because that is what a replay assigns and no frame count is recorded.
//
// The keyboard is NOT defaulted, and that is on purpose. An inert default is
// exactly the argument a caller forgets, and the symptom would be a field that
// draws, focuses, blinks its caret and silently cannot be typed into - which is
// the whole feature, missing, with nothing to point at. Seventeen call sites
// the compiler names are cheaper than one that fails quietly.
// `stacked` is where the layout pass put anything inside a container. An
// element in it is hit-tested against THAT rectangle rather than against the
// anchor it is no longer using; anything absent places itself as before.
//
// `fields` lays out the line of a text field with bidiEditing (core/UIFieldText.hpp), for its caret and for where a click lands in it. UISystem::Render passes one
// measured in the field's own face; without one every character is taken as half the font size wide (the order on the screen is the same).
using FieldLayouter = std::function<UIFieldText::Line(const UITextFieldComponent&, const std::string&)>;

void Update(entt::registry& registry, const UIRect& gameRect,
            const UICanvas::UIPointer& pointer,
            const UICanvas::UIKeyboard& keyboard,
            const UICanvas::StackedLayout& stacked,
            const FieldLayouter& fields = {});

// Hand this tick the clicks nothing has consumed yet.
//
// Update above runs once per FRAME and a script runs on the TICK, so a click
// left at frame scope is wrong in both directions: a frame that runs no tick
// loses it - six frames out of seven for a 20 Hz game on a 144 Hz display - and
// a frame that runs three reports it to all three, so one press of a button
// does its action three times.
//
// This is the same latch the keyboard already has in Input::BeginTickInput, and
// it lives here rather than beside it because a click belongs to an entity and
// Input deliberately knows nothing about the registry. Call once at the top of
// every tick, before anything reads a click.
//
// A text field's Enter is the same kind of thing and rides the same call: the frame that saw
// it sets submitPending, the first tick after it reads submittedThisTick, and the ticks
// after that read false (UITextFieldComponent).
void BeginTickClicks(entt::registry& registry);

// Throw away clicks no tick is coming for: the editor, a pause menu that stops
// the simulation, a time-travel scrub. Without it they queue and arrive
// together on the first tick after Play, so a button pressed while authoring
// fires when the game starts. Call once on every frame that runs no tick.
void DiscardPendingClicks(entt::registry& registry);

// --- Recording and replaying a tick's clicks ------------------------------
//
// The clicks half of Input::TickInput, which lives here rather than there
// because a click belongs to an entity and Input does not know what one is.
// A click travels as a plain uint64_t KEY for the reason key codes are plain ints
// in that file: the value passes through, and no header describing it has to.
//
// Is the HUD element that takes a tap at this point both one the game must not see (`blocksGame`) and drawn above (layer, z)? What decides between a widget of the
// on-screen controls (core/TouchControls.hpp) and the HUD over it: the pointer-ownership pass's own topmost rule. The layout is the stacks' (empty: none).
bool BlockingElementAbove(const entt::registry& registry, const UIRect& gameRect, float scale, const UICanvas::StackedLayout& stacked, const glm::vec2& point,
                          int32_t layer, int32_t z);

// A BUTTON'S KEY is its stable id (core/EntityIds.hpp) when it has one, and otherwise
// kIndexKeyFlag plus its EnTT index. The id is what makes a recording survive the
// process it was made in: an index is a slot, slots are reused, and a process that had
// churned before it loaded the scene puts a button where a fresh one does not, so a
// recorded index named some other button in the replaying process. The flag cannot
// collide with an id (ids are at most 2^53 - 1), and a button with no id keeps the old
// caveat: its key is only right if no entity churn preceded the scene load.

// Bit 62, set on the key of a button that has no id.
inline constexpr uint64_t kIndexKeyFlag = uint64_t{1} << 62;

// The button's key: its id, or kIndexKeyFlag | index.
uint64_t ClickKeyOf(const entt::registry& registry, entt::entity entity);

// The keys BeginTickClicks just handed this tick, sorted, for a recording to keep.
// Call after BeginTickClicks and before anything reads a click.
std::vector<uint64_t> ClicksThisTick(const entt::registry& registry);

// Install a recorded tick's clicks in place of the live ones.
//
// The replacement for BeginTickClicks, not a supplement to it: it assigns every
// button's clickedThisTick, so a key absent from the recording reads as not
// clicked rather than as whatever the live pointer happened to be doing. A
// replay that let a real click through would be a replay of something else.
//
// A key naming an entity that no longer exists, or one that is not a button, is
// ignored. That is a scene the recording does not match, which checkpoint
// hashing is what actually reports - failing here would only say it later and
// less clearly.
//
// Every text field's submittedThisTick is made false, and its pending Enter dropped: typed
// text is not part of a recorded tick, so a submit cannot be replayed, and a live one must not
// leak into a run that is meant to be of something else. A script that waits for an Enter
// does not hear one during a replay; making that replayable means recording what was typed.
void BeginReplayedTickClicks(entt::registry& registry, const std::vector<uint64_t>& clicked);

// --- Recording and replaying a tick's widget values (S14, stage 3) ---------
//
// The value half of Input::TickInput, as the clicks above are its click half. A toggle or a slider moves in the UI pass, once per FRAME and after the ticks, so a script reading
// it inside a tick would read the last frame's value and a replay would read whatever the person watching it did with the mouse. So the tick is HANDED the values, like a click.

// Every toggle's and slider's value and change edge as this tick has them, in canonical order (toggles by key, then sliders by key). Call after BeginTickClicks, which decides
// the edge, and before anything reads a value.
std::vector<Input::UiValue> ValuesThisTick(const entt::registry& registry);

// Install a recorded tick's values in place of the live ones.
//
// For every widget the list names: the VALUE is the file's (a slider's exact bits, no snapping; a toggle is checked when its bits are not zero) and `changedThisTick` is the
// file's edge flag, NEVER derived from comparing values (a script counting changes would then count what the watcher did). For every widget the list does not name: the value
// is left alone and `changedThisTick` is false. Every widget's `changedPending` is emptied, as BeginReplayedTickClicks empties a click's. A key naming nothing, or naming a
// widget of the other kind, is ignored (a scene the recording does not match, which the checkpoint hashes report).
void BeginReplayedTickValues(entt::registry& registry, const std::vector<Input::UiValue>& values);

// Emit UI_VALUE_CHANGED (EventQueue::kUiValueChanged) for every toggle and slider whose change this tick owns: source the widget's stable id (0 when it has none),
// value[0] the new value (a toggle: 1 or 0), value[1] 0 for a toggle and 1 for a slider. Inside a tick only (EventQueue::Emit refuses anything else), after BeginTickClicks
// or BeginReplayedTickValues has set the edges. What it emits comes from the edges alone, which a replay takes from the file, so a replay emits what the recording did.
void EmitValueChangedEvents(entt::registry& registry);

// Whether any field currently holds focus.
//
// A query rather than something this file acts on: the keyboard veto belongs to
// whoever owns the frame, so UIInput stays free of global state as well as free
// of a window, and its tests need no reset.
bool AnyTextFieldFocused(const entt::registry& registry);

// --- Who owns the pointer (S14) ---------------------------------------------
//
// The question a game has to ask before it acts on a tap is not "is the pointer over a button now" but "who owned the pointer when it went DOWN": the click
// of a button lands on the RELEASE, a world tap fires on the PRESS, and a drag that began on a slider stays the slider's after the pointer leaves it. This is the
// answer, decided ONCE PER FRAME BEFORE THE TICKS RUN, because the ticks of a frame read the ViewportInfo the frame before published (BuildUI runs after the ticks)
// and a touch screen makes that visible: the pointer jumps to the finger at the press and stays where it lifted, so a tap on empty space right after a tap on a
// button would be swallowed, and a tap on a button right after a tap in the world would not be guarded.
//
// The rule, and it is the whole of it. `blocks` is true when the TOPMOST element under the pointer (the same Topmost Update uses: layer, then type rank, then position
// in its view) is a button, a text field, a toggle or a slider whose own blocksGame is true, or a panel whose blocksGame is true. A panel with it false never
// blocks the game (and still covers a lower-layer button for the UI, exactly as before); a hidden or clipped element is not under the pointer at all; a pointer that
// is not active (off the viewport, locked) is under nothing. A DISABLED button still blocks: it is drawn and it covers. At a press edge (down now, not down at the
// last call) pressedOnUI = blocks; it is kept while the pointer is down OR was down at the last call, so the RELEASE frame still belongs to the press, and cleared on
// the first frame with neither. `owned` = (down or was down) ? pressedOnUI : blocks. A drag that starts on empty space and crosses a button is therefore the
// game's throughout and presses nothing; one that starts on a slider and leaves it is the UI's until the release.
//
// FRAME SCOPE, NEVER RECORDED. The struct is in the registry's context and is overwritten by the next call; a tick must not read it. What a tick reads is
// ViewportInfo::pointerOverGame, which ResolvePointerOwner FOLDS this into (set false while the UI owns the pointer) and which the recording already carries, so a replay
// overwrites the fold with what the recording says and the live pointer cannot change it.
struct UIPointerOwnership {
    // The topmost element under the pointer blocks the game, THIS frame (the `blocks` above), whatever a held press began on.
    bool pointerOverUI{false};
    // The press this frame is in began on a blocking element. Kept through the release frame.
    bool pressedOnUI{false};
    // Whether the pointer was down at the previous call, which is how a press edge is told (the caller's own `wasDown` is not read: a replay, a pause and a
    // frame that never called this would each make it wrong).
    bool lastDown{false};
    // The answer: the UI owns the pointer this frame, and a game must not act on it.
    bool owned{false};
    // A press that began on the UI has not been handed to a tick yet (BeginTickClicks does that): a tap shorter than the gap between two ticks - a 20 Hz game on a
    // 144 Hz display - ends before the tick that reads its latched press edge, and without this that tick would be told the pointer is over the game. Cleared by
    // BeginTickClicks and by DiscardPendingClicks, as a click's latch is.
    bool pressPending{false};
    // The element under the pointer that decided it, or none. Informational: it is a handle, which survives a scene load in the context, so it is only as
    // good as the frame it was written in.
    entt::entity topmost{entt::null};
};

// Whether the registry holds anything that can own the pointer: a button, a text field, a toggle or a slider, or a panel with blocksGame. A registry with none (a
// scene of labels, a game that draws its own menus) needs no layout and no hit test, and the caller that would compute the layout asks this first.
bool PointerOwnerNeeded(const entt::registry& registry);

// The ONE writer of UIPointerOwnership (see above). `gameRect` is the rectangle the UI is laid out in, `stacked` its layout (the caller computes it for the
// same rectangle and scale as UIInput::Update's, and does not when PointerOwnerNeeded is false: it may then pass an empty one, which this does not read). Only
// `pointer.position`, `pointer.down` and `pointer.active` are read; `wasDown` is ignored, for the reason `lastDown` gives.
//
// Then the FOLD: when the registry's context holds a ViewportInfo whose pointerOverGame is true, it is set false while the UI owns the pointer. Nothing is
// written to ViewportInfo otherwise, and a registry with none is left without one.
//
// Early out: PointerOwnerNeeded false clears the struct (all but lastDown, which keeps following the pointer) and does nothing else.
void ResolvePointerOwner(entt::registry& registry, const UIRect& gameRect,
                         const UICanvas::UIPointer& pointer,
                         const UICanvas::StackedLayout& stacked);

// --- A second finger (HU14, UICanvas::UIMultiTouchSettings) ------------------------------------------------------------------------------------------------

// A finger other than the pointer's holding a widget, from its landing until Update has seen it lift.
struct UIFinger {
    int contact{-1};
    entt::entity element{entt::null};   // the button, toggle or slider it landed on
    int kind{0};                        // which of the entity's widgets (internal)
    glm::vec2 position{0.0f};
    bool down{true};
    bool wasDown{false};                // as of the last Update
};
struct UIFingers {
    std::vector<UIFinger> held;         // in the registry's context
};

// The frame's work for the other fingers, before the ticks (UISystem::ResolvePointerOwner calls it): follows the fingers that hold a widget, and gives a finger that
// has just landed (Began) the enabled button, toggle or slider it is on, unless something holds that already or `skip` answers true for the contact (the pointer's own
// finger, or one already claimed). Returns the contacts the game must not see: those that landed on any element that takes the game's tap. With the setting off, the
// HUD hidden or no rectangle it forgets every finger and returns none. Update then drives each held widget with its finger in place of the pointer.
std::vector<int> UpdateFingers(entt::registry& registry, const UIRect& gameRect, const UICanvas::StackedLayout& stacked, std::span<const Contact> contacts,
                               const std::function<bool(const Contact&)>& skip = {});

// --- Toggles and sliders: the values the UI changes (S14) -------------------------------------------------------------------------------
//
// A toggle flips (or, in a radio group, is chosen) by a click on it, and a slider moves by a drag, both inside Update. These are the same changes made from the
// registry's side, so that every way of changing a value - the pointer, a navigation key, a script - applies the same rules and leaves the same latch.

// The player chose this toggle (a click on it, a navigation accept). A checkbox (group 0) flips; a radio toggle is checked and every other toggle of its group is
// unchecked (UICanvas::ResolveRadio). Every toggle whose value changed has its change latch set (changedPending), siblings included: a script counting changes on a
// radio group hears the one that lost the check as well. Returns whether any value changed. An entity that is not a toggle, and a DISABLED toggle, change nothing.
bool ActivateToggle(entt::registry& registry, entt::entity entity);

// Sets a toggle's value as a script or a game does, with the same radio rule (checking one unchecks its group; unchecking one just unchecks it). The change latch is
// set on every toggle that changed only when `markChanged` is true: a script that writes a value knows it did, and a latch it did not ask for would tell the same
// script about its own write one tick later. Works on a disabled toggle (a game may set what a player cannot). Returns whether any value changed.
bool SetToggleChecked(entt::registry& registry, entt::entity entity, bool checked, bool markChanged);

// Sets a slider's value, clamped to its range and snapped to its step (UICanvas::SnapSliderValue). Latched as SetToggleChecked's is, by `markChanged`. Returns whether the
// value changed. An entity that is not a slider changes nothing.
bool SetSliderValue(entt::registry& registry, entt::entity entity, float value, bool markChanged);

// The ownership as of the start of this frame. A registry that never had one is not owned. FOR FRAME-SCOPE USERS (the editor's pick and tile brush); NOT FOR A
// TICK: a tick reads ViewportInfo::pointerOverGame, which is what a recording keeps.
const UIPointerOwnership& PointerOwner(const entt::registry& registry);

// --- Focus navigation (S14, stage 4) ---------------------------------------------------------------------------------------------------------
//
// Opt-in (UICanvas::UINavigationSettings::enabled, default off). The state machine is UICanvas::UpdateNavigation, a pure function; this is its registry half: the
// candidates (visible, enabled, not hidden by a container and not clipped buttons, toggles and sliders, in the rectangles the layout pass gave them), the input
// (UICanvas::UINavInput in the registry's context, consumed here), and applying the result with the rules a pointer uses - an accept on a button marks it clicked and
// latches clickPending exactly as a release does, so ClicksThisTick, the recording and a script's wasClicked all see it; a toggle goes through ActivateToggle; a
// slider steps through SetSliderValue (latched, so wasChanged and UI_VALUE_CHANGED hear it). All of it runs at the END of Update, so a click the pointer made and
// the state this reads are the same frame's. Focus and the ring are FRAME-SCOPE state: never recorded, never hashed, never given to a script.

// Assembles this frame's UINavInput from the six NavAction actions (Input::WasPressed) and the pointer (a mouse delta, or the left button down, with the cursor not
// locked), and stores it in the registry's context for the next Update to consume, as the editor and the app assemble UIKeyboard. Does nothing and clears any input
// left over when navigation is not enabled in the registry's UINavigationSettings, or when `active` is false (the editor's viewport does not have the keyboard, a
// game that is not playing). When enabled it first calls Input::EnsureNavigationBindings, so the first frame it is on registers the six actions.
// With UINavigationSettings::leftStick or repeatDelay set it also adds the left stick's push and the auto-repeat (UICanvas::ApplyHeldNavigation).
void PublishNavigationInput(entt::registry& registry, bool active);

// The frame's time, which the auto-repeat counts: the frame owner says it before each PublishNavigationInput, which spends it. A frame owner that never says it
// never repeats.
void SetNavigationFrameTime(entt::registry& registry, float seconds);

// Forgets the focus and the ring, and any input waiting. For the moments the handle could name another entity or nothing at all: a scene load and Play and Stop (a
// context object survives registry.clear(), and the slot may be recycled). Update validates the handle every frame as well; this is the belt to that brace.
void ResetNavigation(entt::registry& registry);

// Whether the game's own input is held back this frame: navigation enabled, captureGameInput set, the ring visible and the focus naming a live element. The frame
// owner hands it to Input::SetNavigationCaptureActive, as it hands AnyTextFieldFocused to the text capture.
bool NavigationCapturesGameInput(const entt::registry& registry);

// Whether the left stick is held back as well: the above, in a game whose navigation the stick drives (UINavigationSettings::leftStick). The frame owner hands it to
// Input::SetNavigationStickCapture.
bool NavigationCapturesStick(const entt::registry& registry);

} // namespace UIInput

} // namespace Supersonic
