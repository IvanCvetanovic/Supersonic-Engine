#include "core/Formations.hpp"

#include <algorithm>
#include <cmath>
#include <functional>

#include "core/DetMath.hpp"

namespace Supersonic {

namespace {

constexpr float kPi = 3.14159265358979323846f;

bool finite(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }

// The smallest number of files that squares to hold `count`.
uint32_t squareSide(uint32_t count) {
    uint32_t side = 1;
    while (static_cast<uint64_t>(side) * side < count) ++side;
    return side;
}

// Ranks of at most `inRank(r)` units, each centred on the middle of the shape, `spacing` apart behind the front; then centred on the mean.
std::vector<FormationSlot> ranks(uint32_t count, float spacing, const std::function<uint32_t(uint32_t)>& inRank) {
    std::vector<FormationSlot> slots;
    slots.reserve(count);
    for (uint32_t rank = 0; slots.size() < count; ++rank) {
        const uint32_t held = std::min(std::max(1u, inRank(rank)), count - static_cast<uint32_t>(slots.size()));
        for (uint32_t file = 0; file < held; ++file) {
            const float across = (static_cast<float>(file) - 0.5f * static_cast<float>(held - 1u)) * spacing;
            slots.push_back({glm::vec2(across, -static_cast<float>(rank) * spacing), rank});
        }
    }
    glm::vec2 mean(0.0f);
    for (const FormationSlot& slot : slots) mean += slot.offset;
    mean /= static_cast<float>(count);
    for (FormationSlot& slot : slots) slot.offset -= mean;
    return slots;
}

std::vector<FormationSlot> ring(uint32_t count, float spacing) {
    std::vector<FormationSlot> slots(count);
    if (count < 2u) return slots;
    const float radius = spacing / (2.0f * DetMath::sin(kPi / static_cast<float>(count)));
    for (uint32_t i = 0; i < count; ++i) {
        float s = 0.0f;
        float c = 1.0f;
        DetMath::sincos(2.0f * kPi * static_cast<float>(i) / static_cast<float>(count), s, c);
        slots[i].offset = glm::vec2(radius * s, radius * c);
    }
    return slots;
}

std::vector<FormationSlot> custom(const std::vector<glm::vec2>& offsets, uint32_t count) {
    std::vector<FormationSlot> slots;
    if (offsets.size() < count) return slots;
    for (uint32_t i = 0; i < count; ++i) {
        if (!finite(offsets[i])) return {};
        slots.push_back({offsets[i], 0u});
    }
    // A rank is the units as far forward as one another; front first.
    std::vector<float> depths;
    for (const FormationSlot& slot : slots) depths.push_back(slot.offset.y);
    std::sort(depths.begin(), depths.end(), [](float a, float b) { return a > b; });
    depths.erase(std::unique(depths.begin(), depths.end()), depths.end());
    for (FormationSlot& slot : slots) {
        slot.rank = static_cast<uint32_t>(std::lower_bound(depths.begin(), depths.end(), slot.offset.y, [](float a, float b) { return a > b; }) - depths.begin());
    }
    return slots;
}

} // namespace

std::vector<FormationSlot> FormationSlots(const FormationTemplate& shape, uint32_t count) {
    if (count == 0u) return {};
    if (shape.shape == FormationShape::Custom) return custom(shape.offsets, count);
    if (!(shape.spacing > 0.0f) || !std::isfinite(shape.spacing)) return {};
    switch (shape.shape) {
    case FormationShape::Line: return ranks(count, shape.spacing, [&](uint32_t) { return shape.columns != 0u ? shape.columns : count; });
    case FormationShape::Column: return ranks(count, shape.spacing, [&](uint32_t) { return shape.columns != 0u ? shape.columns : 1u; });
    case FormationShape::Box: {
        const uint32_t side = shape.columns != 0u ? shape.columns : squareSide(count);
        return ranks(count, shape.spacing, [side](uint32_t) { return side; });
    }
    case FormationShape::Wedge: return ranks(count, shape.spacing, [](uint32_t rank) { return rank + 1u; });
    case FormationShape::Circle: return ring(count, shape.spacing);
    case FormationShape::Custom: break;
    }
    return {};
}

glm::vec2 FormationSlotPosition(NavBounds::Plane plane, const glm::vec2& leader, const glm::vec2& heading, const glm::vec2& offset) {
    // Seen from above, XZ is left-handed in (x, z) and XY is not, so right is the other perpendicular.
    const glm::vec2 right = plane == NavBounds::Plane::XY ? glm::vec2(heading.y, -heading.x) : glm::vec2(-heading.y, heading.x);
    return leader + right * offset.x + heading * offset.y;
}

} // namespace Supersonic
