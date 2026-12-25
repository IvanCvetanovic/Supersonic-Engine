#include "core/FlowFieldCache.hpp"

#include <algorithm>

namespace Supersonic {

FlowFieldCache::Key FlowFieldCache::MakeKey(const std::vector<NavCell>& goals, uint32_t agentClass) {
    Key key;
    key.agentClass = agentClass;
    key.goals.reserve(goals.size());
    for (const NavCell& goal : goals) key.goals.push_back((static_cast<uint64_t>(goal.y) << 32) | goal.x);
    std::sort(key.goals.begin(), key.goals.end());   // integers: a total order
    key.goals.erase(std::unique(key.goals.begin(), key.goals.end()), key.goals.end());
    return key;
}

std::shared_ptr<const NavCostMap> FlowFieldCache::Snapshot(const NavCostMap& map, uint32_t agentClass) {
    std::shared_ptr<const NavCostMap>& snapshot = m_snapshots[agentClass];
    if (!snapshot || !snapshot->SameContent(map)) snapshot = std::make_shared<const NavCostMap>(map);
    return snapshot;
}

FlowFieldCache::Result FlowFieldCache::Request(const NavCostMap& map, const std::vector<NavCell>& goals, uint64_t tick,
                                               uint32_t agentClass) {
    m_tick = std::max(m_tick, tick);
    const Key key = MakeKey(goals, agentClass);
    Entry& entry = m_entries[key];
    entry.lastUsed = tick;

    const auto fits = [&map](const NavCostMap& costs) { return costs.Width() == map.Width() && costs.Height() == map.Height(); };
    if (entry.complete && !fits(*entry.complete->Costs())) entry.complete.reset();
    if (entry.building && !fits(*entry.building->Costs())) entry.building.reset();
    if (entry.queued && !fits(*entry.queued)) entry.queued.reset();

    const bool current = entry.complete && entry.complete->Costs()->SameContent(map);
    if (current) {
        // Nothing to rebuild: a map changed and changed back cancels what was queued.
        entry.queued.reset();
        entry.building.reset();
    } else if (!entry.building) {
        // A build nobody has started yet keeps its place in the queue and takes the newest costs. Its search is begun by Step.
        if (!entry.queued) entry.queuedTick = tick;
        if (!entry.queued || !entry.queued->SameContent(map)) entry.queued = Snapshot(map, agentClass);
    }
    return Result{ entry.complete, current };
}

uint32_t FlowFieldCache::Step(uint32_t maxExpansions) {
    Evict();

    // m_entries is in key order, and the sort is stable, so the order is: the started build, then by (tick queued, key).
    std::vector<std::pair<const Key*, Entry*>> queue;
    for (auto& [key, entry] : m_entries) {
        if (entry.queued || entry.building) queue.push_back({ &key, &entry });
    }
    std::stable_sort(queue.begin(), queue.end(), [](const auto& a, const auto& b) {
        const bool startedA = a.second->building != nullptr;
        const bool startedB = b.second->building != nullptr;
        if (startedA != startedB) return startedA;
        return a.second->queuedTick < b.second->queuedTick;
    });

    uint32_t left = maxExpansions;
    for (const auto& [key, entry] : queue) {
        if (left == 0) break;
        if (!entry->building) {
            std::vector<NavCell> cells;
            cells.reserve(key->goals.size());
            for (const uint64_t goal : key->goals) {
                cells.push_back(NavCell{ static_cast<uint32_t>(goal), static_cast<uint32_t>(goal >> 32) });
            }
            entry->building = std::make_unique<FlowField>();
            entry->building->Begin(std::move(entry->queued), std::move(cells));
            entry->queued.reset();
            ++m_begun;
        }
        left -= entry->building->Step(left);
        if (entry->building->Complete()) entry->complete = std::move(entry->building);
    }
    return maxExpansions - left;
}

void FlowFieldCache::Evict() {
    while (m_entries.size() > m_config.capacity) {
        auto victim = m_entries.end();
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if (it->second.lastUsed >= m_tick) continue;   // asked for this tick
            if (victim == m_entries.end() || it->second.lastUsed < victim->second.lastUsed) victim = it;
        }
        if (victim == m_entries.end()) return;
        m_entries.erase(victim);
    }
}

FlowFieldCache::Result FlowFieldCache::Find(const NavCostMap& map, const std::vector<NavCell>& goals, uint32_t agentClass) const {
    const auto found = m_entries.find(MakeKey(goals, agentClass));
    if (found == m_entries.end() || !found->second.complete) return {};
    const std::shared_ptr<const FlowField>& field = found->second.complete;
    if (field->Width() != map.Width() || field->Height() != map.Height()) return {};
    return Result{ field, field->Costs()->SameContent(map) };
}

void FlowFieldCache::Clear() {
    m_entries.clear();
    m_snapshots.clear();
    m_tick = 0;
    m_begun = 0;
}

size_t FlowFieldCache::Pending() const {
    size_t pending = 0;
    for (const auto& [key, entry] : m_entries) pending += entry.queued || entry.building ? 1 : 0;
    return pending;
}

uint64_t FlowFieldCache::Hash() const {
    uint64_t hash = 14695981039346656037ull;
    const auto mix = [&hash](uint64_t value) {
        for (int i = 0; i < 8; ++i) {
            hash ^= (value >> (8 * i)) & 0xffu;
            hash *= 1099511628211ull;
        }
    };
    const auto mixBuiltOn = [&mix](const NavCostMap& costs) {
        mix(costs.Width());
        mix(costs.Height());
        mix(costs.Digest());
    };

    mix(m_config.capacity);
    mix(m_tick);
    mix(m_entries.size());
    for (const auto& [key, entry] : m_entries) {
        mix(key.agentClass);
        mix(key.goals.size());
        for (const uint64_t goal : key.goals) mix(goal);
        mix(entry.lastUsed);
        mix(entry.complete ? 1 : 0);
        if (entry.complete) {
            mixBuiltOn(*entry.complete->Costs());
            mix(entry.complete->Reached());
        }
        mix(entry.queued || entry.building ? 1 : 0);
        if (entry.queued || entry.building) {
            mixBuiltOn(entry.building ? *entry.building->Costs() : *entry.queued);
            mix(entry.queuedTick);
            mix(entry.building ? 1 : 0);
            mix(entry.building ? entry.building->Settled() : 0);
        }
    }
    return hash == 0 ? 1ull : hash;
}

} // namespace Supersonic
