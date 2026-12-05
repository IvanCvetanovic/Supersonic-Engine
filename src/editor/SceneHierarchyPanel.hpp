#pragma once

#include <cstddef>
#include <entt/entt.hpp>
#include "imgui.h"

#include <unordered_map>
#include <vector>

namespace Supersonic {

class SceneHierarchyPanel {
public:
    SceneHierarchyPanel() = default;
    explicit SceneHierarchyPanel(entt::registry& registry);

    void SetRegistry(entt::registry& registry) { m_registry = &registry; }
    void OnImGuiRender();

    entt::entity GetSelectedEntity() const { return m_selectedEntity; }

    // Who is whose child, and who has no parent, in one pass.
    //
    // Public and static because it is the only part of drawing a tree that can
    // be WRONG rather than merely ugly, and the rest of the panel needs an
    // ImGui context to run at all. An entity misfiled here disappears from the
    // hierarchy - it is not drawn as a root and its parent never draws it -
    // which is indistinguishable from having been deleted.
    //
    // Both outputs are cleared and refilled, so a caller can keep them between
    // frames and stop allocating after the first.
    static void BuildIndex(const entt::registry& registry,
                           std::unordered_map<entt::entity, std::vector<entt::entity>>& outChildren,
                           std::vector<entt::entity>& outRoots);

    // Deletes `entity`: with its whole subtree (what "Delete Entity" and the Delete key do since card S5), or with
    // `keepChildren` only the entity itself, its children promoted to roots where they stood (what Delete used to do, and
    // still does as "Delete (keep children)"). Returns how many entities were destroyed. Public and static for the reason
    // BuildIndex is: the one decision of this panel that can lose a person's work, and the rest of the panel needs an
    // ImGui context to run at all. One undo step either way: the edit history snapshots the scene's text.
    static std::size_t DeleteEntity(entt::registry& registry, entt::entity entity, bool keepChildren);

    // Set when the user picks "Save as Prefab" on a row. The panel does not
    // write the file: choosing a path and reporting the result belongs to the
    // editor, which already owns the status line.
    entt::entity ConsumePrefabSaveRequest();
    void SetSelectedEntity(entt::entity entity) { m_selectedEntity = entity; }

    // Deletes the entity at the end of the next render, the same deferred way
    // the row's context menu does: never during a walk over the registry.
    // How the Delete key reaches the panel. The whole subtree: Delete (keep children) is the row's menu.
    void RequestDelete(entt::entity entity) { m_pendingDelete = entity; m_pendingDeleteKeepChildren = false; }

    // How many entities the delete of the last render destroyed (0 when none was applied), and forgets it: the editor reads
    // it once a frame for its status line, "Deleted N entities".
    std::size_t ConsumeDeletedCount() {
        const std::size_t count = m_deletedCount;
        m_deletedCount = 0;
        return count;
    }

private:
    // Draws an entity and, recursively, its children. Returns true if the
    // entity was deleted, so the caller can stop touching it.
    bool drawEntityNode(entt::entity entity);

    void drawCreateMenu();

    // The flat list the search box replaces the tree with.
    void drawSearchResults();

    // The search box above the tree. While it holds text the tree is replaced
    // by a flat list of the entities whose name matches, because finding one
    // entity in a scene of hundreds by unfolding parents is how a scene of
    // hundreds stops being edited.
    ImGuiTextFilter m_filter;

    // Who is whose child, rebuilt once per frame.
    //
    // Each row used to answer that by scanning the whole HierarchyComponent
    // pool looking for entities pointing at it - so drawing the tree was
    // quadratic in the number of parented entities, and a scene of a thousand
    // of them did a million comparisons to lay out one panel. Built in the same
    // pass that already had to visit every entity to find the roots.
    //
    // A member rather than a local so the buckets and the child vectors keep
    // their capacity between frames.
    std::unordered_map<entt::entity, std::vector<entt::entity>> m_children;
    std::vector<entt::entity> m_roots;

    entt::registry* m_registry{nullptr};
    entt::entity m_selectedEntity{entt::null};

    // Deferred so the tree is not mutated midway through being walked.
    entt::entity m_pendingDelete{entt::null};
    bool m_pendingDeleteKeepChildren{false};
    std::size_t m_deletedCount{0};

    // Whether anything in the scene is switched off, read once a frame: a row dims when its entity is inactive in the hierarchy
    // (core/Activation.hpp), and a scene that switches nothing off asks nothing per row.
    bool m_anyInactive{false};
    entt::entity m_pendingPrefabSave{entt::null};
    entt::entity m_pendingReparentChild{entt::null};
    entt::entity m_pendingReparentParent{entt::null};
    bool m_hasPendingReparent{false};
};

} // namespace Supersonic
