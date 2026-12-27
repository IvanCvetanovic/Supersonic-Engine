#pragma once

#include <array>
#include <functional>
#include <span>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/UICanvas.hpp"
#include "core/WorldShapes.hpp"

namespace Supersonic {

// The pictures a selection needs (card HS11): rings under units, a line to where one was sent, and the drag rectangle. The colours
// and sizes are the game's.
//
// The world ones are WorldShapes lines: immediate, emitted every frame from a layer's OnUpdate, where a unit's matrix is the pose
// the frame draws. The HUD marquee is four UIShapeComponent lines the game puts on four entities of its own: nothing here creates
// an entity. Make those four at the same point on every peer and every replay (authored in the scene, or in OnAttach), never at the
// first drag: every entity is in the state hash, so one a peer makes later, or never (a headless one), is a hash of its own. Writing
// the shapes into them changes no hash.

struct SelectionRingStyle {
    glm::vec4 color{0.2f, 1.0f, 0.3f, 1.0f};
    float radius{1.0f};   // world units, when no radiusOf is given
    float lift{0.05f};    // along `up`, so the ring is not inside the ground it lies on
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    int segments{32};
    WorldShapePass pass{WorldShapePass::DepthTested};
};

struct OrderLineStyle {
    glm::vec4 color{0.2f, 1.0f, 0.3f, 1.0f};
    float lift{0.05f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    float markerRadius{0.35f};   // the ring at the destination; 0 draws none
    int segments{16};
    WorldShapePass pass{WorldShapePass::DepthTested};
};

struct MarqueeStyle {
    glm::vec4 color{0.4f, 1.0f, 0.5f, 1.0f};
    float thickness{2.0f};   // screen pixels, whatever the HUD scale
};

// A health bar over a unit (card HS20). Sizes are in authored units, at the HUD's reference height, like a UI element's.
struct HealthBarStyle {
    glm::vec2 size{64.0f, 7.0f};
    glm::vec2 offset{0.0f, 0.0f};   // from the point of the screen where the world point is seen; +y down
    glm::vec4 fillColor{0.25f, 0.9f, 0.3f, 1.0f};
    glm::vec4 trackColor{0.0f, 0.0f, 0.0f, 0.65f};
    float border{1.0f};             // track left around the fill
};

namespace SelectionDraw {

// A ring under each of `entities` (the dead, the switched off and those with no transform are skipped, and a unit the fog of war hides
// when the game asks that of its FogHider, core/FogExtras.hpp), of `radiusOf(entity)` or style.radius; a radius that is not above 0 draws none.
void Rings(WorldShapes& shapes, const entt::registry& registry, std::span<const entt::entity> entities,
           const SelectionRingStyle& style = SelectionRingStyle{}, const std::function<float(entt::entity)>& radiusOf = {});

// A line through `path` (a unit's position, then where it was sent and any waypoints after), with a ring at the last point. Fewer
// than two points draw nothing.
void OrderLine(WorldShapes& shapes, std::span<const glm::vec3> path, const OrderLineStyle& style = OrderLineStyle{});

// The screen rectangle between the two corners (clipped to the view) drawn as four overlay lines in the world, just in front of the
// camera, so it shows over everything without a HUD.
void Marquee(WorldShapes& shapes, const CameraComponent& camera, const UIRect& view, const glm::vec2& cornerA, const glm::vec2& cornerB,
             const glm::vec4& color);

// A health bar centred on the point of the screen where `worldPoint` is seen (the HUD's own projection and scale), `fraction` (0 to 1) of it filled from the left: a
// track quad and, over it, the fill, appended to the HUD overlay (core/ScreenOverlay.hpp). Immediate, so a game calls it every frame from a layer's OnUpdate, with its
// own anchor (a point above the unit) and `overlay` from the registry's context (absent in a headless run: then there is nothing to draw on). No entity is made, so
// nothing of it is hashed or saved. False, and nothing added, for a point behind the camera or outside its depth range, a view with no size, a point that is not finite
// or a hidden HUD (UIHudSettings).
bool HealthBar(ScreenOverlay& overlay, const entt::registry& registry, const CameraComponent& camera, const UIRect& view, const glm::vec3& worldPoint,
               float fraction, const HealthBarStyle& style = HealthBarStyle{});
// The same for the bar of `unit`: none (false) when the fog of war hides it and the game asks that of its FogHider (core/FogExtras.hpp).
bool HealthBar(ScreenOverlay& overlay, const entt::registry& registry, const CameraComponent& camera, const UIRect& view, entt::entity unit,
               const glm::vec3& worldPoint, float fraction, const HealthBarStyle& style = HealthBarStyle{});

// The same rectangle as four HUD lines, placed so that they land on those pixels at the HUD's scale, also under a right-to-left HUD.
std::array<UIShapeComponent, 4> MarqueeShapes(const entt::registry& registry, const UIRect& view, const glm::vec2& cornerA,
                                              const glm::vec2& cornerB, const MarqueeStyle& style = MarqueeStyle{});

} // namespace SelectionDraw

} // namespace Supersonic
