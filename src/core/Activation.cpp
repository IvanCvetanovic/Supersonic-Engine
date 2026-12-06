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

namespace {

// What switching a subtree ON does to interpolation: whatever came on forgets that it was ever drawn, so the next tick takes its
// transform as it stands and snaps both ends of the interpolation to it. Called after the root's own flag is gone, and only then.
void forgetDrawingHistory(entt::registry& registry, entt::entity root) {
    // Nothing interpolated anywhere (a scene with no InterpolatedTransformComponent or InterpolatedCameraComponent): there is no
    // history to forget, and the walk of the hierarchy below is not paid for.
    const entt::registry& view = registry;
    const auto* transforms = view.storage<InterpolatedTransformComponent>();
    const auto* cameras = view.storage<InterpolatedCameraComponent>();
    if ((transforms == nullptr || transforms->empty()) && (cameras == nullptr || cameras->empty())) return;

    const auto forget = [&registry](entt::entity member) {
        // Only what is ON now. The root's flag was the one that went, so every member was inactive a moment ago and the ones that
        // are active after it are exactly the ones this call switched on: a member with a flag of its own, or under an ancestor that
        // still has one, stays off, keeps its history, and forgets it when it is switched on in its turn.
        if (!IsActive(registry, member)) return;
        if (auto* interp = registry.try_get<InterpolatedTransformComponent>(member)) interp->captured = false;
        if (auto* interp = registry.try_get<InterpolatedCameraComponent>(member)) interp->captured = false;
    };

    // The root and everything under it. A LEAF, which is what a pooled bullet is, is only itself, and a pass over the parent links
    // finds that out with no allocation: collecting its subtree builds a child map of every parented entity in the registry (an
    // allocation and a sort), which is what a tick that switches two hundred bullets on would otherwise pay two hundred times.
    bool hasChildren = false;
    for (const auto [child, hierarchy] : registry.view<const HierarchyComponent>().each()) {
        (void)child;
        if (hierarchy.parent == root) {
            hasChildren = true;
            break;
        }
    }
    if (!hasChildren) {
        forget(root);
        return;
    }
    std::vector<entt::entity> subtree;
    TransformSystem::CollectSubtree(registry, root, subtree);
    for (const entt::entity member : subtree) forget(member);
}

} // namespace

bool SetActive(entt::registry& registry, entt::entity entity, bool active) {
    if (entity == entt::null || !registry.valid(entity)) return false;

    if (!active) {
        // Guarded: EnTT asserts when a component is emplaced on an entity that already has it.
        if (registry.all_of<InactiveComponent>(entity)) return false;
        registry.emplace<InactiveComponent>(entity);
        return true;
    }

    // A call that switches nothing on changes NOTHING, interpolation state included: per-frame code that calls it to "make sure"
    // an entity is on would otherwise make the next tick read the drawn, frame-rate-dependent value (see the header). all_of
    // asks without making the tag's pool, which remove<> on a registry that never had one would.
    if (!registry.all_of<InactiveComponent>(entity)) return false;
    registry.remove<InactiveComponent>(entity);
    forgetDrawingHistory(registry, entity);
    return true;
}

} // namespace Supersonic::Activation
