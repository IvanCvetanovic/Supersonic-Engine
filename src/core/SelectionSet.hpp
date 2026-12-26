#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include <entt/entt.hpp>

#include "core/EntityIds.hpp"

namespace Supersonic {

// Which units are selected, and the ten control groups (card HS11).
//
// SELECTION IS LOCAL PRESENTATION STATE. It is not a component, not in a scene or a save, not in the state hash, and nothing
// the simulation does reads it: it is what the player at this machine is looking at. What enters the simulation is what a
// command built from it says (the stable ids, ascending), which is why the set holds ids and not handles.
//
// AN ID IS READ AND NEVER MADE. An entity with no stable id (core/EntityIds: a bare registry.create() in an in-use registry,
// or a registry that is not in use) cannot be selected, and is counted as refused: handing it one here would change the
// state hash from presentation code. A game whose units come from the engine's own creation paths has ids already.
//
// AN ID IS PER LOAD. A replace or switch load, a Stop, an undo and a restore bump SceneGeneration and may give the same
// number to another unit, so a set remembers the generation each of its ids was taken in and drops those of another one when a
// call with the registry sees it (units a Switch carried over included). An additive load keeps every id and the set with it.

// What Prune takes out besides the destroyed (namespace scope: a default argument of the class's own member cannot use a
// nested struct with member initializers on GCC and Clang).
struct SelectionPruneRules {
    // Switched-off units (core/Activation), which is how the engine's pooling retires one and reuses it under its id.
    bool dropInactive{true};
    // A game's own notion of dead (hit points at zero). Empty keeps everything that is left.
    std::function<bool(entt::entity)> keep;
};

class SelectionSet {
public:
    using Id = EntityIds::Id;

    // Ascending, without repeats and without EntityIds::kNone.
    const std::vector<Id>& Ids() const { return m_ids; }
    std::size_t Size() const { return m_ids.size(); }
    bool Empty() const { return m_ids.empty(); }
    bool Contains(Id id) const;

    void Clear();

    // By id, for a caller that has them (a command log, a network message). An id given here is the caller's own statement about the
    // current scene: it has no generation until the next call with a registry, which adopts it into the scene it sees, also when the
    // set still holds ids of a scene since replaced (which go) and when the id is one of those (which stays). Remove and Toggle cannot
    // tell an old id from a new one of the same number: call Prune after a load before toggling by id.
    void Replace(std::span<const Id> ids);
    bool Add(Id id);      // false, unchanged, when it is already in or is kNone
    void Add(std::span<const Id> ids);
    bool Remove(Id id);   // false when it was not in
    bool Toggle(Id id);   // true when it is selected afterwards

    // From entities. Each returns how many entities were refused (dead, or with no id).
    std::size_t ReplaceEntities(const entt::registry& registry, std::span<const entt::entity> entities);
    std::size_t AddEntities(const entt::registry& registry, std::span<const entt::entity> entities);
    // True when the entity is selected afterwards; a refused one changes nothing.
    bool ToggleEntity(const entt::registry& registry, entt::entity entity);

    // Appends the live entities of the ids, in id order. Ids of another scene give nothing.
    void Entities(const entt::registry& registry, std::vector<entt::entity>& out) const;

    // Drops what is destroyed, what the rules refuse, and everything when the scene was replaced. Returns how many ids went.
    std::size_t Prune(const entt::registry& registry, const SelectionPruneRules& rules = SelectionPruneRules{});

private:
    friend class ControlGroups;

    // The stamp of an id given by id since the last call with a registry: no scene yet.
    static constexpr std::uint64_t kUnstamped = ~std::uint64_t{0};

    // Drops the ids of a scene that was replaced and stamps the rest with the registry's scene generation.
    void sync(const entt::registry& registry);
    // Adds `id` (not kNone) with `scene`, or gives an id already in that scene. True when it was not in.
    bool insert(Id id, std::uint64_t scene);

    std::vector<Id> m_ids;
    std::vector<std::uint64_t> m_scenes;   // for each of m_ids
};

// Ten numbered groups (the number keys of an RTS). Which key does what (assign, append, recall, recall-and-add) is the game's.
class ControlGroups {
public:
    static constexpr int kSlots = 10;

    void Assign(int slot, const SelectionSet& selection);   // the group becomes the selection; a slot out of range is nothing
    void Append(int slot, const SelectionSet& selection);   // the group gains the selection

    // The group itself; an empty set for a slot out of range.
    const SelectionSet& Get(int slot) const;

    // Makes `into` the group, without the ids of a scene since replaced, and returns true. A slot that is out of range, empty or
    // holds nothing of the scene there is returns false and leaves `into` alone. Destroyed units are Prune's business.
    bool Recall(int slot, const entt::registry& registry, SelectionSet& into) const;

    // Prunes every group; returns how many ids went in all.
    std::size_t Prune(const entt::registry& registry, const SelectionPruneRules& rules = SelectionPruneRules{});

    void Clear();

private:
    std::array<SelectionSet, kSlots> m_slots;
};

} // namespace Supersonic
