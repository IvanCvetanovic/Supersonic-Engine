#include "core/Lod.hpp"

#include <algorithm>
#include <cmath>

#include "core/Activation.hpp"

namespace Supersonic::Lod {

uint32_t Select(float distance, uint32_t current, std::span<const LodStateComponent::Level> levels, float hysteresis) {
    const auto count = static_cast<uint32_t>(levels.size());
    uint32_t level = std::min(current, count);

    // [0, 1): at 1 a level would be left only at a negative distance, which is never. A value that is not a number is no hysteresis.
    const float margin = std::isfinite(hysteresis) ? std::clamp(hysteresis, 0.0f, 0.99f) : 0.0f;

    // A distance that is not a number fails both comparisons, and the level stays.
    while (level < count && distance >= levels[level].distance) ++level;
    while (level > 0 && distance < levels[level - 1].distance * (1.0f - margin)) --level;
    return level;
}

void Update(entt::registry& registry, const glm::vec3& cameraPosition) {
    const bool anyInactive = Activation::Any(registry);

    auto view = registry.view<LodStateComponent, LodComponent, RenderableComponent, WorldTransformComponent>();
    for (auto entity : view) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        auto& state = view.get<LodStateComponent>(entity);
        const auto& renderable = view.get<RenderableComponent>(entity);
        const glm::mat4& world = view.get<WorldTransformComponent>(entity).matrix;

        const glm::vec3 local = (renderable.localBoundsMin + renderable.localBoundsMax) * 0.5f;
        const glm::vec3 centre = glm::vec3(world * glm::vec4(local, 1.0f));
        state.level = Select(glm::length(centre - cameraPosition), state.level, state.levels,
                             view.get<LodComponent>(entity).hysteresis);
    }
}

bool RigMatches(const Skeleton& unit, const Skeleton& level) {
    if (unit.joints.size() != level.joints.size()) return false;
    for (size_t i = 0; i < unit.joints.size(); ++i) {
        const Joint& a = unit.joints[i];
        const Joint& b = level.joints[i];
        if (a.name != b.name || a.parent != b.parent) return false;
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                // Two exporters of one rig differ in the last digits, never by a thousandth of a unit.
                if (!(std::fabs(a.inverseBind[column][row] - b.inverseBind[column][row]) <= 1e-3f)) return false;
            }
        }
    }
    return true;
}

} // namespace Supersonic::Lod
