#include "core/TerrainGround.hpp"

#include <algorithm>
#include <cmath>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Heightfield.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic {

namespace TerrainGround {

bool Frame::Upright() const {
    return axes[1].y >= 1.0f - 1e-6f && std::fabs(axes[0].y) <= 1e-3f && std::fabs(axes[2].y) <= 1e-3f && std::fabs(glm::dot(axes[0], axes[2])) <= 1e-3f &&
           glm::dot(glm::cross(axes[0], axes[1]), axes[2]) > 0.0f;
}

Frame FrameOf(const glm::mat4& world) {
    Frame frame;
    frame.origin = glm::vec3(world[3]);
    float largest = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column(world[axis]);
        const float length = glm::length(column);
        frame.axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
        largest = std::max(largest, length);
    }
    frame.scale = largest > 1e-6f ? largest : 1.0f;
    return frame;
}

bool HeightAt(const Heightfield& field, const Frame& frame, float worldX, float worldZ, float& outHeight) {
    const glm::vec3 delta(worldX - frame.origin.x, 0.0f, worldZ - frame.origin.z);
    const float localX = glm::dot(delta, frame.axes[0]) / frame.scale;
    const float localZ = glm::dot(delta, frame.axes[2]) / frame.scale;
    float height = 0.0f;
    if (!field.HeightAt(localX, localZ, height)) return false;
    outHeight = frame.origin.y + frame.scale * (frame.axes[0].y * localX + frame.axes[1].y * height + frame.axes[2].y * localZ);
    return true;
}

void ForEach(entt::registry& registry, uint32_t layerMask, const std::function<void(const Heightfield&, const Frame&)>& visit,
             const std::function<void()>& notUpright) {
    const bool anyInactive = Activation::Any(registry);
    HeightfieldCache& cache = HeightfieldCache::For(registry);
    for (auto [entity, transform, terrain] : registry.view<const TransformComponent, const HeightfieldColliderComponent>().each()) {
        if (terrain.isTrigger || (layerMask != 0xFFFFFFFFu && (terrain.layer & layerMask) == 0u)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        // The solver collides such an entity as the box, capsule or sphere it also has.
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent>(entity)) continue;
        const Heightfield* field = cache.Read(terrain);
        if (field == nullptr) continue;
        const Frame frame = FrameOf(TransformSystem::CurrentWorldMatrix(registry, entity));
        if (!frame.Upright()) {
            notUpright();
            continue;
        }
        visit(*field, frame);
    }
}

} // namespace TerrainGround

} // namespace Supersonic
