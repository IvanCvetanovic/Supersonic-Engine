#pragma once

#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <entt/entt.hpp>

#include "core/ComponentFields.hpp"
#include "core/EntityIds.hpp"

namespace Supersonic {

// The half of a scene load that is not a Replace (card S19, step 3): LoadMode::Switch (core/SceneLoadInfo.hpp) keeps the entities that carry
// PersistOnLoadComponent (core/PersistOnLoad.hpp) and everything that hangs from one, destroys every other entity, and loads the file beside
// the survivors. SceneSerializer's applyScene is the only caller; it runs these in this order, and a Replace runs none of them.
//
//   MakePlan   before the registry is touched: who stays, and which stable ids a file's entity must not take.
//   MakeRoom   the world is made ready for the file: a kept entity whose parent goes becomes a root where it stood, a kept joint whose
//              other end goes lets go of it, and every other entity is destroyed one by one in the registry's own view order.
//   (the loader creates the file's entities; any whose id a survivor holds is given the next id instead)
//   RewriteReferences, WarnAboutCopies, CutKept   the loaded world is made consistent with the survivors.
//
// THE RULES, because a Switch is where two scenes share one registry:
//   - A SURVIVOR is untouched: the same handle, the same stable id, every component as it was (the loader rewrites a DecalComponent's `born` alone, to carry what it has lived over the
//     clock that starts again, core/Decals.hpp). Its id is never given to another entity
//     (a file entity that asks for it is renumbered), and the id counter is not put back as a Replace puts it back to the file's: it only
//     goes up, to the larger of the file's and the current one. That is NOT "no id is ever reissued": the id of an entity destroyed here
//     is withheld from nobody, so a file that carries it explicitly gives it to one of its own entities (a number a save or a script kept
//     for the destroyed one then names the new one); only an id a survivor holds, or one a survivor's own reference still names, is
//     withheld. Ids the file does not carry are minted from the counter, past everything handed out so far.
//   - THE PARENT CHAIN IS THE ONLY HIERARCHY LINK (HierarchyComponent has a parent and no child list), so "everything that hangs from a kept
//     entity" is every entity with a kept ancestor. A kept entity whose parent is not kept is re-rooted at its world placement
//     (TransformSystem::CurrentWorldMatrix before the link is cut, SetWorldMatrix after), with one log line naming it. The placement is the
//     SIMULATION's: the frame the load falls in has drawn interpolated bodies at its own alpha, so the entity's chain is first given back the
//     pose the tick left (InterpolationSystem::PutWorldPoseBack), and the entity then continues from the pose it was given
//     (InterpolationSystem::AdoptPose), so no number the hash reads depends on where the frame boundary fell. A TransformComponent is a
//     position, a rotation and a scale: a rotated child of a parent scaled unevenly is sheared, a re-root keeps the nearest TRS (as
//     TransformSystem::OnParentDestroyed does for any parent that is destroyed) and says so in one warning naming the entity.
//   - THE ONLY OTHER ENTITY LINK is JointComponent::connectedBody. A kept joint whose other end is destroyed hangs from the world anchor
//     from then on (one log line); a joint between two kept entities is left alone. Stable-id references (EntityRef) are not changed: one that
//     names a destroyed entity resolves to nothing, as a dangling one always does.
//   - NO CAPTURE. A reference is an id, and an id means the entity that holds it. A file's entity that asks for an id a survivor holds, or one
//     a survivor still NAMES in a reference of its own (a camera rig's target that the switch destroyed), is given a fresh id, and every
//     reference of the file's entities (a camera rig's target, a socket's skinned entity, any field of a described component that is an
//     EntityRef) that named the old number is rewritten to the new one. A reference of the file's to an id that no entity of the file holds is
//     left as written: it may name a survivor, which is how a level points at the entity that persists. One line says that ids were renumbered.
//   - NO DE-DUPLICATION. A file that authors an entity with the name of a survivor gets both. One warning names it; the game destroys one.
//   - THE DESTROY ORDER IS A FUNCTION OF THE HISTORY. The registry's view order (the newest entity first) decides the free list, and the free
//     list decides which slot the file's first entity takes, so a recording that repeats the history repeats the handles.
//   - A SWITCH WITH NOTHING TO KEEP IS A REPLACE: no entity carries the tag, so the loader takes its Replace path whole (the counter goes back
//     to the file's, the registry is cleared in one call). A game may therefore ask for a Switch on every level change.
namespace SceneSwitch {

struct Plan {
    // The entities that stay. Membership only: nothing walks it to produce output (an unordered set's order differs between standard libraries).
    std::unordered_set<entt::entity> kept;

    // The stable ids a file's entity may not keep: the ids the survivors hold, and the ids their own references name.
    std::unordered_set<EntityIds::Id> reserved;
};

// Who stays and which ids are theirs. Reads only; an empty plan (nothing carries the tag) is the signal that the load is a Replace.
Plan MakePlan(entt::registry& registry);

// Re-roots, releases and destroys, as above. Everything that can refuse a load has already been checked by the caller: this changes the world.
void MakeRoom(entt::registry& registry, const Plan& plan);

// Every EntityRef of every entity in `incoming` (the camera rig's target, a socket's skinned entity, the EntityRef fields of every described
// component) whose id is a key of `renumbered` takes the mapped value. A no-op for an empty map, which is every Switch that has no collision.
// A duplicate (EntityListCodec::CloneSubtree) and a prefab instance use it too, to point a copy's references at the copy's own entities.
void RewriteReferences(entt::registry& registry, const std::vector<entt::entity>& incoming,
                       const std::unordered_map<EntityIds::Id, EntityIds::Id>& renumbered);

// One warning when an entity of the file carries the name of a survivor (a scene that authors its own copy of what persists).
void WarnAboutCopies(const entt::registry& registry, const Plan& plan, const std::vector<entt::entity>& incoming);

// Asks every kept interpolated entity and camera to cut at the next tick's end (InterpolationSystem::Snap: a request that writes nothing), so
// no frame draws a slide between the scene that was left and the one that opened.
void CutKept(entt::registry& registry, const Plan& plan);

// The pairs PhysicsSystem::IgnoreCollision holds among a ragdoll's own bodies and between them and its character (HP8; a partial one: with all of
// RagdollSystem::OwnColliders), read BEFORE a Switch. Every load empties
// the exception list (PhysicsSettings.hpp: a game's pair is never inherited), and a ragdoll's pairs are the engine's own: a kept one whose limbs lost them would
// collide with each other and with the collider of the character they hang in. RestoreExclusions puts back, after the load, the pairs whose two entities are both
// still alive (the kept ones; what the Switch destroyed is not). Nothing else in the list is put back.
std::vector<std::pair<entt::entity, entt::entity>> RagdollExclusions(const entt::registry& registry);
void RestoreExclusions(entt::registry& registry, const std::vector<std::pair<entt::entity, entt::entity>>& pairs);

// Calls `visit` with every EntityRef the entity holds: the camera rig's target, a socket's skinned entity, and the EntityRef fields of every
// described component (ComponentFields::All). The one list of where a reference can live, for a Switch; a component that gains a hand-written
// EntityRef field is added here, as it is added to the codec.
void ForEachReference(entt::registry& registry, entt::entity entity, const std::function<void(EntityRef&)>& visit);

} // namespace SceneSwitch

} // namespace Supersonic
