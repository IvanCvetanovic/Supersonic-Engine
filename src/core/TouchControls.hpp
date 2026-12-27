#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Input.hpp"
#include "core/Json.hpp"
#include "core/TextArg.hpp"
#include "core/UICanvas.hpp"

namespace Supersonic {

// ON-SCREEN CONTROLS (card HU14): a virtual stick and a touch button, as HUD components.
//
// They write NAMED axes and actions through Input::SetVirtualInput, so a script, a binding check and a recording see the same names as a keyboard or a pad: the game
// does not know there is a widget. They run once a frame, after the input was polled and before the ticks. A finger that lands on a widget is the widget's until it
// lifts, and the game, the recording and gestures do not see it (Input's claims). Both widgets are circles, placed by their anchor inside the view less the safe area,
// in the HUD's authored units, and drawn in its layer and z order (UIOrderComponent).
//
// The contact and value below are runtime state: not saved and not hashed. What reaches the simulation is the recorded names.

// What the scene authored for a widget, noted before a drag, a resize or a saved layout first changes it, so TouchControls::ResetLayout can put it back.
struct UIAuthoredPlacement {
    UIAnchor anchor{UIAnchor::BottomLeft};
    glm::vec2 offset{0.0f};
    float radius{0.0f};
    float knobRadius{0.0f};   // a stick's
};

struct UIVirtualStickComponent {
    // What a saved layout calls it.
    std::string name{"stick"};
    // The axes it writes: right and up are positive. Empty writes nothing.
    std::string axisX{"MoveX"};
    std::string axisY{"MoveY"};
    UIAnchor anchor{UIAnchor::BottomLeft};
    glm::vec2 offset{60.0f, 60.0f};   // authored units, inward from the anchored edge
    float radius{140.0f};
    float knobRadius{60.0f};
    // The middle that reads as zero, as a part of the radius; past it the value starts again at 0.
    float deadZone{0.15f};
    glm::vec4 color{1.0f, 1.0f, 1.0f, 0.2f};
    glm::vec4 knobColor{1.0f, 1.0f, 1.0f, 0.5f};
    bool visible{true};

    // Runtime: the finger holding it (-1: none) and what it reads.
    int contact{-1};
    glm::vec2 value{0.0f};
    glm::vec2 grab{0.0f};   // in the edit mode: where the finger took it, from its centre
    std::optional<UIAuthoredPlacement> authored;   // set once something has moved or sized it
};

struct UITouchButtonComponent {
    // What a saved layout calls it.
    std::string name{"button"};
    // The action it holds while a finger is on it. Empty holds nothing.
    std::string action{"Jump"};
    std::string label;
    // As UITextComponent::textKey and args (HU4), for the caption: `label` is what draws when the key is empty.
    std::string textKey;
    std::vector<TextArg> args;
    UIAnchor anchor{UIAnchor::BottomRight};
    glm::vec2 offset{60.0f, 60.0f};
    float radius{80.0f};
    float fontSize{36.0f};
    std::string font;   // core/UIFonts.hpp; empty is the default font
    glm::vec4 color{1.0f, 1.0f, 1.0f, 0.25f};
    glm::vec4 pressedColor{1.0f, 1.0f, 1.0f, 0.55f};
    glm::vec4 textColor{1.0f, 1.0f, 1.0f, 1.0f};
    // A buzz of this many seconds (Input::Vibrate) when a finger takes it; 0 is none.
    float haptic{0.0f};
    bool visible{true};
    // A disabled button still covers: it takes the finger that lands on it and does nothing with it.
    bool enabled{true};

    // Runtime: the finger holding it (-1: none).
    int contact{-1};
    glm::vec2 grab{0.0f};   // in the edit mode: where the finger took it, from its centre
    std::optional<UIAuthoredPlacement> authored;   // set once something has moved or sized it
};

namespace TouchControls {

// One widget as it is shown.
struct Placed {
    entt::entity entity{entt::null};
    bool stick{false};
    int32_t layer{0};
    int32_t z{0};
    glm::vec2 centre{0.0f};
    float radius{0.0f};   // pixels
};

// What the frame's work last used, kept in the registry context so the drawing places the widgets where a finger finds them.
struct TouchState {
    glm::vec4 safeInsets{0.0f};
    bool editing{false};
    bool resize{false};
    // In the edit mode: the widget a finger took last, and the second finger that is resizing it (-1: none) with the distance and size it started at.
    entt::entity selected{entt::null};
    int pinch{-1};
    float pinchDistance{0.0f};
    float pinchRadius{0.0f};
};

// A game's layout screen sets `editing` in the registry context: a widget then follows the finger that took it, stays inside the safe area, and writes no input.
// Switching it either way lets every finger go. With `resize` too, a second finger that lands where no free widget and no blocking HUD element is, while a widget is
// held, pinches that widget bigger or smaller, and the selected widget is ringed. A mouse has one pointer: a screen offers it buttons that call Resize on Selected.
struct TouchControlSettings {
    bool editing{false};
    bool resize{false};
};

// Where a player put one widget: what a saved layout holds. A widget is found by its kind and name; widgets of one name are told apart by their order (nth 0, 1, ...),
// so give them distinct names for a layout to survive edits of the scene.
struct ControlPlacement {
    bool stick{false};
    std::string name;
    uint32_t nth{0};
    UIAnchor anchor{UIAnchor::BottomLeft};
    glm::vec2 offset{0.0f};
    float radius{0.0f};
    float knob{0.0f};   // a stick's knob radius, only when it was sized (0: as the scene authored it)
    bool operator==(const ControlPlacement&) const = default;
};

// What one frame hands the widgets.
struct TouchFrame {
    UIRect view;                     // the game rectangle, in window pixels
    float scale{1.0f};               // authored units to pixels (UICanvas::ScaleOf)
    glm::vec4 safeInsets{0.0f};      // left, top, right and bottom, in window pixels (platform/SafeArea.hpp)
    std::span<const Contact> contacts;   // Input::DeviceContacts()
    bool pointerOverGame{true};      // ViewportInfo's: false refuses a lone finger (a panel is over the game)
    bool active{true};               // false releases everything: the editor in edit mode, a window that is not focused
    // Is a HUD element that takes the game's tap drawn above (layer, z) at this point? Empty: there is none.
    std::function<bool(const glm::vec2& point, int32_t layer, int32_t z)> blocked;
};

// The view less the safe area.
UIRect Area(const UIRect& view, const glm::vec4& safeInsets);

// Every widget that is shown (visible, active, the HUD shown), bottom first: the order they are drawn in, and the reverse of the order a finger finds them.
std::vector<Placed> Layout(const entt::registry& registry, const UIRect& view, const glm::vec4& safeInsets, float scale);

// What a stick reads with its finger `offset` pixels from its centre, for a radius in pixels: right and up positive, a length of at most 1, the dead zone rescaled.
glm::vec2 StickValue(const glm::vec2& offset, float radius, float deadZone);

// The offset (authored units) that puts a widget of this radius (authored) with its centre at `centre` pixels in `area`: UICanvas::Place's inverse.
glm::vec2 OffsetFor(UIAnchor anchor, const glm::vec2& centre, float radius, const UIRect& area, float scale);

// Every widget with a name, sticks first, each kind by name and then order.
std::vector<ControlPlacement> CurrentLayout(const entt::registry& registry);

// Moves and sizes the widgets a placement names (anchor, offset, radius and a sized stick's knob). Returns how many widgets took one; the rest keep what the scene
// authored.
int ApplyLayout(entt::registry& registry, std::span<const ControlPlacement> layout);

// The least and the most Resize and a pinch give a widget, in authored units.
inline constexpr float kMinRadius = 24.0f;
inline constexpr float kMaxRadius = 400.0f;

// The widget a layout screen is working on: the one a finger took last in the edit mode. entt::null outside it.
entt::entity Selected(const entt::registry& registry);

// Sizes a widget (authored units, held between kMinRadius and kMaxRadius) about its centre: at an edge it grows inward. A stick's knob keeps its share. False for
// an entity that is no widget, or a radius that is not a number.
bool Resize(entt::registry& registry, entt::entity widget, float radius);

// Every widget that was moved or sized (by a drag, Resize or ApplyLayout) goes back to what the scene authored. Returns how many.
int ResetLayout(entt::registry& registry);

// The layout as JSON, for PlayerSettings::SetExtra, and back. A value that is not a layout is nullopt; an entry that does not read (an unknown kind, no name, an
// anchor out of range, an offset that is not two finite numbers, a radius that is negative or not finite) is left out.
Json::Value LayoutToJson(std::span<const ControlPlacement> layout);
std::optional<std::vector<ControlPlacement>> LayoutFromJson(const Json::Value& value);

// The frame's work: release, capture, read the sticks and publish what is held. Call once a frame after Input::Update and before the ticks. A scene with no widget does
// nothing (and leaves a game's own virtual input alone).
void Update(entt::registry& registry, const TouchFrame& frame);

// Update with the engine's input and the view ViewportInfo publishes. `active` is the host's word (in the editor: not in edit mode); the HUD being hidden and a view
// with no area release everything too.
void UpdateFromInput(entt::registry& registry, const glm::vec4& safeInsets, bool active,
                     const std::function<bool(const glm::vec2&, int32_t, int32_t)>& blocked = {});

} // namespace TouchControls

} // namespace Supersonic
