#include "core/EntityLookup.hpp"

#include "core/Components.hpp"

#include <algorithm>
#include <cstdint>
#include <tuple>

namespace Supersonic::EntityLookup {

namespace {

// The canonical key: (0, id, index) for an entity with a stable id, (1, index, index) for one
// without. Read from the IdComponent directly and not through EntityIds::Of, which answers none for
// a registry that is not "in use": the hash seeds an entity by the same component, and the two
// should agree on who has an id.
using Key = std::tuple<int, uint64_t, uint32_t>;

Key keyOf(const entt::registry& registry, entt::entity entity) {
    const auto index = static_cast<uint32_t>(entt::to_entity(entity));
    if (const auto* identity = registry.try_get<const IdComponent>(entity); identity != nullptr && identity->value != 0) {
        return Key{0, identity->value, index};
    }
    return Key{1, uint64_t{index}, index};
}

void sortCanonically(const entt::registry& registry, std::vector<entt::entity>& entities) {
    std::sort(entities.begin(), entities.end(), [&registry](entt::entity a, entt::entity b) {
        return keyOf(registry, a) < keyOf(registry, b);
    });
}

} // namespace

entt::entity FindByName(const entt::registry& registry, std::string_view name) {
    if (name.empty()) return entt::null;

    // One pass keeping the least key: no list to sort for the common single answer.
    entt::entity best = entt::null;
    Key bestKey{};
    for (const entt::entity entity : registry.view<const TagComponent>()) {
        if (std::string_view(registry.get<const TagComponent>(entity).tag) != name) continue;
        const Key key = keyOf(registry, entity);
        if (best == entt::null || key < bestKey) {
            best = entity;
            bestKey = key;
        }
    }
    return best;
}

std::size_t FindAllByName(const entt::registry& registry, std::string_view name,
                          std::vector<entt::entity>& out) {
    out.clear();
    if (name.empty()) return 0;
    for (const entt::entity entity : registry.view<const TagComponent>()) {
        if (std::string_view(registry.get<const TagComponent>(entity).tag) == name) out.push_back(entity);
    }
    sortCanonically(registry, out);
    return out.size();
}

bool InGroup(const entt::registry& registry, entt::entity entity, std::string_view group) {
    if (group.empty() || entity == entt::null || !registry.valid(entity)) return false;
    const auto* groups = registry.try_get<const GroupsComponent>(entity);
    return groups != nullptr && groups->has(group);
}

std::size_t FindInGroup(const entt::registry& registry, std::string_view group,
                        std::vector<entt::entity>& out) {
    out.clear();
    if (group.empty()) return 0;
    for (const entt::entity entity : registry.view<const GroupsComponent>()) {
        if (registry.get<const GroupsComponent>(entity).has(group)) out.push_back(entity);
    }
    sortCanonically(registry, out);
    return out.size();
}

void AddToGroup(entt::registry& registry, entt::entity entity, std::string_view group) {
    if (group.empty() || entity == entt::null || !registry.valid(entity)) return;
    registry.get_or_emplace<GroupsComponent>(entity).add(group);
}

void RemoveFromGroup(entt::registry& registry, entt::entity entity, std::string_view group) {
    if (group.empty() || entity == entt::null || !registry.valid(entity)) return;
    auto* groups = registry.try_get<GroupsComponent>(entity);
    if (groups == nullptr) return;
    groups->remove(group);
    // The last one out turns the light off: "no groups" is no component, in a file and in the hash.
    if (groups->names.empty()) registry.remove<GroupsComponent>(entity);
}

} // namespace Supersonic::EntityLookup
