#pragma once

#include <entt/entt.hpp>

#include <vector>
#include <glm/glm.hpp>

#include "core/Components.hpp"

namespace Supersonic {

// Resolves the parent/child graph into world matrices once per frame.
//
// Transforms used to be flat: every TransformComponent was world-space and
// there was no parent field at all, so nothing could be grouped, attached or
// moved together. Everything downstream - rendering, picking, the gizmo,
// serialization - now reads WorldTransformComponent rather than composing the
// local transform itself.
class TransformSystem {
public:
    // Recomputes every entity's world matrix. Safe to call every frame; it is a
    // single pass with memoisation, not a recursive walk per entity.
    static void UpdateWorldTransforms(entt::registry& registry);

    // World matrix for one entity, falling back to its local matrix when it has
    // not been resolved yet.
    static glm::mat4 GetWorldMatrix(const entt::registry& registry, entt::entity entity);

    // Where an entity IS NOW: composed from the LOCAL transforms of it and its ancestors as they stand, not read from the
    // resolved cache, which is the previous frame's whenever the caller runs before this frame's UpdateWorldTransforms (the
    // audio update and the particle update both do: the tick has already moved things, the transform pass has not run). An entity
    // with no HierarchyComponent is its own model matrix, so the last column is its local position bit for bit; a parented one is
    // the chain composed the way UpdateWorldTransforms composes it (the same malformed-cycle rule: stop at an ancestor already in the
    // chain), capped at 256 links so a hierarchy no scene is built with costs a bounded climb. An entity with no TransformComponent
    // has only its resolved matrix to read (GetWorldMatrix). Moved here from AudioSystem.cpp (S10) when the particle system needed it.
    static glm::mat4 CurrentWorldMatrix(const entt::registry& registry, entt::entity entity);

    // Reparents while preserving the entity's current world placement, which is
    // what makes dragging something onto a parent in the hierarchy not teleport
    // it. Rejects cycles.
    static bool SetParent(entt::registry& registry, entt::entity child, entt::entity parent);

    // True if `candidate` is `entity` or any of its descendants. Used to stop a
    // reparent from creating a loop.
    static bool IsDescendantOf(const entt::registry& registry, entt::entity candidate, entt::entity entity);

    // Detaches children before their parent is destroyed so they do not point
    // at a released handle.
    static void OnParentDestroyed(entt::registry& registry, entt::entity parent);

    // The same, for every entity in `parents` at once: one walk of the
    // hierarchy rather than one per parent. A script pass that destroys fifty
    // bullets in a tick walked every parented entity in the scene fifty times.
    // Children are promoted in the hierarchy's own order, exactly as fifty
    // single walks would promote them, and each from its own cached world
    // matrix - which no promotion rewrites - so the locals written are the
    // same bits. Handles that are not valid are ignored.
    static void OnParentsDestroyed(entt::registry& registry, const std::vector<entt::entity>& parents);

    // Decomposes a world matrix into a local transform under the given parent.
    static void SetWorldMatrix(entt::registry& registry, entt::entity entity, const glm::mat4& world);

    // ---- Subtrees (card S5) --------------------------------------------------------------------------------
    //
    // A prefab, a duplicate and a destroy used to be about ONE entity, and destroying a parent promoted its
    // children to roots. These make the subtree a thing that can be asked for and taken apart.

    // The entities of the subtrees under `roots`: for each root in the order given, the root first and then its
    // descendants, parents before children, the children of a parent in the order view<HierarchyComponent>
    // yields them (registry state, never an unordered container's order: StateHash seeds an entity that has no
    // stable id by its index, and EnTT hands a freed index to the next entity made, so the order things are
    // taken apart in decides what the next spawn is called). Built from ONE pass over the hierarchy for all the
    // roots. A root that does not exist is skipped. A root that is a descendant of an earlier root is listed
    // again under it, and a caller that cares removes the repeat. The walk has NO depth bound (a chain of any depth
    // is listed to its tip: a destroy that stopped short would leave the rest alive, one of them with a parent
    // that names a destroyed handle) and lists an entity once however a malformed hierarchy loops.
    //
    // FAST PATHS: no roots at all returns at once and builds nothing; and when nothing in the registry has a
    // parent (both live games build no hierarchy) it returns the roots and walks nothing, so a tick that destroys
    // fifty bullets costs what it did before.
    static void CollectSubtrees(const entt::registry& registry, const std::vector<entt::entity>& roots,
                                std::vector<entt::entity>& out);
    static void CollectSubtree(const entt::registry& registry, entt::entity root, std::vector<entt::entity>& out);

    // Destroys each root and everything under it. For each root in order: skipped if it no longer exists (an
    // ancestor queued before it took it), otherwise its subtree is destroyed in the REVERSE of the collected
    // order - children first, the root last - so a descendant queued before its own root is destroyed with its
    // own subtree and is gone from the root's. Returns how many entities were destroyed, each once. The same
    // fast path, and the same one pass over the hierarchy for every root of the call, as CollectSubtrees: the
    // per-destroy walk OnParentsDestroyed replaced does not come back.
    static std::size_t DestroySubtrees(entt::registry& registry, const std::vector<entt::entity>& roots);
    static std::size_t DestroySubtree(entt::registry& registry, entt::entity root);

    // A world matrix as a local transform (the decomposition SetWorldMatrix uses: DetMath-based, the Euler
    // convention getModelMatrix composes with). A matrix with no area leaves rotation and scale as they were.
    // NOT an identity on every triple - it re-derives the Euler angles with asin and atan2 - so a caller that
    // already HAS a local transform must never run it through here to write it.
    static void DecomposeWorld(const glm::mat4& world, TransformComponent& out);
};

} // namespace Supersonic
