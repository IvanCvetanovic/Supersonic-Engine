#include "core/Activation.hpp"

#include "core/TransformSystem.hpp"

#include <vector>

namespace Supersonic::Activation {

namespace {

// The same bound TransformSystem::IsDescendantOf walks a parent chain with: a malformed cycle
// ends the walk instead of hanging it.
constexpr int kMaxDepth = 4096;

} // namespace

std::size_t InactiveCount(const entt::registry& registry) {
    const auto* storage = registry.storage<InactiveComponent>();
    return storage != nullptr ? storage->size() : 0;
}

bool IsActiveSelf(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return false;
    const auto* storage = registry.storage<InactiveComponent>();
    return storage == nullptr || !storage->contains(entity);
}

bool IsActive(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return false;

    // Nothing carries the tag: every entity that exists is active, and the walk has nothing to find.
    const auto* storage = registry.storage<InactiveComponent>();
    if (storage == nullptr || storage->empty()) return true;

    entt::entity current = entity;
    for (int guard = 0; guard < kMaxDepth; ++guard) {
        if (storage->contains(current)) return false;

        const auto* hierarchy = registry.try_get<HierarchyComponent>(current);
        if (hierarchy == nullptr) return true;
        // A parent that is gone ends the chain: the entity is a root for every other system
        // (TransformSystem stops at it too), so it is active unless it carries the tag itself.
        if (hierarchy->parent == entt::null || !registry.valid(hierarchy->parent)) return true;
        current = hierarchy->parent;
    }
    return true;
}

bool SetActive(entt::registry& registry, entt::entity entity, bool active) {
    if (entity == entt::null || !registry.valid(entity)) return false;

    bool changed = false;
    if (active) {
        // remove<> on an absent component is a no-op in EnTT, but the count is what says whether it was.
        changed = registry.remove<InactiveComponent>(entity) != 0;

        // The entity and everything under it: a subtree is switched on as one. The collector's fast
        // path (an empty hierarchy pool) makes this a one-element walk for a game with no hierarchy.
        std::vector<entt::entity> subtree;
        TransformSystem::CollectSubtree(registry, entity, subtree);
        for (const entt::entity member : subtree) {
            if (auto* interp = registry.try_get<InterpolatedTransformComponent>(member)) interp->captured = false;
            if (auto* interp = registry.try_get<InterpolatedCameraComponent>(member)) interp->captured = false;
        }
    } else if (!registry.all_of<InactiveComponent>(entity)) {
        // Guarded: EnTT asserts when a component is emplaced on an entity that already has it.
        registry.emplace<InactiveComponent>(entity);
        changed = true;
    }
    return changed;
}

} // namespace Supersonic::Activation
