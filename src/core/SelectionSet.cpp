#include "core/SelectionSet.hpp"

#include <algorithm>
#include <iterator>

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
    m_generation.reset();
}

void SelectionSet::Replace(std::span<const Id> ids) {
    Clear();
    Add(ids);
}

bool SelectionSet::Add(Id id) {
    if (id == EntityIds::kNone) return false;
    const auto at = std::lower_bound(m_ids.begin(), m_ids.end(), id);
    if (at != m_ids.end() && *at == id) return false;
    m_ids.insert(at, id);
    return true;
}

void SelectionSet::Add(std::span<const Id> ids) {
    for (const Id id : ids) Add(id);
}

bool SelectionSet::Remove(Id id) {
    const auto at = std::lower_bound(m_ids.begin(), m_ids.end(), id);
    if (at == m_ids.end() || *at != id) return false;
    m_ids.erase(at);
    return true;
}

bool SelectionSet::Toggle(Id id) {
    if (Remove(id)) return false;
    return Add(id);
}

bool SelectionSet::stale(const entt::registry& registry) const {
    return m_generation.has_value() && *m_generation != generationOf(registry);
}

void SelectionSet::sync(const entt::registry& registry) {
    if (stale(registry)) m_ids.clear();
    m_generation = generationOf(registry);
}

std::size_t SelectionSet::ReplaceEntities(const entt::registry& registry, std::span<const entt::entity> entities) {
    Clear();
    return AddEntities(registry, entities);
}

std::size_t SelectionSet::AddEntities(const entt::registry& registry, std::span<const entt::entity> entities) {
    sync(registry);
    std::size_t refused = 0;
    for (const entt::entity entity : entities) {
        const Id id = EntityIds::Of(registry, entity);
        if (id == EntityIds::kNone) {
            ++refused;
            continue;
        }
        Add(id);
    }
    return refused;
}

bool SelectionSet::ToggleEntity(const entt::registry& registry, entt::entity entity) {
    sync(registry);
    const Id id = EntityIds::Of(registry, entity);
    return id != EntityIds::kNone && Toggle(id);
}

void SelectionSet::Entities(const entt::registry& registry, std::vector<entt::entity>& out) const {
    if (stale(registry)) return;
    for (const Id id : m_ids) {
        const entt::entity entity = EntityIds::Find(registry, id);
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
    return before - m_ids.size();
}

void ControlGroups::Assign(int slot, const SelectionSet& selection) {
    if (slot < 0 || slot >= kSlots) return;
    m_slots[static_cast<std::size_t>(slot)] = selection;
}

void ControlGroups::Append(int slot, const SelectionSet& selection) {
    if (slot < 0 || slot >= kSlots) return;
    SelectionSet& group = m_slots[static_cast<std::size_t>(slot)];
    // Ids of two scenes cannot be merged: the selection's are the current ones.
    if (group.m_generation && selection.m_generation && *group.m_generation != *selection.m_generation) {
        group = selection;
        return;
    }
    group.Add(selection.Ids());
    if (!group.m_generation) group.m_generation = selection.m_generation;
}

const SelectionSet& ControlGroups::Get(int slot) const {
    static const SelectionSet kEmpty;
    if (slot < 0 || slot >= kSlots) return kEmpty;
    return m_slots[static_cast<std::size_t>(slot)];
}

bool ControlGroups::Recall(int slot, SelectionSet& into) const {
    const SelectionSet& group = Get(slot);
    if (group.Empty()) return false;
    into = group;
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
