#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "core/FlowField.hpp"
#include "core/NavCostMap.hpp"

namespace Supersonic {

// Flow fields by goal set, built a budget at a time (HS3). A value the game owns: one for the units' world, or one per team.
//
//   each tick:
//     auto to = cache.Request(grid.CostMap(), goals, tick);   // one per move order, as often as it is wanted
//     cache.Step(kExpansionsPerTick);                          // once, after the requests
//     if (to.field) unit.velocity = bounds.Direction(to.field->FlowDirection(x, y)) * speed;
//
// A KEY is the goal set (sorted, without repeats, so the order a game lists them in is not a different field) and `agentClass`, an
// opaque number for units that see a different map (HS4 gives each size class its own). Every key has at most one complete field,
// the newest, and at most one build under way.
//
// STALE IS STILL READABLE. A request whose map has changed returns the field it has, marked not current, and queues another; the
// old one stays until the new one is complete. A build that has not started takes the newest costs; one that has started FINISHES
// ON THE COSTS IT BEGAN WITH, so a map that changes every tick cannot keep a field from ever arriving. A map changed back cancels
// the rebuild. A map of another size drops the old fields.
//
// THE BUDGET is cells settled per Step, a number the game sets and never a time. The builds under way go first: the one already
// started, then by the tick it was asked on and the key. So which tick a field completes on is a function of the requests and the
// budget, and the order of the requests within one tick does not matter.
//
// WHAT A TICK COSTS besides the budget: a Request walks no cells (it copies the map once when it has changed, for every key of the
// class), and the Step that first comes to a build begins its search, one walk of the map (Begun() counts them). A map that changes
// every tick therefore costs one copy a tick however many builds wait.
//
// EVICTION is at the start of Step, while there are more keys than Config::capacity: the least recently requested, ties by key, and
// never one requested in the latest tick seen. So the cap is soft: a tick that asks for more goal sets than it keeps them all.
//
// STATE a tick writes and a later tick reads: fold Hash() into the oracle (NavSystem::PublishFlowFields and RegisterContributor do).
// The cache is not in a scene snapshot or a save; after one is restored, Clear() and let the fields be asked for again.
class FlowFieldCache {
public:
    struct Config {
        uint32_t capacity = 16;
    };

    // `field` is shared, so it stays readable after the cache drops or replaces it. Null until the first field is complete.
    struct Result {
        std::shared_ptr<const FlowField> field;
        bool current = false;   // built against the map as it is now
    };

    FlowFieldCache() = default;
    explicit FlowFieldCache(const Config& config) : m_config(config) {}

    Result Request(const NavCostMap& map, const std::vector<NavCell>& goals, uint64_t tick, uint32_t agentClass = 0);

    // Settles at most `maxExpansions` cells over the builds under way and returns how many.
    uint32_t Step(uint32_t maxExpansions);

    // As Request, but it changes nothing: for drawing and tests.
    Result Find(const NavCostMap& map, const std::vector<NavCell>& goals, uint32_t agentClass = 0) const;

    void Clear();
    size_t Size() const { return m_entries.size(); }   // keys held
    size_t Pending() const;                            // builds not yet complete
    uint64_t Begun() const { return m_begun; }         // searches begun since the cache was made or cleared

    // Every key, when it was last requested, what its field was built against and how far its build is; no distances, which are a
    // function of the costs and the goals. Zero is never returned.
    uint64_t Hash() const;

private:
    struct Key {
        uint32_t agentClass = 0;
        std::vector<uint64_t> goals;   // (y << 32) | x, ascending, without repeats
        bool operator<(const Key& other) const {
            return agentClass != other.agentClass ? agentClass < other.agentClass : goals < other.goals;
        }
    };
    // At most one of `queued` and `building` is set: a build that waits is the costs it will take, a started one is its search.
    struct Entry {
        std::shared_ptr<const FlowField> complete;
        std::shared_ptr<const NavCostMap> queued;
        std::unique_ptr<FlowField> building;
        uint64_t lastUsed = 0;
        uint64_t queuedTick = 0;
    };

    static Key MakeKey(const std::vector<NavCell>& goals, uint32_t agentClass);
    std::shared_ptr<const NavCostMap> Snapshot(const NavCostMap& map, uint32_t agentClass);
    void Evict();

    Config m_config;
    std::map<Key, Entry> m_entries;
    // The newest copy of each class's map, shared by the builds that began on it.
    std::map<uint32_t, std::shared_ptr<const NavCostMap>> m_snapshots;
    uint64_t m_tick = 0;
    uint64_t m_begun = 0;
};

} // namespace Supersonic
