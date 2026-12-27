#include "core/UIInput.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EventQueue.hpp"
#include "core/UINavigationNeighbours.hpp"
#include "core/ViewportInfo.hpp"

namespace Supersonic {

namespace UIInput {

bool AnyTextFieldFocused(const entt::registry& registry) {
    if (!UICanvas::HudVisible(registry)) return false;   // a hidden HUD holds no keys, even before the next pass takes the focus off the field
    for (auto [entity, field] : registry.view<const UITextFieldComponent>().each()) {
        if (field.focused) return true;
    }
    return false;
}

namespace {

// The rectangle the layout pass assigned, or the one the element places for
// itself. One helper, used by both passes, so the two cannot disagree.
UIRect rectFor(const UICanvas::StackedLayout& stacked, entt::entity entity, UIAnchor anchor,
               const glm::vec2& offset, const glm::vec2& size, const UIRect& gameRect,
               float scale) {
    if (const auto it = stacked.rects.find(entity); it != stacked.rects.end()) return it->second;
    const UIRect own = UICanvas::Place(anchor, offset * scale, size * scale, gameRect);
    return stacked.mirrored ? UICanvas::Mirrored(own, gameRect) : own;   // HU5, as UISystem's placedRect
}

// Which layer an element is on. Absent means zero, exactly as UISystem reads it.
int32_t layerOf(const entt::registry& registry, entt::entity entity) {
    if (const auto* ordering = registry.try_get<UIOrderComponent>(entity)) return ordering->layer;
    return 0;
}

// HK15: order within that layer; absent is zero. UISystem draws by the same two numbers.
int32_t zOf(const entt::registry& registry, entt::entity entity) {
    if (const auto* ordering = registry.try_get<UIOrderComponent>(entity)) return ordering->z;
    return 0;
}

// Where an element sits in the order UISystem draws things.
//
// One comparable value for the three rules that decide what ends up on top:
// the layer first, then the type - panels, then buttons, then fields - and
// then position within its own view, because within a type the last one drawn
// is the one you can see. Input has to sort by the same thing the renderer
// draws by, or the pointer goes to something that is not on screen.
struct DrawPosition {
    int32_t layer{0};
    int32_t z{0};   // HK15: order within the layer, above the type order
    int32_t type{0};
    int32_t index{0};

    bool operator<(const DrawPosition& other) const {
        if (layer != other.layer) return layer < other.layer;
        if (z != other.z) return z < other.z;
        if (type != other.type) return type < other.type;
        return index < other.index;
    }
    bool operator==(const DrawPosition& other) const {
        return layer == other.layer && z == other.z && type == other.type && index == other.index;
    }
};

// The order UISystem draws within a layer: panels, buttons, toggles, sliders, fields. Distinct values, because a button and a toggle that are both the first of their
// own view share a per-view index and would otherwise both claim the pointer (S14).
constexpr int32_t kPanelType = 0;
constexpr int32_t kButtonType = 1;
constexpr int32_t kToggleType = 2;
constexpr int32_t kSliderType = 3;
constexpr int32_t kFieldType = 4;

// The one element the pointer is actually on, or nothing.
//
// Every button used to answer for itself, which is right only while no two of
// them overlap. Two that do both highlighted and both fired on a single click,
// and once a pause menu can be drawn over a HUD the overlap stops being a
// mistake and becomes the ordinary case: an overlay that covers the health bar
// but lets the button under it keep taking clicks is not covering anything.
//
// Panels count, and are the reason a modal works without a flag saying so: a
// panel is drawn under every button on its own layer, so it can only ever
// block one that is on a LOWER layer - which is exactly the backdrop of a menu
// swallowing clicks meant for the game behind it. Labels do not count, the
// same way Godot's Label ignores the mouse: text over a button is a caption,
// not a lid.
struct Topmost {
    DrawPosition where{};
    bool any{false};

    // Who it is and whether the GAME's tap is its (the element's own blocksGame), for the pointer-ownership pass; Update does not read either.
    entt::entity entity{entt::null};
    bool blocksGame{false};

    void consider(const DrawPosition& candidate, entt::entity candidateEntity, bool candidateBlocksGame) {
        if (!any || where < candidate) {
            where = candidate;
            any = true;
            entity = candidateEntity;
            blocksGame = candidateBlocksGame;
        }
    }
    bool is(const DrawPosition& candidate) const { return any && where == candidate; }
};

Topmost topmostUnderPointer(const entt::registry& registry, const UIRect& gameRect, float scale,
                            const UICanvas::StackedLayout& stacked,
                            const UICanvas::UIPointer& pointer) {
    Topmost topmost;
    if (!pointer.active) return topmost;

    int32_t index = 0;
    for (auto [entity, panel] : registry.view<const UIPanelComponent>().each()) {
        const int32_t at = index++;
        if (!panel.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        // The whole panel, not the drawn fraction: a health bar that has run
        // down is still a rectangle in the way, and a hit target that shrinks
        // as the player takes damage would be its own bug.
        // Stretched exactly as the draw pass stretches it, or a full-bleed
        // backdrop would be drawn across the screen and hit-tested at whatever
        // size it happened to be authored - which is the click target not
        // matching the picture that UISystem's header warns about.
        const UIRect rect = UICanvas::Stretch(
            rectFor(stacked, entity, panel.anchor, panel.offset, panel.size, gameRect, scale),
            gameRect, panel.fillWidth, panel.fillHeight);
        if (UICanvas::Contains(rect, pointer.position) &&
            UICanvas::Contains(stacked.ClipFor(entity, gameRect), pointer.position)) {
            topmost.consider(DrawPosition{layerOf(registry, entity), zOf(registry, entity), kPanelType, at}, entity, panel.blocksGame);
        }
    }

    index = 0;
    for (auto [entity, button] : registry.view<const UIButtonComponent>().each()) {
        const int32_t at = index++;
        // Disabled, not invisible: a greyed-out menu item is still drawn, so it
        // still covers what is beneath it. Hidden is what removes a target.
        if (!button.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const UIRect rect = rectFor(stacked, entity, button.anchor, button.offset,
                                    button.size, gameRect, scale);
        if (UICanvas::Contains(rect, pointer.position) &&
            UICanvas::Contains(stacked.ClipFor(entity, gameRect), pointer.position)) {
            topmost.consider(DrawPosition{layerOf(registry, entity), zOf(registry, entity), kButtonType, at}, entity, button.blocksGame);
        }
    }

    index = 0;
    for (auto [entity, toggle] : registry.view<const UIToggleComponent>().each()) {
        const int32_t at = index++;
        if (!toggle.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const UIRect rect = rectFor(stacked, entity, toggle.anchor, toggle.offset,
                                    toggle.size, gameRect, scale);
        if (UICanvas::Contains(rect, pointer.position) &&
            UICanvas::Contains(stacked.ClipFor(entity, gameRect), pointer.position)) {
            topmost.consider(DrawPosition{layerOf(registry, entity), zOf(registry, entity), kToggleType, at}, entity, toggle.blocksGame);
        }
    }

    index = 0;
    for (auto [entity, slider] : registry.view<const UISliderComponent>().each()) {
        const int32_t at = index++;
        if (!slider.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const UIRect rect = rectFor(stacked, entity, slider.anchor, slider.offset,
                                    slider.size, gameRect, scale);
        if (UICanvas::Contains(rect, pointer.position) &&
            UICanvas::Contains(stacked.ClipFor(entity, gameRect), pointer.position)) {
            topmost.consider(DrawPosition{layerOf(registry, entity), zOf(registry, entity), kSliderType, at}, entity, slider.blocksGame);
        }
    }

    index = 0;
    for (auto [entity, field] : registry.view<const UITextFieldComponent>().each()) {
        const int32_t at = index++;
        if (!field.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const UIRect rect = rectFor(stacked, entity, field.anchor, field.offset,
                                    field.size, gameRect, scale);
        if (UICanvas::Contains(rect, pointer.position) &&
            UICanvas::Contains(stacked.ClipFor(entity, gameRect), pointer.position)) {
            topmost.consider(DrawPosition{layerOf(registry, entity), zOf(registry, entity), kFieldType, at}, entity, field.blocksGame);
        }
    }

    return topmost;
}

// Focus, which is the first decision in this file that is about the SCENE
// rather than about one element.
//
// A button can be resolved entity by entity because the answer only depends on
// where the pointer is. Focus cannot: exactly one field may hold it, so a flat
// per-entity loop would hand the keystroke to every field under the cursor and
// to none of them correctly. One pass decides, a second applies.
// One frame of a focused field that is edited on the screen (UITextFieldComponent::bidiEditing): the mouse puts the caret and drags a selection, then the keys.
// Returns what the keys asked of it. `placed` is where the field is, `onPress` whether this frame's press landed on it, `gained` whether that press gave it the focus.
UIFieldText::Edit editOnScreen(UITextFieldComponent& field, const UIRect& placed, float scale, bool mirrored, const UICanvas::UIPointer& pointer,
                               const UICanvas::UIKeyboard& keyboard, const FieldLayouter& fields, bool onPress, bool gained) {
    const auto lineOf = [&](const std::string& value) {
        if (fields) return fields(field, value);
        UIText::Style style;
        style.size = field.fontSize * scale;
        style.direction = field.direction;
        style.canvasRightToLeft = mirrored;
        return UIFieldText::Layout(value, style, UIText::Metrics{[](char32_t, float size) { return size * 0.5f; }, {}});
    };

    // The mouse first: a click places the caret that the same frame's typing then writes at.
    if (pointer.active && pointer.down && (onPress || field.selecting)) {
        const UIFieldText::Line line = lineOf(field.text);
        const float padding = UIFieldText::kPadding * scale;
        const float left = placed.min.x + padding +
                           UIFieldText::Origin(line, line.rightToLeft || mirrored, placed.size().x - 2.0f * padding, field.textScroll);
        const UIFieldText::Caret at = UIFieldText::At(line, pointer.position.x - left);
        if (onPress) {
            // Shift and a click in the field already being typed in moves one end of the selection; any other click starts one.
            const bool extend = keyboard.extendSelection && !gained;
            field.selectionAnchor = !extend ? at.byte : field.selectionAnchor >= 0 ? field.selectionAnchor : field.caret;
            field.selecting = true;
        }
        field.caret = at.byte;
        field.caretAfter = at.after;
    }
    if (field.selecting && !pointer.down) {
        field.selecting = false;
        if (field.selectionAnchor == field.caret) field.selectionAnchor = -1;
    }

    const UIFieldText::Edit before{field.caret, field.caretAfter, field.selectionAnchor, false, false};
    const UIFieldText::Edit after = UIFieldText::Apply(before, field.text, field.maxLength, keyboard, lineOf);
    field.caret = after.caret;
    field.caretAfter = after.after;
    field.selectionAnchor = after.anchor;
    return after;
}

void updateTextFields(entt::registry& registry, const UIRect& gameRect, float scale,
                      const UICanvas::StackedLayout& stacked, const Topmost& topmost,
                      const UICanvas::UIPointer& pointer,
                      const UICanvas::UIKeyboard& keyboard,
                      const FieldLayouter& fields) {
    auto view = registry.view<UITextFieldComponent>();

    // A press EDGE decides focus outright - on a field it takes it, anywhere
    // else it gives it up. Absent a press, focus is KEPT: moving the pointer
    // off a field, or off the viewport entirely, must not lose half a name.
    const bool pressEdge = pointer.active && pointer.down && !pointer.wasDown;

    entt::entity pressedField = entt::null;
    entt::entity focusedField = entt::null;

    int32_t index = 0;
    for (auto entity : view) {
        auto& field = view.get<UITextFieldComponent>(entity);
        const DrawPosition at{layerOf(registry, entity), zOf(registry, entity), kFieldType, index++};

        const bool live = field.visible && field.enabled && !stacked.Hidden(entity) &&
                          !stacked.Clipped(entity);
        if (!live) {
            // A field hidden or disabled while focused gives it up. A menu
            // closes by hiding, and a hidden field that kept the keyboard would
            // leave the game unable to move with nothing on screen to explain
            // why.
            field.hovered = false;
            field.focused = false;
            field.selecting = false;
            field.selectionAnchor = -1;
            continue;
        }

        // Contains AND topmost. A field under an overlay is behind glass: it
        // still draws, and the pointer stops at whatever is over it.
        const UIRect rect = rectFor(stacked, entity, field.anchor, field.offset,
                                    field.size, gameRect, scale);
        field.hovered = pointer.active && topmost.is(at) &&
                        UICanvas::Contains(rect, pointer.position);

        if (field.focused) focusedField = entity;
        if (pressEdge && field.hovered) pressedField = entity;
    }

    if (pressEdge) focusedField = pressedField;

    for (auto entity : view) {
        auto& field = view.get<UITextFieldComponent>(entity);

        // Cleared unconditionally, like a button's `clicked`: a submit that
        // stayed true would be answered again every frame until the next
        // keystroke.
        field.submitted = false;

        const bool focused = entity == focusedField;
        const bool gained = focused && !field.focused;
        if (gained) {
            // Taking focus puts the caret at the end, which is where someone
            // clicking into a box with a name already in it expects to carry on
            // from.
            field.caret = static_cast<int>(field.text.size());
            field.caretAfter = true;
            field.selectionAnchor = -1;
        }
        field.focused = focused;
        if (!focused) {
            field.selecting = false;
            field.selectionAnchor = -1;
            continue;
        }

        UICanvas::UITextEditState state{};
        if (field.bidiEditing) {
            const UIRect placed = rectFor(stacked, entity, field.anchor, field.offset, field.size, gameRect, scale);
            const UIFieldText::Edit edit = editOnScreen(field, placed, scale, stacked.mirrored, pointer, keyboard, fields, pressEdge && entity == pressedField, gained);
            state.submitted = edit.submitted;
            state.cancelled = edit.cancelled;
        } else {
            UICanvas::UITextEditState previous{};
            previous.caret = field.caret;
            state = UICanvas::EditText(previous, field.text, field.maxLength, keyboard);
            field.caret = state.caret;
        }
        field.submitted = state.submitted;

        // Held for whichever tick asks next, like a button's click: set here, cleared only by
        // BeginTickClicks, so it survives the frames between one tick and the next.
        if (state.submitted) field.submitPending = true;

        // Escape abandons the field rather than the name: the text stands, and
        // the keyboard goes back to the game. Clearing it instead would make a
        // mistyped key an unrecoverable one.
        if (state.cancelled) field.focused = false;
    }
}

// ---- Focus navigation (S14, stage 4) ------------------------------------------------------------------------------------------------------
//
// The candidates are the elements a person can act on: visible, enabled, not hidden by a container and not clipped away, in the rectangle the layout pass gave them. A
// disabled button is drawn and covers (the pointer rule), but focus does not rest on what cannot be pressed.
void collectNavigationCandidates(const entt::registry& registry, const UIRect& gameRect, float scale, const UICanvas::StackedLayout& stacked,
                                 bool textFields, std::vector<UICanvas::UINavCandidate>& out) {
    using UICanvas::UINavCandidate;
    using UICanvas::UINavKind;
    for (auto [entity, button] : registry.view<const UIButtonComponent>().each()) {
        if (!button.visible || !button.enabled || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        out.push_back(UINavCandidate{entity, UINavKind::Button, rectFor(stacked, entity, button.anchor, button.offset, button.size, gameRect, scale),
                                     layerOf(registry, entity), true});
    }
    for (auto [entity, toggle] : registry.view<const UIToggleComponent>().each()) {
        if (!toggle.visible || !toggle.enabled || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        out.push_back(UINavCandidate{entity, UINavKind::Toggle, rectFor(stacked, entity, toggle.anchor, toggle.offset, toggle.size, gameRect, scale),
                                     layerOf(registry, entity), true});
    }
    for (auto [entity, slider] : registry.view<const UISliderComponent>().each()) {
        if (!slider.visible || !slider.enabled || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        out.push_back(UINavCandidate{entity, UINavKind::Slider, rectFor(stacked, entity, slider.anchor, slider.offset, slider.size, gameRect, scale),
                                     layerOf(registry, entity), slider.horizontal});
    }
    if (textFields) {
        for (auto [entity, field] : registry.view<const UITextFieldComponent>().each()) {
            if (!field.visible || !field.enabled || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
            out.push_back(UINavCandidate{entity, UINavKind::Field, rectFor(stacked, entity, field.anchor, field.offset, field.size, gameRect, scale),
                                         layerOf(registry, entity), true});
        }
    }
    // The named neighbours, as entities; a name that finds nothing is left to the geometric rule.
    for (UINavCandidate& candidate : out) {
        const auto* named = registry.try_get<UINavigationNeighboursComponent>(candidate.entity);
        if (named == nullptr) continue;
        const EntityRef* const refs[4] = {&named->up, &named->down, &named->left, &named->right};
        for (size_t direction = 0; direction < 4; ++direction) {
            if (refs[direction]->id != EntityIds::kNone) candidate.neighbours[direction] = refs[direction]->Resolve(registry);
        }
    }
}

// A HUD that is hidden (UICanvas::UIHudSettings) holds nothing: every frame flag of every element is let go, no field keeps the keyboard and the focus ring is gone.
// The latches a tick has not taken yet (clickPending, submitPending, changedPending) are left alone: they are things the player did while the HUD was there.
void letGoOfEverything(entt::registry& registry) {
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        button.hovered = button.pressed = button.clicked = false;
    }
    for (auto [entity, toggle] : registry.view<UIToggleComponent>().each()) {
        toggle.hovered = toggle.pressed = false;
    }
    for (auto [entity, slider] : registry.view<UISliderComponent>().each()) {
        slider.hovered = slider.dragging = false;
        slider.grabOffset = 0.0f;
        slider.lastPointer = glm::vec2(0.0f);
    }
    for (auto [entity, field] : registry.view<UITextFieldComponent>().each()) {
        field.hovered = field.focused = field.submitted = field.selecting = false;
        field.selectionAnchor = -1;
    }
    registry.ctx().erase<UIFingers>();
    ResetNavigation(registry);
}

// The last thing Update does: read the input the frame owner published (and spend it), run the pure state machine over the candidates, and apply what it decided with
// the rules a pointer uses. A game that never put UINavigationSettings in the context pays for one lookup, and no state is made for it.
void updateNavigation(entt::registry& registry, const UIRect& gameRect, float scale, const UICanvas::StackedLayout& stacked) {
    UICanvas::UINavInput input;
    if (auto* waiting = registry.ctx().find<UICanvas::UINavInput>()) {
        input = *waiting;
        *waiting = UICanvas::UINavInput{};   // spent whether or not it is used: a press never waits for a later frame
    }

    const auto* settings = registry.ctx().find<UICanvas::UINavigationSettings>();
    if (settings == nullptr) return;
    auto* held = registry.ctx().find<UICanvas::UINavigationState>();
    if (!settings->enabled && held == nullptr) return;
    const UICanvas::UINavigationState previous = held != nullptr ? *held : UICanvas::UINavigationState{};

    UICanvas::UINavResult result;
    if (settings->enabled && AnyTextFieldFocused(registry)) {
        // A name is being typed: the keys are the field's, and a pad button that would activate something has to wait. The focus is kept, the ring put away.
        result.state = previous;
        result.state.ringVisible = false;
        // With fields as targets, a pad can be what started the typing, so its cancel has to be able to end it (Escape has already done so in the field's own pass).
        if (settings->textFields && input.cancel) {
            for (auto [entity, field] : registry.view<UITextFieldComponent>().each()) field.focused = false;
        }
    } else {
        std::vector<UICanvas::UINavCandidate> candidates;
        if (settings->enabled) collectNavigationCandidates(registry, gameRect, scale, stacked, settings->textFields, candidates);
        if (stacked.mirrored) {
            // HU5: navigation is worked out in the left-to-right layout the mirrored one reflects, with left and right swapped: the focus moves where the eye does,
            // reading order starts at the right, and a horizontal slider steps down to the right.
            for (UICanvas::UINavCandidate& candidate : candidates) candidate.rect = UICanvas::Mirrored(candidate.rect, gameRect);
            std::swap(input.left, input.right);
        }
        result = UICanvas::UpdateNavigation(previous, *settings, input, candidates);
    }

    if (held != nullptr) {
        *held = result.state;
    } else {
        registry.ctx().emplace<UICanvas::UINavigationState>(result.state);
    }

    if (result.activated != entt::null) {
        if (auto* button = registry.try_get<UIButtonComponent>(result.activated)) {
            // Exactly what a pointer's release leaves: the frame's flag and the latch a tick reads (BeginTickClicks), so ClicksThisTick, a recording and a script's
            // wasClicked all see an accept as they see a click.
            button->clicked = true;
            button->clickPending = true;
        } else if (auto* field = registry.try_get<UITextFieldComponent>(result.activated)) {
            // As taking the focus with the pointer: the caret at the end. The keys are read by the field from the next frame on.
            field->focused = true;
            field->caret = static_cast<int>(field->text.size());
            field->caretAfter = true;
            field->selectionAnchor = -1;
        } else {
            ActivateToggle(registry, result.activated);
        }
    }
    if (result.stepped != entt::null) {
        if (const auto* slider = registry.try_get<UISliderComponent>(result.stepped)) {
            const UICanvas::UISliderRange range{slider->minValue, slider->maxValue, slider->step, slider->horizontal};
            SetSliderValue(registry, result.stepped, UICanvas::StepSlider(range, slider->value, result.stepDirection), true);
        }
    }
}

} // namespace

void Update(entt::registry& registry, const UIRect& gameRect,
            const UICanvas::UIPointer& pointer,
            const UICanvas::UIKeyboard& keyboard,
            const UICanvas::StackedLayout& stacked,
            const FieldLayouter& fields) {
    // Before the rectangle test: a HUD hidden on a frame that has no rectangle is let go as well.
    if (!UICanvas::HudVisible(registry)) {
        letGoOfEverything(registry);
        return;
    }

    const glm::vec2 screenSize = gameRect.size();
    if (screenSize.x < 1.0f || screenSize.y < 1.0f) return;

    const float scale = UICanvas::ScaleOf(registry, gameRect);

    // Who the pointer belongs to, decided once for the whole scene before any
    // element is asked about itself - the same shape as focus below, and for
    // the same reason: "am I under the pointer" is answerable per entity,
    // "am I the one under the pointer" is not.
    const Topmost topmost = topmostUnderPointer(registry, gameRect, scale, stacked, pointer);

    updateTextFields(registry, gameRect, scale, stacked, topmost, pointer, keyboard, fields);

    // A widget another finger holds (HU14, UpdateFingers) is driven by that finger and by nothing else.
    const UIFingers* fingers = registry.ctx().find<UIFingers>();
    const auto fingerOn = [fingers](entt::entity entity, int kind, bool live) -> std::optional<UICanvas::UIPointer> {
        if (fingers == nullptr) return std::nullopt;
        for (const UIFinger& finger : fingers->held) {
            if (finger.element != entity || finger.kind != kind) continue;
            UICanvas::UIPointer own;
            own.position = finger.position;
            own.down = finger.down;
            own.wasDown = finger.wasDown;
            own.active = live;
            return own;
        }
        return std::nullopt;
    };

    int32_t index = 0;
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        const DrawPosition at{layerOf(registry, entity), zOf(registry, entity), kButtonType, index++};

        // An invisible button is not a click target. Hiding a menu is how a
        // game closes it, and a hidden menu that still swallowed clicks would
        // block the game underneath it.
        if (!button.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) {
            button.hovered = false;
            button.pressed = false;
            button.clicked = false;
            continue;
        }

        const UIRect rect = rectFor(stacked, entity, button.anchor, button.offset,
                                    button.size, gameRect, scale);

        // A disabled button is drawn but not live, so an unavailable menu item
        // stays where it is instead of moving everything below it. A button
        // that is not the topmost thing under the pointer is treated the same
        // way: still drawn, still where it was, taking nothing.
        UICanvas::UIPointer effective = pointer;
        effective.active = pointer.active && button.enabled && topmost.is(at);
        if (const auto finger = fingerOn(entity, kButtonType, button.enabled)) effective = *finger;

        const UICanvas::UIButtonState previous{ button.hovered, button.pressed, button.clicked };
        const UICanvas::UIButtonState state =
            UICanvas::UpdateButton(previous, rect, effective);

        button.hovered = state.hovered;
        button.pressed = state.pressed;
        button.clicked = state.clicked;

        // Held for whichever tick asks next. Set, never cleared here: clearing
        // is BeginTickClicks' job, because the whole point is that it survives
        // the frames between one tick and the next.
        if (state.clicked) button.clickPending = true;
    }

    // TOGGLES (S14). A button's press and release, and a click flips the value (or chooses the radio) once every toggle has been looked at: a radio group's other
    // members are written by the choice, and writing them under the view that is being walked is a hazard the second pass avoids.
    std::vector<entt::entity> clickedToggles;
    index = 0;
    for (auto [entity, toggle] : registry.view<UIToggleComponent>().each()) {
        const DrawPosition at{layerOf(registry, entity), zOf(registry, entity), kToggleType, index++};

        if (!toggle.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) {
            toggle.hovered = false;
            toggle.pressed = false;
            continue;
        }

        const UIRect rect = rectFor(stacked, entity, toggle.anchor, toggle.offset,
                                    toggle.size, gameRect, scale);
        UICanvas::UIPointer effective = pointer;
        effective.active = pointer.active && toggle.enabled && topmost.is(at);
        if (const auto finger = fingerOn(entity, kToggleType, toggle.enabled)) effective = *finger;

        const UICanvas::UIButtonState previous{ toggle.hovered, toggle.pressed, false };
        const UICanvas::UIButtonState state = UICanvas::UpdateButton(previous, rect, effective);
        toggle.hovered = state.hovered;
        toggle.pressed = state.pressed;
        if (state.clicked) clickedToggles.push_back(entity);
    }
    for (const entt::entity entity : clickedToggles) ActivateToggle(registry, entity);

    // SLIDERS. The press has to land on the topmost slider, and from then on the drag is the slider's whatever is under the pointer: a thumb dragged across a
    // button must not press it, and a thumb dragged under a panel must not be dropped.
    index = 0;
    for (auto [entity, slider] : registry.view<UISliderComponent>().each()) {
        const DrawPosition at{layerOf(registry, entity), zOf(registry, entity), kSliderType, index++};

        if (!slider.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) {
            slider.hovered = false;
            slider.dragging = false;
            slider.grabOffset = 0.0f;
            slider.lastPointer = glm::vec2(0.0f);
            continue;
        }

        const UIRect rect = rectFor(stacked, entity, slider.anchor, slider.offset,
                                    slider.size, gameRect, scale);
        UICanvas::UIPointer effective = pointer;
        effective.active = pointer.active && slider.enabled && (topmost.is(at) || (slider.dragging && pointer.down));
        if (const auto finger = fingerOn(entity, kSliderType, slider.enabled)) effective = *finger;
        // HU5: a mirrored horizontal slider has its minimum at the right, so it is handed the pointer reflected about its own middle.
        if (stacked.mirrored && slider.horizontal) effective.position.x = rect.min.x + rect.max.x - effective.position.x;

        const UICanvas::UISliderState previous{ slider.hovered, slider.dragging, slider.value, slider.grabOffset, false, slider.lastPointer };
        const UICanvas::UISliderState state = UICanvas::UpdateSlider(
            previous, UICanvas::UISliderRange{slider.minValue, slider.maxValue, slider.step, slider.horizontal}, rect, effective);
        slider.hovered = state.hovered;
        slider.dragging = state.dragging;
        slider.grabOffset = state.grabOffset;
        slider.lastPointer = state.lastPointer;
        slider.value = state.value;
        if (state.changed) slider.changedPending = true;
    }

    // The fingers that lifted have been heard; the others have had their press edge.
    if (auto* held = registry.ctx().find<UIFingers>()) {
        std::erase_if(held->held, [](const UIFinger& finger) { return !finger.down; });
        for (UIFinger& finger : held->held) finger.wasDown = true;
    }

    // Focus navigation last: it reads the state the pointer pass left and may add a click or a step to it, and it is the same frame's.
    updateNavigation(registry, gameRect, scale, stacked);
}

void SetNavigationFrameTime(entt::registry& registry, float seconds) { registry.ctx().insert_or_assign(UICanvas::UINavFrameTime{seconds}); }

void PublishNavigationInput(entt::registry& registry, bool active) {
    float seconds = 0.0f;
    if (auto* time = registry.ctx().find<UICanvas::UINavFrameTime>()) {
        seconds = time->seconds;
        time->seconds = 0.0f;
    }
    const auto* settings = registry.ctx().find<UICanvas::UINavigationSettings>();
    if (settings == nullptr || !settings->enabled || !active) {
        // Off, or the keyboard is not this game's right now: nothing, and nothing left over from a frame that was.
        if (auto* waiting = registry.ctx().find<UICanvas::UINavInput>()) *waiting = UICanvas::UINavInput{};
        if (auto* held = registry.ctx().find<UICanvas::UINavHeld>()) *held = UICanvas::UINavHeld{};
        return;
    }

    // The first frame it is on registers the six actions. They are looked at from the NEXT Input::Update on (an action observed for the first time has no edge), so a key
    // already held when navigation is turned on does not press anything.
    Input::EnsureNavigationBindings();

    UICanvas::UINavInput input;
    input.up = Input::WasPressed(NavAction::Up);
    input.down = Input::WasPressed(NavAction::Down);
    input.left = Input::WasPressed(NavAction::Left);
    input.right = Input::WasPressed(NavAction::Right);
    input.accept = Input::WasPressed(NavAction::Accept);
    input.cancel = Input::WasPressed(NavAction::Cancel);

    // The stick's push and the auto-repeat, only for a game that asked for either.
    if (settings->leftStick || settings->repeatDelay > 0.0f) {
        UICanvas::UINavHeld* held = registry.ctx().find<UICanvas::UINavHeld>();
        if (held == nullptr) held = &registry.ctx().emplace<UICanvas::UINavHeld>();
        UICanvas::UINavLevels keys;
        keys.up = Input::IsDown(NavAction::Up);
        keys.down = Input::IsDown(NavAction::Down);
        keys.left = Input::IsDown(NavAction::Left);
        keys.right = Input::IsDown(NavAction::Right);
        // Any pad: the one whose left stick is pushed farthest.
        glm::vec2 stick(0.0f);
        for (int slot = 0; slot < Pad::kMaxPads; ++slot) {
            const glm::vec2 here(Input::PadAxisValue(slot, Pad::LeftX), Input::PadAxisValue(slot, Pad::LeftY));
            if (std::max(std::fabs(here.x), std::fabs(here.y)) > std::max(std::fabs(stick.x), std::fabs(stick.y))) stick = here;
        }
        UICanvas::ApplyHeldNavigation(*held, *settings, keys, stick, seconds, input);
    } else if (auto* held = registry.ctx().find<UICanvas::UINavHeld>()) {
        *held = UICanvas::UINavHeld{};
    }

    // The pointer is in use when it moved or a button is down. A locked pointer reports a delta that is a camera and not a person pointing at a menu.
    const glm::vec2 delta = Input::MouseDelta();
    input.pointerMoved = Input::EffectiveCursorMode() != CursorMode::Locked &&
                         (delta.x != 0.0f || delta.y != 0.0f || Input::IsMouseButtonDown(MouseButton::Left));
    registry.ctx().insert_or_assign<UICanvas::UINavInput>(std::move(input));
}

void ResetNavigation(entt::registry& registry) {
    if (auto* state = registry.ctx().find<UICanvas::UINavigationState>()) *state = UICanvas::UINavigationState{};
    if (auto* waiting = registry.ctx().find<UICanvas::UINavInput>()) *waiting = UICanvas::UINavInput{};
    if (auto* held = registry.ctx().find<UICanvas::UINavHeld>()) *held = UICanvas::UINavHeld{};
}

bool NavigationCapturesStick(const entt::registry& registry) {
    const auto* settings = registry.ctx().find<UICanvas::UINavigationSettings>();
    return settings != nullptr && settings->leftStick && NavigationCapturesGameInput(registry);
}

bool NavigationCapturesGameInput(const entt::registry& registry) {
    if (!UICanvas::HudVisible(registry)) return false;   // the ring of a hidden HUD is not there to hold the game's keys
    const auto* settings = registry.ctx().find<UICanvas::UINavigationSettings>();
    const auto* state = registry.ctx().find<UICanvas::UINavigationState>();
    return settings != nullptr && state != nullptr && settings->enabled && settings->captureGameInput && state->ringVisible && state->focused != entt::null &&
           registry.valid(state->focused);
}

std::vector<int> UpdateFingers(entt::registry& registry, const UIRect& gameRect, const UICanvas::StackedLayout& stacked, std::span<const Contact> contacts,
                               const std::function<bool(const Contact&)>& skip) {
    const auto* settings = registry.ctx().find<UICanvas::UIMultiTouchSettings>();
    const glm::vec2 size = gameRect.size();
    if (settings == nullptr || !settings->enabled || !UICanvas::HudVisible(registry) || size.x < 1.0f || size.y < 1.0f) {
        registry.ctx().erase<UIFingers>();
        return {};
    }
    UIFingers& fingers = registry.ctx().emplace<UIFingers>();

    for (UIFinger& finger : fingers.held) {
        if (!finger.down) continue;   // lifted, and Update has not heard yet
        const auto found = std::find_if(contacts.begin(), contacts.end(), [&finger](const Contact& c) { return c.id == finger.contact; });
        // A Began under an id already held is another finger: this one has lifted.
        const bool mine = found != contacts.end() && found->phase != ContactPhase::Began;
        if (mine) finger.position = found->position;
        finger.down = mine && found->phase == ContactPhase::Moved;
    }

    // Whether this widget can take a finger: live, and held by nothing (the pointer's press shows on the widget, another finger's is in the list).
    const auto takes = [&](entt::entity entity, int kind) {
        for (const UIFinger& finger : fingers.held) {
            if (finger.element == entity && finger.kind == kind) return false;
        }
        if (kind == kButtonType) {
            const auto& button = registry.get<UIButtonComponent>(entity);
            return button.enabled && !button.pressed;
        }
        if (kind == kToggleType) {
            const auto& toggle = registry.get<UIToggleComponent>(entity);
            return toggle.enabled && !toggle.pressed;
        }
        if (kind == kSliderType) {
            const auto& slider = registry.get<UISliderComponent>(entity);
            return slider.enabled && !slider.dragging;
        }
        return false;
    };

    std::vector<int> claimed;
    const float scale = UICanvas::ScaleOf(registry, gameRect);
    for (const Contact& contact : contacts) {
        if (contact.phase != ContactPhase::Began || (skip && skip(contact))) continue;
        UICanvas::UIPointer at;
        at.position = contact.position;
        at.active = true;
        const Topmost topmost = topmostUnderPointer(registry, gameRect, scale, stacked, at);
        if (!topmost.any) continue;
        if (topmost.blocksGame) claimed.push_back(contact.id);
        const int kind = topmost.where.type;
        if (takes(topmost.entity, kind)) fingers.held.push_back(UIFinger{contact.id, topmost.entity, kind, contact.position, true, false});
    }
    return claimed;
}

bool PointerOwnerNeeded(const entt::registry& registry) {
    // A hidden HUD owns nothing. This answer is the one that matters most: UISystem::ResolvePointerOwner lays nothing out and ResolvePointerOwner takes its early
    // out, so a hidden blocksGame panel or button does not lower ViewportInfo::pointerOverGame, which a tick reads and a recording keeps.
    if (!UICanvas::HudVisible(registry)) return false;
    // Anything that can be the topmost element AND take the game's tap. Shapes, images, stacks and labels never are: a label is a caption and not a lid (Topmost's
    // comment), and the others are not hit-tested at all.
    if (registry.view<const UIButtonComponent>().size() != 0) return true;
    if (registry.view<const UITextFieldComponent>().size() != 0) return true;
    if (registry.view<const UIToggleComponent>().size() != 0) return true;
    if (registry.view<const UISliderComponent>().size() != 0) return true;
    for (auto [entity, panel] : registry.view<const UIPanelComponent>().each()) {
        if (panel.blocksGame) return true;
    }
    return false;
}

bool BlockingElementAbove(const entt::registry& registry, const UIRect& gameRect, float scale, const UICanvas::StackedLayout& stacked, const glm::vec2& point,
                          int32_t layer, int32_t z) {
    if (!UICanvas::HudVisible(registry)) return false;
    UICanvas::UIPointer pointer;
    pointer.position = point;
    pointer.active = true;
    const Topmost topmost = topmostUnderPointer(registry, gameRect, scale, stacked, pointer);
    return topmost.any && topmost.blocksGame && (topmost.where.layer > layer || (topmost.where.layer == layer && topmost.where.z > z));
}

void ResolvePointerOwner(entt::registry& registry, const UIRect& gameRect,
                         const UICanvas::UIPointer& pointer,
                         const UICanvas::StackedLayout& stacked) {
    auto* found = registry.ctx().find<UIPointerOwnership>();
    UIPointerOwnership& owner = found != nullptr ? *found : registry.ctx().emplace<UIPointerOwnership>();

    // Our own memory of the last call, never the caller's `wasDown`: a replay, a pause and a frame that never called this would each make that one wrong.
    const bool wasDown = owner.lastDown;
    owner.lastDown = pointer.down;

    owner.pointerOverUI = false;
    owner.owned = false;
    owner.topmost = entt::null;

    // Nothing here can own the pointer: clear what a scene that had something left behind, and stop. The caller has not computed a layout either.
    if (!PointerOwnerNeeded(registry)) {
        owner.pressedOnUI = false;
        owner.pressPending = false;
        return;
    }

    // The same rule as Update's: a rectangle with no area is no screen.
    Topmost topmost;
    const glm::vec2 screenSize = gameRect.size();
    if (screenSize.x >= 1.0f && screenSize.y >= 1.0f) {
        topmost = topmostUnderPointer(registry, gameRect, UICanvas::ScaleOf(registry, gameRect), stacked, pointer);
    }

    const bool blocks = topmost.any && topmost.blocksGame;
    owner.pointerOverUI = blocks;
    owner.topmost = topmost.any ? topmost.entity : entt::null;

    const bool pressEdge = pointer.down && !wasDown;
    if (pressEdge) {
        owner.pressedOnUI = blocks;
        // Held for the tick that reads this press (BeginTickClicks), whichever frame that is.
        if (blocks) owner.pressPending = true;
    } else if (!pointer.down && !wasDown) {
        owner.pressedOnUI = false;
    }

    owner.owned = (pointer.down || wasDown) ? owner.pressedOnUI : blocks;

    // THE FOLD. What a tick reads is ViewportInfo::pointerOverGame, which BuildUI of the frame before published as true, and which a replay overwrites from the
    // recording. Only ever lowered: this never makes a pointer the game's that the window said was not.
    if (owner.owned) {
        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;
    }
}

namespace {

// Writes the radio rule over every toggle in the registry: `chosen` is the toggle the player (or a game) just set to `value`. Returns whether any value changed; the
// toggles that did are latched when `markChanged`.
bool applyToggleValue(entt::registry& registry, entt::entity chosen, bool wantChecked, bool markChanged) {
    auto view = registry.view<UIToggleComponent>();
    std::vector<entt::entity> members;
    std::vector<UICanvas::UIRadioEntry> entries;
    size_t index = 0;
    bool found = false;
    for (const entt::entity entity : view) {
        if (entity == chosen) {
            index = members.size();
            found = true;
        }
        const auto& toggle = view.get<UIToggleComponent>(entity);
        members.push_back(entity);
        entries.push_back(UICanvas::UIRadioEntry{toggle.group, toggle.checked});
    }
    if (!found) return false;

    bool changed = false;
    if (entries[index].group > 0 && !wantChecked) {
        // Unchecking a radio is the caller's to ask and ResolveRadio's rule does not cover it (the player cannot): it just unchecks.
        if (!entries[index].checked) return false;
        entries[index].checked = false;
        changed = true;
    } else if (entries[index].checked != wantChecked || entries[index].group > 0) {
        if (entries[index].group <= 0) {
            entries[index].checked = wantChecked;
            changed = true;
        } else {
            changed = UICanvas::ResolveRadio(entries, index);
        }
    }
    if (!changed) return false;

    for (size_t i = 0; i < members.size(); ++i) {
        auto& toggle = view.get<UIToggleComponent>(members[i]);
        if (toggle.checked == entries[i].checked) continue;
        toggle.checked = entries[i].checked;
        if (markChanged) toggle.changedPending = true;
    }
    return true;
}

} // namespace

bool ActivateToggle(entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return false;
    const auto* toggle = registry.try_get<UIToggleComponent>(entity);
    if (toggle == nullptr || !toggle->enabled) return false;
    // A checkbox flips; a radio is chosen (which is checking it, and nothing when it is already the one).
    const bool wantChecked = toggle->group > 0 ? true : !toggle->checked;
    return applyToggleValue(registry, entity, wantChecked, true);
}

bool SetToggleChecked(entt::registry& registry, entt::entity entity, bool checked, bool markChanged) {
    if (entity == entt::null || !registry.valid(entity) || !registry.all_of<UIToggleComponent>(entity)) return false;
    return applyToggleValue(registry, entity, checked, markChanged);
}

bool SetSliderValue(entt::registry& registry, entt::entity entity, float value, bool markChanged) {
    if (entity == entt::null || !registry.valid(entity)) return false;
    auto* slider = registry.try_get<UISliderComponent>(entity);
    if (slider == nullptr) return false;
    const float snapped = UICanvas::SnapSliderValue(UICanvas::UISliderRange{slider->minValue, slider->maxValue, slider->step, slider->horizontal}, value);
    if (snapped == slider->value) return false;
    slider->value = snapped;
    if (markChanged) slider->changedPending = true;
    return true;
}

const UIPointerOwnership& PointerOwner(const entt::registry& registry) {
    if (const auto* owner = registry.ctx().find<UIPointerOwnership>()) return *owner;
    static const UIPointerOwnership none;
    return none;
}

void BeginTickClicks(entt::registry& registry) {
    // The mirror of Input::BeginTickInput, and it is here rather than beside
    // that one because a click belongs to an entity and Input deliberately
    // knows nothing about the registry.
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        button.clickedThisTick = button.clickPending;
        button.clickPending = false;
    }

    // A field's Enter is the same kind of thing as a button's click and gets the same latch.
    for (auto [entity, field] : registry.view<UITextFieldComponent>().each()) {
        field.submittedThisTick = field.submitPending;
        field.submitPending = false;
    }

    // A toggle's and a slider's change are too (S14): the frame that moved the value holds the news until a tick takes it, and exactly one tick hears it.
    for (auto [entity, toggle] : registry.view<UIToggleComponent>().each()) {
        toggle.changedThisTick = toggle.changedPending;
        toggle.changedPending = false;
    }
    for (auto [entity, slider] : registry.view<UISliderComponent>().each()) {
        slider.changedThisTick = slider.changedPending;
        slider.changedPending = false;
    }

    // A press the UI took (ResolvePointerOwner) that no tick has read yet is read by THIS one: the tick is told the pointer is not the game's, even if the press
    // and its release both fit between two ticks and the frame's own answer is the game's by now. The LATCH is spent once, but the bit it lowers is the frame's one
    // ViewportInfo and nothing puts it back before the next frame's pass publishes its own answer: the rest of THIS frame's ticks read false as well, which is right (the
    // release that ended the press is the UI's too, and a game must not be handed it as a tap on the world), and the tick after it, in the next frame, reads that frame's
    // answer. Through ViewportInfo, which a recording keeps for every tick, so a replay's tick has the same bit from the file.
    if (auto* owner = registry.ctx().find<UIPointerOwnership>(); owner != nullptr && owner->pressPending) {
        owner->pressPending = false;
        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;
    }
}

uint64_t ClickKeyOf(const entt::registry& registry, entt::entity entity) {
    // The id when there is one. In a registry that is not in use, or for an entity a game
    // made by hand, there is none and the key is the index with its flag.
    if (const uint64_t id = EntityIds::Of(registry, entity); id != EntityIds::kNone) return id;
    return kIndexKeyFlag | static_cast<uint64_t>(entt::to_entity(entity));
}

std::vector<uint64_t> ClicksThisTick(const entt::registry& registry) {
    std::vector<uint64_t> clicked;
    for (auto [entity, button] : registry.view<const UIButtonComponent>().each()) {
        if (button.clickedThisTick) clicked.push_back(ClickKeyOf(registry, entity));
    }

    // Sorted, because EnTT's iteration order comes from how components were
    // added rather than from the state - so two runs holding the same clicks
    // could write them in different orders and a byte comparison of two
    // recordings would call that a difference. The same argument StateHash
    // makes about being order-independent, made here by fixing the order.
    //
    // By KEY, not by handle: the handle carries a recycle count that is
    // bookkeeping, and the key is what survives a reload - the id where the
    // button has one, which does not depend on the slot it landed in, and the
    // index where it has not, which does (see the header).
    std::sort(clicked.begin(), clicked.end());
    return clicked;
}

void BeginReplayedTickClicks(entt::registry& registry, const std::vector<uint64_t>& clicked) {
    // Every button assigned, not only the ones in the list. Leaving the rest
    // alone would let a live click through beside the recorded ones, so the
    // replay would be of something else.
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        const uint64_t key = ClickKeyOf(registry, entity);
        button.clickedThisTick =
            std::find(clicked.begin(), clicked.end(), key) != clicked.end();

        // The pending latch is emptied too. A replayed tick must not leave a
        // real click queued for the tick after it.
        button.clickPending = false;
    }

    // A submit is not in the recording: typed text is not part of a tick's input (TickInput
    // has no text), so what the person watching the replay types would otherwise decide
    // whether a script heard Enter. A replayed tick hears none, and leaves none queued. Making
    // a submit replayable means recording what was typed, which is the UI work's problem.
    for (auto [entity, field] : registry.view<UITextFieldComponent>().each()) {
        field.submittedThisTick = false;
        field.submitPending = false;
    }
}

std::vector<Input::UiValue> ValuesThisTick(const entt::registry& registry) {
    std::vector<Input::UiValue> toggles;
    for (auto [entity, toggle] : registry.view<const UIToggleComponent>().each()) {
        Input::UiValue value;
        value.key = ClickKeyOf(registry, entity);
        value.bits = toggle.checked ? 1u : 0u;
        value.changed = toggle.changedThisTick;
        value.slider = false;
        toggles.push_back(value);
    }
    std::vector<Input::UiValue> sliders;
    for (auto [entity, slider] : registry.view<const UISliderComponent>().each()) {
        Input::UiValue value;
        value.key = ClickKeyOf(registry, entity);
        std::memcpy(&value.bits, &slider.value, sizeof(value.bits));
        value.changed = slider.changedThisTick;
        value.slider = true;
        sliders.push_back(value);
    }

    // Canonical order, by KEY, for the reason ClicksThisTick sorts: EnTT iterates in the order components were added, which two runs holding the same state do not share, and a
    // byte comparison of two recordings would call that a difference. Toggles first, then sliders.
    const auto byKey = [](const Input::UiValue& a, const Input::UiValue& b) { return a.key < b.key; };
    std::sort(toggles.begin(), toggles.end(), byKey);
    std::sort(sliders.begin(), sliders.end(), byKey);
    toggles.insert(toggles.end(), sliders.begin(), sliders.end());
    return toggles;
}

void BeginReplayedTickValues(entt::registry& registry, const std::vector<Input::UiValue>& values) {
    // Every widget assigned, not only the ones in the list, as BeginReplayedTickClicks does for buttons: a widget the file does not name hears no change, and nothing a live
    // pointer queued reaches the tick after.
    for (auto [entity, toggle] : registry.view<UIToggleComponent>().each()) {
        const uint64_t key = ClickKeyOf(registry, entity);
        toggle.changedThisTick = false;
        toggle.changedPending = false;
        for (const Input::UiValue& value : values) {
            if (value.slider || value.key != key) continue;
            // The file's account of the group, as it is: not resolved again (UICanvas::ResolveRadio), which would let the live state of another toggle decide.
            toggle.checked = value.bits != 0u;
            toggle.changedThisTick = value.changed;
            break;
        }
    }
    for (auto [entity, slider] : registry.view<UISliderComponent>().each()) {
        const uint64_t key = ClickKeyOf(registry, entity);
        slider.changedThisTick = false;
        slider.changedPending = false;
        for (const Input::UiValue& value : values) {
            if (!value.slider || value.key != key) continue;
            // The exact bits: not clamped to the range and not snapped to the step, which would make a replay of one machine's float another's.
            std::memcpy(&slider.value, &value.bits, sizeof(slider.value));
            slider.changedThisTick = value.changed;
            break;
        }
    }
}

void EmitValueChangedEvents(entt::registry& registry) {
    // In the canonical order of ValuesThisTick: the toggles by key, then the sliders by key. The queue sorts what it DELIVERS by a total key, so below its cap the order of
    // emission is nobody's to see; AT the cap (EventQueue::kMaxPerTick) the rest of a tick's events are dropped in emission order, and EnTT's order is how the world was built
    // (the order components were added), which two runs holding the same state do not share. Sorted here, the events a full queue keeps are a function of the state.
    struct Changed {
        bool slider;
        uint64_t key;
        EventQueue::Event event;
    };
    std::vector<Changed> changed;
    for (auto [entity, toggle] : registry.view<const UIToggleComponent>().each()) {
        if (!toggle.changedThisTick) continue;
        Changed one{false, ClickKeyOf(registry, entity), {}};
        one.event.kind = EventQueue::kUiValueChanged;
        one.event.source = EntityIds::Of(registry, entity);
        one.event.value[0] = toggle.checked ? 1.0f : 0.0f;
        one.event.value[1] = 0.0f;
        changed.push_back(one);
    }
    for (auto [entity, slider] : registry.view<const UISliderComponent>().each()) {
        if (!slider.changedThisTick) continue;
        Changed one{true, ClickKeyOf(registry, entity), {}};
        one.event.kind = EventQueue::kUiValueChanged;
        one.event.source = EntityIds::Of(registry, entity);
        one.event.value[0] = slider.value;
        one.event.value[1] = 1.0f;
        changed.push_back(one);
    }
    std::sort(changed.begin(), changed.end(), [](const Changed& a, const Changed& b) {
        if (a.slider != b.slider) return !a.slider;
        return a.key < b.key;
    });
    for (const Changed& one : changed) EventQueue::Emit(registry, one.event);
}

void DiscardPendingClicks(entt::registry& registry) {
    // Clicks made while nothing is ticking - in the editor, on a pause menu
    // that stops the sim, during a scrub. A latch is only correct while
    // something is coming to empty it, and while no tick is running nothing is,
    // so these would otherwise all arrive together on the first tick after
    // Play. `clickedThisTick` is left alone: it belongs to a tick that has
    // already begun and may still be being read.
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        button.clickPending = false;
    }
    // And an Enter pressed in the same stretch, for the same reason.
    for (auto [entity, field] : registry.view<UITextFieldComponent>().each()) {
        field.submitPending = false;
    }
    // And a value moved in the same stretch, which would otherwise be heard by the first tick after Play as a change the player made before it began.
    for (auto [entity, toggle] : registry.view<UIToggleComponent>().each()) {
        toggle.changedPending = false;
    }
    for (auto [entity, slider] : registry.view<UISliderComponent>().each()) {
        slider.changedPending = false;
    }
    // And a press the UI took: no tick is coming to be told about it, and it must not fold the first tick after Play.
    if (auto* owner = registry.ctx().find<UIPointerOwnership>()) owner->pressPending = false;
}

} // namespace UIInput

} // namespace Supersonic
