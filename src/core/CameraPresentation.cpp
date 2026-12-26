#include "core/CameraPresentation.hpp"

#include <cmath>

#include "core/Accessibility.hpp"
#include "core/CameraFeel.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/SimulationClock.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic::CameraPresentation {

namespace {

// SHAKE: the tick's trauma, along the camera's own right and up, at the time the frame is at (the tick and how far into
// the next one: smooth between ticks, a pure function of the tick and alpha, still while no tick runs (a pause, a hit-stop); under S7's world hold a held tick still counts, so the noise keeps moving while the trauma, which only the rig's step decays, stands still).
void shake(const entt::registry& registry, CameraComponent& drawn, uint32_t seed, float trauma, float maxOffset, float frequency) {
    if (!(trauma > 0.0f)) return;
    const auto* clock = registry.ctx().find<SimulationClock>();
    if (clock == nullptr) return;
    const double t = (static_cast<double>(clock->tick) - 1.0 + static_cast<double>(clock->alpha)) * static_cast<double>(clock->fixedDelta);
    const glm::vec2 offset = CameraFollow::ShakeOffset(seed, trauma, maxOffset, frequency, t);
    drawn.position = glm::vec3(drawn.position.x + (drawn.right.x * offset.x + drawn.up.x * offset.y),
                               drawn.position.y + (drawn.right.y * offset.x + drawn.up.y * offset.y),
                               drawn.position.z + (drawn.right.z * offset.x + drawn.up.z * offset.y));
}

// `picking`: the camera a pointer ray goes through, which has a rig's shake only when the rig asks for it.
CameraComponent build(const entt::registry& registry, entt::entity cameraEntity, const CameraComponent& source,
                      uint32_t targetWidth, uint32_t targetHeight, bool picking, bool withFeelShake) {
    if (cameraEntity == entt::null || !registry.valid(cameraEntity)) return source;
    const auto* rig = registry.try_get<const CameraFollowComponent>(cameraEntity);
    const bool feels = registry.all_of<CameraFeelComponent>(cameraEntity);
    // A 3D rig (HU18) that is driving this camera shakes it the same way; a registry with no rig has none.
    const entt::entity live = CameraRig3DSystem::LiveRig(registry, cameraEntity);
    const auto* rig3d = live != entt::null ? &registry.get<CameraRig3DComponent>(live) : nullptr;
    if (rig == nullptr && !feels && rig3d == nullptr) return source;

    CameraComponent drawn = source;
    const bool ortho = drawn.isOrthographic();

    // 1. FIT: the height that makes the picture whole pixels (or shows the whole design area). An orthographic camera only.
    if (rig != nullptr && ortho) {
        const float fitted = CameraFollow::FitOrthoHeight(rig->fit, rig->designSize, rig->pixelsPerUnit, targetWidth, targetHeight);
        if (fitted > 0.0f) drawn.orthoHeight = fitted;
    }

    // 2. SHAKE, of the 2D rig and of the 3D one. Not drawn, and so not picked through either, for a player who asked for less motion (HU10); the trauma is the tick's
    // and is left alone.
    const bool still = Accessibility::ReduceMotion(registry);
    if (!still && rig != nullptr && (!picking || rig->shakeAffectsPicking)) {
        shake(registry, drawn, rig->shakeSeed, rig->trauma, rig->shakeMaxOffset, rig->shakeFrequency);
    }
    if (!still && rig3d != nullptr && (!picking || rig3d->shakeAffectsPicking)) {
        shake(registry, drawn, rig3d->shakeSeed, rig3d->state.trauma, rig3d->shakeMaxOffset, rig3d->shakeFrequency);
    }

    // THE FIRST-PERSON FEEL (HP10, core/CameraFeel.hpp): the bob, the field of view kick and, when asked, the shake. Before the snap, so a pixel-art picture stays on its grid.
    // All three are motion the player did not ask for (HU10): none under reduce-motion.
    if (!still && feels) CameraFeelSystem::Present(registry, cameraEntity, drawn, withFeelShake);

    // 3. SNAP: the view plane's position rounded to a whole target pixel, so that a pixel-art picture is not resampled between
    // two grids. Orthographic with a known target height only.
    if (rig != nullptr && rig->pixelSnap && ortho && targetHeight > 0 && drawn.orthoHeight > 0.0f) {
        const float texel = drawn.orthoHeight / static_cast<float>(targetHeight);
        drawn.position = CameraFollow::SnapCameraPosition(drawn.position, drawn.right, drawn.up, texel);
    }
    return drawn;
}

} // namespace

CameraComponent Make(const entt::registry& registry, entt::entity cameraEntity, const CameraComponent& source,
                     uint32_t targetWidth, uint32_t targetHeight) {
    return build(registry, cameraEntity, source, targetWidth, targetHeight, false, true);
}

CameraComponent PickingCamera(const entt::registry& registry, entt::entity cameraEntity, const CameraComponent& source,
                              uint32_t targetWidth, uint32_t targetHeight) {
    return build(registry, cameraEntity, source, targetWidth, targetHeight, true, false);
}

float PixelStep(const entt::registry& registry, entt::entity cameraEntity, const CameraComponent& drawn, uint32_t targetHeight) {
    if (cameraEntity == entt::null || !registry.valid(cameraEntity) || targetHeight == 0) return 0.0f;
    const auto* rig = registry.try_get<const CameraFollowComponent>(cameraEntity);
    if (rig == nullptr || !rig->pixelSnap || !drawn.isOrthographic() || !(drawn.orthoHeight > 0.0f)) return 0.0f;
    return drawn.orthoHeight / static_cast<float>(targetHeight);
}

void ApplyParallax(entt::registry& registry, const glm::vec2& cameraXY, float snapStep, std::vector<SavedTranslation>& saved) {
    std::vector<entt::entity> subtree;
    // A copy of the roots first: the shifting writes components and must not walk a view it is changing.
    std::vector<entt::entity> roots;
    for (const entt::entity entity : registry.view<ParallaxComponent>()) roots.push_back(entity);

    for (const entt::entity root : roots) {
        const auto& layer = registry.get<ParallaxComponent>(root);
        glm::vec2 shift = CameraFollow::ParallaxShift(cameraXY, layer.anchor, layer.factor);
        if (snapStep > 0.0f) {
            shift.x = CameraFollow::SnapToGrid(shift.x, snapStep);
            shift.y = CameraFollow::SnapToGrid(shift.y, snapStep);
        }
        if (shift.x == 0.0f && shift.y == 0.0f) continue;

        // CollectSubtree replaces `subtree` (it clears its output first), so a layer never carries the last layer's entities.
        TransformSystem::CollectSubtree(registry, root, subtree);
        for (const entt::entity entity : subtree) {
            auto* world = registry.try_get<WorldTransformComponent>(entity);
            if (world == nullptr) continue;
            // A shift that fits can still overflow the SUM with a translation at the edge of a float: that entity is left where it is, and not drawn at infinity.
            const float x = world->matrix[3].x + shift.x;
            const float y = world->matrix[3].y + shift.y;
            if (!std::isfinite(x) || !std::isfinite(y)) continue;
            saved.push_back(SavedTranslation{entity, world->matrix[3]});
            world->matrix[3].x = x;
            world->matrix[3].y = y;
        }
    }
}

void RestoreParallax(entt::registry& registry, std::vector<SavedTranslation>& saved) {
    for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
        if (!registry.valid(it->entity)) continue;
        if (auto* world = registry.try_get<WorldTransformComponent>(it->entity)) world->matrix[3] = it->translation;
    }
    saved.clear();
}

} // namespace Supersonic::CameraPresentation
