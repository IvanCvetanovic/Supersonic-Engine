#include "core/Activation.hpp"
#include "core/LightSelection.hpp"

#include "core/Components.hpp"
#include "core/FloatOrdering.hpp"
#include "core/VisionPresentation.hpp"

#include <algorithm>

namespace Supersonic {

glm::vec3 LightWorldPosition(const entt::registry& registry, entt::entity entity) {
    if (const auto* world = registry.try_get<WorldTransformComponent>(entity)) {
        return glm::vec3(world->matrix[3]);
    }
    if (const auto* local = registry.try_get<TransformComponent>(entity)) {
        return local->position;
    }
    return glm::vec3(0.0f);
}

std::vector<entt::entity> SelectLights(const entt::registry& registry,
                                       const glm::vec3& viewPosition,
                                       std::size_t maxLights) {
    struct Candidate {
        entt::entity entity{entt::null};
        float key{0.0f};
    };

    std::vector<Candidate> candidates;

    const bool anyInactive = Activation::Any(registry);
    const bool fogged = FogAsks(registry, &FogExtras::lights);

    for (auto entity : registry.view<const LightComponent>()) {
        // A switched-off light lights nothing (core/Activation.hpp), and one on a unit the fog of war hides neither, when the game asks (core/FogExtras.hpp).
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (fogged && FogHides(registry, entity)) continue;
        const auto& light = registry.get<const LightComponent>(entity);

        // Zero for directional, so they sort ahead of every local light without
        // the comparator needing a special case for them.
        float key = 0.0f;
        if (light.type != static_cast<int>(LightType::Directional)) {
            const float distance = glm::length(LightWorldPosition(registry, entity) - viewPosition);

            // Distance to the edge of its reach. Inside the range this is 1.0
            // for every light, so lights actually reaching the camera are all
            // equally relevant and registry order breaks the tie - which is
            // the honest answer, since none of them can be ranked without
            // knowing what is on screen.
            key = 1.0f + std::max(distance - light.range, 0.0f);
        }

        candidates.push_back(Candidate{entity, key});
    }

    // Stable, deliberately. See the header. And NaN last (FloatOrdering.hpp): a
    // lamp whose position or range is not a number has a NaN key, `<` is false
    // both ways against it, and a sort handed a comparator that is not an
    // ordering may put the finite lamps in any order at all. For finite keys
    // this is exactly `lhs.key < rhs.key`.
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& lhs, const Candidate& rhs) {
                         return AscendingNaNLast(lhs.key, rhs.key);
                     });

    if (candidates.size() > maxLights) candidates.resize(maxLights);

    std::vector<entt::entity> chosen;
    chosen.reserve(candidates.size());
    for (const auto& candidate : candidates) chosen.push_back(candidate.entity);
    return chosen;
}

} // namespace Supersonic
