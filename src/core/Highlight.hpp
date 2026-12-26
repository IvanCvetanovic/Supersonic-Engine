#pragma once

#include <span>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"

namespace Supersonic {

// Marking units the player has selected or is pointing at, without a shader of its own (card HS20, stage 1). Which units and which colours are the game's; how a
// highlight is drawn, and that it touches nothing a game saved or the simulation reads, is the engine's.
//
// A HIGHLIGHT IS HOW A UNIT IS DRAWN. HighlightComponent is laid over the finished draw record (RenderSystem::BuildRecord), so the material, the surface overrides and
// a sprite's packing stay what the game made them and come back untouched when the highlight ends. No scene, prefab, undo, save or checkpoint holds it, the state hash
// does not read it and a Stop or a load takes it with the entity. A draw with a game's surface shader is not tinted: its numbers are the game's.
//
// A 2D SPRITE'S OWN COLOUR IS CLAMPED TO 1 by the shader (shadeSprite2D), the glow inside it. A highlight can darken a sprite or raise it to white and never past it: it
// does not bloom, and a white texel is not brightened at all. Mark sprites with a tint below 1 in some channel (0.6, 1, 0.6 for a green selection). Only a 2D light's add
// takes the tint past that: each add is clamped to 1, their sum is not.
//
// ON A LIT UNIT WITH AN EMISSIVE MAP the glow is part of the emission, which shader batch W6-1 (HK12) multiplies by the map: from that batch on the glow shows where the map
// is bright only. The tint is in the albedo, which the map does not touch; mark such units with a tint and not a glow alone.
//
// The ring under a unit is SelectionDraw::Rings and the bar over it SelectionDraw::HealthBar; the units come from SelectionSet and SelectionPick.

// The look of one highlight. Neutral by default: the colours are the game's.
struct HighlightStyle {
    // Multiplies the colour the unit is drawn in (a lit surface's albedo, an unlit one's, a sprite's). Above 1 brightens (not a sprite's own colour, above).
    glm::vec3 tint{1.0f, 1.0f, 1.0f};
    // Light added to it, linear: above 1 blooms (never on a sprite, above). A lit surface emits it; an unlit one and a sprite have it in their colour, so the texture multiplies it.
    glm::vec3 glow{0.0f, 0.0f, 0.0f};
    // A pulse of `pulseHz` cycles a second; 0 is steady. At the start of a cycle the effect is whole, half a cycle on `pulseDepth` of it (0 to 1) is gone.
    float pulseHz{0.0f};
    float pulseDepth{0.5f};
    // Also everything parented to the unit (a turret, a barrel).
    bool withChildren{true};
};

struct HighlightGroup {
    std::span<const entt::entity> entities;
    HighlightStyle style;
};

namespace Highlights {

// What `style` puts on a draw at `seconds`: the pulse, and numbers made safe (a tint that is not finite or below 0 is 1, a glow 0, a pulse that is not finite is none).
HighlightComponent At(const HighlightStyle& style, double seconds);

// States the whole highlighted set: the entities of `groups` (and what hangs from them) are highlighted as their group says, every other entity is not. A later group
// wins over an earlier one, so a hover given after a selection shows on a selected unit and the selection comes back when the pointer leaves. An entity that is gone or
// switched off is skipped. One set per registry: a game that has two sources composes them into one call. Calling it again with the same set changes nothing.
// `seconds` is the game's own frame time, for the pulse; call it once a frame (from a layer's OnUpdate).
void Apply(entt::registry& registry, std::span<const HighlightGroup> groups, double seconds);

// Takes every highlight off.
void Clear(entt::registry& registry);

} // namespace Highlights

} // namespace Supersonic
