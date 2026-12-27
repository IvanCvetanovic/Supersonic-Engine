#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <entt/entt.hpp>
#include <string>

#include <glm/glm.hpp>

namespace Supersonic {

// Where an element attaches to the screen.
//
// A HUD authored against one window size has to survive every other one, and
// the only way that works is for each element to say which edge or corner it
// belongs to. An offset alone puts the score in the top-left at 1280x720 and
// somewhere in the middle of a 4K screen.
enum class UIAnchor : uint8_t {
    TopLeft = 0,
    TopCenter,
    TopRight,
    MiddleLeft,
    Center,
    MiddleRight,
    BottomLeft,
    BottomCenter,
    BottomRight,
};

// A rectangle in screen pixels: min is the top-left corner.
struct UIRect {
    glm::vec2 min{0.0f};
    glm::vec2 max{0.0f};

    glm::vec2 size() const { return max - min; }
};

// Screen-space layout for HUD elements. No renderer, no ImGui, no Vulkan - the
// arithmetic that decides where things land is the part that is wrong in subtle
// ways at resolutions nobody tested on, so it lives on its own and is tested on
// its own.
namespace UICanvas {

// Height the HUD is authored against. An element 40 pixels tall stays 40
// pixels tall at 1080p, and grows or shrinks proportionally elsewhere, so a
// health bar is the same fraction of the screen on a laptop and a 4K monitor.
inline constexpr float kReferenceHeight = 1080.0f;
// The width a UIScaleSettings of the defaults is authored against (16:9 at the height above); only the Width, Shrink and Match modes read it.
inline constexpr float kReferenceWidth = 1920.0f;

// Multiplier taking authored units to pixels on a screen of this size.
float ScaleFor(const glm::vec2& screenSize);

// How a window's size becomes the UI scale (S13). The default is exactly the model above: the window's height over 1080, with no limit, times one.
//
// A game or S20 holds one of these in the registry context (like ViewportInfo) and not in a scene; absent means the defaults. Every pass that scales
// reads it through ScaleOf below, so the input pass and the draw pass cannot disagree about it - which is the failure UISystem.hpp warns about.
struct UIScaleSettings {
    enum class Mode : uint8_t {
        Height,   // height / referenceHeight: today's model, and the default
        Width,    // width / referenceWidth
        Shrink,   // the smaller of the two: a portrait phone no longer gets a 2.2x HUD
        Match,    // exp(lerp(log(width / referenceWidth), log(height / referenceHeight), match)): Unity's CanvasScaler rule. 0 is Width, 1 is Height
    };

    Mode mode{Mode::Height};
    float referenceHeight{1080.0f};
    float referenceWidth{1920.0f};
    float match{0.0f};      // Match only; clamped to 0..1
    float userScale{1.0f};  // a player's own factor, multiplied in last (a value that is not above zero is taken as 1)

    // Limits on the result, in scale. ZERO MEANS NO LIMIT, which is what keeps today's model unclamped: a default that clamped would have moved the
    // answer for any panel under 270 pixels tall or over 8640.
    float minScale{0.0f};
    float maxScale{0.0f};
};

// ScaleFor under `settings`. A dimension the mode reads that is not above zero answers 1, like the one-argument form; a NaN is not above zero, in Width, Shrink and Match.
// (Height IS the one-argument form to the bit, so a NaN height there is that function's answer, which is NaN: no window supplies one.) A reference that is not a finite number
// above zero is the default reference. Between its ends Match uses std::exp and std::log: that is the UI only (a rectangle may differ in the last bit between libms, clicks
// are recorded by entity, nothing in the simulation reads one); AT its ends, `match` 0 and 1 (and anything outside 0..1), it is exactly Width and Height, to the bit.
float ScaleFor(const glm::vec2& screenSize, const UIScaleSettings& settings);

// Which way the screen-space HUD reads (HU5). A game or its layer holds one of these in the registry context, like UIScaleSettings; absent means left to right. Not scene
// data: never saved with a scene, never hashed or recorded, and PlayMode's Stop puts back what Play found.
//
// RIGHT TO LEFT MIRRORS THE SCREEN-SPACE HUD about the game rectangle's vertical middle, for both passes from the one layout: anchors, offsets, stack order, a panel's
// fill, a toggle's box and caption, a horizontal slider's ends and a screen-space shape; a navigation's left and right swap with them. World-space labels and shapes stay
// where the world puts them, pictures are not flipped, and a text field's contents are drawn as typed. A click is taken where the picture is and recorded by the widget it
// hit, so a recording made one way replays the other way round; only a game's own hit test inside a tick sees the difference (under FollowLanguage, the machine's language).
struct UIDirectionSettings {
    enum class Direction : uint8_t {
        LeftToRight,
        RightToLeft,
        FollowLanguage,   // right to left when the string tables' current language is written that way (Locale::IsRightToLeft)
    };

    Direction direction{Direction::LeftToRight};
    bool hyphenJoinsNumbers{false};   // core/UIText.hpp: after Arabic letters a hyphen between two numbers stays with them
};

// The words the manifest's "UIDirection" and --ui-direction take: "ltr", "rtl" and "language". Anything else is nothing.
std::optional<UIDirectionSettings::Direction> DirectionNamed(std::string_view word);

// What the settings and the current language amount to: what the layout and both passes act on.
struct UIFlow {
    bool rightToLeft{false};
    bool hyphenJoinsNumbers{false};
};
UIFlow FlowOf(const entt::registry& registry);

// `rect` reflected about the vertical middle of `screen`.
UIRect Mirrored(const UIRect& rect, const UIRect& screen);

// Whether the scene's HUD is there at all (HK15). A game or its layer holds one of these in the registry context, like UIScaleSettings; absent means visible.
// It is a setting and not scene data: never saved with a scene, never hashed, never recorded, and PlayMode's Stop puts back what Play found.
//
// HIDDEN MEANS GONE TO BOTH PASSES, and not only unpainted. UISystem::Render draws nothing; UIInput::Update leaves every element unhovered, unpressed, unclicked
// and unfocused and drops the focus ring; PointerOwnerNeeded and NavigationCapturesGameInput answer false, so a hidden blocking panel or button does not take the
// game's tap (UIInput::ResolvePointerOwner then leaves ViewportInfo::pointerOverGame alone) and a hidden HUD does not hold the game's keys. Every component keeps
// its state, so showing it again is exact. It covers the scene's UI components only: a layer's own ImGui drawing and a ScreenOverlay are not the HUD.
struct UIHudSettings {
    bool visible{true};
};

// A SECOND FINGER (HU14). The HUD has one pointer, the mouse, which on a phone is the first finger. With `enabled` in the registry's context every other finger
// (Input::DeviceContacts) presses a button or a toggle and drags a slider of its own, at the same time as the first: it keeps the element it landed on until it lifts,
// and one that lands on an element that takes the game's tap is claimed (Input::ClaimContacts), so the game and a recording do not see it. Off unless a game asks.
// Like the HUD's other settings: not saved, not hashed, and PlayMode's Stop puts back what Play found.
struct UIMultiTouchSettings {
    bool enabled{false};
};

// The registry context's UIHudSettings::visible, or true when none is published.
bool HudVisible(const entt::registry& registry);

// The scale of a game rectangle: ScaleFor under the registry context's UIScaleSettings, or the defaults (which are the one-argument ScaleFor exactly) when
// none is published. Lives here and not in UISystem because UIInput is free of ImGui and cannot call UISystem, and both passes need it.
float ScaleOf(const entt::registry& registry, const UIRect& gameRect);

// Where a stack put each of its children, for the one frame it is true.
//
// Computed ONCE per frame and handed to both the input pass and the draw pass.
// UIInput and UISystem each used to call Place() for themselves, which is safe
// only while both compute the same answer - and the moment a stack decides an
// element's position, "compute it twice" becomes "compute it twice from
// different information". A click target that does not match what is on screen
// is the exact failure UISystem.hpp's own header warns about.
using StackedRects = std::unordered_map<entt::entity, UIRect>;

// The layout pass's whole answer: where things landed, and what must not be
// drawn or hit-tested at all.
//
// The second half exists because "no rectangle" and "nothing to draw" are not
// the same thing, and treating them as one had a specific, bad symptom. An
// element the layout skipped falls back to placing itself from its own anchor -
// which is correct for an element that was never in a container, and wrong for
// one whose container is hidden. UIButtonComponent's anchor defaults to
// Center, so hiding a menu did not remove it: it stacked every button on the
// middle of the screen, invisible, over whatever was really there.
//
// So a hidden container names its descendants here, and both passes skip them
// exactly as they skip an element whose own `visible` is false. Computed once,
// by the pass that already knows the hierarchy, rather than re-derived by each
// consumer - the same argument the rects themselves are shared for.
// The boundary, stated because the editor lets you cross it: this names a
// hidden stack's DESCENDANTS, not the stack entity itself. Nothing draws a
// UIStackComponent, so for every caller today that is the same thing - but an
// entity can carry a stack and a panel at once (the inspector's add-component
// menu offers both), and hiding the stack on such an entity leaves its own
// panel painted. That is the component model being literal rather than a bug:
// `panel.visible` is the panel's answer. If a caller ever wants one flag for
// both, it should say so by setting both.
struct StackedLayout {
    // Right to left (UIDirectionSettings): `rects` are already reflected, and an element the layout places for itself is reflected too.
    bool mirrored{false};

    StackedRects rects;

    // Everything inside a hidden container, at any depth - and, since card S5, every entity that is switched off
    // (core/Activation.hpp) together with everything under it: the entity ITSELF is in the set as well. Both passes skip
    // what this holds, and the layout takes no row for it.
    std::unordered_set<entt::entity> hidden;

    // What each element is confined to by an ancestor that clips, already
    // intersected down the chain so a panel inside a panel is bounded by both.
    // An entity absent from this map is not clipped by anything.
    //
    // Computed ONCE, here, beside the stack rects and for the same reason the
    // header above gives for those: the draw pass and the hit test both need
    // it, and two places deriving it independently is two places that have to
    // agree about where a click lands. That is the failure UISystem's header
    // already warns about for anchors, and it is worse for a clip - a row
    // scrolled out of sight that still takes the press looks like nothing at
    // all until somebody clicks empty space and a button fires.
    StackedRects clips;

    bool Hidden(entt::entity entity) const { return hidden.count(entity) != 0; }

    // The rectangle this element may draw and be clicked in. `fallback` is
    // what an unclipped element gets, which is the whole screen.
    UIRect ClipFor(entt::entity entity, const UIRect& fallback) const {
        const auto it = clips.find(entity);
        return it == clips.end() ? fallback : it->second;
    }

    // True when an ancestor's clip has closed to nothing - the element is
    // inside a panel scrolled entirely off, or one intersected away by a
    // second clip that does not overlap it. Distinct from Hidden, which is
    // about a container's own `visible` flag, and treated the same way by
    // both passes: not drawn, not clickable.
    bool Clipped(entt::entity entity) const {
        const auto it = clips.find(entity);
        if (it == clips.end()) return false;
        return it->second.max.x <= it->second.min.x || it->second.max.y <= it->second.min.y;
    }
};

// Stacks a run of elements along one axis and returns where each one goes.
//
// Every UI element in this engine placed itself from an anchor and an offset,
// which means the author computes every position by hand and re-computes them
// all whenever anything changes size. A menu of five buttons is five offsets
// that have to agree, and a label whose text got longer moves nothing.
//
// This is the whole of what Godot's VBoxContainer, HBoxContainer and
// CenterContainer do that matters here - the game uses 6, 5 and 4 of them and
// one ScrollContainer, so a stack with an anchor covers fifteen of its sixteen
// container uses. Deliberately not a layout SYSTEM: no flex, no weights, no
// nesting rules. Those can be added when something needs them, and a general
// layout engine nobody needed is a large thing to maintain for one menu.
//
// `sizes`, `spacing` and `offset` are in authored units and the returned rects
// are in `screen` pixels, so the caller measures once and places once. The
// block is sized to its contents and then placed by the anchor as a unit -
// which is what makes "centred" mean the GROUP is centred rather than each
// child being centred independently and landing on top of the others. It lands
// on exactly the rect Place() gives one element of its size, at every scale.
//
// Pure: no registry, no ImGui, no device. It is the arithmetic, and it is the
// part that is wrong in ways a screenshot does not show.
//
// THIS OVERLOAD SCALES BY THE DEFAULT MODEL, `ScaleFor(screen.size())` (the screen's height over 1080), because it has no registry to read a `UIScaleSettings` from. A game
// that publishes settings lays a stack out through the overload below with `ScaleOf(registry, rect)`, as the engine's own passes do (`UISystem::LayoutStacks` takes that
// scale); calling this one under settings would silently place the block at the old scale.
std::vector<UIRect> LayoutStack(const std::vector<glm::vec2>& sizes, bool horizontal,
                                float spacing, UIAnchor anchor, const glm::vec2& offset,
                                const UIRect& screen);

// The same layout, into an AREA that is not the screen, at a scale that is.
//
// Once stacks nest, "where does this block go" and "how big is an authored
// unit" stop being the same question. The overload above answers both from one
// rect, which is right for a stack anchored to the screen and wrong for a stack
// anchored inside its parent: deriving the scale from a 200-pixel-tall row
// would shrink its contents to a fifth of the size the identical row gets at
// the top level.
//
// So `area` places and `scale` sizes. A caller laying out a tree computes the
// scale ONCE from the game rect and passes it down unchanged, which is what
// makes a button the same size wherever it is nested.
std::vector<UIRect> LayoutStack(const std::vector<glm::vec2>& sizes, bool horizontal,
                                float spacing, UIAnchor anchor, const glm::vec2& offset,
                                const UIRect& area, float scale);

// What a stack of these children would MEASURE, in authored units.
//
// The same block arithmetic LayoutStack does before it places anything, minus
// the placing - so a parent can reserve room for a nested stack without laying
// it out twice and without the two disagreeing.
glm::vec2 MeasureStack(const std::vector<glm::vec2>& sizes, bool horizontal, float spacing);

// Where a world point lands on the screen, or false when it does not.
//
// Returns false for a point behind the camera or outside the depth range, and
// that is the whole reason it returns a bool rather than a position: a point
// behind the viewer still has coordinates, and they are the MIRRORED ones in
// front of it. A caller that ignores the check draws a name plate for a unit
// that is off behind its shoulder.
//
// `outScreen` is x and y in pixels within `screen`, and z as depth in 0..1 -
// which a caller can sort on when two labels overlap.
//
// Pure arithmetic and no Vulkan, so a test can check the corners of a known
// frustum land on the corners of a known rectangle without a device.
bool ProjectToScreen(const glm::mat4& viewProj, const glm::vec3& world, const UIRect& screen,
                     glm::vec3& outScreen);

// Places an element of `size` at `offset` from its anchor, both in PIXELS.
//
// Every caller scales authored units first. This line once said authored
// units, and LayoutStack took it at its word: its stacks sat right only at a
// window 1080 pixels tall.
//
// The offset always runs *inward* from the anchored edge, so the same offset of
// (16, 16) means "16 in from the corner" whichever corner is chosen, rather
// than pushing a bottom-right element off the screen.
UIRect Place(UIAnchor anchor, const glm::vec2& offset, const glm::vec2& size,
             const UIRect& screen);

// Spreads `rect` across `screen` on the axes asked for, leaving the others.
//
// The nine-point anchor plus a fixed size says where something sits and how big
// it is, and there is one shape it cannot say at all: "as wide as the screen,
// whatever the screen is". Godot spells that with anchors on all four edges and
// uses it constantly - a menu background, the dim behind a modal, the strip a
// bottom bar sits on. Wolf Brigade wants it four times.
//
// The alternative was authoring a panel wide enough for any display and letting
// it hang off both sides, which is wrong on an ultrawide, wrong again on the
// next one, and silently so.
//
// Deliberately two bools rather than four edge anchors. Every caller wants a
// full bleed on an axis, none wants "twenty pixels in from both edges", and
// four offsets would be a second layout model beside the one that already
// works. The axis NOT filled keeps its anchor and size, which is exactly the
// bottom bar: as wide as the screen, 132 tall, pinned to the bottom.
UIRect Stretch(const UIRect& rect, const UIRect& screen, bool fillWidth, bool fillHeight);

// Same, for something whose size is only known after measuring - a run of text.
// Identical rules; separate name because the caller has to measure first.
inline UIRect PlaceMeasured(UIAnchor anchor, const glm::vec2& offset,
                            const glm::vec2& measuredSize, const UIRect& screen) {
    return Place(anchor, offset, measuredSize, screen);
}

// True when a point falls inside the rectangle, edges included.
bool Contains(const UIRect& rect, const glm::vec2& point);

// Left portion of a rect, for a bar that fills from 0 to 1. Clamped, because a
// health value can go negative in the same frame the death handler runs.
UIRect FillHorizontal(const UIRect& rect, float fraction);


// ---------------------------------------------------------------------------
// Interaction
//
// The HUD could be drawn but not touched: no hit testing existed anywhere, so
// a shipped game could not have a main menu, a pause screen or a single
// button. What follows is the part that decides whether a press counts as a
// click, which is where the mistakes are - and none of them are visible in a
// screenshot, so it lives here rather than in the renderer.
// ---------------------------------------------------------------------------

// The pointer for one frame.
struct UIPointer {
    glm::vec2 position{0.0f};

    bool down{false};

    // Last frame, so a press EDGE can be told from a button already being held.
    // Without it, dragging a held pointer onto a button would press it, and a
    // player dragging across a menu would trigger everything they crossed.
    bool wasDown{false};

    // False when something else owns the pointer - an editor panel over the
    // viewport, or a game that has released the mouse. Interaction stops
    // entirely rather than the element merely not being hovered.
    bool active{true};
};

// What a button carries from one frame to the next.
struct UIButtonState {
    bool hovered{false};

    // Held, having been pressed on this button. Stays true while the pointer
    // is dragged off it, which is what lets a player slide off a button they
    // did not mean to press and back on again.
    bool pressed{false};

    // Released over this button, true for exactly one frame.
    bool clicked{false};
};

// Advances one button. `previous` is that button's state last frame.
UIButtonState UpdateButton(const UIButtonState& previous, const UIRect& rect,
                           const UIPointer& pointer);

// ---------------------------------------------------------------------------
// Skins, sliders and radio groups (S14)
//
// The state machines of the value widgets, pure like UpdateButton above: no registry, no ImGui, no device, so a table can pin every rule.
// ---------------------------------------------------------------------------

// Which of a button's pictures to show (UIStateSkin).
enum class SkinState : uint8_t { Normal = 0, Hover, Pressed, Disabled, Focused };

// Disabled beats pressed, pressed beats hovered, hovered beats focused, and focused beats normal. A held button reads as held although the pointer is still over it,
// as its colour fill does; a focused button the pointer is also over shows the hover (the focus ring is drawn either way).
SkinState ChooseSkinState(bool enabled, bool pressed, bool hovered, bool focused);

// A slider's axis and what it may hold.
struct UISliderRange {
    float minValue{0.0f};
    float maxValue{1.0f};
    // The increment a value snaps to, counted from minValue; zero or less is continuous.
    float step{0.0f};
    // A horizontal slider's minimum is at its left; a vertical one's is at its BOTTOM (a fader).
    bool horizontal{true};
};

// What a slider carries from one frame to the next.
struct UISliderState {
    bool hovered{false};
    // Held, having been pressed on this slider; stays true while the pointer is dragged off it and ends when the pointer comes up.
    bool dragging{false};
    float value{0.0f};
    // Where on the handle, along the axis in pixels, the press took it (zero for a press on the track).
    float grabOffset{0.0f};
    // The value moved on THIS call.
    bool changed{false};
    // Where the pointer was the last time this drag read it, in the pointer's own coordinates. A held drag takes the value from the pointer only when the pointer is
    // somewhere else: a drag over a layout something else moves (a script that sets the UI scale from this very slider re-lays the track under a pointer that is not moving)
    // would otherwise read the new rectangle each frame, set the scale again and flip between two values for as long as the button is held. Meaningful only while `dragging`.
    glm::vec2 lastPointer{0.0f, 0.0f};
};

// Where a slider's parts are inside its rectangle: the handle is a square the rectangle's cross-axis size (or the whole length, when that is shorter), centred
// on the value's fraction of the travel; the track is 40 percent of that thickness and spans the whole length; the fill is the track from the minimum end to the
// handle's centre. `fraction` is the value as 0..1 (zero for a degenerate range).
struct UISliderGeometry {
    UIRect track;
    UIRect fill;
    UIRect handle;
    float fraction{0.0f};
};
UISliderGeometry SliderGeometry(const UISliderRange& range, float value, const UIRect& rect);

// `value` held to the range and snapped to the step. A degenerate range (maximum not above the minimum) or a non-finite one is the minimum, and a NaN value is the
// minimum; the result is always inside the range.
float SnapSliderValue(const UISliderRange& range, float value);

// One keyboard or pad step: the step (a tenth of the range when it is zero) up for a positive direction, down for a negative, snapped. Direction zero only snaps.
float StepSlider(const UISliderRange& range, float value, int direction);

// Advances one slider. `previous` is its state last frame. A press that lands on the HANDLE keeps where it was grabbed; one on the track jumps the handle's centre to
// the pointer; the drag then follows the pointer until it comes up, wherever it goes (the rectangle is not tested again, as a held button's is not); the value is
// clamped and snapped like SnapSliderValue. A pointer that is not active resets the drag and leaves the value alone. `changed` says the value moved on this call, which a
// press on the handle where it already is does not.
UISliderState UpdateSlider(const UISliderState& previous, const UISliderRange& range, const UIRect& rect,
                           const UIPointer& pointer);

// One toggle as a radio group sees it.
struct UIRadioEntry {
    int group{0};
    bool checked{false};
};

// The player chose entry `activated`. A group of zero or less is a CHECKBOX: it flips. A group above zero is a RADIO group: the chosen entry is checked and every other
// entry of that group is unchecked; choosing the one already checked changes nothing unless another of its group was also checked (an authored scene may start so), in
// which case it makes the group exclusive. Entries of other groups are never touched. Returns whether any entry changed; an index past the end changes nothing.
bool ResolveRadio(std::vector<UIRadioEntry>& entries, size_t activated);

// ---------------------------------------------------------------------------
// Typing
//
// The other half of "the HUD could be drawn but not touched": it could be read
// but not written to. A game could show a score and could not ask for a name.
// ---------------------------------------------------------------------------

// The keyboard for one frame, assembled by the caller.
//
// Characters and edit keys arrive from different places on purpose. A character
// is what the OS decided the keystroke MEANS - after shift, after the layout,
// after a dead key - and only a character callback knows it. Backspace is not a
// character and has to repeat while held, and the only thing here that knows
// the OS repeat delay is ImGui. Merging them into one ordered event queue was
// the first design and it bought exactly that ordering, at the price of a
// second GLFW callback and a discriminated union; see EditText for the one case
// where not having it shows.
struct UIKeyboard {
    // Not owned, and valid only for this frame.
    const unsigned int* characters{nullptr};
    int characterCount{0};

    bool backspace{false};
    bool deleteForward{false};
    bool caretLeft{false};
    bool caretRight{false};
    bool caretHome{false};
    bool caretEnd{false};

    bool submit{false};   // Enter
    bool cancel{false};   // Escape

    // A field with bidiEditing (core/UIFieldText.hpp) reads these; every other field ignores them.
    bool extendSelection{false};   // Shift: an arrow, Home, End or a click moves one end of the selection
    bool selectAll{false};         // Ctrl+A

    // False when something else owns the keyboard - an ImGui text box, or an
    // editor that is not playing. Nothing is typed and nothing takes focus, but
    // focus already held is KEPT: moving the mouse off the viewport must not
    // lose half a typed name.
    bool active{true};
};

// Where the caret is, and what the field was asked to do this frame.
struct UITextEditState {
    // A BYTE index into the value, always on a UTF-8 lead byte. Bytes rather
    // than characters because every edit is a splice into a std::string, and a
    // character index would have to be converted at every one of them.
    int caret{0};

    // True for exactly one frame, like a button's `clicked`.
    bool submitted{false};
    bool cancelled{false};
};

// Applies one frame of typing to `value`, in place.
//
// maxLength counts CHARACTERS, not bytes, and zero or less means no limit. A
// field authored to hold 24 that took 24 plain letters but only 12 accented
// ones would be a bug report rather than a design - the author counted what
// they can see. Bytes matter in exactly one other place, the fixed buffer the
// script ABI copies into, and conflating the two limits is the mistake.
UITextEditState EditText(const UITextEditState& previous, std::string& value,
                         int maxLength, const UIKeyboard& keyboard);

// ---- Nine-slice ---------------------------------------------------------
//
// One patch of a sliced image: where it goes on screen and which part of the
// texture it shows.
struct UIPatch {
    UIRect rect;
    glm::vec2 uvMin{0.0f, 0.0f};
    glm::vec2 uvMax{1.0f, 1.0f};
};

// Cuts a box and its texture into the nine patches a bevelled frame needs.
//
// The corners keep their size, the top and bottom edges stretch horizontally,
// the left and right edges stretch vertically, and the middle stretches both
// ways. Stretched whole instead, a 32-pixel rounded corner on a 400-pixel
// panel becomes a 400-pixel ellipse - which is why a HUD without this ends up
// with one asset per distinct panel size.
//
// `border` is in TEXTURE PIXELS and `textureSize` is what turns it into a
// fraction. `scale` is the UI scale, applied to the on-screen border so a
// frame keeps its proportion of the display like every other size here.
//
// Returns how many patches were written, and writes nothing at all when the
// image should be drawn as one quad - a zero border, an unknown texture size,
// or a box too small to hold its own corners. THAT LAST CASE IS THE ONE WORTH
// NAMING: a 40-pixel-wide box with 32-pixel borders has a middle of negative
// width, and the naive arithmetic produces patches that overlap and read as a
// doubled, mirrored frame. Shrinking the borders to fit would silently
// redesign the art, so the whole thing falls back to a plain stretch and the
// author sees the frame they authored, smeared, which is a legible symptom.
//
// Static and pure, and out here rather than inside the draw loop, because
// nine rectangles and eighteen texture coordinates is precisely the sort of
// arithmetic that is off by one edge and looks almost right.
int SliceNine(const UIRect& box, const glm::vec2& textureSize, float left, float top,
              float right, float bottom, float scale, UIPatch out[9]);

// SliceNine with the edges and the middle REPEATED instead of stretched: each tile has the size that part of the picture has at `scale`, they start at the top left,
// and the last one of a row or a column is cut and shows that much of the picture. The corners are SliceNine's. With no border at all the whole picture (the window
// uvMin to uvMax, which may be mirrored; a framed picture ignores it, as SliceNine does) is repeated over the box.
//
// Fills `out` and returns how many patches it holds; 0 means one quad, where SliceNine says so. A box that would need more than kMaxTiledPatches is not tiled:
// `capped` is set and the answer is SliceNine's (0 with no border). Half a texel of the border can show at a tile's edge under linear sampling, so a tiled
// picture wants Nearest, or art whose middle runs into itself.
inline constexpr int kMaxTiledPatches = 4096;
int TileNine(const UIRect& box, const glm::vec2& textureSize, float left, float top, float right, float bottom, float scale, std::vector<UIPatch>& out,
             const glm::vec2& uvMin = glm::vec2(0.0f), const glm::vec2& uvMax = glm::vec2(1.0f), bool* capped = nullptr);

// ---- Focus navigation (S14, stage 4) --------------------------------------
//
// Opt-in: a game that never creates a UINavigationSettings, or leaves `enabled` false, has none of this. Held in the registry's context (the registry is where the
// frame owner and the layers meet), so UIInput::Update and UISystem::Render keep their signatures.
struct UINavigationSettings {
    bool enabled{false};
    // Past the last element in a direction: false stays where it is, true goes to the far side.
    bool wrap{false};
    // While the ring is visible, the keys and pad buttons of every OTHER action are held back from the game (Input::SetNavigationCaptureActive): the arrow keys that
    // move a player also move focus, and one press must not do both. Sticks are not held back.
    bool captureGameInput{true};
    glm::vec4 ringColor{1.0f, 0.82f, 0.25f, 1.0f};
    float ringThickness{3.0f};   // in authored units, scaled with the UI
    float ringPadding{4.0f};     // how far the ring stands off the element, in authored units
    // The left stick of any pad moves the focus as the D-pad does (StickNavDirection), one press for each push. Off by default. While the ring shows and
    // captureGameInput is set, the left stick is then held back from the game's actions and axes as well (Input::SetNavigationStickCapture).
    bool leftStick{false};
    // Auto-repeat of a direction that stays held (a key, a D-pad button or the stick), in seconds: after repeatDelay it presses again, then every repeatInterval. A delay
    // of 0, the default, is no repeat; accept never repeats. The time is the frame's, so a replay is not affected: what it changes reaches a tick as any click or value does.
    float repeatDelay{0.0f};
    float repeatInterval{0.1f};
    // Text fields are places the focus can rest: accept starts typing in one, and cancel (Escape, or a pad's B) leaves it. Off by default.
    bool textFields{false};
};

// What the navigation remembers between frames. FRAME-SCOPE state: never recorded and never hashed (a script cannot read it; there is no hasFocus), and cleared whenever the
// scene changes under it (UIInput::ResetNavigation), because the handle can outlive the registry's contents.
struct UINavigationState {
    entt::entity focused{entt::null};
    bool ringVisible{false};
};

// One frame of navigation input, assembled by the frame owner from the six named actions (UIInput::PublishNavigationInput) the way UIKeyboard is: edges of THIS frame.
struct UINavInput {
    bool up{false};
    bool down{false};
    bool left{false};
    bool right{false};
    bool accept{false};
    bool cancel{false};   // not the UI's: it is an input the game reads (the action UICancel). Carried so a frame's assembly is whole.
    bool pointerMoved{false};
};

enum class UINavDirection : uint8_t { Up, Down, Left, Right };
enum class UINavKind : uint8_t { Button, Toggle, Slider, Field };

// Which of the four navigation actions are held down this frame (levels, not edges).
struct UINavLevels {
    bool up{false};
    bool down{false};
    bool left{false};
    bool right{false};
};

// The seconds the next publication of navigation input covers (UIInput::SetNavigationFrameTime).
struct UINavFrameTime {
    float seconds{0.0f};
};

// What the stick and the auto-repeat remember between frames. Frame-scope like UINavigationState, and cleared with it.
struct UINavHeld {
    bool primed{false};                         // false until a first frame has been seen: a stick already pushed then presses nothing
    std::optional<UINavDirection> stick;        // the direction the stick names
    std::optional<UINavDirection> repeating;    // the direction pressed last, while it is held
    float untilRepeat{0.0f};                    // seconds
};

// The direction a left stick names, from its two axes as the device reads them (x right, y DOWN): none inside kNavStickPress, else the axis pushed harder. A direction
// already `held` is kept, whatever the other axis does, until its own component falls under kNavStickRelease, so a diagonal does not flutter.
constexpr float kNavStickPress = 0.5f;
constexpr float kNavStickRelease = 0.35f;
std::optional<UINavDirection> StickNavDirection(const glm::vec2& stick, std::optional<UINavDirection> held);

// One frame of the held rules, adding presses to `input`'s edges: the stick's new push (settings.leftStick) and the auto-repeat (settings.repeatDelay). `keys` are the
// actions' levels, `stick` the stick's axes. With both settings off, `input` is left as it was.
void ApplyHeldNavigation(UINavHeld& held, const UINavigationSettings& settings, const UINavLevels& keys, const glm::vec2& stick, float deltaSeconds, UINavInput& input);

// An element focus can rest on: visible, enabled, not hidden by its container and not clipped away (the caller filters), with the rectangle the layout pass gave it.
struct UINavCandidate {
    entt::entity entity{entt::null};
    UINavKind kind{UINavKind::Button};
    UIRect rect;
    int32_t layer{0};
    bool horizontal{true};   // a slider's axis
    // Explicit neighbours (UINavigationNeighboursComponent), in the order of UINavDirection; entt::null is none.
    std::array<entt::entity, 4> neighbours{entt::null, entt::null, entt::null, entt::null};
};

// The element a direction moves focus to, from `from`: the neighbour `from` names for that direction when it is one of the candidates, and otherwise, among the candidates (all of them, whatever their layer: the caller passes the active set), the one whose CENTRE lies
// strictly in that half-plane of the focused centre, nearest first with the sideways offset counted double, so a column steps to the next row and a grid to the cell beside
// it. A tie goes to the smaller sideways offset, then to the earlier candidate. With none in that direction: `wrap` goes to the candidate farthest back (the far side of
// the row or column), otherwise `from` stays focused. `from` must be one of the candidates, or entt::null is returned.
entt::entity NavigateFocus(const std::vector<UINavCandidate>& candidates, entt::entity from, UINavDirection direction, bool wrap);

// What the first navigation input focuses: the topmost candidate, then the leftmost of those, then the earlier one.
entt::entity FirstFocusable(const std::vector<UINavCandidate>& candidates);

struct UINavResult {
    UINavigationState state;
    // Accept on a button or a toggle: the element to activate as a pointer release would.
    entt::entity activated{entt::null};
    // Left or right on a horizontal slider, up or down on a vertical one: the slider to step, and which way (+1 more, -1 less).
    entt::entity stepped{entt::null};
    int stepDirection{0};
};

// One frame of navigation. `candidates` are the focusable elements of EVERY layer; the active set is the highest layer that has any, so a pause menu on a raised layer owns
// navigation and the HUD under it cannot be reached. Pure: no registry, no ImGui.
//   - Disabled settings clear the state.
//   - A focus that is not in the active set is lost (and the ring with it).
//   - A navigation input (up, down, left, right, accept) with nothing focused focuses the first element and shows the ring; with a focus and the ring hidden it only shows
//     the ring (the first press after the pointer took over does not also move or activate); otherwise a direction moves focus, or steps a focused slider along its axis,
//     and accept activates a button or a toggle. A direction wins over accept in one frame, up over down over left over right.
//   - The pointer moving hides the ring (focus is kept) unless an input arrived on the same frame.
UINavResult UpdateNavigation(const UINavigationState& previous, const UINavigationSettings& settings, const UINavInput& input, const std::vector<UINavCandidate>& candidates);

} // namespace UICanvas

} // namespace Supersonic
