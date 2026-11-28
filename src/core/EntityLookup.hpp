#pragma once

#include <entt/entt.hpp>

#include <cstddef>
#include <string_view>
#include <vector>

namespace Supersonic {

// Finding an entity by its NAME or by a GROUP it is in, from native code. (A script reaches the same
// functions through the ABI's lookup block, ScriptPluginApi.h.)
//
// THE NAME is TagComponent, unchanged: a display string, not unique, not in the state hash. There is
// no rename API and no uniqueness rule, on purpose - both live games already read and write tags
// themselves (Magic Portals compares them in game/sim, and assigns them in game/sim/Restock.cpp).
// THE GROUPS are GroupsComponent: sorted, unique names an entity belongs to, in the scene file, a
// prefab, an editor duplicate and every undo step, and in the state hash.
//
// NO INDEX. Every lookup scans: FindByName and FindAllByName every entity that has a TagComponent,
// FindInGroup every one that has a GroupsComponent, O(entities that have one) a call. An index kept
// beside the registry was rejected, because the engine mutates components through references - so
// on_update never fires, and SceneManager.hpp says so - and games assign `tag.tag = "x"` directly:
// a maintained index would go stale without a sound, and a lookup that is sometimes wrong is worse
// than one that is slow. The cost is the caller's to manage: find an entity once and keep its
// handle (or, across a scene change, its stable id: EntityIds::Find). S28's speed suite is where a
// counted scene would show a regression.
//
// THE ORDER. Several-entity answers come back in ONE canonical order, which depends on nothing the
// registry did before: ascending by (does it have an id ? 0 : 1, its stable id or - for an entity
// with none - its EnTT index), with the index breaking a tie between two entities that were given
// the same IdComponent value by hand. So:
//   - a world where EVERY entity involved has an id answers the same list - in ids - as the same
//     world restored from a snapshot, whatever slots either one holds (test_lookup holds this);
//   - an entity WITHOUT an id is ordered by its slot, and a slot is where the registry's history put
//     it: the live world and its restored copy can list the id-less entities in different orders
//     (test_lookup holds that too, as a limit, not a promise). The engine's own creation paths give
//     every entity an id in a registry that is in use (core/EntityIds.hpp); a game that makes one
//     with a bare registry.create() calls EntityIds::Assign on it if it wants it found in the same
//     place after a load.
//
// WHEN A CHANGE TAKES EFFECT. AddToGroup and RemoveFromGroup act at once: they are for native code,
// which is not iterating the registry's views while it calls them. A script's group change is
// QUEUED to the tick boundary (the ABI's addToGroup), so no script sees another's change in the
// same pass and the result does not depend on the order scripts ran in; the queue applies it through
// these functions.
namespace EntityLookup {

// The first entity named `name` in the canonical order, or entt::null. A name is compared exactly
// (case and all), and an empty name matches nothing, not even an entity whose tag is empty.
entt::entity FindByName(const entt::registry& registry, std::string_view name);

// Every entity named `name`, in the canonical order, into `out` (which is emptied first, so a stale
// answer cannot outlive a miss). Returns how many.
std::size_t FindAllByName(const entt::registry& registry, std::string_view name,
                          std::vector<entt::entity>& out);

// Whether `entity` is in `group`. False for an entity that is not there, and for an empty group name.
bool InGroup(const entt::registry& registry, entt::entity entity, std::string_view group);

// Every entity in `group`, in the canonical order, into `out` (emptied first). Returns how many.
std::size_t FindInGroup(const entt::registry& registry, std::string_view group,
                        std::vector<entt::entity>& out);

// Puts `entity` in `group` (a no-op if it is, if the entity is not there, or if the name is empty).
// Keeps the component sorted and unique.
void AddToGroup(entt::registry& registry, entt::entity entity, std::string_view group);

// Takes `entity` out of `group` (a no-op if it is not in it). The last one out takes the component
// with it, so an entity with no groups has no GroupsComponent.
void RemoveFromGroup(entt::registry& registry, entt::entity entity, std::string_view group);

} // namespace EntityLookup

} // namespace Supersonic
