#pragma once

// VISIBILITY AND FOG OF WAR (HS12): which of the other teams each team can see, in the simulation. The grid and its line of sight are core/VisionGrid.hpp; this is what ties
// them to entities.
//
// A game calls Configure once a level is loaded and then Update once a tick from its own layer (OnFixedUpdate), before whatever it lets vision decide: nothing in the engine
// calls either, so a game that does neither is what it was. A WATCHER is an active entity with a VisionComponent and a transform; a BLOCKER is one with a
// VisionBlockerComponent (a building, which may watch too). Every watcher is also a TARGET to every other team, seen when one of its cells is.
//
// THE STORE (VisionState, in the registry's context) is simulation state: StateHash folds it, only while it exists, and a Runtime checkpoint (core/RuntimeState.hpp)
// carries it. A replacing scene load removes it (the new level configures its own); an additive load keeps it. A Gameplay save does not carry it, so explored memory
// starts over after loading one, unless the game puts ToBytes into its own save contributor.
//
// ORDER. Watchers are taken in SpatialKey order (the stable id, else a key past every id), and counting is commutative, so the registry's pool order changes nothing.
//
// A MOVED watcher looks again on one update in `period` (the one where (key + updates) is a multiple of it), so that a thousand units do not all look on the same tick.
// A new watcher, and one whose team, range or eye changed, looks at once; one removed, switched off or destroyed gives back what it saw at once.

#include <cstdint>
#include <string>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/NavGrid.hpp"
#include "core/VisionGrid.hpp"

namespace Supersonic {

namespace StateHash {
class Mixer;
}

// A watcher, and a target.
struct VisionComponent {
    uint32_t team{0};          // 0 to the store's teams - 1; a larger number is a neutral: seen by every team, seeing nothing
    float sightRange{10.0f};   // metres; 0 or less: it sees nothing (it is still seen)
    float eyeHeight{1.7f};     // metres above the ground of the cell it stands in, not above its own position
};

// Something that stands and hides what is behind it.
struct VisionBlockerComponent {
    glm::vec2 halfExtent{0.5f, 0.5f};   // metres along the grid's axes (rotation is ignored)
    float height{3.0f};                 // metres above the ground; 0 or less: it hides nothing
};

struct VisionConfig {
    NavBounds bounds{};
    uint32_t width{0};     // cells; width * height at most VisionGrid::kMaxCells
    uint32_t height{0};
    uint32_t teams{2};     // at most VisionGrid::kMaxTeams
    uint32_t period{4};    // 1 to kMaxPeriod
};

struct VisionEvent {
    uint32_t team{0};                   // the team that started or stopped seeing
    uint64_t key{0};                    // SpatialKey of the target
    entt::entity entity{entt::null};    // null once it no longer exists
    bool entered{false};
};

class VisionState {
public:
    struct Watcher {
        uint64_t key{0};
        entt::entity entity{entt::null};
        uint32_t team{0};
        bool placed{false};          // on the grid; off it, it sees nothing
        int32_t x{0};                // the cell it last looked from
        int32_t y{0};
        int32_t radius{-1};          // cells; -1: it sees nothing
        int32_t eyeMm{0};
        VisionRect own{};            // its own footprint, ground to it
        bool stale{false};           // something under it changed: look again on its turn
        std::vector<uint64_t> bits;  // what it saw of its disc (VisionGrid::Look); empty when it sees nothing
        uint64_t digest{0};          // of `bits`, for the hash
    };
    struct Blocker {
        uint64_t key{0};
        VisionRect cells{};
        int32_t heightMm{0};
    };
    struct Seen {
        uint64_t key{0};
        entt::entity entity{entt::null};
    };

    const VisionConfig& Config() const { return m_config; }
    const VisionGrid& Grid() const { return m_grid; }
    const std::vector<Watcher>& Watchers() const { return m_watchers; }   // in key order
    const std::vector<Blocker>& Blockers() const { return m_blockers; }   // in key order
    const std::vector<Seen>& VisibleTo(uint32_t team) const;             // other teams' targets a team sees, in key order, as of the last Update
    const std::vector<VisionEvent>& Events() const { return m_events; }   // of the last Update, by team then key
    uint64_t Updates() const { return m_updates; }

    // The whole state into the hash (StateHash's "vision" term): the configuration, the update count, the layers by their digests, the watchers, the blockers and the lists.
    void FoldInto(StateHash::Mixer& out) const;

    // Everything but the events, for a checkpoint. FromBytes checks all of it and leaves the state as it was when it refuses.
    std::string ToBytes() const;
    bool FromBytes(const std::string& bytes);

private:
    friend class VisionSystem;

    VisionConfig m_config{};
    VisionGrid m_grid;
    std::vector<int32_t> m_walls;   // the game's own walls, mm, a cell each
    uint64_t m_wallsDigest{0};
    std::vector<Watcher> m_watchers;
    std::vector<Blocker> m_blockers;
    std::vector<std::vector<Seen>> m_visible;   // a list a team
    std::vector<VisionEvent> m_events;
    uint64_t m_updates{0};
};

class VisionSystem {
public:
    static constexpr uint32_t kMaxPeriod = 64;
    static constexpr uint32_t kMaxWatchers = 65535;   // the counters are 16 bits; a watcher past this many sees nothing

    // Makes the store (and the grid, all flat and dark). The same configuration again keeps the store as it is, a different one starts it over. False, changing nothing, for
    // one that is not usable: a cell size not over 0, a place that is not finite, a grid too large or empty, no team or too many, a period of 0 or over kMaxPeriod.
    static bool Configure(entt::registry& registry, const VisionConfig& config);
    static void Remove(entt::registry& registry);
    static const VisionState* Find(const entt::registry& registry);

    // A wall of the game's own (a tile map), `height` metres above the ground; 0 takes it away. False off the grid or with no store.
    static bool SetWall(entt::registry& registry, uint32_t x, uint32_t y, float height);

    // The ground under each cell's middle from the heightfield terrains the solver would collide with as ground (not a trigger, on a layer of `layerMask`, switched on, no box,
    // capsule or sphere of its own, upright), the highest where several cover a cell, 0 where none does. XZ only. Call it after a load and when a terrain changes: every watcher
    // looks again on its turn. Returns how many cells have terrain under them; 0 with no store.
    static uint32_t StampTerrain(entt::registry& registry, uint32_t layerMask = 0xFFFFFFFFu);

    // One step: the blockers, the watchers and each team's list of what it sees. Nothing with no store.
    static void Update(entt::registry& registry);

    // What a team sees now (as of the last Update) and has ever seen. False off the grid, for a team there is not, and with no store.
    static bool IsVisible(const entt::registry& registry, uint32_t team, uint32_t x, uint32_t y);
    static bool IsVisibleAt(const entt::registry& registry, uint32_t team, const glm::vec3& world);
    static bool IsExplored(const entt::registry& registry, uint32_t team, uint32_t x, uint32_t y);
    static bool IsExploredAt(const entt::registry& registry, uint32_t team, const glm::vec3& world);

    // Whether a team sees a target, as of the last Update. Its own team always does; an entity that is no target is not seen.
    static bool Sees(const entt::registry& registry, uint32_t team, entt::entity target);

    // Whether an observer can see a target from where both are NOW, within its range and line of sight, whatever their teams: the question an AI asks. The blockers are those
    // of the last Update. False without a store, an observer with a VisionComponent, or a target with a transform.
    static bool CanSee(const entt::registry& registry, entt::entity observer, entt::entity target);

    static const std::vector<VisionEvent>& Events(const entt::registry& registry);
};

} // namespace Supersonic
