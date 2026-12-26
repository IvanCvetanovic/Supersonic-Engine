#include "core/CameraViews.hpp"

#include <algorithm>

#include "core/Activation.hpp"
#include "core/EcsUtils.hpp"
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
        if (!camera.targetTexture.empty()) continue;   // HP3: it draws into its own picture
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

std::vector<ListedCamera> List(const entt::registry& registry) {
    const entt::entity main = FindPrimaryCamera(registry);
    const std::vector<entt::entity> overlays = Overlays(registry, main);
    const bool anyInactive = Activation::Any(registry);

    std::vector<ListedCamera> list;
    if (main != entt::null) list.push_back({main, Role::Main});
    for (const entt::entity entity : overlays) list.push_back({entity, Role::Overlay});

    std::vector<entt::entity> rest;
    for (const entt::entity entity : registry.view<const CameraComponent>()) {
        if (entity != main && std::find(overlays.begin(), overlays.end(), entity) == overlays.end()) rest.push_back(entity);
    }
    std::sort(rest.begin(), rest.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    for (const entt::entity entity : rest) {
        Role role = Role::NotDrawn;
        if (!registry.get<CameraComponent>(entity).enabled) role = Role::Disabled;
        else if (anyInactive && !Activation::IsActive(registry, entity)) role = Role::SwitchedOff;
        else if (!registry.get<CameraComponent>(entity).targetTexture.empty()) role = Role::Texture;
        list.push_back({entity, role});
    }
    return list;
}

const char* RoleName(Role role) {
    switch (role) {
        case Role::Main: return "Main";
        case Role::Overlay: return "Overlay";
        case Role::NotDrawn: return "Not drawn";
        case Role::Disabled: return "Disabled";
        case Role::SwitchedOff: return "Inactive";
        case Role::Texture: return "Texture";
    }
    return "";
}

std::string LayerList(uint32_t mask) {
    if (mask == kAllRenderLayers) return "all";
    if (mask == 0) return "none";
    std::string list;
    for (uint32_t bit = 0; bit < 32; ++bit) {
        if ((mask & (uint32_t{1} << bit)) == 0) continue;
        if (!list.empty()) list += ", ";
        list += std::to_string(bit);
    }
    return list;
}

} // namespace CameraViews
} // namespace Supersonic
