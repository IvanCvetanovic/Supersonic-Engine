#include "core/SelectionSet.hpp"

#include <algorithm>
#include <optional>
#include <utility>

#include "core/Activation.hpp"

namespace Supersonic {

namespace {

uint64_t generationOf(const entt::registry& registry) {
    const auto* generation = registry.ctx().find<const SceneGeneration>();
    return generation != nullptr ? generation->value : 0;
}

} // namespace

bool SelectionSet::Contains(Id id) const {
    return std::binary_search(m_ids.begin(), m_ids.end(), id);
}

void SelectionSet::Clear() {
    m_ids.clear();
    m_scenes.clear();
}

void SelectionSet::Replace(std::span<const Id> ids) {
    Clear();
    Add(ids);
}

bool SelectionSet::insert(Id id, std::uint64_t scene) {
    const auto at = std::lower_bound(m_ids.begin(), m_ids.end(), id);
    const auto index = at - m_ids.begin();
    if (at != m_ids.end() && *at == id) {
        m_scenes[static_cast<std::size_t>(index)] = scene;
        return false;
    }
    m_ids.insert(at, id);
    m_scenes.insert(m_scenes.begin() + index, scene);
    return true;
}

bool SelectionSet::Add(Id id) {
    return id != EntityIds::kNone && insert(id, kUnstamped);
}

void SelectionSet::Add(std::span<const Id> ids) {
    for (const Id id : ids) Add(id);
}

bool SelectionSet::Remove(Id id) {
    const auto at = std::lower_bound(m_ids.begin(), m_ids.end(), id);
    if (at == m_ids.end() || *at != id) return false;
    m_scenes.erase(m_scenes.begin() + (at - m_ids.begin()));
    m_ids.erase(at);
    return true;
}

bool SelectionSet::Toggle(Id id) {
    if (Remove(id)) return false;
    return Add(id);
}

void SelectionSet::sync(const entt::registry& registry) {
    const std::uint64_t now = generationOf(registry);
    std::size_t kept = 0;
    for (std::size_t i = 0; i < m_ids.size(); ++i) {
        if (m_scenes[i] == kUnstamped || m_scenes[i] == now) m_ids[kept++] = m_ids[i];
    }
    m_ids.resize(kept);
    m_scenes.assign(kept, now);
}

std::size_t SelectionSet::ReplaceEntities(const entt::registry& registry, std::span<const entt::entity> entities) {
    Clear();
    return AddEntities(registry, entities);
}

std::size_t SelectionSet::AddEntities(const entt::registry& registry, std::span<const entt::entity> entities) {
    sync(registry);
    const std::uint64_t now = generationOf(registry);
    std::size_t refused = 0;
    for (const entt::entity entity : entities) {
        const Id id = EntityIds::Of(registry, entity);
        if (id == EntityIds::kNone) {
            ++refused;
            continue;
        }
        insert(id, now);
    }
    return refused;
}

bool SelectionSet::ToggleEntity(const entt::registry& registry, entt::entity entity) {
    sync(registry);
    const Id id = EntityIds::Of(registry, entity);
    if (id == EntityIds::kNone) return false;
    if (Remove(id)) return false;
    return insert(id, generationOf(registry));
}

void SelectionSet::Entities(const entt::registry& registry, std::vector<entt::entity>& out) const {
    const std::uint64_t now = generationOf(registry);
    for (std::size_t i = 0; i < m_ids.size(); ++i) {
        if (m_scenes[i] != kUnstamped && m_scenes[i] != now) continue;
        const entt::entity entity = EntityIds::Find(registry, m_ids[i]);
        if (entity != entt::null) out.push_back(entity);
    }
}

std::size_t SelectionSet::Prune(const entt::registry& registry, const SelectionPruneRules& rules) {
    const std::size_t before = m_ids.size();
    sync(registry);
    const bool anyOff = rules.dropInactive && Activation::Any(registry);
    std::erase_if(m_ids, [&](Id id) {
        const entt::entity entity = EntityIds::Find(registry, id);
        if (entity == entt::null) return true;
        if (anyOff && !Activation::IsActive(registry, entity)) return true;
        return rules.keep && !rules.keep(entity);
    });
    m_scenes.resize(m_ids.size());   // sync left them all alike
    return before - m_ids.size();
}

void ControlGroups::Assign(int slot, const SelectionSet& selection) {
    if (slot < 0 || slot >= kSlots) return;
    m_slots[static_cast<std::size_t>(slot)] = selection;
}

void ControlGroups::Append(int slot, const SelectionSet& selection) {
    if (slot < 0 || slot >= kSlots) return;
    SelectionSet& group = m_slots[static_cast<std::size_t>(slot)];
    // The newest scene the selection's ids were taken in (scenes only count up), if any were.
    std::optional<std::uint64_t> scene;
    for (const std::uint64_t stamp : selection.m_scenes) {
        if (stamp != SelectionSet::kUnstamped && (!scene || stamp > *scene)) scene = stamp;
    }
    if (scene) {
        // Ids of two scenes cannot be merged: the selection's are the current ones. Ids the group was given by id are taken as of the selection's scene.
        std::size_t kept = 0;
        for (std::size_t i = 0; i < group.m_ids.size(); ++i) {
            if (group.m_scenes[i] != SelectionSet::kUnstamped && group.m_scenes[i] != *scene) continue;
            group.m_ids[kept++] = group.m_ids[i];
        }
        group.m_ids.resize(kept);
        group.m_scenes.assign(kept, *scene);
    }
    for (std::size_t i = 0; i < selection.m_ids.size(); ++i) group.insert(selection.m_ids[i], selection.m_scenes[i]);
}

const SelectionSet& ControlGroups::Get(int slot) const {
    static const SelectionSet kEmpty;
    if (slot < 0 || slot >= kSlots) return kEmpty;
    return m_slots[static_cast<std::size_t>(slot)];
}

bool ControlGroups::Recall(int slot, const entt::registry& registry, SelectionSet& into) const {
    SelectionSet group = Get(slot);
    group.sync(registry);
    if (group.Empty()) return false;
    into = std::move(group);
    return true;
}

std::size_t ControlGroups::Prune(const entt::registry& registry, const SelectionPruneRules& rules) {
    std::size_t removed = 0;
    for (SelectionSet& group : m_slots) removed += group.Prune(registry, rules);
    return removed;
}

void ControlGroups::Clear() {
    for (SelectionSet& group : m_slots) group.Clear();
}

} // namespace Supersonic
