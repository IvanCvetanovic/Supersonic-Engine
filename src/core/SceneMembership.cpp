#include "core/SceneMembership.hpp"

#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/Log.hpp"
#include "core/SceneSwitch.hpp"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace Supersonic {

namespace SceneMembership {

LoadedScenes* Find(entt::registry& registry) {
    return registry.ctx().find<LoadedScenes>();
}

const LoadedScenes* Find(const entt::registry& registry) {
    return registry.ctx().find<const LoadedScenes>();
}

bool Any(const entt::registry& registry) {
    const LoadedScenes* loaded = Find(registry);
    return loaded != nullptr && !loaded->scenes.empty();
}

bool IsLoaded(const entt::registry& registry, SceneId id) {
    const LoadedScenes* loaded = Find(registry);
    if (loaded == nullptr) return false;
    return std::any_of(loaded->scenes.begin(), loaded->scenes.end(), [id](const AdditiveScene& scene) { return scene.id == id; });
}

std::vector<entt::entity> MembersOf(const entt::registry& registry, SceneId id) {
    std::vector<entt::entity> members;
    if (id == kPrimaryScene) return members;
    const auto* storage = registry.storage<SceneMember>();
    if (storage == nullptr) return members;
    // The registry's own view order, which is what an unload destroys in: the order is a function of the history, as it is for a Switch.
    for (const entt::entity entity : registry.view<SceneMember>()) {
        if (registry.get<SceneMember>(entity).id == id) members.push_back(entity);
    }
    return members;
}

SerializationResult Unload(entt::registry& registry, SceneId id) {
    if (id == kPrimaryScene) {
        return { false, "Scene 0 is the primary scene: a load replaces it, an unload cannot remove it (scene left untouched)." };
    }
    LoadedScenes* loaded = Find(registry);
    const auto found = loaded == nullptr ? std::vector<AdditiveScene>::iterator{} : std::find_if(loaded->scenes.begin(), loaded->scenes.end(),
                                                                                                  [id](const AdditiveScene& scene) { return scene.id == id; });
    if (loaded == nullptr || found == loaded->scenes.end()) {
        return { false, "Scene " + std::to_string(id) + " is not loaded, so there is nothing to unload (scene left untouched)." };
    }

    // WHO GOES: the members of this scene, and the decals Decals::Place made on them (they are no members, and left behind as roots they would hang in mid-air; a decal on such a decal
    // goes too). An authored decal is the game's entity and stays, as any other that hung from a member does.
    const std::vector<entt::entity> members = MembersOf(registry, id);
    std::unordered_set<entt::entity> going(members.begin(), members.end());
    const auto decals = std::as_const(registry).view<const DecalComponent, const HierarchyComponent>();
    for (bool more = true; more;) {
        more = false;
        for (const entt::entity entity : decals) {
            if (decals.get<const DecalComponent>(entity).placed == 0 || going.count(decals.get<const HierarchyComponent>(entity).parent) == 0) continue;
            more = going.insert(entity).second || more;
        }
    }

    // WHO STAYS: everything else. SceneSwitch::MakeRoom then does what it does for a Switch: a kept entity whose parent goes becomes a root at the world placement it had, a kept
    // joint whose other end goes is released, and the rest is destroyed one entity at a time in the registry's own order.
    SceneSwitch::Plan plan;
    for (const entt::entity entity : registry.view<entt::entity>()) {
        if (going.count(entity) == 0) plan.kept.insert(entity);
    }
    SceneSwitch::MakeRoom(registry, plan);

    const std::string path = found->path;
    loaded->scenes.erase(std::find_if(loaded->scenes.begin(), loaded->scenes.end(), [id](const AdditiveScene& scene) { return scene.id == id; }));
    loaded->last = SceneOperation{SceneOperation::Kind::Unload, id, std::string{}, static_cast<uint32_t>(going.size())};
    ++loaded->operations;

    const std::string message = "Unloaded scene " + std::to_string(id) + " (" + path + "): " + std::to_string(going.size()) + " entities.";
    SUPERSONIC_LOG_INFO("SceneMembership") << message << std::endl;
    return { true, message };
}

void ForgetAll(entt::registry& registry) {
    if (LoadedScenes* loaded = Find(registry)) loaded->scenes.clear();
}

void Flatten(entt::registry& registry) {
    if (const auto* storage = std::as_const(registry).storage<SceneMember>(); storage != nullptr && !storage->empty()) registry.clear<SceneMember>();
    ForgetAll(registry);
}

} // namespace SceneMembership

} // namespace Supersonic
