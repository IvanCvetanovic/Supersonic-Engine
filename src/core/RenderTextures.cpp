#include "core/RenderTextures.hpp"

#include <algorithm>
#include <map>

#include "core/Activation.hpp"
#include "core/CameraViews.hpp"
#include "core/EntityIds.hpp"

namespace Supersonic {
namespace RenderTextures {

bool IsPath(std::string_view path) { return path.substr(0, kPrefix.size()) == kPrefix; }

std::string_view NameOf(std::string_view path) { return IsPath(path) ? path.substr(kPrefix.size()) : std::string_view{}; }

bool ValidName(std::string_view name) {
    if (name.empty() || name.size() > kMaxNameLength) return false;
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
    });
}

std::string CameraName(std::string_view targetTexture) {
    if (IsPath(targetTexture)) targetTexture = NameOf(targetTexture);
    return ValidName(targetTexture) ? std::string(targetTexture) : std::string();
}

namespace {

// Whether `a` draws a shared picture rather than `b`: a camera that is drawn before one that is not, then the higher priority, then the later stable id.
bool better(const entt::registry& registry, entt::entity a, bool aDrawn, entt::entity b, bool bDrawn) {
    if (aDrawn != bDrawn) return aDrawn;
    const int32_t first = registry.get<CameraComponent>(a).priority;
    const int32_t second = registry.get<CameraComponent>(b).priority;
    if (first != second) return first > second;
    return EntityIds::Before(registry, b, a);
}

} // namespace

std::vector<Target> Select(const entt::registry& registry, std::vector<Refused>* refused) {
    // The camera that stands for each name.
    struct Chosen {
        entt::entity camera{entt::null};
        bool drawn{false};
    };
    std::map<std::string, Chosen> byName;

    const bool anyInactive = Activation::Any(registry);
    for (const entt::entity entity : registry.view<const CameraComponent>()) {
        const CameraComponent& camera = registry.get<CameraComponent>(entity);
        if (camera.targetTexture.empty()) continue;
        const std::string name = CameraName(camera.targetTexture);
        if (name.empty()) {
            if (refused != nullptr) refused->push_back({std::string(camera.targetTexture.view()), Refusal::BadName});
            continue;
        }
        const bool drawn = camera.enabled && (!anyInactive || Activation::IsActive(registry, entity));
        Chosen& chosen = byName[name];
        if (chosen.camera == entt::null || better(registry, entity, drawn, chosen.camera, chosen.drawn)) chosen = {entity, drawn};
    }

    std::vector<Target> targets;
    for (const auto& [name, chosen] : byName) {
        const CameraComponent& camera = registry.get<CameraComponent>(chosen.camera);
        Target target;
        target.name = name;
        target.camera = chosen.drawn ? chosen.camera : entt::entity{entt::null};
        target.drawn = chosen.drawn;
        target.width = std::clamp(camera.targetWidth, kMinSide, kMaxSide);
        target.height = std::clamp(camera.targetHeight, kMinSide, kMaxSide);
        target.interval = std::max(camera.targetInterval, 1u);
        target.followsMain = camera.targetFollowsMain;
        target.priority = camera.priority;
        targets.push_back(std::move(target));
    }

    // The budget goes to the pictures that are drawn, then to those only keeping one, each by priority; a smaller picture further down may still fit.
    std::sort(targets.begin(), targets.end(), [](const Target& a, const Target& b) {
        if (a.drawn != b.drawn) return a.drawn;
        return a.priority != b.priority ? a.priority > b.priority : a.name < b.name;
    });
    std::vector<Target> accepted;
    uint64_t pixels = 0;
    for (Target& target : targets) {
        const uint64_t own = static_cast<uint64_t>(target.width) * target.height;
        Refusal why{};
        if (accepted.size() >= kMaxTargets) why = Refusal::TooMany;
        else if (pixels + own > kMaxPixels) why = Refusal::OverBudget;
        else {
            pixels += own;
            accepted.push_back(std::move(target));
            continue;
        }
        if (refused != nullptr) refused->push_back({target.name, why});
    }

    // Draw order: priority ascending, as overlays are.
    std::sort(accepted.begin(), accepted.end(), [](const Target& a, const Target& b) {
        return a.priority != b.priority ? a.priority < b.priority : a.name < b.name;
    });
    return accepted;
}

bool Due(bool everDrawn, uint64_t frame, uint64_t lastDrawn, uint32_t interval) {
    return !everDrawn || frame - lastDrawn >= std::max(interval, 1u);
}

CameraComponent View(const CameraComponent& camera, const Target& target, const CameraComponent& presentedMain) {
    CameraComponent view = camera;
    if (target.followsMain) {
        view.position = presentedMain.position;
        view.front = presentedMain.front;
        view.up = presentedMain.up;
        view.right = presentedMain.right;
        view.worldUp = presentedMain.worldUp;
        view.yaw = presentedMain.yaw;
        view.pitch = presentedMain.pitch;
    }
    view.aspect = static_cast<float>(target.width) / static_cast<float>(std::max(target.height, 1u));
    return view;
}

std::vector<bool> Sampled(const entt::registry& registry, std::span<const SampleView> views, std::span<const uint32_t> ids) {
    std::vector<bool> answer(ids.size(), false);
    if (ids.empty()) return answer;

    const auto mark = [&](uint32_t id) {
        for (std::size_t i = 0; i < ids.size(); ++i) {
            if (ids[i] == id) answer[i] = true;
        }
    };
    const auto wears = [&](const RenderableComponent& renderable) {
        const uint32_t own[] = {renderable.albedoTextureID, renderable.normalTextureID, renderable.ormTextureID, renderable.overlayTextureID,
                                renderable.glossTextureID};
        return std::any_of(std::begin(own), std::end(own), [&](uint32_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); });
    };

    const bool anyInactive = Activation::Any(registry);
    for (auto [entity, world, renderable] : registry.view<const WorldTransformComponent, const RenderableComponent>().each()) {
        if (!renderable.isVisible || !wears(renderable)) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        glm::vec3 worldMin, worldMax;
        Frustum::TransformAABB(world.matrix, renderable.localBoundsMin, renderable.localBoundsMax, worldMin, worldMax);
        const bool seen = std::any_of(views.begin(), views.end(), [&](const SampleView& view) {
            return CameraViews::Draws(renderable.renderLayers, view.layerMask) && view.frustum.IntersectsAABB(worldMin, worldMax);
        });
        if (!seen) continue;
        mark(renderable.albedoTextureID);
        mark(renderable.normalTextureID);
        mark(renderable.ormTextureID);
        mark(renderable.overlayTextureID);
        mark(renderable.glossTextureID);
    }

    for (auto [entity, emitter] : registry.view<const ParticleEmitterComponent>().each()) {
        if (emitter.texturePath.empty() || (anyInactive && !Activation::IsActive(registry, entity))) continue;
        mark(emitter.textureID);
    }
    return answer;
}

} // namespace RenderTextures
} // namespace Supersonic
