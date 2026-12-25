#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/EntityIds.hpp"
#include "core/NavAgentSystem.hpp"

// FORMATIONS (card HS7): a group of units keeps places in a shape that turns with the way the group goes. A value the game owns (FormationStore);
// it moves a virtual leader and tells each member's movement agent (core/NavAgentSystem.hpp) where its place is. It owns no unit and adds no
// component: a game calls Update from its layer's OnFixedUpdate (the `layers` step of the tick), BEFORE NavAgentSystem::Update, with the same
// NavAgentWorld.
//
// DETERMINISTIC: + - * / sqrt and core/DetMath, groups in the order of their ids, members in the order of their stable ids, every sort a total order.
namespace Supersonic {

// ---- the shapes --------------------------------------------------------------------------------------------------------------------------

enum class FormationShape : uint8_t { Line = 0, Column, Wedge, Box, Circle, Custom };

struct FormationTemplate {
    FormationShape shape{FormationShape::Line};
    float spacing{1.5f};                 // metres between neighbours (not read by Custom)
    uint32_t columns{0};                 // Line, Column and Box: units across a rank; 0 is all of them, one and the smallest square that holds them
    std::vector<glm::vec2> offsets{};    // Custom: (right, forward) of the leader, in the order of the slots
};

// One place in a shape: right of and ahead of the leader, and which row from the front it is in (large groups are filled a row at a time).
struct FormationSlot {
    glm::vec2 offset{0.0f};
    uint32_t rank{0};
};

// The `count` slots of a shape, in template order (front first, left to right; a circle clockwise from the front; Custom as written). The engine's
// shapes are centred on their mean, so the leader is the middle of the group; a Custom one is not. Empty for a count of 0, a spacing that is not a
// positive finite number, or a Custom template with fewer offsets than `count` or one that is not finite.
std::vector<FormationSlot> FormationSlots(const FormationTemplate& shape, uint32_t count);

// Where a slot is in the plane: `heading` (a unit vector) is the way the leader faces, and `offset.x` is to its right as a viewer above sees it
// (from +Y on XZ, from +Z on XY).
glm::vec2 FormationSlotPosition(NavBounds::Plane plane, const glm::vec2& leader, const glm::vec2& heading, const glm::vec2& offset);

} // namespace Supersonic
