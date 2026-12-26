#include "core/Highlight.hpp"

#include <cmath>
#include <unordered_map>
#include <vector>

#include <glm/gtc/constants.hpp>

#include "core/Activation.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic::Highlights {

namespace {

// A colour channel a draw can take: finite and not below 0, else `neutral`.
float channel(float value, float neutral) { return std::isfinite(value) && value >= 0.0f ? value : neutral; }

// How much of the effect there is at `seconds`: 1 at the start of a cycle, 1 - depth half a cycle on.
float strength(const HighlightStyle& style, double seconds) {
    if (!(std::isfinite(style.pulseHz) && style.pulseHz > 0.0f) || !std::isfinite(seconds)) return 1.0f;
    const float depth = std::isfinite(style.pulseDepth) ? glm::clamp(style.pulseDepth, 0.0f, 1.0f) : 0.0f;
    // The phase in [0, 1) first, so that a clock that has run for hours keeps the precision of one that has not.
    double cycles = seconds * static_cast<double>(style.pulseHz);
    cycles -= std::floor(cycles);
    const float wave = 0.5f - 0.5f * std::cos(static_cast<float>(cycles) * glm::two_pi<float>());
    return 1.0f - depth * wave;
}

} // namespace

HighlightComponent At(const HighlightStyle& style, double seconds) {
    const float amount = strength(style, seconds);
    HighlightComponent out;
    for (int i = 0; i < 3; ++i) {
        out.tint[i] = 1.0f + (channel(style.tint[i], 1.0f) - 1.0f) * amount;
        out.glow[i] = channel(style.glow[i], 0.0f) * amount;
    }
    return out;
}

void Apply(entt::registry& registry, std::span<const HighlightGroup> groups, double seconds) {
    // What the call asks for, in one map: a later group writes over an earlier one.
    std::unordered_map<entt::entity, HighlightComponent> wanted;
    const bool anyOff = Activation::Any(registry);
    std::vector<entt::entity> roots;
    std::vector<entt::entity> all;
    for (const HighlightGroup& group : groups) {
        const HighlightComponent look = At(group.style, seconds);
        roots.clear();
        for (const entt::entity entity : group.entities) {
            if (registry.valid(entity)) roots.push_back(entity);
        }
        if (group.style.withChildren) {
            TransformSystem::CollectSubtrees(registry, roots, all);
        } else {
            all = roots;
        }
        for (const entt::entity entity : all) {
            if (anyOff && !Activation::IsActive(registry, entity)) continue;
            wanted.insert_or_assign(entity, look);
        }
    }

    // What is highlighted and no longer asked for loses it.
    std::vector<entt::entity> gone;
    for (const entt::entity entity : registry.view<HighlightComponent>()) {
        if (!wanted.contains(entity)) gone.push_back(entity);
    }
    for (const entt::entity entity : gone) registry.remove<HighlightComponent>(entity);
    for (const auto& [entity, look] : wanted) registry.emplace_or_replace<HighlightComponent>(entity, look);
}

void Clear(entt::registry& registry) {
    registry.clear<HighlightComponent>();
}

} // namespace Supersonic::Highlights
