// Regression tests for the pointer running over a scene's UI.
//
// UICanvas tests the rule for one button in isolation. This tests the pass
// that applies it to a scene: the right button out of several, at the position
// its component actually asks for, with the flags landing on the component a
// script will read.
//
// Deliberately without a window. Whether a click lands on the right button is
// not a question about a renderer, and it was previously answerable only by
// driving the real UI with synthetic mouse events and looking at a screenshot
// - which fails for reasons that have nothing to do with the engine, as it did
// here when another application took the foreground.

#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/PlayMode.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/StateHash.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"
#include "core/ViewportInfo.hpp"

#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;


// No containers in these cases: every element here places itself from its own
// anchor, which is the path this suite is about. Stack layout has its own tests
// in test_uicanvas.
static const UICanvas::StackedLayout kNoStacks;

namespace {

// A 1920x1080 game area at the origin, so authored units are pixels and the
// expected positions can be worked out by hand.
UIRect screen() {
    return { glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f) };
}

// No typing, which is what almost every case here wants. The keyboard is a
// separate argument precisely so a caller cannot forget it and get a field that
// silently cannot be typed into.
UICanvas::UIKeyboard noKeyboard() { return UICanvas::UIKeyboard{}; }

// One frame of typing.
UICanvas::UIKeyboard typing(const unsigned int* characters, int count) {
    UICanvas::UIKeyboard keyboard;
    keyboard.characters = characters;
    keyboard.characterCount = count;
    return keyboard;
}

UICanvas::UIPointer pointerAt(const glm::vec2& position, bool down, bool wasDown,
                              bool active = true) {
    UICanvas::UIPointer pointer;
    pointer.position = position;
    pointer.down = down;
    pointer.wasDown = wasDown;
    pointer.active = active;
    return pointer;
}

// A button of a known size at a known place, so the test can aim at it.
entt::entity addButton(entt::registry& registry, const std::string& label,
                       UIAnchor anchor, const glm::vec2& offset,
                       const glm::vec2& size = glm::vec2(200.0f, 60.0f)) {
    const auto entity = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(entity);
    button.label = label;
    button.anchor = anchor;
    button.offset = offset;
    button.size = size;
    return entity;
}

// Presses and releases at a point, as three frames of pointer input.
void clickAt(entt::registry& registry, const glm::vec2& point) {
    UIInput::Update(registry, screen(), pointerAt(point, false, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(point, true, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(point, false, true), noKeyboard(), kNoStacks);
}

} // namespace

static void testAClickReachesTheButtonUnderThePointer() {
    entt::registry registry;
    // Top-left, 40 in from each edge: occupies (40,40) to (240,100).
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    CHECK_MSG(registry.get<UIButtonComponent>(button).clicked,
              "a press and release over the button must set its clicked flag");
}

static void testOnlyTheButtonUnderThePointerIsClicked() {
    // Two buttons in a menu. Clicking one must not fire the other, which is
    // the failure that turns a menu into a lottery.
    entt::registry registry;
    const auto play = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto quit = addButton(registry, "Quit", UIAnchor::TopLeft, glm::vec2(40.0f, 200.0f));

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    CHECK(registry.get<UIButtonComponent>(play).clicked);
    CHECK_MSG(!registry.get<UIButtonComponent>(quit).clicked,
              "clicking one menu item must not fire the one below it");
    CHECK_MSG(!registry.get<UIButtonComponent>(quit).hovered,
              "and it must not even be hovered");
}

static void testClickingBetweenTwoButtonsHitsNeither() {
    entt::registry registry;
    const auto play = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto quit = addButton(registry, "Quit", UIAnchor::TopLeft, glm::vec2(40.0f, 200.0f));

    // The gap between them: below the first, above the second.
    clickAt(registry, glm::vec2(140.0f, 150.0f));

    CHECK(!registry.get<UIButtonComponent>(play).clicked);
    CHECK(!registry.get<UIButtonComponent>(quit).clicked);
}

static void testAClickIsTheReleaseAndOnlyTheReleaseFrame() {
    // What the deleted return value tried to say, asserted on the component
    // instead. This is also the fact that killed it: a click exists on the
    // RELEASE frame, and any guard asking "did the UI take this click?" runs on
    // the PRESS - so the number it read was zero every time it mattered.
    entt::registry registry;
    const auto play = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto& button = registry.get<UIButtonComponent>(play);

    UIInput::Update(registry, screen(), pointerAt(glm::vec2(140.0f, 70.0f), true, false),
                    noKeyboard(), kNoStacks);
    CHECK_MSG(!button.clicked, "the press is not the click");

    UIInput::Update(registry, screen(), pointerAt(glm::vec2(140.0f, 70.0f), false, true),
                    noKeyboard(), kNoStacks);
    CHECK_MSG(button.clicked, "the release over the button is");

    UIInput::Update(registry, screen(), pointerAt(glm::vec2(140.0f, 70.0f), false, false),
                    noKeyboard(), kNoStacks);
    CHECK_MSG(!button.clicked, "and it is not reported again the frame after");
}

static void testAPanelSwallowsAClickAndNoButtonReportsOne() {
    // The other half of why a count of clicked BUTTONS could never have been the
    // guard. A full-screen backdrop over a menu is supported on purpose, so that
    // clicks meant for the game behind it are swallowed - and a backdrop is a
    // panel, not a button. The UI took the click and the count would have read
    // zero, in exactly the case the guard existed for.
    entt::registry registry;
    const auto play = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    const auto backdrop = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(backdrop);
    panel.anchor = UIAnchor::TopLeft;
    panel.offset = glm::vec2(0.0f);
    panel.size = glm::vec2(4000.0f, 4000.0f);
    registry.emplace<UIOrderComponent>(backdrop).layer = 1;   // over the button

    UIInput::Update(registry, screen(), pointerAt(glm::vec2(140.0f, 70.0f), true, false),
                    noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(140.0f, 70.0f), false, true),
                    noKeyboard(), kNoStacks);

    const auto& button = registry.get<UIButtonComponent>(play);
    CHECK_MSG(!button.clicked, "the panel took it, so the button did not");
    CHECK_MSG(!button.hovered, "and the button is not even hovered through it");
}

static void testClickingEmptySpaceReportsNothing() {
    entt::registry registry;
    const auto play = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    UIInput::Update(registry, screen(), pointerAt(glm::vec2(900.0f, 900.0f), true, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(900.0f, 900.0f), false, true),
                    noKeyboard(), kNoStacks);
    CHECK_MSG(!registry.get<UIButtonComponent>(play).clicked,
              "clicking empty space must click nothing");
}

static void testAHiddenButtonIsNotAClickTarget() {
    // Hiding a menu is how a game closes it. A hidden menu that still ate
    // clicks would block the game underneath it.
    entt::registry registry;
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    registry.get<UIButtonComponent>(button).visible = false;

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    const auto& state = registry.get<UIButtonComponent>(button);
    CHECK_MSG(!state.clicked && !state.hovered, "a hidden button must not react at all");
}

static void testADisabledButtonDrawsButDoesNotReact() {
    entt::registry registry;
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    registry.get<UIButtonComponent>(button).enabled = false;

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    const auto& state = registry.get<UIButtonComponent>(button);
    CHECK_MSG(!state.clicked, "a disabled button must not click");
    CHECK_MSG(state.visible, "but it stays visible, so the menu does not reflow");
}

static void testAButtonFollowsItsAnchorAcrossResolutions() {
    // The click target has to move with the button. A bottom-right menu button
    // authored at 1080p and played at 720p is exactly where this breaks.
    entt::registry registry;
    const auto button = addButton(registry, "Quit", UIAnchor::BottomRight,
                                  glm::vec2(50.0f, 50.0f), glm::vec2(200.0f, 60.0f));

    const UIRect small{ glm::vec2(0.0f), glm::vec2(1280.0f, 720.0f) };
    const float scale = 720.0f / 1080.0f;

    // Where the button now is: in from the bottom-right by the scaled offset.
    const glm::vec2 centre(1280.0f - (50.0f + 100.0f) * scale,
                            720.0f - (50.0f + 30.0f) * scale);

    UIInput::Update(registry, small, pointerAt(centre, true, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, small, pointerAt(centre, false, true), noKeyboard(), kNoStacks);
    CHECK_MSG(registry.get<UIButtonComponent>(button).clicked,
              "the click target must follow the button when the window changes size");

    // And the place it would have been at the authored size must now miss.
    const glm::vec2 authored(1920.0f - 150.0f, 1080.0f - 80.0f);
    UIInput::Update(registry, small, pointerAt(authored, true, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, small, pointerAt(authored, false, true), noKeyboard(), kNoStacks);
    CHECK_MSG(!registry.get<UIButtonComponent>(button).clicked,
              "and must not still be where the button was authored");
}

static void testTheGameRectOffsetIsHonoured() {
    // In the editor the game occupies a panel, so the pointer arrives in
    // window coordinates and the button lives inside an inset rectangle. A
    // pass that ignored the offset would put every click target in the wrong
    // place by exactly the panel's position.
    entt::registry registry;
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    const UIRect panel{ glm::vec2(300.0f, 100.0f), glm::vec2(2220.0f, 1180.0f) };

    UIInput::Update(registry, panel, pointerAt(glm::vec2(440.0f, 170.0f), true, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, panel, pointerAt(glm::vec2(440.0f, 170.0f), false, true), noKeyboard(), kNoStacks);
    CHECK_MSG(registry.get<UIButtonComponent>(button).clicked,
              "the button sits at the panel's origin plus its offset");

    UIInput::Update(registry, panel, pointerAt(glm::vec2(140.0f, 70.0f), true, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, panel, pointerAt(glm::vec2(140.0f, 70.0f), false, true), noKeyboard(), kNoStacks);
    CHECK_MSG(!registry.get<UIButtonComponent>(button).clicked,
              "and not at the window origin plus its offset");
}

static void testADegenerateGameRectIsIgnored() {
    // A minimised window. Nothing should be hovered, and nothing should divide
    // by a zero-height screen on the way to finding out.
    entt::registry registry;
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    const UIRect none{ glm::vec2(0.0f), glm::vec2(0.0f) };
    UIInput::Update(registry, none, pointerAt(glm::vec2(0.0f), true, false), noKeyboard(), kNoStacks);
    CHECK_MSG(!registry.get<UIButtonComponent>(button).clicked,
              "a zero-size game area has nothing to click");
    CHECK(!registry.get<UIButtonComponent>(button).hovered);
}

// --- focus ------------------------------------------------------------------
//
// The first decision in this file that is about the SCENE rather than about one
// element. A button resolves entity by entity because the answer only depends
// on where the pointer is; focus cannot, because exactly one field may hold it.

namespace {

entt::entity addField(entt::registry& registry, UIAnchor anchor, const glm::vec2& offset,
                      const glm::vec2& size = glm::vec2(300.0f, 60.0f)) {
    const auto entity = registry.create();
    auto& field = registry.emplace<UITextFieldComponent>(entity);
    field.anchor = anchor;
    field.offset = offset;
    field.size = size;
    field.maxLength = 0;
    return entity;
}

// A press EDGE at a point, which is what decides focus.
void pressAt(entt::registry& registry, const glm::vec2& point) {
    UIInput::Update(registry, screen(), pointerAt(point, false, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(point, true, false), noKeyboard(), kNoStacks);
}

} // namespace

static void testClickingAFieldFocusesExactlyOne() {
    entt::registry registry;
    const auto first = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto second = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 200.0f));

    pressAt(registry, glm::vec2(100.0f, 60.0f));
    CHECK_MSG(registry.get<UITextFieldComponent>(first).focused, "the one under the pointer");
    CHECK_MSG(!registry.get<UITextFieldComponent>(second).focused, "and only that one");

    pressAt(registry, glm::vec2(100.0f, 220.0f));
    CHECK_MSG(!registry.get<UITextFieldComponent>(first).focused, "focus moves rather than spreading");
    CHECK(registry.get<UITextFieldComponent>(second).focused);
}

static void testClickingAnythingElseGivesUpFocus() {
    // Including a button, which is the case a per-entity design gets wrong: a
    // loop that only ever looked at fields would never hear about the click.
    entt::registry registry;
    const auto field = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 400.0f));

    pressAt(registry, glm::vec2(100.0f, 60.0f));
    CHECK(registry.get<UITextFieldComponent>(field).focused);

    pressAt(registry, glm::vec2(100.0f, 420.0f));
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).focused,
              "pressing a button takes the keyboard back from the field");

    pressAt(registry, glm::vec2(100.0f, 60.0f));
    pressAt(registry, glm::vec2(1500.0f, 900.0f));
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).focused,
              "and so does pressing empty screen");
}

static void testMovingThePointerAwayDoesNotLoseTheTypedName() {
    // Focus is decided by a press and by nothing else. Losing it when the mouse
    // drifted off the box would make the field unusable, because typing does
    // not involve the mouse at all.
    entt::registry registry;
    const auto field = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    pressAt(registry, glm::vec2(100.0f, 60.0f));

    const unsigned int characters[] = { 'I', 'v' };
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(1500.0f, 900.0f), false, false),
                    typing(characters, 2), kNoStacks);

    const auto& state = registry.get<UITextFieldComponent>(field);
    CHECK_MSG(state.focused, "the pointer left and the keyboard stayed");
    CHECK_MSG(state.text == "Iv", state.text);
}

static void testAPointerWithNoPositionDecidesNothing() {
    // A locked pointer is invisible and unbounded, so its "position" is
    // wherever the virtual coordinates have wandered to. A player firing under
    // a captured cursor must not blur the focus of a field they cannot see.
    entt::registry registry;
    const auto field = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    pressAt(registry, glm::vec2(100.0f, 60.0f));
    CHECK(registry.get<UITextFieldComponent>(field).focused);

    UIInput::Update(registry, screen(),
                    pointerAt(glm::vec2(-9000.0f, 40000.0f), true, false, /*active=*/false),
                    noKeyboard(), kNoStacks);
    CHECK_MSG(registry.get<UITextFieldComponent>(field).focused,
              "a press from a pointer that is not anywhere decides nothing");
}

static void testOnlyTheFocusedFieldReceivesCharacters() {
    entt::registry registry;
    const auto first = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto second = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 200.0f));

    pressAt(registry, glm::vec2(100.0f, 60.0f));

    const unsigned int characters[] = { 'A' };
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(100.0f, 60.0f), true, true),
                    typing(characters, 1), kNoStacks);

    CHECK_MSG(registry.get<UITextFieldComponent>(first).text == "A", "the focused one hears it");
    CHECK_MSG(registry.get<UITextFieldComponent>(second).text.empty(), "and nothing else does");
}

static void testHidingAFocusedFieldGivesTheKeyboardBack() {
    // A menu closes by hiding, and a hidden field that kept the keyboard would
    // leave the game unable to move with nothing on screen to explain why.
    entt::registry registry;
    const auto field = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    pressAt(registry, glm::vec2(100.0f, 60.0f));
    CHECK(UIInput::AnyTextFieldFocused(registry));

    registry.get<UITextFieldComponent>(field).visible = false;
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(100.0f, 60.0f), false, false),
                    noKeyboard(), kNoStacks);

    CHECK_MSG(!registry.get<UITextFieldComponent>(field).focused, "hidden means not focused");
    CHECK_MSG(!UIInput::AnyTextFieldFocused(registry),
              "which is what hands the keyboard back to the game");
}

static void testSubmitIsTrueForExactlyOneFrame() {
    entt::registry registry;
    const auto field = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    pressAt(registry, glm::vec2(100.0f, 60.0f));

    UICanvas::UIKeyboard enter = noKeyboard();
    enter.submit = true;
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(100.0f, 60.0f), true, true), enter, kNoStacks);
    CHECK(registry.get<UITextFieldComponent>(field).submitted);

    UIInput::Update(registry, screen(), pointerAt(glm::vec2(100.0f, 60.0f), true, true),
                    noKeyboard(), kNoStacks);
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).submitted,
              "or a menu would answer itself every frame until the next keystroke");
}

static void testFocusPutsTheCaretAtTheEnd() {
    // Where someone clicking into a box that already has a name expects to
    // carry on from.
    entt::registry registry;
    const auto field = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    registry.get<UITextFieldComponent>(field).text = "Ivan";

    pressAt(registry, glm::vec2(100.0f, 60.0f));
    CHECK_EQ(registry.get<UITextFieldComponent>(field).caret, 4);

    const unsigned int characters[] = { '!' };
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(100.0f, 60.0f), true, true),
                    typing(characters, 1), kNoStacks);
    CHECK_MSG(registry.get<UITextFieldComponent>(field).text == "Ivan!",
              registry.get<UITextFieldComponent>(field).text);
}

// A field that is edited on the screen (bidiEditing) is drawn against the right of its box under a mirrored HUD, whatever the direction of what is in it, and a click is
// read against the text where it is drawn. UISystem draws it there; this is the other half of that rule.
static void testAClickInAMirroredFieldLandsOnTheLetterThatIsDrawnThere() {
    entt::registry registry;
    const auto entity = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    auto& field = registry.get<UITextFieldComponent>(entity);
    field.text = "abc";
    field.bidiEditing = true;
    UICanvas::StackedLayout mirrored;
    mirrored.mirrored = true;

    // The box, 40 from the left, is reflected to 1580..1880 and the line stands against its right padding. With no layouter a letter is half the font size wide.
    const float one = field.fontSize * 0.5f;
    const float left = 1880.0f - UIFieldText::kPadding - 3.0f * one;
    const auto tap = [&](float x) {
        const glm::vec2 at(x, 70.0f);
        UIInput::Update(registry, screen(), pointerAt(at, false, false), noKeyboard(), mirrored);
        UIInput::Update(registry, screen(), pointerAt(at, true, false), noKeyboard(), mirrored);
        UIInput::Update(registry, screen(), pointerAt(at, false, true), noKeyboard(), mirrored);
        return field.caret;
    };
    CHECK_EQ(tap(left + one + 1.0f), 1);
    CHECK_EQ(tap(left + 2.0f * one - 1.0f), 2);
    CHECK_EQ(tap(left + 1.0f), 0);
    CHECK_EQ(tap(left + 3.0f * one - 1.0f), 3);
    CHECK(field.focused);
}

// --- overlap ----------------------------------------------------------------
//
// Every case above has elements that do not touch, so each one could answer
// "am I under the pointer" for itself and be right. Once a pause menu can be
// drawn over a HUD, overlap is the ordinary case rather than an authoring
// mistake, and the question changes to "am I THE one under the pointer" -
// which no element can answer alone.

// A panel of a known size at a known place, on a given layer.
static entt::entity addPanel(entt::registry& registry, UIAnchor anchor,
                             const glm::vec2& offset, const glm::vec2& size, int32_t layer) {
    const auto entity = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(entity);
    panel.anchor = anchor;
    panel.offset = offset;
    panel.size = size;
    if (layer != 0) registry.emplace<UIOrderComponent>(entity).layer = layer;
    return entity;
}

static void testTwoOverlappingButtonsDoNotBothFire() {
    // Both used to. They highlighted together and one click ran two actions,
    // which in a menu is "Resume" and "Quit to desktop" on the same press.
    entt::registry registry;
    const auto lower = addButton(registry, "Lower", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto upper = addButton(registry, "Upper", UIAnchor::TopLeft, glm::vec2(60.0f, 50.0f));

    clickAt(registry, glm::vec2(140.0f, 70.0f)); // inside both

    const bool lowerFired = registry.get<UIButtonComponent>(lower).clicked;
    const bool upperFired = registry.get<UIButtonComponent>(upper).clicked;
    CHECK_MSG(!(lowerFired && upperFired), "one click must not fire two buttons");
    CHECK_MSG(lowerFired || upperFired, "and it must still fire one of them");
}

static void testAButtonOnAHigherLayerTakesTheClick() {
    entt::registry registry;
    const auto hud = addButton(registry, "Fire", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto menu = addButton(registry, "Resume", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    registry.emplace<UIOrderComponent>(menu).layer = 9;

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    CHECK_MSG(registry.get<UIButtonComponent>(menu).clicked,
              "the layer 9 button is the one on screen and must take the click");
    CHECK_MSG(!registry.get<UIButtonComponent>(hud).clicked,
              "the layer 0 button underneath must not also fire");
}

static void testAnOverlayPanelSwallowsClicksMeantForTheGameBehindIt() {
    // What makes a pause menu modal, with no flag saying so. A panel is drawn
    // under every button on its own layer, so it can only ever block one on a
    // LOWER layer - which is the backdrop of a menu, and nothing else.
    entt::registry registry;
    const auto hud = addButton(registry, "Fire", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    addPanel(registry, UIAnchor::TopLeft, glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f), 9);

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    CHECK_MSG(!registry.get<UIButtonComponent>(hud).clicked,
              "a button under a higher overlay must not be clickable");
    CHECK_MSG(!registry.get<UIButtonComponent>(hud).hovered,
              "and must not highlight either, or it reads as pressable");
}

static void testAPanelDoesNotBlockAButtonOnItsOwnLayer() {
    // The other half of the same rule, and the one that would break every HUD
    // built so far: a button sitting on its own backdrop is the normal way to
    // draw one, and the backdrop is drawn first precisely so the button is on
    // top of it.
    entt::registry registry;
    addPanel(registry, UIAnchor::TopLeft, glm::vec2(0.0f, 0.0f), glm::vec2(600.0f, 400.0f), 0);
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    CHECK_MSG(registry.get<UIButtonComponent>(button).clicked,
              "a button drawn on top of a panel on the same layer must still work");
}

static void testADisabledButtonStillCoversWhatIsBeneathIt() {
    // Disabled is drawn; hidden is not. A greyed-out item that let clicks
    // through would fire whatever happened to be behind it, which is worse
    // than doing nothing and looks identical until it happens.
    entt::registry registry;
    const auto behind = addButton(registry, "Behind", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto greyed = addButton(registry, "Greyed", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    registry.get<UIButtonComponent>(greyed).enabled = false;
    registry.emplace<UIOrderComponent>(greyed).layer = 9;

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    CHECK_MSG(!registry.get<UIButtonComponent>(greyed).clicked, "a disabled button takes nothing");
    CHECK_MSG(!registry.get<UIButtonComponent>(behind).clicked,
              "and passes nothing on to what it covers");
}

static void testAHiddenOverlayStopsBlocking() {
    // Hiding is how a menu closes. If its backdrop kept swallowing clicks the
    // game would be unplayable after one pause, with nothing on screen to show
    // why - the exact failure the visible check on buttons already prevents.
    entt::registry registry;
    const auto hud = addButton(registry, "Fire", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto cover = addPanel(registry, UIAnchor::TopLeft, glm::vec2(0.0f, 0.0f),
                                glm::vec2(1920.0f, 1080.0f), 9);
    registry.get<UIPanelComponent>(cover).visible = false;

    clickAt(registry, glm::vec2(140.0f, 70.0f));

    CHECK_MSG(registry.get<UIButtonComponent>(hud).clicked,
              "closing the menu must give the game its clicks back");
}

static void testAFieldUnderAnOverlayCannotBeFocused() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& field = registry.emplace<UITextFieldComponent>(entity);
    field.anchor = UIAnchor::TopLeft;
    field.offset = glm::vec2(40.0f, 40.0f);
    field.size = glm::vec2(300.0f, 48.0f);

    addPanel(registry, UIAnchor::TopLeft, glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f), 9);

    UIInput::Update(registry, screen(), pointerAt(glm::vec2(140.0f, 60.0f), true, false),
                    noKeyboard(), kNoStacks);

    CHECK_MSG(!registry.get<UITextFieldComponent>(entity).focused,
              "a press on an overlay must not focus the field behind it");
}

// --- a click belongs to one tick, not to one frame ------------------------

namespace {

// The two frames that make a click: press over the button, then release.
void clickOnce(entt::registry& registry, const glm::vec2& at) {
    UIInput::Update(registry, screen(), pointerAt(at, true, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(at, false, true), noKeyboard(), kNoStacks);
}

// A frame where nothing happens, which is most of them.
void idleFrame(entt::registry& registry, const glm::vec2& at) {
    UIInput::Update(registry, screen(), pointerAt(at, false, false), noKeyboard(), kNoStacks);
}

bool tickSawClick(entt::registry& registry) {
    UIInput::BeginTickClicks(registry);
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        if (button.clickedThisTick) return true;
    }
    return false;
}

} // namespace

static void testAClickSurvivesTheFramesBeforeTheNextTick() {
    // `clicked` is true for exactly one FRAME and a script runs on the TICK.
    // A game simulating at 20 Hz on a 144 Hz display runs no tick at all on six
    // frames out of seven, so a click landing on one of those was gone before
    // anything could act on it - a menu button that does nothing, sometimes,
    // on fast machines.
    entt::registry registry;
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const glm::vec2 on(140.0f, 70.0f);

    clickOnce(registry, on);

    // Several frames pass with no tick in them.
    idleFrame(registry, on);
    idleFrame(registry, on);

    CHECK_MSG(tickSawClick(registry), "the click waited for a tick to ask for it");
}

static void testOnlyOneTickSeesAGivenClick() {
    // The other direction, and the more expensive one: a frame running late
    // runs several ticks, and a click reported to all of them makes one press
    // of Buy buy three times.
    entt::registry registry;
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const glm::vec2 on(140.0f, 70.0f);

    clickOnce(registry, on);

    CHECK_MSG(tickSawClick(registry), "the first tick of the frame sees it");
    CHECK_MSG(!tickSawClick(registry), "and the second does not");
    CHECK_MSG(!tickSawClick(registry), "and neither does the third");
}

static void testATickNeverSeesAClickNobodyMade() {
    entt::registry registry;
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const glm::vec2 on(140.0f, 70.0f);

    idleFrame(registry, on);
    CHECK_MSG(!tickSawClick(registry), "nothing was clicked, nothing is reported");

    // Holding the button down is not clicking it again, which the frame-scoped
    // flag already got right and the latch must not undo.
    UIInput::Update(registry, screen(), pointerAt(on, true, false), noKeyboard(), kNoStacks);
    CHECK_MSG(!tickSawClick(registry), "a press that has not been released is not a click");
}

static void testClicksNoTickIsComingForAreDropped() {
    // Pressing buttons in the editor, or on a pause menu that stops the
    // simulation, and then hitting Play. Without this the latch holds every one
    // of them and the first tick after Play does all their actions at once.
    entt::registry registry;
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const glm::vec2 on(140.0f, 70.0f);

    clickOnce(registry, on);
    UIInput::DiscardPendingClicks(registry);

    CHECK_MSG(!tickSawClick(registry), "a click made while nothing ticked does not arrive later");

    // And the latch still works afterwards.
    clickOnce(registry, on);
    CHECK_MSG(tickSawClick(registry), "a click made while ticking still arrives");
}

static void testDiscardingLeavesTheRunningTicksOwnClickAlone() {
    // The pending flag and the one a tick is currently reading are different
    // things. Dropping the second would take a click away from a tick that had
    // already been given it, half way through its own update.
    entt::registry registry;
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const glm::vec2 on(140.0f, 70.0f);

    clickOnce(registry, on);
    UIInput::BeginTickClicks(registry);

    UIInput::DiscardPendingClicks(registry);

    bool stillHeld = false;
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        if (button.clickedThisTick) stillHeld = true;
    }
    CHECK_MSG(stillHeld, "the tick that owns the click keeps it");
}

// HIDING A CONTAINER MUST HIDE WHAT IS INSIDE IT.
//
// This is the worse half of the same rule, and it does not leave a hole - it
// piles the whole menu on one point.
//
// The layout pass skips a hidden stack before it measures anything, so none of
// its children get a rectangle. Both the draw pass and this one then fall back
// to "place the element from its own anchor" - and UIButtonComponent::anchor
// defaults to Center with a zero offset. So every button in a hidden column
// lands on the middle of the screen, on top of one another, and the topmost of
// them is clickable over whatever is really there.
//
// Wolf Brigade hides a container to open a modal in three places (main_menu's
// confirm box, the pause menu, the game-over overlay), so the first modal in
// the game would have put four invisible buttons across the middle of a live
// match.
static void testAButtonInsideAHiddenStackIsNotClickable() {
    entt::registry registry;

    const entt::entity column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.anchor = UIAnchor::Center;
    stack.visible = false;

    const entt::entity hidden = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(hidden);
    button.label = "Quit";
    button.size = glm::vec2(440.0f, 104.0f);
    registry.emplace<HierarchyComponent>(hidden).parent = column;

    // The layout pass is given the same registry the draw pass would be, so
    // the fallback under test is the real one rather than kNoStacks.
    const UICanvas::StackedLayout placed =
        UISystem::LayoutStacks(registry, screen(), nullptr, 1.0f);

    // Dead centre of the screen, which is exactly where the fallback anchor
    // would put it.
    const glm::vec2 middle(960.0f, 540.0f);
    UIInput::Update(registry, screen(), pointerAt(middle, false, false), noKeyboard(), placed);
    UIInput::Update(registry, screen(), pointerAt(middle, true, false), noKeyboard(), placed);
    UIInput::Update(registry, screen(), pointerAt(middle, false, true), noKeyboard(), placed);

    CHECK_MSG(!registry.get<UIButtonComponent>(hidden).clicked,
              "a button inside a hidden container must not be clickable, and must "
              "not fall back to its own anchor in the middle of the screen");
    CHECK_MSG(!registry.get<UIButtonComponent>(hidden).hovered, "nor hovered");
}

// The control that gives the case above its meaning: the SAME column, shown.
// Without this, hiding everything unconditionally would also pass.
static void testAButtonInsideAShownStackStillIs() {
    entt::registry registry;

    const entt::entity column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.anchor = UIAnchor::Center;
    stack.visible = true;

    const entt::entity shown = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(shown);
    button.label = "Quit";
    button.size = glm::vec2(440.0f, 104.0f);
    registry.emplace<HierarchyComponent>(shown).parent = column;

    const UICanvas::StackedLayout placed =
        UISystem::LayoutStacks(registry, screen(), nullptr, 1.0f);

    const glm::vec2 middle(960.0f, 540.0f);
    UIInput::Update(registry, screen(), pointerAt(middle, false, false), noKeyboard(), placed);
    UIInput::Update(registry, screen(), pointerAt(middle, true, false), noKeyboard(), placed);
    UIInput::Update(registry, screen(), pointerAt(middle, false, true), noKeyboard(), placed);

    CHECK_MSG(registry.get<UIButtonComponent>(shown).clicked,
              "the same button in a visible column is still clickable, or the fix "
              "above is just switching the UI off");
}

// A BUTTON REBUILT MID-GESTURE NEVER FIRES, AND THAT DECIDES HOW A MENU IS
// WRITTEN.
//
// `pressed` lives on the component, and a click is the transition from pressed
// to released: UpdateButton reads the PREVIOUS frame's flag off the same
// component to decide the release meant something. So the state that makes a
// click a click is stored on the entity, between frames.
//
// The engine's other view code pools its entities for unrelated reasons - the
// lane's quads are reused rather than recreated so the state hash does not move
// for reasons about drawing - and a HUD written the obvious way, rebuilt from
// the simulation every tick, would be destroying and recreating its buttons
// under the player's finger. The press lands on one component and the release
// on a fresh one, which has never been pressed, so nothing fires. No button in
// the game would ever work, and it would look like the click was going to the
// wrong place rather than like the button was a different button.
//
// Pinned as a characterisation test, not reported as a bug: the alternative is
// click state living outside the entity, keyed on something that survives the
// rebuild, and there is nothing to key it on. The constraint on the caller is
// the cheaper half - rebuild a screen when it CHANGES, not every tick - and
// this is where that constraint is written down.
static void testAButtonRecreatedMidGestureDoesNotFire() {
    entt::registry registry;
    const glm::vec2 at(140.0f, 70.0f);

    const auto first = addButton(registry, "Buy", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    UIInput::Update(registry, screen(), pointerAt(at, false, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(at, true, false), noKeyboard(), kNoStacks);
    CHECK_MSG(registry.get<UIButtonComponent>(first).pressed,
              "the press landed, so the gesture really is in flight");

    // The rebuild: same label, same place, new entity.
    registry.destroy(first);
    const auto rebuilt = addButton(registry, "Buy", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    UIInput::Update(registry, screen(), pointerAt(at, false, true), noKeyboard(), kNoStacks);

    CHECK_MSG(!registry.get<UIButtonComponent>(rebuilt).clicked,
              "the release fell on a component that was never pressed, so the click "
              "is lost - a screen rebuilt every tick has no working buttons");
    CHECK_MSG(!registry.get<UIButtonComponent>(rebuilt).clickPending,
              "and nothing is latched for a later tick to find either");
}

// The control: the SAME gesture, on an entity that survives it.
static void testAButtonThatSurvivesTheGestureDoesFire() {
    entt::registry registry;
    const glm::vec2 at(140.0f, 70.0f);

    const auto button = addButton(registry, "Buy", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    UIInput::Update(registry, screen(), pointerAt(at, false, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(at, true, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(at, false, true), noKeyboard(), kNoStacks);

    CHECK_MSG(registry.get<UIButtonComponent>(button).clicked,
              "the identical gesture fires when the button is not rebuilt under it, "
              "which is what makes the case above about the rebuild");
}

// A MENU ON A HIGH LAYER, WHOSE BUTTONS ARE RANKED INSIDE A STACK.
//
// One integer was doing two unrelated jobs. UIOrderComponent::order is
// documented as where an element sits among its siblings in a stack, and both
// UISystem and UIInput also read it as the CanvasLayer - "the same question at
// a different scope", which it is not.
//
// The two collide the moment a menu on a raised layer puts its buttons in a
// column. The buttons need order 0..3 to stack top to bottom, and they need
// layer 9 to sit above the backdrop that dims the game - and with one field
// they get 0..3 as their layer, lose the topmost test to their own backdrop,
// and the menu cannot be clicked at all.
//
// This is Wolf Brigade's pause menu exactly: layer 9, four ranked buttons.
static void testAMenuOnARaisedLayerIsClickableThroughItsOwnBackdrop() {
    entt::registry registry;

    // The dimmer, covering everything, on the menu's layer.
    const entt::entity backdrop = registry.create();
    auto& dim = registry.emplace<UIPanelComponent>(backdrop);
    dim.anchor = UIAnchor::Center;
    dim.offset = glm::vec2(0.0f, 0.0f);
    dim.size = glm::vec2(1920.0f, 1080.0f);
    registry.emplace<UIOrderComponent>(backdrop).layer = 9;

    // A HUD button underneath, on the default layer, right where the menu is.
    const entt::entity underneath = addButton(registry, "Build", UIAnchor::Center,
                                              glm::vec2(0.0f, 0.0f), glm::vec2(440.0f, 96.0f));

    // The menu's column.
    const entt::entity column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.anchor = UIAnchor::Center;
    stack.spacing = 18.0f;

    entt::entity first = entt::null;
    const char* labels[] = { "Resume", "Restart", "Main Menu", "Quit" };
    for (int i = 0; i < 4; ++i) {
        const entt::entity item = registry.create();
        auto& button = registry.emplace<UIButtonComponent>(item);
        button.label = labels[i];
        button.size = glm::vec2(440.0f, 96.0f);
        registry.emplace<HierarchyComponent>(item).parent = column;
        auto& ordering = registry.emplace<UIOrderComponent>(item);
        ordering.order = i;   // where it sits in the column
        ordering.layer = 9;   // and which layer the whole menu is on
        if (i == 0) first = item;
    }

    const UICanvas::StackedLayout placed =
        UISystem::LayoutStacks(registry, screen(), nullptr, 1.0f);

    // Four 96-tall buttons with 18 between them is a 438-tall block, centred on
    // 540, so the first one runs from 321 to 417.
    const glm::vec2 onResume(960.0f, 369.0f);
    UIInput::Update(registry, screen(), pointerAt(onResume, false, false), noKeyboard(), placed);
    UIInput::Update(registry, screen(), pointerAt(onResume, true, false), noKeyboard(), placed);
    UIInput::Update(registry, screen(), pointerAt(onResume, false, true), noKeyboard(), placed);

    CHECK_MSG(registry.get<UIButtonComponent>(first).clicked,
              "the top item of a menu on layer 9 must be clickable - it is above the "
              "backdrop that dims the game, not beneath it");
    CHECK_MSG(!registry.get<UIButtonComponent>(underneath).clicked,
              "and the HUD button it covers must not have received the click");
}

// The control: the SAME column at the default layer is still ordered top to
// bottom, so splitting the field did not cost the ordering it was there for.
static void testAColumnIsStillOrderedAfterTheSplit() {
    entt::registry registry;

    const entt::entity column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.anchor = UIAnchor::TopLeft;
    stack.spacing = 0.0f;

    entt::entity top = entt::null;
    entt::entity bottom = entt::null;
    for (int i = 0; i < 2; ++i) {
        const entt::entity item = registry.create();
        auto& button = registry.emplace<UIButtonComponent>(item);
        button.size = glm::vec2(200.0f, 60.0f);
        registry.emplace<HierarchyComponent>(item).parent = column;
        // Deliberately created in the reverse of the order asked for, so the
        // ordering is doing the work rather than creation order.
        registry.emplace<UIOrderComponent>(item).order = 1 - i;
        if (i == 0) bottom = item; else top = item;
    }

    const UICanvas::StackedLayout placed =
        UISystem::LayoutStacks(registry, screen(), nullptr, 1.0f);

    CHECK_MSG(placed.rects.count(top) == 1 && placed.rects.count(bottom) == 1,
              "both are placed");
    if (placed.rects.count(top) == 0 || placed.rects.count(bottom) == 0) return;
    CHECK_MSG(placed.rects.at(top).min.y < placed.rects.at(bottom).min.y,
              "order still decides which is above the other");
}

// A FULL-BLEED BACKDROP SWALLOWS CLICKS EVERYWHERE, not just where it was
// authored.
//
// The draw pass and the hit test both have to apply the stretch, and if only
// one does, the backdrop is painted across the screen while the corners of it
// pass clicks through to the live game underneath. That is the click target not
// matching the picture - the failure UISystem's header warns about - and it
// would show up as a modal that mostly works.
static void testAFullBleedBackdropIsHitTestedWhereItIsDrawn() {
    entt::registry registry;

    // A HUD button in the far corner, well outside anything a modestly sized
    // panel would cover.
    const entt::entity hud = addButton(registry, "Build", UIAnchor::BottomRight,
                                       glm::vec2(40.0f, 40.0f), glm::vec2(200.0f, 60.0f));

    // The dim, authored small and told to fill.
    const entt::entity backdrop = registry.create();
    auto& dim = registry.emplace<UIPanelComponent>(backdrop);
    dim.anchor = UIAnchor::TopLeft;
    dim.offset = glm::vec2(0.0f, 0.0f);
    dim.size = glm::vec2(10.0f, 10.0f);
    dim.fillWidth = true;
    dim.fillHeight = true;
    registry.emplace<UIOrderComponent>(backdrop).layer = 9;

    // Dead centre of the button in the opposite corner.
    clickAt(registry, glm::vec2(1920.0f - 40.0f - 100.0f, 1080.0f - 40.0f - 30.0f));

    CHECK_MSG(!registry.get<UIButtonComponent>(hud).clicked,
              "a backdrop drawn across the whole screen must be hit-tested across the "
              "whole screen, or a modal leaks clicks into the game at its corners");
    CHECK_MSG(!registry.get<UIButtonComponent>(hud).hovered, "nor highlight through it");
}

// The control: the SAME panel without the fill covers only what it was
// authored to cover.
static void testAPanelWithoutFillStillCoversOnlyItself() {
    entt::registry registry;

    const entt::entity hud = addButton(registry, "Build", UIAnchor::BottomRight,
                                       glm::vec2(40.0f, 40.0f), glm::vec2(200.0f, 60.0f));

    const entt::entity backdrop = registry.create();
    auto& dim = registry.emplace<UIPanelComponent>(backdrop);
    dim.anchor = UIAnchor::TopLeft;
    dim.offset = glm::vec2(0.0f, 0.0f);
    dim.size = glm::vec2(10.0f, 10.0f);
    registry.emplace<UIOrderComponent>(backdrop).layer = 9;

    clickAt(registry, glm::vec2(1920.0f - 40.0f - 100.0f, 1080.0f - 40.0f - 30.0f));

    CHECK_MSG(registry.get<UIButtonComponent>(hud).clicked,
              "without the fill the corner button is still reachable, so the case "
              "above is about the stretch rather than about the layer");
}

static void testAButtonWithNoIdKeysItsClickByIndexAsBefore() {
    // In a registry that is not in use no button has an id, so a click is keyed by the button's
    // index with a flag in bit 62 that tells it from an id. The list is sorted, because EnTT's
    // iteration order comes from how components were added and two recordings of one session
    // must be byte for byte the same; and replaying it picks the same buttons out.
    constexpr uint64_t kFlag = uint64_t{1} << 62;
    entt::registry registry;
    std::vector<entt::entity> buttons;
    for (int i = 0; i < 4; ++i) {
        buttons.push_back(registry.create());
        registry.emplace<UIButtonComponent>(buttons.back());
    }
    registry.get<UIButtonComponent>(buttons[3]).clickedThisTick = true;
    registry.get<UIButtonComponent>(buttons[1]).clickedThisTick = true;

    const auto clicks = UIInput::ClicksThisTick(registry);
    const std::vector<uint64_t> keys(clicks.begin(), clicks.end());
    CHECK_MSG(keys == std::vector<uint64_t>({kFlag | 1, kFlag | 3}),
              "the keys are the flagged indices of the buttons clicked, sorted");

    entt::registry other;
    std::vector<entt::entity> twins;
    for (int i = 0; i < 4; ++i) {
        twins.push_back(other.create());
        other.emplace<UIButtonComponent>(twins.back());
    }
    other.get<UIButtonComponent>(twins[0]).clickedThisTick = true;   // a live click the replay must replace
    UIInput::BeginReplayedTickClicks(other, clicks);
    CHECK(!other.get<UIButtonComponent>(twins[0]).clickedThisTick);
    CHECK(other.get<UIButtonComponent>(twins[1]).clickedThisTick);
    CHECK(!other.get<UIButtonComponent>(twins[2]).clickedThisTick);
    CHECK(other.get<UIButtonComponent>(twins[3]).clickedThisTick);
}

static void testClickKeyOfIsTheStableIdOrTheFlaggedIndex() {
    constexpr uint64_t kFlag = uint64_t{1} << 62;
    entt::registry registry;
    const auto plain = registry.create();
    const auto numbered = registry.create();
    registry.emplace<UIButtonComponent>(plain);
    registry.emplace<UIButtonComponent>(numbered);
    CHECK_EQ(UIInput::ClickKeyOf(registry, plain), kFlag | static_cast<uint64_t>(entt::to_entity(plain)));
    CHECK_MSG(UIInput::ClickKeyOf(registry, numbered) == (kFlag | static_cast<uint64_t>(entt::to_entity(numbered))),
              "a registry that is not in use keys every button by index");

    EntityIds::Assign(registry, numbered);
    CHECK_EQ(UIInput::ClickKeyOf(registry, numbered), EntityIds::Id{1});
    CHECK_MSG(UIInput::ClickKeyOf(registry, plain) == (kFlag | static_cast<uint64_t>(entt::to_entity(plain))),
              "a button with no id keeps the index key even in a registry that is in use");
    CHECK_MSG(UIInput::ClickKeyOf(registry, numbered) < kFlag, "an id can never collide with the flag");
}

// --- a submit belongs to one tick, not to one frame -----------------------
//
// `submitted` is true for one FRAME, and a script reads it inside a TICK: the same defect
// ui->wasClicked had until version 13, left in the one place nobody had looked. A frame
// that runs no tick lost the Enter, and a frame that runs three answered the name box three
// times - three greetings, three scene changes, for one keystroke.

namespace {

// A focused field, and the pointer parked on it so it stays focused.
entt::entity aFocusedField(entt::registry& registry) {
    const auto field = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    pressAt(registry, glm::vec2(100.0f, 60.0f));
    return field;
}

// One frame in which Enter was pressed.
void enterFrame(entt::registry& registry) {
    UICanvas::UIKeyboard enter = noKeyboard();
    enter.submit = true;
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(100.0f, 60.0f), true, true), enter, kNoStacks);
}

// A frame in which nothing is typed.
void quietFrame(entt::registry& registry) {
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(100.0f, 60.0f), true, true),
                    noKeyboard(), kNoStacks);
}

bool tickSawSubmit(entt::registry& registry, entt::entity field) {
    UIInput::BeginTickClicks(registry);
    return registry.get<UITextFieldComponent>(field).submittedThisTick;
}

} // namespace

static void testASubmitIsHandedToOneTick() {
    entt::registry registry;
    const auto field = aFocusedField(registry);

    // Enter in a frame that runs no tick, then frames that run none either: the submit waits.
    enterFrame(registry);
    CHECK_MSG(registry.get<UITextFieldComponent>(field).submitted, "the frame's flag is as it was");
    quietFrame(registry);
    quietFrame(registry);
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).submitted, "and has gone");

    // A frame that runs three ticks reports it to one of them.
    CHECK_MSG(tickSawSubmit(registry, field), "the first tick after it sees the submit");
    CHECK_MSG(!tickSawSubmit(registry, field), "the second does not");
    CHECK_MSG(!tickSawSubmit(registry, field), "nor the third");

    // Nothing was typed since, so nothing is reported.
    quietFrame(registry);
    CHECK_MSG(!tickSawSubmit(registry, field), "a tick never sees a submit nobody made");

    // And a second Enter is a second submit.
    enterFrame(registry);
    CHECK_MSG(tickSawSubmit(registry, field), "the next Enter is heard");
}

static void testASubmitNoTickIsComingForIsDroppedAndAReplayedTickHearsNone() {
    entt::registry registry;
    const auto field = aFocusedField(registry);

    // The editor, a pause menu: nothing ticks, so the Enter must not arrive with Play.
    enterFrame(registry);
    UIInput::DiscardPendingClicks(registry);
    CHECK_MSG(!tickSawSubmit(registry, field), "an Enter pressed while nothing ticked is dropped");

    // A replayed tick: typed text is not part of a recording, so a submit cannot be replayed,
    // and a live one must not leak into a run that is meant to be of something else.
    enterFrame(registry);
    UIInput::BeginReplayedTickClicks(registry, {});
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).submittedThisTick,
              "a replayed tick reports no submit");
    CHECK_MSG(!tickSawSubmit(registry, field),
              "and does not leave the live one queued for the tick after it");
}

// S13: the input pass takes the scale from the same place the draw pass does (UICanvas::ScaleOf), so a click lands where the picture is under every scale model.
// A portrait window, a button hung 24 in from the bottom-right corner: the height rule makes it 237 x 71 and the shrink rule 75 x 22.5, and the two rectangles
// overlap only partly, so a point in one and not the other says which rule the pass used.
static void testTheInputPassFollowsTheScaleSettings() {
    const UIRect portrait{glm::vec2(0.0f), glm::vec2(720.0f, 1280.0f)};
    const glm::vec2 inHeightOnly(500.0f, 1200.0f);   // height rule: x 454..692, y 1180..1252
    const glm::vec2 inShrinkOnly(700.0f, 1260.0f);   // shrink rule: x 636..711, y 1248.5..1271
    const auto hoverAt = [&](entt::registry& registry, entt::entity button, const glm::vec2& point) {
        UIInput::Update(registry, portrait, pointerAt(point, false, false), noKeyboard(), kNoStacks);
        return registry.get<UIButtonComponent>(button).hovered;
    };

    entt::registry plain;
    const auto first = addButton(plain, "Go", UIAnchor::BottomRight, glm::vec2(24.0f, 24.0f));
    CHECK_MSG(hoverAt(plain, first, inHeightOnly), "with no settings published the height rule places the button (the old scale)");
    CHECK_MSG(!hoverAt(plain, first, inShrinkOnly), "and the point only the shrink rule covers misses it");

    entt::registry shrunk;
    UICanvas::UIScaleSettings settings;
    settings.mode = UICanvas::UIScaleSettings::Mode::Shrink;
    shrunk.ctx().emplace<UICanvas::UIScaleSettings>(settings);
    const auto second = addButton(shrunk, "Go", UIAnchor::BottomRight, glm::vec2(24.0f, 24.0f));
    CHECK_MSG(hoverAt(shrunk, second, inShrinkOnly), "under the shrink rule the button is where that rule puts it");
    CHECK_MSG(!hoverAt(shrunk, second, inHeightOnly), "and no longer where the height rule put it");
}

// S14: a script's setUiScale (the widgets block) writes the settings' userScale, and the layout, the pointer pass and the pre-tick pass all read it through ScaleOf: ONE
// write moves where the button is drawn and where a click lands, together. The button hangs 24 from the bottom-right of the portrait window, 237 x 71 under the height rule
// (scale 1.185): x 454..692, y 1180..1252. Doubled by the player's factor it is 474 x 142 and it spans x 189..663 and y 1081..1223, so the
// point (500, 1100) is inside the doubled rectangle only, and (600, 1200) (which both cover) stays inside.
static void testAScriptsUiScaleMovesWhereTheButtonIsDrawnAndWhereAClickLandsTogether() {
    const UIRect portrait{glm::vec2(0.0f), glm::vec2(720.0f, 1280.0f)};
    const glm::vec2 onlyAfterTheScale(500.0f, 1100.0f);
    const glm::vec2 inBoth(600.0f, 1200.0f);
    entt::registry registry;
    registry.ctx().emplace<ViewportInfo>(ViewportInfo{portrait, true});
    const auto button = addButton(registry, "Go", UIAnchor::BottomRight, glm::vec2(24.0f, 24.0f));
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const auto hoverAt = [&](const glm::vec2& point) {
        UIInput::Update(registry, portrait, pointerAt(point, false, false), noKeyboard(), kNoStacks);
        return registry.get<UIButtonComponent>(button).hovered;
    };
    const auto ownerOf = [&](const glm::vec2& point) {
        UIInput::ResolvePointerOwner(registry, portrait, pointerAt(point, false, false), kNoStacks);
        return registry.ctx().find<ViewportInfo>() != nullptr && registry.ctx().find<ViewportInfo>()->pointerOverGame;
    };

    const float before = UICanvas::ScaleOf(registry, portrait);
    CHECK_MSG(!hoverAt(onlyAfterTheScale) && hoverAt(inBoth), "before: the point above the button misses it, the one inside hits it");
    CHECK_MSG(ownerOf(onlyAfterTheScale), "and the pre-tick pass gives the game the pointer above the button");

    blocks.widgets.setUiScale(blocks.widgets.opaque, 2.0f);
    CHECK_MSG(UICanvas::ScaleOf(registry, portrait) == before * 2.0f, "the scale of the window is the player's factor times the model's");
    CHECK_MSG(hoverAt(onlyAfterTheScale) && hoverAt(inBoth), "after setUiScale(2) the input pass finds the button under the point the old rectangle did not cover");
    CHECK_MSG(!ownerOf(onlyAfterTheScale), "and the pre-tick pass takes the pointer from the game there: the same rectangle");
    const float scale = UICanvas::ScaleOf(registry, portrait);
    const UIRect drawn = UICanvas::Place(registry.get<UIButtonComponent>(button).anchor, registry.get<UIButtonComponent>(button).offset * scale,
                                         registry.get<UIButtonComponent>(button).size * scale, portrait);
    CHECK_MSG(drawn.min.x < onlyAfterTheScale.x && drawn.max.x > inBoth.x && drawn.min.y < onlyAfterTheScale.y && drawn.max.y > inBoth.y, "the layout rectangle the draw pass would use is the one that point is inside");

    blocks.widgets.setUiScale(blocks.widgets.opaque, 1.0f);
    CHECK_MSG(!hoverAt(onlyAfterTheScale) && UICanvas::ScaleOf(registry, portrait) == before, "setUiScale(1) is where it started");
}

namespace {

// --- Who owns the pointer (S14, stage 1) ---------------------------------------------------------------------------------------------------------------------
//
// These drive the order the app really runs a frame in: the PRE-TICK pass (ResolvePointerOwner, after the devices are polled and before the ticks), then what a
// tick of the frame reads (ViewportInfo::pointerOverGame), then BuildUI's UISystem::Render (UIInput::Update, then the republication of ViewportInfo as true, which
// is what the ticks of the NEXT frame would read if nothing folded it). A test that read the flag after the republication would pass on code with no pre-tick
// pass at all, and that is the defect the card exists to fix.

const glm::vec2 kOnButton(140.0f, 70.0f);   // inside the (40,40)-(240,100) button addButton makes at TopLeft 40,40
const glm::vec2 kOnEmptySpace(1000.0f, 600.0f);

// One frame, in the app's order. Returns what a tick of this frame reads.
bool gameSees(entt::registry& registry, const UICanvas::UIPointer& pointer,
              const UICanvas::StackedLayout& stacked = kNoStacks) {
    UIInput::ResolvePointerOwner(registry, screen(), pointer, stacked);
    const auto* viewport = registry.ctx().find<ViewportInfo>();
    const bool seen = viewport != nullptr && viewport->pointerOverGame;
    UIInput::Update(registry, screen(), pointer, noKeyboard(), stacked);
    registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{screen(), true});   // BuildUI, after the ticks
    return seen;
}

entt::registry registryWithAViewport() {
    entt::registry registry;
    registry.ctx().emplace<ViewportInfo>(ViewportInfo{screen(), true});
    return registry;
}

entt::entity addPanel(entt::registry& registry, bool blocksGame, int32_t layer = 0) {
    const auto entity = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(entity);
    panel.anchor = UIAnchor::TopLeft;
    panel.offset = glm::vec2(0.0f, 0.0f);
    panel.size = glm::vec2(1920.0f, 1080.0f);
    panel.blocksGame = blocksGame;
    if (layer != 0) registry.emplace<UIOrderComponent>(entity).layer = layer;
    return entity;
}

} // namespace

static void testATapOnAButtonIsNotTheGamesOnTheTickOfThePress() {
    entt::registry registry = registryWithAViewport();
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    // Frame N-1: the pointer is on empty space, up. The ticks read what the frame before published, which is true.
    CHECK(gameSees(registry, pointerAt(kOnEmptySpace, false, false)));

    // Frame N: the finger comes down on the button. THE TICK OF THIS FRAME is told the game does not own the pointer, which is only possible if something
    // decided it before the tick ran: BuildUI of frame N-1 published true.
    CHECK_MSG(!gameSees(registry, pointerAt(kOnButton, true, false)),
              "the tick of the press frame must read pointerOverGame false: the press went to the button");
    CHECK(UIInput::PointerOwner(registry).owned);
    CHECK(UIInput::PointerOwner(registry).pressedOnUI);
    CHECK_MSG(registry.get<UIButtonComponent>(button).pressed, "the button is pressed, as it always was");

    // Held.
    CHECK(!gameSees(registry, pointerAt(kOnButton, true, true)));

    // The release frame still belongs to the press: the button is clicked on it, and a game that acted on a release would otherwise act on a click the UI took.
    CHECK_MSG(!gameSees(registry, pointerAt(kOnButton, false, true)),
              "the RELEASE frame belongs to the press that began on the button");
    CHECK(registry.get<UIButtonComponent>(button).clicked);
    CHECK_MSG(UIInput::PointerOwner(registry).owned, "ownership is still the UI's on the release frame");

    // And a press on empty space leaves it the game's.
    CHECK(gameSees(registry, pointerAt(kOnEmptySpace, false, false)));
    CHECK(gameSees(registry, pointerAt(kOnEmptySpace, true, false)));
    CHECK(!UIInput::PointerOwner(registry).owned);
    CHECK(gameSees(registry, pointerAt(kOnEmptySpace, true, true)));
    CHECK(gameSees(registry, pointerAt(kOnEmptySpace, false, true)));
}

static void testATouchThatJumpsIsJudgedWhereItLanded() {
    // A touch pointer jumps to the finger at the press and STAYS where it lifted, so what the pointer was doing last frame says nothing about the next press.
    {
        entt::registry registry = registryWithAViewport();
        addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

        // A tap on the button, then the finger lifts and the pointer rests on the button.
        gameSees(registry, pointerAt(kOnButton, true, false));
        gameSees(registry, pointerAt(kOnButton, false, true));
        CHECK(!gameSees(registry, pointerAt(kOnButton, false, false)));   // resting over a blocking element: the game does not own it

        // The next tap lands on EMPTY space elsewhere: it is the game's, and not swallowed because the last one was on a button.
        CHECK_MSG(gameSees(registry, pointerAt(kOnEmptySpace, true, false)),
                  "a tap in the world right after a tap on a button must reach the game");
        CHECK(!UIInput::PointerOwner(registry).owned);
    }
    {
        entt::registry registry = registryWithAViewport();
        addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

        // A tap in the world, the finger lifts, the pointer rests on empty space.
        gameSees(registry, pointerAt(kOnEmptySpace, true, false));
        gameSees(registry, pointerAt(kOnEmptySpace, false, true));
        CHECK(gameSees(registry, pointerAt(kOnEmptySpace, false, false)));

        // The next tap lands on the button: guarded, though the pointer was over the game a frame before.
        CHECK_MSG(!gameSees(registry, pointerAt(kOnButton, true, false)),
                  "a tap on a button right after a tap in the world must be guarded");
        CHECK(UIInput::PointerOwner(registry).owned);
    }
}

static void testADragThatStartedOnUiStaysTheUis() {
    // Begins on the button, leaves it while held, is released over empty space: the UI's through the release frame, the game's again on the next frame.
    {
        entt::registry registry = registryWithAViewport();
        const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

        gameSees(registry, pointerAt(kOnEmptySpace, false, false));
        CHECK(!gameSees(registry, pointerAt(kOnButton, true, false)));
        CHECK_MSG(!gameSees(registry, pointerAt(kOnEmptySpace, true, true)),
                  "a drag that began on UI stays the UI's after the pointer leaves it");
        CHECK(!gameSees(registry, pointerAt(kOnEmptySpace, false, true)));   // the release frame, over empty space
        CHECK_MSG(gameSees(registry, pointerAt(kOnEmptySpace, false, false)),
                  "and the game owns the pointer again on the first frame with the button up");
        CHECK(!registry.get<UIButtonComponent>(button).clicked);
    }
    // Begins on empty space, crosses the button, is released on it: the game's throughout, and it presses nothing.
    {
        entt::registry registry = registryWithAViewport();
        const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

        gameSees(registry, pointerAt(kOnEmptySpace, false, false));
        CHECK(gameSees(registry, pointerAt(kOnEmptySpace, true, false)));
        CHECK_MSG(gameSees(registry, pointerAt(kOnButton, true, true)),
                  "a drag that began on empty space and crosses a button is still the game's");
        CHECK(!registry.get<UIButtonComponent>(button).pressed);
        CHECK_MSG(gameSees(registry, pointerAt(kOnButton, false, true)), "and so is the release over it");
        CHECK_MSG(!registry.get<UIButtonComponent>(button).clicked, "which presses nothing");
    }
}

static void testPanelsOnlyBlockTheGameWhenAskedTo() {
    // A decorative panel never takes the game's tap.
    {
        entt::registry registry = registryWithAViewport();
        addPanel(registry, false);
        CHECK_MSG(gameSees(registry, pointerAt(kOnEmptySpace, true, false)), "a panel with blocksGame false is decoration");
        CHECK(!UIInput::PointerOwner(registry).owned);
    }
    // ...but still covers a button beneath it on a lower layer, for the UI's own pointer (today's UI-versus-UI rule): the game gets the tap, the button does not.
    {
        entt::registry registry = registryWithAViewport();
        const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        addPanel(registry, false, 1);
        gameSees(registry, pointerAt(kOnButton, false, false));
        CHECK_MSG(gameSees(registry, pointerAt(kOnButton, true, false)), "the decorative panel over the button does not take the game's tap");
        gameSees(registry, pointerAt(kOnButton, false, true));
        CHECK_MSG(!registry.get<UIButtonComponent>(button).clicked, "and it still covers the button beneath it for the UI");
        CHECK(!UIInput::PointerOwner(registry).owned);
    }
    // A backdrop that asks to block does take it.
    {
        entt::registry registry = registryWithAViewport();
        addPanel(registry, true);
        CHECK_MSG(!gameSees(registry, pointerAt(kOnEmptySpace, true, false)), "a panel with blocksGame true is a lid");
        CHECK(UIInput::PointerOwner(registry).owned);
    }
    // A button on its own layer under a decorative panel on the SAME layer: the panel is drawn under the button, so the button is the topmost and blocks.
    {
        entt::registry registry = registryWithAViewport();
        addPanel(registry, false);
        addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        CHECK(!gameSees(registry, pointerAt(kOnButton, true, false)));
    }
    // A button that lets the game through (blocksGame false) still answers the UI.
    {
        entt::registry registry = registryWithAViewport();
        const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        registry.get<UIButtonComponent>(button).blocksGame = false;
        CHECK(gameSees(registry, pointerAt(kOnButton, true, false)));
        CHECK(registry.get<UIButtonComponent>(button).pressed);
        gameSees(registry, pointerAt(kOnButton, false, true));
        CHECK_MSG(registry.get<UIButtonComponent>(button).clicked, "a click-through button is still a button");
    }
    // A text field blocks by default and not when it says so.
    {
        entt::registry registry = registryWithAViewport();
        const auto field = registry.create();
        auto& box = registry.emplace<UITextFieldComponent>(field);
        box.anchor = UIAnchor::TopLeft;
        box.offset = glm::vec2(40.0f, 40.0f);
        box.size = glm::vec2(200.0f, 60.0f);
        CHECK(!gameSees(registry, pointerAt(kOnButton, true, false)));
        gameSees(registry, pointerAt(kOnEmptySpace, false, false));
        box.blocksGame = false;
        CHECK(gameSees(registry, pointerAt(kOnButton, true, false)));
    }
    // A DISABLED button is drawn and covers, so it blocks.
    {
        entt::registry registry = registryWithAViewport();
        const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        registry.get<UIButtonComponent>(button).enabled = false;
        CHECK_MSG(!gameSees(registry, pointerAt(kOnButton, true, false)), "a disabled button still covers what is under it");
    }
    // Hidden never blocks, nor does an element hidden by its container.
    {
        entt::registry registry = registryWithAViewport();
        const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        registry.get<UIButtonComponent>(button).visible = false;
        CHECK_MSG(gameSees(registry, pointerAt(kOnButton, true, false)), "an invisible button is not under the pointer");

        entt::registry inStack = registryWithAViewport();
        const auto inner = addButton(inStack, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        UICanvas::StackedLayout hiddenByItsContainer;
        hiddenByItsContainer.hidden.insert(inner);
        CHECK_MSG(gameSees(inStack, pointerAt(kOnButton, true, false), hiddenByItsContainer), "nor is one a hidden container swallowed");
    }
    // Clipped never blocks: a row scrolled out of its panel's window.
    {
        entt::registry registry = registryWithAViewport();
        const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        UICanvas::StackedLayout clipped;
        clipped.clips[button] = UIRect{glm::vec2(1500.0f, 800.0f), glm::vec2(1600.0f, 900.0f)};   // a window that does not include the pointer
        CHECK_MSG(gameSees(registry, pointerAt(kOnButton, true, false), clipped), "a button clipped away is not under the pointer");
    }
    // A pointer that is not active (off the viewport, or locked) is under nothing, and a press with it owns nothing.
    {
        entt::registry registry = registryWithAViewport();
        addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        CHECK(gameSees(registry, pointerAt(kOnButton, true, false, false)));
        CHECK(!UIInput::PointerOwner(registry).owned);
    }
}

static void testALabelOnlySceneClearsTheOwnershipAndFoldsNothing() {
    entt::registry registry = registryWithAViewport();
    const auto label = registry.create();
    registry.emplace<UITextComponent>(label);
    CHECK(!UIInput::PointerOwnerNeeded(registry));

    // A struct left over from a scene that had a button.
    registry.ctx().emplace<UIInput::UIPointerOwnership>(UIInput::UIPointerOwnership{true, true, true, true, true, label});
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnButton, false, false), kNoStacks);
    const auto& owner = UIInput::PointerOwner(registry);
    CHECK_MSG(!owner.pointerOverUI && !owner.pressedOnUI && !owner.owned && !owner.pressPending && owner.topmost == entt::null,
              "a scene with nothing interactive clears the ownership");
    CHECK_MSG(!owner.lastDown, "while lastDown keeps following the pointer (it was up)");
    CHECK_MSG(registry.ctx().get<ViewportInfo>().pointerOverGame, "and the fold leaves the flag alone");

    // lastDown follows a held pointer through the early out, so a button that appears under a held pointer is not a press.
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnButton, true, false), kNoStacks);
    CHECK(UIInput::PointerOwner(registry).lastDown);

    // What makes a registry need it.
    CHECK(UIInput::PointerOwnerNeeded([] { entt::registry r; r.emplace<UIButtonComponent>(r.create()); return r; }()) == true);
}

static void testOnlyTheRightComponentsMakeARegistryNeedTheOwnerPass() {
    {
        entt::registry registry;
        CHECK(!UIInput::PointerOwnerNeeded(registry));
        registry.emplace<UIShapeComponent>(registry.create());
        registry.emplace<UIImageComponent>(registry.create());
        registry.emplace<UIStackComponent>(registry.create());
        CHECK_MSG(!UIInput::PointerOwnerNeeded(registry), "shapes, images and stacks never own the pointer");
    }
    {
        entt::registry registry;
        registry.emplace<UIPanelComponent>(registry.create());   // blocksGame false: decoration
        CHECK_MSG(!UIInput::PointerOwnerNeeded(registry), "a panel that does not block needs no pass");
        auto& lid = registry.emplace<UIPanelComponent>(registry.create());
        lid.blocksGame = true;
        CHECK(UIInput::PointerOwnerNeeded(registry));
    }
    {
        entt::registry registry;
        registry.emplace<UITextFieldComponent>(registry.create());
        CHECK(UIInput::PointerOwnerNeeded(registry));
    }
}

static void testTheFoldNeitherCreatesNorRaisesAViewportInfo() {
    entt::registry registry;
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnButton, true, false), kNoStacks);
    CHECK_MSG(registry.ctx().find<ViewportInfo>() == nullptr, "no ViewportInfo published: none is made");
    CHECK(UIInput::PointerOwner(registry).owned);

    // One that says the pointer is not over the game stays that way when the UI does not own it.
    registry.ctx().emplace<ViewportInfo>(ViewportInfo{screen(), false});
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnEmptySpace, false, false), kNoStacks);
    CHECK(!registry.ctx().get<ViewportInfo>().pointerOverGame);
}

static void testPointerOwnerIsNotOwnedUntilSomethingResolvedIt() {
    entt::registry registry;
    const auto& owner = UIInput::PointerOwner(registry);
    CHECK(!owner.owned && !owner.pointerOverUI && !owner.pressedOnUI && !owner.lastDown && !owner.pressPending && owner.topmost == entt::null);
}

static void testTheTopmostElementIsReportedAndFollowsTheFrame() {
    entt::registry registry = registryWithAViewport();
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    gameSees(registry, pointerAt(kOnButton, false, false));
    CHECK(UIInput::PointerOwner(registry).topmost == button);
    CHECK(UIInput::PointerOwner(registry).pointerOverUI);
    gameSees(registry, pointerAt(kOnEmptySpace, false, false));
    CHECK(UIInput::PointerOwner(registry).topmost == entt::null);
    CHECK(!UIInput::PointerOwner(registry).pointerOverUI);
}

static void testTheOwnershipPassFollowsTheScaleSettings() {
    // The same two points as testTheInputPassFollowsTheScaleSettings, asked of the pre-tick pass: it must hit-test where the draw and input passes put the button, at
    // UICanvas::ScaleOf and not at a scale of its own.
    const UIRect portrait{glm::vec2(0.0f), glm::vec2(720.0f, 1280.0f)};
    const glm::vec2 inHeightOnly(500.0f, 1200.0f);   // height rule: x 454..692, y 1180..1252
    const glm::vec2 inShrinkOnly(700.0f, 1260.0f);   // shrink rule: x 636..711, y 1248.5..1271
    const auto blocksAt = [&](entt::registry& registry, const glm::vec2& point) {
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{portrait, true});
        UIInput::ResolvePointerOwner(registry, portrait, pointerAt(point, false, false), kNoStacks);
        return UIInput::PointerOwner(registry).owned && !registry.ctx().get<ViewportInfo>().pointerOverGame;
    };

    entt::registry plain;
    addButton(plain, "Go", UIAnchor::BottomRight, glm::vec2(24.0f, 24.0f));
    CHECK_MSG(blocksAt(plain, inHeightOnly), "with no settings published the height rule places the button, and the pass owns the pointer there");
    CHECK_MSG(!blocksAt(plain, inShrinkOnly), "and not where only the shrink rule would");

    entt::registry shrunk;
    UICanvas::UIScaleSettings settings;
    settings.mode = UICanvas::UIScaleSettings::Mode::Shrink;
    shrunk.ctx().emplace<UICanvas::UIScaleSettings>(settings);
    addButton(shrunk, "Go", UIAnchor::BottomRight, glm::vec2(24.0f, 24.0f));
    CHECK_MSG(blocksAt(shrunk, inShrinkOnly), "under the shrink rule the pass owns the pointer where that rule puts the button");
    CHECK_MSG(!blocksAt(shrunk, inHeightOnly), "and no longer where the height rule put it");
}

static void testAPressThatEndsBeforeTheNextTickIsStillTheUis() {
    // A 20 Hz game on a 144 Hz display: the press and the release both fit between two ticks, so the first tick that follows reads a latched press edge with
    // the pointer already up. The ownership of the FRAME is the game's by then; the latch is what says the press was the UI's.
    entt::registry registry = registryWithAViewport();
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    CHECK(!gameSees(registry, pointerAt(kOnButton, true, false)));   // no tick this frame (nothing calls BeginTickClicks)
    CHECK(UIInput::PointerOwner(registry).pressPending);
    gameSees(registry, pointerAt(kOnEmptySpace, false, true));
    CHECK_MSG(gameSees(registry, pointerAt(kOnEmptySpace, false, false)), "the frame itself is the game's again");

    // The tick that finally runs (this frame's pre-tick pass already folded true).
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnEmptySpace, false, false), kNoStacks);
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(!registry.ctx().get<ViewportInfo>().pointerOverGame, "the first tick after a press the UI took is told the pointer is not the game's");
    CHECK(!UIInput::PointerOwner(registry).pressPending);

    // Once: the next tick is back to the frame's answer (the pre-tick pass of the next frame re-folds it).
    registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{screen(), true});
    UIInput::BeginTickClicks(registry);
    CHECK(registry.ctx().get<ViewportInfo>().pointerOverGame);
}

static void testTheFoldOfAPressLastsTheRestOfTheFramesTicksAndNotTheNextFrame() {
    // The latch is spent by the first tick that reads it (testAPressThatEndsBeforeTheNextTickIsStillTheUis) but the bit it lowered is the frame's one ViewportInfo: a frame that
    // runs three ticks hands all three of them "not the game's" for a press the UI took, and the release that ended it is not a tap on the world for the second or the third.
    // The next frame publishes its own answer and its own pass decides it again.
    entt::registry registry = registryWithAViewport();
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    gameSees(registry, pointerAt(kOnButton, true, false));   // no tick this frame
    gameSees(registry, pointerAt(kOnEmptySpace, false, true));
    CHECK_MSG(gameSees(registry, pointerAt(kOnEmptySpace, false, false)), "the frame the ticks run in is the game's by itself");
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnEmptySpace, false, false), kNoStacks);   // its pre-tick pass: folded

    for (int tick = 1; tick <= 3; ++tick) {
        UIInput::BeginTickClicks(registry);
        CHECK_MSG(!registry.ctx().get<ViewportInfo>().pointerOverGame, "tick " + std::to_string(tick) + " of the frame reads the pointer as the UI's");
    }
    CHECK(!UIInput::PointerOwner(registry).pressPending);

    // The next frame: BuildUI publishes the viewport again and the pass decides it from the pointer, which is nowhere near the button.
    registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{screen(), true});
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnEmptySpace, false, false), kNoStacks);
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(registry.ctx().get<ViewportInfo>().pointerOverGame, "and the next frame's tick reads its own answer: the game's");
}

// S14 review: the interface-scale slider of the fixture menu, held under a pointer that does not move, with a script that sets the scale from the slider's value on every change
// (what SettingsMenuScript does). The track is re-laid under the pointer by each scale, and a drag that read the pointer every frame flipped between two values for as long as
// the button was down, at 143 of the 559 places probed along the track: the loop a person sees as a slider that will not stay put. After the fix the value of a still pointer is
// read once (at the press) and the scale it set does not read it again.
static void testASliderThatSetsTheUiScaleDoesNotChaseAStillPointer() {
    entt::registry registry;
    const auto loaded = SceneSerializer::Deserialize(registry, "tests/fixtures/ui/ui_widgets.scene");
    CHECK_MSG(loaded.ok, "the fixture menu loads: " + loaded.message);
    if (!loaded.ok) return;
    entt::entity scale = entt::null;
    for (auto [entity, tagged] : registry.view<TagComponent>().each()) {
        if (tagged.tag == "MenuScale") scale = entity;
    }
    CHECK(scale != entt::null);
    if (scale == entt::null) return;

    std::string loops;
    int positions = 0;
    for (float x = 82.0f; x <= 640.0f; x += 1.0f) {
        // The slider as the fixture authors it, the scale as a game starts it, the button not yet down.
        auto& slider = registry.get<UISliderComponent>(scale);
        slider.value = 1.0f;
        slider.dragging = false;
        slider.grabOffset = 0.0f;
        slider.changedPending = false;
        registry.ctx().insert_or_assign(UICanvas::UIScaleSettings{});

        int changesAfterThePress = 0;
        bool wasDown = false;
        for (int frame = 0; frame < 24; ++frame) {
            const UICanvas::UIPointer pointer = pointerAt(glm::vec2(x, 412.0f), frame >= 1, wasDown);
            wasDown = pointer.down;
            UIInput::Update(registry, screen(), pointer, noKeyboard(), kNoStacks);
            if (!slider.changedPending) continue;
            slider.changedPending = false;
            if (frame >= 3) ++changesAfterThePress;
            UICanvas::UIScaleSettings settings = registry.ctx().get<UICanvas::UIScaleSettings>();
            settings.userScale = slider.value;   // SettingsMenuScript: setUiScale(getValue(MenuScale))
            registry.ctx().insert_or_assign(settings);
        }
        ++positions;
        if (changesAfterThePress > 0 && loops.size() < 60) loops += " " + std::to_string(static_cast<int>(x));
    }
    CHECK(positions == 559);
    CHECK_MSG(loops.empty(), "a still pointer kept moving the slider at x =" + loops + " ...");
}

// The ownership pass tells a press by its OWN memory of the last call (UIPointerOwnership::lastDown), never by the `wasDown` of the pointer it is given: the app's
// wrapper does not fill it in, and a replay, a pause and a frame that never called the pass would each make it wrong. These hand it a `wasDown` that lies in both
// directions. (Found by the stage-1 mutation pass: a pass that read the caller's value passed every other case, which all give a consistent one.)
static void testTheOwnerPassIgnoresTheCallersWasDown() {
    // A press on a button, with a wasDown that claims the pointer was already down: it is still a press, and the UI's.
    {
        entt::registry registry = registryWithAViewport();
        addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnEmptySpace, false, false), kNoStacks);
        UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnButton, true, true), kNoStacks);
        CHECK_MSG(UIInput::PointerOwner(registry).pressedOnUI && UIInput::PointerOwner(registry).owned, "a press is a press whatever wasDown claims");
    }
    // A press that began on empty space, held across a button, with a wasDown that claims the pointer was UP on every frame: it is still the game's, and does not
    // become a press on the button.
    {
        entt::registry registry = registryWithAViewport();
        addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnEmptySpace, false, false), kNoStacks);
        UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnEmptySpace, true, false), kNoStacks);
        UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnButton, true, false), kNoStacks);
        CHECK_MSG(!UIInput::PointerOwner(registry).owned && !UIInput::PointerOwner(registry).pressedOnUI,
                  "a drag from empty space across a button stays the game's even when wasDown says the button was not held");
        CHECK(UIInput::PointerOwner(registry).lastDown);
    }
}

// pressedOnUI is a field a reader may read between frames (the struct is in the registry's context for frame-scope readers): once the press is over and the pointer
// is up, it is not still "a press that began on the UI".
static void testAPressOnTheUiIsForgottenOnceThePointerIsUpAndWasUp() {
    entt::registry registry = registryWithAViewport();
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnButton, true, false), kNoStacks);
    CHECK(UIInput::PointerOwner(registry).pressedOnUI);
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnButton, false, true), kNoStacks);
    CHECK_MSG(UIInput::PointerOwner(registry).pressedOnUI && UIInput::PointerOwner(registry).owned, "the release frame still belongs to the press");
    UIInput::ResolvePointerOwner(registry, screen(), pointerAt(kOnEmptySpace, false, false), kNoStacks);
    CHECK_MSG(!UIInput::PointerOwner(registry).pressedOnUI, "and the frame after it is no press's at all");
}

static void testAPressTheUiTookWhileNoTickIsComingForIsDropped() {
    entt::registry registry = registryWithAViewport();
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    gameSees(registry, pointerAt(kOnButton, true, false));
    CHECK(UIInput::PointerOwner(registry).pressPending);

    UIInput::DiscardPendingClicks(registry);   // a frame that runs no tick: a pause menu, the editor, a scrub
    CHECK(!UIInput::PointerOwner(registry).pressPending);

    UIInput::BeginTickClicks(registry);
    CHECK_MSG(registry.ctx().get<ViewportInfo>().pointerOverGame, "a press nothing was ticking for does not fold the first tick after Play");
}

static void testATickWithNoPressPendingLeavesTheViewportAlone() {
    entt::registry registry = registryWithAViewport();
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    gameSees(registry, pointerAt(kOnEmptySpace, true, false));   // the game's press
    UIInput::BeginTickClicks(registry);
    CHECK(registry.ctx().get<ViewportInfo>().pointerOverGame);

    entt::registry none;   // and a registry with no ownership struct and no viewport is untouched
    UIInput::BeginTickClicks(none);
    CHECK(none.ctx().find<ViewportInfo>() == nullptr);
}


// --- Toggles and sliders (S14, stage 2) -------------------------------------------------------------------------------------------------------------------------

namespace {

// A toggle at a known place: (40,40) to (240,88) by default at TopLeft 40,40.
entt::entity addToggle(entt::registry& registry, UIAnchor anchor, const glm::vec2& offset, int group = 0, bool checked = false,
                       const glm::vec2& size = glm::vec2(200.0f, 48.0f)) {
    const auto entity = registry.create();
    auto& toggle = registry.emplace<UIToggleComponent>(entity);
    toggle.anchor = anchor;
    toggle.offset = offset;
    toggle.size = size;
    toggle.group = group;
    toggle.checked = checked;
    return entity;
}

// A slider at a known place: (40,40) to (400,76) by default, its handle 36 square travelling 324 pixels from x = 40.
entt::entity addSlider(entt::registry& registry, UIAnchor anchor, const glm::vec2& offset, float value = 0.5f, const glm::vec2& size = glm::vec2(360.0f, 36.0f)) {
    const auto entity = registry.create();
    auto& slider = registry.emplace<UISliderComponent>(entity);
    slider.anchor = anchor;
    slider.offset = offset;
    slider.size = size;
    slider.value = value;
    return entity;
}

void frameAt(entt::registry& registry, const glm::vec2& point, bool down, bool wasDown) {
    UIInput::Update(registry, screen(), pointerAt(point, down, wasDown), noKeyboard(), kNoStacks);
}

const glm::vec2 kOnToggle(140.0f, 60.0f);

} // namespace

static void testAClickOnAToggleFlipsItAndHoldsTheChangeForOneTick() {
    entt::registry registry;
    const auto entity = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    frameAt(registry, kOnToggle, false, false);
    CHECK(registry.get<UIToggleComponent>(entity).hovered);
    CHECK(!registry.get<UIToggleComponent>(entity).checked);
    frameAt(registry, kOnToggle, true, false);
    CHECK_MSG(registry.get<UIToggleComponent>(entity).pressed, "held on the toggle it reads as pressed");
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).checked, "and a press alone changes nothing: the click is the release");
    frameAt(registry, kOnToggle, false, true);

    const auto& toggle = registry.get<UIToggleComponent>(entity);
    CHECK_MSG(toggle.checked, "a press and release on a checkbox flips it");
    CHECK(!toggle.pressed);
    CHECK(toggle.changedPending);
    CHECK_MSG(!toggle.changedThisTick, "the change is the next tick's: nothing has taken it yet");

    UIInput::BeginTickClicks(registry);
    CHECK(registry.get<UIToggleComponent>(entity).changedThisTick);
    CHECK(!registry.get<UIToggleComponent>(entity).changedPending);
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).changedThisTick, "exactly one tick hears a change");

    // Flipped back; a frame that runs no tick and is not going to drops the change, and leaves the tick in progress alone.
    clickAt(registry, kOnToggle);
    CHECK(!registry.get<UIToggleComponent>(entity).checked);
    CHECK(registry.get<UIToggleComponent>(entity).changedPending);
    UIInput::DiscardPendingClicks(registry);
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).changedPending, "a change nothing is ticking for is dropped");
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).checked, "the value stays: only the news is dropped");
    UIInput::BeginTickClicks(registry);
    CHECK(!registry.get<UIToggleComponent>(entity).changedThisTick);
    registry.get<UIToggleComponent>(entity).changedThisTick = true;   // a tick is being read
    UIInput::DiscardPendingClicks(registry);
    CHECK_MSG(registry.get<UIToggleComponent>(entity).changedThisTick, "the tick in progress is not the discard's");
}

static void testAToggleOnlyAnswersAClickThatBeganAndEndedOnIt() {
    entt::registry registry;
    const auto entity = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const glm::vec2 away(900.0f, 900.0f);

    // Pressed on it, released away.
    frameAt(registry, kOnToggle, true, false);
    frameAt(registry, away, true, true);
    frameAt(registry, away, false, true);
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).checked, "a release away from the toggle does not flip it");

    // Pressed away, dragged on, released on it.
    frameAt(registry, away, true, false);
    frameAt(registry, kOnToggle, true, true);
    frameAt(registry, kOnToggle, false, true);
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).checked, "a drag that began elsewhere does not flip it");
    CHECK(!registry.get<UIToggleComponent>(entity).changedPending);

    // A disabled toggle is drawn and covers, and does not answer.
    registry.get<UIToggleComponent>(entity).enabled = false;
    clickAt(registry, kOnToggle);
    CHECK(!registry.get<UIToggleComponent>(entity).checked);
    registry.get<UIToggleComponent>(entity).enabled = true;

    // An invisible one is not there.
    registry.get<UIToggleComponent>(entity).visible = false;
    clickAt(registry, kOnToggle);
    CHECK(!registry.get<UIToggleComponent>(entity).checked);
    CHECK(!registry.get<UIToggleComponent>(entity).hovered);
    registry.get<UIToggleComponent>(entity).visible = true;

    // An inactive pointer (an editor panel over the viewport) does nothing at all.
    UIInput::Update(registry, screen(), pointerAt(kOnToggle, false, false, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(kOnToggle, true, false, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(kOnToggle, false, true, false), noKeyboard(), kNoStacks);
    CHECK(!registry.get<UIToggleComponent>(entity).checked);

    // And it still works afterwards.
    clickAt(registry, kOnToggle);
    CHECK(registry.get<UIToggleComponent>(entity).checked);
}

static void testARadioGroupKeepsOneCheckedAndTellsBothThatChanged() {
    entt::registry registry;
    const auto first = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 1, true);
    const auto second = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 100.0f), 1, false);
    const auto third = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 160.0f), 1, false);
    const auto box = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 220.0f), 0, true);
    const auto other = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 280.0f), 2, true);
    const auto checked = [&](entt::entity entity) { return registry.get<UIToggleComponent>(entity).checked; };
    const auto latched = [&](entt::entity entity) { return registry.get<UIToggleComponent>(entity).changedPending; };

    clickAt(registry, glm::vec2(140.0f, 124.0f));   // the second
    CHECK(!checked(first));
    CHECK(checked(second));
    CHECK(!checked(third));
    CHECK_MSG(checked(box) && checked(other), "a checkbox and another group are not touched");
    CHECK_MSG(latched(first) && latched(second), "the one that lost the check changed too, and a script counting changes hears both");
    CHECK_MSG(!latched(third) && !latched(box) && !latched(other), "and nothing else does");

    UIInput::BeginTickClicks(registry);
    UIInput::BeginTickClicks(registry);

    // Choosing the one that is already checked: nothing.
    clickAt(registry, glm::vec2(140.0f, 124.0f));
    CHECK(checked(second));
    CHECK_MSG(!latched(second), "a click on the checked radio changes nothing and is not a change");

    // And the third, the first: the check walks, one at a time.
    clickAt(registry, glm::vec2(140.0f, 184.0f));
    CHECK(!checked(second));
    CHECK(checked(third));
    clickAt(registry, glm::vec2(140.0f, 64.0f));
    CHECK(checked(first));
    CHECK(!checked(third));

    // A checkbox beside them flips alone.
    clickAt(registry, glm::vec2(140.0f, 244.0f));
    CHECK(!checked(box));
    CHECK(checked(first));
}

static void testASliderFollowsADragThatLeavesItAndEndsWhenThePointerComesUp() {
    entt::registry registry;
    const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto slider = [&]() -> const UISliderComponent& { return registry.get<UISliderComponent>(entity); };

    frameAt(registry, glm::vec2(350.0f, 58.0f), false, false);
    CHECK(slider().hovered);
    CHECK_NEAR(slider().value, 0.5f);

    // A press on the track jumps the handle to the pointer.
    frameAt(registry, glm::vec2(350.0f, 58.0f), true, false);
    CHECK(slider().dragging);
    CHECK_NEAR(slider().value, (350.0f - 40.0f - 18.0f) / 324.0f);
    CHECK(slider().changedPending);
    CHECK(!slider().changedThisTick);

    // Dragged off the bar, far below it: the drag is still the slider's.
    frameAt(registry, glm::vec2(150.0f, 900.0f), true, true);
    CHECK(slider().dragging);
    CHECK(!slider().hovered);
    CHECK_NEAR(slider().value, (150.0f - 40.0f - 18.0f) / 324.0f);

    // Released far away: the value stays and the drag ends.
    frameAt(registry, glm::vec2(150.0f, 900.0f), false, true);
    CHECK(!slider().dragging);
    CHECK_NEAR(slider().value, (150.0f - 40.0f - 18.0f) / 324.0f);

    // A tick hears the change once.
    UIInput::BeginTickClicks(registry);
    CHECK(slider().changedThisTick);
    UIInput::BeginTickClicks(registry);
    CHECK(!slider().changedThisTick);

    // Moving the pointer over the bar with nothing held moves nothing and latches nothing.
    frameAt(registry, glm::vec2(300.0f, 58.0f), false, false);
    CHECK(!slider().changedPending);

    // A pointer that arrives already held does not take the handle.
    const float before = slider().value;
    frameAt(registry, glm::vec2(380.0f, 58.0f), true, true);
    CHECK(!slider().dragging);
    CHECK_NEAR(slider().value, before);
    frameAt(registry, glm::vec2(380.0f, 58.0f), false, true);

    // A change nothing is ticking for is dropped, and the value stays.
    frameAt(registry, glm::vec2(300.0f, 58.0f), true, false);
    frameAt(registry, glm::vec2(300.0f, 58.0f), false, true);
    CHECK(slider().changedPending);
    const float moved = slider().value;
    UIInput::DiscardPendingClicks(registry);
    CHECK(!slider().changedPending);
    CHECK_NEAR(slider().value, moved);
}

static void testASliderThatCannotBeUsedIsNotMoved() {
    // Disabled, hidden, under a panel on a higher layer, and a pointer that is not the UI's.
    {
        entt::registry registry;
        const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        registry.get<UISliderComponent>(entity).enabled = false;
        frameAt(registry, glm::vec2(350.0f, 58.0f), true, false);
        CHECK(!registry.get<UISliderComponent>(entity).dragging);
        CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 0.5f);
    }
    {
        entt::registry registry;
        const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        registry.get<UISliderComponent>(entity).visible = false;
        frameAt(registry, glm::vec2(350.0f, 58.0f), true, false);
        CHECK(!registry.get<UISliderComponent>(entity).dragging);
        CHECK(!registry.get<UISliderComponent>(entity).hovered);
    }
    {
        entt::registry registry;
        const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        addPanel(registry, false, 5);   // a lid on a higher layer
        frameAt(registry, glm::vec2(350.0f, 58.0f), true, false);
        CHECK_MSG(!registry.get<UISliderComponent>(entity).dragging, "a slider under glass is not pressed");
        CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 0.5f);
    }
    {
        entt::registry registry;
        const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        UIInput::Update(registry, screen(), pointerAt(glm::vec2(350.0f, 58.0f), true, false, false), noKeyboard(), kNoStacks);
        CHECK(!registry.get<UISliderComponent>(entity).dragging);
        // A drag in progress is dropped when the pointer stops being the UI's, and the value is kept.
        frameAt(registry, glm::vec2(350.0f, 58.0f), true, false);
        CHECK(registry.get<UISliderComponent>(entity).dragging);
        const float held = registry.get<UISliderComponent>(entity).value;
        UIInput::Update(registry, screen(), pointerAt(glm::vec2(100.0f, 58.0f), true, true, false), noKeyboard(), kNoStacks);
        CHECK(!registry.get<UISliderComponent>(entity).dragging);
        CHECK_NEAR(registry.get<UISliderComponent>(entity).value, held);
    }
    {
        // A disabled slider drops a drag that was in progress, too.
        entt::registry registry;
        const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        frameAt(registry, glm::vec2(350.0f, 58.0f), true, false);
        CHECK(registry.get<UISliderComponent>(entity).dragging);
        registry.get<UISliderComponent>(entity).enabled = false;
        const float held = registry.get<UISliderComponent>(entity).value;
        frameAt(registry, glm::vec2(100.0f, 58.0f), true, true);
        CHECK(!registry.get<UISliderComponent>(entity).dragging);
        CHECK_NEAR(registry.get<UISliderComponent>(entity).value, held);
    }
}

// Written for the mutation pass of stages 1 and 2 (docs/planning/2026-12-13-s14-mutants): what the first tests left alive.
static void testAToggleClippedAwayAtThePointerIsNotUnderItAndTheClickReachesWhatIsBeneath() {
    entt::registry registry;
    const auto under = addButton(registry, "Under", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), glm::vec2(200.0f, 48.0f));
    const auto entity = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));   // (40,40) to (240,88)
    UICanvas::StackedLayout clipped;
    clipped.clips[entity] = UIRect{glm::vec2(140.0f, 40.0f), glm::vec2(240.0f, 88.0f)};    // only its right half shows
    const auto click = [&](const glm::vec2& at) {
        UIInput::Update(registry, screen(), pointerAt(at, false, false), noKeyboard(), clipped);
        UIInput::Update(registry, screen(), pointerAt(at, true, false), noKeyboard(), clipped);
        UIInput::Update(registry, screen(), pointerAt(at, false, true), noKeyboard(), clipped);
    };
    click(glm::vec2(100.0f, 60.0f));   // inside the toggle's rectangle, outside what shows of it
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).checked, "a click where the toggle is clipped away does not flip it");
    CHECK_MSG(registry.get<UIButtonComponent>(under).clicked, "and reaches the button beneath, which the clipped toggle does not cover");
    click(glm::vec2(200.0f, 60.0f));   // inside what shows
    CHECK_MSG(registry.get<UIToggleComponent>(entity).checked, "a click where it shows flips it");
}

static void testADisabledToggleIsNotFlippedByAClickAndStillCoversWhatIsBeneathIt() {
    entt::registry registry;
    const auto under = addButton(registry, "Under", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), glm::vec2(200.0f, 48.0f));
    const auto entity = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    registry.get<UIToggleComponent>(entity).enabled = false;
    clickAt(registry, kOnToggle);
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).checked, "a disabled toggle is not flipped by a click");
    CHECK(!registry.get<UIToggleComponent>(entity).changedPending);
    CHECK(!registry.get<UIToggleComponent>(entity).hovered && !registry.get<UIToggleComponent>(entity).pressed);
    CHECK_MSG(!registry.get<UIButtonComponent>(under).clicked, "but it is still drawn, so it still covers the button beneath");
}

static void testAToggleSwitchedOffWhileHeldLetsGoOfThePress() {
    entt::registry registry;
    const auto entity = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    frameAt(registry, kOnToggle, false, false);
    frameAt(registry, kOnToggle, true, false);
    CHECK(registry.get<UIToggleComponent>(entity).pressed && registry.get<UIToggleComponent>(entity).hovered);
    registry.get<UIToggleComponent>(entity).visible = false;
    frameAt(registry, kOnToggle, true, true);
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).pressed && !registry.get<UIToggleComponent>(entity).hovered, "a hidden toggle is neither held nor hovered");
    registry.get<UIToggleComponent>(entity).visible = true;
    frameAt(registry, kOnToggle, false, true);
    CHECK_MSG(!registry.get<UIToggleComponent>(entity).checked, "and a release over it, when it comes back, is not the end of a click it no longer held");
}

static void testASliderSwitchedOffMidDragDoesNotResumeTheDragWhenItComesBack() {
    entt::registry registry;
    const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto slider = [&]() -> const UISliderComponent& { return registry.get<UISliderComponent>(entity); };
    frameAt(registry, glm::vec2(350.0f, 58.0f), true, false);
    CHECK(slider().dragging);
    const float held = slider().value;
    registry.get<UISliderComponent>(entity).visible = false;
    frameAt(registry, glm::vec2(100.0f, 58.0f), true, true);
    CHECK_MSG(!slider().dragging && !slider().hovered, "a hidden slider holds nothing");
    registry.get<UISliderComponent>(entity).visible = true;
    frameAt(registry, glm::vec2(100.0f, 58.0f), true, true);
    CHECK_MSG(!slider().dragging, "back again, with the button still down, it is not dragged");
    CHECK_NEAR(slider().value, held);
}

static void testADragKeepsWhereTheHandleWasTakenThroughTheComponent() {
    // The handle is at 202..238 (centre 220) at 0.5. Taken 10 right of its centre and moved 20: it moves 20, and does not jump to the pointer.
    entt::registry registry;
    const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    frameAt(registry, glm::vec2(230.0f, 58.0f), true, false);
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 0.5f);
    CHECK_NEAR(registry.get<UISliderComponent>(entity).grabOffset, 10.0f);
    frameAt(registry, glm::vec2(250.0f, 58.0f), true, true);
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 0.5f + 20.0f / 324.0f);
}

static void testAGameRectWithNoAreaOwnsNothingEvenAtItsOrigin() {
    // The ownership pass of a minimised window: a rectangle with no area is no screen, and a button placed at its origin is not under a pointer that is there.
    entt::registry registry = registryWithAViewport();
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(0.0f, 0.0f));
    const UIRect none{glm::vec2(0.0f), glm::vec2(0.0f)};
    UIInput::ResolvePointerOwner(registry, none, pointerAt(glm::vec2(0.0f), false, false), kNoStacks);
    UIInput::ResolvePointerOwner(registry, none, pointerAt(glm::vec2(0.0f), true, false), kNoStacks);
    CHECK_MSG(!UIInput::PointerOwner(registry).pointerOverUI && !UIInput::PointerOwner(registry).owned && !UIInput::PointerOwner(registry).pressedOnUI,
              "a zero-size game area has nothing under the pointer");
    CHECK(UIInput::PointerOwner(registry).topmost == entt::null);
}

static void testAStepAndAnAuthoredRangeAreHonouredByThePointer() {
    entt::registry registry;
    const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 20.0f);
    auto& slider = registry.get<UISliderComponent>(entity);
    slider.minValue = 0.0f;
    slider.maxValue = 100.0f;
    slider.step = 10.0f;
    // The handle's centre at x = 40 + 18 + 0.37 * 324 = 177.88: 37 snaps to 40.
    frameAt(registry, glm::vec2(177.88f, 58.0f), true, false);
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 40.0f);
    frameAt(registry, glm::vec2(5000.0f, 58.0f), true, true);
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 100.0f);
    frameAt(registry, glm::vec2(-5000.0f, 58.0f), true, true);
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 0.0f);
}

static void testAButtonAToggleAndASliderThatOverlapHaveOneTopmost() {
    // All three at the same rectangle, and each the FIRST of its own view, so the per-view index is 0 for every one: only the type rank can tell them apart.
    entt::registry registry;
    const auto button = addButton(registry, "B", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), glm::vec2(360.0f, 36.0f));
    const auto toggle = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 0, false, glm::vec2(360.0f, 36.0f));
    const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const glm::vec2 point(350.0f, 58.0f);

    // The slider is drawn last of the three, so it is the one under the pointer.
    frameAt(registry, point, false, false);
    CHECK(registry.get<UISliderComponent>(slider).hovered);
    CHECK_MSG(!registry.get<UIToggleComponent>(toggle).hovered, "the toggle is under the slider");
    CHECK_MSG(!registry.get<UIButtonComponent>(button).hovered, "and the button under both");
    frameAt(registry, point, true, false);
    frameAt(registry, point, false, true);
    CHECK(!registry.get<UIButtonComponent>(button).clicked);
    CHECK(!registry.get<UIToggleComponent>(toggle).checked);
    CHECK(registry.get<UISliderComponent>(slider).changedPending);

    // With the slider gone, the toggle.
    registry.get<UISliderComponent>(slider).visible = false;
    frameAt(registry, point, false, false);
    CHECK(registry.get<UIToggleComponent>(toggle).hovered);
    CHECK(!registry.get<UIButtonComponent>(button).hovered);
    frameAt(registry, point, true, false);
    frameAt(registry, point, false, true);
    CHECK(registry.get<UIToggleComponent>(toggle).checked);
    CHECK(!registry.get<UIButtonComponent>(button).clicked);

    // With the toggle gone, the button.
    registry.get<UIToggleComponent>(toggle).visible = false;
    frameAt(registry, point, false, false);
    CHECK(registry.get<UIButtonComponent>(button).hovered);
    frameAt(registry, point, true, false);
    frameAt(registry, point, false, true);
    CHECK(registry.get<UIButtonComponent>(button).clicked);

    // And a text field is above all three.
    registry.get<UIToggleComponent>(toggle).visible = true;
    registry.get<UISliderComponent>(slider).visible = true;
    const auto field = registry.create();
    auto& box = registry.emplace<UITextFieldComponent>(field);
    box.anchor = UIAnchor::TopLeft;
    box.offset = glm::vec2(40.0f, 40.0f);
    box.size = glm::vec2(360.0f, 36.0f);
    frameAt(registry, point, false, false);
    CHECK(registry.get<UITextFieldComponent>(field).hovered);
    CHECK(!registry.get<UISliderComponent>(slider).hovered);
    frameAt(registry, point, true, false);
    CHECK_MSG(registry.get<UITextFieldComponent>(field).focused, "the field took the press");
    CHECK(!registry.get<UISliderComponent>(slider).dragging);
}

static void testOfTwoToggleInOnePlaceTheOneDrawnLastAnswersAndOnlyThatOne() {
    // The pool's iteration order is not creation order (EnTT walks a storage from its newest entry), and the draw pass walks the same view: the one the view yields LAST is
    // drawn last, is on top, and is the one that answers. Asked of the view and not assumed.
    entt::registry registry;
    addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    entt::entity drawnLast = entt::null;
    for (const entt::entity entity : registry.view<UIToggleComponent>()) drawnLast = entity;

    clickAt(registry, kOnToggle);
    int flipped = 0;
    for (auto [entity, toggle] : registry.view<UIToggleComponent>().each()) {
        if (toggle.checked) ++flipped;
    }
    CHECK_MSG(flipped == 1, "of two toggles in one place exactly one answers a click");
    CHECK_MSG(registry.get<UIToggleComponent>(drawnLast).checked, "and it is the one the draw pass reaches last");
}

static void testAPressOnAToggleOrASliderIsTheUisAndADragThatLeftTheSliderStaysSo() {
    // Toggle: the tick of the press, the held frames and the release.
    {
        entt::registry registry = registryWithAViewport();
        addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        CHECK(gameSees(registry, pointerAt(kOnEmptySpace, false, false)));
        CHECK_MSG(!gameSees(registry, pointerAt(kOnToggle, true, false)), "the tick of a press on a toggle is the UI's");
        CHECK(!gameSees(registry, pointerAt(kOnToggle, false, true)));
        CHECK(UIInput::PointerOwner(registry).owned);
        CHECK(gameSees(registry, pointerAt(kOnEmptySpace, false, false)));
    }
    // Slider: pressed, dragged far off it over empty space, released there.
    {
        entt::registry registry = registryWithAViewport();
        addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        CHECK(gameSees(registry, pointerAt(kOnEmptySpace, false, false)));
        CHECK(!gameSees(registry, pointerAt(glm::vec2(350.0f, 58.0f), true, false)));
        CHECK_MSG(!gameSees(registry, pointerAt(kOnEmptySpace, true, true)), "a drag that began on a slider stays the UI's over empty space");
        CHECK(!gameSees(registry, pointerAt(kOnEmptySpace, false, true)));
        CHECK(gameSees(registry, pointerAt(kOnEmptySpace, false, false)));
    }
    // A press that begins on empty space and crosses them presses nothing.
    {
        entt::registry registry = registryWithAViewport();
        const auto toggle = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 200.0f));
        gameSees(registry, pointerAt(kOnEmptySpace, false, false));
        CHECK(gameSees(registry, pointerAt(kOnEmptySpace, true, false)));
        CHECK(gameSees(registry, pointerAt(kOnToggle, true, true)));
        CHECK(gameSees(registry, pointerAt(glm::vec2(350.0f, 218.0f), true, true)));
        CHECK(gameSees(registry, pointerAt(glm::vec2(350.0f, 218.0f), false, true)));
        CHECK(!registry.get<UIToggleComponent>(toggle).checked);
        CHECK(!registry.get<UISliderComponent>(slider).dragging);
        CHECK_NEAR(registry.get<UISliderComponent>(slider).value, 0.5f);
    }
    // blocksGame false lets the tap through (and the widget still answers).
    {
        entt::registry registry = registryWithAViewport();
        const auto toggle = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        registry.get<UIToggleComponent>(toggle).blocksGame = false;
        const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 200.0f));
        registry.get<UISliderComponent>(slider).blocksGame = false;
        CHECK(gameSees(registry, pointerAt(kOnToggle, true, false)));
        CHECK(gameSees(registry, pointerAt(kOnToggle, false, true)));
        CHECK_MSG(registry.get<UIToggleComponent>(toggle).checked, "a click-through toggle still flips");
        CHECK(gameSees(registry, pointerAt(glm::vec2(350.0f, 218.0f), true, false)));
        CHECK(registry.get<UISliderComponent>(slider).dragging);
        CHECK(gameSees(registry, pointerAt(glm::vec2(350.0f, 218.0f), false, true)));
    }
}

static void testToggleAndSliderMakeARegistryNeedTheOwnerPass() {
    entt::registry toggleOnly;
    CHECK(!UIInput::PointerOwnerNeeded(toggleOnly));
    toggleOnly.emplace<UIToggleComponent>(toggleOnly.create());
    CHECK_MSG(UIInput::PointerOwnerNeeded(toggleOnly), "a scene of a toggle can own the pointer");
    entt::registry sliderOnly;
    sliderOnly.emplace<UISliderComponent>(sliderOnly.create());
    CHECK_MSG(UIInput::PointerOwnerNeeded(sliderOnly), "and so can a scene of a slider");
}

static void testActivatingAToggleFromTheRegistrySideFollowsTheSameRules() {
    entt::registry registry;
    const auto a = addToggle(registry, UIAnchor::TopLeft, glm::vec2(0.0f), 1, true);
    const auto b = addToggle(registry, UIAnchor::TopLeft, glm::vec2(0.0f), 1, false);
    const auto box = addToggle(registry, UIAnchor::TopLeft, glm::vec2(0.0f), 0, false);
    const auto checked = [&](entt::entity entity) { return registry.get<UIToggleComponent>(entity).checked; };
    const auto latched = [&](entt::entity entity) { return registry.get<UIToggleComponent>(entity).changedPending; };
    const auto clearLatches = [&] { UIInput::BeginTickClicks(registry); };

    // ActivateToggle: a radio is chosen, the group follows, both are latched.
    CHECK(UIInput::ActivateToggle(registry, b));
    CHECK(!checked(a) && checked(b));
    CHECK(latched(a) && latched(b));
    clearLatches();
    CHECK_MSG(!UIInput::ActivateToggle(registry, b), "the one already checked: nothing changed");
    CHECK(!latched(a) && !latched(b));
    CHECK(UIInput::ActivateToggle(registry, box));
    CHECK(checked(box) && latched(box));
    clearLatches();

    // A disabled toggle is not activated by the player; a game may still set it.
    registry.get<UIToggleComponent>(box).enabled = false;
    CHECK(!UIInput::ActivateToggle(registry, box));
    CHECK(checked(box));
    CHECK(UIInput::SetToggleChecked(registry, box, false, true));
    CHECK(!checked(box) && latched(box));
    clearLatches();
    registry.get<UIToggleComponent>(box).enabled = true;

    // SetToggleChecked: the value is the caller's; the latch only when asked for.
    CHECK(UIInput::SetToggleChecked(registry, a, true, false));
    CHECK(checked(a) && !checked(b));
    CHECK_MSG(!latched(a) && !latched(b), "a write that did not ask for the news does not get it");
    CHECK(!UIInput::SetToggleChecked(registry, a, true, true));
    CHECK_MSG(!latched(a), "a write that changes nothing latches nothing");
    CHECK(UIInput::SetToggleChecked(registry, a, false, true));
    CHECK_MSG(!checked(a) && !checked(b), "unchecking a radio is allowed to leave a group with none: the game said so");
    CHECK(latched(a) && !latched(b));
    clearLatches();
    CHECK_MSG(!UIInput::SetToggleChecked(registry, a, false, true) && !latched(a), "unchecking a radio that is not checked changes nothing and says so");
    CHECK(UIInput::SetToggleChecked(registry, b, true, true));
    CHECK(checked(b) && latched(b));

    // Not toggles, and entities that are gone.
    const auto plain = registry.create();
    CHECK(!UIInput::ActivateToggle(registry, plain));
    CHECK(!UIInput::SetToggleChecked(registry, plain, true, true));
    CHECK(!UIInput::ActivateToggle(registry, entt::null));
    const auto gone = registry.create();
    registry.destroy(gone);
    CHECK(!UIInput::SetToggleChecked(registry, gone, true, true));
}

static void testSettingASliderFromTheRegistrySideClampsSnapsAndLatches() {
    entt::registry registry;
    const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(0.0f), 0.5f);
    auto& slider = registry.get<UISliderComponent>(entity);
    slider.minValue = 0.0f;
    slider.maxValue = 10.0f;
    slider.step = 2.0f;
    slider.value = 4.0f;

    CHECK(UIInput::SetSliderValue(registry, entity, 7.1f, true));
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 8.0f);
    CHECK(registry.get<UISliderComponent>(entity).changedPending);
    UIInput::BeginTickClicks(registry);

    CHECK_MSG(!UIInput::SetSliderValue(registry, entity, 8.4f, true), "a value that snaps to where it is is no change");
    CHECK(!registry.get<UISliderComponent>(entity).changedPending);

    CHECK(UIInput::SetSliderValue(registry, entity, 99.0f, false));
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 10.0f);
    CHECK_MSG(!registry.get<UISliderComponent>(entity).changedPending, "no news for a write that did not ask for it");
    CHECK(UIInput::SetSliderValue(registry, entity, -4.0f, false));
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 0.0f);
    CHECK(UIInput::SetSliderValue(registry, entity, std::numeric_limits<float>::quiet_NaN(), false) == false);
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 0.0f);

    // Works on a disabled slider; not a slider is nothing.
    registry.get<UISliderComponent>(entity).enabled = false;
    CHECK(UIInput::SetSliderValue(registry, entity, 6.0f, true));
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 6.0f);
    const auto plain = registry.create();
    CHECK(!UIInput::SetSliderValue(registry, plain, 6.0f, true));
    CHECK(!UIInput::SetSliderValue(registry, entt::null, 6.0f, true));
}

static void testAValueOutsideItsRangeIsHeldUntilSomethingMovesIt() {
    // An authored value that is out of range is not silently rewritten by a frame that did nothing to it.
    entt::registry registry;
    const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 3.0f);
    frameAt(registry, glm::vec2(350.0f, 58.0f), false, false);
    frameAt(registry, glm::vec2(900.0f, 900.0f), true, false);
    frameAt(registry, glm::vec2(900.0f, 900.0f), false, true);
    CHECK_NEAR(registry.get<UISliderComponent>(entity).value, 3.0f);
    CHECK(!registry.get<UISliderComponent>(entity).changedPending);
}

// --- What a tick is handed of the widgets, recorded and replayed (S14, stage 3) -------------------------------------------------------------------------------------

namespace {

uint32_t floatBits(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

Input::UiValue toggleValue(uint64_t key, bool checked, bool changed = false) {
    Input::UiValue value;
    value.key = key;
    value.bits = checked ? 1u : 0u;
    value.changed = changed;
    value.slider = false;
    return value;
}

Input::UiValue sliderValue(uint64_t key, float level, bool changed = false) {
    Input::UiValue value;
    value.key = key;
    value.bits = floatBits(level);
    value.changed = changed;
    value.slider = true;
    return value;
}

constexpr uint64_t kFlag = uint64_t{1} << 62;

uint64_t indexKey(entt::entity entity) { return kFlag | static_cast<uint64_t>(entt::to_entity(entity)); }

} // namespace

static void testAWidgetsValueAndEdgeAreWhatTheTickIsHanded() {
    // Two toggles, a slider, and one entity that is a toggle AND a slider, the ids made in an order that is not the order they sort in.
    entt::registry registry;
    const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 0.25f);
    const auto second = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 140.0f), 0, true);
    const auto first = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 240.0f), 0, false);
    const auto both = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 340.0f), 0, true);
    registry.emplace<UISliderComponent>(both).value = 0.75f;
    EntityIds::Assign(registry, slider);     // id 1
    EntityIds::Assign(registry, first);      // id 2
    EntityIds::Assign(registry, both);       // id 3
    // `second` has no id: its key is its index with the flag, which sorts after every id.

    CHECK_MSG(UIInput::ValuesThisTick(registry).size() == 5, "a toggle, a toggle, a toggle and two sliders make five entries, one per component");

    registry.get<UIToggleComponent>(first).changedPending = true;
    registry.get<UISliderComponent>(slider).changedPending = true;
    UIInput::BeginTickClicks(registry);
    const std::vector<Input::UiValue> values = UIInput::ValuesThisTick(registry);
    if (values.size() != 5) { CHECK_MSG(false, "five entries"); return; }

    // Canonical order: the toggles by key (2, 3, then the flagged one), then the sliders by key (1, 3).
    const std::vector<Input::UiValue> wanted = {
        toggleValue(EntityIds::Of(registry, first), false, true),
        toggleValue(EntityIds::Of(registry, both), true, false),
        toggleValue(indexKey(second), true, false),
        sliderValue(EntityIds::Of(registry, slider), 0.25f, true),
        sliderValue(EntityIds::Of(registry, both), 0.75f, false),
    };
    for (size_t i = 0; i < wanted.size(); ++i) {
        CHECK_MSG(values[i] == wanted[i], "entry " + std::to_string(i) + " is the widget it should be, with its level and its edge");
    }
    CHECK_MSG(values[0].key < values[1].key && values[1].key < values[2].key, "the toggles are in ascending key order");
    CHECK_MSG(values[3].key < values[4].key && !values[2].slider && values[3].slider, "then the sliders, ascending");

    // The edge is the tick's, as a click's is: the tick after it hears nothing, and the level is still there.
    UIInput::BeginTickClicks(registry);
    const std::vector<Input::UiValue> next = UIInput::ValuesThisTick(registry);
    CHECK_MSG(next.size() == 5 && !next[0].changed && !next[3].changed, "the next tick hears no change");
    CHECK_MSG(next.size() == 5 && next[3].bits == floatBits(0.25f) && next[0].bits == 0u, "and the levels stand");

    // A registry with no widget hands nothing, so a recording of it holds no value and is the file it always was.
    entt::registry empty;
    empty.emplace<UIButtonComponent>(empty.create());
    CHECK_MSG(UIInput::ValuesThisTick(empty).empty(), "a button is not a value widget");
}

static void testAValueMovedByTheFrameIsTheTicksOnlyAfterATickTookIt() {
    // The two halves of the latch the recording reads: a value the frame moved is the tick's level at once (a script reads the field), the edge only after BeginTickClicks.
    entt::registry registry;
    const auto entity = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 0.5f);
    UIInput::BeginTickClicks(registry);
    std::vector<Input::UiValue> values = UIInput::ValuesThisTick(registry);
    CHECK_MSG(values.size() == 1 && !values[0].changed, "a slider nobody moved has no edge");
    CHECK(UIInput::SetSliderValue(registry, entity, 0.9f, true));
    values = UIInput::ValuesThisTick(registry);
    CHECK_MSG(values.size() == 1 && values[0].bits == floatBits(0.9f) && !values[0].changed,
              "a frame that moved the value changes its level and holds the edge for the next tick");
    UIInput::BeginTickClicks(registry);
    values = UIInput::ValuesThisTick(registry);
    CHECK_MSG(values.size() == 1 && values[0].changed, "and the tick that takes it hears it");
}

static void testAReplayedTickInstallsTheFilesLevelsAndEdgesAndNoOthers() {
    entt::registry registry;
    const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 0.5f);
    const auto toggle = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 140.0f), 0, false);
    const auto bystander = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 240.0f), 0, true);
    registry.get<UISliderComponent>(slider).step = 0.25f;                       // a step the pointer would snap to and a replay must not
    registry.get<UISliderComponent>(slider).changedPending = true;              // a live drag, between two ticks
    registry.get<UIToggleComponent>(bystander).changedPending = true;           // a live click on a widget the recording knows nothing of
    registry.get<UIToggleComponent>(bystander).changedThisTick = true;
    const auto sliderBystander = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 440.0f), 0.75f);
    registry.get<UISliderComponent>(sliderBystander).changedPending = true;     // a live drag on a slider the recording knows nothing of
    registry.get<UISliderComponent>(sliderBystander).changedThisTick = true;

    UIInput::BeginReplayedTickValues(registry, {sliderValue(indexKey(slider), 0.3f, true), toggleValue(indexKey(toggle), true, true)});

    CHECK_MSG(floatBits(registry.get<UISliderComponent>(slider).value) == floatBits(0.3f),
              "a slider's level is the file's, to the bit, and not snapped to its step");
    CHECK_MSG(registry.get<UIToggleComponent>(toggle).checked, "a toggle's level is the file's");
    CHECK_MSG(registry.get<UISliderComponent>(slider).changedThisTick && registry.get<UIToggleComponent>(toggle).changedThisTick,
              "and the edge is the file's edge");
    CHECK_MSG(!registry.get<UISliderComponent>(slider).changedPending && !registry.get<UIToggleComponent>(bystander).changedPending,
              "no live change is left queued for the tick after, on a widget the file names or on one it does not");
    CHECK_MSG(registry.get<UIToggleComponent>(bystander).checked && !registry.get<UIToggleComponent>(bystander).changedThisTick,
              "a widget the file does not name keeps its value and hears no change");
    CHECK_MSG(registry.get<UISliderComponent>(sliderBystander).value == 0.75f && !registry.get<UISliderComponent>(sliderBystander).changedThisTick &&
                  !registry.get<UISliderComponent>(sliderBystander).changedPending,
              "and so does a slider the file does not name, whatever the live pointer queued or latched for it");

    // The edge is the file's and is never worked out from the levels: the same level with the edge set, and a new level with none.
    UIInput::BeginReplayedTickValues(registry, {sliderValue(indexKey(slider), 0.3f, true), toggleValue(indexKey(toggle), true, false)});
    CHECK_MSG(registry.get<UISliderComponent>(slider).changedThisTick, "an edge on a level that did not move is heard (a value moved away and back between two ticks)");
    CHECK_MSG(!registry.get<UIToggleComponent>(toggle).changedThisTick, "and no edge is heard from a level that is the same");
    UIInput::BeginReplayedTickValues(registry, {sliderValue(indexKey(slider), 0.9f, false), toggleValue(indexKey(toggle), false, false)});
    CHECK_MSG(floatBits(registry.get<UISliderComponent>(slider).value) == floatBits(0.9f) && !registry.get<UIToggleComponent>(toggle).checked,
              "the levels moved");
    CHECK_MSG(!registry.get<UISliderComponent>(slider).changedThisTick && !registry.get<UIToggleComponent>(toggle).changedThisTick,
              "and a level that moved with no edge is not a change: a value moved while nothing ticked changed on no tick");

    // The file's value is exact even when the author's range would not hold it, and a radio group is not resolved again (the file is the one account of the group).
    UIInput::BeginReplayedTickValues(registry, {sliderValue(indexKey(slider), 7.5f, false)});
    CHECK_MSG(floatBits(registry.get<UISliderComponent>(slider).value) == floatBits(7.5f), "a level outside the range is installed as it is");
    const auto a = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 340.0f), 4, false);
    const auto b = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 440.0f), 4, false);
    UIInput::BeginReplayedTickValues(registry, {toggleValue(indexKey(a), true, true), toggleValue(indexKey(b), true, true)});
    CHECK_MSG(registry.get<UIToggleComponent>(a).checked && registry.get<UIToggleComponent>(b).checked, "two of one group checked in the file are checked in the replay");
}

static void testAReplayedValueNamesOnlyWhatItNames() {
    entt::registry registry;
    const auto toggle = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 140.0f), 0, false);
    const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 0.5f);
    const auto plain = registry.create();
    registry.emplace<UIButtonComponent>(plain);

    // A key of the other kind, a key of nothing, and a key of a button: ignored, and none of them touches the widget that shares the number.
    UIInput::BeginReplayedTickValues(registry, {sliderValue(indexKey(toggle), 0.125f, true), toggleValue(indexKey(slider), true, true),
                                                toggleValue(indexKey(plain), true, true), toggleValue(kFlag | 9999u, true, true), sliderValue(12345u, 1.0f, true)});
    CHECK_MSG(!registry.get<UIToggleComponent>(toggle).checked && !registry.get<UIToggleComponent>(toggle).changedThisTick,
              "a slider's entry does not touch a toggle that has its key");
    CHECK_MSG(floatBits(registry.get<UISliderComponent>(slider).value) == floatBits(0.5f) && !registry.get<UISliderComponent>(slider).changedThisTick,
              "nor a toggle's a slider");
    CHECK_MSG(!registry.get<UIButtonComponent>(plain).clickedThisTick, "and a button is never a value widget");

    // One entity with both components: each answers its own entry.
    const auto both = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 540.0f), 0, false);
    registry.emplace<UISliderComponent>(both).value = 0.1f;
    UIInput::BeginReplayedTickValues(registry, {toggleValue(indexKey(both), true, false), sliderValue(indexKey(both), 0.6f, true)});
    CHECK_MSG(registry.get<UIToggleComponent>(both).checked && !registry.get<UIToggleComponent>(both).changedThisTick &&
                  floatBits(registry.get<UISliderComponent>(both).value) == floatBits(0.6f) && registry.get<UISliderComponent>(both).changedThisTick,
              "an entity that is a toggle and a slider takes each entry for its own component");
}

// Found by the stage-3 mutation pass: a disabled widget is still a widget, and the tick is handed its value (a script may have written it, a game sets what a player
// cannot), and a toggle's recorded level is "checked" when it is anything but zero.
static void testADisabledWidgetStillHasItsValueHandedToTheTick() {
    entt::registry registry;
    const auto toggle = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 140.0f), 0, true);
    const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 0.75f);
    registry.get<UIToggleComponent>(toggle).enabled = false;
    registry.get<UISliderComponent>(slider).enabled = false;
    const std::vector<Input::UiValue> values = UIInput::ValuesThisTick(registry);
    CHECK_MSG(values.size() == 2, "a disabled toggle and a disabled slider are both handed to the tick");
    if (values.size() == 2) {
        CHECK_MSG(!values[0].slider && values[0].bits == 1u, "the toggle with its level");
        CHECK_MSG(values[1].slider && values[1].bits == floatBits(0.75f), "the slider with its value");
    }
}

static void testAReplayedToggleLevelIsCheckedWhenItIsAnythingButZero() {
    entt::registry registry;
    const auto toggle = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 140.0f), 0, false);
    Input::UiValue value = toggleValue(indexKey(toggle), true, false);
    value.bits = 2u;
    UIInput::BeginReplayedTickValues(registry, {value});
    CHECK_MSG(registry.get<UIToggleComponent>(toggle).checked, "a level of 2 is a checked toggle: the reader refuses it in a file, but the list is the list");
    value.bits = 0u;
    UIInput::BeginReplayedTickValues(registry, {value});
    CHECK_MSG(!registry.get<UIToggleComponent>(toggle).checked, "and 0 is not");
}

static void testAChangedValueEmitsOneEventNamingTheWidgetAndItsNewValue() {
    entt::registry registry;
    const auto toggle = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 140.0f), 0, true);
    const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 0.8f);
    const auto quiet = addToggle(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 240.0f), 0, true);
    const auto unnumbered = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 340.0f), 0.2f);
    EntityIds::Assign(registry, toggle);
    EntityIds::Assign(registry, slider);
    EntityIds::Assign(registry, quiet);
    registry.get<UIToggleComponent>(toggle).changedThisTick = true;
    registry.get<UISliderComponent>(slider).changedThisTick = true;
    registry.get<UISliderComponent>(unnumbered).changedThisTick = true;

    // Outside a tick Emit refuses, so the loop emits nothing and counts the refusals (a source that forgot to latch).
    UIInput::EmitValueChangedEvents(registry);
    CHECK_MSG(EventQueue::Pending(registry).empty(), "outside a tick nothing is queued");
    const uint64_t refused = EventQueue::Dropped(registry);
    CHECK_MSG(refused == 3, "and each of the three is counted as refused");

    EventQueue::BeginTick(registry);
    UIInput::EmitValueChangedEvents(registry);
    const std::vector<EventQueue::Event>& pending = EventQueue::Pending(registry);
    CHECK_MSG(EventQueue::Current(registry).empty(), "an event emitted in a tick is not delivered in it");
    if (pending.size() != 3) { CHECK_MSG(false, "three widgets changed, three events"); EventQueue::EndTick(registry); return; }
    int toggles = 0, sliders = 0, unnumberedSeen = 0;
    for (const EventQueue::Event& event : pending) {
        CHECK_MSG(event.kind == EventQueue::kUiValueChanged && event.name == 0 && event.target == 0, "the engine's own kind, no name, no target");
        if (event.source == EntityIds::Of(registry, toggle)) {
            ++toggles;
            CHECK_MSG(event.value[0] == 1.0f && event.value[1] == 0.0f, "a checked toggle says 1, and that it is a toggle");
        } else if (event.source == EntityIds::Of(registry, slider)) {
            ++sliders;
            CHECK_MSG(event.value[0] == 0.8f && event.value[1] == 1.0f, "a slider says its value, and that it is a slider");
        } else if (event.source == 0) {
            ++unnumberedSeen;
            CHECK_MSG(event.value[0] == 0.2f && event.value[1] == 1.0f, "a widget with no id has source 0 and says the same");
        }
        CHECK_MSG(event.value[2] == 0.0f && event.value[3] == 0.0f, "the rest of the record is zero");
    }
    CHECK_MSG(toggles == 1 && sliders == 1 && unnumberedSeen == 1, "one event for each widget that changed, none for the one that did not");
    EventQueue::EndTick(registry);

    // The tick after delivers them, once.
    EventQueue::BeginTick(registry);
    CHECK_MSG(EventQueue::Current(registry).size() == 3 && EventQueue::Pending(registry).empty(), "the next tick is delivered all three");
    // And with no edge set (the next tick's latch) nothing is emitted again.
    UIInput::BeginTickClicks(registry);
    UIInput::EmitValueChangedEvents(registry);
    CHECK_MSG(EventQueue::Pending(registry).empty(), "a change is one event and not one a tick");
    EventQueue::EndTick(registry);
}

static void testAReplayedChangeEmitsTheEventTheRecordingDid() {
    // The events come from the edges alone, and a replay's edges are the file's: a mouse dragged over a slider while a replay runs adds no event.
    entt::registry registry;
    const auto slider = addSlider(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), 0.5f);
    EntityIds::Assign(registry, slider);
    const uint64_t key = EntityIds::Of(registry, slider);

    // A live drag between ticks, then the replayed tick that has no change in the file.
    frameAt(registry, glm::vec2(200.0f, 58.0f), false, false);
    frameAt(registry, glm::vec2(200.0f, 58.0f), true, false);
    frameAt(registry, glm::vec2(300.0f, 58.0f), true, true);
    CHECK_MSG(registry.get<UISliderComponent>(slider).changedPending, "the live pointer moved the slider");
    UIInput::BeginReplayedTickValues(registry, {sliderValue(key, 0.5f, false)});
    EventQueue::BeginTick(registry);
    UIInput::EmitValueChangedEvents(registry);
    CHECK_MSG(EventQueue::Pending(registry).empty(), "and the replayed tick, whose file has no change, emits nothing");
    EventQueue::EndTick(registry);

    UIInput::BeginReplayedTickValues(registry, {sliderValue(key, 0.5f, true)});
    EventQueue::BeginTick(registry);
    UIInput::EmitValueChangedEvents(registry);
    CHECK_MSG(EventQueue::Pending(registry).size() == 1 && EventQueue::Pending(registry)[0].value[0] == 0.5f, "a change in the file emits the event, whatever the level was");
    EventQueue::EndTick(registry);
}

static void testAtTheQueuesCapTheEventsKeptAreTheLowestKeysAndNotTheOnesAddedFirst() {
    // EventQueue::kMaxPerTick drops the rest of a tick's events NEWEST FIRST, so which ones are kept is the one place delivery is order-dependent (EventQueue.cpp). The widgets
    // are emitted in the canonical order of ValuesThisTick (the toggles by key, then the sliders by key), not in the order EnTT happens to hold their components: that order is
    // how a world was built, which two runs holding the same state do not share. Here the components are added in a stride-5 permutation of the entities (4104 is not a
    // multiple of 5), so neither a forward nor a backward walk of the storage is by key; the sliders have the LOWEST ids and the toggles the rest, so a sort across both kinds
    // by key would keep other events than "toggles first".
    constexpr size_t kSliders = 104;
    constexpr size_t kToggles = EventQueue::kMaxPerTick - kSliders + 100;   // 4092: the two kinds together are 100 more than the queue holds
    constexpr size_t kTotal = kSliders + kToggles;
    static_assert(kTotal == EventQueue::kMaxPerTick + 100 && kTotal % 5 != 0, "the permutation below needs a stride coprime to the count");
    entt::registry registry;
    std::vector<entt::entity> entities;
    for (size_t i = 0; i < kTotal; ++i) entities.push_back(registry.create());
    // Ids first: the sliders' entities are the first kSliders created, so they take the lowest ids.
    for (const entt::entity entity : entities) EntityIds::Assign(registry, entity);
    for (size_t step = 0; step < kTotal; ++step) {
        const size_t index = (step * 5) % kTotal;
        if (index < kSliders) {
            registry.emplace<UISliderComponent>(entities[index]).changedThisTick = true;
        } else {
            registry.emplace<UIToggleComponent>(entities[index]).changedThisTick = true;
        }
    }

    EventQueue::BeginTick(registry);
    UIInput::EmitValueChangedEvents(registry);
    const std::vector<EventQueue::Event>& pending = EventQueue::Pending(registry);
    CHECK_MSG(pending.size() == EventQueue::kMaxPerTick, "the queue is full");
    CHECK_MSG(EventQueue::Dropped(registry) == kTotal - EventQueue::kMaxPerTick, "and the rest are counted as dropped");

    // Emission order is the order of `pending` (the queue sorts only what it delivers, a tick later): the toggles by key, then the sliders by key, cut at the cap.
    bool toggleFirstThenSlider = true;
    bool ascendingWithinKind = true;
    size_t toggles = 0, sliders = 0;
    uint64_t previousKey = 0;
    bool previousSlider = false;
    for (const EventQueue::Event& event : pending) {
        const bool slider = event.value[1] == 1.0f;
        (slider ? sliders : toggles) += 1;
        if (previousSlider && !slider) toggleFirstThenSlider = false;
        if (slider == previousSlider && event.source <= previousKey) ascendingWithinKind = false;
        previousKey = event.source;
        previousSlider = slider;
    }
    CHECK_MSG(toggleFirstThenSlider, "the toggles are emitted before the sliders");
    CHECK_MSG(ascendingWithinKind, "each kind in the order of its keys");
    CHECK_MSG(toggles == kToggles && sliders == EventQueue::kMaxPerTick - kToggles,
              "so the cap cuts the sliders: every toggle was kept and " + std::to_string(sliders) + " sliders");
    // And the sliders it kept are the ones with the LOWEST keys, which are the first created (and numbered).
    bool lowestSlidersKept = true;
    size_t seen = 0;
    for (const EventQueue::Event& event : pending) {
        if (event.value[1] != 1.0f) continue;
        if (seen >= kSliders || event.source != EntityIds::Of(registry, entities[seen])) lowestSlidersKept = false;
        ++seen;
    }
    CHECK_MSG(lowestSlidersKept && seen == sliders, "the sliders kept are the lowest keys, whatever order the components were added in");
    EventQueue::EndTick(registry);
}

// The order is by KEY, and a key is the stable id, which is not the registry's index: a scene file names its entities' ids and a world that was built in one order and numbered in
// another is the ordinary case (a prefab spawned later takes a lower index than a recycled slot, a load gives the ids the file wrote). Found by the review pass's mutation run: ordering
// by the entity's INDEX passed the cap case, whose ids follow creation order.
static void testTheEventsOfAKindAreOrderedByTheirKeysAndNotByTheirPlaceInTheRegistry() {
    entt::registry registry;
    std::vector<entt::entity> sliders, toggles;
    for (int i = 0; i < 3; ++i) sliders.push_back(registry.create());
    for (int i = 0; i < 3; ++i) toggles.push_back(registry.create());
    // Numbered in the REVERSE of creation order within each kind: the last created slider has the lowest id.
    for (int i = 2; i >= 0; --i) EntityIds::Assign(registry, sliders[static_cast<size_t>(i)]);
    for (int i = 2; i >= 0; --i) EntityIds::Assign(registry, toggles[static_cast<size_t>(i)]);
    for (const entt::entity entity : sliders) registry.emplace<UISliderComponent>(entity).changedThisTick = true;
    for (const entt::entity entity : toggles) registry.emplace<UIToggleComponent>(entity).changedThisTick = true;

    EventQueue::BeginTick(registry);
    UIInput::EmitValueChangedEvents(registry);
    const std::vector<EventQueue::Event>& pending = EventQueue::Pending(registry);
    CHECK(pending.size() == 6);
    if (pending.size() == 6) {
        // Toggles first, each kind by its keys, which run against the creation order here.
        for (size_t i = 0; i < 3; ++i) {
            CHECK_MSG(pending[i].value[1] == 0.0f && pending[i].source == EntityIds::Of(registry, toggles[2 - i]),
                      "toggle " + std::to_string(i) + " is the one with the " + std::to_string(i + 1) + "th lowest key");
            CHECK_MSG(pending[3 + i].value[1] == 1.0f && pending[3 + i].source == EntityIds::Of(registry, sliders[2 - i]),
                      "slider " + std::to_string(i) + " is the one with the " + std::to_string(i + 1) + "th lowest key");
        }
    }
    EventQueue::EndTick(registry);
}

// --- HK15: a hidden HUD -------------------------------------------------------------------------------------------------------------------------------------
//
// UICanvas::UIHudSettings{false} hides the scene's HUD from BOTH passes. The draw half is test_uilayer's; this is the input half: nothing is clicked, focused, dragged
// or navigated, and no element takes the game's tap, while every component keeps its state for the day it is shown again.

static void hideHud(entt::registry& registry, bool hidden) { registry.ctx().insert_or_assign(UICanvas::UIHudSettings{!hidden}); }

static void testAHiddenHudTakesNoClickAndKeepsNothingHeld() {
    entt::registry registry = registryWithAViewport();
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    CHECK_MSG(UICanvas::HudVisible(registry), "a registry with no settings shows its HUD");

    hideHud(registry, true);
    CHECK(!UICanvas::HudVisible(registry));
    clickAt(registry, kOnButton);
    CHECK_MSG(!registry.get<UIButtonComponent>(button).clicked && !registry.get<UIButtonComponent>(button).clickPending, "a press and release over a hidden button click nothing");
    CHECK_MSG(!registry.get<UIButtonComponent>(button).hovered && !registry.get<UIButtonComponent>(button).pressed, "and it is neither hovered nor pressed");

    // Shown again, the same component takes the same click: nothing was removed or switched off.
    hideHud(registry, false);
    clickAt(registry, kOnButton);
    CHECK_MSG(registry.get<UIButtonComponent>(button).clicked, "shown again, the click lands");

    // What was held when it was hidden is let go: a flag from the frame before would otherwise stay true until the HUD came back.
    UIInput::Update(registry, screen(), pointerAt(kOnButton, false, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(kOnButton, true, false), noKeyboard(), kNoStacks);
    CHECK_MSG(registry.get<UIButtonComponent>(button).pressed && registry.get<UIButtonComponent>(button).hovered, "the premise: pressed and hovered");
    hideHud(registry, true);
    UIInput::Update(registry, screen(), pointerAt(kOnButton, true, true), noKeyboard(), kNoStacks);
    CHECK_MSG(!registry.get<UIButtonComponent>(button).pressed && !registry.get<UIButtonComponent>(button).hovered, "hidden mid-press, it lets go");

    // A click made while it was SHOWN, which no tick has taken yet, is still the player's click and is handed to the next tick.
    hideHud(registry, false);
    clickAt(registry, kOnButton);
    hideHud(registry, true);
    UIInput::Update(registry, screen(), pointerAt(kOnEmptySpace, false, false), noKeyboard(), kNoStacks);
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(registry.get<UIButtonComponent>(button).clickedThisTick, "a click made before the HUD was hidden reaches its tick");
}

static void testAHiddenHudTogglesAndDragsNothing() {
    entt::registry registry = registryWithAViewport();
    const auto toggle = registry.create();
    auto& flip = registry.emplace<UIToggleComponent>(toggle);
    flip.anchor = UIAnchor::TopLeft;
    flip.offset = glm::vec2(40.0f, 40.0f);
    flip.size = glm::vec2(200.0f, 60.0f);
    const auto slider = registry.create();
    auto& bar = registry.emplace<UISliderComponent>(slider);
    bar.anchor = UIAnchor::TopLeft;
    bar.offset = glm::vec2(40.0f, 200.0f);
    bar.size = glm::vec2(200.0f, 60.0f);
    bar.value = 0.25f;

    hideHud(registry, true);
    clickAt(registry, glm::vec2(60.0f, 70.0f));
    CHECK_MSG(!registry.get<UIToggleComponent>(toggle).checked, "a hidden toggle is not flipped");
    clickAt(registry, glm::vec2(200.0f, 230.0f));
    CHECK_MSG(registry.get<UISliderComponent>(slider).value == 0.25f && !registry.get<UISliderComponent>(slider).dragging, "a hidden slider is not moved");

    hideHud(registry, false);
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(60.0f, 230.0f), false, false), noKeyboard(), kNoStacks);
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(60.0f, 230.0f), true, false), noKeyboard(), kNoStacks);
    CHECK_MSG(registry.get<UISliderComponent>(slider).dragging, "the premise: a drag begun on the shown slider");
    hideHud(registry, true);
    const float held = registry.get<UISliderComponent>(slider).value;
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(200.0f, 230.0f), true, true), noKeyboard(), kNoStacks);
    CHECK_MSG(!registry.get<UISliderComponent>(slider).dragging && registry.get<UISliderComponent>(slider).value == held,
              "hidden mid-drag the drag ends and the value stays");
}

static void testAHiddenHudGivesUpItsKeyboardFocus() {
    entt::registry registry;
    const auto field = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    pressAt(registry, glm::vec2(100.0f, 70.0f));
    CHECK_MSG(registry.get<UITextFieldComponent>(field).focused && UIInput::AnyTextFieldFocused(registry), "the premise: the field holds the keys");

    hideHud(registry, true);
    CHECK_MSG(!UIInput::AnyTextFieldFocused(registry), "hidden, no field holds the game's keys, even before the next UI pass");
    const unsigned int typed[] = {'a'};
    UIInput::Update(registry, screen(), pointerAt(kOnEmptySpace, false, false), typing(typed, 1), kNoStacks);
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).focused && !registry.get<UITextFieldComponent>(field).hovered, "and it lost the focus");
    CHECK_MSG(registry.get<UITextFieldComponent>(field).text.empty(), "and nothing was typed into it");

    hideHud(registry, false);
    UIInput::Update(registry, screen(), pointerAt(kOnEmptySpace, false, false), typing(typed, 1), kNoStacks);
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).focused && registry.get<UITextFieldComponent>(field).text.empty(), "shown again, the focus does not come back by itself");
}

static void testAHiddenHudHasNoRingAndCapturesNoKeys() {
    entt::registry registry;
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    UICanvas::UINavigationSettings settings;
    settings.enabled = true;
    settings.captureGameInput = true;
    registry.ctx().insert_or_assign(settings);
    UICanvas::UINavInput down;
    down.down = true;
    registry.ctx().insert_or_assign(down);
    UIInput::Update(registry, screen(), pointerAt(kOnEmptySpace, false, false), noKeyboard(), kNoStacks);
    CHECK_MSG(UIInput::NavigationCapturesGameInput(registry), "the premise: the ring is on the button and it holds the game's keys");

    hideHud(registry, true);
    CHECK_MSG(!UIInput::NavigationCapturesGameInput(registry), "hidden, the game has its keys back at once");
    UICanvas::UINavInput accept;
    accept.accept = true;
    registry.ctx().insert_or_assign(accept);
    UIInput::Update(registry, screen(), pointerAt(kOnEmptySpace, false, false), noKeyboard(), kNoStacks);
    CHECK_MSG(registry.ctx().get<UICanvas::UINavigationState>().focused == entt::null, "and the focus is gone");
    CHECK_MSG(!registry.view<UIButtonComponent>().empty() && !registry.get<UIButtonComponent>(registry.view<UIButtonComponent>().front()).clickPending, "and an accept activates nothing");

    hideHud(registry, false);
    UIInput::Update(registry, screen(), pointerAt(kOnEmptySpace, false, false), noKeyboard(), kNoStacks);
    CHECK_MSG(!registry.get<UIButtonComponent>(registry.view<UIButtonComponent>().front()).clickPending, "the accept that arrived while it was hidden was spent, not queued");
}

static void testAHiddenBlockingPanelOwnsNoPointer() {
    entt::registry registry = registryWithAViewport();
    addPanel(registry, true);
    addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));

    CHECK_MSG(!gameSees(registry, pointerAt(kOnEmptySpace, false, false)), "the control: shown, the blocking panel takes the pointer from the game");
    CHECK(UIInput::PointerOwnerNeeded(registry));

    hideHud(registry, true);
    CHECK_MSG(!UIInput::PointerOwnerNeeded(registry), "hidden, nothing can own the pointer");
    CHECK_MSG(gameSees(registry, pointerAt(kOnEmptySpace, false, false)), "the game keeps the pointer over a hidden blocking panel");
    CHECK(!UIInput::PointerOwner(registry).owned);
    CHECK_MSG(gameSees(registry, pointerAt(kOnButton, true, false)) && gameSees(registry, pointerAt(kOnButton, false, true)), "and a press on a hidden button is the game's, release and all");

    hideHud(registry, false);
    CHECK_MSG(!gameSees(registry, pointerAt(kOnEmptySpace, false, false)), "shown again it takes the pointer again");
}

// The flag is a setting of the run and not of the scene: a Stop puts back what Play found, and nothing about it reaches the simulation's hash.
static void testTheHudFlagIsGivenBackByStopAndIsNotState() {
    entt::registry registry;
    registry.emplace<TransformComponent>(registry.create());   // something to snapshot
    const uint64_t shownHash = StateHash::Compute(registry);
    hideHud(registry, true);
    CHECK_EQ(StateHash::Compute(registry), shownHash);
    registry.ctx().erase<UICanvas::UIHudSettings>();

    // A game that had none: a layer hides the HUD during Play, and Stop leaves none, which is visible.
    PlayMode bare;
    CHECK(bare.Play(registry).ok);
    hideHud(registry, true);
    CHECK(bare.Stop(registry).ok);
    CHECK_MSG(registry.ctx().find<UICanvas::UIHudSettings>() == nullptr && UICanvas::HudVisible(registry), "Stop leaves no setting where there was none");

    // A game that hid its HUD before Play keeps it hidden.
    hideHud(registry, true);
    PlayMode game;
    CHECK(game.Play(registry).ok);
    hideHud(registry, false);
    CHECK(game.Stop(registry).ok);
    CHECK_MSG(!UICanvas::HudVisible(registry), "Stop gives back the hidden HUD the run began with");
}

// HK15: z orders within a layer for the pointer as for the picture.
static void testTheHigherZTakesTheClick() {
    // A button under a panel raised over it in the same layer: the panel is what is drawn there, so it takes the pointer and the button is not clicked.
    entt::registry registry;
    const auto button = addButton(registry, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto panel = addPanel(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f), glm::vec2(200.0f, 60.0f), 0);
    clickAt(registry, kOnButton);
    CHECK_MSG(registry.get<UIButtonComponent>(button).clicked, "the control: with no z, a button is over a panel of its layer whatever was made last");
    registry.emplace_or_replace<UIOrderComponent>(panel).z = 2;
    registry.emplace_or_replace<UIOrderComponent>(button).z = 1;
    clickAt(registry, kOnButton);
    CHECK_MSG(!registry.get<UIButtonComponent>(button).clicked && !registry.get<UIButtonComponent>(button).hovered, "the panel is raised over it: nothing reaches the button");

    // Two buttons of one layer: the higher z wins whichever was created last.
    entt::registry two;
    const auto first = addButton(two, "First", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto second = addButton(two, "Second", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    two.emplace<UIOrderComponent>(first).z = 1;
    clickAt(two, kOnButton);
    CHECK_MSG(two.get<UIButtonComponent>(first).clicked && !two.get<UIButtonComponent>(second).clicked, "the raised one is on top");
    two.get<UIOrderComponent>(first).z = -1;
    clickAt(two, kOnButton);
    CHECK_MSG(!two.get<UIButtonComponent>(first).clicked && two.get<UIButtonComponent>(second).clicked, "and below z 0 it is underneath");

    // Across layers the layer still wins.
    two.get<UIOrderComponent>(first).z = 1000;
    two.emplace<UIOrderComponent>(second).layer = 1;
    clickAt(two, kOnButton);
    CHECK_MSG(two.get<UIButtonComponent>(second).clicked && !two.get<UIButtonComponent>(first).clicked, "a higher layer is over any z of a lower one");

    // The same order decides who owns the pointer before the tick: a button raised over the game's blocking panel is what the pointer meets.
    entt::registry blocking = registryWithAViewport();
    const auto cover = addPanel(blocking, true);
    const auto passing = addButton(blocking, "Passing", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    blocking.get<UIButtonComponent>(passing).blocksGame = false;
    CHECK_MSG(gameSees(blocking, pointerAt(kOnButton, false, false)), "the control: the button is over the panel and does not take the game's tap");
    blocking.emplace<UIOrderComponent>(cover).z = 1;
    CHECK_MSG(!gameSees(blocking, pointerAt(kOnButton, false, false)), "raised over the button, the blocking panel takes it");
}

// Toggles, sliders and fields carry z into the same comparison: raised or level with a button they are what is under the pointer (the draw order
// puts them over buttons), and lowered they are behind it. Each is checked at the hit test and at its own update, which compare the same way.
static void testZOrdersTheOtherWidgetsForThePointer() {
    const auto raise = [](entt::registry& registry, entt::entity entity, int32_t z) {
        if (z != 0) registry.emplace<UIOrderComponent>(entity).z = z;
    };
    for (const bool widgetOnTop : {true, false}) {
        // On top: both at z 1, the widget drawn over the button. Behind: the widget lowered below a button at z 0.
        const int32_t widgetZ = widgetOnTop ? 1 : -1;
        const int32_t buttonZ = widgetOnTop ? 1 : 0;
        const std::string where = widgetOnTop ? "level with a button at z 1" : "lowered below a button";

        entt::registry toggles;
        const auto under = addButton(toggles, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        const auto box = addToggle(toggles, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        raise(toggles, under, buttonZ);
        raise(toggles, box, widgetZ);
        clickAt(toggles, kOnToggle);
        CHECK_MSG(toggles.get<UIToggleComponent>(box).checked == widgetOnTop && toggles.get<UIToggleComponent>(box).hovered == widgetOnTop,
                  "a toggle " + where);
        CHECK_MSG(toggles.get<UIButtonComponent>(under).clicked != widgetOnTop, "the button under or over a toggle " + where);

        entt::registry sliders;
        const auto behind = addButton(sliders, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        const auto bar = addSlider(sliders, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        raise(sliders, behind, buttonZ);
        raise(sliders, bar, widgetZ);
        frameAt(sliders, kOnToggle, false, false);
        frameAt(sliders, kOnToggle, true, false);
        CHECK_MSG(sliders.get<UISliderComponent>(bar).dragging == widgetOnTop, "a slider " + where);
        CHECK_MSG(sliders.get<UIButtonComponent>(behind).pressed != widgetOnTop, "the button under or over a slider " + where);

        entt::registry fields;
        const auto lid = addButton(fields, "Play", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        const auto name = addField(fields, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        raise(fields, lid, buttonZ);
        raise(fields, name, widgetZ);
        pressAt(fields, kOnToggle);
        CHECK_MSG(fields.get<UITextFieldComponent>(name).focused == widgetOnTop && fields.get<UITextFieldComponent>(name).hovered == widgetOnTop,
                  "a text field " + where);
        CHECK_MSG(fields.get<UIButtonComponent>(lid).pressed != widgetOnTop, "the button under or over a text field " + where);
    }

    // And a raised widget is over one of a later type that is not raised.
    entt::registry mixed;
    const auto box = addToggle(mixed, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto name = addField(mixed, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    raise(mixed, box, 1);
    pressAt(mixed, kOnToggle);
    CHECK_MSG(!mixed.get<UITextFieldComponent>(name).focused, "a toggle raised over a text field takes the press");
    CHECK(mixed.get<UIToggleComponent>(box).hovered);
}

// z is not a navigation order: the ring walks the screen, whatever is raised.
static void testZDoesNotChangeTheWayTheRingWalks() {
    entt::registry registry;
    const auto upper = addButton(registry, "Upper", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    const auto lower = addButton(registry, "Lower", UIAnchor::TopLeft, glm::vec2(40.0f, 140.0f));
    registry.emplace<UIOrderComponent>(upper).z = 5;
    registry.emplace<UIOrderComponent>(lower).z = -5;
    UICanvas::UINavigationSettings settings;
    settings.enabled = true;
    registry.ctx().insert_or_assign(settings);
    const auto press = [&registry](UICanvas::UINavInput input) {
        registry.ctx().insert_or_assign(input);
        UIInput::Update(registry, screen(), pointerAt(kOnEmptySpace, false, false), noKeyboard(), kNoStacks);
        return registry.ctx().get<UICanvas::UINavigationState>().focused;
    };
    UICanvas::UINavInput down;
    down.down = true;
    CHECK_MSG(press(down) == upper, "the first press lands on the topmost place on screen, whatever its z");
    CHECK_MSG(press(down) == lower, "and down is down the screen");
    UICanvas::UINavInput up;
    up.up = true;
    CHECK_MSG(press(up) == upper, "and back");
}

// --- a field edited on the screen (UITextFieldComponent::bidiEditing). With no layouter every letter is half the font wide: 13 at the field's 26. ------------

namespace {

// A field at (40, 40), 300 by 60: its text starts at x = 50 and has 280 to stand in.
entt::entity addScreenField(entt::registry& registry, const std::string& text) {
    const auto entity = addField(registry, UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
    auto& field = registry.get<UITextFieldComponent>(entity);
    field.text = text;
    field.bidiEditing = true;
    return entity;
}

void pointerFrame(entt::registry& registry, float x, bool down, bool wasDown, const UICanvas::UIKeyboard& keyboard = noKeyboard()) {
    UIInput::Update(registry, screen(), pointerAt(glm::vec2(x, 70.0f), down, wasDown), keyboard, kNoStacks);
}

void keys(entt::registry& registry, const UICanvas::UIKeyboard& keyboard) { pointerFrame(registry, 1500.0f, false, false, keyboard); }

void tapAt(entt::registry& registry, float x, const UICanvas::UIKeyboard& keyboard = noKeyboard()) {
    pointerFrame(registry, x, false, false);
    pointerFrame(registry, x, true, false, keyboard);
    pointerFrame(registry, x, false, true);
}

std::string caretAndAnchor(const UITextFieldComponent& field) { return std::to_string(field.caret) + " " + std::to_string(field.selectionAnchor); }

} // namespace

static void testAScreenFieldTakesTheCaretFromTheClick() {
    entt::registry registry;
    const auto entity = addScreenField(registry, "abcdef");
    auto& field = registry.get<UITextFieldComponent>(entity);
    tapAt(registry, 50.0f + 13.0f * 2.0f + 1.0f);
    CHECK(field.focused && !field.selecting);
    CHECK(caretAndAnchor(field) == "2 -1");
    tapAt(registry, 300.0f);
    CHECK(caretAndAnchor(field) == "6 -1");

    // A drag from after the fourth letter back to after the first, and typing over it.
    pointerFrame(registry, 50.0f + 13.0f * 4.0f, false, false);
    pointerFrame(registry, 50.0f + 13.0f * 4.0f, true, false);
    CHECK(field.selecting);
    pointerFrame(registry, 50.0f + 13.0f, true, true);
    pointerFrame(registry, 50.0f + 13.0f, false, true);
    CHECK(!field.selecting);
    CHECK(caretAndAnchor(field) == "1 4");
    const unsigned int x = 'X';
    keys(registry, typing(&x, 1));
    CHECK(field.text == "aXef");
    CHECK(caretAndAnchor(field) == "2 -1");

    // Shift and a click moves one end; a keyboard that is not this field's (an editor box) leaves focus and selection alone.
    UICanvas::UIKeyboard shift;
    shift.extendSelection = true;
    tapAt(registry, 50.0f, shift);
    CHECK(caretAndAnchor(field) == "0 2");
    UICanvas::UIKeyboard elsewhere;
    elsewhere.active = false;
    elsewhere.backspace = true;
    keys(registry, elsewhere);
    CHECK(field.focused && field.text == "aXef" && field.selectionAnchor == 2);
    UICanvas::UIKeyboard erase;
    erase.backspace = true;
    keys(registry, erase);
    CHECK(field.text == "ef");
    CHECK(caretAndAnchor(field) == "0 -1");

    // Ctrl+A, then Enter submits what is there; leaving the field drops the selection.
    UICanvas::UIKeyboard all;
    all.selectAll = true;
    keys(registry, all);
    CHECK(caretAndAnchor(field) == "2 0");
    UICanvas::UIKeyboard enter;
    enter.submit = true;
    keys(registry, enter);
    CHECK(field.submitted && field.text == "ef");
    pressAt(registry, glm::vec2(1500.0f, 900.0f));
    CHECK(!field.focused);
    CHECK_EQ(field.selectionAnchor, -1);
}

static void testARightToLeftScreenFieldIsClickedFromItsRight() {
    entt::registry registry;
    const auto entity = addScreenField(registry, "\xD7\x90\xD7\x91");   // two Hebrew letters, 26 wide, at the right: from 304 to 330
    auto& field = registry.get<UITextFieldComponent>(entity);
    tapAt(registry, 329.0f);
    CHECK(caretAndAnchor(field) == "0 -1");
    tapAt(registry, 305.0f);
    CHECK(caretAndAnchor(field) == "4 -1");
    tapAt(registry, 317.0f);
    CHECK(caretAndAnchor(field) == "2 -1");
}

static void testAHiddenHudAndAPlainFieldKeepNoSelection() {
    entt::registry registry;
    const auto entity = addScreenField(registry, "abc");
    auto& field = registry.get<UITextFieldComponent>(entity);
    tapAt(registry, 50.0f);
    UICanvas::UIKeyboard all;
    all.selectAll = true;
    keys(registry, all);
    CHECK_EQ(field.selectionAnchor, 0);
    hideHud(registry, true);
    keys(registry, noKeyboard());
    CHECK(!field.focused && field.selectionAnchor == -1 && !field.selecting);
    hideHud(registry, false);

    // Without bidiEditing a click focuses with the caret at the end, wherever it lands, and neither Shift nor Ctrl+A does anything.
    field.bidiEditing = false;
    field.caret = 0;
    tapAt(registry, 50.0f);
    CHECK(caretAndAnchor(field) == "3 -1");
    UICanvas::UIKeyboard shiftLeft;
    shiftLeft.caretLeft = true;
    shiftLeft.extendSelection = true;
    keys(registry, shiftLeft);
    keys(registry, all);
    CHECK(caretAndAnchor(field) == "2 -1");
}

// --- a second finger (HU14, UICanvas::UIMultiTouchSettings) ---------------------------------------------------------------------------------------------------

namespace {

struct Fingers {
    entt::registry registry;
    entt::entity jump, fire;   // (40,40)-(240,100) and (40,200)-(240,260)
    Fingers() {
        jump = addButton(registry, "Jump", UIAnchor::TopLeft, glm::vec2(40.0f, 40.0f));
        fire = addButton(registry, "Fire", UIAnchor::TopLeft, glm::vec2(40.0f, 200.0f));
        registry.ctx().insert_or_assign(UICanvas::UIMultiTouchSettings{true});
    }
    // One frame: the fingers, then the pass with the mouse (the first finger). Returns what was claimed.
    std::vector<int> frame(std::initializer_list<Contact> contacts, const UICanvas::UIPointer& mouse = pointerAt(glm::vec2(1500.0f, 900.0f), false, false),
                           const std::function<bool(const Contact&)>& skip = {}) {
        const std::vector<Contact> list(contacts);
        std::vector<int> claimed = UIInput::UpdateFingers(registry, screen(), kNoStacks, list, skip);
        UIInput::Update(registry, screen(), mouse, noKeyboard(), kNoStacks);
        return claimed;
    }
    const UIButtonComponent& of(entt::entity button) const { return registry.get<UIButtonComponent>(button); }
};

Contact landed(int id, const glm::vec2& at) { return Contact{id, at, glm::vec2(0.0f), ContactPhase::Began}; }
Contact moved(int id, const glm::vec2& at) { return Contact{id, at, glm::vec2(0.0f), ContactPhase::Moved}; }
Contact lifted(int id, const glm::vec2& at) { return Contact{id, at, glm::vec2(0.0f), ContactPhase::Ended}; }

const glm::vec2 kOnJump(140.0f, 70.0f), kOnFire(140.0f, 230.0f), kAway(900.0f, 700.0f);

} // namespace

static void testASecondFingerPressesWhileTheFirstHolds() {
    Fingers f;
    const auto held = pointerAt(kOnJump, true, true);
    f.frame({}, pointerAt(kOnJump, true, false));
    CHECK(f.of(f.jump).pressed);
    CHECK(f.frame({landed(7, kOnFire)}, held) == std::vector<int>{7});
    CHECK_MSG(f.of(f.jump).pressed && f.of(f.fire).pressed && !f.of(f.fire).clicked, "both at once");
    CHECK(f.frame({moved(7, kOnFire)}, held).empty());
    CHECK(f.of(f.fire).pressed);
    f.frame({lifted(7, kOnFire)}, held);
    CHECK_MSG(f.of(f.fire).clicked && f.of(f.fire).clickPending && f.of(f.jump).pressed && !f.of(f.jump).clicked, "the second's click, the first still held");
    f.frame({}, pointerAt(kOnJump, false, true));
    CHECK(f.of(f.jump).clicked && !f.of(f.fire).clicked && !f.of(f.fire).pressed);
    const auto* fingers = f.registry.ctx().find<UIInput::UIFingers>();
    CHECK(fingers != nullptr && fingers->held.empty());
}

static void testAFingerKeepsWhatItLandedOn() {
    Fingers f;
    // Slid off before it lifts: no click. Slid on from elsewhere: nothing.
    f.frame({landed(1, kOnFire)});
    f.frame({moved(1, kAway)});
    CHECK(f.of(f.fire).pressed);
    f.frame({lifted(1, kAway)});
    CHECK(!f.of(f.fire).clicked && !f.of(f.fire).pressed);
    CHECK(f.frame({landed(2, kAway)}).empty());
    f.frame({moved(2, kOnFire)});
    f.frame({lifted(2, kOnFire)});
    CHECK(!f.of(f.fire).clicked);
    // A finger that is simply gone has lifted where it was.
    f.frame({landed(3, kOnFire)});
    f.frame({});
    CHECK(f.of(f.fire).clicked);
    // The pointer's own finger, or one a widget has, is left alone.
    CHECK(f.frame({landed(4, kOnFire)}, pointerAt(kAway, false, false), [](const Contact& c) { return c.id == 4; }).empty());
    CHECK(!f.of(f.fire).pressed);
    // A finger on what the mouse holds adds no second click.
    f.frame({}, pointerAt(kOnJump, true, false));
    CHECK(f.frame({landed(5, kOnJump)}, pointerAt(kOnJump, true, true)) == std::vector<int>{5});
    f.frame({lifted(5, kOnJump)}, pointerAt(kOnJump, true, true));
    CHECK(f.of(f.jump).pressed && !f.of(f.jump).clicked);
}

static void testASecondFingerOnTogglesSlidersAndWhatCovers() {
    Fingers f;
    const auto toggle = f.registry.create();
    auto& t = f.registry.emplace<UIToggleComponent>(toggle);
    t.anchor = UIAnchor::TopLeft;
    t.offset = glm::vec2(400.0f, 40.0f);
    t.size = glm::vec2(200.0f, 60.0f);
    const auto slider = f.registry.create();
    auto& s = f.registry.emplace<UISliderComponent>(slider);
    s.anchor = UIAnchor::TopLeft;
    s.offset = glm::vec2(400.0f, 200.0f);
    s.size = glm::vec2(400.0f, 40.0f);
    const auto held = pointerAt(kOnJump, true, true);
    f.frame({}, pointerAt(kOnJump, true, false));

    f.frame({landed(1, glm::vec2(500.0f, 70.0f))}, held);
    f.frame({lifted(1, glm::vec2(500.0f, 70.0f))}, held);
    CHECK(f.registry.get<UIToggleComponent>(toggle).checked);

    f.frame({landed(2, glm::vec2(500.0f, 220.0f))}, held);
    const float first = f.registry.get<UISliderComponent>(slider).value;
    f.frame({moved(2, glm::vec2(790.0f, 600.0f))}, held);
    CHECK_MSG(f.registry.get<UISliderComponent>(slider).value > first && f.registry.get<UISliderComponent>(slider).dragging, "the drag is the finger's");
    CHECK(f.of(f.jump).pressed);
    f.frame({lifted(2, glm::vec2(790.0f, 600.0f))}, held);
    CHECK(!f.registry.get<UISliderComponent>(slider).dragging);

    // A button that lets the game's tap through is pressed and not claimed; a disabled one and a panel cover.
    f.registry.get<UIButtonComponent>(f.fire).blocksGame = false;
    CHECK(f.frame({landed(3, kOnFire)}, held).empty());
    CHECK(f.of(f.fire).pressed);
    f.frame({lifted(3, kOnFire)}, held);
    f.registry.get<UIButtonComponent>(f.fire).blocksGame = true;
    f.registry.get<UIButtonComponent>(f.fire).enabled = false;
    CHECK(f.frame({landed(4, kOnFire)}, held) == std::vector<int>{4});
    f.frame({lifted(4, kOnFire)}, held);
    CHECK(!f.of(f.fire).clicked);
    const auto panel = f.registry.create();
    auto& p = f.registry.emplace<UIPanelComponent>(panel);
    p.anchor = UIAnchor::TopLeft;
    p.offset = glm::vec2(1000.0f, 40.0f);
    p.size = glm::vec2(300.0f, 300.0f);
    CHECK_MSG(f.frame({landed(8, glm::vec2(1100.0f, 100.0f))}, held).empty(), "a panel that lets the game's tap through covers nothing");
    p.blocksGame = true;
    CHECK(f.frame({landed(5, glm::vec2(1100.0f, 100.0f))}, held) == std::vector<int>{5});
}

static void testSecondFingersAreOffUntilAsked() {
    Fingers f;
    f.registry.ctx().erase<UICanvas::UIMultiTouchSettings>();
    CHECK(f.frame({landed(1, kOnFire)}).empty());
    CHECK(!f.of(f.fire).pressed);
    f.registry.ctx().insert_or_assign(UICanvas::UIMultiTouchSettings{false});
    CHECK(f.frame({landed(2, kOnFire)}).empty());
    CHECK(!f.of(f.fire).pressed);
    // Switched off, or the HUD hidden, with a finger down: it is forgotten and clicks nothing.
    f.registry.ctx().insert_or_assign(UICanvas::UIMultiTouchSettings{true});
    f.frame({landed(3, kOnFire)});
    hideHud(f.registry, true);
    f.frame({moved(3, kOnFire)});
    hideHud(f.registry, false);
    f.frame({lifted(3, kOnFire)});
    CHECK(!f.of(f.fire).clicked && !f.of(f.fire).pressed);
}

static void testStopPutsSecondFingersBack() {
    Fingers f;
    f.registry.ctx().erase<UICanvas::UIMultiTouchSettings>();
    EntityIds::Attach(f.registry);
    PlayMode play;
    CHECK(play.Play(f.registry).ok);
    f.registry.ctx().insert_or_assign(UICanvas::UIMultiTouchSettings{true});
    f.frame({landed(1, kOnFire)});
    CHECK(play.Stop(f.registry).ok);
    CHECK_MSG(f.registry.ctx().find<UICanvas::UIMultiTouchSettings>() == nullptr && f.registry.ctx().find<UIInput::UIFingers>() == nullptr, "absent stays absent");
}

static void testAClaimedContactIsNotTheGames() {
    Input::ClearBindings();
    RawInputState two;
    two.contacts[0] = RawContact{0, glm::vec2(10.0f)};
    two.contacts[1] = RawContact{5, glm::vec2(50.0f)};
    two.contactCount = 2;
    Input::Update(two);
    CHECK(Input::ContactCount() == 2);
    Input::ClaimContacts({5, 99});
    CHECK(Input::ContactCount() == 1 && Input::GetContact(0).id == 0 && Input::ContactClaimed(5) && !Input::ContactClaimed(99) && !Input::PointerClaimed());
    Input::Update(two);
    CHECK(Input::ContactCount() == 1);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    CHECK(!Input::ContactClaimed(5));
    Input::ClearBindings();
}

static void runTests() {
    testASecondFingerPressesWhileTheFirstHolds();
    testAFingerKeepsWhatItLandedOn();
    testASecondFingerOnTogglesSlidersAndWhatCovers();
    testSecondFingersAreOffUntilAsked();
    testAClaimedContactIsNotTheGames();
    testStopPutsSecondFingersBack();
    testAScreenFieldTakesTheCaretFromTheClick();
    testARightToLeftScreenFieldIsClickedFromItsRight();
    testAHiddenHudAndAPlainFieldKeepNoSelection();
    testASubmitIsHandedToOneTick();
    testASubmitNoTickIsComingForIsDroppedAndAReplayedTickHearsNone();
    testAButtonWithNoIdKeysItsClickByIndexAsBefore();
    testClickKeyOfIsTheStableIdOrTheFlaggedIndex();
    testAFullBleedBackdropIsHitTestedWhereItIsDrawn();
    testAPanelWithoutFillStillCoversOnlyItself();
    testAMenuOnARaisedLayerIsClickableThroughItsOwnBackdrop();
    testAColumnIsStillOrderedAfterTheSplit();
    testAButtonRecreatedMidGestureDoesNotFire();
    testAButtonThatSurvivesTheGestureDoesFire();
    testAButtonInsideAHiddenStackIsNotClickable();
    testAButtonInsideAShownStackStillIs();
    testAClickSurvivesTheFramesBeforeTheNextTick();
    testOnlyOneTickSeesAGivenClick();
    testATickNeverSeesAClickNobodyMade();
    testClicksNoTickIsComingForAreDropped();
    testDiscardingLeavesTheRunningTicksOwnClickAlone();
    testAClickReachesTheButtonUnderThePointer();
    testOnlyTheButtonUnderThePointerIsClicked();
    testClickingBetweenTwoButtonsHitsNeither();
    testAClickIsTheReleaseAndOnlyTheReleaseFrame();
    testAPanelSwallowsAClickAndNoButtonReportsOne();
    testClickingEmptySpaceReportsNothing();
    testAHiddenButtonIsNotAClickTarget();
    testADisabledButtonDrawsButDoesNotReact();
    testAButtonFollowsItsAnchorAcrossResolutions();
    testTheGameRectOffsetIsHonoured();
    testADegenerateGameRectIsIgnored();

    testClickingAFieldFocusesExactlyOne();
    testClickingAnythingElseGivesUpFocus();
    testMovingThePointerAwayDoesNotLoseTheTypedName();
    testAPointerWithNoPositionDecidesNothing();
    testOnlyTheFocusedFieldReceivesCharacters();
    testHidingAFocusedFieldGivesTheKeyboardBack();
    testSubmitIsTrueForExactlyOneFrame();
    testFocusPutsTheCaretAtTheEnd();
    testAClickInAMirroredFieldLandsOnTheLetterThatIsDrawnThere();

    testTwoOverlappingButtonsDoNotBothFire();
    testAButtonOnAHigherLayerTakesTheClick();
    testAnOverlayPanelSwallowsClicksMeantForTheGameBehindIt();
    testAPanelDoesNotBlockAButtonOnItsOwnLayer();
    testADisabledButtonStillCoversWhatIsBeneathIt();
    testAHiddenOverlayStopsBlocking();
    testAFieldUnderAnOverlayCannotBeFocused();

    // S13.
    testTheInputPassFollowsTheScaleSettings();
    testAScriptsUiScaleMovesWhereTheButtonIsDrawnAndWhereAClickLandsTogether();

    // S14, stage 1: who owns the pointer.
    testATapOnAButtonIsNotTheGamesOnTheTickOfThePress();
    testATouchThatJumpsIsJudgedWhereItLanded();
    testADragThatStartedOnUiStaysTheUis();
    testPanelsOnlyBlockTheGameWhenAskedTo();
    testALabelOnlySceneClearsTheOwnershipAndFoldsNothing();
    testOnlyTheRightComponentsMakeARegistryNeedTheOwnerPass();
    testTheFoldNeitherCreatesNorRaisesAViewportInfo();
    testPointerOwnerIsNotOwnedUntilSomethingResolvedIt();
    testTheTopmostElementIsReportedAndFollowsTheFrame();
    testTheOwnershipPassFollowsTheScaleSettings();
    testAPressThatEndsBeforeTheNextTickIsStillTheUis();
    testTheFoldOfAPressLastsTheRestOfTheFramesTicksAndNotTheNextFrame();
    testASliderThatSetsTheUiScaleDoesNotChaseAStillPointer();
    testTheOwnerPassIgnoresTheCallersWasDown();
    testAPressOnTheUiIsForgottenOnceThePointerIsUpAndWasUp();
    testAPressTheUiTookWhileNoTickIsComingForIsDropped();
    testATickWithNoPressPendingLeavesTheViewportAlone();

    // S14, stage 2: toggles and sliders.
    testAClickOnAToggleFlipsItAndHoldsTheChangeForOneTick();
    testAToggleOnlyAnswersAClickThatBeganAndEndedOnIt();
    testARadioGroupKeepsOneCheckedAndTellsBothThatChanged();
    testASliderFollowsADragThatLeavesItAndEndsWhenThePointerComesUp();
    testASliderThatCannotBeUsedIsNotMoved();
    testAStepAndAnAuthoredRangeAreHonouredByThePointer();
    testAToggleClippedAwayAtThePointerIsNotUnderItAndTheClickReachesWhatIsBeneath();
    testADisabledToggleIsNotFlippedByAClickAndStillCoversWhatIsBeneathIt();
    testAToggleSwitchedOffWhileHeldLetsGoOfThePress();
    testASliderSwitchedOffMidDragDoesNotResumeTheDragWhenItComesBack();
    testADragKeepsWhereTheHandleWasTakenThroughTheComponent();
    testAGameRectWithNoAreaOwnsNothingEvenAtItsOrigin();
    testAButtonAToggleAndASliderThatOverlapHaveOneTopmost();
    testOfTwoToggleInOnePlaceTheOneDrawnLastAnswersAndOnlyThatOne();
    testAPressOnAToggleOrASliderIsTheUisAndADragThatLeftTheSliderStaysSo();
    testToggleAndSliderMakeARegistryNeedTheOwnerPass();
    testActivatingAToggleFromTheRegistrySideFollowsTheSameRules();
    testSettingASliderFromTheRegistrySideClampsSnapsAndLatches();
    testAValueOutsideItsRangeIsHeldUntilSomethingMovesIt();

    // S14, stage 3: what a tick is handed of the widgets.
    testAWidgetsValueAndEdgeAreWhatTheTickIsHanded();
    testAValueMovedByTheFrameIsTheTicksOnlyAfterATickTookIt();
    testAReplayedTickInstallsTheFilesLevelsAndEdgesAndNoOthers();
    testAReplayedValueNamesOnlyWhatItNames();
    testADisabledWidgetStillHasItsValueHandedToTheTick();
    testAReplayedToggleLevelIsCheckedWhenItIsAnythingButZero();
    testAChangedValueEmitsOneEventNamingTheWidgetAndItsNewValue();
    testAReplayedChangeEmitsTheEventTheRecordingDid();
    testAtTheQueuesCapTheEventsKeptAreTheLowestKeysAndNotTheOnesAddedFirst();
    testTheEventsOfAKindAreOrderedByTheirKeysAndNotByTheirPlaceInTheRegistry();

    // HK15: a hidden HUD.
    testAHiddenHudTakesNoClickAndKeepsNothingHeld();
    testAHiddenHudTogglesAndDragsNothing();
    testAHiddenHudGivesUpItsKeyboardFocus();
    testAHiddenHudHasNoRingAndCapturesNoKeys();
    testAHiddenBlockingPanelOwnsNoPointer();
    testTheHudFlagIsGivenBackByStopAndIsNotState();
    testTheHigherZTakesTheClick();
    testZOrdersTheOtherWidgetsForThePointer();
    testZDoesNotChangeTheWayTheRingWalks();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
// (Wave 6 integration: the av lane's z and element cases bring the count to 513.) HU5's field edited on the screen brings it to 536, HU14's second finger to 575.
TEST_MAIN("test_uiinput", 575)
