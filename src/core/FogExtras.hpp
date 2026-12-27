#pragma once

#include <entt/entity/fwd.hpp>

namespace Supersonic {

// What a unit the fog of war hides takes with it, besides what FogHider always hides (its mesh, its sprite, its decal and its picking, core/VisionPresentation.hpp).
// Each is off until a game sets it on its FogHider: with none set, a frame is what it always was. Presentation: in no hash and no file.
struct FogExtras {
    bool particles{false};   // its particle emitters, and those of effects that follow it or belong to it (core/EffectsWorld.hpp)
    bool beams{false};       // its beams and tracers, the same way
    bool lights{false};      // its point and spot lights and its 2D lights, the same way
    bool worldUi{false};     // its world-space HUD shapes and texts, its selection ring and its health bar (core/SelectionDraw.hpp)
};

// Whether the last FogHider::Apply was asked to hide `part` with the units it hid.
bool FogAsks(const entt::registry& registry, bool FogExtras::*part);

// FogAsks and FogHides together: `entity`, or an ancestor of it, is a unit the fog hides and `part` is one of the things it takes with it.
bool FogHidesPart(const entt::registry& registry, entt::entity entity, bool FogExtras::*part);

} // namespace Supersonic
