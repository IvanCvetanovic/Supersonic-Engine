#include "core/CameraViews.hpp"

#include <algorithm>

#include "core/Activation.hpp"
#include "core/EntityIds.hpp"

namespace Supersonic {
namespace CameraViews {

std::vector<entt::entity> Overlays(const entt::registry& registry, entt::entity main, std::size_t* dropped) {
    std::vector<entt::entity> found;
    if (dropped != nullptr) *dropped = 0;
    if (main == entt::null) return found;

    const bool anyInactive = Activation::Any(registry);
    for (const entt::entity entity : registry.view<const CameraComponent>()) {
        if (entity == main) continue;
        const CameraComponent& camera = registry.get<CameraComponent>(entity);
        if (!camera.enabled || camera.clearMode == CameraClearMode::Colour) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        found.push_back(entity);
    }

    std::sort(found.begin(), found.end(), [&registry](entt::entity a, entt::entity b) {
        const int32_t first = registry.get<CameraComponent>(a).priority;
        const int32_t second = registry.get<CameraComponent>(b).priority;
        if (first != second) return first < second;
        return EntityIds::Before(registry, a, b);
    });

    if (found.size() > kMaxOverlayViews) {
        const std::size_t over = found.size() - kMaxOverlayViews;
        if (dropped != nullptr) *dropped = over;
        found.erase(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(over));
    }
    return found;
}

CameraComponent Compose(const CameraComponent& presentedMain, const CameraComponent& overlay) {
    CameraComponent view = overlay;
    view.position = presentedMain.position;
    view.front = presentedMain.front;
    view.up = presentedMain.up;
    view.right = presentedMain.right;
    view.worldUp = presentedMain.worldUp;
    view.yaw = presentedMain.yaw;
    view.pitch = presentedMain.pitch;
    view.aspect = presentedMain.aspect;
    return view;
}

std::vector<CameraComponent> ComposeOverlays(const entt::registry& registry, entt::entity main, const CameraComponent& presentedMain,
                                             std::size_t* dropped) {
    std::vector<CameraComponent> views;
    for (const entt::entity entity : Overlays(registry, main, dropped)) views.push_back(Compose(presentedMain, registry.get<CameraComponent>(entity)));
    return views;
}

} // namespace CameraViews
} // namespace Supersonic
