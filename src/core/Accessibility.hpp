#pragma once

// ACCESSIBILITY SETTINGS (HU10): what a player chose so that a game can be read, followed and played. They live in the registry's context, beside UIScaleSettings,
// and a game's options menu writes them (PlayerSettings keeps them, core/PlayerSettings.hpp).
//
// PRESENTATION ONLY: nothing here is saved in a scene, hashed, recorded or read by a tick. The one option that changes what a tick sees, hold-to-toggle, is not
// here: it is Input's (Input::SetToggleActions), applied to the levels before they are recorded. Every default is what the engine did before: a registry with none
// in its context is a game that chose nothing.

#include <cstdint>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

// A colour-vision deficiency to make up for. STORED ONLY: the composite filter that reads it is not written yet (card HU10).
enum class ColourVision : uint8_t { None, Protanopia, Deuteranopia, Tritanopia };

struct AccessibilitySettings {
    float textScale{1.0f};        // every HUD text size, on top of UIScaleSettings::userScale; boxes and wrap widths keep their authored size
    bool reduceMotion{false};     // the camera's shake, view bob and field-of-view kick are not drawn (the trauma and the aim are untouched)
    float flashLimit{1.0f};       // the most of its authored brightness an effect's light pulse is drawn at, 0 to 1
    bool highContrast{false};     // stored for the composite filter
    ColourVision colourVision{ColourVision::None};   // stored for the composite filter
    bool captions{false};         // the captions of the sounds that are playing (core/Captions.hpp)
    float captionSize{28.0f};     // units at the reference height, before textScale
    float captionBacking{0.6f};   // the opacity of the box behind a caption; 0 draws none
};

namespace Accessibility {

constexpr float kMinTextScale = 0.5f;
constexpr float kMaxTextScale = 3.0f;
constexpr float kMinCaptionSize = 12.0f;
constexpr float kMaxCaptionSize = 96.0f;

// The registry's settings with every number held in its range (a number that is not finite is the default), or the defaults for a registry with none.
AccessibilitySettings Of(const entt::registry& registry);
float TextScale(const entt::registry& registry);
bool ReduceMotion(const entt::registry& registry);
float FlashLimit(const entt::registry& registry);

// THE COLOUR FILTER'S MATRIX, in linear RGB, for a composite shader that is not written yet: with `daltonise` false, what a viewer with `mode` would see (Machado,
// Oliveira and Fernandes 2009, severity 1); with true, the picture shifted so that what that viewer would lose moves into the channels they keep (the usual error
// redistribution: rgb + shift * (rgb - seen)). None is the identity, and every matrix keeps white white.
glm::mat3 ColourFilterMatrix(ColourVision mode, bool daltonise);

} // namespace Accessibility

} // namespace Supersonic
